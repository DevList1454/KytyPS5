# KytyPS5-DSW v20261221

**Much shorter freezes when you reach a new area.** A 1.2-second freeze in The Lord's Path now lasts 0.08 seconds. This release also uses about 1 GB less RAM on Windows and brings FSR 4 to the Linux download. Average frame rate is about the same.

| | Download | Start with |
| --- | --- | --- |
| **Windows x64** | `KytyPS5-DSW-v20261221.zip` | `KytyLauncher.exe` |
| **Linux x64** | `KytyPS5-DSW-linux-v20261221.zip` | `./kyty_launcher` |

For Demon's Souls (PPSA01341), versions 01.007.000 and 01.005.000. Your saves and precompiled shaders stay valid. For the first few minutes after installing or updating, shaders are still being prepared in the background, so expect some stutters (up to 0.4 seconds in our tests).

## Shorter freezes

| Longest frame | Before | **Now** |
| --- | ---: | ---: |
| First walk through The Lord's Path, Windows | 1,200 ms | **80 ms** |
| First walk through The Lord's Path, Linux | 370 ms | **56 ms** |
| First visit to the Inner Ward, Windows | 770 ms | **70 ms** |
| The Lord's Path with shaders ready, Windows | 58 ms | **48 ms** |

Tested on a Ryzen 7 9700X, Radeon RX 9070 XT and 32 GB RAM, with the shader precompile done. NVIDIA and Intel graphics cards weren't tested.

- **Stored shaders load without compiling.** To look up a precompiled pipeline, the emulator asked the driver for its key, and AMD's Windows driver compiled half of each shader to answer. One frame in The Lord's Path needed 110 of them. It now asks by shader identifier, which takes microseconds. `KYTY_PIPELINE_KEY_IDS`
- **Shaders match what the precompile stored.** Some shaders have two versions, and pipelines are stored only with matching ones. The emulator could mix them, which forced a compile during play: 28 in the Inner Ward test, now none. `KYTY_PREFETCH_FORMS`
- **Lighting is uploaded during loading.** The hall in The Lord's Path has 140 MB of baked lighting, which used to be uploaded in the one frame where the hall appears. `KYTY_LIGHT_AHEAD`
- **Placeholder textures cost less.** The emulator translated about 110 shaders for stand-ins the game shows for a few frames while the real textures load. It now waits to see whether a stand-in stays. `KYTY_TABLE_NEEDED_ONLY`

All four run with the weave, this fork's multi-threaded renderer. The log says `Weave: on`, or why it's off. To turn one off for testing, set it to 0: `run.cmd -Set KYTY_LIGHT_AHEAD=0`, or on Linux `KYTY_LIGHT_AHEAD=0 ./run_ds.sh`.

## FSR 4 on Linux (Radeon, experimental)

AMD's files aren't included, so there is a one-time setup:

1. On the launcher's Graphics page, click **Download and build FSR 4**. It needs git, CMake, a C++ compiler and a few development packages, and names any that are missing.
2. Choose **FSR 4** as the upscaler, then a model: **Standard** or **Lite**.

If FSR 4 can't start, the game uses FSR 3 and the log says why. This builds on @dot91's work.

**On RX 9000 cards, use Standard.** They run their own version of FSR 4 (FP8), which AMD rates at just [1.3 ms a frame](https://gpuopen.com/manuals/fsr_sdk/techniques/super-resolution-ml/) at 4K on an RX 9070 XT. Lite is a smaller INT8 model made for integrated graphics, and it saved no GPU time on that card in our test. RX 7000 cards run the full INT8 model, so they can gain: the author of [ffx-vk-linux](https://github.com/DuIslingr/ffx-vk-linux) measured 2.3 ms down to 1.4 on an RX 7900 XTX.

**FSR can be slower if your CPU is the limit.** Upscaling only saves graphics card time. If the card is already waiting for the CPU, a lower render resolution gains nothing, and the upscaling itself still adds work.

## Also new

- **Memory (Windows):** about 1 GB less RAM, but up to 0.3 GB more graphics memory.
- **Russian:** added to the Linux launcher and the Windows launcher's keyboard editor, mostly in @rigeri1's translation. About 90 of the Linux texts haven't been checked by a Russian speaker.
- **Crash fix, by @dot91:** an invalid texture that could crash AMD's Linux driver is now skipped.

---

**New here?** The [v20261213 release](https://github.com/DevList1454/KytyPS5/releases/tag/v20261213) introduces the weave, and [`docs/WEAVE.md`](https://github.com/DevList1454/KytyPS5/blob/weave-base/docs/WEAVE.md) explains it in full.

**Commits in this release** are by @DevList1454, @dot91 and @rigeri1. Built from `9a6a1ab0` (Windows) and `385d2928` (Linux), with the same emulator code.
