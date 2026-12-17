# KytyPS5-DSW

**Faster at the Inner Ward, fewer stutters on Windows, and an option to skip the start-up movies.** There is nothing to set: start the game as usual.

**Downloads** for Demon's Souls (PPSA01341, versions 01.007.000 and 01.005.000), Windows built from `402f5caa`, Linux from `61eb9e15` (the same code: the two commits after it make the Windows launcher's build deterministic):

- **Windows x64:** `KytyPS5-DSW-v20261217.zip`. Unzip it and double-click `KytyLauncher.exe` (or `run.cmd`).
- **Linux x64:** `KytyPS5-DSW-linux-v20261217.zip`. Unzip it and run `./kyty_launcher` (the settings window), or `./run_ds.sh` with `KYTY_GAME` set to the game.

The `README.md` inside each explains the rest. Your saves and your precompiled shaders stay valid.

| Inner Ward, fps (standing and walking) | Last release | **This release** |
| --- | ---: | ---: |
| Windows | 82.9 | **83.9** |
| Linux | 80.9 | **83.2** |

Tested in the Inner Ward, the heaviest part of the game, on a Ryzen 7 9700X, Radeon RX 9070 XT and 32 GB RAM at 2560×1440.

---

## What's new

- **Faster at the Inner Ward:** +1.0 fps (+1.2%) on Windows, +2.3 fps (+2.8%) on Linux, standing and walking together.
- **Fewer stutters (Windows):** two stutters in our test scene of about 30 ms are gone.
- **Less memory (Windows):** about 300 MB less at the Inner Ward.
- **Launcher, Game page: "Skip the start-up movies"** (Windows and Linux, off by default). See below.

### Skip the start-up movies

With **"Skip the start-up movies"** ticked on the launcher's Game page, the game goes straight to its title screen. The logos at start-up (Sony Interactive Entertainment presents, PlayStation Studios, Bluepoint Games) and the opening cinematic are skipped; the title's emblem and its sound stay. If you leave the title screen idle, the game shows the emblem again in place of the cinematic. Without the launcher: `run.cmd -Set KYTY_SKIP_INTRO=2` on Windows, `KYTY_SKIP_INTRO=2 ./run_ds.sh` on Linux.

### Also new

- **Windows:** a guide to using OptiScaler with this build, [`docs/OPTISCALER.md`](https://github.com/DevList1454/KytyPS5/blob/weave-base/docs/OPTISCALER.md), linked from the `README.md` inside the zip.

---

## What was improved

### The render thread copies less each frame

- **Table data uploaded once:** small pieces of game data that draws read, which the emulator copied again about twice a frame for as long as the game kept them, are now uploaded once into the game's buffers and read from there until the game changes them. `KYTY_TABLE_UPLOAD`

### Fewer stutters

- **Shader data on a memory heap of its own (Windows):** when the emulator clears thousands of shader records from memory at once, the render thread used to wait for it, and that frame ran long. They are now freed on a heap the render thread's drawing never waits for. `KYTY_PLAN_HEAP`
- **Only the shader data the game used comes back:** the emulator could bring thousands of unused shader records back into memory, then clear them again. Now it brings back only those the game has used. `KYTY_PLAN_PRELOAD_USE`

All three are on while the weave runs. To turn one off for testing, add `-Set <switch>=0`.

---

If something looks wrong, check the log: a line starting `Weave: on` means the weave is running, and any other `Weave:` line gives the reason it stayed off.

New to KytyPS5-DSW? The weave, what went into it and how it compares with chenxiao07's default mode: the [v20261213 release](https://github.com/DevList1454/KytyPS5/releases/tag/v20261213) and [`docs/WEAVE.md`](https://github.com/DevList1454/KytyPS5/blob/weave-base/docs/WEAVE.md).
