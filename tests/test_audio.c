/* og_audio tests, ported from Understory's test_core.c: silence, beats, low bands, kick/snare/hat detection
 * on synthetic signals (and not on pads / plucked notes), NaN input, and the flow springs (smooth, quick
 * rise, idle > 0 in silence, settle at low frame rates, NaN-safe). */
#include "check.h"
#include "core/og_audio.h"
#include <math.h>
#include <stdint.h>
#include <string.h>

#define OG_TAU 6.28318530717958647692f

/* PCG32, as Understory's us_rng (the drum patterns' noise must match the original tests) */
typedef struct {
	uint64_t state, inc;
} t_rng;
static uint32_t t_rng_u32(t_rng *r)
{
	uint64_t old = r->state;
	r->state = old * 6364136223846793005ULL + (r->inc | 1u);
	uint32_t xs = (uint32_t)(((old >> 18u) ^ old) >> 27u);
	uint32_t rot = (uint32_t)(old >> 59u);
	return (xs >> rot) | (xs << ((-rot) & 31));
}
static void t_rng_seed(t_rng *r, uint64_t seed)
{
	r->state = 0;
	r->inc = (seed << 1u) | 1u;
	t_rng_u32(r);
	r->state += seed * 0x9E3779B97F4A7C15ULL;
	t_rng_u32(r);
}
static float t_rand(t_rng *r) { return (t_rng_u32(r) >> 8) * (1.0f / 16777216.0f); }
static float t_randr(t_rng *r, float a, float b) { return a + (b - a) * t_rand(r); }

static void test_audio(void)
{
	og_analyzer *an = og_analyzer_create();
	og_audio a;
	float L[800], R[800];
	/* silence */
	memset(L, 0, sizeof(L));
	for (int i = 0; i < 60; i++) {
		og_analyzer_push(an, L, L, 800, 48000);
		og_analyzer_update(an, 1.0f / 60, 1, 1, 1, 1, &a);
	}
	CHECK(a.level < 0.05f && a.beat == 0, "silence not silent: lvl %.2f", a.level);
	CHECK(a.silence > 0.5f, "silence timer %.2f", a.silence);
	/* periodic kick at 2 Hz for 4 s: expect beats and bass */
	int beats = 0;
	float maxbass = 0;
	double t = 0;
	for (int f = 0; f < 240; f++) {
		for (int i = 0; i < 800; i++) {
			float bt = fmodf((float)t, 0.5f);
			L[i] = R[i] = 0.8f * expf(-bt * 10) * sinf(OG_TAU * 55.0f * (float)t) + 0.01f * sinf((float)t * 3000);
			t += 1.0 / 48000;
		}
		og_analyzer_push(an, L, R, 800, 48000);
		og_analyzer_update(an, 1.0f / 60, 1, 1, 1, 1, &a);
		beats += a.beat;
		if (a.bass > maxbass) maxbass = a.bass;
	}
	CHECK(beats >= 5 && beats <= 12, "expected ~8 beats in 4 s, got %d", beats);
	CHECK(maxbass > 0.5f, "bass never rose: %.2f", maxbass);
	og_analyzer_destroy(an);
}

/* the narrow lowest log bands must follow a low tone switching on and off (not sit stuck at a constant) */
static void test_low_bands(void)
{
	og_analyzer *an = og_analyzer_create();
	og_audio a;
	float L[800];
	double t = 0;
	float on[4] = {0}, off[4] = {0};
	for (int f = 0; f < 600; f++) {
		int tone = (f / 60) % 2; /* 1 s on, 1 s off */
		for (int i = 0; i < 800; i++) {
			L[i] = 0.05f * sinf(OG_TAU * 2000.0f * (float)t) +
			       (tone ? 0.6f * sinf(OG_TAU * 38.0f * (float)t) : 0.0f);
			t += 1.0 / 48000;
		}
		og_analyzer_push(an, L, L, 800, 48000);
		og_analyzer_update(an, 1.0f / 60, 1, 1, 1, 1, &a);
		if (f >= 240 && f % 60 >= 40)
			for (int b = 0; b < 4; b++)
				(tone ? on : off)[b] += a.bands[b] / 100.0f;
	}
	for (int b = 0; b < 4; b++)
		CHECK(on[b] - off[b] > 0.25f, "band %d doesn't follow a 38 Hz tone: on %.2f off %.2f", b, on[b], off[b]);
	og_analyzer_destroy(an);
}

/* feeds a 6 s pattern and counts which drums the analyzer reports */
typedef enum { PAT_KICKS, PAT_SNARES, PAT_HATS, PAT_PAD, PAT_NOTES, PAT_NAN } pat_kind;
static void count_drums(pat_kind kind, int *nk, int *ns, int *nh)
{
	og_analyzer *an = og_analyzer_create();
	og_audio a;
	float L[800];
	t_rng rng;
	t_rng_seed(&rng, 11);
	double t = 0;
	*nk = *ns = *nh = 0;
	float lp = 0, ph = 0;
	for (int f = 0; f < 360; f++) {
		for (int i = 0; i < 800; i++) {
			float bt = (float)fmod(t, 0.5); /* a hit every half second */
			float x = 0.02f * sinf(OG_TAU * 330.0f * (float)t); /* quiet bed so the mix is never empty */
			if (kind == PAT_KICKS) {
				ph += (50.0f + 110.0f * expf(-bt * 35.0f)) / 48000.0f;
				x += 0.9f * expf(-bt * 9.0f) * sinf(OG_TAU * ph);
			} else if (kind == PAT_SNARES) {
				x += 0.5f * expf(-bt * 20.0f) * t_randr(&rng, -1, 1);
			} else if (kind == PAT_HATS) {
				float n = t_randr(&rng, -1, 1);
				lp += 0.7f * (n - lp);
				x += 0.3f * expf(-bt * 70.0f) * (n - lp);
			} else if (kind == PAT_PAD) {
				x += 0.3f * (0.5f + 0.5f * sinf((float)t * 0.7f)) * sinf(OG_TAU * 220.0f * (float)t);
			} else if (kind == PAT_NOTES) {
				static const float notes[4] = {523.3f, 659.3f, 784.0f, 1046.5f};
				float fr = notes[(int)(t / 0.5) & 3];
				x += 0.4f * expf(-bt * 4.0f) * sinf(OG_TAU * fr * (float)t);
			} else if (kind == PAT_NAN) {
				x = (i % 97 == 0) ? NAN : (i % 89 == 0 ? INFINITY : x);
			}
			L[i] = x;
			t += 1.0 / 48000;
		}
		og_analyzer_push(an, L, L, 800, 48000);
		og_analyzer_update(an, 1.0f / 60, 1, 1, 1, 1, &a);
		if (f >= 60) { /* let it settle for a second */
			*nk += a.kick_hit;
			*ns += a.snare_hit;
			*nh += a.hat_hit;
		}
		if (kind == PAT_NAN) {
			int finite = isfinite(a.level) && isfinite(a.bass) && isfinite(a.kick) && isfinite(a.bands[5]);
			CHECK(finite, "NaN/inf input leaked into the features at frame %d", f);
			if (!finite)
				break;
		}
	}
	og_analyzer_destroy(an);
}

static void test_drums(void)
{
	int k, s, h;
	/* 5 s after settling = 10 hits */
	count_drums(PAT_KICKS, &k, &s, &h);
	CHECK(k >= 9 && k <= 11 && s <= 1 && h <= 1, "kicks: kick %d snare %d hat %d (want ~10/0/0)", k, s, h);
	count_drums(PAT_SNARES, &k, &s, &h);
	CHECK(s >= 8 && s <= 11 && k <= 1, "snares: kick %d snare %d hat %d (want ~0/10/any)", k, s, h);
	count_drums(PAT_HATS, &k, &s, &h);
	CHECK(h >= 8 && h <= 11 && k == 0 && s <= 1, "hats: kick %d snare %d hat %d (want 0/0/10)", k, s, h);
	count_drums(PAT_PAD, &k, &s, &h);
	CHECK(k + s + h == 0, "a swelling pad read as drums: kick %d snare %d hat %d", k, s, h);
	count_drums(PAT_NOTES, &k, &s, &h);
	CHECK(s + h <= 1 && k == 0, "plucked notes read as drums: kick %d snare %d hat %d", k, s, h);
	count_drums(PAT_NAN, &k, &s, &h);
}

/* ---- og_flow: momentum signals ---- */
#define FDT (1.0f / 60.0f)
static float *flow_sig(og_audio *a, int k)
{
	return k == 0 ? &a->flow : k == 1 ? &a->gust : k == 2 ? &a->ripple : &a->shimmer;
}
static const char *flow_name[4] = {"flow", "gust", "ripple", "shimmer"};

/* strong drums on every 15th frame, decaying x0.8/frame; everything loud */
static void hot_input(og_audio *a, int f)
{
	float env = powf(0.8f, (float)(f % 15));
	memset(a, 0, sizeof(*a));
	a->level = 1;
	a->onset = env;
	a->kick = a->snare = a->hat = env;
	a->sub = a->bass = a->lowmid = a->mid = a->high = a->air = 1;
	a->kick_hit = a->snare_hit = a->hat_hit = a->beat = (f % 15) == 0;
	a->swell = 1;
	a->width = 0.5f;
	a->active = 1;
}

/* runs `frames` of hot input; returns per-signal peaks; checks the per-frame step limit */
static void flow_hot_run(og_flow *f, int frames, float sim_dt, float peak[4], float at18[4], int *step_fail)
{
	float prev[4] = {0};
	for (int i = 0; i < frames; i++) {
		og_audio a;
		hot_input(&a, i);
		og_flow_update(f, &a, FDT, sim_dt);
		for (int k = 0; k < 4; k++) {
			float v = *flow_sig(&a, k);
			if (i > 0 && fabsf(v - prev[k]) > 0.15f + 1e-5f)
				(*step_fail)++;
			if (v > peak[k])
				peak[k] = v;
			if (i == 18)
				at18[k] = v;
			prev[k] = v;
		}
		CHECK(a.gust_dir >= -1 && a.gust_dir <= 1, "gust_dir %f out of range", a.gust_dir);
	}
}

static void test_flow_smooth_hot(void)
{
	og_flow f;
	og_flow_reset(&f);
	float peak[4] = {0}, at18[4] = {0};
	int steps = 0;
	flow_hot_run(&f, 8 * 60, FDT, peak, at18, &steps);
	CHECK(steps == 0, "flow signals stepped > 0.15 in one frame %d times", steps);
	for (int k = 0; k < 4; k++)
		CHECK(peak[k] > 0.4f, "%s never rose on a loud hot mix: peak %.2f", flow_name[k], peak[k]);
}

static void test_flow_rise(void)
{
	og_flow f;
	og_flow_reset(&f);
	float peak[4] = {0}, at18[4] = {0};
	int steps = 0;
	flow_hot_run(&f, 8 * 60, FDT, peak, at18, &steps);
	for (int k = 0; k < 4; k++)
		CHECK(at18[k] >= 0.6f * peak[k], "%s too slow: %.2f at 0.3 s vs peak %.2f", flow_name[k], at18[k],
		      peak[k]);
}

static void test_flow_silence_idle(void)
{
	og_flow f;
	og_flow_reset(&f);
	float peak[4] = {0}, at18[4] = {0};
	int steps = 0;
	flow_hot_run(&f, 8 * 60, FDT, peak, at18, &steps);
	og_audio a;
	memset(&a, 0, sizeof(a));
	og_flow_update(&f, &a, FDT, FDT);
	double d0 = a.drift, dprev = a.drift;
	int stuck = 0;
	for (int i = 0; i < 6 * 60; i++) {
		memset(&a, 0, sizeof(a));
		og_flow_update(&f, &a, FDT, FDT);
		if (!(a.drift > dprev))
			stuck++;
		dprev = a.drift;
	}
	for (int k = 0; k < 4; k++) {
		float v = *flow_sig(&a, k);
		CHECK(v > 0 && v <= 0.15f, "%s after 6 s silence = %.3f (want gentle idle in (0, 0.15])", flow_name[k], v);
	}
	CHECK(a.drift - d0 >= 0.2 * 6 - 1e-3, "drift advanced only %.3f in 6 s of silence", a.drift - d0);
	CHECK(stuck == 0, "drift stood still on %d silent frames", stuck);
}

/* at low frame rates (a struggling machine: OBS hands the engine up to 0.1 s per frame) the springs must still
 * settle to idle in silence, never ring frame to frame */
static void test_flow_low_fps_settles(void)
{
	const float dts[3] = {1.0f / 30, 1.0f / 12, 0.1f};
	for (int di = 0; di < 3; di++) {
		float dt = dts[di];
		og_flow f;
		og_flow_reset(&f);
		og_audio a;
		int n = (int)(4.0f / dt);
		for (int i = 0; i < n; i++) {
			hot_input(&a, i);
			og_flow_update(&f, &a, dt, dt);
		}
		float prev[4] = {0};
		int flips = 0;
		for (int i = 0; i < n; i++) {
			memset(&a, 0, sizeof(a));
			og_flow_update(&f, &a, dt, dt);
			for (int k = 0; k < 4; k++) {
				float v = *flow_sig(&a, k);
				if (i > n / 2 && fabsf(v - prev[k]) > 0.02f)
					flips++;
				prev[k] = v;
			}
		}
		for (int k = 0; k < 4; k++) {
			float v = *flow_sig(&a, k);
			CHECK(v > 0 && v <= 0.15f, "dt %.3f: %s after 4 s silence = %.3f (want settled idle)", dt, flow_name[k], v);
		}
		CHECK(flips == 0, "dt %.3f: springs still moving %d times in the last 2 s of silence (ringing)", dt, flips);
	}
}

static void test_flow_slow_speed(void)
{
	og_flow f;
	og_flow_reset(&f);
	float peak[4] = {0}, at18[4] = {0}, prevd = -1;
	int steps = 0, stuck = 0;
	for (int i = 0; i < 4 * 60; i++) {
		og_audio a;
		hot_input(&a, i);
		og_flow_update(&f, &a, FDT, 0.2f * FDT);
		if (!(a.drift > prevd))
			stuck++;
		prevd = (float)a.drift;
		float v = a.flow;
		if (v > peak[0])
			peak[0] = v;
		if (i == 18)
			at18[0] = v;
	}
	(void)steps;
	CHECK(stuck == 0, "drift stalled at Speed x0.2 on %d frames", stuck);
	CHECK(at18[0] >= 0.6f * peak[0], "flow slowed by the Speed macro: %.2f at 0.3 s vs peak %.2f", at18[0], peak[0]);
}

static void test_flow_nan(void)
{
	og_flow f;
	og_flow_reset(&f);
	int bad = 0;
	for (int i = 0; i < 120; i++) {
		og_audio a;
		hot_input(&a, i);
		if (i < 60) {
			float junk = (i & 1) ? NAN : INFINITY;
			a.level = a.onset = a.kick = a.snare = a.hat = junk;
			a.sub = a.bass = a.lowmid = a.mid = a.high = a.air = a.width = -junk;
		}
		og_flow_update(&f, &a, FDT, FDT);
		for (int k = 0; k < 4; k++) {
			float v = *flow_sig(&a, k);
			if (!isfinite(v) || v < 0 || v > 1)
				bad++;
		}
		if (!isfinite(a.gust_dir) || a.gust_dir < -1 || a.gust_dir > 1 || !isfinite(a.drift))
			bad++;
	}
	CHECK(bad == 0, "non-finite audio leaked into flow outputs %d times", bad);
}


/* the analyser keeps gliding to 0 when the feed stops (a removed audio source): no fresh samples -> every
 * envelope decays, active eases out */
static void test_feed_stops(void)
{
	og_analyzer *an = og_analyzer_create();
	og_audio a;
	float L[800];
	double t = 0;
	float maxkick = 0;
	for (int f = 0; f < 180; f++) {
		for (int i = 0; i < 800; i++) {
			float bt = (float)fmod(t, 0.5);
			L[i] = 0.02f * sinf(OG_TAU * 330.0f * (float)t) + 0.9f * expf(-bt * 9.0f) * sinf(OG_TAU * 55.0f * (float)t);
			t += 1.0 / 48000;
		}
		og_analyzer_push(an, L, NULL, 800, 48000);
		og_analyzer_update(an, 1.0f / 60, 1, 1, 1, 1, &a);
		if (a.kick > maxkick)
			maxkick = a.kick;
	}
	CHECK(maxkick > 0.3f && a.active > 0.5f, "kicks never registered: kick %.2f active %.2f", maxkick, a.active);
	for (int f = 0; f < 6 * 60; f++)
		og_analyzer_update(an, 1.0f / 60, 1, 1, 1, 1, &a);
	CHECK(a.kick < 0.01f && a.bass < 0.01f && a.level < 0.01f && a.active < 0.05f,
	      "feed stopped but values held: kick %.3f bass %.3f level %.3f active %.3f", a.kick, a.bass, a.level, a.active);
	og_analyzer_reset(an);
	og_analyzer_update(an, 1.0f / 60, 1, 1, 1, 1, &a);
	CHECK(a.kick == 0 && a.level == 0 && a.active == 0, "reset left values");
	og_analyzer_destroy(an);
}

int main(void)
{
	test_audio();
	test_low_bands();
	test_drums();
	test_feed_stops();
	test_flow_smooth_hot();
	test_flow_rise();
	test_flow_silence_idle();
	test_flow_low_fps_settles();
	test_flow_slow_speed();
	test_flow_nan();
	if (fails) {
		printf("%d failure(s)\n", fails);
		return 1;
	}
	printf("audio: all passed\n");
	return 0;
}
