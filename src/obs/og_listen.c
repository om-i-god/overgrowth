/* Recur — listening. See og_listen.h. The hook pattern (capture callback, weak reference, periodic
 * rehook) is Understory's (src/obs/plugin.c). */
#include "obs/og_listen.h"
#include "core/og_audio.h"
#include <util/bmem.h>
#include <util/threading.h>
#include <math.h>
#include <string.h>

#define T_(s) obs_module_text(s)
#define OG_LISTEN_RATE 48000
#define OG_LISTEN_LOOKUP_S 1.0 /* unhooked: look the name up again this often (the source may appear later) */
#define OG_LISTEN_CHECK_S 0.25 /* hooked: check the source has not been removed this often */
#define OG_TAU_F 6.28318530717958647692f

struct og_listen {
	pthread_mutex_t mu;        /* guards everything below except an/flow/synth (video thread only) */
	char *seen;                /* the audio_source setting last read */
	char *name;                /* the name to hook (follows a rename of the hooked source) */
	int dirty;                 /* name changed: look it up at the next tick */
	obs_weak_source_t *weak;   /* the hooked source */
	double since_check;
	float sens, gain[3];
	volatile long feeding;     /* a synthetic pattern plays (real audio is ignored meanwhile) */

	og_analyzer *an;           /* push: any thread; update/reset: video thread */
	og_flow flow;              /* video thread */
	/* the synthetic 120 BPM pattern (video thread) */
	double syn_t, syn_acc;
	float syn_ph, syn_lp;
	unsigned syn_rng;
};

/* ------------------------------------------------------------------------------------------- hooking */

static void og_listen_audio_cb(void *param, obs_source_t *source, const struct audio_data *ad, bool muted)
{
	(void)source;
	og_listen *l = param;
	if (muted || !ad || !ad->data[0] || ad->frames == 0 || os_atomic_load_long(&l->feeding))
		return;
	struct obs_audio_info oai;
	int rate = obs_get_audio_info(&oai) ? (int)oai.samples_per_sec : OG_LISTEN_RATE;
	const float *L = (const float *)ad->data[0];
	const float *R = ad->data[1] ? (const float *)ad->data[1] : NULL;
	og_analyzer_push(l->an, L, R, (int)ad->frames, rate);
}

/* mu held */
static void og_listen_unhook(og_listen *l)
{
	if (!l->weak)
		return;
	obs_source_t *s = obs_weak_source_get_source(l->weak);
	if (s) {
		obs_source_remove_audio_capture_callback(s, og_listen_audio_cb, l);
		obs_source_release(s);
	}
	obs_weak_source_release(l->weak);
	l->weak = NULL;
}

/* mu held: hook the named source (no change when it is the one already hooked) */
static void og_listen_hook(og_listen *l)
{
	obs_source_t *s = l->name && *l->name ? obs_get_source_by_name(l->name) : NULL;
	/* the default names OBS's desktop audio, which is called something else in other languages:
	 * fall back to the desktop audio channel itself */
	if (!s && l->name && !strcmp(l->name, "Desktop Audio"))
		s = obs_get_output_source(1);
	if (s && (obs_source_removed(s) || !(obs_source_get_output_flags(s) & OBS_SOURCE_AUDIO))) {
		obs_source_release(s);
		s = NULL;
	}
	if (s && l->weak && obs_weak_source_references_source(l->weak, s)) {
		obs_source_release(s);
		return;
	}
	og_listen_unhook(l);
	if (s) {
		obs_source_add_audio_capture_callback(s, og_listen_audio_cb, l);
		l->weak = obs_source_get_weak_source(s);
		obs_source_release(s);
	}
}

/* mu held: 1 while the hooked source is alive and not removed */
static int og_listen_alive(og_listen *l)
{
	obs_source_t *s = l->weak ? obs_weak_source_get_source(l->weak) : NULL;
	int ok = s && !obs_source_removed(s);
	obs_source_release(s);
	return ok;
}

/* ------------------------------------------------------------------------------------------- lifecycle */

og_listen *og_listen_create(void)
{
	og_listen *l = bzalloc(sizeof(*l));
	pthread_mutex_init(&l->mu, NULL);
	l->an = og_analyzer_create();
	og_flow_reset(&l->flow);
	l->sens = l->gain[0] = l->gain[1] = l->gain[2] = 1.0f;
	l->seen = bstrdup("");
	l->name = bstrdup("");
	l->syn_rng = 0x2545F491u;
	return l;
}

void og_listen_destroy(og_listen *l)
{
	if (!l)
		return;
	pthread_mutex_lock(&l->mu);
	og_listen_unhook(l); /* after this no audio callback runs or starts with `l` */
	pthread_mutex_unlock(&l->mu);
	og_analyzer_destroy(l->an);
	pthread_mutex_destroy(&l->mu);
	bfree(l->seen);
	bfree(l->name);
	bfree(l);
}

void og_listen_defaults(obs_data_t *st)
{
	obs_data_set_default_string(st, "audio_source", "Desktop Audio");
	obs_data_set_default_double(st, "audio_sens", 1.0);
	obs_data_set_default_double(st, "audio_bass", 1.0);
	obs_data_set_default_double(st, "audio_mid", 1.0);
	obs_data_set_default_double(st, "audio_high", 1.0);
}

static bool og_listen_add_source(void *param, obs_source_t *s)
{
	obs_property_t *list = param;
	if (obs_source_get_output_flags(s) & OBS_SOURCE_AUDIO) {
		const char *name = obs_source_get_name(s);
		if (name && *name)
			obs_property_list_add_string(list, name, name);
	}
	return true;
}

void og_listen_properties(obs_properties_t *props)
{
	obs_properties_t *g = obs_properties_create();
	obs_property_t *p = obs_properties_add_list(g, "audio_source", T_("AudioSource"), OBS_COMBO_TYPE_EDITABLE,
						    OBS_COMBO_FORMAT_STRING);
	obs_property_list_add_string(p, T_("AudioSource.None"), "");
	obs_enum_sources(og_listen_add_source, p);
	obs_property_set_long_description(p, T_("AudioSource.Help"));
	obs_properties_add_float_slider(g, "audio_sens", T_("Audio.Sensitivity"), 0.0, 2.0, 0.01);
	obs_properties_add_float_slider(g, "audio_bass", T_("Audio.Bass"), 0.0, 2.0, 0.01);
	obs_properties_add_float_slider(g, "audio_mid", T_("Audio.Mid"), 0.0, 2.0, 0.01);
	obs_properties_add_float_slider(g, "audio_high", T_("Audio.High"), 0.0, 2.0, 0.01);
	obs_properties_add_group(props, "grp_Audio", T_("Group.Audio"), OBS_GROUP_NORMAL, g);
}

static float og_listen_gain(obs_data_t *st, const char *k)
{
	float v = (float)obs_data_get_double(st, k);
	return isfinite(v) ? (v < 0.0f ? 0.0f : v > 2.0f ? 2.0f : v) : 1.0f;
}

void og_listen_settings(og_listen *l, obs_data_t *st)
{
	const char *name = obs_data_get_string(st, "audio_source");
	pthread_mutex_lock(&l->mu);
	if (strcmp(l->seen, name) != 0) {
		bfree(l->seen);
		l->seen = bstrdup(name);
		bfree(l->name);
		l->name = bstrdup(name);
		l->dirty = 1;
	}
	l->sens = og_listen_gain(st, "audio_sens");
	l->gain[0] = og_listen_gain(st, "audio_bass");
	l->gain[1] = og_listen_gain(st, "audio_mid");
	l->gain[2] = og_listen_gain(st, "audio_high");
	pthread_mutex_unlock(&l->mu);
}

int og_listen_feed(og_listen *l, const char *pattern)
{
	if (pattern && !strcmp(pattern, "kick120")) {
		os_atomic_set_long(&l->feeding, 1);
		return 1;
	}
	if (pattern && !strcmp(pattern, "off")) {
		os_atomic_set_long(&l->feeding, 0);
		return 1;
	}
	return 0;
}

/* ------------------------------------------------------------------------------------------- tick */

static float og_listen_noise(og_listen *l)
{
	l->syn_rng = l->syn_rng * 1664525u + 1013904223u;
	return (float)(l->syn_rng >> 8) * (2.0f / 16777216.0f) - 1.0f;
}

/* `dt` seconds of a 120 BPM bar: a pitch-swept kick on every beat, a noise snare on 2 and 4, a high-passed
 * noise hat on the off-beats, over a quiet tone (the signals of the analyser's own drum tests) */
static void og_listen_synth(og_listen *l, float dt)
{
	float buf[1024];
	l->syn_acc += (double)dt * OG_LISTEN_RATE;
	int n = (int)l->syn_acc;
	l->syn_acc -= n;
	if (n > 16384)
		n = 16384;
	while (n > 0) {
		int m = n < 1024 ? n : 1024;
		for (int i = 0; i < m; i++) {
			double t = l->syn_t;
			float bt = (float)fmod(t, 0.5);
			float x = 0.02f * sinf(OG_TAU_F * 330.0f * (float)fmod(t, 1.0));
			l->syn_ph += (50.0f + 110.0f * expf(-bt * 35.0f)) / OG_LISTEN_RATE;
			if (l->syn_ph > 1.0f)
				l->syn_ph -= 1.0f;
			x += 0.9f * expf(-bt * 9.0f) * sinf(OG_TAU_F * l->syn_ph);
			if (t >= 0.5) {
				float sb = (float)fmod(t - 0.5, 1.0);
				x += 0.5f * expf(-sb * 20.0f) * og_listen_noise(l);
			}
			if (t >= 0.25) {
				float hb = (float)fmod(t - 0.25, 0.5), nz = og_listen_noise(l);
				l->syn_lp += 0.7f * (nz - l->syn_lp);
				x += 0.3f * expf(-hb * 70.0f) * (nz - l->syn_lp);
			}
			buf[i] = x;
			l->syn_t += 1.0 / OG_LISTEN_RATE;
			if (l->syn_t >= 2000.0) /* whole bars: the pattern continues seamlessly */
				l->syn_t -= 2000.0;
		}
		og_analyzer_push(l->an, buf, NULL, m, OG_LISTEN_RATE);
		n -= m;
	}
}

static float og_listen_unit(float v)
{
	/* below 1e-4 is rest: decays reach exactly 0 soon after the sound stops, so the dock can go idle */
	return isfinite(v) ? (v < 1e-4f ? 0.0f : v > 1.0f ? 1.0f : v) : 0.0f;
}

void og_listen_tick(og_listen *l, float dt, og_listen_out *out)
{
	if (!(dt > 0.0f))
		dt = 0.0f;
	pthread_mutex_lock(&l->mu);
	l->since_check += dt;
	/* a new name hooks at once; a hooked source is checked for removal, a missing one looked up again */
	int due = l->since_check >= (l->weak ? OG_LISTEN_CHECK_S : OG_LISTEN_LOOKUP_S);
	if (l->dirty || due) {
		l->since_check = 0;
		if (l->weak && !og_listen_alive(l))
			og_listen_unhook(l); /* removed: values glide to 0 as no samples arrive */
		if (l->dirty || (!l->weak && *l->name))
			og_listen_hook(l);
		l->dirty = 0;
	}
	float sens = l->sens, g[3] = {l->gain[0], l->gain[1], l->gain[2]};
	pthread_mutex_unlock(&l->mu);

	if (os_atomic_load_long(&l->feeding))
		og_listen_synth(l, dt);
	og_audio a;
	og_analyzer_update(l->an, dt > 0.0f ? dt : 1.0f / 60.0f, sens, g[0], g[1], g[2], &a);
	og_flow_update(&l->flow, &a, dt > 0.0f ? dt : 1.0f / 60.0f, dt > 0.0f ? dt : 1.0f / 60.0f);

	og_listen_out o;
	o.active = og_listen_unit(a.active);
	o.level = og_listen_unit(a.level);
	o.bass = og_listen_unit(a.bass);
	o.mid = og_listen_unit(a.mid);
	o.high = og_listen_unit(a.high);
	o.kick = og_listen_unit(a.kick);
	o.snare = og_listen_unit(a.snare);
	o.hat = og_listen_unit(a.hat);
	/* flow signals idle above 0 in silence; scaled by `active` they rest at 0 with no sound at all */
	o.flow = og_listen_unit(a.flow * o.active);
	o.gust = og_listen_unit(a.gust * o.active);
	o.ripple = og_listen_unit(a.ripple * o.active);
	o.shimmer = og_listen_unit(a.shimmer * o.active);
	*out = o;
}
