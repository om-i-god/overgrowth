/* Flight and look-transition model: phase of the layer stack, and how far a new look has
 * overgrown each layer. Plain C, no OBS dependency. */
#pragma once

#define OG_NLAYERS 7
#define OG_BASE_RATE 0.11f /* layers per second at speed 1 (mockup: ph = .11t + .07 sin(.37t)) */

typedef struct og_drive {
	float speed; /* base speed multiplier, 0.25..3 */
	float music; /* 0..1 music amount */
	float push;  /* 0..1 low-end/flow signal (eased again inside the model) */
	int hold;    /* 1: idle rate only (base x swell), music ignored */
} og_drive;

typedef struct og_layer {
	float d;       /* depth 1 far .. 0 camera, (j + 1 - fract(phase)) / N */
	float seed_id; /* fmodf(id, 997.0f): the shader hashes this */
	float front;   /* 0..1: how far the NEW look has overgrown this layer (1 = fully new) */
} og_layer;

typedef struct og_flight {
	double phase, t;        /* t: seconds since init (swell clock) */
	int look_old, look_new; /* equal when not transitioning */
	double change_phase;    /* phase at the last change */
	float since_change, trans_dur;
	float push_eased; /* private: one-pole eased push (tau 0.6 s) */
	float music_gate; /* private: 1 music applies .. 0 held, eased with the same tau as push */
	int pending;           /* a look asked for during a transition, -1 none: runs when it completes */
	float pending_dur;     /* that request's transition time */
} og_flight;

void og_flight_init(og_flight *f, int look);
/* Clamps trans to 2..8 s. Deferred, latest wins: during a transition a request waits (a newer one
 * replaces it, one equal to look_new cancels it) and starts as soon as the current transition
 * completes, so at most two looks are on screen and the crossfade never jumps. */
void og_flight_set_look(og_flight *f, int look, float trans_seconds);
void og_flight_step(og_flight *f, float dt, const og_drive *in);      /* dt clamped to 0..0.1 */
void og_flight_layers(const og_flight *f, og_layer out[OG_NLAYERS]);  /* out[j], j = 0 nearest */
float og_flight_mix(const og_flight *f); /* crossfade 0..1 = since_change / trans_dur, 1 when idle */
int og_flight_transitioning(const og_flight *f);
