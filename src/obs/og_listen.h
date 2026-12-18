/* Overgrowth - listening: one OBS audio source (chosen by name, default "Desktop Audio") feeds the og_audio
 * analyser; each tick turns it into the level/band/drum/flow values the looks react to.
 *
 * Threads: OBS's audio thread pushes samples (the analyser's own mutex guards its ring); hooking, the
 * analyser update and the synthetic feed run on the video thread (og_listen_tick); settings and the feed
 * proc may come from any thread (the listener's mutex). Destroy unhooks before freeing anything. */
#pragma once
#include <obs-module.h>

typedef struct og_listen og_listen;

/* What a frame hears. Every value is 0 with no audio. */
typedef struct {
	float level, bass, mid, high;  /* auto-gained 0..1 */
	float kick, snare, hat;        /* hit envelopes 0..1 */
	float flow;                    /* smooth overall energy 0..1 (x active) */
	float gust, ripple, shimmer;   /* flow-derived motion drivers 0..1 (x active) */
	float active;                  /* 0..1, eases to 1 while sound is present */
} og_listen_out;

og_listen *og_listen_create(void);
void og_listen_destroy(og_listen *l);
void og_listen_defaults(obs_data_t *st);
/* the "Audio" properties group (source list + sensitivity/gains) */
void og_listen_properties(obs_properties_t *props);
/* reads audio_source / audio_sens / audio_bass / audio_mid / audio_high (any thread) */
void og_listen_settings(og_listen *l, obs_data_t *st);
/* video thread: (re)hook as needed, run the analyser for dt seconds, fill *out */
void og_listen_tick(og_listen *l, float dt, og_listen_out *out);
/* "kick120": a synthetic 120 BPM kick/snare/hat pattern (tests); "off" stops it. 0 for an unknown pattern. */
int og_listen_feed(og_listen *l, const char *pattern);
