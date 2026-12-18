#include "check.h"
#include <math.h>
#include "core/og_flight.h"
#include "core/og_looks.h"

#define DT (1.0f / 60.0f)

static void run(og_flight *f, int n, og_drive d)
{
	for (int i = 0; i < n; i++)
		og_flight_step(f, DT, &d);
}

static void layers_ordered(void)
{
	og_flight f;
	og_flight_init(&f, 0);
	og_drive d = {1, 0, 0, 0};
	run(&f, 100, d);
	og_layer o[OG_NLAYERS];
	og_flight_layers(&f, o);
	for (int j = 0; j < OG_NLAYERS; j++) {
		CHECK(o[j].d > 0 && o[j].d <= 1, "d range %f", o[j].d);
		if (j)
			CHECK(o[j - 1].d < o[j].d, "order %d", j);
	}
}

static void phase_advances_idle(void)
{
	og_flight f;
	og_flight_init(&f, 0);
	og_drive d = {1, 0, 0, 0};
	run(&f, 600, d);
	CHECK(fabs(f.phase - 1.1) < 0.2, "phase %f", f.phase);
}

static void silence_never_stops(void)
{
	for (int hold = 0; hold < 2; hold++) {
		og_flight f;
		og_flight_init(&f, 0);
		og_drive d = {0.25f, 1, 0, hold};
		for (int i = 0; i < 10000; i++) {
			double p = f.phase;
			og_flight_step(&f, DT, &d);
			CHECK(f.phase > p, "stalled at %d hold %d", i, hold);
			if (f.phase <= p)
				return;
		}
	}
}

static void music_pushes(void)
{
	og_flight a, b;
	og_flight_init(&a, 0);
	og_flight_init(&b, 0);
	og_drive d0 = {1, 1, 0, 0}, d1 = {1, 1, 1, 0};
	run(&a, 600, d0);
	run(&b, 600, d1);
	double r = b.phase / a.phase;
	CHECK(r >= 2.0 && r <= 3.0, "ratio %f", r);
}

static void music_eased(void)
{
	og_flight f;
	og_flight_init(&f, 0);
	og_drive d0 = {1, 1, 0, 0}, d1 = {1, 1, 1, 0};
	run(&f, 59, d0);
	double p = f.phase;
	og_flight_step(&f, DT, &d0);
	double prev = (f.phase - p) / DT; /* pre-push rate */
	p = f.phase;
	for (int i = 0; i < 120; i++) {
		og_flight_step(&f, DT, &d1);
		double rate = (f.phase - p) / DT;
		p = f.phase;
		CHECK(rate <= prev * 1.05, "step %d jump %f -> %f", i, prev, rate);
		prev = rate;
	}
}

static void hold_eased(void)
{
	og_flight f;
	og_flight_init(&f, 0);
	og_drive on = {1, 0.7f, 1, 0}, hold = {1, 0.7f, 1, 1};
	run(&f, 6 * 60, on); /* push saturated, music fully in */
	double p = f.phase, prev = 0, rate = 0;
	og_flight_step(&f, DT, &on);
	prev = (f.phase - p) / DT;
	p = f.phase;
	for (int pass = 0; pass < 2; pass++) {
		og_drive d = pass == 0 ? hold : on;
		for (int i = 0; i < 180; i++) {
			og_flight_step(&f, DT, &d);
			rate = (f.phase - p) / DT;
			p = f.phase;
			/* swell moves the rate a little on its own: allow 5 % per step */
			CHECK(rate <= prev * 1.05 && rate >= prev / 1.05, "pass %d step %d jump %f -> %f", pass, i, prev, rate);
			prev = rate;
		}
		double swell = 1.0 + 0.236 * cos(0.37 * f.t);
		double want = OG_BASE_RATE * swell * (pass == 0 ? 1.0 : 1.0 + 1.5 * 0.7);
		CHECK(fabs(rate - want) < 0.03 * want, "pass %d converge %f vs %f", pass, rate, want);
	}
}

static void transition_fronts(void)
{
	og_flight f;
	og_flight_init(&f, 0);
	og_drive d = {1, 0, 0, 0};
	run(&f, 100, d);
	og_flight_set_look(&f, 5, 4.0f);
	og_layer o[OG_NLAYERS];
	run(&f, 6, d);
	og_flight_layers(&f, o);
	CHECK(o[0].front > 0, "near front %f", o[0].front);
	CHECK(o[6].front == 0, "far front %f", o[6].front);
	CHECK(og_flight_transitioning(&f), "transitioning");
	run(&f, 126, d); /* ~2.2 s total */
	og_flight_layers(&f, o);
	CHECK(o[0].front == 1, "near done %f", o[0].front);
	run(&f, 110, d); /* > 4.01 s */
	CHECK(!og_flight_transitioning(&f), "ended");
	CHECK(f.look_old == 5 && f.look_new == 5, "looks %d %d", f.look_old, f.look_new);
	CHECK(og_flight_mix(&f) == 1.0f, "mix idle");
}

static void born_new(void)
{
	og_flight f;
	og_flight_init(&f, 0);
	og_drive d = {1, 0, 0, 0};
	while (f.phase - floor(f.phase) < 0.9)
		og_flight_step(&f, DT, &d);
	og_flight_set_look(&f, 3, 8.0f);
	double fl = floor(f.change_phase);
	int saw = 0;
	for (int i = 0; i < 600 && og_flight_transitioning(&f); i++) {
		og_flight_step(&f, DT, &d);
		og_layer o[OG_NLAYERS];
		og_flight_layers(&f, o);
		for (int j = 0; j < OG_NLAYERS; j++)
			if (j + floor(f.phase) > fl + 6) {
				saw = 1;
				CHECK(o[j].front == 1, "born new slot %d front %f", j, o[j].front);
			}
	}
	CHECK(saw, "never saw a born-new layer");
}

/* deferred, latest wins: presses during a transition wait; the latest one runs when it completes */
static void rapid_changes_two_looks(void)
{
	og_flight f;
	og_flight_init(&f, 0);
	og_drive d = {1, 0, 0, 0};
	for (int k = 1; k <= 10; k++) {
		og_flight_set_look(&f, k, 4.0f);
		for (int i = 0; i < 6; i++) {
			og_flight_step(&f, DT, &d);
			CHECK(f.look_old == 0 && f.look_new == 1, "two looks only: %d %d", f.look_old, f.look_new);
		}
	}
	float remaining = f.trans_dur - f.since_change;
	int n = (int)ceilf((remaining + 4.0f + 0.1f) * 60.0f);
	int i = 0;
	for (; i < n && !(f.look_old == 10 && f.look_new == 10); i++)
		og_flight_step(&f, DT, &d);
	CHECK(f.look_old == 10 && f.look_new == 10, "end %d %d after %d steps", f.look_old, f.look_new, i);
	/* the deferred one ran straight after the first: 1 -> 10, never through 2..9 */
	CHECK(f.pending == -1, "pending %d", f.pending);
}

/* over a spam of requests: the mix never falls except back to 0 exactly when a transition completes
 * and the next starts, and each layer's front only grows within a transition */
static void deferred_no_jump(void)
{
	og_flight f;
	og_flight_init(&f, 4);
	og_drive d = {2.5f, 0, 0, 0};
	float seen_front[997];
	for (int i = 0; i < 997; i++)
		seen_front[i] = -1.0f;
	float prev_mix = og_flight_mix(&f);
	int prev_new = f.look_new, prev_old = f.look_old;
	double prev_cp = f.change_phase;
	int starts = 0;
	unsigned rng = 12345u;
	for (int step = 0; step < 60 * 40; step++) {
		if (step < 60 * 20 && step % 5 == 0) { /* a request every 1/12 s for 20 s */
			rng = rng * 1664525u + 1013904223u;
			og_flight_set_look(&f, (int)((rng >> 16) % OG_NLOOKS), 2.0f + (float)((rng >> 8) % 7));
		}
		og_flight_step(&f, DT, &d);
		float mix = og_flight_mix(&f);
		int started = f.change_phase != prev_cp || f.look_new != prev_new;
		if (started) {
			starts++;
			/* a new transition starts only from a completed one: the old look is the previous new */
			CHECK(f.look_old == prev_new, "start from %d, was %d->%d", f.look_old, prev_old, prev_new);
			CHECK(f.since_change <= DT + 1e-5f, "start mid-way %f", f.since_change);
			for (int i = 0; i < 997; i++)
				seen_front[i] = -1.0f;
		} else {
			CHECK(mix >= prev_mix - 1e-6f, "mix fell %f -> %f at %d", prev_mix, mix, step);
			CHECK(f.look_old == prev_old || f.look_old == f.look_new, "old changed %d -> %d", prev_old, f.look_old);
		}
		og_layer o[OG_NLAYERS];
		og_flight_layers(&f, o);
		for (int j = 0; j < OG_NLAYERS; j++) {
			int sid = (int)o[j].seed_id;
			if (og_flight_transitioning(&f) && seen_front[sid] >= 0.0f)
				CHECK(o[j].front >= seen_front[sid] - 1e-6f, "front fell %f -> %f (seed %d)", seen_front[sid],
				      o[j].front, sid);
			seen_front[sid] = o[j].front;
		}
		prev_mix = mix;
		prev_new = f.look_new;
		prev_old = f.look_old;
		prev_cp = f.change_phase;
	}
	CHECK(starts >= 2, "starts %d", starts);
	CHECK(!og_flight_transitioning(&f) && f.pending == -1, "not settled");
}

static void same_look_ignored(void)
{
	og_flight f;
	og_flight_init(&f, 2);
	og_drive d = {1, 0, 0, 0};
	og_flight_set_look(&f, 6, 4.0f);
	run(&f, 30, d);
	float s = f.since_change;
	og_flight_set_look(&f, 6, 4.0f);
	CHECK(f.since_change == s, "reset");
}

static void phase_hours_ids_wrap(void)
{
	og_flight f;
	og_flight_init(&f, 0);
	f.phase = 1e6;
	og_drive d = {1, 0, 0, 0};
	run(&f, 10, d);
	og_layer o[OG_NLAYERS];
	og_flight_layers(&f, o);
	for (int j = 0; j < OG_NLAYERS; j++) {
		CHECK(o[j].seed_id >= 0 && o[j].seed_id < 997, "seed %f", o[j].seed_id);
		if (j)
			CHECK(o[j - 1].d < o[j].d, "order");
	}
}

static void trans_clamped(void)
{
	og_flight f;
	og_flight_init(&f, 0);
	og_flight_set_look(&f, 1, 0.5f);
	CHECK(f.trans_dur == 2.0f, "lo %f", f.trans_dur);
	og_flight_set_look(&f, 2, 30.0f); /* deferred: starts when the first completes */
	og_drive d = {1, 0, 0, 0};
	run(&f, 2 * 60 + 2, d);
	CHECK(f.look_new == 2 && f.trans_dur == 8.0f, "hi %d %f", f.look_new, f.trans_dur);
}

int main(void)
{
	layers_ordered();
	phase_advances_idle();
	silence_never_stops();
	music_pushes();
	music_eased();
	hold_eased();
	transition_fronts();
	born_new();
	rapid_changes_two_looks();
	deferred_no_jump();
	same_look_ignored();
	phase_hours_ids_wrap();
	trans_clamped();
	if (fails) {
		printf("%d failure(s)\n", fails);
		return 1;
	}
	printf("flight: all passed\n");
	return 0;
}
