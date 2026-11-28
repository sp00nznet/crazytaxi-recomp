# Crazy Taxi (PC) — Static Recompilation

Static recompilation of **Crazy Taxi** (SEGA / Strangelite, PC release 2002)
from its shipping Windows executable, `CRAZY_TAXI_PC.EXE` (the US CD), to
native C. It runs SEGA's own code, recompiled, on the real Direct3D 8,
DirectInput 8, DirectSound and DirectShow: not an emulator, a wrapper or a
remake.

Built on the [pcrecomp](https://github.com/sp00nznet/pcrecomp) toolchain, on
its `main` branch.

![A fare at 1920x1080: the customer gets in, bound for the cable car stop](docs/screenshots/res-1920x1080.jpg)

## What the remaster adds

- **Any size, widescreen included**: the game draws at the window's own
  size, and again at the new size when the window is resized, or at a fixed
  `--res 2560x1080`. 16:9 and 21:9 show more of the city beside the road
  (Hor+), not a stretched 4:3 picture.
- **The HUD where the 4:3 layout meant it**: the time and the destination
  against the left edge, the money, the fare and the gear against the right,
  the arrow and the passenger's countdown with the picture; the title and
  the menus whole and centered ([remaster.md](docs/remaster.md)).
- **An Xbox pad**: the stick steers and the triggers accelerate and brake,
  analog; Drive and Reverse on RB and LB (or B and A), Start, and Y for the
  destination. The keyboard works as before.
- **Its window**: resizable, borderless fullscreen (F11, Alt+Enter), an F10
  settings menu (resolution, vsync, the pad, mute), and its place
  remembered: pcrecomp's shared presenter.
- **Options**: `crazytaxirecomp.ini` beside the program, or the command
  line: `--res window|screen|WxH`, `--fullscreen`, `--vsync 1`, `--rate`,
  `--no-pad`.
- **The arcade's speed**: the game paces itself whatever the display does,
  now at 60 frames a second, the rate its clocks count in, so the countdown
  keeps real time; the PC port ran it at 50, where a second on the clock
  took 1.2 (`--rate 50` keeps that).
- **`--headless --record out.mp4`**: the run, hidden, to a video.

`--classic` gives the original: 640x480 at 4:3, 50 frames a second.

## Getting Started

You need **your own copy of Crazy Taxi for PC**: the US CD, an `.iso` of it,
or the folder the game installed to. Nothing from the game is in this
repository or downloaded for you; everything is built on your machine from
your copy. The CD check passes with your disc in the drive or your disc
image mounted. Windows only for now. There is no installer release yet.

### The setup script

1. Download this repository (the green **Code** button, then **Download ZIP**)
   and unzip it somewhere with 4 GB free.
2. Double-click **`Setup.cmd`**.
3. Play with the **`Crazy Taxi`** shortcut in that folder.

The script checks for Python 3.10+, `capstone`, git and the Visual Studio
2022 C++ tools and **asks** before installing any of them. It clones pcrecomp
beside the repo (`main`). It finds the game on your
drives, in the usual install folders, or as a `*taxi*.iso` or `.cue` beside the repo
or in Downloads, or asks (`Setup.cmd -GameDir E:\` skips the question, `-Yes`
answers every install question). Then it catalogs, lifts and builds
`build\crazytaxirecomp.exe`: about 30 minutes the first time. A rerun skips
finished steps; if it stops, it says why, with the details in `setup.log`.

`setup.sh` (Linux, macOS) only says that there is no build there yet. By hand,
step by step: **[docs/building.md](docs/building.md)**.

In the game: Enter starts and pauses, A decides, the arrows drive (or the
Xbox pad); F10 is the settings menu, F11 fullscreen. Sound is on from the
shortcut (`--sound`).

## Status

**v0.1.0, early alpha. It plays: Start, the menus, an arcade run, and a fare
picked up and driven**, with the keyboard or a (scripted) Xbox pad, at any
size.

| Stage | State |
|---|---|
| Function catalog (`disasm32`, pcrecomp main) | 8,483 functions, 96.3% of the code range |
| Lift (`run_lift.py --all`) | 8,485 functions (one seeded), 0 errors, 2.22M lines of C |
| Boot: CD check, Direct3D 8 device, SEGA logo, title | works |
| Start, menus, an arcade run, a fare | works |
| Display | any size, the window's or `--res`; Hor+; checked at 1280x720, 1920x1080 and 2560x1080 ([remaster.md](docs/remaster.md)) |
| The HUD | at the edges its 4:3 layout means; menus and the title centered |
| Speed | 60 frames a second, the arcade's: the countdown keeps real time (`--rate 50`: the PC port's 50) |
| Window | resizable, F11 and Alt+Enter borderless fullscreen, F10 settings (pcrecomp's shared presenter) |
| Xbox pad | XInput: steering and the triggers analog, the buttons as the game's keys; checked with scripted pad states (no test machine has a pad) |
| `--classic` | the original's 640x480 at 4:3 and 50 a second: its SEGA logo byte-identical to the build before the remaster |
| Sound and music | DirectSound and DirectShow run; not checked by ear |
| Headless | `--headless` hides the window; `--record out.mp4` |
| Conformance harness | none yet; scripted runs with `--key`, `--pad` and `--shot` ([docs/testing.md](docs/testing.md)) |

The remaster was built and checked on netlab (2026-11-28): the farm's
clang-cl builders; the test VMs, whose Direct3D 8 is WARP (software); and an
RX 6700 through DXVK's Direct3D 8, where the game kept its 60 frames a second
in a run ([remaster.md](docs/remaster.md#how-it-was-checked)).
Setup.cmd was last run from a fresh clone on 2026-11-12, and that build
picked up a fare in the scripted run of [docs/testing.md](docs/testing.md).
[docs/lifting.md](docs/lifting.md) is the log of each wall and its fix, and
[ROADMAP.md](ROADMAP.md) what comes next.

## Screenshots

Real output of `build\crazytaxirecomp.exe --run --shot`, recompiled code
throughout. The same moment of a fare at three sizes: more of the street at
21:9, the HUD at the edges, the passenger's countdown beside the passenger:

| | |
|---|---|
| ![1280x720](docs/screenshots/res-1280x720.jpg) | ![2560x1080](docs/screenshots/res-2560x1080.jpg) |
| ![The mode menu at 1920x1080, whole and centered](docs/screenshots/menu-1920x1080.jpg) | ![The original 640x480 (--classic)](docs/screenshots/fare.png) |
| ![The SEGA logo](docs/screenshots/sega.png) | ![The title](docs/screenshots/title.png) |
| ![The attract demo](docs/screenshots/attract.png) | ![The attract demo, the highway](docs/screenshots/attract-highway.png) |

## Documentation

- [docs/building.md](docs/building.md): building by hand, the pcrecomp branch, netlab
- [docs/remaster.md](docs/remaster.md): any size, Hor+, the HUD, the pad, the speed
- [docs/testing.md](docs/testing.md): scripted keys, pad and shots, a fare, every flag
- [docs/lifting.md](docs/lifting.md): what the host does and why, wall by wall
- [ROADMAP.md](ROADMAP.md), [CHANGELOG.md](CHANGELOG.md), [CONTRIBUTING.md](CONTRIBUTING.md)

## Contributors

See **[CONTRIBUTORS.md](CONTRIBUTORS.md)** for who did what.

## License

MIT for this repository's own code ([LICENSE](LICENSE)). Crazy Taxi is
© SEGA; none of its files, and nothing generated from them, is in this
repository ([NOTICE.md](NOTICE.md)).
