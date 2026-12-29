# Overgrowth show checklist

Run this on your own setup before show day. Tick as you go.

## Install and add the source

- [ ] `sh tools/install.sh`, then quit OBS fully (Cmd+Q) and reopen it.
- [ ] **Sources > + > Overgrowth** (it appears with no input video needed).
- [ ] Open the source's **Properties**. Leave **Resolution** at 1920 x 1080 and **Pixel size** at 480 x 270 (an exact 4x). On a 1280 x 720 canvas use 320 x 180 or 640 x 360.
- [ ] Under **Audio**, set **Audio source** to Desktop Audio (or the mixer input that carries the music).
- [ ] Play a song. The flight should speed up on the low end and settle back to its base pace in silence. Adjust **Sensitivity**, **Bass**, **Mid**, **High** and **Music amount** until it moves the way you like.

## Pick a place

- [ ] Step through the 18 places in **Place** with a song playing. Each new place should grow in along the path ahead, never cut.
- [ ] Try **Time**, **Season** and **Weather** on the places you like (each glides over about 3 s; a change made during a glide follows right after it, the latest wins). Note the combinations you want for each song.
- [ ] Try **Grow-in** short (about 6 s) and long (about 25 s) and pick what suits the set.
- [ ] Press two place changes in a row during a grow-in. The latest request should win, right after the current one finishes.

## Try Journey

- [ ] Set **Place** to **Journey** and let it run for a few minutes. It should move on to a neighbouring place about every minute (sooner at higher Speed).
- [ ] Set **Time** to **Drift** with it and watch the light move through the day.
- [ ] **Hold** keeps the flight at its base pace if you want it steady for a moment.

## Hotkeys

- [ ] **Settings > Hotkeys**, under the source's name: set *Overgrowth: next place*, *Overgrowth: previous place* and *Overgrowth: Journey on/off*.
- [ ] Set a key for each place you want to jump to directly (*Overgrowth: Old-growth forest* and so on), one per song if that suits the set.
- [ ] Press each key mid-song. The place should grow in and the **Place** setting should follow. At Speed 1 the far edge of the view starts to turn within about 2 s (the new place fades in there over about 4 s), you are in it after about 19 s and it is all around you after about 38 s: press a little ahead of the song.
- [ ] Mind the wait: a key pressed less than about 42 s after the previous place change (Speed 1, default Grow-in) waits for that grow-in to finish, then shows about 2 s later. With Journey on, a key in the first ~25 s after Journey's last place arrived shows in about 2 s; later it waits for Journey's next grow-in.

## Frame time in real OBS

- [ ] Open **View > Stats** with Overgrowth on the show canvas at Pixel size 480 x 270.
- [ ] Watch **Average time to render frame** and **Missed frames** (and **Skipped frames**) for a few minutes while a place grows in.
- [ ] Headless, the shader takes about 4.5 to 6 ms per frame at 480 x 270 on this Mac (`budget` fails above 7.5 ms). At a 30 fps canvas there is plenty of room; at 60 fps, check it on the show machine.
- [ ] If frames are missed, choose one: run the canvas at 30 fps, set **Pixel size** to 320 x 180, or leave as is if it looks fine to you.

## Projector

- [ ] Send the output to the projector at the show resolution.
- [ ] Try **Time = Drift** at the projector: walk the room through a full dawn-to-night cycle and check that night is still readable and day is not too bright.
- [ ] Look from where the audience sits. Check brightness, colour and how the pixels read at that distance (try 320 x 180 and 640 x 360 too).
- [ ] Check the place you most want to open with, and the one you most want to close with.
- [ ] Try **Weather = Petals** on the projector: the petals should read as drifting blossom from the room.

## Only if the show runs on Windows

- [ ] Install from the release zip (see the README) and restart OBS.
- [ ] The first load builds the shader once, about 1 to 2 minutes, then it is cached. Open OBS with the source once before the show so that wait is not on show day.
- [ ] Compare a few places with the Mac and confirm they look the same.

## Show day

- [ ] Add (or show) the Overgrowth source before doors. After a plugin update the first draw on this Mac takes about 2 to 3 s once (the shader compiles); do it before the audience is in.
- [ ] Confirm the audio source still shows movement on the meters before doors.
- [ ] Re-check Stats once on the show machine at the show resolution.
- [ ] Confirm every hotkey you plan to use still fires.
