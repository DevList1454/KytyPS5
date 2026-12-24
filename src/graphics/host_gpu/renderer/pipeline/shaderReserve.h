#ifndef EMULATOR_SRC_GRAPHICS_HOST_GPU_RENDERER_SHADERRESERVE_H_
#define EMULATOR_SRC_GRAPHICS_HOST_GPU_RENDERER_SHADERRESERVE_H_

// KYTY_SHADER_RESERVE=<MiB> (0 off; with the weave 120): AMD's Windows driver takes its memory for shaders while the screen is dark.
//
// The driver keeps the machine code of every pipeline in blocks of video memory, each as large as all before it: at 65 MiB of code it
// takes one of 64 MiB, at 129 one of 128. Windows gives the processor its view of a block page by page, 1.5 us each: 25 ms for the
// first, 53-69 for the second, under a lock of the driver that every thread which makes a pipeline waits for. A new player coming into
// a hall of Demon's Souls met the first in the frame after it, 25 ms of 80 (KytyPS5 v3 S408). The driver keeps its blocks when what
// is in them goes. So pipelines nobody runs fill them, as the emulator starts and again each time the game loads a world (then
// nothing comes of it while there is room for them, and else the next block), all alive at once, then freed. Stored pipelines and
// graphics ones lie in the same blocks (S409).
//
// The fillers are compiled once a PC and driver, 2 s of one thread, with the flag that hands out their binaries: a pipeline compiled so
// leaves no copy in the driver's own cache, which kept 1 MiB of each of the others. Their binaries are kept packed (some 2 KiB each),
// in memory for the next world and beside the driver cache for the next start: made of those, 60 take some 30 ms.
//
// Only with that driver, on a card of its own, and where the processor reaches all of the card's memory (Resizable BAR): so it was
// measured. Without that the processor's window has 256 MiB, which such blocks would fill. Nothing of it runs in play. The change of
// world is told by KYTY_HIDDEN_AHEAD's hook (loader/demonsSoulsSections.cpp): without that switch, or with a game it doesn't know, the
// start's room is all there is.

#include <chrono>
#include <filesystem>
#include <string>

namespace Libs::Graphics {
struct GraphicContext;
}

namespace Libs::Graphics::ShaderReserve {

// Once the device is there; Stop: before it goes, before the pipeline cache does, and before the process ends (a thread ended inside the
// driver may hold its lock: Stop waits for the filler in the making, 40 ms at most). `file`: where the fillers' binaries are kept (empty:
// nowhere), `signature`: the GPU's and driver's (PipelineBinaries::Signature).
void Start(GraphicContext& graphics, const std::filesystem::path& file, const std::string& signature);
void Stop();

// The game begins to load a world (any thread).
void WorldLoads() noexcept;

// The driver made a pipeline of stored binaries, begun at `begun` (any thread): next to no work, so one that takes long waited. The log
// says so (the first 64), and the driver's memory each hundred pipelines: whether a block came in play, and what fills them. (`made`
// false: it made none.)
void Made(std::chrono::steady_clock::time_point begun, bool made = true) noexcept;

} // namespace Libs::Graphics::ShaderReserve

#endif // EMULATOR_SRC_GRAPHICS_HOST_GPU_RENDERER_SHADERRESERVE_H_
