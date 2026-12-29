/* og_source — the Overgrowth OBS source (og_source.c). The controller's two ways in, shared by the procs
 * (`og_pad`, `og_cue`) and the plugin's own gamepad reader: both are safe from any thread. */
#pragma once
#include "core/og_pad.h"

typedef struct og_source og_source;

#define OG_SOURCE_ID "overgrowth_source"

/* the pad's raw input (sticks -1..1 up / right positive, triggers 0..1; og_pad.h); eased on the next ticks.
 * All zero = at rest. */
void og_source_pad(og_source *f, const og_pad_in *in);

/* a controller cue: place_next, place_prev, place_random, season_next, season_prev, weather_next, weather_prev,
 * time_next, flash, hold, bloom, home, journey, keep_speed. Settings changes go through the settings (the
 * properties dialog follows) and the eased paths (grow-in bands, glides). Returns 0 for an unknown cue (logged). */
int og_source_cue(og_source *f, const char *what);
