/* og_padlogic — the own gamepad reader's pure logic (see og_padlogic.h) */
#include "core/og_padlogic.h"
#include <math.h>
#include <string.h>

/* the addendum's table, by position */
static const char *const CUE[OG_BTN_COUNT] = {
	[OG_BTN_SOUTH] = "home",          [OG_BTN_EAST] = "flash",         [OG_BTN_WEST] = "bloom",
	[OG_BTN_NORTH] = "hold",          [OG_BTN_SELECT] = "place_random", [OG_BTN_START] = "journey",
	[OG_BTN_LSTICK] = "time_next",    [OG_BTN_RSTICK] = "keep_speed",  [OG_BTN_L] = "weather_prev",
	[OG_BTN_R] = "weather_next",      [OG_BTN_UP] = "season_next",     [OG_BTN_DOWN] = "season_prev",
	[OG_BTN_LEFT] = "place_prev",     [OG_BTN_RIGHT] = "place_next",
};

const char *og_padlogic_cue(int btn)
{
	return btn >= 0 && btn < OG_BTN_COUNT ? CUE[btn] : NULL;
}

/* SELECT -> 0, START -> 1, others -1 */
static int chord_slot(int btn)
{
	return btn == OG_BTN_SELECT ? 0 : btn == OG_BTN_START ? 1 : -1;
}

const char *og_padlogic_down(og_padlogic_chord *c, int btn)
{
	int k = chord_slot(btn);
	if (k < 0)
		return og_padlogic_cue(btn);
	c->held[k] = 1;
	if (c->held[1 - k])
		c->chorded = 1;
	return NULL;
}

const char *og_padlogic_up(og_padlogic_chord *c, int btn)
{
	int k = chord_slot(btn);
	if (k < 0 || !c->held[k])
		return NULL;
	c->held[k] = 0;
	int tap = !c->chorded;
	if (!c->held[1 - k])
		c->chorded = 0;
	return tap ? og_padlogic_cue(btn) : NULL;
}

void og_padlogic_stick(float x, float y, float *ox, float *oy)
{
	*ox = *oy = 0.0f;
	if (!isfinite(x) || !isfinite(y))
		return;
	float m = sqrtf(x * x + y * y);
	if (m <= OG_PADLOGIC_STICK_DEAD)
		return;
	float r = m > 1.0f ? 1.0f : m;
	float s = (r - OG_PADLOGIC_STICK_DEAD) / (1.0f - OG_PADLOGIC_STICK_DEAD) / m;
	*ox = x * s;
	*oy = y * s;
}

float og_padlogic_trigger(float t)
{
	if (!isfinite(t) || t <= OG_PADLOGIC_TRIG_DEAD)
		return 0.0f;
	if (t >= 1.0f)
		return 1.0f;
	return (t - OG_PADLOGIC_TRIG_DEAD) / (1.0f - OG_PADLOGIC_TRIG_DEAD);
}

static float q1000(float v)
{
	float q = roundf(v * 1000.0f) / 1000.0f;
	return q == 0.0f ? 0.0f : q; /* no -0 */
}

og_pad_in og_padlogic_input(float lx, float ly, float rx, float ry, float l2, float r2)
{
	og_pad_in in;
	og_padlogic_stick(lx, ly, &in.lx, &in.ly);
	og_padlogic_stick(rx, ry, &in.rx, &in.ry);
	in.surge = og_padlogic_trigger(r2);
	in.mist = og_padlogic_trigger(l2);
	in.lx = q1000(in.lx), in.ly = q1000(in.ly), in.rx = q1000(in.rx), in.ry = q1000(in.ry);
	in.surge = q1000(in.surge), in.mist = q1000(in.mist);
	return in;
}

int og_padlogic_owner(int found, const char *answer)
{
	if (!found || !answer || !answer[0] || !strcmp(answer, "overgrowth"))
		return OG_OWN_OPEN;
	return OG_OWN_CLOSE;
}

int og_padlogic_rest(const og_pad_in *in)
{
	return in->lx == 0 && in->ly == 0 && in->rx == 0 && in->ry == 0 && in->surge == 0 && in->mist == 0;
}

static int same(const og_pad_in *a, const og_pad_in *b)
{
	return a->lx == b->lx && a->ly == b->ly && a->rx == b->rx && a->ry == b->ry && a->surge == b->surge &&
	       a->mist == b->mist;
}

static void msg(og_padlogic_msg *m, const char *uuid, const og_pad_in *in)
{
	strncpy(m->uuid, uuid, OG_PADLOGIC_UUID - 1);
	m->uuid[OG_PADLOGIC_UUID - 1] = 0;
	if (in)
		m->in = *in;
	else
		memset(&m->in, 0, sizeof(m->in));
}

int og_padlogic_send(og_padlogic_route *r, const char *target, const og_pad_in *now, og_padlogic_msg out[2])
{
	int n = 0;
	if (!target)
		target = "";
	if (strncmp(target, r->uuid, OG_PADLOGIC_UUID - 1)) {
		n += og_padlogic_release(r, out);
		strncpy(r->uuid, target, OG_PADLOGIC_UUID - 1);
		r->uuid[OG_PADLOGIC_UUID - 1] = 0;
		memset(&r->last, 0, sizeof(r->last)); /* a fresh source is at rest */
	}
	if (r->uuid[0] && !same(now, &r->last)) {
		msg(&out[n++], r->uuid, now);
		r->last = *now;
	}
	return n;
}

int og_padlogic_release(og_padlogic_route *r, og_padlogic_msg out[1])
{
	int n = 0;
	if (r->uuid[0] && !og_padlogic_rest(&r->last))
		msg(&out[n++], r->uuid, NULL);
	r->uuid[0] = 0;
	memset(&r->last, 0, sizeof(r->last));
	return n;
}
