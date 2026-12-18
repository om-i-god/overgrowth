# Overgrowth: design

*Working name. 2026-12-17.*

An OBS source that flies you forward, forever, through a portal made of nature. Twelve looks: frost, lichen, roots, water, grass, canopy, ferns, old growth, meadow, poppies, iris and bluebonnets. It runs on the GPU, generates everything itself and reacts to the music.

## Why

The user plays live visuals at the **Little Joe and the Dead Boys album release, Lonesome Rose, San Antonio, 2027-01-15, 8 PM**, with MYPILOTIS and Heavy Love on the bill. They already have visuals for some Little Joe songs. Overgrowth covers **everything else: the MYPILOTIS and Heavy Love sets, plus any songs without material.** That means a range of clearly different looks that can carry a whole night, chosen per song or per set.

Understory (their nature plugin) was "a bit weak for this": it's CPU-drawn 2D illustration, with no depth, light or flight. Overgrowth must have **its own identity**. It isn't a Recur patch pack or an Understory fork.

**The feeling (the user's words):** "endlessly moving forward through a nature feedback portal."

## Goals

- The forward flight never stops, never hits a wall and never visibly loops.
- Twelve distinct looks, all approved in mockups (see Look reference).
- Holds up projected behind a band all night: bold, readable from across a bar, not fiddly.
- The music moves it smoothly.
- Runs on the user's Mac (Apple A18 Pro, 5-core GPU, 8 GB RAM) and on Windows (OBS releases with a zip, like their other plugins).

## Anti-goals (a failure even if it works)

- **Looks like AI slop.** The user rejected the first Canopy mockup on these grounds. Tells to avoid:
  - clean, evenly lit, uniform repeated shapes (the first canopy: same green leaf everywhere);
  - glossy symmetrical neon kaleidoscopes or mandalas;
  - everything glowing at once, rainbow gradients;
  - weightless morphing;
  - a fractal zoom where you see the repeat;
  - perfect symmetrical flowers.

  What works instead (confirmed by the user's reactions): silhouettes against light, irregular sizes, real material detail (creases, veins, bites, ragged edges), one limited palette per look, grain.
- **Jolting motion.** Music eases speed and growth. Drum hits only flash the light, never shake or cut (standing rule across their OBS work).
- **Muted and dull.** The user wants saturated, bold colour by default.

## Non-goals (v1)

- Real video or camera input. The user said "we can work substantially on a plugin for actual video later".
- Gamepad, Qt dock, MIDI, code editor.
- Per-look palette editing beyond what's listed below.

## Approaches considered

- **A. Pure zoom feedback:** every frame is the last one scaled toward you, with new material seeded at the vanishing point. It's cheap and the most literal feedback portal, but it's flat, with no parallax, and drifts toward the generic Milkdrop-tunnel look.
- **B. Raymarched 3D tunnel:** real 3D, but too heavy for a 5-core GPU at 1080p. Its smooth glowing SDF look is the closest to AI slop.
- **C. Grown depth layers plus feedback.** **Picked by the user.** A stack of flat layers flies toward the camera at depth-correct speeds, which gives real parallax. Each layer is grown from a natural process. When it passes the camera, it's recycled to the far end and regrown as something new. A feedback pass carries trails between layers.

## How it works (as approved in the mockups)

**Flight.** N = 7 layers spaced evenly in depth `d ∈ (0,1]` (1 = far). Layer coordinates are `q = p · d · 6`, so far layers are small and near ones fill the screen. A flight phase `ph` advances every frame. A layer's identity is `id = slot + floor(ph)`, so a layer keeps its seed for its whole trip, and when it passes the camera it comes back at the far end with a new id and therefore a new seed. Each layer also gets a small random offset and a very slow random rotation. Fade-in happens at the far end (d 1 → 0.8) and fade-out at the camera (d 0.1 → 0.01).

**Shape.** Each layer has an organic hole: radius `0.5 + 0.35 · fbm(direction)`, not a circle. A rim light sits at the hole edge, from the light at the end of the tunnel.

**Growth.** A layer grows as it approaches. The growth front spreads outward from the rim, with a noisy edge, over `d` 1 → 0.45. You watch each layer grow in the distance.

**Processes.** Each look alternates between two processes, chosen per layer by seed with a per-look probability. Each process returns a value and a coverage. Value 0..1 maps through the palette from colour 1 to colour 2. A value below 0 is a silhouette, near the background colour. A value above 1 is lit from behind, toward the light colour.

**Lighting.** Relief comes from screen-space derivatives of `value × coverage`, lit from the direction of the vanishing point. Each layer gets a small colour shift and is blended into the fog colour by depth. A sky glow sits at the vanishing point; it's large and bright for Canopy, which is mostly silhouettes against sky.

**Feedback.** The previous frame is sampled slightly zoomed toward the viewer (×0.972) with a faint noise warp, darkened ×0.9, and blended in with `max()` by a per-look amount.

**Output pass.** Light shafts: 20 samples toward the centre, from the parts brighter than a threshold. Then a soft shoulder, a little film contrast, animated grain and a vignette.

**The twelve looks** (process A / process B, probability of B):

| Look | Processes | Palette (bg, c1, c2, light) |
|---|---|---|
| Frost Hollow | frost feathers / leaf venation, .45 | deep teal-black, teal, ice, ember |
| Lichen Throat | lichen crust / venation, .45 | soot, chartreuse, rust, bone |
| Root Choir | mycelium / venation, .45 | black, oxblood, bone, amber |
| Tide Glass | ripples / erosion channels, .45 | navy, ultramarine, foam, coral |
| Tall Grass | grass blades / moss, .3 | dusk green, green, straw, low sun |
| Canopy Light | leaf clusters / boughs, .3 | deep green, dark green, backlit green, sun |
| Fern Hollow | fern fronds / moss, .35 | dark emerald, emerald, fern, pale light |
| Old Growth | hollow trunk (bark, moss, lichen) / tree-ring slices, .35 | black-brown, bark, moss, lichen |
| Wildflower Meadow | grass / wildflower heads, .55 | dusk green, green, cream, gold |
| Poppy Fall | poppy petals / stamens, .3 | oxblood-black, deep red, poppy red, peach |
| Iris Throat | iris petal walls / stamens, .3 | violet-black, violet, lilac, yellow |
| Bluebonnet Field | bluebonnet spikes only | night blue, blue, periwinkle, cream |

The exact process code, palettes and per-look parameters (sky glow, glow falloff, feedback, relief, light shafts) are in **`look-reference.html`**, next to this doc. It's a working WebGL2 mockup and the source of truth for the look. Port it; don't reinterpret it.

## Music

From the user, earlier: music changes **the speed and light of the flight** smoothly and never jolts. Mapping (my call):
- **Low end / overall flow** pushes flight speed, eased and with momentum.
- **Mids** drive sway (grass, fronds, leaves) and growth speed.
- **Highs** brighten the rim light and light shafts.
- **Drum hits** briefly lift the light only.
- **Silence** keeps a slow idle flight that never stops.

Reuse Recur's `rc_audio` and `rc_flow` (springs with momentum, never more than 0.15 of a step per frame, idle above 0), listening the same way Recur does (`recur_listen`).

## Controls (my call: show-night simple)

- **Look** dropdown (twelve looks).
- **Hotkeys:** next look, previous look, and one per look (12) so a song can map straight to a key.
- **Changing look: overgrow in place (the user's choice, 2026-12-17).** When the look changes, the new look grows over every layer already in flight. It spreads outward from each layer's hole rim with a noisy front (the same growth front as normal growth), nearest layers first, staggered by depth. Flight speed doesn't change, and nothing cuts. A **Transition** slider sets the total time: fast is about 2 s, gentle is about 8 s. During a change, each layer carries its old and new look (process pair, seed and palette) and shows the new one inside its front. Fog, sky glow, light shafts and the feedback amount crossfade globally over the same time. Layers recycled to the far end during or after a change are born in the new look. A change made during a transition waits and starts as soon as the current one completes; if several arrive, the latest request wins (ruling 2026-12-17). At most two looks are ever on screen, and nothing jumps.
  *Rejected:* "fly into it" (only recycled layers take the new look). At the mockup's speed one trip from far to camera is about 64 s, and the near layers that fill the screen switch last, so it's useless for a change at the top of a song.
- **Auto-cycle:** off, or every N minutes (random look, never the same twice in a row).
- **Speed:** base flight speed.
- **Music amount:** 0 to 100 %, with an audio source picker as in Recur.
- **Hold:** freezes flight speed at idle, without stopping the flight.
- **Resolution:** 720p (default on this Mac) or 1080p.

## Constraints

- **Budget:** ≤ 8 ms per frame at 720p on the A18 Pro, for every look, with OBS's other work running. Measure the way Recur does: host test, quiet machine.
- **D3D11 on Windows:** builds and releases via a `v*` tag, CI attaching `*-windows-x64.zip` and `install.ps1`, the same as their other OBS plugins. Follow Recur's lessons: set every uniform on every draw; watch for HLSL-reserved names; derivatives inside branches are risky on D3D11.
- **Mac RAM is 8 GB:** at most 3 parallel builders, `-j2`.
- **Repo:** `~/dev/overgrowth`, GitHub `om-i-god/overgrowth`. Public, so Windows CI is free, as with Recur.
- **Schedule:** a usable build by **2027-01-08**, leaving a week to tune it on a projector before the 15th.

## Timing note

At the mockup's flight rate (`ph` ≈ 0.11/s, N = 7), a new layer arrives about every 9 s, and a single layer takes about 64 s from the far end to the camera. Music can raise the speed, but keep idle at about the mockup's rate: the user approved that pace.

## Left to the builder

- Plugin architecture (single-pass composite as in the mockup, or each layer cached in its own texture and re-rendered only while growing). Pick whatever holds the budget; caching is the likely win.
- How the GLSL mockup is turned into OBS effect files (Recur has a shim and prelude for this).
- Host tests, the contact sheet and the budget harness (copy Recur's patterns).
- Tuning: Wildflower Meadow's flowers should show up more often than in the mockup (in one capture only grass showed). Bluebonnet can look a bit like a warp starfield at speed; keep it reading as flowers.
