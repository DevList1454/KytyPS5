#ifndef EMULATOR_INCLUDE_EMULATOR_GRAPHICS_GRAPHICCONTEXT_H_
#define EMULATOR_INCLUDE_EMULATOR_GRAPHICS_GRAPHICCONTEXT_H_

#include "common/abi.h"
#include "common/common.h"
#include "common/threads.h"
#include "graphics/host_gpu/vulkanCommon.h" // IWYU pragma: export

#include <atomic>
#include <functional>
#include <map>
#include <mutex>
#include <tuple>
#include <vector>
#include <vk_mem_alloc.h>

namespace Libs::Graphics {

struct VulkanImage;
class PipelineBinaries;
class PipelineBinaryWriter;
class PlayedPipelines;
class PipelineCacheBlobs;
class PipelineCacheBlobWriter;

inline constexpr uint32_t VULKAN_TARGET_API_VERSION = VK_API_VERSION_1_3;

struct GraphicContext {
	vk::Instance                       instance                              = nullptr;
	vk::DebugUtilsMessengerEXT         debug_messenger                       = nullptr;
	vk::PhysicalDevice                 physical_device                       = nullptr;
	vk::PhysicalDeviceProperties       physical_device_properties            = {};
	vk::PhysicalDeviceMemoryProperties physical_device_memory_properties     = {};
	vk::Device                         device                                = nullptr;
	VmaAllocator                       allocator                             = nullptr;
	bool                               memory_budget_ext_enabled             = false;
	// VK_EXT_memory_priority, enabled only for KYTY_SIMULATE_VRAM_MB (vma.cpp).
	bool                               memory_priority_enabled               = false;
	// KYTY_FULLSCREEN_EXCLUSIVE=0|1 (Windows, issue #166): the swapchain asks the driver to keep out of exclusive
	// fullscreen (0) or allows it (1), through VK_EXT_full_screen_exclusive; -1 (unset on a GPU other than AMD's, or
	// the extension missing): the driver's own choice. Unset on an AMD GPU: 0, full_screen_exclusive_default.
	int                                full_screen_exclusive                 = -1;
	bool                               full_screen_exclusive_default         = false;
	bool                               compute_subgroup_size_control_enabled = false;
	// A pipeline may require 64-lane subgroups of its pixel shader (KYTY_PS_WAVE64).
	bool                               fragment_wave64_requirable            = false;
	// With subgroup size control: wave64 compute programs run on 64-lane subgroups (else emulated on 32-lane ones, two
	// guest lanes an invocation). VulkanInitSubgroupSizeControl decides it (KYTY_COMPUTE_WAVE64).
	bool                               compute_wave64_native                 = false;
	// The Steam Deck's GPU (Van Gogh) with Linux' RADV (VulkanInitSubgroupSizeControl).
	bool                               steam_deck_radv                       = false;
	// VK_AMD_shader_explicit_vertex_parameter enabled for the barycentrics of AMD's older Windows compiler (issue #305;
	// AmdExplicitVertexBarycentrics in vulkanWindow.cpp, ShaderRecompiler::Frontend::TranslatorFeatureAmdBarycentrics).
	bool                               amd_explicit_vertex_barycentrics      = false;
	// VK_EXT_fragment_shader_interlock's pixel interlock and storage image reads without a format enabled
	// (PixelInterlockExtension in vulkanWindow.cpp, ShaderRecompiler::Frontend::TranslatorFeaturePixelInterlock).
	bool                               fragment_shader_pixel_interlock       = false;
	// VK_EXT_device_address_binding_report enabled, its debug messenger made (AddressBindingReport in vulkanWindow.cpp,
	// DeviceFault::BindingCallback): the device fault report names the memory bound at a faulting address (issue #314).
	bool                               address_binding_report                = false;
	vk::DebugUtilsMessengerEXT         binding_messenger                     = nullptr;
	bool                               sample_rate_shading_enabled           = false;
	bool                               attachment_feedback_loop_enabled      = false;
	bool                               provoking_vertex_last_enabled         = false;
	bool                               supports_block_texel_view              = false;
	// VK_PIPELINE_CREATE_FAIL_ON_PIPELINE_COMPILE_REQUIRED_BIT is usable.
	bool                               pipeline_cache_control_enabled        = false;
	// The static precompile's pipelines (PipelineCache): looked up first when a pipeline is
	// created, never compiled into outside the precompile.
	vk::PipelineCache                  static_pipeline_cache                 = nullptr;
	// VK_KHR_pipeline_binary (and maintenance5's create flags) is enabled: the static precompile's
	// pipelines are its binaries instead (pipelineBinaries.h); in the precompile, its output.
	bool                               pipeline_binaries_enabled             = false;
	// VK_KHR_maintenance5 is enabled (with the binaries, or alone): pipelines can take SPIR-V inline,
	// so shader modules are kept as SPIR-V instead of driver objects (ModuleStore).
	bool                               maintenance5_enabled                  = false;
	// VK_KHR_maintenance7 is enabled: the weave will run, KYTY_WEAVE_SECONDARIES reads 1 (vulkanWindow.cpp) and the
	// device has it, so a render pass may hold its own commands and secondaries both (the weave's whole strands, recorded
	// by their workers).
	bool                               maintenance7_enabled                  = false;
	// VK_EXT_shader_module_identifier is enabled (the window's device, where the weave will run): stored pipelines are
	// found by their shaders' identifiers (pipelineKeyIds.h).
	bool                               module_identifiers_enabled            = false;
	// VK_NV_copy_memory_indirect: an upload prologue's copies are one command (BufferCache::UploadDirtyRanges).
	bool                               copy_memory_indirect_enabled          = false;
	// KYTY_PIPELINE_STATS (diagnostic): VK_KHR_pipeline_executable_properties, the driver's statistics of pipelines.
	bool                               pipeline_statistics_enabled           = false;
	// False (the emulator): the driver keeps no copy of its own of the pipelines it makes (the
	// precompile's captures of static cache hits come from that copy).
	bool                               pipeline_binary_internal_cache        = true;
	const PipelineBinaries*            pipeline_binaries                     = nullptr;
	PipelineBinaryWriter*              pipeline_binary_writer                = nullptr;
	// Pipelines compiled in earlier sessions' play, and this one's kept (pipelineBinaries.h).
	PlayedPipelines*                   played_pipelines                      = nullptr;
	// Without pipeline binaries: the static precompile's pipelines as each one's own pipeline cache data, keyed by
	// its identity (pipelineCacheBlobs.h); in the precompile, its output.
	const PipelineCacheBlobs*          pipeline_blobs                        = nullptr;
	PipelineCacheBlobWriter*           pipeline_blob_writer                  = nullptr;
	// A precompile is making pipelines: one the driver refuses is left out (shaders.cpp PipelineRefused).
	bool                               precompiling                          = false;
	bool                                      mesh_shader_enabled                   = false;
	vk::PhysicalDeviceMeshShaderPropertiesEXT mesh_shader_properties                = {};
	uint32_t                           subgroup_size                         = 0;
	uint32_t                           min_subgroup_size                     = 0;
	uint32_t                           max_subgroup_size                     = 0;
	uint32_t                           max_push_descriptors                  = 0;
	// Fragment shaders support subgroup vote/arithmetic (LOD statistics reduction).
	bool                               fragment_subgroup_reduction           = false;
	vk::ShaderStageFlags               required_subgroup_size_stages         = {};
	Common::Mutex                      queue_mutex;
	uint32_t                           queue_family = static_cast<uint32_t>(-1);
	vk::Queue                          queue        = nullptr;
	// KYTY_READBACK_QUEUE (set at device creation): a transfer-only queue for guest readback
	// copies (src/local/readback-queue.h); buffers are then shared with its family.
	uint32_t                           readback_family = static_cast<uint32_t>(-1);
	vk::Queue                          readback_queue  = nullptr;
	Common::Mutex                      readback_queue_mutex; // (DeviceQueuesGuard; one thread submits at a time)
	// Windows: a second queue of the graphics family used only for vkQueuePresentKHR. The
	// driver can block a present in the kernel until earlier GPU work on its queue is done;
	// on the graphics queue that held queue_mutex against the very submissions that work
	// waited for. Null: presents use `queue` under queue_mutex.
	Common::Mutex                      present_queue_mutex;
	vk::Queue                          present_queue = nullptr;
	bool                               present_queue_created = false; // queue index 1 of queue_family
	// KYTY_FRAMEGEN_BACKEND=fsr: the queues of FSR's frame generation swapchain (frame-gen.cpp), its own: presents and
	// UI composition (queue index 2 of queue_family, or with fewer graphics queues index 2 of the compute family, which
	// then can present), async compute and image acquires (a compute-only family). Null without FSR.
	vk::Queue                          fsr_present_queue = nullptr;
	vk::Queue                          fsr_compute_queue = nullptr;
	vk::Queue                          fsr_acquire_queue = nullptr;
	uint32_t                           fsr_compute_family = static_cast<uint32_t>(-1);
	uint32_t                           fsr_present_family = static_cast<uint32_t>(-1);

	[[nodiscard]] const vk::PhysicalDeviceProperties& GetPhysicalDeviceProperties() const {
		return physical_device_properties;
	}

	[[nodiscard]] const vk::PhysicalDeviceMemoryProperties&
	GetPhysicalDeviceMemoryProperties() const {
		return physical_device_memory_properties;
	}

	[[nodiscard]] vk::FormatProperties GetFormatProperties(vk::Format format) const {
		std::scoped_lock lock(m_format_properties_mutex);
		auto [it, inserted] = m_format_properties.try_emplace(format);
		if (inserted) {
			physical_device.getFormatProperties(format, &it->second);
		}
		return it->second;
	}

	[[nodiscard]] vk::Result GetImageFormatProperties(vk::Format format, vk::ImageType type,
	                                                  vk::ImageTiling            tiling,
	                                                  vk::ImageUsageFlags        usage,
	                                                  vk::ImageCreateFlags       flags,
	                                                  vk::ImageFormatProperties* properties) const {
		using Key = std::tuple<vk::Format, vk::ImageType, vk::ImageTiling, vk::ImageUsageFlags,
		                       vk::ImageCreateFlags>;
		std::scoped_lock lock(m_image_format_properties_mutex);
		auto [it, inserted] =
		    m_image_format_properties.try_emplace(Key {format, type, tiling, usage, flags});
		if (inserted) {
			it->second.first = physical_device.getImageFormatProperties(format, type, tiling, usage,
			                                                            flags, &it->second.second);
		}
		if (properties != nullptr) {
			*properties = it->second.second;
		}
		return it->second.first;
	}

	// Wave64 compute programs run natively: chosen with subgroup size control, else when every subgroup has 64 lanes.
	[[nodiscard]] bool SupportsComputeWave64() const noexcept {
		return compute_subgroup_size_control_enabled ? compute_wave64_native : subgroup_size == 64u;
	}

	// The subgroup size the emulator's own compute pipelines require: 32 where compute pipelines choose one (AMD), as the
	// game's compute pipelines there do; 0 elsewhere (the driver's). An RDNA2 driver crashed compiling the first tiler
	// pipeline, which required none (issue #43).
	[[nodiscard]] uint32_t InternalComputeSubgroupSize() const noexcept {
		return compute_subgroup_size_control_enabled && min_subgroup_size <= 32u && max_subgroup_size >= 32u ? 32u : 0u;
	}

	[[nodiscard]] vk::DeviceSize StorageMinAlignment() const {
		const auto alignment = physical_device_properties.limits.minStorageBufferOffsetAlignment;
		return alignment != 0 ? alignment : 1;
	}

	[[nodiscard]] bool CreateAllocator();
	void               DestroyAllocator();
	void               DestroyAheadPools();
	void               MakeSmallPool();
	// Images of the helper's own memory (ahead_image_pool), whose lock it holds while the driver gives it more: DeleteImage hands one
	// it would free to the helper, which frees them here (FreeAheadImages; DestroyAheadPools those left).
	void               TagAheadImage(VmaAllocation allocation);
	void               FreeAheadImages();
	void               LogMemoryBudget() const;
	[[nodiscard]] bool CanReportMemoryUsage() const noexcept { return memory_budget_ext_enabled; }
	[[nodiscard]] uint64_t GetDeviceMemoryUsage() const;
	// The video memory heap's budget less its usage (VMA's figures, the largest device-local heap): what a new
	// device-local allocation can take without going over the budget; 0 without the driver's figures.
	[[nodiscard]] uint64_t GetVideoMemoryRoom() const;
	// What the allocator may ask the driver for to place so many bytes of video memory: a whole block of its own, or for more than half
	// of one these bytes alone.
	[[nodiscard]] static uint64_t VideoMemoryTaken(uint64_t bytes) noexcept;
	// The driver's usage figures read again (VMA otherwise refreshes them every 30 of its own allocations: memory
	// the driver takes itself, such as pipelines, shows late).
	void                   RefreshMemoryBudget();
	// Windows' figures for the process's video memory (LocalPlatform::QueryVideoMemory) without the simulation's
	// ballast; false where there are none.
	[[nodiscard]] bool     QueryLocalVideoMemory(uint64_t* usage, uint64_t* budget) const;
	// The video memory in use that isn't VMA's: the driver's own (pipelines, shader local memory, descriptors). 0 without
	// Windows' figure. Cheap: of VMA's locks its budget's alone, for a copy. (NVIDIA's plain memory type counts too: LogVideoMemory tells it apart.)
	[[nodiscard]] uint64_t DriverVideoMemory() const;
	// A log line on where the video memory goes (Windows' and VMA's figures): diagnostics.
	void                   LogVideoMemory(const char* label) const;
	// ... and one on the allocator's blocks of it and the room between things in them, when either moved by 256 MiB, or after five minutes
	// (asked every 60 flips; `line`: from where the caches clear). Cheap: of the allocator's sums, nothing is walked.
	void                   LogBlocks(uint64_t flip, uint64_t line) const;
	[[nodiscard]] uint64_t GetTotalMemoryBudget() const;
	// `guest_texture`: an image of the guest's (Image, image.cpp), not one of the emulator's own (presenter, frame generation, super
	// resolution): KYTY_TEXTURE_HOST_MODE=pd places only those flexibly.
	[[nodiscard]] bool     CreateImage(const vk::ImageCreateInfo& info, VulkanImage& image, bool guest_texture = false);
	// (CreateImage: a texture made in the host-preferred type, KYTY_TEXTURE_HOST_AT; where it really is, logged.)
	void                   NoteHostPreferredTexture(VmaAllocation allocation, double host_at);
	void                   DeleteImage(VulkanImage& image);
	// Frees the images kept for reuse (KYTY_IMAGE_POOL): video memory ran out.
	void                   TrimImagePool();
	// How often that was done; what the pool holds at the most, and so many bytes of that taken by images the texture cache keeps itself
	// (KYTY_KEEP_PAIRS).
	[[nodiscard]] static uint32_t ImagePoolTrims() noexcept;
	[[nodiscard]] static uint64_t ImagePoolLimit() noexcept;
	static void                   HoldPairs(uint64_t bytes) noexcept;
	void                   ReportMemoryFallback(const char* what, uint64_t bytes) const;
	// Out of memory past every fallback (issue #228: VMA's answer is OUT_OF_DEVICE_MEMORY whatever refused it): the
	// driver's own answer to the same size in video and in system memory, VMA's memory objects against the GPU's limit
	// and the PC's RAM and commit, the first few times.
	void                   DescribeAllocationFailure(const char* what, uint64_t bytes) const;
	// That, then `create` again every 100 ms for up to 10 s while memory may come back (frees in flight, Windows growing
	// its page file), with the images kept for reuse freed each time; true once it made it.
	bool                   RetryAllocation(const char* what, uint64_t bytes, const std::function<bool()>& create);
	// KYTY_SIMULATE_VRAM_MB: the video memory taken at start-up (left out of the budget and usage above).
	// A budget under 12 GiB (CreateAllocator): less than the game's working set (Boletaria ~11 GB). Textures yield video
	// memory to render targets and buffers (CreateImage); the pipeline warmup leaves its pipelines to first use.
	bool                          small_video_memory = false;
	// The default of the reduced texture levels (KYTY_TEXTURE_REDUCE, vma.cpp): a card of 12 GiB of video memory or
	// less, by its size, not its budget, which other programs and frame generation move (issue #215: a 16 GB RTX 5080 at
	// 12.06-12.21 GiB of budget, DLSS-G and DLSS on, ran with full textures at 11.7 GiB in use and no frame drops).
	bool                          reduce_texture_levels = false;
	// The game buffers' own VMA pool (BufferCache), whose blocks BufferCache::Defragment compacts. KYTY_BUFFER_DEFRAG:
	// on with a small video memory, 0 off, 1 on any GPU. Null: off, game buffers in
	// the small things' pool or VMA's default ones (AskGamePool).
	VmaPool                       game_buffer_pool = nullptr;
	// KYTY_SMALL_BLOCKS (MakeSmallPool, vma.cpp): video memory's small things in blocks of 64 MiB of their own, on cards whose blocks
	// are larger. Null: where VMA puts them.
	static constexpr uint64_t     SmallBlock = uint64_t {64} << 20u, SmallThing = uint64_t {16} << 20u;
	uint64_t                      small_buffer    = uint64_t {2} << 20u; // the largest buffer that goes there (MakeSmallPool)
	VmaPool                       small_pool      = nullptr;
	// So near the line where the caches clear the card counts as filling: a world left goes at once (TextureCache::RetireOldWorld), and
	// the closer it comes the more room hidden scenery leaves for what is drawn (HiddenAhead::RoomKept).
	static constexpr uint64_t     NearLine = uint64_t {1536} << 20u;
	// ... that much, with so much in use: as much as that is past the mark so far under the line.
	[[nodiscard]] static uint64_t RoomKept(uint64_t used, uint64_t line) noexcept {
		const uint64_t mark = line - std::min(line, NearLine);
		return used > mark ? std::min(used - mark, NearLine) : 0;
	}
	// Bytes of textures of the small blocks let go for that room, which the GPU isn't done with yet (KYTY_IDLE_FIRST).
	mutable std::atomic<uint64_t> leaving {0};
	// KYTY_LARGE_HOLES (large_holes; vma.cpp): from so near on a small texture that finds no room in the small things' blocks takes some between the
	// large things, as long as so much is left to these, before a block is fetched for it. NoteLine: once a flip, from where the caches clear.
	static constexpr uint64_t     LargeHolesNear = uint64_t {512} << 20u, LargeHolesLeft = uint64_t {256} << 20u;
	void                          NoteLine(uint64_t line) const;
	mutable std::atomic<uint64_t> large_holes_above {UINT64_MAX}; // (the video memory in use from which it is so)
	uint32_t                      small_pool_type = UINT32_MAX; // its memory type: video memory
	// An allocation of so many bytes, a buffer of usages AllFlags has or a sampled colour image, asks for a place there, if there is such
	// a pool and it is small. LeaveSmallPool: it got none there, and asks as if there were no such pool (false: it hadn't asked there).
	void                          AskSmallPool(VmaAllocationCreateInfo& info, uint64_t bytes) const;
	void                          AskGamePool(VmaAllocationCreateInfo& info, uint64_t bytes, uint64_t address) const; // (a game buffer: its own pool, else that one)
	// A buffer made there if it is small, else, or with no place there, as vmaCreateBuffer makes one.
	VkResult                      CreateSmallBuffer(const VkBufferCreateInfo& create, VmaAllocationCreateInfo& info, VkBuffer& buffer, VmaAllocation& memory) const;
	bool                          LeaveSmallPool(VmaAllocationCreateInfo& info) const;
	// KYTY_HOLES_FIRST (holes_first; vma.cpp): whether what can do without a place asks first for room the blocks have already. AskHole:
	// an allocation (of the kinds above) is to get that or fail, never a new block.
	[[nodiscard]] bool            HolesFirst() const;
	// ... and with it, up to the line where the caches clear: what lies in a hole takes nothing of the card (2: as if it did).
	[[nodiscard]] bool            HolesAlways() const;
	// The room between things in the small things' blocks. (Under a read lock of the allocator's over that pool: 0.1 us with 41 blocks.)
	[[nodiscard]] uint64_t        SmallRoom() const;
	[[nodiscard]] bool            InSmallBlocks(VmaAllocation allocation) const;
	// So many bytes of the dead textures in those blocks, which the image pool keeps for reuse, go, the oldest first, 32 at most.
	// Their bytes. (Any thread. `later`: their memory by the buffers' reclaimer, for one that isn't to wait for the driver.)
	uint64_t                      DropDeadTextures(uint64_t bytes, bool later = false) const;
	void                          AskHole(VmaAllocationCreateInfo& info, uint64_t bytes) const;
	// KYTY_EMPTY_BLOCKS (BufferCache::EmptyBlocks): what a game buffer's allocation is marked with, its guest address (whole 16 KiB pages: the lowest
	// bit says that it is one).
	[[nodiscard]] static void*    BufferMark(uint64_t address) { return reinterpret_cast<void*>(address | 1u); }
	// ... and an image made for the texture cache, or in room of these blocks for the hidden scenery helper: the second bit. (The helper's own
	// memory keeps its tag: TagAheadImage.)
	[[nodiscard]] static void*    ImageMark(uint64_t address) { return reinterpret_cast<void*>(address | 2u); }
	void                          MarkImage(VmaAllocation allocation, uint64_t address) const;
	// ... and a scratch buffer of the tiler's, kept for reuse when it isn't in use: this alone.
	[[nodiscard]] static void*    ScratchMark() { return reinterpret_cast<void*>(uintptr_t {4}); }
	// The blocks of the small things', and of the hidden scenery helper's buffers, in which nothing lies but game buffers, `most` bytes of them, and
	// dead textures kept for reuse: the one with the least first. Then (KYTY_MOVE_TEXTURES, `with`) those with living textures, scratch buffers or more
	// buffers too, `most_with` bytes of all together. Not those of `but`. (None, too, if somebody has the blocks' lock for longer than a look.)
	struct SparseBlock {
		struct Texture {
			uint64_t      address = 0;
			VmaAllocation memory  = nullptr; // (to be told apart by: the helper may have freed one meanwhile)
			uint64_t      size = 0, alignment = 0;
		};
		VkDeviceMemory        memory = VK_NULL_HANDLE;
		std::vector<uint64_t> buffers;         // (their addresses)
		std::vector<Texture>  textures;        // (the living ones)
		uint32_t              scratch = 0;     // (the tiler's buffers)
		uint64_t              bytes   = 0;     // (what lies there, but for dead textures)
		bool                  with    = false; // (more than a few buffers: by KYTY_MOVE_TEXTURES' rules)
		[[nodiscard]] bool    Empty() const { return buffers.empty() && textures.empty() && scratch == 0; }
	};
	[[nodiscard]] std::vector<SparseBlock> SparseBlocks(uint64_t most, uint64_t most_with, const std::vector<VkDeviceMemory>& but) const;
	// What lives in the small things' block of that memory now. Gone: there is no such block. Other: something of another kind lies there.
	enum class Lives : uint8_t { Gone, Other, Known };
	[[nodiscard]] Lives           LivesIn(VkDeviceMemory memory, SparseBlock& block) const;
	// An image as `like`, in a hole as CreateBufferElsewhere's buffer.
	[[nodiscard]] bool            CreateImageElsewhere(const VulkanImage& like, uint64_t address, const SparseBlock& from, VulkanImage& made) const;
	// Whether each of these textures, 1 MiB and larger, would find a hole elsewhere, all at once. (Asked for, and given back.)
	[[nodiscard]] bool            HolesFor(const SparseBlock& from) const;
	// A game buffer made in a hole of the small things' blocks, but not of that block, nor of one that holds less than it did. False: there is none.
	[[nodiscard]] bool            CreateBufferElsewhere(uint64_t size, uint64_t address, const SparseBlock& from, VkBuffer& buffer, VmaAllocation& memory) const;
	// So many at the most of the dead textures that lie in it go, their memory by the buffers' reclaimer: how many did.
	uint32_t                      DropDeadTexturesIn(VkDeviceMemory memory, uint32_t most) const;
	[[nodiscard]] VkDeviceMemory  MemoryOf(VmaAllocation allocation) const;
	// The empty block the allocator keeps of the small things' goes, by the reclaimer too: if there is one, or (no look) the one that what the
	// reclaimer has still to free leaves.
	void                          SweepEmptyBlock(bool look = true) const;
	static void                   SortBlocks(VmaPool pool); // (the fullest first)
	// The helper's own two pools (1: the images', 2: the buffers', which it makes again as it needs them): those that are there and in which nothing
	// lies, and given back with the empty block each keeps. (The helper's thread.)
	[[nodiscard]] uint32_t        EmptyAheadPools() const;
	void                          ReturnAheadPools(uint32_t which);
	void                          SetAheadBufferPool(VmaPool pool); // (one just made)
	// The buffers the hidden scenery's helper makes (KYTY_HIDDEN_AHEAD): a pool of its own, whose lock no other thread's
	// allocations take.
	VmaPool                       ahead_buffer_pool = nullptr;
	VmaPool                       ahead_image_pool  = nullptr;
	// An image only sampled and copied (CreateImage places these apart on such a GPU).
	[[nodiscard]] static bool     IsTextureUsage(vk::ImageUsageFlags usage) {
		return !(usage & (vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eDepthStencilAttachment |
		                  vk::ImageUsageFlagBits::eStorage));
	}
	std::vector<vk::DeviceMemory> simulation_ballast;
	uint64_t                      simulation_ballast_bytes = 0;

	uint32_t screen_width  = 0;
	uint32_t screen_height = 0;

private:
	mutable std::mutex                                 m_format_properties_mutex;
	mutable std::map<vk::Format, vk::FormatProperties> m_format_properties;
	mutable std::mutex                                 m_image_format_properties_mutex;
	mutable std::map<std::tuple<vk::Format, vk::ImageType, vk::ImageTiling, vk::ImageUsageFlags,
	                            vk::ImageCreateFlags>,
	                 std::pair<vk::Result, vk::ImageFormatProperties>>
	    m_image_format_properties;
};

// Every queue the emulator submits to, held: a call that waits for the whole device (vkDeviceWaitIdle, as AMD's FSR
// runtime does making and destroying its contexts) wants them left alone, and the validation layer caught the recording
// worker submitting through it at an F11 (issue #174). Nothing new reaches the GPU meanwhile.
class DeviceQueuesGuard {
public:
	// NOLINTNEXTLINE(google-runtime-references)
	explicit DeviceQueuesGuard(GraphicContext& graphics)
	    : m_queue(graphics.queue_mutex), m_readback(graphics.readback_queue_mutex), m_present(graphics.present_queue_mutex) {}
	KYTY_CLASS_NO_COPY(DeviceQueuesGuard);

private:
	Common::LockGuard m_queue, m_readback, m_present;
};

struct VulkanImageState {
	vk::PipelineStageFlags2 pl_stage    = vk::PipelineStageFlagBits2::eAllCommands;
	vk::AccessFlags2        access_mask = vk::AccessFlagBits2::eNone;
	vk::ImageLayout         layout      = vk::ImageLayout::eUndefined;
	bool                    guest       = false; // set by a guest draw's or dispatch's bindings (a transit group)
};

struct VulkanImage {
	VulkanImage() = default;
	KYTY_CLASS_NO_COPY(VulkanImage);

	vk::Format                    format      = vk::Format::eUndefined;
	vk::ImageType                 image_type  = vk::ImageType::e2D;
	vk::Extent3D                  extent      = {1, 1, 1};
	uint32_t                      layers      = 1;
	uint32_t                      mip_levels  = 1;
	uint32_t                      samples     = 1;
	vk::ImageUsageFlags           usage       = {};
	vk::ImageCreateFlags          flags       = {};
	vk::Image                     image       = nullptr;
	VulkanImageState              state;
	std::vector<VulkanImageState> subresource_states;
	VmaAllocation                allocation = nullptr;
	bool                         apart      = false; // its memory is room again as it dies: it isn't kept for one like it (DeleteImage)
	uint64_t                     leaves     = 0;     // ... so many bytes, counted as on their way (GraphicContext::leaving)
};



// Offline tools: the emulator's device without a window (vulkanWindow.cpp).
bool CreateHeadlessGraphicContext(GraphicContext& graphic_ctx);

} // namespace Libs::Graphics

#endif /* EMULATOR_INCLUDE_EMULATOR_GRAPHICS_GRAPHICCONTEXT_H_ */
