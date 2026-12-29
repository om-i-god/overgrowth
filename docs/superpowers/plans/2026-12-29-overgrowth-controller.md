# Overgrowth game controller: implementation plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Play Overgrowth's v0.2 pixel flight from a game controller: through Recur's hand-off when Recur is loaded, and through Overgrowth's own SDL3 reader when it isn't.

**Architecture:** A plain-C eased pad model (`src/core/og_pad.{c,h}`) feeds offsets into og_world's camera and drive. Two procs on the source, `og_pad` and `og_cue`, are the only way in. Both input paths call them: Recur's dock in Overgrowth mode, and an optional SDL3 reader thread (`src/obs/og_gamepad.{c,h}`). That reader stays off while a global `pad_owner` proc answers "recur".

**Tech Stack:** C11, libobs 33.0.1, obs-frontend-api, SDL3 (static, the same pinned tag as Recur), CMake, GitHub Actions windows-2022. Recur: C++/Qt dock.

**Spec:** `docs/superpowers/specs/2026-12-19-overgrowth-controller-design.md`, amended by `docs/superpowers/specs/2026-12-29-overgrowth-controller-v02.md`. The addendum's mapping and flight hooks win where they differ.

## Global Constraints

- No jolt: every pad-driven change eases. The pad drive keeps rate change ≤ 5 % per 1/60 s step under any button sequence. A host jump case keeps the worst tile share ≤ `JUMP_SHARE` (0.20) for every bend and button.
- Easing ranges (from the spec): sticks follow in ~0.04 s off centre and glide home in ~0.25 s; surge and mist attack ~0.1–0.3 s and release ~0.3–0.8 s; bloom decays ~1 s; Home glides.
- Proc signatures are exact: `void og_pad(in string json)` takes `{lx,ly,rx,ry,surge,mist}`, where a missing key = 0 and `{}` = all at rest. `void og_cue(in string what)` takes `place_next, place_prev, place_random, season_next, season_prev, weather_next, weather_prev, time_next, flash, hold, bloom, home, journey, keep_speed`. Global proc `void pad_owner(out string name)` is on `obs_get_proc_handler()`.
- Overgrowth builds, loads and runs with no SDL and no pad (`-DOVERGROWTH_GAMEPAD=ON` is the default; OFF builds without SDL). The own reader starts at `OBS_FRONTEND_EVENT_FINISHED_LOADING` on a dedicated thread. It pumps every 8 ms with a pad and every 500 ms without, checks `pad_owner` before opening and every 500 ms, and joins cleanly on unload.
- Target: in Studio Mode, the Overgrowth source in the program scene; otherwise the current scene's, then the first Overgrowth source showing.
- The look at rest doesn't change. With no pad input, parity ≤ 0.02 and the 19 goldens stay identical.
- GPU budget ≤ 8 ms at 480×270 (host `budget`). D3D11 compile ≤ 180 s on CI. Effect rules: every local initialised, no uniform arrays, no `[loop]`/`[branch]`, keep the GL/D3D march in sync.
- Never launch or touch the user's OBS.app. Never run GPU tests while OBS is open (`pgrep -x OBS`). Builds use -j2. Push with git, not gh.
- The public Overgrowth repo names no venue, band or device. Commits end with `Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>`.
- Recur: work on branch `overgrowth-pad` from local main b716ded, in worktree `~/dev/recur-ogpad`. Never touch Recur's main checkout or its other worktrees. Don't push Recur's main.

## Review Focus

1. Buttons mashed (place, season and weather all at once, plus Home mid-surge). Expect them to queue and land through the existing deferred bands and glides with no snap. Owner: Task 1 `pad_jump`.
2. A pad unplugged mid-bend, or Recur leaving Overgrowth mode. Expect every bend to glide home (`{}` payload or no events), never freezing off-centre. Owner: Task 1 `og_pad` `{}` test; Task 2 disconnect path; Task 3 `{}` on mode exit.
3. Recur loaded after Overgrowth's reader has opened the pad. Expect Overgrowth to close the pad within 500 ms so no press acts twice. Owner: Task 2 `pad_owner` re-check (unit-tested with a fake proc).
4. No source on air, or the target removed while the reader holds a pointer. Expect no crash; use weak refs or look the target up again on each event. Owner: Task 2.
5. Steer pushed into the ground or through trunks. Expect the camera clamped to stay above the ground with no clipping. Owner: Task 1 `pad_clamp`.

---

### Task 1: the pad model, flight hooks and procs (Overgrowth)

**Files:**
- Create: `src/core/og_pad.h`, `src/core/og_pad.c`, `tests/test_pad.c`
- Modify: `src/core/og_world.{c,h}` (camera offsets, speed bend, surge/mist/bloom inputs), `src/obs/og_source.c` (procs, per-tick pad step, fog/ray uniforms), `CMakeLists.txt`, `tools/og_host_test.c` (cases), `README.md` (Controller section: mapping table, procs)

**Interfaces:**
- Produces:
  - `typedef struct { float lx, ly, rx, ry, surge, mist; } og_pad_in;`
  - `typedef struct { float steer_x, steer_y, look, speed_mul, surge, mist, bloom, flash; } og_pad_out;`
  - `void og_pad_init(og_pad *p); void og_pad_set(og_pad *p, const og_pad_in *in); void og_pad_cue_bloom(og_pad *p); void og_pad_cue_flash(og_pad *p); void og_pad_home(og_pad *p); void og_pad_step(og_pad *p, float dt, og_pad_out *out);`
  - The procs `og_pad` and `og_cue`, with exact names per Global Constraints. Internal functions `og_source_pad(og_source *, const og_pad_in *)` and `og_source_cue(og_source *, const char *)` are called by the procs and by Task 2's reader (declared in `src/obs/og_source.h`, created if absent).

- [ ] **Step 1: Write failing unit tests** in `tests/test_pad.c`:
  - `pad_follow_and_home`: steer reaches ≥ 90 % of the target within 0.12 s and returns to ≤ 5 % within 0.75 s of release.
  - `pad_empty_rests`: setting `{}` glides every output to rest.
  - `pad_speed_bounds`: speed_mul stays within [0.25, 2.5].
  - `pad_bloom_decay`: bloom is ≤ 10 % after 1.5 s.
  - `pad_home`: all bends are ≤ 5 % after 0.75 s, even mid-surge.
  - `pad_step_bound`: under random input sequences at 1/60 s, the rate multiplier from speed_mul × (surge-boosted push) changes ≤ 5 % per step.
- [ ] **Step 2: Implement og_pad** with one-pole easing, constants inside the spec ranges.
- [ ] **Step 3: Hook og_world.** Add a `pad` member or an `og_world_drive` argument carrying og_pad_out.
  - Camera x += steer_x × 2.5 u. Camera y += steer_y mapped to [ground clearance, +3 u], clamped so the camera stays above the ground at its x.
  - Yaw += look × 0.35.
  - Rate multiplies by speed_mul, clamped to [0.1 × setting, 7.5 × OG_BASE] and kept under the existing OG_RATE_STEP cap.
  - Push = max(music push, surge).
  - Flash input = max(kick, pad flash).
  - Fog terms += mist × (a thick bank).
  - Ray += bloom.
  - Particles use the same camera.
- [ ] **Step 4: Wire the procs.** `og_pad` parses floats (missing = 0, `{}` = rest) and stores the input under the source mutex. `og_cue` maps each cue:
  - place / season / weather / time / hold / journey / keep_speed → settings changes through the existing UI-task writeback, plus the existing request paths (deferred bands, glides).
  - flash / bloom / home → og_pad.
  - `place_random` never picks the current place.
  - `time_next` cycles dawn, day, golden, dusk, night, drift.
- [ ] **Step 5: Write failing host cases**, then make them pass:
  - `pad_jump`: on old_growth, mushroom and dunes, for each of full-stick steer, look, speed bend, surge, mist, bloom, flash and home, apply then release. Then mash place_next + season_next + weather_next within 0.5 s. Worst tile share ≤ JUMP_SHARE.
  - `pad_clamp`: hold steer full down + left for 5 s; the camera y stays ≥ the ground at its x + clearance (read via og_state).
  - `pad_rest`: with `{}` and no cues, frames are bit-identical to no-pad frames.
- [ ] **Step 6:** Full check: ctest green, parity, goldens, budget, `sh tools/install.sh`, push, Windows CI (run id + D3D compile time). Commit.

### Task 2: Overgrowth's own SDL3 reader (Overgrowth)

**Files:**
- Create: `src/obs/og_gamepad.h`, `src/obs/og_gamepad.c`, `tools/og_pad_probe.c`, `tests/test_gamepad_logic.c` (button-edge, chord and ownership logic with SDL stubbed out)
- Modify: `CMakeLists.txt` (`OVERGROWTH_GAMEPAD` option, static SDL3 via FetchContent or a vendored pinned tag matching Recur's, obs-frontend-api), `src/obs/og_plugin.c` (or the module file: start/stop), `.github/workflows/build.yml` (build SDL3 like Recur's CI), `README.md`

**Interfaces:**
- Consumes: `og_source_pad`, `og_source_cue` (Task 1); the global proc `pad_owner`.
- Produces: `void og_gamepad_start(void); void og_gamepad_stop(void);` and the pure logic unit `og_padlogic_*` (edges, chord, mapping → og_pad_in / cue strings).

- [ ] **Step 1: Write failing tests** in `tests/test_gamepad_logic.c` (no SDL):
  - `chord_suppresses`: SELECT+START pressed together then released emits no cue; SELECT alone on release emits `place_random`; START alone emits `journey`.
  - `mapping_table`: every button maps to its cue per the addendum table.
  - `owner_yields`: with a fake `pad_owner` answering "recur", the logic reports "close pad / don't open"; with "", it reports "open".
  - `disconnect_rests`: a disconnect emits `{}` (all-rest input).
  - `axis_deadzone`: values under the deadzone send 0.
- [ ] **Step 2:** Implement `og_padlogic` (pure C) to pass.
- [ ] **Step 3:** Implement the SDL thread in `og_gamepad.c`:
  - SDL_Init(GAMEPAD); pump every 8/500 ms; first pad wins.
  - Check ownership before open and every 500 ms.
  - Resolve the target on each dispatch through obs-frontend-api (Studio Mode program scene → current scene → first showing), holding a strong ref only for the call.
  - Start on FINISHED_LOADING; stop and join on unload.
- [ ] **Step 3b: Probe tool.** Add `tools/og_pad_probe.c` (built only with the option on) that prints pads seen from a non-main thread. Run it on macOS and record the output; no pad being attached is a valid recorded result.
- [ ] **Step 4:** Make the CMake option work and get Windows CI to build SDL3. Verify an OFF build compiles and the host suite passes with the option ON and no pad.
- [ ] **Step 5:** README: the Controller section covers both paths, the mapping, and that Recur owns the pad when loaded.
- [ ] **Step 6:** Full check (as Task 1). Commit and push.

### Task 3: Recur's Overgrowth mode (Recur repo)

**Files:**
- Worktree `~/dev/recur-ogpad`, branch `overgrowth-pad` from b716ded.
- Modify: `src/dock/rc_gamepad.{h,cpp}` (mode recur / text / overgrowth, payloads, cues), `src/dock/rc_panel.*` (Overgrowth labels and the strip tag `PORTAL`), the module file that registers procs (`pad_owner`), `README.md` (Overgrowth-mode table). Plus Recur's existing tests for gamepad logic, if any, or a new focused test matching its conventions.

**Interfaces:**
- Consumes: Overgrowth's `og_pad` / `og_cue` procs, exactly as in Global Constraints.
- Produces: the global proc `pad_owner` answering "recur" only while Recur's SDL gamepad is initialised and pumping, "" otherwise.

- [ ] **Step 1:** Read how text mode works (`m_text`, `st_pad`, `st_cue`, `syncPresence`, `sendPayload`) and generalise it to a three-way mode. SELECT+START advances recur → text → overgrowth → recur, skipping targets with no source on air. Find the Overgrowth source the same way Text Animation's is found (source id `overgrowth`; check `obs_source_get_unversioned_id`).
- [ ] **Step 2: Wire Overgrowth mode.**
  - Sticks + L2/R2 → `og_pad` JSON `{lx,ly,rx,ry,surge,mist}`, sent only when changed. Send `{}` on leaving the mode or when the target changes.
  - Buttons → `og_cue` per the addendum table, with SELECT/START single presses acting on release.
  - Recur's own bends glide home, as they do in text mode.
- [ ] **Step 3:** Panel relabel: Overgrowth mode names each control per the table and shows strip tag `PORTAL`.
- [ ] **Step 4:** Register `pad_owner`.
- [ ] **Step 5:** Build Recur per its README with -j2. Run its tests. Install it to the OBS plugins folder only if that is Recur's normal local flow (it is the same OBS the user runs; the user restarts with Cmd-Q). Push the branch `overgrowth-pad` to origin (not main).
- [ ] **Step 6:** README table for Overgrowth mode. Commit.
