/* og_world — the CPU half of the pixel-art mockup (docs/superpowers/specs/pixel-reference.html), ported
 * verbatim: the palette/grading tables, TIMES, PLACES, NEXT, and the JS functions seasonParams, pAt, ledge,
 * centerY, camera, timeBlend, grader, seasonGrass, seasonGround, buildPalette, hsh, particles, scheduleNext,
 * journeyTick. Plain C, no OBS; checked against values dumped from the mockup (tests/fixtures/reference.json).
 *
 * Doubles on the CPU: camZ, the band and T stay double, so the camera, the band and the particles (all
 * computed here) keep full precision on long runs (camZ ~1e5, T ~6e4 s). The GPU gets them as floats
 * (CAM.z, T, BAND), as the reference does; the far_z host case checks that the picture at camZ 1e5 steps as
 * smoothly as at 300. camZ is never re-based: the world is a function of absolute z, so a re-base would
 * change the landscape. */
#pragma once
#include "core/og_pad.h"

#define OG_NPLACES 18
#define OG_NTIMES 5
#define OG_NSEASONS 4
#define OG_NWEATHERS 5
#define OG_NRAMPS 36   /* palette ramps (R_SKY .. R_FUNGI, the shader's P[] layout) */
#define OG_RAMP 6      /* colours per ramp */
#define OG_NPARAM 11   /* per-place param vec4s (P0..P10) */
#define OG_NPART 40    /* max particles */

#define OG_BASE 1.6           /* flight units per second at Speed 1 */
#define OG_BAND_NONE 1e9      /* band = [1e9, 1e9+1]: no band */
#define OG_BAND_QUICK 6.0     /* quick (controller L/R) band length, units */
#define OG_BAND_LEAD 30.0     /* a band starts this far ahead of the camera (more at a high rate: og_world.c) */
#define OG_BAND_EASE_S 4.0f   /* a new band's weight eases in over this many seconds from its start (og_band_ease) */
#define OG_BAND_SETTLE_S 1.0f /* a band ends no sooner than this long after its ease is full, so per-second
                               * measures of its change (the cloud cover's COVW) are back at 0 when it ends */
#define OG_JOURNEY_HOLD 18.0  /* Journey: units between one band's end and the next band's start */
#define OG_JOURNEY_LEAD 70.0  /* Journey: a scheduled band starts at least this far ahead (v0.2's pace: a place ~65 s) */
#define OG_PUSH_TAU 0.6f      /* music push and Hold easing, seconds (v0.1's eased path) */
#define OG_RATE_STEP 0.045f  /* flight rate: max log change per 1/60 s step (under 5 %) */
#define OG_LIFT_ATTACK 0.04f  /* kick lift attack, seconds */
#define OG_LIFT_RELEASE 0.1f  /* kick lift release, seconds (v0.1's 0.85 per 1/60 s frame) */
#define OG_SWAY_GAIN 1.2f     /* shimmer x music -> sway amplitude boost */
#define OG_SWAY_TAU 0.3f      /* sway boost easing, seconds */
/* the game controller's flight hooks (og_wstate.pad: og_pad's eased output; all zero / speed_mul 1 = none) */
#define OG_PAD_STEER_X 2.5f   /* steer: camera x offset at full stick, units (at most: the clear corridor below) */
#define OG_PAD_STEER_UP 3.0f  /* steer: camera y offset at full stick up, units (full down: the ground clearance) */
/* The clear corridor: steer keeps the camera out of every trunk, crown and sunflower the shader draws. trees(),
 * redwoods() and sunflowers() stand on flat cards, one set per slice; flying through one fills the frame and pops.
 * og_world.c finds the shapes on the slices just ahead exactly as the shader places them (its hashes, seeds,
 * clearings, density and species draws, sizes and ground), bounds each one's outline by height (tables measured
 * from tests/og_shapes.h), and keeps how far the camera may go left and right of the path centre at each height
 * over the path's base, OG_PAD_COR_MARGIN short of every shape. Full stick reaches the corridor's edge on that
 * side (x = steer_x x min(OG_PAD_STEER_X, corridor)); up / down stop before any height where the path centre is
 * less clear than at rest. The corridor is the tightest over the slices og_pad_corridor_ahead(rate) ahead, eased
 * per height with two poles (og_world_drive): a narrowing is reached before the shape gets to the camera, never
 * snapped. KEEP IN SYNC with data/effects/pixel.effect (see og_world.c's corridor section). */
#define OG_PAD_COR_MARGIN 0.3f  /* sideways: the camera stays this far from any shape's reach .. */
#define OG_PAD_COR_MARGIN_Y 0.3f /* .. and this far in height from where a wider reach starts */
#define OG_PAD_COR_AHEAD_MIN 2.5f /* the corridor looks at the slices this many units ahead .. */
#define OG_PAD_COR_AHEAD_S 1.0f   /* .. plus this many seconds of flight at the current rate .. */
#define OG_PAD_COR_AHEAD_MAX 12.0f /* .. up to this many units (og_pad_corridor_ahead) */
#define OG_PAD_COR_NB 41        /* clearance bins: height over the path's base from OG_PAD_COR_H0 by OG_PAD_COR_DH */
#define OG_PAD_COR_H0 (-2.0f)
#define OG_PAD_COR_DH 0.25f
#define OG_PAD_COR_WIDEN 0.3f   /* a corridor that opens eases out with this tau per pole (two poles), seconds */
#define OG_PAD_CLEAR 0.35f    /* the camera stays this far above the highest ground it can be over (og_pad_floor) */
/* the floor's lift (og_world_drive -> og_camera): steered onto higher ground (the falls' cliffs: 3.4 u over 0.7 u
 * sideways) the camera rises on an eased curve that starts before it gets there, never faster than OG_PAD_LIFT_V
 * (x sqrt(rate / Speed 1's rate) when faster); the sideways glide waits for the height (pad_omax_l / _r), and the
 * camera is never over ground higher than itself */
#define OG_PAD_LIFT_V 1.8f        /* u/s at Speed 1 (0.03 u per 1/60 s frame) */
#define OG_PAD_LIFT_MARGIN 0.1f   /* the lift aims this far over the floor it found, so its ease never lags under it
				   * (sideways; steering down, the margin fades out: full down reaches the floor) */
#define OG_PAD_LIFT_TAU 0.4f      /* the lift's approach to its target, s */
#define OG_PAD_LIFT_VTAU 0.08f    /* the lift's speed is eased with this tau, s (no corner in the curve) */
#define OG_PAD_LIFT_ROUND 0.25f   /* the corner where the lift takes over from the stick's height is rounded this wide, u */
#define OG_PAD_OMAX_CLOSE 0.08f   /* the sideways bound over the ground closes with this tau per pole (two poles), s */
#define OG_PAD_LIFT_AHEAD_S 1.5f  /* the lift looks 1 u + this many seconds of flight ahead .. */
#define OG_PAD_LIFT_AHEAD_MAX 20.0f /* .. up to this many units (og_pad_lift_ahead) */
#define OG_PAD_LOOK 0.35f     /* look: yaw offset at full stick, radians */
#define OG_PAD_FOG0 0.3f      /* mist: the thick bank's fog start .. */
#define OG_PAD_FOG1 6.0f      /* .. and end (FOG: smoothstep(FOG.x, FOG.y, distance)); mist eases the fog toward it */
#define OG_PAD_RATE_MIN 0.1f  /* the bent rate stays >= this x BASE x Speed .. */
#define OG_PAD_RATE_MAX 7.5f  /* .. and <= this x BASE */

/* ids (index = id) and display names */
const char *og_place_id(int i);
const char *og_place_name(int i);
int og_place_find(const char *id); /* -1 if unknown */
const char *og_time_id(int i);
int og_time_find(const char *id);
const char *og_season_id(int i);
int og_season_find(const char *id);
const char *og_weather_id(int i);
int og_weather_find(const char *id);

typedef struct og_wstate {
	int place, placeB;      /* place behind / ahead of the band */
	float time;             /* 0..5: dawn, day, golden, dusk, night (fractional = between) */
	int season, weather;
	float speed;            /* Speed setting (band length scale) */
	double camZ;            /* flight distance */
	double T;               /* seconds (sway, particles) */
	double band0, band1;    /* grow-in band in world z: z < band0 is place, z > band1 is placeB */
	int journey;            /* Journey on */
	unsigned rng;           /* xorshift32 state for Journey (never 0) */
	int recent[4];          /* Journey: last 4 places picked (-1 = empty) */
	int pending;            /* deferred place request (-1 = none); latest wins */
	int pending_quick;      /* that request's quick flag */
	int jnext;              /* Journey: the next place, planned but its band not started yet (-1 = none) */
	double jnext_z;         /* Journey: where that band starts (it starts once it is OG_BAND_LEAD ahead) */
	float growin_s;         /* Grow-in setting, seconds (band length = growin_s * OG_BASE * speed) */
	float band_age;         /* seconds since the band started, capped at OG_BAND_EASE_S + OG_BAND_SETTLE_S
				 * (og_world_init: the cap) */
	/* og_world_drive (the plugin's audio mapping; the reference has none) */
	float push_eased;       /* push, one-pole tau OG_PUSH_TAU */
	float music_gate;       /* 1 music applies .. 0 Hold, eased with the same tau (never steps) */
	float speed_e;          /* Speed eased for the flight rate (tau OG_PUSH_TAU; 0 = take speed at once) */
	float rate;             /* flight rate this step, u/s (speed_eff) */
	float lift;             /* kick light lift, ramp steps 0..1 (shader LIFT) */
	float sway;             /* sway amplitude scale, 1 at rest (shader SWAY) */
	int pnight_on;          /* 1: birds, butterflies and fireflies follow pnight (the plugin's eased night, Drift)
				 * instead of the snapped night flag; 0 (og_world_init): the reference's flag */
	float pnight;           /* 0..1: each of those thins out / fills in by its id's key against this weight */
	int ref_water_step;     /* 1: centerY's water/sea step snaps on the blended params, as the reference does
				 * (fixture tests only). 0 (og_world_init): eased across a band, no horizon jolt */
	og_pad_out pad;         /* the controller's eased bends this frame (og_world_init: rest, speed_mul 1): og_camera
				 * offsets the camera (steer, look), og_frame the fog (mist) and shafts (bloom),
				 * og_world_drive the rate (speed_mul, surge) and the lift (flash) */
	float surge_e;          /* pad surge this frame (og_pad's eased output, clamped 0..1) */
	int pad_cor_on;         /* 1: pad_cor_l / _r hold the eased corridor (og_world_drive, while steer is off rest) */
	float pad_cor_l[OG_PAD_COR_NB], pad_cor_r[OG_PAD_COR_NB]; /* the clear corridor: how far the camera may go left /
								   * right of the path centre, by height over the path's
								   * base (see OG_PAD_COR_*) */
	float pad_cor_l1[OG_PAD_COR_NB], pad_cor_r1[OG_PAD_COR_NB]; /* their first easing pole */
	float pad_lift, pad_lift_v, pad_lift_t; /* the floor's eased lift over the rest camera, its speed (u/s) and its
					 * last target, while pad_cor_on */
	float pad_omax_l, pad_omax_r; /* how far left / right of the path centre the ground stays under the camera,
				       * eased as it opens (og_world_drive; og_camera bounds the steer by it) */
	float pad_omax_l1, pad_omax_r1, pad_omax_l2, pad_omax_r2; /* its two easing poles */
} og_wstate;

typedef struct og_cam {
	float x, y;
	double z;
	float yaw, slope, hz;
} og_cam;

/* a state at the mockup's defaults: Old-growth forest, day, summer, clear, camZ 300, no band */
void og_world_init(og_wstate *s, unsigned seed);

/* stateParams: seasonParams(place) and seasonParams(placeB) */
void og_world_params(const og_wstate *s, float pa[OG_NPARAM][4], float pb[OG_NPARAM][4]);
float og_path_x(double z);
float og_gz(double z);
float og_center_y(const og_wstate *s, double z, const float pa[][4], const float pb[][4]);
og_cam og_camera(const og_wstate *s, const float pa[][4], const float pb[][4]);
/* the clear corridor right now, unsmoothed in time: per height bin, how far the camera may go left / right of the
 * path centre past every shape on the slices og_pad_corridor_ahead(rate) ahead of camZ (negative: the path centre itself is
 * blocked at that height); og_world_drive eases it into s->pad_cor_l / _r, og_camera reads those (or this when
 * pad_cor_on is 0) */
void og_pad_corridor(const og_wstate *s, const float pa[][4], const float pb[][4], float left[OG_PAD_COR_NB],
		     float right[OG_PAD_COR_NB]);
/* the outline table a corridor shape is bounded by: how far a tree of species kind (0 oak, 1 birch, 2 pine,
 * 3 cypress, 4 live oak, 5 cedar; brackets: oak's fungus brackets are on) and size (trees()' sc) reaches sideways
 * from its trunk line at height ly over its ground; kind 6: a sunflower's reach from its row's x */
float og_pad_reach(int kind, int brackets, float size, float ly);
/* how far ahead (units) the corridor looks at a flight rate (u/s) */
float og_pad_corridor_ahead(float rate);
/* how far ahead (units) the floor's lift looks at a flight rate (u/s) */
float og_pad_lift_ahead(float rate);
/* C at height h over the path's base (linear between bins, clamped at the ends) */
float og_pad_corridor_at(const float cor[OG_PAD_COR_NB], float h);
/* the path's base height at z (Gz x Pm3.w plus the ledges: terr()'s b): the corridor's heights are over it */
float og_path_base(const og_wstate *s, double z, const float pa[][4], const float pb[][4]);
/* the lowest camera y the pad may steer to at lateral x, world z: an upper bound of the shader's terr() over
 * z .. z + 1.5 (the near slices) plus OG_PAD_CLEAR */
float og_pad_floor(const og_wstate *s, float x, double z, const float pa[][4], const float pb[][4]);

/* timeBlend */
typedef struct og_tblend {
	float sky[OG_RAMP][3], cloud[OG_RAMP][3];
	float tint[3], lift[3];
	float sat, el, az, night, cov, ray, fog[2];
} og_tblend;
void og_time_blend(float t, og_tblend *r);

/* buildPalette: 36 ramps x 6 colours, 0..1, in the shader's P[] order; fog_col = dist[5] */
void og_palette(const og_wstate *s, const og_cam *c, float out[OG_NRAMPS * OG_RAMP][3], float fog_col[3]);

/* everything draw() computes except the arrays (palette, params, particles) */
typedef struct og_frame_uniforms {
	float sun[4];   /* az, el, night, cov */
	float cld[4];   /* cloud styles */
	float xtra[4];  /* canopy fog, fog bank, glow (0..1), sea (0..1) */
	float glow_w;   /* the glow weight of the places at the camera (xtra[2] = glow_w x night) */
	float sea[4];   /* season, snow cover, winter, spring */
	float wx[4];    /* rain, snow, mist, petals */
	float fog[2];
	float ray;
	float hz_px;    /* HZ: horizon offset in pixels */
	float bka[4], bkb[4], bka2[4], bkb2[4];
	float seed[2];
} og_frame_uniforms;
void og_frame(const og_wstate *s, int w, int h, og_frame_uniforms *u, og_cam *cam);

/* particle scale unit at internal height h: the reference's max(1, round(h / 270)) */
static inline int og_particle_scl(int h)
{
	int s = (int)(h / 270.0 + .5);
	return s < 1 ? 1 : s;
}
/* the largest particle scale, in og_particle_scl units: the Petals weather's nearest petals (birds 1,
 * butterflies and the reference's leaves 2). The shader's particle reject bound comes from it (uniform PMAX,
 * set by og_pixel_upload), so a larger sprite must raise it here. */
#define OG_PETAL_MAX_SCALE 3
/* the Petals weather keeps this many of the OG_NPART slots for petals (butterflies and fireflies stop
 * short of them) */
#define OG_PETAL_RESERVE 24
#define OG_PETAL_COUNT 36 /* the Petals weather's petals (og_particles' loop) */
/* static assert (portable C): the petal reserve fits the petals and the particle cap */
typedef char og_petal_reserve_fits[(OG_PETAL_RESERVE <= OG_PETAL_COUNT && OG_PETAL_RESERVE <= OG_NPART) ? 1 : -1];

/* particles: pt = [x, y, z, type], pf = [frame, ramp, ramp index, scale]; returns the count (<= 40).
 * F = h * 0.9, hzp = og_frame's hz_px. */
int og_particles(const og_wstate *s, const og_cam *c, int w, int h, float F, float hzp, float pt[OG_NPART][4],
		 float pf[OG_NPART][4]);
/* the same, with each particle's spawn id (stable while it lives: its group and loop index) */
int og_particles_ids(const og_wstate *s, const og_cam *c, int w, int h, float F, float hzp, float pt[OG_NPART][4],
		     float pf[OG_NPART][4], int ids[OG_NPART]);

/* a particle cross-fade (the plugin's glides; ptTex has no alpha): of the old set a share 1 - w is kept, of the
 * new set a share w, picked per index (or id) by a fixed golden-ratio sequence so each particle leaves or arrives once
 * as w rises (old ones out, new ones in, never all at once). A particle identical in both sets is shared and
 * always kept once. Old first, then new; at most OG_NPART. w is clamped to 0..1: 0 = the old set exactly,
 * 1 = the new set exactly. Returns the count. */
int og_particles_crossfade(const float opt[OG_NPART][4], const float opf[OG_NPART][4], int no,
			   const float npt[OG_NPART][4], const float npf[OG_NPART][4], int nn, float w,
			   float pt[OG_NPART][4], float pf[OG_NPART][4]);
/* the same, keyed on spawn ids (og_particles_ids) instead of the array index, so a particle that enters or
 * leaves earlier in the list never re-keys (and pops) the ones after it. NULL ids = the index. */
int og_particles_crossfade_ids(const float opt[OG_NPART][4], const float opf[OG_NPART][4], const int oid[OG_NPART],
			       int no, const float npt[OG_NPART][4], const float npf[OG_NPART][4],
			       const int nid[OG_NPART], int nn, float w, float pt[OG_NPART][4], float pf[OG_NPART][4]);

/* Journey (journeyTick / setJourney / scheduleNext with a seeded xorshift for Math.random), and the
 * deferred band state machine for every place change. og_journey_tick must run every frame (after camZ
 * advances) whether Journey is on or off: it ends bands and applies the pending request. */
void og_journey_tick(og_wstate *s, float dt);
void og_journey_set(og_wstate *s, int on);
/* request a place: starts a band OG_BAND_LEAD ahead (more at a high rate) if no band is growing in (a Journey
 * place only planned is dropped), otherwise stores it as pending (latest wins). Band length = quick ?
 * OG_BAND_QUICK : growin_s * OG_BASE * speed, fixed at band start. */
void og_world_request_place(og_wstate *s, int place, int quick, float growin_s);
/* a band is growing in: until camZ passes band1 + 6 and its ease has been full for OG_BAND_SETTLE_S */
int og_world_band_active(const og_wstate *s);
/* the band's ease, 0..1: smoothstep of band_age over OG_BAND_EASE_S. Every band weight (the CPU's and the
 * shader's BANDE) is smoothstep(band0, band1, z) x this, so a band that starts inside the far reads fades in
 * over time instead of popping; 1 once the band is older than OG_BAND_EASE_S (and with no band). */
float og_band_ease(const og_wstate *s);
/* Time = Drift: the reference's journeyTick time advance (1 time unit per 70 s), split out because the
 * plugin's Drift is its own setting */
void og_time_drift(og_wstate *s, float dt);

/* v0.1 migration: the `look` id -> place index (-1 unknown), and the `place` setting a v0.1 blob becomes
 * ("journey" when autocycle_min > 0, else the mapped place id, old_growth for an unknown look) */
int og_place_from_look(const char *look);
const char *og_migrate_place(const char *look, long long autocycle_min);

/* a random place for the controller's SELECT: xorshift32 on *rng (never 0), uniform over the places that are neither
 * a nor b (either may be -1 or out of range = none; a == b excludes one) */
int og_place_random(unsigned *rng, int a, int b);

/* the place the world is heading to: the pending request, else the band's placeB, else the place (next/prev
 * and Journey-off start from here, so turning Journey off never grows a return trip) */
int og_world_target(const og_wstate *s);

/* the audio mapping, one frame: push (0..1, e.g. max(gust, flow)), flash (0..1 kick light), shimmer (0..1),
 * music (0..1 amount), hold. speed_e eases toward speed in log space (band lengths use speed itself); the
 * rate's change per 1/60 s step is capped at OG_RATE_STEP (log). Advances camZ by rate x dt and T by dt; writes rate, lift, sway.
 *   rate = OG_BASE x speed_e x (1 + 1.5 x music x push_eased x music_gate)
 *   lift follows flash x music (OG_LIFT_ATTACK up, OG_LIFT_RELEASE down); sway = 1 + gain x shimmer x music,
 *   eased. dt is clamped to 0..0.1; NaN inputs read as 0.
 * The pad (s->pad): surge_e = the pad's surge (og_pad eased it; no second pole) and the push term is max(music x
 * push_eased x music_gate, surge_e) (surge is not music: neither Music nor Hold gates it); the target is multiplied
 * by speed_mul and clamped to [OG_PAD_RATE_MIN x BASE x speed_e, OG_PAD_RATE_MAX x BASE], under the same rate cap;
 * the lift follows max(flash x music, pad flash). While steer is off rest it also eases the clear corridor
 * (pad_cor_l / _r, two poles: a narrowing with tau per pole = the look-ahead's time / 6, within 0.04 .. 0.35 s,
 * an opening with OG_PAD_COR_WIDEN per pole). With the pad at rest the drive is bit-identical to a run without
 * a pad (unit-tested with memcmp). That is a statement about two runs of this code: the rate expression was
 * reassociated when the pad came in (the push term is now 1.5 x max(music x push_eased x gate, surge_e)), so with
 * music playing its last bits can differ from the code before the pad (v0.2.1), well under the parity bound. */
void og_world_drive(og_wstate *s, float dt, float push, float flash, float shimmer, float music, int hold);
