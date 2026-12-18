# Overgrowth show checklist

Run this on your own setup before show day (album release show, 2027-01-15). Tick as you go.

## Install and add the source

- [ ] `sh tools/install.sh`, then quit OBS fully (Cmd+Q) and reopen it.
- [ ] **Sources > + > Overgrowth** (it appears with no input video needed).
- [ ] Open the source's **Properties**. Set **Resolution** to 1280 x 720 and **Detail** to Standard (half size).
- [ ] Under **Audio**, set **Audio source** to Desktop Audio (or the mixer input that carries the music).
- [ ] Play a song. The flight should speed up on the low end and settle to a slow idle in silence. Adjust **Sensitivity**, **Bass**, **Mid**, **High** and **Music amount** until it moves the way you like.

## Hotkeys

- [ ] **Settings > Hotkeys**, under the source's name: set *Overgrowth: next look* and *Overgrowth: previous look*.
- [ ] Set a key for each look you want to jump to directly (*Overgrowth: Frost Hollow* and so on), one per song if that suits the set.
- [ ] Press each key mid-song. The look should overgrow in place and the **Look** setting should follow.

## Transitions

- [ ] Play a song and change look a few times. Try **Transition (s)** at about 2 (fast) and about 8 (gentle) and pick what suits.
- [ ] Press two hotkeys in a row during a transition. The latest request should win, right after the current one finishes.
- [ ] Try **Auto-cycle (minutes)** if you want it hands-off (0 is off). **Hold** keeps the flight at idle pace if you want it still for a moment.

## Frame time in real OBS

- [ ] Open **View > Stats** with Overgrowth on the 720p canvas at Detail = Standard.
- [ ] Watch **Average time to render frame** and **Missed frames** (and **Skipped frames**) for a few minutes while a look transition runs.
- [ ] Headless measurements on this Mac were about 10 to 16 ms per frame at Standard under load, against an 8 ms target for 60 fps, so check this on the real show machine.
- [ ] If frames are missed, choose one: run the canvas at 30 fps, lower **Detail**, or leave as is if it looks fine to you.

## Projector

- [ ] Send the output to the projector at 720p.
- [ ] Walk the room, or look from where the audience sits. Check brightness, colour and the lit edges.
- [ ] Check the look you most want to open with, and the one you most want to close with.

## Looks to judge by eye

- [ ] **Root Choir**: watch it for a minute. It was brightened so it never goes near-black. If it now feels too lit, say so (there is a one-line revert).
- [ ] **Wildflower Meadow**: it can go 30 to 40 s with only flecks of flowers. Note whether that bothers you.
- [ ] **Bluebonnet Field**: the spike tips can streak at Speed 2. Note whether that bothers you.

## Only if the show runs on Windows

- [ ] Install from the release zip (see the README) and restart OBS.
- [ ] The first load compiles shaders for about 10 s, once per install. Create the source ahead of time so that wait is not on show day.
- [ ] Look at a relief-heavy look (Root Choir or Old Growth) and confirm the lighting matches the Mac: lit edges on the same side.

## Show day

- [ ] Confirm the audio source still shows movement on the meters before doors.
- [ ] Re-check Stats once on the show machine at the show resolution.
- [ ] Confirm every hotkey you plan to use still fires.
