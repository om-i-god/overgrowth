# Overgrowth v0.2 — pixel-art flight — design

Date: 2026-12-20. Status: direction approved by the user over three mockup rounds ("love it. lets do
more", then "lets get the plugin going").

## Intent

v0.1's smooth tunnel looks were rejected in OBS: "flying through a colon", "not detailed enough",
"cheap and vibecoded". The user approved a pixel-art replacement: an endless forward flight through
real landscapes, with a horizon, ground and sky and light ahead, rendered at low resolution through
small colour ramps with ordered dither. It must have "way more detail, way more options and way more
variation", and never the same horizon everywhere.

**The look's source of truth is `docs/superpowers/specs/pixel-reference.html`** (mockup v3). Port its
shader and its JS palette/grading tables verbatim; don't recompose them.

## Goals

- 18 places, as in the reference, each with its own horizon, layout and details: Old-growth forest,
  Birch grove, Pine ridge, Cypress river, Fern gully, Tall-grass prairie, Wildflower meadow, Poppy field,
  Bluebonnet hill, Snow forest, Hill Country oaks, Limestone falls, Desert bloom, Coastal dunes,
  Alpine lake, Sunflower field, Redwood giants, Mushroom hollow.
- Settings per source: **Place** (the 18, plus **Journey**: wanders the reference's neighbour graph
  about every 30 s of flight); **Time** (dawn, day, golden, dusk, night, plus **Drift**: slowly cycles);
  **Season** (spring, summer, autumn, winter); **Weather** (clear, mist, rain, snow, petals); Speed;
  Music; Hold; **Pixel size** (320×180, 480×270 default, 640×360 internal); the audio keys as v0.1.
- Changing place grows the new place in, object by object, along the flight path: the reference's
  Journey blend band, not a screen crossfade. Its length comes from the Transition setting. Changes
  to time, season and weather glide the palettes over about 3 s, interpolated on the CPU before
  upload.
- Audio, following the no-stutter rule. Music eases the flight speed (push, the v0.1 eased path, τ 0.6 s).
  The kick lifts the light: one eased ramp step brighter on sky and sun, about 40 ms attack. Shimmer
  strengthens the sway of grass and foliage. Ripple drives sway time, as in v0.1. Nothing cuts or shakes.
- Output: the internal frame is point-sampled up to the output (720p or 1080p, nearest neighbour,
  integer-aligned where it can be). No grain or tone pass on top of the dither.
- Budget: at most 8 ms GPU per frame at 480×270 on the show Mac (A18 Pro). D3D11 first-load
  compile under about 15 s on the CI runner (keep v0.1's lesson: uniform-bounded loops, no inlined
  per-place copies).
- Keep from v0.1: the source shell, og_audio and og_listen, settings writeback, hotkeys (next/prev
  place, per place), the procs, the host-test harness, Windows CI, the release zip.

## Non-goals

- The v0.1 tunnel looks are removed (the old effects stay in git history).
- No feedback/trails pass in v0.2.

## Anti-goals

- A dark centre, tube walls, wet or shiny relief, soft glow sprites, hairlines, or sub-pixel shimmer.
- The same horizon in two places.
- Any jolt: every change eases.

## Approaches

- **Port the mockup shader as one OBS effect (chosen).** The direction is approved and the reference
  is a single fragment shader with uniforms.
- Rewrite per place as separate effects: more files, more D3D compiles, and it drifts from the
  reference.
- Pre-rendered sprites/atlases: new art pipeline, against the procedural endless-variation goal.

## Game controller (phase 2, same release)

The approved controller design (`2026-12-19-overgrowth-controller-design.md`) carries over on top of
the pixel renderer, with these meanings:
- **Steer:** bends the path's meander. Camera x and heading follow the stick, then ease home.
- **Speed bend and Surge:** as designed.
- **Roll:** banks the camera.
- **Trails (L2):** becomes **Mist**, a fog bank swelling in while held.
- **Bloom (Y):** becomes a sun flare, the sky ramp stepped up and eased back.
- **D-pad ◀ ▶ and L / R:** step through places.
- **SELECT:** random place.
- **START:** Journey on or off.

Ownership, procs and the Recur hand-off are as designed. Phase 2 starts after phase 1 is reviewed.

## Left to the builder

- How the reference's per-place code is organised inside one effect (uniform switch tables, loops).
- Exact palette glide and kick constants within the ranges above.
- Host-test cases for the new renderer, covering every place, time, season and weather combination,
  distinctness, the place grow-in with no jolt, and budget.
