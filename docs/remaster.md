# The remaster: any size, the HUD, the pad, its own speed

What the remaster changes, how, and how each part was checked. `--classic`
leaves all of it out: the original 640x480 at 4:3, as the recompilation ran
before (a 640x480 window, the game's own picture).

```
crazytaxirecomp.exe --run                    the window's size, 1280x720 to start
crazytaxirecomp.exe --run --res 2560x1080    a fixed size, scaled into the window
crazytaxirecomp.exe --run --res screen       the monitor's size
crazytaxirecomp.exe --run --fullscreen       borderless fullscreen (F11, Alt+Enter)
crazytaxirecomp.exe --run --vsync 1          presents wait for the display
crazytaxirecomp.exe --run --rate 50          the PC original's 50 frames a second (60 is the default)
crazytaxirecomp.exe --run --classic          the original: 640x480, 4:3
crazytaxirecomp.ini  [crazytaxi]             resolution=, fullscreen=, vsync=, rate=, pad=
F10                                          the settings menu
```

The window is pcrecomp's shared presenter's (`runtime/present`,
`present_attach`): the game draws it with its own Direct3D 8 device, and the
presenter gives it the F10 settings menu (the resolution, vsync, the pad,
mute, fullscreen), F11 and Alt+Enter, and its place, which it remembers. The
settings are in `crazytaxirecomp.ini` beside the program, made with comments
the first time it runs; the command line wins over it.

Once the presenter has the window, the game's own `SetWindowPos` and style
changes on it are ignored (`shim_SetWindowPos`, `shim_SetWindowLongA`). Its
framework, the DirectX 8 SDK's `CD3DApplication`, puts the window back at its
512x384 bounds after making the device, and makes it a popup when it goes
fullscreen, which it does at the start: the game drew at 512x384 in a
960x540 window, and F11 had no window to come back to.

## Any size

The game's video setup is the DirectX 8 SDK's `CD3DApplication`, and its
sizes are TAXI.CFG's (CTCONFIG.EXE): 320x240 up to 1280x960, all 4:3. The
config loader (sub_00408DA0) turns the resolution index into the screen size
at `0x4F3104` x `0x4F3108`, which the game sets everything up from: the
device's back buffer, the viewport, the 2D's orthographic projection
(sub_00428760), its render targets. A patch after that switch
(`run_lift.py` PATCHES, `ct_game_res`) gives it the remaster's size; the
device hooks (`hook_CreateDevice`, `hook_Reset`) make the back buffer that
size, windowed, presented by copy.

At `resolution=window` (the default) the size follows the window. When the
window takes a new size (dragging its edge, maximizing, F11) the host has the
device's `TestCooperativeLevel` answer `D3DERR_DEVICENOTRESET` once; the
game's own reset path (sub_0040A3C0: its device objects released, `Reset`,
made again) runs, and `hook_Reset` gives it the new size and the game's
globals first. While an edge is being dragged the picture is scaled; the
reset waits for the drag to end. A fixed size (`--res WxH`, `screen`) is
scaled into the window at its own shape, with black bars where the window's
shape differs.

## Hor+

The game sets its 3D projection with `D3DXMatrixPerspectiveFovRH`
(sub_004869E7, through sub_00422F90) for a 4:3 screen: a vertical field of
view of 41 degrees (`_22` 2.6746) and `_11` = `_22` / (4/3). The device's
`SetTransform` hook (vtable slot 37) sets `_11` to `_22` / the real shape: on
a wider screen the vertical view stays and the horizontal one grows (Hor+),
so 16:9 and 21:9 show more of the city beside the road, not a stretched 4:3
picture; on a narrower one (5:4) the 4:3 width stays and the view grows above
and below. Only perspective matrices are touched (`_34` -1 or 1, `_44` 0);
the 2D's orthographic projection is not.

Direct3D 8 (Windows' own `d3d8.dll`) gives each device a vtable of its own,
and puts its state setters back in it at `EndStateBlock`, which the game's
text (the SDK's `CD3DFont`) calls on every reset: a hook made once at
`CreateDevice` was gone by the first frame. The host puts `SetTransform`'s
back at each frame's `TestCooperativeLevel`.

## The HUD and the 2D

The game lays its 2D out in 640x480 and scales it by `0x5BBC08` (the width /
640) as each quad's vertices are built: sprites in sub_00428E30, text one
glyph at a time in sub_00465780. The remaster:

- **The scale is the height's** (`ct_2d_scale`): the height / 480 when the
  screen is wider than 4:3, so the 2D keeps its shape (the width / 640, and
  the 2D centered top to bottom, when narrower).
- **In a run, each quad goes where the 4:3 layout anchors it** (`ct_sprite`,
  `ct_glyph`, patched in after the vertices are built): in the left third of
  640, against the left edge (the time, the destination's picture and name);
  in the right third, against the right edge (the money, the fare, the
  gear); in the middle, centered with the picture. A run is the game's mode
  1 (`0xA575A8`).
- **A string moves as one**: a glyph further along the same line as the one
  before it moves as that one did, decided by where the string starts.
- **Everything else stays whole**: the title, the menus, the loading screens
  and any frame that draws something as wide as the screen keep all their 2D
  centered, the 4:3 picture with room beside it.
- **What the game puts over the world** (the fare's countdown by the
  passenger) is placed from a 3D point the game projects into the layout
  with its own 4:3 projection (sub_00423110). Centered, that lines up with
  the Hor+ picture exactly: on a screen of width W and height H a point at
  4:3 x on the projection plane lands at W/2 + x * 320 * H/480 both ways.

## The pad

See [pad.c](../src/runtime/pad.c). The pad is read with pcrecomp's
`present_pad_read` (XInput, the first controller connected, only while the
game's window is in front). The game's own pad is a Dreamcast one (a
`PDS_PERIPHERAL` at `*0x65256C`, filled from the keyboard and a DirectInput
joystick by sub_00421CB0) with its own key table at `0x6524F0` (TAXI.CFG's).
The Xbox pad goes in both ways:

| Pad | Game |
|---|---|
| left stick | steering, analog (the pad's x1) |
| RT, LT | accelerate, brake, analog (R, L) |
| RB or B | Drive |
| LB or A | Reverse; A also decides in the menus |
| Y | the destination reminder |
| Start | start, pause |
| d-pad | the arrows (menus) |

The buttons press the game's keys inside the keyboard's `GetDeviceState`, so
they behave exactly as the keys do, through the game's own repeat and edge
logic. The stick and the triggers are merged into the game's pad at the end
of its read (`ct_pad_merge`, at both exits): the stick past a quarter of its
travel steers, a trigger past an eighth sets the game's R or L bit and its
depth. The presenter's `controller.ini` mapper is not used: it posts window
messages, and the game reads its keyboard through DirectInput.

`--pad S BUTTONS LX RT LT MS` scripts the pad's state on the game's frame
clock, as `--key` does the keyboard's: buttons in XInput's bits, the stick
-1..1, the triggers 0..1. It stands in for a controller; the test machines
have none.

## Its own speed

The game paces itself: each frame it reads `QueryPerformanceCounter` and
waits out its frame budget (sub_0040B0C0), and when it falls behind it skips
drawing up to four frames in a row while its logic keeps the rate; every 50
frames it lets go of what it is owed, so a stall is not caught up. Its speed
does not depend on the display's.

The PC port set that budget, `0x4C1308`, to 0.02 s: 50 frames a second. The
game's clocks count in 60ths of a second, one a frame, as on the arcade and
the Dreamcast, which ran at 60: the driver select's countdown (959 frames at
`0xAA3EE0`, shown divided by 60) and the run's countdown both took 1.2 real
seconds a second on the PC. The remaster sets the budget to 1/60 s, so the
countdown keeps real time and the game runs at the speed its numbers are in
(`rate=60`, the default). `rate=50` (`--rate 50`) is the PC original's pace;
`--classic` keeps it too.

In a run it keeps that rate whenever the machine draws at least a fifth of
its frames (12 a second at 60): it skips drawing, never its logic. The title
and the menus draw every frame, so there a slow machine slows them.
`--vsync 1` makes each present wait for the display: at 60 a second on a
60 Hz display, one frame a refresh.

## Recording

`--record out.mp4` pipes the presented frames, read from the back buffer, to
ffmpeg (`FFMPEG`, or `ffmpeg` on the PATH): a video frame for each of the
game's frames, a drawn one repeated for those the game skipped drawing, so
the video plays at the game's own speed even where the machine recording it
can't keep that speed. Loading, which stalls the game's frames, is left out.
`--headless` hides the window. A run stopped by `--watchdog`, or ended by the
game, closes the video.

## How it was checked

On netlab, 2026-11-28, with scripted runs ([testing.md](testing.md)): the
fare script on the keyboard, the same on the scripted pad, `--shot`. testbox3
draws with WARP (Windows' software Direct3D); testbox has an RX 6700 passed
through, which Direct3D 8 doesn't list (its one adapter there is the virtual
display's, WARP), so the GPU runs used DXVK's `d3d8.dll` (Direct3D 8 on
Vulkan) beside the exe; the log names the adapter: `AMD Radeon RX 6700
(vendor 1002, device 73DF)`.

| What | How | Result |
|---|---|---|
| Hor+ and the HUD | the fare at 1280x720, 1920x1080 (testbox3) and 2560x1080 (testbox, RX 6700), shot at the same frame (3,301 to 3,303) | the same moment at each; the view widens, the taxi's size stays; time and destination at the left edge, money, fare and gear at the right, the arrow and the passenger's countdown with the picture ([screenshots](screenshots/)) |
| Menus | the mode menu at 1920x1080 | whole and centered |
| `--classic` | the SEGA logo, shot | the same picture (hash `965AAE0F1E6F192B`) as the build before the remaster |
| The countdown | the run's clock (`0xA58E5C`, 60ths) peeked each frame on testbox, shots at frames 2,350 and 2,901 | it drops one a frame; at 60 the game kept 60.0 frames a second, and 551 frames (9.18 s on the clock, 48 to 38) took 9.19 s; at `--rate 50`, the same 551 took 11.02 s |
| The pad | the fare script on `--pad` alone (Start, A, RT, LT, the stick) | the same fare as on the keyboard; `[pad]` lines show the game's pad (R 255, L 255, x1 127) |
| The window | `--window 960x540`, F11 at 25 s and 35 s (`--post`) | the game drew at 960x540 through its start, at 1280x800 fullscreen, at 960x540 again |
| The pace on a GPU | testbox, the RX 6700, the fare at 1920x1080 shown in a 480x270 window | 60.0 frames a second in the run, 45 to 50 of them drawn |
| `--headless --record` | the fare at 640x480 on testbox, recorded | a 51.8 s H.264 video at 60 a second, 3,105 frames, one a game frame, through the pickup; reading back and encoding every frame slowed the menus (they draw every frame) to 31 frames a second there, but the video has the game's speed |
| The first run | no ini on testbox3 | `crazytaxirecomp.ini` written with the defaults and their comments |

On testbox the RX 6700 has no display of its own: every present is copied to
the VM's virtual display, at a cost by the window's pixels (about 9 frames a
second in a 1088x612 window), hence the small window for the pace above.
