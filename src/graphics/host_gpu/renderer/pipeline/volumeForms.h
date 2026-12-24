#ifndef EMULATOR_SRC_GRAPHICS_HOST_GPU_RENDERER_VOLUMEFORMS_H_
#define EMULATOR_SRC_GRAPHICS_HOST_GPU_RENDERER_VOLUMEFORMS_H_

// KYTY_FLAT_VOLUMES (cache/flatVolumes.cpp), its part in the shader prefetch. Play recorded a compute program met with a small flat
// texture where it declares a volume by its form for a flat one. It is shown a volume there now, so what it asks for is the form for
// one, which the recording has later or not at all: of the 2,155 such records of the release's play 1,540 have it before them, 303
// after, 312 nowhere (KytyPS5 v3 S409). The prefetch would make those too late, and the GPU thread meet them: so the recording is
// read as if play had asked for that form just before the flat one. The flat one stays: a larger texture bound there still needs it.
//
// KYTY_PREFETCH_FLAT_LATER (prefetch_flat_later, 1 with the weave; with KYTY_PREFETCH_PIECES): but behind all others, the guesses too,
// since play asks for it no more: of the 199 programs two new players had recorded flat at m02_01's hall, the next one met every one with its
// volume form and none flat. 1,868 of the release's, an eighth of the preparation's work (KytyPS5 v3 S412). Three kinds keep their place:
// - The rule shows only a program that reads the volume by samples at level zero one: 7 forms of 7 programs that load texels are asked for
//   still. No record says so, the program's translation does: the worker that makes it (its volume form comes first) makes such a
//   program's flat forms at once (pipelineCache.cpp, MakeFlatAtOnce).
// - Where no recording ever shows a volume, 313 forms of 197 programs, the game may have a flat texture there for good.
// - What this PC's play did ask for flat in an earlier session, for the rule had refused the texture: noted beside its recording
//   (<recording>.flat; pipelineCache.cpp, NoteFlatAsked).
// Once play asks for one that waits, the others come right behind the recorded ones, and those near play at once.

#include <cstdint>
#include <span>
#include <unordered_map>
#include <vector>

namespace Libs::Graphics::ShaderRecompiler::IR {
struct ShaderInfo;
}

namespace Libs::Graphics::VolumeForms {

using Words = std::vector<uint32_t>; // a record (LocalShaderWarmup::Visit)

// Whether the prefetch lists them: read once, as the emulator starts.
[[nodiscard]] bool Listed();
// Whether it makes the flat ones play asks for no more last of all: read once too.
[[nodiscard]] bool FlatLater();

// Each record of `recorded` that is a flat form where its program is known with a volume, as `inputs` or another record has it (what
// the record alone doesn't say), gets that form's record put before it, unless one stands before it already. The first `own` records
// are this PC's; returns how many are then. `flat`: for each record then, the images it has flat and that form has as volumes, a bit
// each, where some record of play has every one of them as a volume; else 0.
// (`here`: the volumes this PC's play shows, OfRecording's, whose records the warmup holds: known, and played.)
using Volumes = std::unordered_map<uint64_t, uint64_t>; // by program (its code): images, a bit each
uint32_t PutBefore(std::span<const Words> inputs, std::vector<Words>& recorded, uint32_t own, std::vector<uint64_t>* flat = nullptr,
                   const Volumes* here = nullptr);

// (KYTY_PREFETCH_FLAT_LATER) A PC's own recording, the warmup's: for each record the images it has flat where the recording shows its
// program with a volume too, a bit each; and those volumes. The warmup beside the game leaves such forms to the prefetch where the
// shader cache hasn't them, at the first start of a new build: 1,636 of a recording's 16,191 were translated before the game's own next
// ones. (Not those play asks for still, as the program's translation tells it.)
struct Recording {
	std::vector<uint64_t> flat;
	Volumes               volumes;
};
[[nodiscard]] Recording OfRecording(std::span<const std::span<const uint32_t>> records);

// The volume form's record of one the warmup translated (`info`: the translation's), or none: not a flat form of a program that takes
// one shown as a volume.
[[nodiscard]] Words Of(std::span<const uint32_t> record, const ShaderRecompiler::IR::ShaderInfo& info);

} // namespace Libs::Graphics::VolumeForms

#endif // EMULATOR_SRC_GRAPHICS_HOST_GPU_RENDERER_VOLUMEFORMS_H_
