#include "og_flight.h"
#include "og_looks.h"
#include <math.h>

#define PUSH_TAU 0.6f

static float clampf(float x, float lo, float hi)
{
	return x < lo ? lo : (x > hi ? hi : x);
}

void og_flight_init(og_flight *f, int look)
{
	if (look < 0 || look >= OG_NLOOKS)
		look = 0;
	f->phase = 0;
	f->t = 0;
	f->look_old = f->look_new = look;
	f->change_phase = 0;
	f->trans_dur = 4.0f;
	f->since_change = f->trans_dur;
	f->push_eased = 0;
	f->music_gate = 1.0f;
	f->pending = -1;
	f->pending_dur = 4.0f;
}

int og_flight_transitioning(const og_flight *f)
{
	return f->since_change < f->trans_dur;
}

float og_flight_mix(const og_flight *f)
{
	if (!og_flight_transitioning(f))
		return 1.0f;
	return clampf(f->since_change / f->trans_dur, 0.0f, 1.0f);
}

static void og_flight_start(og_flight *f, int look, float trans_seconds)
{
	f->look_old = f->look_new;
	f->look_new = look;
	f->trans_dur = clampf(trans_seconds, 2.0f, 8.0f);
	f->since_change = 0;
	f->change_phase = f->phase;
}

void og_flight_set_look(og_flight *f, int look, float trans_seconds)
{
	if (look < 0 || look >= OG_NLOOKS)
		return;
	if (og_flight_transitioning(f)) {
		/* deferred, latest wins; asking for the look already growing cancels the wait */
		f->pending = look == f->look_new ? -1 : look;
		f->pending_dur = trans_seconds;
		return;
	}
	f->pending = -1;
	if (look == f->look_new)
		return;
	og_flight_start(f, look, trans_seconds);
}

void og_flight_step(og_flight *f, float dt, const og_drive *in)
{
	dt = clampf(dt, 0.0f, 0.1f);
	float a = 1.0f - expf(-dt / PUSH_TAU);
	f->push_eased += (clampf(in->push, 0.0f, 1.0f) - f->push_eased) * a;
	f->music_gate += ((in->hold ? 0.0f : 1.0f) - f->music_gate) * a; /* Hold eases, never steps */
	float speed = clampf(in->speed, 0.25f, 3.0f);
	float music = clampf(in->music, 0.0f, 1.0f);
	float swell = 1.0f + 0.236f * cosf(0.37f * (float)f->t);
	float rate = OG_BASE_RATE * speed * swell * (1.0f + 1.5f * music * f->push_eased * f->music_gate);
	f->phase += (double)rate * dt;
	f->t += dt;
	if (og_flight_transitioning(f)) {
		f->since_change += dt;
		if (f->since_change >= f->trans_dur) {
			f->since_change = f->trans_dur;
			f->look_old = f->look_new;
			int next = f->pending;
			f->pending = -1;
			if (next >= 0 && next != f->look_new)
				og_flight_start(f, next, f->pending_dur);
		}
	}
}

void og_flight_layers(const og_flight *f, og_layer out[OG_NLAYERS])
{
	double fl = floor(f->phase);
	double fr = f->phase - fl;
	double cfl = floor(f->change_phase);
	int trans = og_flight_transitioning(f);
	float half = 0.5f * f->trans_dur;
	for (int j = 0; j < OG_NLAYERS; j++) {
		double id = j + fl;
		out[j].d = (float)((j + 1 - fr) / OG_NLAYERS);
		out[j].seed_id = (float)fmod(id, 997.0);
		float front = 1.0f;
		if (trans) {
			double rank = id - cfl;
			if (rank <= 6) {
				float delay = (float)(rank / 6.0) * half;
				front = clampf((f->since_change - delay) / half, 0.0f, 1.0f);
			}
		}
		out[j].front = front;
	}
}
