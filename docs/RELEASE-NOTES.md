# KytyPS5-DSW v20261230

**Fewer and shorter freezes as new areas come into view, and a new launcher for Windows.** The longest frame as the great hall in The Lord's Path appears is down from 47 ms to 31, and a new player's freeze as the first loading fog lifts from 340 ms to 25. Average frame rate is about the same on Windows and about 3 % higher on Linux.

| | Download | Start with |
| --- | --- | --- |
| **Windows x64** | `KytyPS5-DSW-v20261230.zip` | `KytyLauncher.exe` |
| **Linux x64** | `KytyPS5-DSW-linux-v20261230.zip` | `./kyty_launcher` |

**For** Demon's Souls (PPSA01341), versions 01.007.000 and 01.005.000.

**Updating from v20261221:** copy the new files over your old folder. Your saves, settings and precompiled shaders carry over. If the launcher asks to update the shaders, you can skip it unless your graphics driver has changed too. Expect a few small stutters on the first start.

**Tested on** a Ryzen 7 9700X, Radeon RX 9070 XT (16 GB) and 32 GB RAM, with the shader precompile done. NVIDIA and Intel graphics cards weren't tested.

## Shorter freezes

| Longest frame | Before | **Now** |
| --- | ---: | ---: |
| A new player's first start, as the loading fog lifts | 340 ms | **25 ms** |
| The great hall in The Lord's Path | 47 ms | **31 ms** |
| The same hall after 20 minutes in other worlds | 66 ms | **35 ms** |
| The same hall on Linux | 43 ms | **31 ms** |

- **Scenery is ready before you see it.** The game keeps the next rooms in memory, hidden. The emulator now prepares their textures and shaders in the background, so less is left to do when they appear.
- **The shaders you need come first.** For a new player, the background preparation now follows what the game really uses, not versions it rarely asks for.
- **Fewer stutters overall.** On the same walks through all five worlds, stutters of 25 ms and more fell from 23 to 11.

**Good to know:** preparing scenery needs free video memory. With our card limited to 8 GB, the hall still took about 50 ms; limited to 12 GB, 39 ms. The 35 ms is the average of three runs (32, 33 and 38).

## Faster on Linux

**The Inner Ward runs at 83.4 fps, up from 80.8 (+3 %),** standing and walking together, one test run each.

- **The start script no longer gets in the way.** It told the emulator which processor cores to use, which switched off the emulator's own, better choice. There is nothing to set.

**Note:** The Linux frame rates in our earlier release notes were measured without this script, so your game probably ran a little slower than they said. Our tests started the emulator directly, while the launcher starts it through the script, so the slowdown never showed in our results. We found it when we tested this release's download the way you start it.

## New launcher (Windows)

- **Clearer settings.** They are sorted by what they change, and each says what it does. Your saved settings carry over.
- **Works the way you play.** Use a mouse or a keyboard, in English, Chinese or Russian.

**Good to know:** No native speaker has checked the new Chinese and Russian texts. The Linux launcher looks as before.

## For graphics cards with 12 GB or less

- **New switch: "Keep textures on the card".** New textures stay in video memory while there is room, instead of going to the PC's memory once half of the card's memory is in use.
- **Where to find it:** on the launcher's Graphics page on Windows, on its Experimental page on Linux.

| Inner Ward, the heaviest part of the game | Off | **On** |
| --- | ---: | ---: |
| Standing | 72 fps | **83 fps** |
| Walking | 83 fps | **89 fps** |

**Good to know:** we measured this with our PC limited to 8 GB of video memory and 16 GB of RAM. The switch is experimental and off by default. Once the card is full, the game can get slower with it.

## New performance panel (F8)

- **Press F8 once for the frame rate, and again for the details:** where each frame's time goes, what the last stutter was spent on, and what uses your video memory.
- **The last line names what most likely slows your PC,** such as too little video memory or other programs using the processor. If it finds nothing, it says "Nothing to report".
- **The version is now in the window's title and the detailed panel,** so a screenshot is a good start for a report.

---

**Emulator built from** `a8f27993`.
