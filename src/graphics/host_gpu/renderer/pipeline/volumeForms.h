#ifndef EMULATOR_SRC_GRAPHICS_HOST_GPU_RENDERER_VOLUMEFORMS_H_
#define EMULATOR_SRC_GRAPHICS_HOST_GPU_RENDERER_VOLUMEFORMS_H_

// KYTY_FLAT_VOLUMES (cache/flatVolumes.cpp), its part in the shader prefetch. Play recorded a compute program met with a small flat
// texture where it declares a volume by its form for a flat one. It is shown a volume there now, so what it asks for is the form for
// one, which the recording has later or not at all: of the 2,155 such records of the release's play 1,540 have it before them, 303
// after, 312 nowhere (KytyPS5 v3 S409). The prefetch would make those too late, and the GPU thread meet them: so the recording is
// read as if play had asked for that form just before the flat one. The flat one stays: a larger texture bound there still needs it.

#include <cstdint>
#include <span>
#include <vector>

namespace Libs::Graphics::ShaderRecompiler::IR {
struct ShaderInfo;
}

namespace Libs::Graphics::VolumeForms {

using Words = std::vector<uint32_t>; // a record (LocalShaderWarmup::Visit)

// Whether the prefetch lists them: read once, as the emulator starts.
[[nodiscard]] bool Listed();

// Each record of `recorded` that is a flat form where its program is known with a volume, as `inputs` or another record has it (what
// the record alone doesn't say), gets that form's record put before it, unless one stands before it already. The first `own` records
// are this PC's; returns how many are then.
uint32_t PutBefore(std::span<const Words> inputs, std::vector<Words>& recorded, uint32_t own);

// The volume form's record of one the warmup translated (`info`: the translation's), or none: not a flat form of a program that takes
// one shown as a volume.
[[nodiscard]] Words Of(std::span<const uint32_t> record, const ShaderRecompiler::IR::ShaderInfo& info);

} // namespace Libs::Graphics::VolumeForms

#endif // EMULATOR_SRC_GRAPHICS_HOST_GPU_RENDERER_VOLUMEFORMS_H_
