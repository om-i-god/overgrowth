/* Overgrowth — the OBS source: an endless pixel-art flight through 18 places (core/og_world, the CPU half of
 * the approved mockup), drawn by data/effects/pixel.effect: Draw at the pixel size (16:9), then Upscale
 * (nearest neighbour) to the output.
 *
 * Threads:
 *  - update() (UI thread, sometimes the graphics thread) reads obs_data into a plain og_params under mu.
 *    Nothing else touches obs_data: libobs has no settings lock.
 *  - Hotkeys (hotkey thread) and update() only set `want`, the place asked for (OG_JOURNEY = Journey),
 *    under mu. og_view (any thread) stores a view request under mu. video_tick applies both to the world.
 *  - video_tick and video_render run on the graphics thread and own the world, the glide, the textures and
 *    the render target. og_state reads a snapshot published under mu.
 *  - A place from a hotkey is written back to the `place` setting by a UI-thread task.
 *
 * Every change eases: a place grows in along the flight path (og_world's band, deferred, latest wins); time,
 * season and weather glide the palette and the time/weather uniforms over OG_GLIDE_S; Drift eases the
 * stars (`night`); music eases the speed (tau 0.6 s); the kick only lifts the light. */
#include <obs-module.h>
#include <util/bmem.h>
#include <util/dstr.h>
#include <util/platform.h>
#include <util/threading.h>
#include <graphics/vec2.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "core/og_world.h"
#include "obs/og_pixel.h"
#include "obs/og_listen.h"
#include "obs/og_migrate.h"
#include "obs/og_source.h"

#define T_(s) obs_module_text(s)
#define OG_JOURNEY OG_NPLACES /* `want`: Journey */
#define OG_TIME_DRIFT OG_NTIMES /* time setting: Drift */
#define OG_HK_NEXT OG_NPLACES
#define OG_HK_PREV (OG_NPLACES + 1)
#define OG_HK_JOURNEY (OG_NPLACES + 2)
#define OG_NHOTKEYS (OG_NPLACES + 3)
#define OG_KEY_RANDOM (OG_NPLACES + 3) /* og_place_key: a random place, never the current one */
#define OG_GLIDE_S 3.0f   /* time / season / weather palette glide */
#define OG_NIGHT_TAU 1.0f /* Drift: the stars ease toward the reference's snapped night value */
#define OG_AZ_TAU 1.5f    /* Drift: the sun / moon azimuth eases across the reference's dusk/night switches */
#define OG_RIPPLE_GAIN 1.2f /* ripple x music speeds the shader clock (sway), as v0.1's sway time */

/* what update() reads from the settings; copied by tick */
typedef struct og_params {
	int time;    /* 0..4, OG_TIME_DRIFT */
	int season, weather;
	float speed; /* 0.25..3 */
	float music; /* 0..1 */
	int hold;
	float growin; /* s, 4..30 */
	int w, h;     /* output size */
	int iw, ih;   /* pixel size (Draw) */
} og_params;

/* og_view: a requested view (tests, parity) */
typedef struct og_view_req {
	int set; /* a request is waiting */
	int place, time_set, season, weather, t_set, frozen; /* -1 / 0 = not given */
	float time;
	double t;
} og_view_req;

typedef struct og_source og_source;

typedef struct og_hotkey {
	og_source *f;
	int which; /* 0..17: that place; OG_HK_NEXT, OG_HK_PREV, OG_HK_JOURNEY */
	obs_hotkey_id id;
} og_hotkey;

/* the time/weather-dependent part of a frame, which the glide interpolates */
typedef struct og_glide_part {
	float pal[OG_NRAMPS * OG_RAMP][3];
	float sun[4], cld[4], xtra012[3], sea[4], wx[4], fog[2], ray;
	float pa[OG_NPARAM][4], pb[OG_NPARAM][4]; /* seasonParams: densities and heights */
} og_glide_part;

struct og_source {
	obs_source_t *self;
	og_listen *listen;

	pthread_mutex_t mu; /* guards params, want, place_seen, view and pub */
	og_params params;
	int want;       /* the place asked for (setting or hotkey), OG_JOURNEY = Journey */
	int place_seen; /* the `place` setting last read: only a change of the setting moves `want` */
	og_view_req view;
	/* the controller (og_source_pad / og_source_cue, any thread): the latest raw input and the cues waiting */
	og_pad_in pad_in;
	int pad_in_new, cue_flash, cue_bloom, cue_home, cue_keep;
	float speed_pending; /* Keep speed's Speed until its writeback's update lands (0 = none; og_pad_speed_setting) */
	unsigned cue_rng; /* place_random */
	struct {
		int place, placeB, pending, target, journey, season, weather, w, h, iw, ih, frozen;
		double band0, band1, camZ, T;
		float time, rate, lift, sway, glide, covw;
		og_wstate world; /* the flight as published: og_state works out the camera (with the pad's offsets) and
				  * og_pad_floor under it from this when asked, so tick computes neither */
		og_pad_out pad;
		int nbf, nb, nf; /* the last drawn frame's on-screen birds + fireflies, birds, fireflies (og_state) */
	} pub;
	volatile long width, height;    /* get_width/get_height, any thread */
	volatile long iwidth, iheight;  /* pixel size, any thread */
	volatile long writeback_queued; /* a writeback of the `place` setting is queued on the UI thread */

	og_hotkey hk[OG_NHOTKEYS];

	/* graphics thread */
	og_pad pad; /* the controller's eased model (stepped every tick; its output is world.pad) */
	og_wstate world;
	double forced_dt;
	int frozen;  /* og_view "frozen":1: the clock stops (camZ, T, Drift) */
	int applied; /* the last `want` handed to the world */
	int a_time, a_season, a_weather; /* the time / season / weather settings applied (a_time -1 = none yet) */
	float glide;                     /* 0..1 since the last time / season / weather change, 1 = idle */
	float band_covw;                 /* og_band_covw this tick (og_state "covw") */
	og_wstate from_state;            /* the world's time / season / weather before the change: the glide's start,
					  * recomputed on the live camera every frame */
	int from_drift;                  /* the old time setting was Drift: its stars and azimuth were the eased ones */
	float from_night, from_az;       /* night_e / az_e when the glide started */
	int have_last;                   /* a frame has been built (before that a change applies at once) */
	float night_e;  /* the uploaded night (stars, glow) */
	float az_e;     /* the uploaded sun / moon azimuth (Drift eases it, unwrapped) */
	float dt_last;  /* the last tick's dt (night easing in render) */
	og_pixel_frame frame, frame_b;
	unsigned long long tick_seq, drawn_seq;
	int drawn_once, tw, th;

	og_pixel_fx fx;
	gs_texrender_t *tr;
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
	else /* the first-load stall: fxc on D3D11 (cached per machine afterwards), the GLSL compiler on OpenGL */
		blog(LOG_INFO, "[overgrowth] compiled %s in %.0f ms", name, (os_gettime_ns() - t0) / 1e6);
	bfree(err);
	bfree(path);
	return e;
}

/* "journey" -> OG_JOURNEY, a place id -> its index, else -1 */
static int og_want_find(const char *id)
{
	if (id && !strcmp(id, "journey"))
		return OG_JOURNEY;
	return og_place_find(id);
}

static const char *og_want_id(int want)
{
	return want == OG_JOURNEY ? "journey" : og_place_id(want);
}

/* ------------------------------------------------------------------------------------------- settings */

static const char *og_get_name(void *unused)
{
	(void)unused;
	return T_("Overgrowth");
}

static void og_defaults(obs_data_t *st)
{
	obs_data_set_default_string(st, "place", "old_growth");
	obs_data_set_default_string(st, "time", "day");
	obs_data_set_default_string(st, "season", "summer");
	obs_data_set_default_string(st, "weather", "clear");
	obs_data_set_default_double(st, "speed", 1.0);
	obs_data_set_default_int(st, "music", 70);
	obs_data_set_default_bool(st, "hold", false);
	obs_data_set_default_string(st, "pixel", "480");
	obs_data_set_default_int(st, "growin", 19);
	obs_data_set_default_string(st, "resolution", "1080p"); /* 480 x 270 scales by 4 */
	og_listen_defaults(st);
}

static void og_list_ids(obs_property_t *p, const char *prefix, int n, const char *(*id)(int))
{
	for (int i = 0; i < n; i++) {
		struct dstr k = {0};
		dstr_printf(&k, "%s.%s", prefix, id(i));
		obs_property_list_add_string(p, T_(k.array), id(i));
		dstr_free(&k);
	}
}

static obs_properties_t *og_properties(void *data)
{
	(void)data;
	obs_properties_t *props = obs_properties_create();
	obs_property_t *p = obs_properties_add_list(props, "place", T_("Place"), OBS_COMBO_TYPE_LIST,
						    OBS_COMBO_FORMAT_STRING);
	obs_property_list_add_string(p, T_("Place.Journey"), "journey");
	for (int i = 0; i < OG_NPLACES; i++)
		obs_property_list_add_string(p, og_place_name(i), og_place_id(i));
	obs_property_set_long_description(p, T_("Place.Help"));
	p = obs_properties_add_list(props, "time", T_("Time"), OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
	og_list_ids(p, "Time", OG_NTIMES, og_time_id);
	obs_property_list_add_string(p, T_("Time.drift"), "drift");
	obs_property_set_long_description(p, T_("Time.Help"));
	p = obs_properties_add_list(props, "season", T_("Season"), OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
	og_list_ids(p, "Season", OG_NSEASONS, og_season_id);
	obs_property_set_long_description(p, T_("Season.Help"));
	p = obs_properties_add_list(props, "weather", T_("Weather"), OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
	og_list_ids(p, "Weather", OG_NWEATHERS, og_weather_id);
	obs_property_set_long_description(p, T_("Weather.Help"));
	obs_properties_add_float_slider(props, "speed", T_("Speed"), 0.25, 3.0, 0.05);
	p = obs_properties_add_int_slider(props, "music", T_("Music"), 0, 100, 1);
	obs_property_int_set_suffix(p, " %");
	obs_property_set_long_description(p, T_("Music.Help"));
	p = obs_properties_add_bool(props, "hold", T_("Hold"));
	obs_property_set_long_description(p, T_("Hold.Help"));
	p = obs_properties_add_list(props, "pixel", T_("Pixel"), OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
	obs_property_list_add_string(p, "320 x 180", "320");
	obs_property_list_add_string(p, "480 x 270", "480");
	obs_property_list_add_string(p, "640 x 360", "640");
	obs_property_set_long_description(p, T_("Pixel.Help"));
	p = obs_properties_add_int_slider(props, "growin", T_("GrowIn"), 4, 30, 1);
	obs_property_int_set_suffix(p, " s");
	obs_property_set_long_description(p, T_("GrowIn.Help"));
	p = obs_properties_add_list(props, "resolution", T_("Resolution"), OBS_COMBO_TYPE_LIST,
				    OBS_COMBO_FORMAT_STRING);
	obs_property_list_add_string(p, "1280 x 720", "720p");
	obs_property_list_add_string(p, "1920 x 1080", "1080p");
	obs_property_set_long_description(p, T_("Resolution.Help"));
	og_listen_properties(props);
	return props;
}

/* any thread (UI, sometimes graphics): settings -> plain values under mu */
static void og_update(void *data, obs_data_t *st)
{
	og_source *f = data;
	og_params p;
	const char *tm = obs_data_get_string(st, "time");
	p.time = tm && !strcmp(tm, "drift") ? OG_TIME_DRIFT : og_time_find(tm);
	if (p.time < 0)
		p.time = 1;
	p.season = og_season_find(obs_data_get_string(st, "season"));
	if (p.season < 0)
		p.season = 1;
	p.weather = og_weather_find(obs_data_get_string(st, "weather"));
	if (p.weather < 0)
		p.weather = 0;
	p.speed = clampf((float)obs_data_get_double(st, "speed"), 0.25f, 3.0f);
	if (!(p.speed >= 0.25f)) /* NaN */
		p.speed = 1.0f;
	long long mu = obs_data_get_int(st, "music");
	p.music = (mu < 0 ? 0 : mu > 100 ? 100 : (int)mu) / 100.0f;
	p.hold = obs_data_get_bool(st, "hold") ? 1 : 0;
	long long gi = obs_data_get_int(st, "growin");
	p.growin = (float)(gi < 4 ? 4 : gi > 30 ? 30 : gi);
	const char *res = obs_data_get_string(st, "resolution");
	int hd = res && !strcmp(res, "1080p");
	p.w = hd ? 1920 : 1280;
	p.h = hd ? 1080 : 720;
	const char *px = obs_data_get_string(st, "pixel");
	p.iw = px && !strcmp(px, "320") ? 320 : px && !strcmp(px, "640") ? 640 : 480;
	p.ih = p.iw * 9 / 16;
	int place = og_want_find(obs_data_get_string(st, "place"));
	if (place < 0)
		place = 0;

	pthread_mutex_lock(&f->mu);
	/* a Keep speed still writing back: an update that carries the old speed (an earlier cue's) keeps the new one */
	p.speed = og_pad_speed_setting(&f->speed_pending, p.speed);
	f->params = p;
	/* only a change of the setting moves the place: a hotkey's place survives other settings changing */
	if (place != f->place_seen) {
		f->place_seen = place;
		f->want = place;
	}
	pthread_mutex_unlock(&f->mu);
	os_atomic_set_long(&f->width, p.w);
	os_atomic_set_long(&f->height, p.h);
	os_atomic_set_long(&f->iwidth, p.iw);
	os_atomic_set_long(&f->iheight, p.ih);
	og_listen_settings(f->listen, st);
}

/* ------------------------------------------------------------------------------------------- hotkeys / procs */

/* a place key (hotkey or cue, any thread): `which` = a place, OG_HK_NEXT / PREV / JOURNEY or OG_KEY_RANDOM */
static void og_place_key(og_source *f, int which)
{
	pthread_mutex_lock(&f->mu);
	/* next / previous step from the place asked for; while Journey runs, from where it is heading (the band's
	 * place or a pending request), so Journey-off never grows a return trip to the place being left */
	int base = f->want == OG_JOURNEY ? f->pub.target : f->want;
	if (base < 0 || base >= OG_NPLACES)
		base = 0;
	if (which < OG_NPLACES) {
		f->want = which;
	} else if (which == OG_HK_NEXT) {
		f->want = (base + 1) % OG_NPLACES;
	} else if (which == OG_HK_PREV) {
		f->want = (base + OG_NPLACES - 1) % OG_NPLACES;
	} else if (which == OG_KEY_RANDOM) {
		/* any place but the one it is heading to and, while a band grows in, the one still on screen behind it */
		int behind = f->pub.band0 < OG_BAND_NONE ? f->pub.place : -1;
		f->want = og_place_random(&f->cue_rng, base, behind);
	} else { /* Journey on / off (off stays on the place Journey is heading to) */
		f->want = f->want == OG_JOURNEY ? base : OG_JOURNEY;
	}
	pthread_mutex_unlock(&f->mu);
}

static void og_hotkey_cb(void *data, obs_hotkey_id id, obs_hotkey_t *hotkey, bool pressed)
{
	(void)id;
	(void)hotkey;
	og_hotkey *k = data;
	if (!pressed || !k || !k->f)
		return;
	og_place_key(k->f, k->which);
}

static void og_register_hotkeys(og_source *f)
{
	for (int i = 0; i < OG_NHOTKEYS; i++) {
		og_hotkey *k = &f->hk[i];
		k->f = f;
		k->which = i;
		struct dstr name = {0}, desc = {0};
		if (i < OG_NPLACES) {
			dstr_printf(&name, "overgrowth.place.%s", og_place_id(i));
			dstr_printf(&desc, "%s %s", T_("Hotkey.Place"), og_place_name(i));
		} else if (i == OG_HK_NEXT) {
			dstr_copy(&name, "overgrowth.next");
			dstr_copy(&desc, T_("Hotkey.Next"));
		} else if (i == OG_HK_PREV) {
			dstr_copy(&name, "overgrowth.prev");
			dstr_copy(&desc, T_("Hotkey.Prev"));
		} else {
			dstr_copy(&name, "overgrowth.journey");
			dstr_copy(&desc, T_("Hotkey.Journey"));
		}
		k->id = obs_hotkey_register_source(f->self, name.array, desc.array, og_hotkey_cb, k);
		dstr_free(&name);
		dstr_free(&desc);
	}
}

/* og_state(out string json): the world as last published by tick (tests); the camera and the floor under it are
 * worked out here from that flight, not every tick */
static void og_proc_state(void *data, calldata_t *cd)
{
	og_source *f = data;
	float pa[OG_NPARAM][4], pb[OG_NPARAM][4];
	pthread_mutex_lock(&f->mu); /* one snapshot: the camera from the same tick as the rest */
	const og_wstate *w = &f->pub.world;
	og_world_params(w, pa, pb);
	og_cam cam = og_camera(w, pa, pb);
	float floor_y = og_pad_floor(w, cam.x, cam.z, pa, pb);
	struct dstr j = {0};
	dstr_printf(&j,
		    "{\"place\":%d,\"placeB\":%d,\"band\":[%.6f,%.6f],\"band_active\":%d,\"pending\":%d,\"journey\":%d,"
		    "\"time\":%.6f,\"season\":%d,\"weather\":%d,\"camZ\":%.6f,\"T\":%.6f,\"speed_eff\":%.6f,"
		    "\"lift\":%.6f,\"sway\":%.6f,\"glide\":%.6f,\"frozen\":%d,\"w\":%d,\"h\":%d,\"iw\":%d,\"ih\":%d,"
		    "\"nbf\":%d,\"nb\":%d,\"nf\":%d,\"covw\":%.6f,\"cam_x\":%.6f,\"cam_y\":%.6f,\"cam_yaw\":%.6f,"
		    "\"floor\":%.6f,\"steer_x\":%.6f,\"steer_y\":%.6f,\"look\":%.6f,\"speed_mul\":%.6f,"
		    "\"surge\":%.6f,\"mist\":%.6f,\"bloom\":%.6f,\"flash\":%.6f}",
		    f->pub.place, f->pub.placeB, f->pub.band0, f->pub.band1, f->pub.band0 < OG_BAND_NONE ? 1 : 0,
		    f->pub.pending, f->pub.journey, (double)f->pub.time, f->pub.season, f->pub.weather, f->pub.camZ,
		    f->pub.T, (double)f->pub.rate, (double)f->pub.lift, (double)f->pub.sway, (double)f->pub.glide,
		    f->pub.frozen, f->pub.w, f->pub.h, f->pub.iw, f->pub.ih, f->pub.nbf, f->pub.nb, f->pub.nf,
		    (double)f->pub.covw, (double)cam.x, (double)cam.y, (double)cam.yaw,
		    (double)floor_y, (double)f->pub.pad.steer_x, (double)f->pub.pad.steer_y, (double)f->pub.pad.look,
		    (double)f->pub.pad.speed_mul, (double)f->pub.pad.surge, (double)f->pub.pad.mist, (double)f->pub.pad.bloom,
		    (double)f->pub.pad.flash);
	pthread_mutex_unlock(&f->mu);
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

/* the value after "key": in a flat JSON object: a number into *num (returns 1) or a string into str (2); 0 if
 * absent */
static int og_json_get(const char *j, const char *key, double *num, char *str, size_t ns)
{
	char pat[64];
	snprintf(pat, sizeof(pat), "\"%s\"", key);
	const char *p = j ? strstr(j, pat) : NULL;
	if (!p)
		return 0;
	p += strlen(pat);
	while (*p == ' ' || *p == ':')
		p++;
	if (*p == '"') {
		p++;
		size_t n = strcspn(p, "\"");
		snprintf(str, ns, "%.*s", (int)(n < ns - 1 ? n : ns - 1), p);
		return 2;
	}
	return og_pad_parse_num(p, num, NULL); /* locale-free: strtod would read "0.5" as 0 under a comma locale */
}

/* og_view(in string json): {"place":"dunes"|3, "time":"night"|3.5, "season":..., "weather":..., "t":10,
 * "frozen":1}. Applied at the next tick, as the reference's setView: the place shows at once (no band, Journey
 * off), time / season / weather at once (no glide), t sets T = t and camZ = 300 + t x BASE. "frozen":1 stops
 * the clock until "frozen":0. Settings changes afterwards apply as usual. */
static void og_proc_view(void *data, calldata_t *cd)
{
	og_source *f = data;
	const char *j = calldata_string(cd, "json");
	og_view_req v = {1, -1, 0, -1, -1, 0, -1, 0.0f, 0.0};
	double n;
	char s[64];
	int k = og_json_get(j, "place", &n, s, sizeof(s));
	v.place = k == 1 ? (int)n : k == 2 ? og_place_find(s) : -1;
	if (v.place >= OG_NPLACES)
		v.place = -1;
	k = og_json_get(j, "time", &n, s, sizeof(s));
	if (k == 1 && n >= 0 && n < OG_NTIMES)
		v.time_set = 1, v.time = (float)n;
	else if (k == 2 && og_time_find(s) >= 0)
		v.time_set = 1, v.time = (float)og_time_find(s);
	k = og_json_get(j, "season", &n, s, sizeof(s));
	v.season = k == 1 ? (int)n : k == 2 ? og_season_find(s) : -1;
	if (v.season >= OG_NSEASONS)
		v.season = -1;
	k = og_json_get(j, "weather", &n, s, sizeof(s));
	v.weather = k == 1 ? (int)n : k == 2 ? og_weather_find(s) : -1;
	if (v.weather >= OG_NWEATHERS)
		v.weather = -1;
	if (og_json_get(j, "t", &n, s, sizeof(s)) == 1 && isfinite(n))
		v.t_set = 1, v.t = n;
	if (og_json_get(j, "frozen", &n, s, sizeof(s)) == 1)
		v.frozen = n != 0 ? 1 : 0;
	pthread_mutex_lock(&f->mu);
	og_view_req old = f->view;
	if (old.set) { /* two requests before a tick: merge, the newer wins per field */
		if (v.place < 0)
			v.place = old.place;
		if (!v.time_set)
			v.time_set = old.time_set, v.time = old.time;
		if (v.season < 0)
			v.season = old.season;
		if (v.weather < 0)
			v.weather = old.weather;
		if (!v.t_set)
			v.t_set = old.t_set, v.t = old.t;
		if (v.frozen < 0)
			v.frozen = old.frozen;
	}
	f->view = v;
	pthread_mutex_unlock(&f->mu);
}

/* the controller: og_source_pad / og_source_cue (og_source.h), and the procs that call them */

void og_source_pad(og_source *f, const og_pad_in *in)
{
	if (!f || !in)
		return;
	pthread_mutex_lock(&f->mu);
	f->pad_in = *in;
	f->pad_in_new = 1;
	pthread_mutex_unlock(&f->mu);
}

/* a settings cue, applied on the UI thread through obs_source_update (the properties dialog follows; og_update
 * reads it, and the tick glides to it as for a typed change) */
enum { OG_SC_SEASON_NEXT, OG_SC_SEASON_PREV, OG_SC_WEATHER_NEXT, OG_SC_WEATHER_PREV, OG_SC_TIME_NEXT, OG_SC_HOLD, OG_SC_SPEED };
typedef struct og_setting_ctx {
	obs_weak_source_t *weak;
	int cue;
	double value; /* OG_SC_SPEED */
} og_setting_ctx;

/* the id after (or before) cur in a list of n ids (an unknown cur counts as index 0) */
static const char *og_cycle(const char *cur, int n, int extra_drift, const char *(*id)(int), int dir)
{
	int m = n + (extra_drift ? 1 : 0), i = 0;
	for (int k = 0; k < m; k++)
		if (cur && !strcmp(cur, k < n ? id(k) : "drift"))
			i = k;
	i = ((i + dir) % m + m) % m;
	return i < n ? id(i) : "drift";
}

static void og_setting_task(void *param)
{
	og_setting_ctx *ctx = param;
	obs_source_t *src = obs_weak_source_get_source(ctx->weak);
	if (src) {
		obs_data_t *st = obs_source_get_settings(src);
		obs_data_t *d = obs_data_create();
		switch (ctx->cue) {
		case OG_SC_SEASON_NEXT:
		case OG_SC_SEASON_PREV:
			obs_data_set_string(d, "season", og_cycle(obs_data_get_string(st, "season"), OG_NSEASONS, 0, og_season_id,
								  ctx->cue == OG_SC_SEASON_NEXT ? 1 : -1));
			break;
		case OG_SC_WEATHER_NEXT:
		case OG_SC_WEATHER_PREV:
			obs_data_set_string(d, "weather", og_cycle(obs_data_get_string(st, "weather"), OG_NWEATHERS, 0,
								   og_weather_id, ctx->cue == OG_SC_WEATHER_NEXT ? 1 : -1));
			break;
		case OG_SC_TIME_NEXT: /* dawn, day, golden, dusk, night, drift, dawn ... */
			obs_data_set_string(d, "time", og_cycle(obs_data_get_string(st, "time"), OG_NTIMES, 1, og_time_id, 1));
			break;
		case OG_SC_HOLD:
			obs_data_set_bool(d, "hold", !obs_data_get_bool(st, "hold"));
			break;
		case OG_SC_SPEED:
			obs_data_set_double(d, "speed", ctx->value);
			break;
		}
		obs_data_release(st);
		obs_source_update(src, d);
		obs_data_release(d);
		obs_source_update_properties(src);
		obs_source_release(src);
	}
	obs_weak_source_release(ctx->weak);
	bfree(ctx);
}

static void og_setting_queue(og_source *f, int cue, double value)
{
	og_setting_ctx *ctx = bmalloc(sizeof(*ctx));
	ctx->weak = obs_source_get_weak_source(f->self);
	ctx->cue = cue;
	ctx->value = value;
	obs_queue_task(OBS_TASK_UI, og_setting_task, ctx, false);
}

int og_source_cue(og_source *f, const char *w)
{
	if (!f || !w)
		return 0;
	static const struct {
		const char *name;
		int setting; /* an OG_SC_* cue, or -1 */
		int place;   /* an og_place_key, or -1 */
	} C[] = {{"place_next", -1, OG_HK_NEXT},
		 {"place_prev", -1, OG_HK_PREV},
		 {"place_random", -1, OG_KEY_RANDOM},
		 {"journey", -1, OG_HK_JOURNEY},
		 {"season_next", OG_SC_SEASON_NEXT, -1},
		 {"season_prev", OG_SC_SEASON_PREV, -1},
		 {"weather_next", OG_SC_WEATHER_NEXT, -1},
		 {"weather_prev", OG_SC_WEATHER_PREV, -1},
		 {"time_next", OG_SC_TIME_NEXT, -1},
		 {"hold", OG_SC_HOLD, -1}};
	for (size_t i = 0; i < sizeof(C) / sizeof(C[0]); i++)
		if (!strcmp(w, C[i].name)) {
			if (C[i].place >= 0)
				og_place_key(f, C[i].place);
			else
				og_setting_queue(f, C[i].setting, 0);
			return 1;
		}
	int *flag = !strcmp(w, "flash")	       ? &f->cue_flash
		    : !strcmp(w, "bloom")      ? &f->cue_bloom
		    : !strcmp(w, "home")       ? &f->cue_home
		    : !strcmp(w, "keep_speed") ? &f->cue_keep
					       : NULL;
	if (!flag) {
		blog(LOG_WARNING, "[overgrowth] og_cue: unknown cue '%s'", w);
		return 0;
	}
	pthread_mutex_lock(&f->mu);
	*flag = 1;
	pthread_mutex_unlock(&f->mu);
	return 1;
}

/* og_pad(in string json): {"lx":..,"ly":..,"rx":..,"ry":..,"surge":..,"mist":..}; a missing key = 0, {} = rest */
static void og_proc_pad(void *data, calldata_t *cd)
{
	const char *j = calldata_string(cd, "json");
	static const char *K[OG_PAD_NCH] = {"lx", "ly", "rx", "ry", "surge", "mist"};
	float v[OG_PAD_NCH] = {0};
	for (int i = 0; i < OG_PAD_NCH; i++) {
		double n = 0;
		char s[8];
		if (og_json_get(j, K[i], &n, s, sizeof(s)) == 1 && isfinite(n))
			v[i] = (float)n;
	}
	og_pad_in in = {v[0], v[1], v[2], v[3], v[4], v[5]};
	og_source_pad(data, &in);
}

/* og_cue(in string what): og_source_cue */
static void og_proc_cue(void *data, calldata_t *cd)
{
	og_source_cue(data, calldata_string(cd, "what"));
}

/* ------------------------------------------------------------------------------------------- lifecycle */

static void og_publish(og_source *f)
{
	const og_wstate *s = &f->world;
	pthread_mutex_lock(&f->mu);
	f->pub.world = *s; /* og_state's camera and floor */
	f->pub.pad = s->pad;
	f->pub.place = s->place;
	f->pub.placeB = s->placeB;
	f->pub.pending = s->pending;
	f->pub.target = og_world_target(s);
	f->pub.journey = s->journey;
	f->pub.season = s->season;
	f->pub.weather = s->weather;
	f->pub.band0 = s->band0;
	f->pub.band1 = s->band1;
	f->pub.camZ = s->camZ;
	f->pub.T = s->T;
	f->pub.time = s->time;
	f->pub.rate = f->frozen ? 0.0f : s->rate;
	f->pub.lift = s->lift;
	f->pub.sway = s->sway;
	f->pub.glide = f->glide;
	f->pub.covw = f->band_covw;
	f->pub.frozen = f->frozen;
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
	f->place_seen = -1;
	f->applied = -1;
	f->a_time = -1;
	f->glide = 1.0f;
	for (int i = 0; i < OG_NHOTKEYS; i++)
		f->hk[i].id = OBS_INVALID_HOTKEY_ID;
	const char *fdt = getenv("OG_FIXED_DT"); /* host tests: a fixed frame time for every tick */
	f->forced_dt = fdt && *fdt ? atof(fdt) : 0.0;
	f->forced_dt = f->forced_dt > 0.0 && f->forced_dt <= 1.0 ? f->forced_dt : 0.0;
	const char *seed = getenv("OG_SEED"); /* host tests: a reproducible Journey */
	unsigned rng = seed && *seed ? ((unsigned)strtoul(seed, NULL, 10) | 1u)
				     : ((unsigned)(os_gettime_ns() ^ ((uintptr_t)f >> 4)) | 1u);
	og_world_init(&f->world, rng);
	og_pad_init(&f->pad);
	f->cue_rng = (rng * 2654435761u) | 1u;
	f->listen = og_listen_create();
	og_migrate(settings);
	og_update(f, settings);
	/* the first place shows at once (no grow-in from the default) */
	pthread_mutex_lock(&f->mu);
	int want = f->want;
	og_params p = f->params;
	pthread_mutex_unlock(&f->mu);
	if (want >= 0 && want < OG_NPLACES)
		f->world.place = f->world.placeB = want;
	f->world.speed = p.speed;
	f->world.growin_s = p.growin;
	f->applied = want;
	if (want == OG_JOURNEY)
		og_journey_set(&f->world, 1);
	f->a_time = p.time;
	f->a_season = p.season;
	f->a_weather = p.weather;
	f->world.time = p.time == OG_TIME_DRIFT ? 1.0f : (float)p.time;
	f->world.season = p.season;
	f->world.weather = p.weather;
	og_tblend tb;
	og_time_blend(f->world.time, &tb);
	f->night_e = tb.night;
	f->az_e = tb.az;
	og_publish(f);

	obs_enter_graphics();
	f->fx.e = og_load_effect("pixel.effect");
	if (f->fx.e && !og_pixel_textures(&f->fx)) {
		blog(LOG_ERROR, "[overgrowth] could not create the data textures");
		gs_effect_destroy(f->fx.e);
		f->fx.e = NULL;
	}
	obs_leave_graphics();

	og_register_hotkeys(f);
	proc_handler_t *ph = obs_source_get_proc_handler(source);
	proc_handler_add(ph, "void og_state(out string json)", og_proc_state, f);
	proc_handler_add(ph, "void og_feed(in string pattern)", og_proc_feed, f);
	proc_handler_add(ph, "void og_view(in string json)", og_proc_view, f);
	proc_handler_add(ph, "void og_pad(in string json)", og_proc_pad, f);
	proc_handler_add(ph, "void og_cue(in string what)", og_proc_cue, f);
	return f;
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
	gs_texrender_destroy(f->tr);
	og_pixel_textures_destroy(&f->fx);
	gs_effect_destroy(f->fx.e);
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

/* ------------------------------------------------------------------------------------------- tick */

typedef struct og_writeback_ctx {
	obs_weak_source_t *weak;
} og_writeback_ctx;

/* UI thread (where the settings are edited): the `place` setting follows a hotkey's place */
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
			const char *id = og_want_id(want);
			obs_data_t *st = obs_source_get_settings(src);
			if (id && st) {
				obs_data_set_string(st, "place", id);
				pthread_mutex_lock(&f->mu);
				f->place_seen = want;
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

/* the glide part of a computed frame */
static void og_glide_take(og_glide_part *g, const og_pixel_frame *fr)
{
	memcpy(g->pal, fr->pal, sizeof(g->pal));
	memcpy(g->sun, fr->u.sun, sizeof(g->sun));
	memcpy(g->cld, fr->u.cld, sizeof(g->cld));
	for (int k = 0; k < 3; k++)
		g->xtra012[k] = fr->u.xtra[k];
	memcpy(g->pa, fr->pa, sizeof(g->pa));
	memcpy(g->pb, fr->pb, sizeof(g->pb));
	memcpy(g->sea, fr->u.sea, sizeof(g->sea));
	memcpy(g->wx, fr->u.wx, sizeof(g->wx));
	memcpy(g->fog, fr->u.fog, sizeof(g->fog));
	g->ray = fr->u.ray;
}

/* a time / season / weather setting changed (idle: a change during a glide waits for it, see og_tick): glide
 * from the old settings' frame, recomputed every frame on the live camera (so it never goes stale, hidden or
 * not), with the stars and azimuth that were on screen */
static void og_glide_start(og_source *f)
{
	f->from_state = f->world;
	f->from_drift = f->a_time == OG_TIME_DRIFT;
	f->from_night = f->night_e;
	f->from_az = f->az_e;
	if (f->have_last)
		f->glide = 0.0f;
}

/* a band's cloud cover (CLD.x, eased in over og_band_ease and sliding with the camera) dissolves cloud by cloud
 * too: its change over the last second, in SUN.w units (the shader's cover is (SUN.w - COVW x bay) x CLD.x),
 * joins COVW. 0 with no band. */
static float og_band_covw(const og_wstate *s)
{
	if (!og_world_band_active(s))
		return 0.0f;
	/* the state one second ago: band_age runs on to OG_BAND_EASE_S + OG_BAND_SETTLE_S, so once the ease has been
	 * full a second this ease is 1 too and COVW is back at 0 before the band can end (og_journey_tick) */
	og_wstate p = *s;
	p.band_age = fmaxf(0.0f, p.band_age - OG_BAND_SETTLE_S);
	p.camZ -= p.rate * OG_BAND_SETTLE_S;
	og_frame_uniforms u0, u1;
	og_cam c0, c1;
	og_frame(s, 480, 270, &u0, &c0); /* CLD and SUN do not depend on the size */
	og_frame(&p, 480, 270, &u1, &c1);
	float cx = u0.cld[0], d = fabsf(u0.sun[3] * cx - u1.sun[3] * u1.cld[0]);
	return cx > 1e-3f ? fminf(d / cx, u0.sun[3]) : 0.0f;
}

/* applies an og_view request (graphics thread) */
static void og_apply_view(og_source *f, const og_view_req *v)
{
	og_wstate *s = &f->world;
	if (v->place >= 0) {
		og_journey_set(s, 0);
		s->place = s->placeB = v->place;
		s->band0 = OG_BAND_NONE;
		s->band1 = OG_BAND_NONE + 1;
		s->band_age = OG_BAND_EASE_S + OG_BAND_SETTLE_S;
		s->pending = -1;
		/* Journey is off now: the request is this place, so a later Journey (setting or hotkey) applies again
		 * and the old want is not re-applied over the view */
		pthread_mutex_lock(&f->mu);
		f->want = v->place;
		pthread_mutex_unlock(&f->mu);
		f->applied = v->place;
	}
	if (v->time_set)
		s->time = v->time;
	if (v->season >= 0)
		s->season = v->season;
	if (v->weather >= 0)
		s->weather = v->weather;
	if (v->t_set) {
		s->T = v->t;
		s->camZ = 300.0 + v->t * OG_BASE;
	}
	if (v->frozen >= 0)
		f->frozen = v->frozen;
	/* a view of place / time / season / weather is exact: no glide, the reference's night and azimuth. A view
	 * of t alone (the host test pins the camera with it) leaves glides and Drift's easing running. */
	if (v->place >= 0 || v->time_set || v->season >= 0 || v->weather >= 0) {
		f->glide = 1.0f;
		og_tblend tb;
		og_time_blend(s->time, &tb);
		f->night_e = tb.night;
		f->az_e = tb.az;
	}
}

static void og_tick(void *data, float seconds)
{
	og_source *f = data;
	float dt = f->forced_dt > 0.0 ? (float)f->forced_dt : seconds;
	if (!(dt >= 0.0f)) /* NaN */
		dt = 0.0f;
	dt = clampf(dt, 0.0f, 0.1f);
	og_wstate *s = &f->world;

	pthread_mutex_lock(&f->mu);
	og_params p = f->params;
	int want = f->want;
	int from_setting = want == f->place_seen;
	og_view_req view = f->view;
	f->view.set = 0;
	og_pad_in pin = f->pad_in;
	int pin_new = f->pad_in_new, c_flash = f->cue_flash, c_bloom = f->cue_bloom, c_home = f->cue_home,
	    c_keep = f->cue_keep;
	f->pad_in_new = f->cue_flash = f->cue_bloom = f->cue_home = f->cue_keep = 0;
	pthread_mutex_unlock(&f->mu);

	/* the controller: input and cues into the eased model; Keep speed moves the bend into the Speed setting in
	 * this same frame (the flight's eased speed takes the factor the bend gives up: the rate does not change) */
	if (pin_new)
		og_pad_set(&f->pad, &pin);
	if (c_home)
		og_pad_home(&f->pad);
	if (c_bloom)
		og_pad_cue_bloom(&f->pad);
	if (c_flash)
		og_pad_cue_flash(&f->pad);
	if (c_keep) {
		float m = f->pad.out.speed_mul, want_sp = p.speed * m;
		float ns = clampf(want_sp, 0.25f, 3.0f);
		if (!(ns >= 0.25f))
			ns = p.speed;
		og_pad_rebase_speed(&f->pad, want_sp / ns);
		if (s->speed_e > 0.0f)
			s->speed_e *= ns / p.speed;
		p.speed = ns;
		pthread_mutex_lock(&f->mu);
		f->params.speed = ns;
		f->speed_pending = ns; /* og_update keeps it until the writeback's update reads it back */
		pthread_mutex_unlock(&f->mu);
		og_setting_queue(f, OG_SC_SPEED, ns);
	}
	og_pad_step(&f->pad, dt, &s->pad);

	s->speed = p.speed;
	s->growin_s = p.growin;

	/* a new place request (setting or hotkey): Journey on, or a band toward the place (deferred while a
	 * band grows in, latest wins) */
	if (want != f->applied && want >= 0 && want <= OG_JOURNEY) {
		if (want == OG_JOURNEY) {
			og_journey_set(s, 1);
		} else {
			og_journey_set(s, 0);
			og_world_request_place(s, want, 0, p.growin);
		}
		f->applied = want;
		/* a place that did not come from the setting: write it back so Properties shows it */
		if (!from_setting && !os_atomic_set_long(&f->writeback_queued, 1)) {
			og_writeback_ctx *ctx = bmalloc(sizeof(*ctx));
			ctx->weak = obs_source_get_weak_source(f->self);
			obs_queue_task(OBS_TASK_UI, og_writeback_task, ctx, false);
		}
	}

	/* time / season / weather settings: glide to the new values. A change during a glide is pending (latest
	 * wins: the settings simply differ from a_*) and starts the tick after the glide ends, from the settings
	 * then fully on screen: the per-object dissolve (SEG) cannot restart from a mixed frame. */
	if ((p.time != f->a_time || p.season != f->a_season || p.weather != f->a_weather) && !(f->glide < 1.0f)) {
		og_glide_start(f);
		if (p.time != f->a_time && p.time != OG_TIME_DRIFT)
			s->time = (float)p.time; /* Drift carries on from the time on screen */
		s->season = p.season;
		s->weather = p.weather;
		f->a_time = p.time;
		f->a_season = p.season;
		f->a_weather = p.weather;
	}

	if (view.set)
		og_apply_view(f, &view);

	og_listen_out out;
	memset(&out, 0, sizeof(out));
	og_listen_tick(f->listen, dt, &out);
	if (!f->frozen) {
		og_world_drive(s, dt, fmaxf(out.gust, out.flow), out.kick, out.shimmer, p.music, p.hold);
		/* ripple speeds the shader clock a little (sway, as v0.1's sway time); the ripple spring is smooth */
		s->T += (double)dt * OG_RIPPLE_GAIN * clampf(out.ripple, 0.0f, 1.0f) * p.music;
		if (f->a_time == OG_TIME_DRIFT)
			og_time_drift(s, dt);
	}
	/* every frame, Journey or not: it ends bands and starts the pending request */
	og_journey_tick(s, dt);

	if (f->glide < 1.0f)
		f->glide = fminf(1.0f, f->glide + dt / OG_GLIDE_S);
	/* stars: Drift eases them toward the reference's snapped night value; a fixed time shows it exactly */
	og_tblend tb;
	og_time_blend(s->time, &tb);
	if (f->a_time == OG_TIME_DRIFT && !f->frozen) {
		f->night_e += (tb.night - f->night_e) * (1.0f - expf(-dt / OG_NIGHT_TAU));
		/* the azimuth: the reference jumps it at dusk -> night and night -> dawn; ease it the short way */
		float d = remainderf(tb.az - f->az_e, 6.2831853f);
		f->az_e = remainderf(f->az_e + d * (1.0f - expf(-dt / OG_AZ_TAU)), 6.2831853f);
	} else {
		f->night_e = tb.night;
		f->az_e = tb.az;
	}
	if (!isfinite(f->night_e))
		f->night_e = tb.night;
	if (!isfinite(f->az_e))
		f->az_e = tb.az;
	/* Drift: the birds, butterflies and fireflies follow the eased night (og_particles' pnight) */
	s->pnight_on = f->a_time == OG_TIME_DRIFT && !f->frozen;
	s->pnight = f->night_e;

	f->band_covw = og_band_covw(s);

	f->tick_seq++;
	og_publish(f);
}

/* ------------------------------------------------------------------------------------------- render */

/* the frame to draw at iw x ih: the world, with the glide, the eased night and azimuth, LIFT and SWAY */
static void og_build_frame(og_source *f, int iw, int ih)
{
	og_pixel_frame *fr = &f->frame;
	og_pixel_compute(&f->world, iw, ih, fr);
	fr->u.sun[0] = f->az_e;
	fr->u.sun[2] = f->night_e;
	fr->u.xtra[2] = fr->u.glow_w * f->night_e; /* the glow follows the eased night */
	if (f->a_time == OG_TIME_DRIFT && !f->frozen) {
		/* clouds the drifting cover reaches dissolve in over a second (COVW) instead of popping */
		og_tblend t0, t1;
		og_time_blend(f->world.time, &t0);
		og_time_blend(fmodf(f->world.time - 1.0f / 70.0f + 5.0f, 5.0f), &t1);
		fr->covw = fabsf(t0.cov - t1.cov);
	}
	fr->covw = fmaxf(fr->covw, f->band_covw); /* the band's cloud-cover dissolve (og_band_covw, per tick) */
	if (f->glide < 1.0f) {
		float g = f->glide, w = g * g * (3.0f - 2.0f * g);
		/* the old settings on the live camera: the glide's start and the particles' old set. Its stars, glow
		 * and azimuth are what was on screen: Drift's eased ones (still easing while Drift runs on, as they
		 * were when it started if the new time is fixed), or a fixed time's own (= from_night / from_az). */
		int live_e = f->from_drift && f->a_time == OG_TIME_DRIFT && !f->frozen;
		float nb = live_e ? f->night_e : f->from_night, azb = live_e ? f->az_e : f->from_az;
		og_wstate ps = f->world;
		ps.time = f->from_state.time;
		ps.season = f->from_state.season;
		ps.weather = f->from_state.weather;
		ps.pnight_on = f->from_drift;
		ps.pnight = nb;
		og_pixel_compute(&ps, iw, ih, &f->frame_b);
		f->frame_b.u.sun[0] = azb;
		f->frame_b.u.sun[2] = nb;
		f->frame_b.u.xtra[2] = f->frame_b.u.glow_w * nb;
		og_glide_part live;
		og_glide_take(&live, &f->frame_b);
		const og_glide_part *a = &live;
		for (int i = 0; i < OG_NRAMPS * OG_RAMP; i++)
			for (int c = 0; c < 3; c++)
				fr->pal[i][c] = lerpf(a->pal[i][c], fr->pal[i][c], w);
		for (int k = 0; k < 4; k++) {
			if (k < 3) /* cover (sun[3]) and the cloud styles: the shader dissolves old into new (CLDB, COVB) */
				fr->u.sun[k] = lerpf(a->sun[k], fr->u.sun[k], w);
			fr->u.wx[k] = lerpf(a->wx[k], fr->u.wx[k], w);
		}
		memcpy(fr->cldb, a->cld, sizeof(fr->cldb));
		fr->covb = a->sun[3];
		for (int k = 0; k < 3; k++)
			fr->u.xtra[k] = lerpf(a->xtra012[k], fr->u.xtra[k], w);
		/* seasonParams (fern, flower and grass amounts): the shader switches them object by object (SPA/SPB) */
		og_pixel_season_params(a->pa, fr->spa);
		og_pixel_season_params(a->pb, fr->spb);
		/* the season uniforms: the shader takes the old or the new set per object (its hash against SEG) */
		memcpy(fr->seb, a->sea, sizeof(fr->seb));
		fr->seg = w;
		/* particles cross-fade: the old settings' set (on the live camera) thins out as the new one fills in */
		static float xpt[OG_NPART][4], xpf[OG_NPART][4];
		fr->np = og_particles_crossfade_ids((const float(*)[4])f->frame_b.pt, (const float(*)[4])f->frame_b.pf,
						    f->frame_b.pid, f->frame_b.np, (const float(*)[4])fr->pt,
						    (const float(*)[4])fr->pf, fr->pid, fr->np, w, xpt, xpf);
		memcpy(fr->pt, xpt, sizeof(xpt));
		memcpy(fr->pf, xpf, sizeof(xpf));
		fr->u.fog[0] = lerpf(a->fog[0], fr->u.fog[0], w);
		fr->u.fog[1] = lerpf(a->fog[1], fr->u.fog[1], w);
		fr->u.ray = lerpf(a->ray, fr->u.ray, w);
	}
	f->have_last = 1;
	fr->lift = f->world.lift;
	fr->sway = f->world.sway;
	int nb = 0, nf = 0;
	for (int i = 0; i < fr->np && i < OG_NPART; i++) {
		int on = fr->pt[i][0] >= 0.0f && fr->pt[i][0] < (float)iw && fr->pt[i][1] >= 0.0f && fr->pt[i][1] < (float)ih;
		nb += on && fr->pt[i][3] == 0.0f;
		nf += on && fr->pt[i][3] == 2.0f;
	}
	pthread_mutex_lock(&f->mu);
	f->pub.nbf = nb + nf;
	f->pub.nb = nb;
	f->pub.nf = nf;
	pthread_mutex_unlock(&f->mu);
}

static void og_render(void *data, gs_effect_t *unused)
{
	(void)unused;
	og_source *f = data;
	if (!f->fx.e)
		return; /* compile failed (logged at create): draw nothing */
	/* the size get_width reports (set by update), so a resize never draws at the old size */
	int w = (int)os_atomic_load_long(&f->width), h = (int)os_atomic_load_long(&f->height);
	int iw = (int)os_atomic_load_long(&f->iwidth), ih = (int)os_atomic_load_long(&f->iheight);
	if (w <= 0 || h <= 0 || iw <= 0 || ih <= 0)
		return;
	if (!f->tr) {
		f->tr = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
		if (!f->tr)
			return;
	}

	/* one Draw per OBS frame, however many times the source is drawn; a new pixel size draws at once */
	if (!f->drawn_once || f->drawn_seq != f->tick_seq || f->tw != iw || f->th != ih) {
		og_build_frame(f, iw, ih);
		gs_texrender_reset(f->tr);
		gs_blend_state_push();
		gs_enable_blending(false);
		enum gs_cull_mode cull = gs_get_cull_mode();
		gs_set_cull_mode(GS_NEITHER);
		if (gs_texrender_begin(f->tr, (uint32_t)iw, (uint32_t)ih)) {
			gs_ortho(0.0f, (float)iw, 0.0f, (float)ih, -100.0f, 100.0f);
			og_pixel_upload(&f->fx, &f->frame, iw, ih);
			while (gs_effect_loop(f->fx.e, "Draw"))
				gs_draw_sprite(NULL, 0, (uint32_t)iw, (uint32_t)ih);
			gs_texrender_end(f->tr);
			f->drawn_seq = f->tick_seq;
			f->drawn_once = 1;
			f->tw = iw;
			f->th = ih;
		}
		gs_set_cull_mode(cull);
		gs_blend_state_pop();
	}

	gs_texture_t *img = gs_texrender_get_texture(f->tr);
	if (!img || !f->drawn_once)
		return;
	gs_effect_t *e = f->fx.e;
	gs_eparam_t *pi = gs_effect_get_param_by_name(e, "image");
	if (pi)
		gs_effect_set_texture(pi, img);
	og_pixel_set_v2(e, "outSize", (float)w, (float)h);
	og_pixel_set_v2(e, "inSize", (float)f->tw, (float)f->th);
	while (gs_effect_loop(e, "Upscale"))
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
	.video_tick = og_tick,
	.video_render = og_render,
	.get_width = og_width,
	.get_height = og_height,
};
