/* og_pad — see og_pad.h */
#include "core/og_pad.h"
#include <math.h>
#include <string.h>

#define SNAP 1e-5f
#define SNAP1 1e-3f /* one-pole channels (surge, mist, bloom): 0.1 % of a fog bank or a shaft is invisible */

static float clampf(float x, float lo, float hi) { return x >= lo ? (x <= hi ? x : hi) : lo; } /* NaN -> lo */

/* a trigger: 0..1, the dead zone rescaled away (NaN -> 0) */
static float trigger(float v)
{
	v = clampf(v, 0.0f, 1.0f);
	return v <= OG_PAD_TRIG_DEAD ? 0.0f : (v - OG_PAD_TRIG_DEAD) / (1.0f - OG_PAD_TRIG_DEAD);
}

/* a stick: each axis clamped to -1..1 (NaN -> 0), then one radial dead zone on the magnitude (capped at 1), rescaled
 * linearly so OG_PAD_DEAD -> 0 and 1 -> 1, the direction kept */
static void stick(float x, float y, float *ox, float *oy)
{
	x = x == x ? clampf(x, -1.0f, 1.0f) : 0.0f;
	y = y == y ? clampf(y, -1.0f, 1.0f) : 0.0f;
	float m = sqrtf(x * x + y * y);
	*ox = *oy = 0.0f;
	if (m <= OG_PAD_DEAD)
		return;
	float r = m > 1.0f ? 1.0f : m;
	float s = (r - OG_PAD_DEAD) / (1.0f - OG_PAD_DEAD) / m;
	*ox = x * s;
	*oy = y * s;
}

void og_pad_init(og_pad *p)
{
	memset(p, 0, sizeof(*p));
	p->out.speed_mul = 1.0f;
}

void og_pad_set(og_pad *p, const og_pad_in *in)
{
	if (!in)
		return;
	float v[OG_PAD_NCH];
	stick(in->lx, in->ly, &v[0], &v[1]);
	stick(in->rx, in->ry, &v[2], &v[3]);
	v[4] = trigger(in->surge);
	v[5] = trigger(in->mist);
	for (int i = 0; i < OG_PAD_NCH; i++) {
		p->in[i] = v[i];
		if (v[i] == 0.0f)
			p->latch[i] = 0; /* released: the control acts again */
	}
}

void og_pad_cue_bloom(og_pad *p) { p->bloom_env = 1.0f; }
void og_pad_cue_flash(og_pad *p) { p->flash = 1.0f; }

void og_pad_home(og_pad *p)
{
	for (int i = 0; i < OG_PAD_NCH; i++)
		if (p->in[i] != 0.0f)
			p->latch[i] = 1;
	p->home_t = OG_PAD_HOME_S;
	p->bloom_env = 0.0f;
}

void og_pad_rebase_speed(og_pad *p, float residual)
{
	float l = (residual > 0.0f && isfinite(residual)) ? logf(residual) : 0.0f;
	l = clampf(l, logf(OG_PAD_SPEED_MIN), logf(OG_PAD_SPEED_MAX));
	p->s1[3] = p->s2[3] = l;
	if (p->in[OG_PAD_RY] != 0.0f)
		p->latch[OG_PAD_RY] = 1;
	p->out.speed_mul = expf(l);
}

float og_pad_speed_setting(float *pending, float setting)
{
	if (!pending || !(*pending > 0.0f))
		return setting;
	if (setting == *pending) { /* the writeback: the setting carries it (float -> double -> float is exact) */
		*pending = 0.0f;
		return setting;
	}
	return *pending;
}

static float pole(float dt, float tau) { return 1.0f - expf(-dt / tau); }

static float rate_log(float lspeed, float surge) { return lspeed + logf(1.0f + OG_PAD_SURGE_GAIN * surge); }

void og_pad_step(og_pad *p, float dt, og_pad_out *out)
{
	if (!(dt >= 0.0f))
		dt = 0.0f;
	if (dt > 0.1f)
		dt = 0.1f;
	int homing = p->home_t > 0.0f;
	p->home_t = fmaxf(0.0f, p->home_t - dt);
	float in[OG_PAD_NCH];
	for (int i = 0; i < OG_PAD_NCH; i++)
		in[i] = p->latch[i] ? 0.0f : p->in[i];

	/* sticks and the speed bend: two poles, quick off centre, slower home */
	float ry = in[OG_PAD_RY];
	float tgt[4] = {in[OG_PAD_LX], in[OG_PAD_LY], in[OG_PAD_RX],
			ry >= 0.0f ? ry * logf(OG_PAD_SPEED_MAX) : -ry * logf(OG_PAD_SPEED_MIN)};
	float lprev = p->s2[3];
	static const float FOLLOW[4] = {OG_PAD_FOLLOW_X, OG_PAD_FOLLOW_Y, OG_PAD_FOLLOW_LOOK, OG_PAD_FOLLOW_SPEED};
	for (int k = 0; k < 4; k++) {
		float a = pole(dt, homing ? (k == 3 ? OG_PAD_HOMESPD_TAU : OG_PAD_HOME_TAU)
				       : tgt[k] == 0.0f ? OG_PAD_HOME_TAU : FOLLOW[k]);
		p->s1[k] += (tgt[k] - p->s1[k]) * a;
		p->s2[k] += (p->s1[k] - p->s2[k]) * a;
		if (tgt[k] == 0.0f && fabsf(p->s1[k]) < SNAP && fabsf(p->s2[k]) < SNAP)
			p->s1[k] = p->s2[k] = 0.0f;
	}

	/* surge and mist: attack / release, then a short smoothing pole (no step at the start of a swell); Home
	 * glides both stages with its own tau */
	float sprev = p->surge;
	float st = in[OG_PAD_SURGE], mt = in[OG_PAD_MIST];
	p->surge1 += (st - p->surge1) *
		     pole(dt, homing ? OG_PAD_HOME1_TAU : st > p->surge1 ? OG_PAD_SURGE_ATTACK : OG_PAD_SURGE_RELEASE);
	p->mist1 += (mt - p->mist1) *
		    pole(dt, homing ? OG_PAD_HOME1_TAU : mt > p->mist1 ? OG_PAD_MIST_ATTACK : OG_PAD_MIST_RELEASE);
	float sa = pole(dt, homing ? OG_PAD_HOME1_TAU : OG_PAD_SURGE_SMOOTH);
	float ma = pole(dt, homing ? OG_PAD_HOME1_TAU : OG_PAD_SMOOTH_TAU);
	p->surge += (p->surge1 - p->surge) * sa;
	p->mist += (p->mist1 - p->mist) * ma;
	if (st == 0.0f && p->surge1 < SNAP1 && p->surge < SNAP1)
		p->surge1 = p->surge = 0.0f;
	if (mt == 0.0f && p->mist1 < SNAP1 && p->mist < SNAP1)
		p->mist1 = p->mist = 0.0f;

	/* the rate bound: speed_mul x (1 + gain x surge) moves at most OG_PAD_RATE_STEP (log) per 1/60 s; both
	 * channels go back along their step together until it fits */
	float cap = OG_PAD_RATE_STEP * dt * 60.0f;
	float r0 = rate_log(lprev, sprev);
	float l1 = p->s2[3], su1 = p->surge;
	if (fabsf(rate_log(l1, su1) - r0) > cap) {
		float lo = 0.0f, hi = 1.0f;
		for (int it = 0; it < 30; it++) {
			float t = 0.5f * (lo + hi);
			if (fabsf(rate_log(lprev + (l1 - lprev) * t, sprev + (su1 - sprev) * t) - r0) <= cap)
				lo = t;
			else
				hi = t;
		}
		p->s2[3] = lprev + (l1 - lprev) * lo;
		p->surge = sprev + (su1 - sprev) * lo;
	}

	/* bloom: an envelope that decays, the output swelling toward it */
	p->bloom_env *= expf(-dt / OG_PAD_BLOOM_DECAY);
	if (p->bloom_env < SNAP)
		p->bloom_env = 0.0f;
	p->bloom += (p->bloom_env - p->bloom) * pole(dt, OG_PAD_BLOOM_ATTACK);
	if (p->bloom_env < SNAP1 && p->bloom < SNAP1)
		p->bloom = p->bloom_env = 0.0f;

	/* flash: a short envelope, the output rising toward it over a few frames (the flight's lift eases it again) */
	p->flash *= expf(-dt / OG_PAD_FLASH_DECAY);
	if (p->flash < SNAP1)
		p->flash = 0.0f;
	p->flash_o += (p->flash - p->flash_o) * pole(dt, OG_PAD_FLASH_ATTACK);
	if (p->flash == 0.0f && p->flash_o < SNAP1)
		p->flash_o = 0.0f;
	float fl = p->flash_o;

	p->out.steer_x = p->s2[0];
	p->out.steer_y = p->s2[1];
	p->out.look = p->s2[2];
	p->out.speed_mul = p->s2[3] == 0.0f ? 1.0f : clampf(expf(p->s2[3]), OG_PAD_SPEED_MIN, OG_PAD_SPEED_MAX);
	p->out.surge = p->surge;
	p->out.mist = p->mist;
	p->out.bloom = p->bloom;
	p->out.flash = fl;
	if (out)
		*out = p->out;
}

int og_pad_parse_num(const char *p, double *out, const char **end)
{
	if (!p)
		return 0;
	const char *q = p;
	int neg = 0, digits = 0;
	if (*q == '-' || *q == '+')
		neg = *q++ == '-';
	double v = 0;
	while (*q >= '0' && *q <= '9') {
		v = v * 10 + (*q++ - '0');
		digits++;
	}
	if (*q == '.') {
		double f = 0, sc = 1;
		q++;
		while (*q >= '0' && *q <= '9') {
			if (sc < 1e17) { /* past 17 digits nothing changes a double */
				f = f * 10 + (*q - '0');
				sc *= 10;
			}
			q++;
			digits++;
		}
		v += f / sc;
	}
	if (!digits)
		return 0;
	if (*q == 'e' || *q == 'E') {
		const char *e = q + 1;
		int eneg = 0, ex = 0, ed = 0;
		if (*e == '-' || *e == '+')
			eneg = *e++ == '-';
		while (*e >= '0' && *e <= '9') {
			if (ex < 1000)
				ex = ex * 10 + (*e - '0');
			e++;
			ed++;
		}
		if (ed) {
			double m = 1;
			for (int i = 0; i < ex && i < 400; i++)
				m *= 10;
			v = eneg ? v / m : v * m;
			q = e;
		}
	}
	*out = neg ? -v : v;
	if (end)
		*end = q;
	return 1;
}
