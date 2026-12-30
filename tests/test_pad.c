/* og_pad tests: the controller's eased model — follow / home times, rest, bounds, bloom decay, Home and the
 * per-step rate bound under random input. */
#include <locale.h>
#include <stdlib.h>
#include "check.h"
#include "core/og_pad.h"
#include <math.h>
#include <string.h>

static const float DT = 1.0f / 60;

static void run(og_pad *p, float secs, og_pad_out *o)
{
	int n = (int)(secs * 60 + 0.5f);
	for (int i = 0; i < n; i++)
		og_pad_step(p, DT, o);
}

static float rate_mul(const og_pad_out *o) { return o->speed_mul * (1.0f + OG_PAD_SURGE_GAIN * o->surge); }

static void pad_follow_and_home(void)
{
	static const struct {
		og_pad_in in;
		int ch; /* 0 steer_x, 1 steer_y, 2 look */
		float sign;
	} C[] = {{{1, 0, 0, 0, 0, 0}, 0, 1},  {{-1, 0, 0, 0, 0, 0}, 0, -1}, {{0, 1, 0, 0, 0, 0}, 1, 1},
		 {{0, -1, 0, 0, 0, 0}, 1, -1}, {{0, 0, 1, 0, 0, 0}, 2, 1},   {{0, 0, -1, 0, 0, 0}, 2, -1}};
	for (unsigned k = 0; k < sizeof(C) / sizeof(C[0]); k++) {
		og_pad p;
		og_pad_out o;
		og_pad_init(&p);
		og_pad_set(&p, &C[k].in);
		/* each axis reaches 90 % within its own bound (OG_PAD_T90_*) */
		float t90 = C[k].ch == 0 ? OG_PAD_T90_X : C[k].ch == 1 ? OG_PAD_T90_Y : OG_PAD_T90_LOOK;
		run(&p, t90, &o);
		float v = C[k].ch == 0 ? o.steer_x : C[k].ch == 1 ? o.steer_y : o.look;
		CHECK(v * C[k].sign >= 0.9f, "case %u: after %.2f s at %.3f of full (want >= 0.9)", k, t90, v * C[k].sign);
		run(&p, 1.0f, &o);
		og_pad_in z = {0};
		og_pad_set(&p, &z);
		run(&p, 0.75f, &o);
		v = C[k].ch == 0 ? o.steer_x : C[k].ch == 1 ? o.steer_y : o.look;
		CHECK(fabsf(v) <= 0.05f, "case %u: 0.75 s after release at %.3f (want <= 0.05)", k, v);
	}
	/* the speed bend follows the same way (log space) and springs back */
	og_pad p;
	og_pad_out o;
	og_pad_init(&p);
	CHECK(OG_PAD_T90_X <= 0.12f, "steer x 90 %% bound %.3f s (want <= 0.12)", OG_PAD_T90_X);
	og_pad_in up = {0, 0, 0, 1, 0, 0};
	og_pad_set(&p, &up);
	run(&p, OG_PAD_T90_SPEED, &o);
	float lf = logf(o.speed_mul) / logf(OG_PAD_SPEED_MAX);
	CHECK(lf >= 0.9f, "speed bend after %.2f s at %.3f of its log range (want >= 0.9)", OG_PAD_T90_SPEED, lf);
	run(&p, 2.0f, &o);
	CHECK(fabsf(o.speed_mul - OG_PAD_SPEED_MAX) < 0.01f, "speed bend full up %.3f (want %.2f)", o.speed_mul,
	      OG_PAD_SPEED_MAX);
	og_pad_in z = {0};
	og_pad_set(&p, &z);
	run(&p, 0.75f, &o);
	CHECK(fabsf(o.speed_mul - 1.0f) <= 0.05f, "speed bend 0.75 s after release %.3f (want 1 +- 0.05)", o.speed_mul);
	/* and bent down: 90 % of the way to OG_PAD_SPEED_MIN (log) within its own bound, then all the way */
	og_pad_init(&p);
	og_pad_in down = {0, 0, 0, -1, 0, 0};
	og_pad_set(&p, &down);
	int f90 = 0;
	for (int i = 1; i <= 120 && !f90; i++) {
		og_pad_step(&p, DT, &o);
		if (logf(o.speed_mul) / logf(OG_PAD_SPEED_MIN) >= 0.9f)
			f90 = i;
	}
	printf("speed bend down: 90 %% of its log range in %d frames (%.3f s, bound %.2f s)\n", f90, f90 / 60.0f,
	       OG_PAD_T90_SPEED_DOWN);
	CHECK(f90 > 0 && f90 / 60.0f <= OG_PAD_T90_SPEED_DOWN, "speed bend down: 90 %% at %.3f s (want <= %.2f)", f90 / 60.0f,
	      OG_PAD_T90_SPEED_DOWN);
	run(&p, 2.0f, &o);
	CHECK(fabsf(o.speed_mul - OG_PAD_SPEED_MIN) < 0.01f, "speed bend full down %.3f (want %.2f)", o.speed_mul,
	      OG_PAD_SPEED_MIN);
}

static int at_rest(const og_pad_out *o)
{
	return o->steer_x == 0 && o->steer_y == 0 && o->look == 0 && o->speed_mul == 1 && o->surge == 0 && o->mist == 0 &&
	       o->bloom == 0 && o->flash == 0;
}

static void pad_empty_rests(void)
{
	og_pad p;
	og_pad_out o;
	og_pad_init(&p);
	og_pad_step(&p, DT, &o);
	CHECK(at_rest(&o), "a fresh pad is not exactly at rest");
	og_pad_in all = {0.7f, -0.6f, 0.5f, -0.9f, 1, 1};
	og_pad_set(&p, &all);
	og_pad_cue_bloom(&p);
	og_pad_cue_flash(&p);
	run(&p, 1.0f, &o);
	CHECK(!at_rest(&o), "full input did not move the pad");
	og_pad_in z = {0};
	og_pad_set(&p, &z);
	/* glides: the first step after {} moves every bend by a small part of its way */
	og_pad_out o1;
	og_pad_step(&p, DT, &o1);
	CHECK(fabsf(o1.steer_x - o.steer_x) < 0.1f && fabsf(o1.surge - o.surge) < 0.1f && fabsf(o1.mist - o.mist) < 0.1f,
	      "{} stepped a bend in one frame (steer %.3f->%.3f surge %.3f->%.3f mist %.3f->%.3f)", o.steer_x, o1.steer_x,
	      o.surge, o1.surge, o.mist, o1.mist);
	run(&p, 6.0f, &o);
	CHECK(at_rest(&o), "{} after 6 s not exactly at rest (steer %g %g look %g speed %g surge %g mist %g bloom %g)",
	      o.steer_x, o.steer_y, o.look, o.speed_mul, o.surge, o.mist, o.bloom);
	/* a stick inside the dead zone is rest */
	og_pad_in dz = {0.05f, -0.05f, 0.05f, -0.05f, 0.02f, 0.02f};
	og_pad_set(&p, &dz);
	run(&p, 1.0f, &o);
	CHECK(at_rest(&o), "dead-zone input moved the pad");
	/* NaN and out-of-range read as 0 / clamp */
	og_pad_in bad = {NAN, 5, -5, NAN, 3, -1};
	og_pad_set(&p, &bad);
	run(&p, 2.0f, &o);
	CHECK(o.steer_x == 0 && fabsf(o.steer_y - 1) < 1e-3f && fabsf(o.look + 1) < 1e-3f && o.speed_mul == 1 &&
		  fabsf(o.surge - 1) < 1e-3f && o.mist == 0,
	      "NaN / out of range: steer %g %g look %g speed %g surge %g mist %g", o.steer_x, o.steer_y, o.look, o.speed_mul,
	      o.surge, o.mist);
}

static unsigned rng = 12345;
static float frand(void)
{
	rng ^= rng << 13;
	rng ^= rng >> 17;
	rng ^= rng << 5;
	return (rng & 0xffffff) / 16777216.0f;
}

static void pad_speed_bounds(void)
{
	og_pad p;
	og_pad_out o;
	og_pad_init(&p);
	float lo = 10, hi = 0;
	for (int i = 0; i < 60 * 60; i++) {
		if (i % 40 == 0) {
			og_pad_in in = {0, 0, 0, frand() < 0.3f ? (frand() < 0.5f ? -1.0f : 1.0f) : frand() * 2 - 1, 0, 0};
			og_pad_set(&p, &in);
		}
		og_pad_step(&p, i % 50 == 0 ? 0.1f : DT, &o);
		lo = fminf(lo, o.speed_mul);
		hi = fmaxf(hi, o.speed_mul);
	}
	CHECK(lo >= OG_PAD_SPEED_MIN - 1e-4f && hi <= OG_PAD_SPEED_MAX + 1e-4f, "speed_mul range %.4f..%.4f", lo, hi);
	CHECK(lo < 0.3f && hi > 2.4f, "speed_mul did not reach its ends (%.3f..%.3f)", lo, hi);
}

static void pad_bloom_decay(void)
{
	og_pad p;
	og_pad_out o;
	og_pad_init(&p);
	og_pad_cue_bloom(&p);
	float peak = 0, prev = 0, maxstep = 0;
	for (int i = 0; i < 90; i++) {
		og_pad_step(&p, DT, &o);
		peak = fmaxf(peak, o.bloom);
		maxstep = fmaxf(maxstep, fabsf(o.bloom - prev));
		prev = o.bloom;
	}
	CHECK(peak >= 0.5f, "bloom peak %.3f (want a visible swell >= 0.5)", peak);
	CHECK(o.bloom <= 0.1f * peak + 1e-6f && o.bloom <= 0.1f, "bloom after 1.5 s %.3f (peak %.3f)", o.bloom, peak);
	CHECK(maxstep <= 0.15f, "bloom one-frame step %.3f (want a swell, <= 0.15)", maxstep);
	printf("pad_bloom_decay: peak %.3f, after 1.5 s %.4f, max step %.3f\n", peak, o.bloom, maxstep);
}

static void pad_home(void)
{
	og_pad p;
	og_pad_out o;
	og_pad_init(&p);
	og_pad_in all = {1, -1, 1, 1, 1, 1};
	og_pad_set(&p, &all);
	og_pad_cue_bloom(&p);
	run(&p, 1.5f, &o);
	og_pad_home(&p);
	/* the controls are still held (mid-surge): Home ignores them until released */
	og_pad_set(&p, &all);
	og_pad_out o1;
	og_pad_step(&p, DT, &o1);
	CHECK(fabsf(o1.steer_x - o.steer_x) < 0.1f && fabsf(o1.mist - o.mist) < 0.1f, "Home stepped in one frame");
	run(&p, 0.75f - DT, &o);
	CHECK(fabsf(o.steer_x) <= 0.05f && fabsf(o.steer_y) <= 0.05f && fabsf(o.look) <= 0.05f &&
		  fabsf(o.speed_mul - 1) <= 0.05f && o.surge <= 0.05f && o.mist <= 0.05f && o.bloom <= 0.05f,
	      "0.75 s after Home: steer %.3f %.3f look %.3f speed %.3f surge %.3f mist %.3f bloom %.3f", o.steer_x, o.steer_y,
	      o.look, o.speed_mul, o.surge, o.mist, o.bloom);
	/* still held: stays home; released and pressed again: acts again */
	og_pad_set(&p, &all);
	run(&p, 1.0f, &o);
	CHECK(fabsf(o.steer_x) <= 0.01f && o.surge <= 0.01f, "held controls acted after Home (steer %.3f surge %.3f)",
	      o.steer_x, o.surge);
	og_pad_in z = {0};
	og_pad_set(&p, &z);
	og_pad_step(&p, DT, &o);
	og_pad_set(&p, &all);
	run(&p, 1.0f, &o);
	/* the held diagonal (1, -1) is on the unit circle (radial dead zone): steer magnitude ~1 */
	CHECK(hypotf(o.steer_x, o.steer_y) > 0.9f && o.surge > 0.8f,
	      "released and pressed again did not act (steer %.3f %.3f surge %.3f)", o.steer_x, o.steer_y, o.surge);
}

static void pad_step_bound(void)
{
	double worst = 0;
	for (int seq = 0; seq < 20; seq++) {
		og_pad p;
		og_pad_out o;
		og_pad_init(&p);
		og_pad_step(&p, DT, &o);
		float prev = rate_mul(&o);
		for (int i = 0; i < 60 * 30; i++) {
			if (frand() < 0.15f) {
				og_pad_in in = {frand() * 2 - 1, frand() * 2 - 1, frand() * 2 - 1,
						frand() < 0.5f ? (frand() < 0.5f ? -1.0f : 1.0f) : frand() * 2 - 1,
						frand() < 0.5f ? (float)(frand() < 0.5f) : frand(), frand()};
				og_pad_set(&p, &in);
			}
			float r = frand();
			if (r < 0.01f)
				og_pad_home(&p);
			else if (r < 0.02f)
				og_pad_cue_bloom(&p);
			else if (r < 0.03f)
				og_pad_cue_flash(&p);
			og_pad_step(&p, DT, &o);
			float m = rate_mul(&o);
			double d = fabs((double)m / prev - 1.0);
			if (d > worst)
				worst = d;
			prev = m;
		}
	}
	CHECK(worst <= 0.05, "worst per-step rate multiplier change %.4f (bound 0.05)", worst);
	printf("pad_step_bound: worst per-step change of speed_mul x (1 + 1.5 surge) %.4f (bound 0.05)\n", worst);
}

/* the one dead zone (og_pad owns it; readers send raw): radial per stick, 0.12 on the magnitude, rescaled linearly
 * (0.12 -> 0, 1 -> 1) with the direction kept; triggers 0.05, rescaled */
static void pad_radial_deadzone(void)
{
	og_pad p;
	for (int k = 0; k < 24; k++) { /* magnitude 0.11 at any angle: rest */
		float a = (float)k * 6.2831853f / 24.0f;
		og_pad_in in = {0.11f * cosf(a), 0.11f * sinf(a), 0.11f * cosf(a), 0.11f * sinf(a), 0, 0};
		og_pad_init(&p);
		og_pad_set(&p, &in);
		CHECK(p.in[0] == 0 && p.in[1] == 0 && p.in[2] == 0 && p.in[3] == 0,
		      "magnitude 0.11 at %.0f deg is rest (%g %g %g %g)", a * 57.29578f, p.in[0], p.in[1], p.in[2], p.in[3]);
	}
	/* a 0.25 diagonal at 30 deg: both components non-zero, same direction */
	float c = 0.25f * cosf(0.5235988f), s = 0.25f * sinf(0.5235988f); /* (0.2165, 0.125) */
	og_pad_in in = {c, s, -c, -s, 0, 0};
	og_pad_init(&p);
	og_pad_set(&p, &in);
	float m = (0.25f - OG_PAD_DEAD) / (1.0f - OG_PAD_DEAD);
	CHECK(p.in[0] > 0 && p.in[1] > 0 && p.in[2] < 0 && p.in[3] < 0, "30 deg diagonal keeps both components (%g %g %g %g)",
	      p.in[0], p.in[1], p.in[2], p.in[3]);
	CHECK(fabsf(atan2f(p.in[1], p.in[0]) - 0.5235988f) < 1e-4f, "direction kept (%g rad)", atan2f(p.in[1], p.in[0]));
	CHECK(fabsf(hypotf(p.in[0], p.in[1]) - m) < 1e-4f, "magnitude rescaled linearly (%g, want %g)",
	      hypotf(p.in[0], p.in[1]), m);
	/* the edge and full scale */
	og_pad_in edge = {OG_PAD_DEAD + 1e-4f, 0, 0, 0, 0, 0}, full = {0, -1, 1, 1, 0, 0};
	og_pad_init(&p);
	og_pad_set(&p, &edge);
	CHECK(p.in[0] > 0 && p.in[0] < 1e-3f, "just past the edge is ~0 (%g)", p.in[0]);
	og_pad_set(&p, &full);
	CHECK(fabsf(p.in[1] + 1) < 1e-6f, "full down is -1 (%g)", p.in[1]);
	CHECK(fabsf(hypotf(p.in[2], p.in[3]) - 1) < 1e-5f && fabsf(p.in[2] - p.in[3]) < 1e-6f,
	      "a corner clamps to the unit circle, direction kept (%g %g)", p.in[2], p.in[3]);
	/* triggers: 0.05, rescaled */
	og_pad_in tr = {0, 0, 0, 0, 0.049f, 0.525f};
	og_pad_set(&p, &tr);
	CHECK(p.in[4] == 0, "surge under 0.05 is rest (%g)", p.in[4]);
	CHECK(fabsf(p.in[5] - 0.5f) < 1e-4f, "mist half way past the dead zone is 0.5 (%g)", p.in[5]);
	printf("pad_radial_deadzone: done\n");
}

/* og_pad_parse_num: the numbers the readers send, in any locale */
static void pad_parse_num(void)
{
	static const struct {
		const char *in;
		int ok;
		double v;
		int used;
	} T[] = {{"0.5", 1, 0.5, 3},       {"-1", 1, -1, 2},        {"1.000}", 1, 1, 5},   {"-0.125,", 1, -0.125, 6},
		 {"+.25", 1, 0.25, 4},      {"7.", 1, 7, 2},         {"0", 1, 0, 1},        {"2e-3", 1, 0.002, 4},
		 {"1E2", 1, 100, 3},        {"3e", 1, 3, 1},         {"", 0, 0, 0},         {"-", 0, 0, 0},
		 {".", 0, 0, 0},            {"abc", 0, 0, 0},        {"\"1\"", 0, 0, 0},    {"0,5", 1, 0, 1}};
	for (size_t i = 0; i < sizeof(T) / sizeof(T[0]); i++) {
		double v = -99;
		const char *end = NULL;
		int ok = og_pad_parse_num(T[i].in, &v, &end);
		CHECK(ok == T[i].ok, "parse '%s': ok %d (want %d)", T[i].in, ok, T[i].ok);
		if (ok && T[i].ok)
			CHECK(fabs(v - T[i].v) < 1e-12 && end == T[i].in + T[i].used, "parse '%s': %g, %d chars (want %g, %d)",
			      T[i].in, v, (int)(end - T[i].in), T[i].v, T[i].used);
	}
	CHECK(!og_pad_parse_num(NULL, NULL, NULL), "parse NULL");
	/* under a comma-decimal locale strtod would stop at the '.', this does not (when the system has one) */
	const char *locs[] = {"de_DE.UTF-8", "de_DE", "fr_FR.UTF-8", "German_Germany.1252"};
	for (size_t i = 0; i < sizeof(locs) / sizeof(locs[0]); i++)
		if (setlocale(LC_NUMERIC, locs[i])) {
			double v = 0;
			CHECK(og_pad_parse_num("0.75", &v, NULL) && v == 0.75, "parse under %s: %g", locs[i], v);
			printf("pad_parse_num: checked under %s (strtod gives %g)\n", locs[i], strtod("0.75", NULL));
			break;
		}
	setlocale(LC_NUMERIC, "C");
	printf("pad_parse_num: done\n");
}

/* Keep speed's pending Speed: an earlier cue's settings update still carrying the old speed must not overwrite it
 * before the writeback lands */
static void pad_keep_pending(void)
{
	float pend = 1.5f; /* Keep speed wrote 1.5 over a setting of 1.0 */
	float a = og_pad_speed_setting(&pend, 1.0f);
	CHECK(a == 1.5f && pend == 1.5f, "stale update: %g, pending %g (want 1.5, 1.5)", a, pend);
	float b = og_pad_speed_setting(&pend, 1.5f);
	CHECK(b == 1.5f && pend == 0.0f, "the writeback: %g, pending %g (want 1.5, 0)", b, pend);
	float c = og_pad_speed_setting(&pend, 2.0f);
	CHECK(c == 2.0f && pend == 0.0f, "a later typed change: %g, pending %g (want 2, 0)", c, pend);
	/* two keeps before either writeback: only the latest clears it */
	pend = 2.4f;
	float d = og_pad_speed_setting(&pend, 1.5f);
	CHECK(d == 2.4f && pend == 2.4f, "the first keep's writeback: %g, pending %g (want 2.4, 2.4)", d, pend);
	float e = og_pad_speed_setting(&pend, 2.4f);
	CHECK(e == 2.4f && pend == 0.0f, "the second keep's writeback: %g, pending %g (want 2.4, 0)", e, pend);
	float none = 0.0f;
	CHECK(og_pad_speed_setting(&none, 0.75f) == 0.75f && none == 0.0f, "nothing pending: the setting");
	CHECK(og_pad_speed_setting(NULL, 0.75f) == 0.75f, "NULL pending: the setting");
	printf("pad_keep_pending: done\n");
}

int main(void)
{
	pad_keep_pending();
	pad_parse_num();
	pad_radial_deadzone();
	pad_follow_and_home();
	pad_empty_rests();
	pad_speed_bounds();
	pad_bloom_decay();
	pad_home();
	pad_step_bound();
	if (fails) {
		printf("%d failure(s)\n", fails);
		return 1;
	}
	printf("pad: all passed\n");
	return 0;
}
