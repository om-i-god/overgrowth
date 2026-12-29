/* og_padlogic — the own gamepad reader's pure logic (plain C, no SDL, no OBS): stick and trigger dead zones, the
 * button table (docs/superpowers/specs/2026-12-29-overgrowth-controller-v02.md), the SELECT + START chord, the
 * pad_owner hand-off, and which source hears which stick payload (a source that is let go of hears all-rest).
 * og_gamepad.c feeds it SDL's events and does what it answers. */
#pragma once
#include "core/og_pad.h"

#define OG_PADLOGIC_STICK_DEAD 0.12f /* radial, per stick (Recur's RC_PAD_DEADZONE), rescaled to 0..1 outside it */
#define OG_PADLOGIC_TRIG_DEAD 0.05f  /* triggers, rescaled to 0..1 outside it */

/* buttons by position (an SN30 Pro's labels in the comments) */
enum {
	OG_BTN_SOUTH,   /* B: home */
	OG_BTN_EAST,    /* A: flash */
	OG_BTN_WEST,    /* Y: bloom */
	OG_BTN_NORTH,   /* X: hold */
	OG_BTN_SELECT,  /* place_random (on release) */
	OG_BTN_START,   /* journey (on release) */
	OG_BTN_LSTICK,  /* L3: time_next */
	OG_BTN_RSTICK,  /* R3: keep_speed */
	OG_BTN_L,       /* weather_prev */
	OG_BTN_R,       /* weather_next */
	OG_BTN_UP,      /* season_next */
	OG_BTN_DOWN,    /* season_prev */
	OG_BTN_LEFT,    /* place_prev */
	OG_BTN_RIGHT,   /* place_next */
	OG_BTN_COUNT
};

/* the og_cue a button sends (NULL for an unknown button) */
const char *og_padlogic_cue(int btn);

/* SELECT and START act on release; pressed together they are the hand-off chord and do nothing here */
typedef struct {
	unsigned char held[2]; /* SELECT, START */
	unsigned char chorded; /* both were down since both were last up */
} og_padlogic_chord;

/* a press: the cue to send now (NULL: none; SELECT / START wait for their release) */
const char *og_padlogic_down(og_padlogic_chord *c, int btn);
/* a release: the cue to send now (SELECT / START alone; NULL otherwise and after a chord) */
const char *og_padlogic_up(og_padlogic_chord *c, int btn);

/* a stick (x, y in -1..1, up and right positive): a radial dead zone, rescaled so the edge of it is 0;
 * non-finite input is centre */
void og_padlogic_stick(float x, float y, float *ox, float *oy);
/* a trigger 0..1 past its dead zone, rescaled; non-finite is 0 */
float og_padlogic_trigger(float t);
/* the og_pad input for raw axes (sticks up / right positive, triggers 0..1), dead zones applied and every value
 * rounded to 1/1000, so a resting stick's jitter is not a change */
og_pad_in og_padlogic_input(float lx, float ly, float rx, float ry, float l2, float r2);

/* pad_owner: whether the reader may hold the pad. found = the global proc exists; answer = its name (NULL ok).
 * A missing proc, "" and "overgrowth" are free; any other name owns it: close the pad and do not open one. */
enum { OG_OWN_OPEN = 1, OG_OWN_CLOSE = 0 };
int og_padlogic_owner(int found, const char *answer);

/* which source the stick payloads go to (by uuid) and what it last heard */
#define OG_PADLOGIC_UUID 64
typedef struct {
	char uuid[OG_PADLOGIC_UUID]; /* "" = none */
	og_pad_in last;              /* what it last heard (all zero = at rest) */
} og_padlogic_route;
typedef struct {
	char uuid[OG_PADLOGIC_UUID];
	og_pad_in in;
} og_padlogic_msg;

int og_padlogic_rest(const og_pad_in *in); /* 1 when every value is 0 */
/* this tick's input for target ("" / NULL = none): fills out[] with what to send, returns how many (0..2).
 * A target change first sends all-rest to the old one (when it was not at rest); then the target hears the input
 * when it differs from what it last heard. */
int og_padlogic_send(og_padlogic_route *r, const char *target, const og_pad_in *now, og_padlogic_msg out[2]);
/* the pad went away (disconnect, ownership lost, the reader stopping): all-rest to the source last driven, if it
 * was not at rest (returns 0 or 1); the route forgets it */
int og_padlogic_release(og_padlogic_route *r, og_padlogic_msg out[1]);
