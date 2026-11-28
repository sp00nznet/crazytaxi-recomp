# Testing

There is no conformance harness yet ([ROADMAP.md](../ROADMAP.md)). What there
is: scripted keys and screenshots on the host, timed on the game's own frames,
so a run can be repeated headless and checked by its pictures.

## Scripted input and shots

Scripts are timed on the game's own frames, counted at each frame's device
test whether the frame is drawn or not (the game skips drawing when it falls
behind, never its logic), so a run on a slow machine follows the same
script. A time S means frame S*50 at either rate (the PC original's 50 a
second; at the remaster's 60 it comes after S/1.2 s), so a script plays the
same frames either way. Loading stalls that clock, so a script survives a
slow disk.

- `--key S DIK MS`: from game second S (frame S*50), the keyboard's
  `GetDeviceState` answer has key DIK (a DirectInput scan code) held for MS ms
  of game time. The game's keys (its table at 0x006524F0): Enter starts and
  pauses, A decides, the arrows drive (Up accelerates, Down brakes).
- `--pad S BUTTONS LX RT LT MS`: from game second S, the Xbox pad reads as
  BUTTONS (XInput's bits: Start 0x10, A 0x1000, B 0x2000, LB 0x100, RB 0x200,
  Y 0x8000), the left stick at LX (-1..1) and the triggers at RT and LT
  (0..1), for MS ms. It stands in for a controller (the test VMs have none);
  where steps overlap, the last one given wins. `[pad]` lines say what the
  game's own pad then reads.
- `--shot S FILE`: the back buffer at game second S, as a .bmp (up to 8); the
  line says the frame, the game's frame and the real time since the first.
- `--record out.mp4`: the drawn frames to ffmpeg (`FFMPEG`, else `ffmpeg` on
  the PATH), a video frame for each of the game's frames: the game's speed,
  however slow the machine recording it.
- `--peek ADDR`: a dword of the game's, printed whenever it changes
  (`0xA575A8` is the game's mode: 0 the title, 3 the menus, 1 a run).
- `--post S VK`: at game second S, a key (a Windows virtual-key code) pressed
  and let go at the window as messages: the presenter's keys, F11 (`0x7A`)
  for fullscreen, F10 (`0x79`) for the menu.
- `--sprites S N`: every 2D quad, string and projected point of N game frames
  from S, with its place in the 640x480 layout.
- `--counters S1 S2`: the game's data at S1 and at S2 compared: every dword
  that went down by about the frames between (a countdown) is printed.
- `--headless` keeps the window hidden; `--watchdog S` stops the run after
  S seconds and says where the game was. Runs are muted unless `--sound`
  (and always with `PCRECOMP_MUTE=1`).

Run them from a logged-on session (a scheduled task on a test machine), not
straight from SSH: Direct3D wants the desktop (from SSH, session 0, the game
stops at "DirectX Graphics Error"). The log's `[d3d8] adapter` lines name the
adapters Direct3D 8 has and the one the game drew on. On a VM whose GPU is
passed through without a display of its own, Direct3D 8's only adapter is the
virtual display's, which is WARP: software, however fast the GPU.

## A fare

Enter every 2 s to the mode menu, A three times (Arcade, Arcade rules), then
drive. In `cmd /v:on`:

```
set K=
for /l %t in (2,2,30) do set K=!K! --key %t 0x1C 200
build\crazytaxirecomp.exe --run --headless --watchdog 250 %K% --key 31 0x1E 200 --key 33 0x1E 200 --key 35 0x1E 200 ^
  --key 44 0xC8 1800 --key 45.8 0xD0 2500 --key 49 0xC8 1700 --key 49.1 0xCD 250 --key 50.7 0xD0 2500 --shot 56 fare.bmp
```

Passing looks like [screenshots/fare.png](screenshots/fare.png): the taxi on
its wheels, a customer aboard, bound for the cable car stop. The taxi's path
depends on the frame times, so a run can miss the customer; a lift from
pcrecomp `main` instead leaves the taxi on its side and frozen within a few
seconds.

## Other flags

| Flag | |
|---|---|
| `--run` | enter the game (without it: map, bind and stop) |
| `--res window\|screen\|WxH`, `--window WxH` | the size the game draws at, and the window's first size ([remaster.md](remaster.md)) |
| `--fullscreen`, `--windowed`, `--vsync 0\|1`, `--no-pad` | the window and the pad, over the ini |
| `--classic` | the original: 640x480 at 4:3, none of the remaster's display |
| `--exclusive` | let the game go fullscreen as the original does (a display mode change) |
| `--game DIR`, `--exe FILE` | the game folder (default `game`) and the exe to map (default `work\CRAZY_TAXI_PC.EXE`) |
| `--args "..."` | switches passed to the game's own command line |
| `--sample` | sample where the game spends its time |
| `--native-trace`, `--callbacks` | one line per call into Windows, or back from it |
