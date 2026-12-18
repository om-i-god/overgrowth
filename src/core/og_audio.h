/* og_audio — audio analysis, ported from Understory's us_audio + us_flow (same DSP, renamed us_ -> og_).
 * Plain C, no OBS: push() from the audio thread, update() and og_flow_update() from the video thread.
 * All features are auto-gained to ~0..1 so patches react the same way to quiet and loud mixes. */
#pragma once
#include <stdint.h>

#define OG_NBANDS 32

typedef struct og_audio {
	/* smoothed, auto-gained 0..1. Regions the mix barely uses read low (a pad with no top end has
	 * little high/air), so patches can tell what is really playing. */
	float sub;      /* 20–60 Hz  */
	float bass;     /* 60–250 Hz */
	float lowmid;   /* 250–800   */
	float mid;      /* 800–2.5k  */
	float high;     /* 2.5k–8k   */
	float air;      /* 8k–16k    */
	float level;    /* overall loudness, 0..1 */
	float swell;    /* slow loudness (~8 s), phrase-scale */
	float onset;    /* transient strength, jumps on hits and decays (~0.15 s) */
	int beat;       /* 1 on the frame a transient is detected */
	float kick;     /* kick drum / low hit envelope: jumps on the hit, decays ~0.15 s */
	float snare;    /* snare / clap / mid hit envelope, decays ~0.14 s */
	float hat;      /* hi-hat / shaker / high tick envelope, decays ~0.07 s */
	int kick_hit, snare_hit, hat_hit; /* 1 on the frame that drum was detected */
	float centroid; /* spectral brightness 0..1 (log-frequency) */
	float width;    /* stereo width 0..1 */
	float silence;  /* seconds of near-silence */
	float active;   /* 0..1, eases to 1 while audio is present */
	float bands[OG_NBANDS]; /* log-spaced spectrum 30 Hz..16 kHz, auto-gained; ~0 where the mix is empty */

	/* Flow signals (filled by og_flow_update from the features). Springs with momentum: drums push them,
	 * they glide and settle, never step more than 0.15 in a 60 fps frame, and idle gently (> 0) in
	 * silence. Use these for motion; use *_hit only to spawn things. */
	float flow;     /* overall energy: the current everything rides (rise ~0.3 s, settles over ~1.5 s) */
	float gust;     /* kick + low end (~1-2 s release) */
	float ripple;   /* snare + mids (~0.5 s) */
	float shimmer;  /* hats + highs/air (~0.3 s) */
	float gust_dir; /* -1..1, slow wandering direction (nudged by stereo width) */
	double drift;   /* music clock (seconds-ish): advances at 0.2 + flow per sim second, never stops */
} og_audio;

typedef struct og_analyzer og_analyzer;

og_analyzer *og_analyzer_create(void);
void og_analyzer_destroy(og_analyzer *an);
/* L/R planar float. R may be NULL (mono). Any thread. */
void og_analyzer_push(og_analyzer *an, const float *L, const float *R, int frames, int rate);
/* Video thread: compute features for this frame.
 * sensitivity 0..2 (1 = neutral); gains per region (1 = neutral). */
void og_analyzer_update(og_analyzer *an, float dt, float sensitivity, float bass_gain, float mid_gain,
			float high_gain, og_audio *out);
void og_analyzer_reset(og_analyzer *an);

/* flow signals: momentum-carrying motion drivers built from the audio features (one per source) */
typedef struct og_flow {
	float x[4], v[4];  /* spring position/velocity: flow, gust, ripple, shimmer */
	float hold[4];     /* held drive envelopes (drums decay slowly into the springs) */
	float dir, dir_t;  /* gust direction + its noise clock */
	double drift;
} og_flow;

void og_flow_reset(og_flow *f);
/* Reads a's level/onset/kick/snare/hat/sub/bass/mid/high/air/width and writes a->flow, gust, ripple,
 * shimmer, gust_dir, drift. Springs step on real_dt; drift advances on sim_dt. */
void og_flow_update(og_flow *f, og_audio *a, float real_dt, float sim_dt);
