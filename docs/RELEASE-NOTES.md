# KytyPS5-DSW v20261231

**Graphics presets in both launchers, and an option for smoother movement.** In the heaviest part of the game, the Low preset runs at 101 fps where the full picture runs at 82. With nothing changed, the game looks and runs as in v20261230.

| | Download | Start with |
| --- | --- | --- |
| **Windows x64** | `KytyPS5-DSW-v20261231.zip` | `KytyLauncher.exe` |
| **Linux x64** | `KytyPS5-DSW-linux-v20261231.zip` | `./kyty_launcher` |

**For** Demon's Souls (PPSA01341), versions 01.007.000 and 01.005.000.

**Updating from v20261230:** copy the new files over your old folder. Your saves, settings and precompiled shaders carry over. If the launcher asks to update the shaders, you can skip it unless your graphics driver has changed too. Expect a few small stutters on the first start.

- **If you had chosen Low,** it now lowers much more than before: faster, with a plainer picture. Lowest only adds simpler particles.
- **On Windows, delete `launcher.ps1`** if your folder still has it. The old script window is no longer in the download, and opening it resets settings of the new launcher.

**Tested on** a Ryzen 7 9700X, Radeon RX 9070 XT (16 GB) and 32 GB RAM. NVIDIA and Intel graphics cards weren't tested.

## Graphics presets (Windows and Linux)

| Preset | Inner Ward, standing | Slowest 1 % | What it changes |
| --- | ---: | ---: | --- |
| **Ultra** | 82.4 fps | 70 fps | Nothing: the game's full picture |
| **High** | 82.5 fps | 71 fps | Large textures at half size |
| **Medium** | 86.2 fps | 73 fps | Also shorter sun shadows, simpler particles |
| **Low** | 101.1 fps | 82 fps | Also smaller textures, even shorter sun shadows, simpler distant scenery, no torch or ambient shadows, no decals |
| **Lowest** | 104.4 fps | 82 fps | Also the simplest distant scenery |

- **To go above 60 fps,** set "Frame rate limit" to 120 on the Display page (on Linux, turn on "Up to 120 fps"). The limit is 60 by default; we measured with it raised.
- **Twelve settings of their own.** Under the presets, each part of the picture has its own row: textures, distant detail, three kinds of shadows, particles, reflections, decals, bloom, depth of field, motion blur and film grain.
- **Less video memory.** The game took 10.8 GB at Ultra, 6.9 GB with the textures of High and Medium, and 5.9 GB at Lowest.
- **The right start for your card.** With 12 GB of video memory or less, the launcher starts on High, which is what the emulator already did there. It asks before you switch to the full textures.

**Good to know:** we measured on Windows, standing still in the Inner Ward, the heaviest part of the game. We haven't tried the presets in the game on Linux. At Low and Lowest, some stairs and plants visibly lose parts. No native speaker has checked the new Chinese, Portuguese and Russian texts.

## Smoother movement (off by default)

| Walking at about 74 fps | Off | **On** |
| --- | ---: | ---: |
| How much each step differs from the last | 6.6 ms | **0.5 ms** |

- **Even steps.** The game rounds the time of each frame, so at most frame rates you move a little too far in one frame and not far enough in the next. This option uses the average of the last 8 frames instead. The game's speed and the frame rate stay the same. At a steady 60 fps there is nothing to smooth.
- **How to turn it on:** in the launcher, open Advanced and type `-Set KYTY_SMOOTH_GAME_STEP=8` into "Command-line options" (on Linux, "Extra options").
- **Made by [MeaChrome](https://github.com/MeaChrome).** Thank you!

**Good to know:** it needs game version 01.007.000. We measured the steps but haven't judged the result by eye. It should help most on a screen with a variable refresh rate (G-SYNC, FreeSync), which we haven't tried; with a fixed refresh rate you may see no difference. After a long stutter, the game catches up over the next 8 frames, running faster for about a tenth of a second. We haven't tried it in the game on Linux.

---

**Emulator built from** `b00ea897`.
