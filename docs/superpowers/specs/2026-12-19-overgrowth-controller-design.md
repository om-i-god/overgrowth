# Overgrowth game controller — design

Date: 2026-12-19. Status: approved in conversation ("cool"); builder-checked.

## Intent

Play Overgrowth from a game controller during a live set, "similar to Recur": steer through the
portal, burst it forward on a hit, switch looks on cue. The controller makes Overgrowth an
instrument rather than a screensaver for the songs and sets that have no other visuals.

## Goals

- One controller plays Overgrowth with the mapping below; every move eases (the user's rule: music
  eases motion, hits only flash light; never a jolt or stutter).
- **With Recur loaded:** Recur keeps owning the pad. SELECT + START cycles
  Recur → Text Animation → Overgrowth → Recur, skipping any target with no source on air.
- **Without Recur:** Overgrowth reads the pad itself (static SDL3, same pinned release as Recur) and
  plays the same way. It never reads the pad while Recur owns it, so a press never acts twice.
- Target: in Studio Mode the Overgrowth source in the **program** scene, else the first Overgrowth
  source showing.
- Recur's dock PAD page relabels its controls for Overgrowth mode and its strip shows a mode tag.

## Non-goals

- Nothing drawn on the output. No new dock in Overgrowth (it has no Qt).
- No MIDI. No remapping UI. No change to Text Animation.

## Anti-goals

- A controller press acting on two plugins at once.
- Any bend or button that snaps the picture.
- Overgrowth crashing, stalling or failing to load when SDL or a pad is absent.

## Approaches

- A) Join Recur's hand-off only — smallest, but Overgrowth needs Recur loaded.
- B) Overgrowth's own SDL reader only — standalone, but double actions with Recur loaded.
- **C) Both (user's pick):** join the hand-off, plus Overgrowth's own reader that steps aside when
  Recur owns the pad. The moves live once in Overgrowth; both paths feed them.

## The mapping (approved)

| Control | Does to Overgrowth |
| --- | --- |
| Left stick | **Steer**: the vanishing point drifts toward the push, eases home on release |
| Right stick ↕ | **Speed bend**: up faster, down slows nearly to a drift (springs back) |
| Right stick ↔ | **Roll**: the tunnel turns (springs back) |
| R2 (hold) | **Surge**: forward burst, swells in and fades out like the music push |
| L2 (hold) | **Trails**: feedback deepens into long smears while held |
| D-pad ◀ ▶ | previous / next look, overgrowing with the Transition setting |
| D-pad ▲ ▼ | Speed setting up / down (persists) |
| L / R | previous / next look with a quick 2 s overgrow |
| A (right face) | **Flash**: a light hit, like a kick |
| X (top face) | **Hold** on / off (the existing Hold, eased) |
| Y (left face) | **Light bloom**: shafts swell, ease back over ~1 s |
| B (bottom face) | **Home**: every bend glides back to the settings |
| SELECT | random look (never the current one) |
| START | Auto-cycle on / off |
| L3 / R3 click | **Keep**: that stick's bend becomes the setting (steer offset / Speed) |

Face buttons by position, named with the usual letters of a standard gamepad. SELECT and START act on
release; pressed together they are the hand-off chord (with Recur) and do nothing alone (without).

## Architecture

**Overgrowth (plugin):**
- `src/core/og_pad.{c,h}` (plain C, unit-tested): targets set from input, eased state stepped on the
  video clock. Sticks follow in ~0.04 s off centre, glide home ~0.25 s; surge/trails attack ~0.1 s,
  release ~0.3–0.6 s; bloom decays ~1 s; Home and Keep glide. Exposes the eased values the flight
  and effects read. Same shape as Text Animation's `st_pad`.
- Flight model: steer offsets the vanishing point (uniform), roll rotates layers, speed bend
  multiplies the rate (clamped ≥ a drift floor), surge adds to push through the existing eased path.
  Trails raises feedback; bloom raises shafts; flash uses the existing eased flash.
- Procs, mirroring Text Animation's: `og_pad(in string json)` — `{lx,ly,rx,ry,surge,trails}`
  (missing = 0, `{}` = all at rest) and `og_cue(in string what)` — `look_next, look_prev,
  look_next_quick, look_prev_quick, look_random, speed_up, speed_down, flash, hold, bloom, home,
  auto, keep_left, keep_right`. Settings changes (look, speed, hold, auto, keep) go through the
  existing UI-task writeback so the properties dialog stays true.
- `src/obs/og_gamepad.{c,h}`: optional own reader, static SDL3 (gamepad/joystick/HIDAPI only),
  `-DOVERGROWTH_GAMEPAD=ON` default, builds and runs without SDL. Started in
  `obs_module_post_load`; only if no other plugin owns the pad (see below). Pumps SDL on the OBS UI
  thread (as Recur does), every 8 ms with a pad, 500 ms otherwise; first pad wins. It resolves the
  target and calls the same internal functions the procs call.
- Pad ownership: a global proc on `obs_get_proc_handler()`, `void pad_owner(out string name)`.
  Recur registers it (answers "recur") when its SDL gamepad is built in. Overgrowth's reader stays
  off if the proc exists at post-load, and re-checks while running (a later-loaded Recur wins: the
  Overgrowth reader closes its pad and stops).

**Recur (dock, `src/dock/rc_gamepad.*`, panel, handheld):**
- Mode becomes recur / text / overgrowth; SELECT + START advances through those that have a source
  on air (Overgrowth found like Text Animation: program scene in Studio Mode, else first showing).
- Overgrowth mode: sticks + L2/R2 → `og_pad` payload (sent only when changed, `{}` on leaving the
  mode or target change); buttons → `og_cue`. Recur's own bends glide home, as in text mode.
- PAD page and strip relabel for Overgrowth (strip tag `PORTAL`; bottom line names each control).
- Registers the `pad_owner` proc. README table for Overgrowth mode.

## Constraints

- OBS 33.0.1, macOS arm64 + Windows x64 CI (both repos). Overgrowth's Windows CI builds SDL3 the way
  Recur's does (pinned tag). Max -j2 locally; don't launch the user's OBS.
- No stutter: every pad-driven change eased; flight tests pin per-step bounds as Hold's does (≤5 %
  rate change per 1/60 s step under any button sequence).
- Public Overgrowth repo: no venue/band/device names.
- Recur's local main is ahead of origin (round 11, unpushed); Recur work goes on a branch from it.

## Left to the builder

Exact easing constants within the ranges above, the steer range (keep the vanishing point inside
the middle ~60 % of the frame), speed bend range (≈0.25×–2.5×), roll range (±~35°), the drift floor,
and the label wording on Recur's PAD page.

## Builder-check answers (designer's calls)

1. **Own-reader thread:** a dedicated SDL thread in `og_gamepad` (Overgrowth has no Qt and OBS has
   no repeating UI timer). SDL_Init(GAMEPAD), event pump and pad open/close all on that one thread;
   8 ms with a pad, 500 ms without. It calls the same thread-safe entry points as the procs
   (targets under the source's mutex); settings writes still go through OBS_TASK_UI. Clean join on
   module unload. A `tools/og_pad_probe.c` confirms on macOS that pads are seen off the main thread.
2. **Frontend API:** Overgrowth links obs-frontend-api (Recur already does) for Studio Mode's program
   scene; outside Studio Mode, the current scene, then the first Overgrowth source showing.
3. **Start order:** the own reader starts at `OBS_FRONTEND_EVENT_FINISHED_LOADING`, never at
   post-load, so every module has registered by then.
4. **Ownership is live:** `pad_owner` answers "recur" only while Recur's SDL gamepad is initialised and
   pumping, "" otherwise. Overgrowth's reader checks it before opening and every 500 ms; while the
   answer is "recur" it keeps no pad open (closing one if it had it).
5. **Steer and roll in the shader:** parallax-correct: the vanishing-point offset is applied to `p`
   scaled by each layer's depth (deep layers shift most), roll rotates `p` about the shifted centre.
   Early-out bounds widen by the steer magnitude; `earlyout_equiv` gains a steered + rolled case.
6. **Keep / Home:** new persisted settings `steer_x`, `steer_y` (−1..1, default 0, sliders in the
   properties) and the existing Speed. Keep writes them; Home glides every bend back to them.
7. **Speed:** the bend multiplies the Speed setting (0.25×–2.5×); the effective rate is clamped to
   [0.1 × setting, 7.5 × base]; D-pad ▲▼ steps Speed by 0.25 within 0.25–3.0. The ≤5 %/step bound
   holds for the eased bend.
8. **Naming / chord:** `surge` / `trails` are Overgrowth's names on purpose. On both paths SELECT and
   START act on release, and a SELECT+START chord suppresses both release actions.
