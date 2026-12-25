# noita_capture

**An instant replay for Noita.** The last 24 seconds of your run are always in memory. Press **F5** and watch them inside the game, with
a log of who dealt how much damage and when, and hitboxes, names and projectile trails if you want them. Zoom in, let the camera follow the shot that got you,
and export the clip as an MP4.

![The replay menu with the damage log](docs/images/replay.png)

- [Install](#install)
- [Quick start](#quick-start)
- [Smooth replays, even when the game lags](#smooth-replays-even-when-the-game-lags)
- [What it can do](#what-it-can-do)
- [Settings](#settings)
- [Keys](#keys)
- [Why is there a DLL and an ffmpeg.exe?](#why-is-there-a-dll-and-an-ffmpegexe)
- [Good to know](#good-to-know)
- [Build it yourself](#build-it-yourself)

## Install

1. Download `noita_capture-v1.0.0.zip` from the Releases page.
2. Close Noita and extract the zip **into your Noita folder**, the one with `noita.exe` in it. (Steam: right-click Noita > Manage >
   Browse local files.) The files end up in `Noita/mods/noita_capture`.
3. Start Noita, open **Mods**, and allow **unsafe mods**. Noita asks for this because the mod loads a DLL; the reason is
   [explained below](#why-is-there-a-dll-and-an-ffmpegexe).
4. Enable **noita_capture** and start a run.

To remove it, delete `Noita/mods/noita_capture`. Your clips are in its `out/clips` folder unless you chose another one, so move them first.

## Quick start

1. Play. The replay buffer starts by itself.
2. Something happened? Press **F5**. The game pauses and the last 24 seconds play.
3. Click a second on the strip at the bottom to start there. **Double-click** a later one to set the end.
4. Press **E**, then **Yes**. The clip is saved as an MP4.
5. **Esc** or **F5** takes you back to the game, exactly where you left it.

## Smooth replays, even when the game lags

A normal screen recorder films in real time. When Noita simulates half the screen exploding and drops to 15 fps, the recording shows a slideshow.

This mod records by **game tick** instead. Noita's world moves in ticks, 60 for every second of game time, and every tick becomes one video
frame. If a second of game time took four real seconds to compute, the replay still has all 60 of its frames and plays them in one second.
The lag isn't in the replay, only what happened.

| | Real-time recorder | noita_capture |
| --- | --- | --- |
| Game runs at 60 fps | smooth | smooth |
| Game crawls at 15 fps | a slideshow in slow motion | the same scene at full speed, 60 fps |
| Sound while it crawls | stretched out over the lag | every sound starts on the tick that caused it |

The **sound** follows the same clock. Each effect is placed on its tick and plays at normal speed. While the game is slow, explosions
that Noita would cut off early ring out in the replay. If you set off 20 nukes in a row and the game crawls, you still hear 20 nukes.

This also means that a replay can be shorter than the time you spent looking at the lag. It holds 24 seconds of *game* time. In the
30 fps modes, every second tick is recorded.

## What it can do

### Hitboxes, names and trails

![Hitboxes, names and trails in the full window](docs/images/hitboxes.png)

Green is Mina, red is enemies and their shots, and each projectile says who fired it. The hitboxes are recorded with every frame, so they fit the
picture exactly, including during screen shake. They are only drawn in the replay, never over your game.

**Everything is off at first**, so a replay opens as the plain picture. *Toggle Hitbox Data* switches each kind on or off while you watch:

![The Hitbox Data panel](docs/images/toggles.png)

To have some of them on every time you open the replay menu, choose them in the [settings](#settings). They are always recorded, so you can
switch them on for something that has already happened.

### Damage log

Shows every hit you took from an enemy, with the time, who it was and how much. **Click a hit to jump to it.** A hit without a projectile whose attacker is already
dead can't be listed, because the game doesn't say who it was.

### Navigator, zoom and Auto Cam

![Auto Cam following Mina at 3x zoom](docs/images/autocam.png)

**N** opens the navigator: the whole picture in small, with a frame around the part you see. Drag the frame or the slider, or use the
mouse wheel over the replay. It zooms up to 12x and keeps the pixels sharp.

**K** turns on **Auto Cam**, which follows something for you:

| Option | Follows |
| --- | --- |
| Last Hit Taken | the enemy for a second, then its shot until it hits, then Mina. Also works after a death |
| Mina | Mina |
| Mina's Projectiles | one shot after the other, with Mina in between |
| Mina, then Projectile | Mina, then her last shot, staying a moment with what it hit |
| Enemy | the enemy you click on in the replay (it gets a yellow box) |
| Enemy, then Projectile | that enemy, then its last shot |

### Slow motion

Click the speed (*100%*) for 25, 50 or 75%. With **Smooth slow motion** on in the settings, the pictures in between are calculated, so
slow motion still shows 60 different pictures a second. This is experimental: the in-between pictures are guesses, and explosions or sparks can smear.
Pausing and stepping always show real frames.

### Separate audio tracks

![Audio track selection](docs/images/audio.png)

Listen to the main mix, or to any combination of projectiles, enemies, environment and music.

### Export

![Export prompt](docs/images/export.png)

**E** exports the selected part the way you are watching it: same speed, same zoom, same Auto Cam. Hitboxes, names and trails are in the video if
they are on. The MP4 has five named audio tracks: Main, Projectiles, Enemies, Environment and Music. Players use the main mix; a video
editor shows all five.

You can also record without a limit: **F10** starts and stops a recording to a file. It has the plain picture and the main mix.

## Settings

*Options > Mod settings > noita_capture.* Changes take effect right away.

![The settings page](docs/images/settings.png)

| Setting | Default | What it does |
| --- | --- | --- |
| Video output | 1080p 60 fps | Size and frame rate of replays, clips and recordings: 1080p60, 1080p30, 720p60, 270p30, or *No output* |
| Separate audio tracks | On | Records projectiles, enemies, environment and music as tracks of their own |
| Smooth slow motion | Off | Calculates the pictures in between at 25, 50 and 75% (experimental) |
| Start automatically | On | Starts the buffer when a world is loaded. Otherwise press F6 |
| Shown when a replay opens | all Off | Six switches for what is on each time you open the replay menu: entity hitboxes, entity labels, enemy projectile hitboxes, player projectile hitboxes, projectile labels, projectile trails |
| Folder | `mods/noita_capture/out/clips` | Where videos go. *Choose* and *Open* work in the pause menu during a run, not in the main menu |
| One folder per run | Off | Puts a run's videos in their own folder once there are at least two |
| Clip name | `Noita_Replay_$MM-DD-YY$_($SEED$)` | File name of exported clips, with the flags below |

*No output* keeps replays in the game (720p60, from memory) and writes no videos.

| Flag | Becomes |
| --- | --- |
| `$MM-DD-YY$` | the date, in any order, also with `YYYY` |
| `$HH-MM-SS$` | the time |
| `$SEED$` | the world seed |
| `$VERSION$` | Noita's build date, such as `Jan-25-2025` |
| `$COORDS$` | where you were, such as `227,-86` |
| `$LENGTH$` | the clip's length, such as `6s` |

## Keys

| While playing | |
| --- | --- |
| F5 | open the replay |
| F6 | replay buffer on/off |
| F8 | show the status |
| F9 | screenshot |
| F10 | start/stop recording to a file |

| In the replay | |
| --- | --- |
| Space | pause |
| Left / Right | one frame back/forward, hold to repeat |
| Click / double-click on the strip | set the start / the end |
| Tab | full window |
| N | navigator |
| Mouse wheel, drag | zoom, move the picture |
| K | Auto Cam on/off |
| M | mute |
| E | export |
| Esc, F5 | back to the game |

## Why is there a DLL and an ffmpeg.exe?

You should be careful with programs inside mods. This is what the two files are for and how to check them.

**`native/capture.dll` is the recorder.** Noita mods are written in Lua, and Lua in Noita can't read the finished picture from the graphics card,
hear the game's sound or draw a replay menu over a paused game. The DLL does that. Everything in it is built from the C code
in [`native/src`](native/src).

- It works inside Noita only. To see each frame, the sound and the keys, it hooks a few of the game's own functions in memory. It
  never changes Noita's files.
- It has no network code. It sends nothing and downloads nothing.
- It writes to the mod's `out` folder (clips, screenshots, log files) and to the video folder you choose.
- It starts one other program, the `ffmpeg.exe` next to it. *Open* in the settings opens your video folder in Explorer.

**`ffmpeg.exe` turns pictures into video.** [FFmpeg](https://ffmpeg.org) is the free, open-source video tool that many video programs
are built on. Raw 1080p60 video is about 190 MB per second, so 24 seconds would never fit in memory. FFmpeg compresses it while you play, on the graphics
card if possible, reads it back for the replay and writes the MP4. The one in the zip is the *essentials* build 7.1.1 by
[Gyan Doshi](https://www.gyan.dev/ffmpeg/builds/), one of the Windows builds that ffmpeg.org links to.

**Noita's "unsafe mods" warning** appears because this mod needs access that ordinary mods don't get: loading the DLL.

**If you'd rather not trust my files:**

- Build the DLL from source with `build.bat` ([below](#build-it-yourself)).
- Delete `ffmpeg.exe` and run `get_ffmpeg.bat`. It downloads FFmpeg from Gyan's own GitHub releases.
- Check the downloads against the checksums on the release page, or upload them to a scanner such as VirusTotal. The DLL isn't signed and it hooks a game,
  so a scanner may be suspicious of it.

## Good to know

- **Needs** Windows and a graphics card with OpenGL 4.3 or newer for the fastest path. Made and tested with Noita's January 25, 2025 build.
- **Graphics cards:** it uses the video encoder of NVIDIA, AMD or Intel cards, and the processor if none works. I could only test on one
  NVIDIA card (RTX 3080), so reports from others are welcome.
- **Cost:** on that PC, about 0.05 ms per frame for grabbing the picture and up to 0.25 ms for collecting hitboxes in a big fight. A frame at 60 fps has 16.7 ms.
- **Memory:** about 144 MB for 24 seconds of 1080p60, plus 64 MB for the hitbox data. The buffer is never written to a file.
- **Known problem:** on NVIDIA, the game can stay a little slower after a visit to the replay menu. It's rare and I don't know the cause. Restarting Noita
  fixes it.
- **Something wrong?** `mods/noita_capture/out/capture_log.txt` says what happened. Please attach it to your report, and check it first: it contains the folder paths on your PC.

## Build it yourself

1. Install [MSYS2](https://www.msys2.org) and, in its terminal, the 32-bit compiler: `pacman -S mingw-w64-i686-gcc`
2. If Noita isn't in Steam's usual folder, put its path into a file called `noita_dir.txt` next to `build.bat`.
3. Run `get_ffmpeg.bat`, close Noita, then run `build.bat`. It builds the DLL and copies the mod into Noita's mods folder.

How it all works inside, and how to run the tests: [docs/TECHNICAL.md](docs/TECHNICAL.md).

## License and credits

noita_capture is free to use, change and share under the [MIT License](LICENSE). That covers this mod's own code, not FFmpeg or Noita's artwork.

Noita, its artwork and its sounds belong to [Nolla Games](https://nollagames.com). The small enemy icons in the damage log are Noita's.
FFmpeg is licensed under the GPL; see [licenses/ffmpeg.txt](licenses/ffmpeg.txt). This mod isn't made or endorsed by either.
