#include "graphics/host_gpu/renderer/pipeline/volumeForms.h"

#include "graphics/shader/recompiler/ir/ShaderIR.h"
#include "live-switch.h"
#include "shader-warmup-cache.h"

#include <algorithm>
#include <iterator>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <xxhash.h>

namespace Libs::Graphics::VolumeForms {
namespace {

using ShaderRecompiler::Decoder::ImageDimension;
using ShaderRecompiler::IR::ImageResource;

// A compute program by its code: which images it declares doesn't hang on what else its records say.
uint64_t ProgramOf(const LocalShaderWarmup::Record& record) {
	return XXH3_64bits_withSeed(record.code.data(), record.code.size() * sizeof(uint32_t), record.hash);
}

// Reads the record of a compute program with images; false: another's. (Its first word is its stage: most are other stages'.)
bool Read(std::span<const uint32_t> words, LocalShaderWarmup::Record& record) {
	if (words.empty() || words[0] != static_cast<uint32_t>(ShaderType::Compute)) return false;
	LocalShaderWarmup::Reader reader {words};
	return LocalShaderWarmup::Visit(reader, record) && !record.specialization.images.empty();
}

// The images of the record of `dimension`, a bit each, outside a table of textures. (No program that takes a flat texture for a
// volume is told of its 65th image: LevelZeroVolumes.)
uint64_t Images(const LocalShaderWarmup::Record& record, ImageDimension dimension) {
	const auto& images = record.specialization.images;
	uint64_t    mask   = 0;
	for (size_t index = 0; index < std::min<size_t>(images.size(), 64); index++)
		if (static_cast<ImageDimension>(images[index].dimension) == dimension && images[index].indirect_root == ImageResource::NoIndirectImage)
			mask |= uint64_t {1} << index;
	return mask;
}

// `record`'s with those of its images that `volumes` names and that are flat shown as volumes, or none: there is none.
Words Deep(LocalShaderWarmup::Record& record, uint64_t volumes) {
	uint64_t flat = Images(record, ImageDimension::Dim2D) & volumes;
	if (flat == 0) return {};
	for (size_t index = 0; flat != 0; index++, flat >>= 1u) {
		auto& dimension = record.specialization.images[index].dimension;
		if ((flat & 1u) != 0) dimension = static_cast<std::remove_reference_t<decltype(dimension)>>(ImageDimension::Dim3D);
	}
	LocalShaderWarmup::Writer writer;
	return LocalShaderWarmup::Visit(writer, record) ? std::move(writer.words) : Words {};
}

uint64_t Digest(const Words& words) { return XXH3_64bits(words.data(), words.size() * sizeof(uint32_t)); }

} // namespace

bool Listed() {
	static const bool listed = LiveSwitch::AtStart("flat_volumes") != 0;
	return listed;
}

bool FlatLater() {
	static const bool later = Listed() && LiveSwitch::AtStart("prefetch_flat_later") != 0;
	return later;
}

uint32_t PutBefore(std::span<const Words> inputs, std::vector<Words>& recorded, uint32_t own, std::vector<uint64_t>* flat,
                   const Volumes* here) {
	struct Shown {
		uint64_t known = 0, played = 0; // (the images some record of the program has as volumes; some record of play)
	};
	std::unordered_map<uint64_t, Shown> volumes; // (by program)
	if (here != nullptr)
		for (const auto& [program, mask]: *here) volumes[program] = {mask, mask};
	for (const bool played: {false, true})
		for (const auto& words: played ? std::span<const Words>(recorded) : inputs) {
			LocalShaderWarmup::Record record;
			if (!Read(words, record)) continue;
			const auto mask = Images(record, ImageDimension::Dim3D);
			if (mask == 0) continue;
			auto& of = volumes[ProgramOf(record)];
			of.known |= mask;
			if (played) of.played |= mask;
		}
	if (flat != nullptr) flat->clear();
	std::vector<Words>           listed;
	std::unordered_set<uint64_t> before; // (the records with a volume listed so far)
	listed.reserve(recorded.size() + recorded.size() / 8);
	uint32_t own_listed = 0;
	for (size_t place = 0; place < recorded.size(); place++) {
		LocalShaderWarmup::Record record;
		uint64_t                  shown = 0;
		if (Read(recorded[place], record)) {
			if (Images(record, ImageDimension::Dim3D) != 0) before.insert(Digest(recorded[place]));
			if (const auto known = volumes.find(ProgramOf(record)); known != volumes.end()) {
				shown = Images(record, ImageDimension::Dim2D) & known->second.known;
				if ((shown & ~known->second.played) != 0) shown = 0;
				if (auto deep = Deep(record, known->second.known); !deep.empty() && before.insert(Digest(deep)).second)
					listed.push_back(std::move(deep));
			}
		}
		if (flat != nullptr) {
			flat->resize(listed.size()); // (0 for the form put in)
			flat->push_back(shown);
		}
		listed.push_back(std::move(recorded[place]));
		if (place + 1 == own) own_listed = static_cast<uint32_t>(listed.size());
	}
	recorded = std::move(listed);
	return own_listed;
}

Recording OfRecording(std::span<const std::span<const uint32_t>> records) {
	Recording             recording;
	std::vector<uint64_t> programs(records.size());
	recording.flat.resize(records.size());
	for (size_t index = 0; index < records.size(); index++) {
		LocalShaderWarmup::Record record;
		if (!Read(records[index], record)) continue;
		programs[index]       = ProgramOf(record);
		recording.flat[index] = Images(record, ImageDimension::Dim2D);
		if (const auto mask = Images(record, ImageDimension::Dim3D); mask != 0) recording.volumes[programs[index]] |= mask;
	}
	for (size_t index = 0; index < records.size(); index++) {
		const auto known = recording.volumes.find(programs[index]);
		recording.flat[index] &= known != recording.volumes.end() ? known->second : 0;
	}
	return recording;
}

Words Of(std::span<const uint32_t> words, const ShaderRecompiler::IR::ShaderInfo& info) {
	uint64_t volumes = 0;
	for (size_t index = 0; index < std::min<size_t>(info.images.size(), 64); index++)
		if (info.images[index].max_array_index == ImageResource::LevelZeroVolume) volumes |= uint64_t {1} << index;
	LocalShaderWarmup::Record record;
	// (Fewer in the translation: one that stands for no image of its own went, and the numbers don't fit.)
	return volumes != 0 && Read(words, record) && record.specialization.images.size() == info.images.size() ? Deep(record, volumes)
	                                                                                                         : Words {};
}

} // namespace Libs::Graphics::VolumeForms
