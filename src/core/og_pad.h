/* og_pad — the game controller's eased model (plain C, no OBS). Raw input (sticks and triggers, set at any
 * rate) becomes eased bends stepped on the video clock: every output glides, none steps in one frame.
 *
 * Input convention (the procs' JSON and Task 2's reader agree on it): sticks are -1..1 with up and right
 * positive (lx/ly = left stick: steer; rx = right stick sideways: look; ry = right stick up/down: speed bend);
 * surge (R2) and mist (L2) are 0..1. Inputs are RAW: og_pad owns the only dead zone, so every reader (the plugin's
 * own, Recur's, a script) sends raw axes and applies none. Out of range values clamp, NaN reads as 0. Each stick has
 * one radial dead zone (OG_PAD_DEAD on its magnitude, rescaled linearly so the edge is 0 and full scale 1, the
 * direction kept); triggers have OG_PAD_TRIG_DEAD, rescaled. A resting stick is exactly 0, so at rest every output is
 * exactly 0 (speed_mul exactly 1).
 *
 * Easing (docs/superpowers/specs/2026-12-29-overgrowth-controller-v02.md):
 *   sticks: two cascaded one-poles, OG_PAD_FOLLOW_* (per axis) off centre, OG_PAD_HOME_TAU on the way home;
 *   speed bend: the same, in log space, 0.25x .. 2.5x;
 *   surge / mist: one-pole attack / release, then a short smoothing pole;
 *   bloom: an envelope decaying over ~1 s, the output eased toward it (it swells, never pops);
 *   flash: a short envelope the flight's kick lift eases (light only);
 *   home: every bend glides to rest (OG_PAD_HOME_TAU); a held control is ignored until it is released;
 *   rate cap: speed_mul x (1 + 1.5 x surge) changes by at most OG_PAD_RATE_STEP (log) per 1/60 s. */
#pragma once

typedef struct {
	float lx, ly, rx, ry, surge, mist;
} og_pad_in;

typedef struct {
	float steer_x, steer_y; /* -1..1: camera sideways / up-down */
	float look;             /* -1..1: yaw */
	float speed_mul;        /* 0.25..2.5 (1 at rest): multiplies the flight rate */
	float surge;            /* 0..1: forward burst (push) */
	float mist;             /* 0..1: fog bank */
	float bloom;            /* 0..1: light shafts */
	float flash;            /* 0..1: light hit (the kick lift) */
} og_pad_out;

#define OG_PAD_DEAD 0.12f        /* stick dead zone: radial, on the magnitude (rescaled outside it) */
#define OG_PAD_TRIG_DEAD 0.05f   /* trigger dead zone (rescaled outside it) */
/* stick follow off centre, per axis, per pole (two poles: 90 % at ~3.9 tau). Each is the fastest that passes the host's
 * pad_jump (JUMP_SHARE): a fast pan or rise moves small sky features (sun-glow dither, birds) across a tile in 1-2
 * frames. OG_PAD_T90_* is the time to 90 % the unit test checks (whole 1/60 s frames). */
#define OG_PAD_FOLLOW_X 0.03f      /* steer sideways: 90 % in 7 frames (0.117 s) */
#define OG_PAD_FOLLOW_Y 0.08f      /* steer up / down: 90 % ~0.31 s */
#define OG_PAD_FOLLOW_LOOK 0.06f   /* look: 90 % ~0.24 s */
#define OG_PAD_FOLLOW_SPEED 0.03f  /* speed bend (log): the rate bound, not this, paces it (see OG_PAD_T90_SPEED) */
#define OG_PAD_T90_X 0.12f
#define OG_PAD_T90_Y 0.32f
#define OG_PAD_T90_LOOK 0.25f
/* the speed bend to 90 % of its log range: 1 -> 2.5x needs 0.9 x ln 2.5 / OG_PAD_RATE_STEP = 17.3 steps of the
 * <= 5 %-per-step bound, so ~0.3 s is the fastest the no-jolt bound allows (0.12 s would need ~14 % per step) */
#define OG_PAD_T90_SPEED 0.32f
/* bent down: 1 -> 0.25x is a longer log distance, 0.9 x ln 4 / OG_PAD_RATE_STEP = 26.2 steps (27 frames, 0.45 s) */
#define OG_PAD_T90_SPEED_DOWN 0.46f
#define OG_PAD_HOME_TAU 0.14f    /* sticks home and Home, per pole (two poles: half way ~0.24 s, < 5 % at 0.75 s) */
/* surge: the flight takes it as it is (og_world_drive adds no pole of its own), so these poles are its whole ease.
 * A full press is paced by the rate bound: 1 -> 1 + 1.5 x 0.9 is ln 2.35 / OG_PAD_RATE_STEP = 17.9 steps, so 90 %
 * at ~0.3 s; the poles are short so the bound, not they, sets the attack. Release: 90 % down in ~0.45 s. */
#define OG_PAD_SURGE_ATTACK 0.04f
#define OG_PAD_SURGE_RELEASE 0.2f
#define OG_PAD_SURGE_SMOOTH 0.02f /* surge: the smoothing pole after attack / release */
#define OG_PAD_MIST_ATTACK 0.3f
#define OG_PAD_MIST_RELEASE 0.8f
#define OG_PAD_SMOOTH_TAU 0.1f   /* mist: the smoothing pole after attack / release */
#define OG_PAD_HOME1_TAU 0.1f    /* surge / mist during Home, both poles */
#define OG_PAD_HOMESPD_TAU 0.1f  /* the speed bend during Home, per pole: the rate bound paces it (a glide at
                                  * OG_PAD_RATE_STEP) */
#define OG_PAD_HOME_S 1.0f       /* Home's tau applies this long after the cue */
#define OG_PAD_BLOOM_DECAY 0.4f  /* bloom envelope decay */
#define OG_PAD_BLOOM_ATTACK 0.12f /* bloom output toward the envelope */
#define OG_PAD_FLASH_DECAY 0.25f  /* flash envelope decay */
#define OG_PAD_FLASH_ATTACK 0.06f /* flash output toward the envelope */
#define OG_PAD_SPEED_MIN 0.25f
#define OG_PAD_SPEED_MAX 2.5f
#define OG_PAD_SURGE_GAIN 1.5f   /* the flight's push gain (og_world_drive) */
#define OG_PAD_RATE_STEP 0.0477f /* max log change of speed_mul x (1 + gain x surge) per 1/60 s (4.9 %) */

enum { OG_PAD_LX, OG_PAD_LY, OG_PAD_RX, OG_PAD_RY, OG_PAD_SURGE, OG_PAD_MIST, OG_PAD_NCH };

typedef struct og_pad {
	float in[OG_PAD_NCH];    /* the raw input after the dead zone */
	int latch[OG_PAD_NCH];   /* Home / Keep: this control reads 0 until it is released */
	float s1[4], s2[4];      /* two-pole state: steer_x, steer_y, look, log speed */
	float surge1, mist1;     /* surge / mist: attack / release stage */
	float surge, mist;       /* surge / mist: smoothed (the output) */
	float bloom_env, bloom;
	float flash, flash_o;     /* flash envelope and output */
	float home_t;            /* seconds of Home's tau left */
	og_pad_out out;          /* the last step's output */
} og_pad;

void og_pad_init(og_pad *p);
void og_pad_set(og_pad *p, const og_pad_in *in);
void og_pad_cue_bloom(og_pad *p);
void og_pad_cue_flash(og_pad *p);
void og_pad_home(og_pad *p);
/* Keep speed: the speed bend is re-based to `residual` (the part the Speed setting could not take, 1 when it took
 * all of it) at once, its control ignored until released; the caller moves the same factor into the flight's
 * speed in the same frame, so the rate does not change. */
void og_pad_rebase_speed(og_pad *p, float residual);
/* Keep speed's new Speed until its writeback lands: the settings' speed as the source applies it. *pending (0 = none)
 * is the Speed a keep wrote; while it is pending, a settings update that still carries the old speed (an earlier
 * cue's update running before the writeback) cannot overwrite it: the answer is *pending. The update carrying
 * it clears *pending; after that the setting rules again. */
float og_pad_speed_setting(float *pending, float setting);
void og_pad_step(og_pad *p, float dt, og_pad_out *out);

/* a JSON number at p, read the same in every C locale (strtod reads "0.5" as 0 under a comma locale): an optional
 * sign, digits, an optional '.' and digits, an optional exponent. Returns 1 and sets *out (and *end past it), or 0
 * when p does not start with a number. Values past 1e300 read as inf. */
int og_pad_parse_num(const char *p, double *out, const char **end);
