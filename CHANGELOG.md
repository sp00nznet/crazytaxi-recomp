# Changelog

All notable changes to this project are documented here. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and the project uses
[Semantic Versioning](https://semver.org/).

## [Unreleased]

### Added

- The remaster ([docs/remaster.md](docs/remaster.md)); `--classic` is the
  original 640x480 at 4:3:
  - **Any size, widescreen included**: the game draws at the window's own
    size, and again at a new one when the window is resized (the game's own
    device reset, asked for through `TestCooperativeLevel`), or at a fixed
    `--res WxH` scaled into the window. Its screen size (`0x4F3104`) is
    patched after TAXI.CFG's switch (`run_lift.py` PATCHES).
  - **Hor+**: the game's `D3DXMatrixPerspectiveFovRH` projection keeps its
    vertical view and widens to the screen (`SetTransform`), so 16:9 and
    21:9 show more of the city, not a stretched 4:3 picture.
  - **The HUD where the 4:3 layout means it**: the 2D's scale is the
    height's, and each sprite and string goes against the edge its third of
    the 640 layout is on; menus and the title stay whole, centered.
  - **An Xbox pad** through pcrecomp's `present_pad_read`: the stick steers
    and the triggers accelerate and brake, analog, through the game's own
    Dreamcast pad; the buttons press the game's keys (gears on RB/LB and
    B/A, Start, Y for the destination). `--pad` scripts it for test runs.
  - **The shared presenter's window** (`present_attach`,
    sp00nznet/pcrecomp#216): F10 settings (resolution, vsync, the pad, mute,
    fullscreen), F11 and Alt+Enter borderless fullscreen, a resizable window
    that comes back where it was; `crazytaxirecomp.ini` beside the program,
    written with the defaults on the first run; `--res`, `--fullscreen`,
    `--windowed`, `--vsync`, `--window`, `--no-pad`. The game's own
    `SetWindowPos` and style changes on the window are ignored once the
    presenter has it (its SDK framework shrank it to 512x384 and made it a
    popup at the start).
  - **The arcade's 60 frames a second**: the game's frame budget (`0x4C1308`)
    is 1/60 s where the PC port's was 0.02 s. Its clocks count 60ths of a
    second, one a frame, so at 50 its countdown took 1.2 s a second; it now
    keeps real time. `rate=50` (`--rate 50`, `--classic`) is the PC pace.
  - `--record out.mp4`: the presented frames, piped to ffmpeg, a video frame
    for each of the game's frames, so the video has the game's speed
    whatever the recording machine's.
- `--peek ADDR` (a dword of the game's, printed when it changes), `--post S
  VK` (a key at the window as messages: F11), `--sprites S N` (the 2D's
  quads, strings and projected points), `--counters S1 S2` (the game's
  countdowns, found by what went down between two times).
- The log names the Direct3D adapters and the one the game drew on.

### Changed

- Lifted from pcrecomp main (8,483 functions cataloged, 8,485 lifted, 0
  errors).
- `--fullscreen` is the remaster's borderless fullscreen; the original's
  exclusive fullscreen is `--exclusive`.
- `--shot`, `--key` and `--pad` count the game's own frames, drawn or not
  (S is frame S*50 at either rate), not the frames drawn: a slow machine
  skips drawing, and a script timed on what was drawn ran slow.
- Muted unless `--sound`, or when the ini's `[sound] mute` or
  `PCRECOMP_MUTE=1` says so.

### Fixed

- A state machine's handler (sub_0046E6D0) that the catalog missed is lifted
  (`run_lift.py` RUN_SEEDS): sub_0046DBB0 builds its handler table on the
  stack, and a run that reached that state skipped the call, hundreds of
  times ("ICALL: unresolved VA 0x0046E6D0").

## [0.1.0] - 2026-11-20

### Fixed

- The taxi no longer ends up on its side after a fresh lift. pcrecomp main
  eb34f7e lifts the x87 trig instructions as the CPU runs them (found with
  `tools/lift/difftest.py --pe`); a fresh Setup lift drives and picks up a fare.

### Added
- Scripted keyboard input, `--key S DIK MS`, timed on presented frames, and
  `--shot` on the same clock. A scripted run picks up a fare.
- `NOTICE.md`, `CONTRIBUTING.md`, `CONTRIBUTORS.md`, `docs/building.md`,
  `docs/testing.md`, and a `setup.sh` that says there is no Linux or macOS
  build yet.
- `Setup.cmd` (`tools/setup.ps1`): checks and offers to install Python,
  capstone, pcrecomp and the Visual Studio C++ tools; takes the installed
  game, the CD or an `.iso`; catalogs, lifts and builds; leaves a
  `Crazy Taxi` shortcut. Reruns skip finished steps.
- `launcher/launcher.json` and a hand-run installer workflow for
  recomp-launcher.
- netlab recipe `crazytaxi-recomp`.

### Changed
- Builds against pcrecomp main; the `pcrecomp-stp` branch is merged.
- The CD check runs against a real CD-ROM drive: your disc, or your disc
  image mounted (`CD_DRIVE` names the drive). Setup mounts an `.iso` or
  `.cue`/`.bin` for you.
- Setup, the launcher and the docs use pcrecomp's `pcrecomp-stp` branch: on a
  lift from `main` the taxi ends up on its side and frozen a few seconds into
  a run. From it: 8,509 cataloged, 8,510 lifted, 0 errors.
- README in ra2's order; `NOTICE` is now `NOTICE.md`.

## [0.1.0] - 2026-11-08

### Added
- First playable: `CRAZY_TAXI_PC.EXE` lifted to C (6,712 functions, 0 errors)
  on pcrecomp's native32 host. It boots past the CD check to the SEGA logo and
  the title, and the attract demo plays in 3D.
- Host: MSVC `longjmp` into
  lifted frames (libjpeg's error exit); always in front when windowed;
  background DirectInput; fullscreen made windowed (`--fullscreen` for the
  original); `--shot` from the back buffer, and a frame count.
- `docs/lifting.md`.
