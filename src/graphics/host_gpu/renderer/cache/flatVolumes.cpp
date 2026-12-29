// KYTY_FLAT_VOLUMES (live flat_volumes, a weave base switch: 1 with the weave, 0 without): a small 2D texture bound where a compute
// program declares a volume is shown to it as a volume one slice deep.
//
// Why. While a volume loads Demon's Souls binds a small flat texture of zeros in its place (4x4, one level). The emulator makes a
// program for the shape of the texture bound, so every particle program needed a second version of itself, translated and given a
// pipeline of its own, for the few frames the volume took to come: 110 coming into one hall (m02_01), 22-24 ms of the GPU thread in
// one frame of a new player's, never used again; 90 more as the save loads.
//
// Why the picture is the same. Which programs: those that read the place by samples at level zero alone (LevelZeroVolumes), 1,286 of
// the 1,293 known to have met a flat texture there; for the others nothing changes. A volume's sample at level zero picks its texels
// by the first two coordinates as a 2D texture's does, and between the two slices round the third. Here both are the one slice,
// unless the sampler has a border on the third axis: then the texture stays flat (ShowFlatVolumes). Every known
// pair of versions was compared on an AMD card, bit for bit.
//
// The volume is a copy beside the texture's own image, which every other use of it keeps: both made from the game's bytes and told of
// each write to them, as two images of guest textures over one memory are (NoteGuestAlias), and freed as those are when the memory
// becomes a target or storage. Only of 16 texels a side at the most, and more than one in all: what stands in for something else is as small as this, a larger
// texture is bound for its own sake, for good, so that its version is worth making and its copy would cost memory.
//
// Asked on the GPU thread, once a lookup of a program that has such a place and a 2D texture in it: a dispatch whose set of images the
// table path knows asks nothing.
#include "graphics/guest_gpu/tile.h"
#include "graphics/host_gpu/renderer/cache/textureCache.h"
#include "graphics/host_gpu/renderer/image/imageView.h"
#include "graphics/host_gpu/renderer/image/textureCommon.h"
#include "graphics/shader/recompiler/ir/passes/ResourceMaterialization.h"
#include "live-counters.h"
#include "live-switch.h"
#include "speculation-state.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <mutex>

extern "C" {
extern volatile std::atomic_uint32_t kyty_local_speculate_mode; // KYTY_SPECULATE (graphics/guest_gpu/speculation.cpp)
}

namespace Libs::Graphics {
namespace {

constexpr uint32_t MostTexels = 16; // a side

// Why a 2D texture isn't shown as a volume by what its T# says, or null; `size`: its bytes in the game's memory. (Asked of whatever stands
// in the slot, before the specialization has looked at it: a stale T# may name a format nothing can be made of, which most functions
// below end the emulator over. So its class comes first.)
const char* ShapeRefusal(GraphicContext& graphics, const ShaderTextureResource& texture, uint64_t& size) {
	const uint32_t width = static_cast<uint32_t>(texture.Width5()) + 1u, height = static_cast<uint32_t>(texture.Height5()) + 1u;
	const auto     format = texture.Format();
	const auto     tile   = texture.TileMode();
	if (std::max(width, height) > MostTexels || std::max(width, height) < 2u) return "its size";
	if (texture.Depth() != 0 || texture.BaseArray5() != 0 || texture.BaseLevel() != 0 || texture.LastLevel() != 0 ||
	    texture.MaxMip() != 0 || texture.MinLod() != 0)
		return "its layers or levels";
	if (texture.fields[6] != 0 || texture.fields[7] != 0) return "its metadata";
	if (tile == Prospero::TileMode::kDepth || tile == Prospero::TileMode::kRenderTarget) return "a target's tiling";
	if (Prospero::SampledTextureNumericClass(format) != Prospero::TextureNumericClass::Float || Prospero::IsFmaskTextureFormat(format) ||
	    Prospero::BlockCompressedBytesPerBlock(format) != 0 || FindGuestDepthFormatPolicy(format) != nullptr ||
	    !IsValidImageSwizzle(texture.DstSelXYZW()))
		return "its format";
	const auto surface = TextureGetSurfaceFormatInfo(format);
	if (surface.conversion_format != Prospero::BufferFormat::kInvalid ||
	    !ImageOps::Supported(graphics, {.pixel_format = surface.vk_format, .type = Prospero::ImageType::kFlatVolume}))
		return "its format";
	TileTextureElementLayout element {};
	TileSurfaceLayout        layout {};
	TileSizeAlign            bytes {};
	if (!TileGetTextureElementLayout(format, element) ||
	    (tile != Prospero::TileMode::kLinear &&
	     !TileGetTiledTextureLayout({format, tile, TileSurfaceDimension::Dim2D, width, height, 1u, 1u, 1u}, layout)) ||
	    !TileGetTextureTotalSize(format, width, height, 1u, 1u, tile, false, bytes) || bytes.size == 0 || bytes.align == 0 ||
	    texture.Base40() % bytes.align != 0 || texture.Base40() >= TRACKER_ADDRESS_SIZE ||
	    bytes.size > TRACKER_ADDRESS_SIZE - texture.Base40())
		return "its place in memory";
	size = bytes.size;
	return nullptr;
}

// Whether an image `texture` names, which the program stores through, may reach into [address, address + size): of what has no layout
// here, wherever it begins before the end. (Asked only while a small texture stands in a volume's place.)
bool StoreReaches(const ShaderTextureResource& texture, uint64_t address, uint64_t size) {
	const uint64_t base = texture.Base40();
	if (texture.IsNull() || base >= address + size) return false;
	const uint32_t width = static_cast<uint32_t>(texture.Width5()) + 1u, height = static_cast<uint32_t>(texture.Height5()) + 1u;
	const uint32_t deep = static_cast<uint32_t>(texture.Depth()) + 1u, levels = static_cast<uint32_t>(texture.MaxMip()) + 1u;
	const bool     volume = texture.Type() == Prospero::ImageType::kColor3D;
	const auto     tile   = texture.TileMode();
	TileTextureElementLayout element {};
	TileSurfaceLayout        layout {};
	TileSizeAlign            bytes {};
	if (tile == Prospero::TileMode::kDepth || !TileGetTextureElementLayout(texture.Format(), element) ||
	    (tile != Prospero::TileMode::kLinear &&
	     !TileGetTiledTextureLayout({texture.Format(), tile, volume ? TileSurfaceDimension::Dim3D : TileSurfaceDimension::Dim2D, width, height,
	                                 volume ? deep : 1u, levels, 1u}, layout)) ||
	    !TileGetTextureTotalSize(texture.Format(), width, height, deep, levels, tile, volume, bytes))
		return true;
	return base + bytes.size > address;
}

// (The first few of each kind, with the T#: what the game binds there.)
[[gnu::noinline]] void Report(const ShaderTextureResource& texture, const char* refusal) {
	static std::atomic<uint32_t> reports[2] {};
	if (reports[refusal != nullptr ? 1 : 0].fetch_add(1, std::memory_order_relaxed) >= 16) return;
	const auto* const t = texture.fields;
	std::printf("Flat volumes: the %ux%u texture at 0x%llx (format %u) where a program declares a volume: %s%s (T# %08x %08x %08x %08x "
	            "%08x %08x)\n",
	            static_cast<uint32_t>(texture.Width5()) + 1u, static_cast<uint32_t>(texture.Height5()) + 1u,
	            static_cast<unsigned long long>(texture.Base40()), static_cast<uint32_t>(texture.Format()),
	            refusal != nullptr ? "a version for flat ones, for " : "shown as one of one slice", refusal != nullptr ? refusal : "", t[0],
	            t[1], t[2], t[3], t[4], t[5]);
	std::fflush(stdout);
}

} // namespace

TextureCache::FlatTexture TextureCache::FlatVolumes() {
	static auto& on = LiveSwitch::FindBase("flat_volumes");
	return on.load(std::memory_order_relaxed) != 0 ? &TextureCache::ShowsFlatVolume : nullptr;
}

bool TextureCache::TakeFlatVolumeMark(ShaderTextureResource& texture) {
	if (texture.fields[7] != ShaderRecompiler::IR::FlatVolumeMark || texture.Type() != Prospero::ImageType::kColor3D) return false;
	texture.fields[3] = (texture.fields[3] & 0x0fffffffu) | static_cast<uint32_t>(Prospero::ImageType::kColor2D) << 28u;
	texture.fields[7] = 0;
	return true;
}

bool TextureCache::ShowsFlatVolume(const ShaderRecompiler::IR::ResourcePlan& program,
                                   const ShaderRecompiler::IR::ResourceSnapshot& resources, uint32_t index) {
	const auto& image = resources.images[index];
	auto* const cache = s_flat_volumes;
	// (Mode 4's speculations look textures up off the GPU thread, read only: they know no copies.)
	if (cache == nullptr || kyty_local_speculate_mode.load(std::memory_order_relaxed) == 4) return false;
	ShaderTextureResource texture;
	std::memcpy(texture.fields, image.dwords.data(), sizeof(texture.fields));
	const std::scoped_lock lock {cache->m_lock};
	// (All of its words: its levels and metadata stand in the last three.)
	auto                   known = std::ranges::find_if(cache->m_flat_volumes, [&](const FlatVolume& entry) {
        return entry.size != 0 && std::equal(entry.words.begin(), entry.words.end(), image.dwords.begin());
	});
	if (known == cache->m_flat_volumes.end()) {
		uint64_t size = 0;
		if (const char* const refusal = ShapeRefusal(cache->m_graphics, texture, size); refusal != nullptr) {
			LiveCounters::Add(LiveCounters::FlatVolumeKept);
			Report(texture, refusal);
			return false;
		}
		known  = cache->m_flat_volumes.begin() + cache->m_flat_volume_next++ % cache->m_flat_volumes.size();
		*known = {.address = texture.Base40(), .size = size};
		std::copy_n(image.dwords.begin(), known->words.size(), known->words.begin());
		Report(texture, nullptr);
	}
	// (Nor where the program itself stores into its memory, or into a larger texture this one is a part of.)
	const auto& images = program.info.images;
	bool        shown  = true;
	for (size_t other = 0; shown && other < std::min(images.size(), resources.images.size()); other++) {
		if (images[other].resource_class == ShaderRecompiler::IR::ImageResourceClass::Sampled) continue;
		std::memcpy(texture.fields, resources.images[other].dwords.data(), sizeof(texture.fields));
		shown = !StoreReaches(texture, known->address, known->size);
	}
	shown = shown && cache->FlatVolumeHolds(*known);
	LiveCounters::Add(shown ? LiveCounters::FlatVolumeShown : LiveCounters::FlatVolumeKept);
	return shown;
}

// Whether nothing but textures the game made, of exactly this memory, stands over it: no image the GPU wrote, no target's, no
// storage's. (m_lock is held.) Asked again when an image came or went anywhere, or while there is no copy: with one, a target or a
// storage image at its address frees it (FreeGuestAliases), which moves the epoch. (Not so what the GPU writes into a larger texture
// this one is a level or a layer of: the texture stays flat then, a view of the larger.)
bool TextureCache::FlatVolumeHolds(FlatVolume& entry) {
	const auto epoch = m_resolution_epoch.load(std::memory_order_relaxed);
	if (entry.epoch == epoch && entry.copy) {
		const auto* const copy = m_slot_images.try_get(entry.copy);
		const auto* const flat = entry.flat ? m_slot_images.try_get(entry.flat) : copy;
		if (copy != nullptr && flat != nullptr && GuestTexture(*copy) && GuestTexture(*flat)) return true;
	}
	const auto was   = entry.copy;
	bool       holds = true;
	entry.flat = entry.copy = {};
	for (const auto id: FindImagesInRegion(entry.address, entry.size, false)) {
		const auto& image = m_slot_images[id];
		const bool  same  = image.info.data.address == entry.address && image.info.data.size == entry.size;
		holds             = holds && same && GuestTexture(image);
		if (same) (image.info.type == Prospero::ImageType::kFlatVolume ? entry.copy : entry.flat) = id;
	}
	entry.epoch = epoch;
	if (entry.copy && !holds) { // (one made again beside a target, by a set that held the one before: it would go stale unseen)
		if (GuestTexture(m_slot_images[entry.copy])) FreeImage(entry.copy, "flat-volume-over");
		entry.copy = {};
	}
	if (entry.copy && entry.copy != was) LiveCounters::Add(LiveCounters::FlatVolumeCopies);
	return holds;
}

// Once a flip (m_lock is held): a copy is kept as long as the texture's own image, though no program was shown it for a while: made
// again, it would have every set with that texture looked at again. Both gone, its entry waits for the next time.
void TextureCache::KeepFlatVolumes() {
	for (auto& entry: m_flat_volumes) {
		if (!entry.copy || !entry.flat) continue;
		auto* const copy = m_slot_images.try_get(entry.copy);
		const auto* const flat = m_slot_images.try_get(entry.flat);
		if (copy != nullptr && copy->registered && flat != nullptr && flat->registered) TouchImage(*copy);
	}
}

// FindImage's question of each image over a request. (In front of ResolveOverlap, not in it: that keeps its PGO profile.)
TextureCache::OverlapResult TextureCache::OverlapOf(const ImageInfo& requested, BindingType binding, ImageId cached_id, ImageId merged_id) {
	const auto* const cached = m_slot_images.try_get(cached_id);
	return cached != nullptr && requested.data.address == cached->info.data.address &&
	               (requested.type == Prospero::ImageType::kFlatVolume) != (cached->info.type == Prospero::ImageType::kFlatVolume)
	           ? BesideFlatVolume(requested, binding, cached_id, merged_id)
	           : ResolveOverlap(requested, binding, cached_id, merged_id);
}

// The two images at one address, where one is a copy shown as a volume: neither serves as the other. Both guest textures: side by
// side. Else the memory becomes a target or storage, or is one: the copy goes.
TextureCache::OverlapResult TextureCache::BesideFlatVolume(const ImageInfo& requested, BindingType binding, ImageId cached_id,
                                                           ImageId merged_id) {
	auto& cached = m_slot_images[cached_id];
	if (GuestTextureRequest(binding, requested) && GuestTexture(cached)) NoteGuestAlias(requested, cached);
	else if (cached.info.type == Prospero::ImageType::kFlatVolume) FreeImage(cached_id, "flat-volume-written");
	return {merged_id};
}

} // namespace Libs::Graphics
