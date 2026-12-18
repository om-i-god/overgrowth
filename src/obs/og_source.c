/* Overgrowth — the OBS source: an endless flight through a grown nature portal (core/og_flight), drawn by
 * data/effects/flight.effect into a ping-pong feedback pair and finished by data/effects/output.effect.
 *
 * Threads:
 *  - update() (UI thread, sometimes the graphics thread) reads obs_data into a plain og_params under mu.
 *    Nothing else touches obs_data: libobs has no settings lock.
 *  - Hotkeys (hotkey thread), update() and auto-cycle only set `want`, the look asked for (under mu).
 *    video_tick applies it to the flight with og_flight_set_look.
 *  - video_tick and video_render run on the graphics thread and own the flight, the audio-derived
 *    light values and the render targets. og_state reads a snapshot published under mu.
 *  - show/activate set an atomic flag; render clears both feedback buffers if it has not drawn for over
 *    2 ticks (stale trails), never a warm buffer.
 *  - A look from a hotkey or auto-cycle is written back to the `look` setting by a UI-thread task. */
#include <obs-module.h>
#include <util/bmem.h>
#include <util/dstr.h>
#include <util/platform.h>
#include <util/threading.h>
#include <graphics/vec2.h>
#include <graphics/vec3.h>
#include <graphics/vec4.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "core/og_flight.h"
#include "core/og_looks.h"
#include "obs/og_listen.h"

#define T_(s) obs_module_text(s)
#define OG_DEFAULT_LOOK "grass"
#define OG_NHOTKEYS (OG_NLOOKS + 2)

/* what update() reads from the settings; copied by tick */
typedef struct og_params {
	float transition; /* s, 2..8 */
	int autocycle_min; /* 0 = off */
	float speed;       /* 0.25..3 */
	float music;       /* 0..1 */
	int hold;
	int w, h;   /* output size */
	int iw, ih; /* internal size of the flight pass (detail) */
} og_params;

typedef struct og_source og_source;

typedef struct og_hotkey {
	og_source *f;
	int which; /* 0..OG_NLOOKS-1: that look; OG_NLOOKS: next; OG_NLOOKS + 1: previous */
	obs_hotkey_id id;
} og_hotkey;

struct og_source {
	obs_source_t *self;
	og_listen *listen;

	pthread_mutex_t mu; /* guards params, want, look_seen and pub */
	og_params params;
	int want;      /* the look asked for (setting, hotkey or auto-cycle) */
	int look_seen; /* the `look` setting last read: only a change of the setting moves `want` */
	struct {
		int look_old, look_new, w, h, iw, ih;
		float mix;
		double phase;
	} pub;
	volatile long width, height; /* get_width/get_height, any thread */
	volatile long iwidth, iheight; /* the flight pass's internal size (detail), any thread */
	volatile long clear_req;      /* show/activate: clear the feedback buffers if they went cold */
	volatile long writeback_queued; /* a writeback of the `look` setting is queued on the UI thread */

	og_hotkey hk[OG_NHOTKEYS];

	/* graphics thread */
	og_flight flight;
	double forced_dt;
	int no_earlyout; /* host tests: OG_NO_EARLYOUT=1 at create turns the flight pass's early-outs off */
	float sway_time, flash, rim_boost;
	double cycle_t; /* seconds since the last look change (auto-cycle) */
	unsigned rng;
	int applied; /* the last `want` handed to the flight */
	unsigned long long tick_seq, stepped_seq, rendered_seq;
	int stepped_once;

	gs_effect_t *flight_eff, *out_eff;
	gs_texrender_t *fb[2];
	int fb_read, tw, th;
};

/* ------------------------------------------------------------------------------------------- helpers */

static float clampf(float x, float lo, float hi)
{
	return x < lo ? lo : (x > hi ? hi : x);
}

static float lerpf(float a, float b, float t)
{
	return a + (b - a) * t;
}

static void set_f(gs_effect_t *e, const char *name, float v)
{
	gs_eparam_t *p = gs_effect_get_param_by_name(e, name);
	if (p)
		gs_effect_set_float(p, v);
}

static void set_i(gs_effect_t *e, const char *name, int v)
{
	gs_eparam_t *p = gs_effect_get_param_by_name(e, name);
	if (p)
		gs_effect_set_int(p, v);
}

static void set_v2(gs_effect_t *e, const char *name, float x, float y)
{
	gs_eparam_t *p = gs_effect_get_param_by_name(e, name);
	if (p) {
		struct vec2 v;
		vec2_set(&v, x, y);
		gs_effect_set_vec2(p, &v);
	}
}

static void set_v3(gs_effect_t *e, const char *name, const float c[3])
{
	gs_eparam_t *p = gs_effect_get_param_by_name(e, name);
	if (p) {
		struct vec3 v;
		vec3_set(&v, c[0], c[1], c[2]);
		gs_effect_set_vec3(p, &v);
	}
}

static void set_v4(gs_effect_t *e, const char *name, float x, float y, float z, float w)
{
	gs_eparam_t *p = gs_effect_get_param_by_name(e, name);
	if (p) {
		struct vec4 v;
		vec4_set(&v, x, y, z, w);
		gs_effect_set_vec4(p, &v);
	}
}

static void set_tex(gs_effect_t *e, const char *name, gs_texture_t *t)
{
	gs_eparam_t *p = gs_effect_get_param_by_name(e, name);
	if (p)
		gs_effect_set_texture(p, t);
}

static const og_look *og_look_safe(int i)
{
	const og_look *l = og_look_get(i);
	return l ? l : og_look_get(0);
}

/* the next pseudo-random number (LCG); 0..65535 */
static unsigned og_rand(og_source *f)
{
	f->rng = f->rng * 1664525u + 1013904223u;
	return (f->rng >> 16) & 0xFFFFu;
}

/* graphics thread: compiles data/effects/<name>; NULL (logged) on any failure */
static gs_effect_t *og_load_effect(const char *name)
{
	struct dstr rel = {0};
	dstr_printf(&rel, "effects/%s", name);
	char *path = obs_module_file(rel.array);
	dstr_free(&rel);
	if (!path) {
		blog(LOG_ERROR, "[overgrowth] compile failed: %s: file not found", name);
		return NULL;
	}
	char *err = NULL;
	uint64_t t0 = os_gettime_ns();
	gs_effect_t *e = gs_effect_create_from_file(path, &err);
	if (!e)
		blog(LOG_ERROR, "[overgrowth] compile failed: %s: %s", name, err && *err ? err : "(no message)");
	else /* the first-load stall: fxc on D3D11, the GLSL compiler on OpenGL */
		blog(LOG_INFO, "[overgrowth] compiled %s in %.0f ms", name, (os_gettime_ns() - t0) / 1e6);
	bfree(err);
	bfree(path);
	return e;
}

/* ------------------------------------------------------------------------------------------- settings */

static const char *og_get_name(void *unused)
{
	(void)unused;
	return T_("Overgrowth");
}

static void og_defaults(obs_data_t *st)
{
	obs_data_set_default_string(st, "look", OG_DEFAULT_LOOK);
	obs_data_set_default_double(st, "transition", 4.0);
	obs_data_set_default_int(st, "autocycle_min", 0);
	obs_data_set_default_double(st, "speed", 1.0);
	obs_data_set_default_int(st, "music", 70);
	obs_data_set_default_bool(st, "hold", false);
	obs_data_set_default_string(st, "resolution", "720p");
	obs_data_set_default_string(st, "detail", "standard");
	og_listen_defaults(st);
}

static obs_properties_t *og_properties(void *data)
{
	(void)data;
	obs_properties_t *props = obs_properties_create();
	obs_property_t *p = obs_properties_add_list(props, "look", T_("Look"), OBS_COMBO_TYPE_LIST,
						    OBS_COMBO_FORMAT_STRING);
	for (int i = 0; i < OG_NLOOKS; i++) {
		const og_look *l = og_look_get(i);
		obs_property_list_add_string(p, l->name, l->id);
	}
	obs_property_set_long_description(p, T_("Look.Help"));
	p = obs_properties_add_float_slider(props, "transition", T_("Transition"), 2.0, 8.0, 0.1);
	obs_property_set_long_description(p, T_("Transition.Help"));
	p = obs_properties_add_int_slider(props, "autocycle_min", T_("AutoCycle"), 0, 30, 1);
	obs_property_set_long_description(p, T_("AutoCycle.Help"));
	obs_properties_add_float_slider(props, "speed", T_("Speed"), 0.25, 3.0, 0.05);
	p = obs_properties_add_int_slider(props, "music", T_("Music"), 0, 100, 1);
	obs_property_int_set_suffix(p, " %");
	obs_property_set_long_description(p, T_("Music.Help"));
	p = obs_properties_add_bool(props, "hold", T_("Hold"));
	obs_property_set_long_description(p, T_("Hold.Help"));
	p = obs_properties_add_list(props, "resolution", T_("Resolution"), OBS_COMBO_TYPE_LIST,
				    OBS_COMBO_FORMAT_STRING);
	obs_property_list_add_string(p, "1280 x 720", "720p");
	obs_property_list_add_string(p, "1920 x 1080", "1080p");
	p = obs_properties_add_list(props, "detail", T_("Detail"), OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
	obs_property_list_add_string(p, T_("Detail.Standard"), "standard");
	obs_property_list_add_string(p, T_("Detail.High"), "high");
	obs_property_list_add_string(p, T_("Detail.Full"), "full");
	obs_property_set_long_description(p, T_("Detail.Help"));
	og_listen_properties(props);
	return props;
}

/* any thread (UI, sometimes graphics): settings -> plain values under mu */
static void og_update(void *data, obs_data_t *st)
{
	og_source *f = data;
	og_params p;
	p.transition = clampf((float)obs_data_get_double(st, "transition"), 2.0f, 8.0f);
	long long ac = obs_data_get_int(st, "autocycle_min");
	p.autocycle_min = ac < 0 ? 0 : ac > 30 ? 30 : (int)ac;
	p.speed = clampf((float)obs_data_get_double(st, "speed"), 0.25f, 3.0f);
	long long mu = obs_data_get_int(st, "music");
	p.music = (mu < 0 ? 0 : mu > 100 ? 100 : (int)mu) / 100.0f;
	p.hold = obs_data_get_bool(st, "hold") ? 1 : 0;
	const char *res = obs_data_get_string(st, "resolution");
	int hd = res && !strcmp(res, "1080p");
	p.w = hd ? 1920 : 1280;
	p.h = hd ? 1080 : 720;
	/* detail: the flight pass renders at output height x 0.5 (standard), x 0.75 (high) or x 1 (full);
	 * the output pass upsamples it (linear) and adds grain and vignette per output pixel */
	const char *det = obs_data_get_string(st, "detail");
	int num = det && !strcmp(det, "full") ? 4 : det && !strcmp(det, "high") ? 3 : 2;
	p.iw = p.w * num / 4;
	p.ih = p.h * num / 4;
	if (!(p.transition >= 2.0f)) /* NaN */
		p.transition = 4.0f;
	if (!(p.speed >= 0.25f))
		p.speed = 1.0f;
	int look = og_look_find(obs_data_get_string(st, "look"));
	if (look < 0)
		look = og_look_find(OG_DEFAULT_LOOK);

	pthread_mutex_lock(&f->mu);
	f->params = p;
	/* only a change of the setting moves the look: a hotkey's look survives other settings changing */
	if (look != f->look_seen) {
		f->look_seen = look;
		f->want = look;
	}
	pthread_mutex_unlock(&f->mu);
	os_atomic_set_long(&f->width, p.w);
	os_atomic_set_long(&f->height, p.h);
	os_atomic_set_long(&f->iwidth, p.iw);
	os_atomic_set_long(&f->iheight, p.ih);
	og_listen_settings(f->listen, st);
}

/* ------------------------------------------------------------------------------------------- hotkeys / procs */

static void og_hotkey_cb(void *data, obs_hotkey_id id, obs_hotkey_t *hotkey, bool pressed)
{
	(void)id;
	(void)hotkey;
	og_hotkey *k = data;
	if (!pressed || !k || !k->f)
		return;
	og_source *f = k->f;
	pthread_mutex_lock(&f->mu);
	if (k->which < OG_NLOOKS)
		f->want = k->which;
	else if (k->which == OG_NLOOKS)
		f->want = (f->want + 1) % OG_NLOOKS;
	else
		f->want = (f->want + OG_NLOOKS - 1) % OG_NLOOKS;
	pthread_mutex_unlock(&f->mu);
}

static void og_register_hotkeys(og_source *f)
{
	for (int i = 0; i < OG_NHOTKEYS; i++) {
		og_hotkey *k = &f->hk[i];
		k->f = f;
		k->which = i;
		struct dstr name = {0}, desc = {0};
		if (i < OG_NLOOKS) {
			const og_look *l = og_look_get(i);
			dstr_printf(&name, "overgrowth.look.%s", l->id);
			dstr_printf(&desc, "%s %s", T_("Hotkey.Look"), l->name);
		} else if (i == OG_NLOOKS) {
			dstr_copy(&name, "overgrowth.next");
			dstr_copy(&desc, T_("Hotkey.Next"));
		} else {
			dstr_copy(&name, "overgrowth.prev");
			dstr_copy(&desc, T_("Hotkey.Prev"));
		}
		k->id = obs_hotkey_register_source(f->self, name.array, desc.array, og_hotkey_cb, k);
		dstr_free(&name);
		dstr_free(&desc);
	}
}

/* og_state(out string json): the flight's state as last published by tick (tests) */
static void og_proc_state(void *data, calldata_t *cd)
{
	og_source *f = data;
	pthread_mutex_lock(&f->mu);
	int lo = f->pub.look_old, ln = f->pub.look_new, w = f->pub.w, h = f->pub.h, iw = f->pub.iw, ih = f->pub.ih;
	float mix = f->pub.mix;
	double phase = f->pub.phase;
	pthread_mutex_unlock(&f->mu);
	struct dstr j = {0};
	dstr_printf(&j, "{\"look_old\":%d,\"look_new\":%d,\"mix\":%.6f,\"phase\":%.9f,\"w\":%d,\"h\":%d,"
		    "\"iw\":%d,\"ih\":%d}",
		    lo, ln, (double)mix, phase, w, h, iw, ih);
	calldata_set_string(cd, "json", j.array);
	dstr_free(&j);
}

/* og_feed(in string pattern): "kick120" plays a synthetic 120 BPM pattern into the analyser; "off" stops it */
static void og_proc_feed(void *data, calldata_t *cd)
{
	og_source *f = data;
	const char *p = calldata_string(cd, "pattern");
	if (!og_listen_feed(f->listen, p))
		blog(LOG_WARNING, "[overgrowth] og_feed: unknown pattern '%s'", p ? p : "");
}

/* ------------------------------------------------------------------------------------------- lifecycle */

static void og_publish(og_source *f)
{
	pthread_mutex_lock(&f->mu);
	f->pub.look_old = f->flight.look_old;
	f->pub.look_new = f->flight.look_new;
	f->pub.mix = og_flight_mix(&f->flight);
	f->pub.phase = f->flight.phase;
	f->pub.w = (int)os_atomic_load_long(&f->width);
	f->pub.h = (int)os_atomic_load_long(&f->height);
	f->pub.iw = (int)os_atomic_load_long(&f->iwidth);
	f->pub.ih = (int)os_atomic_load_long(&f->iheight);
	pthread_mutex_unlock(&f->mu);
}

static void *og_create(obs_data_t *settings, obs_source_t *source)
{
	og_source *f = bzalloc(sizeof(*f));
	f->self = source;
	pthread_mutex_init(&f->mu, NULL);
	f->look_seen = -1;
	for (int i = 0; i < OG_NHOTKEYS; i++)
		f->hk[i].id = OBS_INVALID_HOTKEY_ID;
	const char *fdt = getenv("OG_FIXED_DT"); /* host tests: a fixed frame time for every tick */
	f->forced_dt = fdt && *fdt ? atof(fdt) : 0.0;
	f->forced_dt = f->forced_dt > 0.0 && f->forced_dt <= 1.0 ? f->forced_dt : 0.0;
	const char *neo = getenv("OG_NO_EARLYOUT");
	f->no_earlyout = neo && *neo && strcmp(neo, "0") != 0;
	const char *seed = getenv("OG_SEED"); /* host tests: a reproducible auto-cycle sequence */
	f->rng = seed && *seed ? ((unsigned)strtoul(seed, NULL, 10) | 1u)
			       : ((unsigned)(os_gettime_ns() ^ ((uintptr_t)f >> 4)) | 1u);
	f->listen = og_listen_create();
	og_update(f, settings);
	og_flight_init(&f->flight, f->want);
	f->applied = f->want;
	og_publish(f);

	obs_enter_graphics();
	f->flight_eff = og_load_effect("flight.effect");
	f->out_eff = og_load_effect("output.effect");
	obs_leave_graphics();

	og_register_hotkeys(f);
	proc_handler_t *ph = obs_source_get_proc_handler(source);
	proc_handler_add(ph, "void og_state(out string json)", og_proc_state, f);
	proc_handler_add(ph, "void og_feed(in string pattern)", og_proc_feed, f);
	return f;
}

static void og_destroy_targets(og_source *f)
{
	gs_texrender_destroy(f->fb[0]);
	gs_texrender_destroy(f->fb[1]);
	f->fb[0] = f->fb[1] = NULL;
	f->tw = f->th = 0;
}

static void og_destroy(void *data)
{
	og_source *f = data;
	/* no hotkey callback runs once these return (they take the hotkey lock) */
	for (int i = 0; i < OG_NHOTKEYS; i++)
		if (f->hk[i].id != OBS_INVALID_HOTKEY_ID)
			obs_hotkey_unregister(f->hk[i].id);
	og_listen_destroy(f->listen); /* unhooks first: no audio callback reaches it afterwards */
	f->listen = NULL;
	obs_enter_graphics();
	og_destroy_targets(f);
	gs_effect_destroy(f->flight_eff);
	gs_effect_destroy(f->out_eff);
	obs_leave_graphics();
	pthread_mutex_destroy(&f->mu);
	bfree(f);
}

static uint32_t og_width(void *data)
{
	return (uint32_t)os_atomic_load_long(&((og_source *)data)->width);
}

static uint32_t og_height(void *data)
{
	return (uint32_t)os_atomic_load_long(&((og_source *)data)->height);
}

static void og_show(void *data)
{
	os_atomic_set_long(&((og_source *)data)->clear_req, 1);
}

/* ------------------------------------------------------------------------------------------- tick */

typedef struct og_writeback_ctx {
	obs_weak_source_t *weak;
} og_writeback_ctx;

/* UI thread (where the settings are edited): the `look` setting follows a hotkey / auto-cycle look */
static void og_writeback_task(void *param)
{
	og_writeback_ctx *ctx = param;
	obs_source_t *src = obs_weak_source_get_source(ctx->weak);
	if (src) {
		og_source *f = obs_obj_get_data(src);
		if (f) {
			os_atomic_set_long(&f->writeback_queued, 0); /* a later change queues again */
			pthread_mutex_lock(&f->mu);
			int want = f->want;
			pthread_mutex_unlock(&f->mu);
			const og_look *l = og_look_get(want);
			obs_data_t *st = obs_source_get_settings(src);
			if (l && st) {
				obs_data_set_string(st, "look", l->id);
				pthread_mutex_lock(&f->mu);
				f->look_seen = want;
				pthread_mutex_unlock(&f->mu);
			}
			obs_data_release(st);
			obs_source_update_properties(src);
		}
		obs_source_release(src);
	}
	obs_weak_source_release(ctx->weak);
	bfree(ctx);
}

static void og_tick(void *data, float seconds)
{
	og_source *f = data;
	float dt = f->forced_dt > 0.0 ? (float)f->forced_dt : seconds;
	if (!(dt >= 0.0f)) /* NaN */
		dt = 0.0f;
	dt = clampf(dt, 0.0f, 0.1f);

	pthread_mutex_lock(&f->mu);
	og_params p = f->params;
	int want = f->want;
	int from_setting = want == f->look_seen;
	pthread_mutex_unlock(&f->mu);

	/* a new request (setting or hotkey) goes to the flight once (it defers it while a transition runs,
	 * latest wins); otherwise auto-cycle: after N minutes, a random look other than the current one */
	int applied = 0;
	if (want != f->applied && want >= 0 && want < OG_NLOOKS) {
		og_flight_set_look(&f->flight, want, p.transition);
		f->applied = want;
		f->cycle_t = 0.0;
		applied = !from_setting;
	} else if (p.autocycle_min > 0) {
		f->cycle_t += dt;
		if (f->cycle_t >= p.autocycle_min * 60.0) {
			int r = (int)(og_rand(f) % (OG_NLOOKS - 1));
			int next = r >= want ? r + 1 : r;
			pthread_mutex_lock(&f->mu);
			if (f->want == want) /* a hotkey since the copy above wins (applied next tick) */
				f->want = next;
			else
				next = -1;
			pthread_mutex_unlock(&f->mu);
			if (next >= 0) {
				og_flight_set_look(&f->flight, next, p.transition);
				f->applied = next;
				applied = 1;
			}
			f->cycle_t = 0.0;
		}
	} else {
		f->cycle_t = 0.0;
	}
	/* a look that did not come from the setting: write it back so Properties shows it */
	if (applied && !os_atomic_set_long(&f->writeback_queued, 1)) {
		og_writeback_ctx *ctx = bmalloc(sizeof(*ctx));
		ctx->weak = obs_source_get_weak_source(f->self);
		obs_queue_task(OBS_TASK_UI, og_writeback_task, ctx, false);
	}

	og_listen_out out;
	memset(&out, 0, sizeof(out));
	og_listen_tick(f->listen, dt, &out);
	og_drive drive = {p.speed, p.music, fmaxf(out.gust, out.flow), p.hold};
	og_flight_step(&f->flight, dt, &drive);

	f->rim_boost = clampf(out.shimmer * p.music, 0.0f, 1.0f);
	/* hit light: rises toward the hit with a ~40 ms one-pole (about 3 frames, never a one-frame jolt),
	 * decays as before */
	f->flash *= powf(0.85f, dt * 60.0f);
	float hit = clampf(out.kick * p.music * 0.6f, 0.0f, 1.0f);
	if (hit > f->flash)
		f->flash += (hit - f->flash) * (1.0f - expf(-dt / 0.04f));
	f->sway_time += dt * (1.0f + 1.2f * clampf(out.ripple, 0.0f, 1.0f) * p.music);
	if (!isfinite(f->flash))
		f->flash = 0.0f;
	if (!isfinite(f->rim_boost))
		f->rim_boost = 0.0f;
	if (!isfinite(f->sway_time))
		f->sway_time = 0.0f;

	f->tick_seq++;
	og_publish(f);
}

/* ------------------------------------------------------------------------------------------- render */

static void og_clear_tr(gs_texrender_t *tr, int w, int h)
{
	if (!tr)
		return;
	gs_texrender_reset(tr);
	if (gs_texrender_begin(tr, (uint32_t)w, (uint32_t)h)) {
		struct vec4 c;
		vec4_set(&c, 0.0f, 0.0f, 0.0f, 1.0f);
		gs_clear(GS_CLEAR_COLOR, &c, 0.0f, 0);
		gs_texrender_end(tr);
	}
}

static int og_make_targets(og_source *f, int w, int h)
{
	og_destroy_targets(f);
	f->fb[0] = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
	f->fb[1] = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
	if (!f->fb[0] || !f->fb[1]) {
		og_destroy_targets(f);
		return 0;
	}
	og_clear_tr(f->fb[0], w, h);
	og_clear_tr(f->fb[1], w, h);
	f->fb_read = 0;
	f->tw = w;
	f->th = h;
	return 1;
}

/* the old and new looks' parameters, crossfaded by the transition mix */
typedef struct og_mixed {
	const og_look *a, *b;
	float mix, sky, fall, fb, bump, shafts;
	float light[3];
} og_mixed;

static void og_mix_looks(const og_source *f, og_mixed *m)
{
	m->a = og_look_safe(f->flight.look_old);
	m->b = og_look_safe(f->flight.look_new);
	m->mix = clampf(og_flight_mix(&f->flight), 0.0f, 1.0f);
	float t = m->mix;
	m->sky = lerpf(m->a->sky, m->b->sky, t);
	m->fall = lerpf(m->a->fall, m->b->fall, t);
	m->fb = lerpf(m->a->feedback, m->b->feedback, t);
	m->bump = lerpf(m->a->bump, m->b->bump, t);
	m->shafts = lerpf(m->a->shafts, m->b->shafts, t);
	for (int c = 0; c < 3; c++)
		m->light[c] = lerpf(m->a->pal[3][c], m->b->pal[3][c], t);
}

/* every flight uniform, every draw (libobs clears effect params at the end of a technique) */
static void og_set_flight_uniforms(og_source *f, const og_mixed *m, gs_texture_t *prev, int w, int h)
{
	gs_effect_t *e = f->flight_eff;
	static const char *const LAYER[OG_NLAYERS] = {"layer0", "layer1", "layer2", "layer3",
						      "layer4", "layer5", "layer6"};
	static const char *const PAL_A[4] = {"palA0", "palA1", "palA2", "palA3"};
	static const char *const PAL_B[4] = {"palB0", "palB1", "palB2", "palB3"};
	og_layer ly[OG_NLAYERS];
	og_flight_layers(&f->flight, ly);

	set_tex(e, "prevTex", prev);
	set_v2(e, "res", (float)w, (float)h);
	set_f(e, "time", (float)f->flight.t);
	set_f(e, "swayTime", f->sway_time);
	for (int j = 0; j < OG_NLAYERS; j++)
		set_v4(e, LAYER[j], ly[j].d, ly[j].seed_id, ly[j].front, 0.0f);
	set_i(e, "procA_a", m->a->proc_a);
	set_i(e, "procB_a", m->a->proc_b);
	set_i(e, "procA_b", m->b->proc_a);
	set_i(e, "procB_b", m->b->proc_b);
	set_f(e, "probB_a", m->a->prob_b);
	set_f(e, "probB_b", m->b->prob_b);
	for (int i = 0; i < 4; i++) {
		set_v3(e, PAL_A[i], m->a->pal[i]);
		set_v3(e, PAL_B[i], m->b->pal[i]);
	}
	set_f(e, "lookMix", m->mix);
	set_f(e, "sky", m->sky);
	set_f(e, "fall", m->fall);
	set_f(e, "fb", m->fb);
	set_f(e, "bump", m->bump);
	set_f(e, "rimBoost", f->rim_boost);
	set_f(e, "flash", f->flash);
	set_i(e, "noEarlyOut", f->no_earlyout);
	set_i(e, "nEvals", 2 * OG_NLAYERS); /* the process() loop bound: a uniform so fxc keeps it a loop */
}

static void og_set_output_uniforms(og_source *f, const og_mixed *m, gs_texture_t *image)
{
	gs_effect_t *e = f->out_eff;
	set_tex(e, "image", image);
	set_f(e, "time", (float)f->flight.t);
	set_f(e, "shafts", m->shafts);
	set_v3(e, "lightCol", m->light);
	set_f(e, "flash", f->flash);
}

static void og_render(void *data, gs_effect_t *unused)
{
	(void)unused;
	og_source *f = data;
	if (!f->flight_eff || !f->out_eff)
		return; /* compile failed (logged at create): draw nothing */
	/* the size get_width reports (set by update), so a resize never draws at the old size */
	int w = (int)os_atomic_load_long(&f->width), h = (int)os_atomic_load_long(&f->height);
	int iw = (int)os_atomic_load_long(&f->iwidth), ih = (int)os_atomic_load_long(&f->iheight);
	if (w <= 0 || h <= 0 || iw <= 0 || ih <= 0)
		return;

	/* the feedback pair lives at the internal size: a resolution or detail change makes a fresh
	 * (cleared) pair */
	int force = 0;
	if (!f->fb[0] || f->tw != iw || f->th != ih) {
		os_atomic_set_long(&f->clear_req, 0);
		if (!og_make_targets(f, iw, ih))
			return;
		force = 1;
	} else if (os_atomic_set_long(&f->clear_req, 0) && f->tick_seq - f->rendered_seq > 2) {
		/* shown again after a while: the trails are stale. A warm buffer (a studio-mode transition
		 * activating a source already drawn in preview) keeps its trails. */
		og_clear_tr(f->fb[0], iw, ih);
		og_clear_tr(f->fb[1], iw, ih);
		force = 1;
	}

	og_mixed m;
	og_mix_looks(f, &m);

	/* one flight step per OBS frame, however many times the source is drawn; a fresh or cleared pair
	 * steps at once so it never shows the empty buffer */
	if (force || !f->stepped_once || f->stepped_seq != f->tick_seq) {
		f->stepped_seq = f->tick_seq;
		f->stepped_once = 1;
		int wr = 1 - f->fb_read;
		gs_texrender_t *tr = f->fb[wr];
		gs_texrender_reset(tr);
		gs_blend_state_push();
		gs_enable_blending(false);
		if (gs_texrender_begin(tr, (uint32_t)iw, (uint32_t)ih)) {
			gs_ortho(0.0f, (float)iw, 0.0f, (float)ih, -100.0f, 100.0f);
			og_set_flight_uniforms(f, &m, gs_texrender_get_texture(f->fb[f->fb_read]), iw, ih);
			while (gs_effect_loop(f->flight_eff, "Draw"))
				gs_draw_sprite(NULL, 0, (uint32_t)iw, (uint32_t)ih);
			gs_texrender_end(tr);
			f->fb_read = wr;
		}
		gs_blend_state_pop();
	}

	f->rendered_seq = f->tick_seq;

	gs_texture_t *img = gs_texrender_get_texture(f->fb[f->fb_read]);
	if (!img)
		return;
	og_set_output_uniforms(f, &m, img);
	while (gs_effect_loop(f->out_eff, "Draw"))
		gs_draw_sprite(NULL, 0, (uint32_t)w, (uint32_t)h);
}

struct obs_source_info og_source_info = {
	.id = "overgrowth_source",
	.type = OBS_SOURCE_TYPE_INPUT,
	.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_CUSTOM_DRAW,
	.get_name = og_get_name,
	.create = og_create,
	.destroy = og_destroy,
	.update = og_update,
	.get_defaults = og_defaults,
	.get_properties = og_properties,
	.show = og_show,
	.activate = og_show,
	.video_tick = og_tick,
	.video_render = og_render,
	.get_width = og_width,
	.get_height = og_height,
};
