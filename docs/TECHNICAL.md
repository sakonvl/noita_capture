# How noita_capture works inside

For using the mod, see the [README](../README.md).

## Overview

- **Capture**: a compute shader converts the finished picture to NV12 at the output size and copies it into mapped memory; no call
  waits for the graphics driver. A thread passes it on to ffmpeg (NVENC, AMF, Quick Sync or x264, whichever works first).
- **Buffer**: encoded H.264 in memory, never on disk. One video frame per game tick, so a replay always plays at a steady 60 (or 30) fps, also when the game itself was crawling:
  lag is not in the replay, neither in the picture nor in the sound.
- **Game data**: `hitbox.lua` reports camera, entities and hitboxes in world coordinates for each game frame. Every video frame
  points at the data of exactly its game frame. Drawing, labels and trails are worked out only when a replay is shown.
- **Camera**: the position the picture was really drawn with, including screen shake. `camera.c` picks it up when the game hands
  `camera_pos` to its last shader (measured: the picture starts at that position + (1, 1)). If that is not possible, the log says so and
  Lua's camera is used: `GameGetCameraPos` - (1, -1) - virtual resolution / 2, without shake. `GameGetCameraBounds` is rounded and
  padded, up to 9 px off at 1080p.
- **Crowds**: up to 2048 entities and 2048 hitboxes per frame; 64 MB of game data, outside the game's own memory. With very many
  projectiles the dots of the trails are drawn further apart.
- **Sound tracks** (`tracks.c`): when a sound starts it is moved into a group of its kind inside Noita's effects bus, so nothing has to
  be found or tapped later; which kind follows from its event name. Each group also runs through copies of the game's own effects, and
  the gain of its compressors and limiter is measured and applied, so a track is as loud as the same sound in the main mix. The main
  track is the game's own mix; while the game is slow it is the sum of the parts. The player's own sounds and the interface are in the
  main track only; recordings (F10) have the main track only. The log says how much of the effects could not be sorted.
- **Damage log**: a hit without a projectile whose attacker is already dead cannot be attributed (the game reports nobody).

## Files

`native/src/`: `main.c` hooks, `rec.c` buffer, `gpu.c` shaders, `camera.c` the picture's camera, `enc.c`/`dec.c` ffmpeg, `audio.c` the main sound, `tracks.c` the separate tracks, `input.c`, `overlay.c` hitboxes,
`damage.c`, `editor.c`, `export.c`, `folder.c`, `name.c`. Lua: `init.lua`, `hitbox.lua`, `damagelog_cb.lua`, `settings.lua`.

`out/capture_log.txt` has all events and, every 10 seconds, frame rate and what the mod costs. ffmpeg's messages are in `out/ffmpeg_*.txt`.

### Sound when the game is slow

The sound follows the same clock as the picture. Every effect is recorded with its own distance to the video, so it starts on the tick
that caused it and then plays at its normal speed. Noita itself stops older explosions when several play (at most 5 nukes, for example).
While the game is slow the mod lets those ring on for the replay only; they are muted in the live game. FMOD's own limits
would silence them too, so the mod raises them in memory: the number of simultaneous explosions, and its Vorbis decoders (32 -> 128).
Both are done only if the code of `fmod.dll`/`fmodstudio.dll` is exactly the one Noita comes with, else they stay as they are and the log says so.
When the decoders still run out (hundreds of sounds a second), new sounds go first and the quietest kept ones end early.

## Tests

- `native/test/run_tests.sh <work dir> <Noita dir>` (Git Bash): a stand-in game draws boxes at known positions; replay pictures,
  exports and recordings of every mode are checked frame by frame.
- `native/test/name_test.c`: the flags of the clip name. `native/test/folder_test.c`: one folder per run.
- `native/test/ingame/`: copied into `out/`, `selftest.lua` runs inside Noita (use a separate copy of the game folder started with
  `-always_store_userdata_in_workdir`, it spawns enemies). `test/align.c` and `outline.pl` compare hitbox outlines with sprites in the export.
  `routing.lua`/`routing.py` play one kind of sound at a time and show the level of every track, `tracks.lua`/`tracks.py` compare the sum
  of the tracks with the main mix (both need a DLL built with `-DNC_DUMP`; it writes 30 MB of sound data per 4 s to `out/`).
  `stress.lua` compares frame times with the recorder off and on in a crowd; `crowd.lua` with `marks.c` measures hitboxes in a crowd.
  `nukes.lua`/`nukes.py` set off 20 nukes one after the other while the game runs at about 9 fps. It passes if all 20 are in the replay, on their tick
  (70 ms at most), ringing out in full, and the clip has one frame per tick. `drops.lua`/`drops.py` compare the live sound with and without the mod.
