# Roadmap

## Next

- A conformance harness (REPO_RULES section 9): fixed milestones (dry-run
  bind, boot to the title, N attract frames, a `--shot` diff, a scripted
  fare at 1920x1080), a pass/fail count in the README, wired as the netlab
  recipe's `QA` with a SKIP line on machines without the game.
- The pad on real hardware: its mapping is checked with `--pad`'s scripted
  states (no test machine has a controller).
- F10's menu by hand (resolution, vsync, the pad): it is modal, so the
  scripted runs don't open it; F11 is checked (`--post`).
- Window resizing by dragging an edge: checked through F11's size changes,
  which take the same device reset.
- Sound: check DirectSound and the DirectShow music by ear (`--sound`).
- The frame rate on a GPU: the GPU test VM's Direct3D 8 adapter is the
  virtual display's (WARP), so its numbers are software rendering's.
- The pace at 60 next to the arcade's, by eye: the clocks count 60ths a
  frame, but a few per-frame steps are written in 50ths (the 0.02 at
  `0x4C31A4` in sub_0042F170, the fades' 0.02 at `0x4C12F8`); if the PC port
  wrote those for its 50, they run a fifth fast at 60.

## Then

- The HUD: the 2D the game places over the world (the fare's countdown by
  the passenger) follows the Hor+ view in the middle of the screen; a piece
  of it in an outer third would go to the edge with the HUD.
- Try `Setup.cmd` from the CD (`isextract.py` on `DATA1.CAB`) and from an
  `.iso`; only the installed-folder path matches what was used here.
- Delete the stale `master` branch on GitHub (`main` is the default).
- Linux and macOS: a Wine path (clang-cl cross build), then `setup.sh`.
- An installer release.

## Toolkit (pcrecomp)

- MSVC `setjmp`/`longjmp` into lifted frames, now in two hosts (HotD2, this):
  worth moving into native32.
- COM vtable hooks (`vt_hook`) for Direct3D 8 and DirectInput 8: the same
  windowed and background fixes will be needed by other DX8 games. Direct3D
  8's device vtable is the device's own and the runtime rewrites its state
  setters at `EndStateBlock`, so a hook there is put back each frame.
