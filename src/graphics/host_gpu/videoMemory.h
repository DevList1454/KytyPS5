#ifndef EMULATOR_SRC_GRAPHICS_HOST_GPU_VIDEOMEMORY_H_
#define EMULATOR_SRC_GRAPHICS_HOST_GPU_VIDEOMEMORY_H_

#include <cstdint>

struct VmaAllocation_T;

namespace Libs::Graphics {

struct GraphicContext;

// What fills the emulator's video memory, in bytes (the detailed panel's; cheap enough for every frame).
struct VideoMemory {
	uint64_t used = 0, budget = 0; // the emulator's in all, and what the system lets it use now
	uint64_t textures = 0, buffers = 0; // the images and the buffers alive
	uint64_t other    = 0; // images kept for reuse and what else the allocator handed out
	uint64_t reserved = 0; // held from the driver, handed out to nothing
	uint64_t driver   = 0; // not the allocator's: the driver's own, frame generation's and the upscaler's
};
[[nodiscard]] VideoMemory ReadVideoMemory(const GraphicContext& graphics);

// The bytes an allocation takes of video memory (0: it lies elsewhere).
[[nodiscard]] int64_t VideoMemoryOf(const GraphicContext& graphics, VmaAllocation_T* allocation);

} // namespace Libs::Graphics

#endif // EMULATOR_SRC_GRAPHICS_HOST_GPU_VIDEOMEMORY_H_
