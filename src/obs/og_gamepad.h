/* og_gamepad — Overgrowth's own game controller reader, for when Recur is not loaded (Recur owns the pad when it is,
 * and plays Overgrowth through the og_pad / og_cue procs).
 *
 * - One dedicated thread does all of SDL (static SDL3, gamepad only): SDL_Init, the event pump, opening and closing
 *   the pad. It pumps every 8 ms with a pad open and every 500 ms without; the first pad connected wins.
 * - Hand-off: the global proc `void pad_owner(out string name)` is asked before a pad is opened and every 500 ms.
 *   A missing proc, "" or "overgrowth" is free; any other name owns the pad, and the reader then lets go of its pad
 *   and of SDL (it reads nothing while another plugin owns the pad). Overgrowth registers no pad_owner of its own.
 * - Target: the Overgrowth source in the program scene (Studio Mode or not; its visible groups included), else the
 *   first Overgrowth source showing. Each send takes a strong reference by uuid for that one call only.
 * - Sticks and triggers go to og_source_pad raw (og_pad applies the dead zone) when they change; buttons go to
 *   og_source_cue by the addendum's table (SELECT / START on release; together they do nothing). A disconnect, a
 *   lost hand-off, a target change or the reader stopping sends all-rest to the source it was driving.
 * - It starts at OBS_FRONTEND_EVENT_FINISHED_LOADING and stops at OBS_FRONTEND_EVENT_SCRIPTING_SHUTDOWN (before
 *   OBS clears the scenes), else EXIT, else module unload. Its frontend callback is removed in its own EXIT.
 * Built without OG_HAVE_GAMEPAD (no SDL3 / obs-frontend-api, or -DOVERGROWTH_GAMEPAD=OFF) load / unload do nothing and
 * start / stop are not built (the host test's `gamepad` case finds them only in a build with the reader). */
#pragma once

/* obs_module_load: hook the frontend events (start on FINISHED_LOADING, stop on SCRIPTING_SHUTDOWN / EXIT) */
void og_gamepad_load(void);
/* obs_module_unload: unhook (only if EXIT did not) and stop (idempotent) */
void og_gamepad_unload(void);

/* start the reader thread (once; idempotent). start / stop run on one thread at a time (OBS's UI thread). */
void og_gamepad_start(void);
/* stop it and join (idempotent): the source last driven hears all-rest, the pad closes and SDL quits */
void og_gamepad_stop(void);
