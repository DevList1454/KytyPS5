#include "graphics/host_gpu/vulkanCommon.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wnullability-completeness"
#pragma clang diagnostic ignored "-Wunused-private-field"
#pragma clang diagnostic ignored "-Wunused-variable"
#endif

#define VMA_IMPLEMENTATION
#include <vk_mem_alloc.h>

#if defined(__clang__)
#pragma clang diagnostic pop
#endif

#include "common/assert.h"
#include "common/logging/log.h"
#include "common/profiler.h"
#include "graphics/host_gpu/graphicContext.h"
#include "graphics/host_gpu/renderer/cache/streamBuffer.h"
#include "graphics/host_gpu/videoMemory.h"
#include "frame-gen.h"
#include "live-counters.h"
#include "live-switch.h"
#include "local-platform.h"
#include "overlay-tally.h"
#include "spare-block.h"
#include "wait-log.h"

#include <cstdio>

#include <algorithm>
#include <cinttypes>
#include <vulkan/vulkan_format_traits.hpp>

namespace Libs::Graphics {

void FlushBufferReclaimer(); // streamBuffer.cpp (KYTY_BUFFER_RECLAIM)

// Local diagnostic (live `vma <path>`): VMA is thread-safe, so the live thread writes it.
static VmaAllocator          g_report_allocator = nullptr;
static const GraphicContext* g_report_context   = nullptr;
// KYTY_SPARE_BLOCK: the driver's figure of the memory in use read again (VMA asks it itself only every 30 allocations).
static void RereadBudget() {
	if (g_report_context != nullptr) const_cast<GraphicContext*>(g_report_context)->RefreshMemoryBudget();
}
// The size of the allocator's blocks.
static uint64_t g_block = VMA_DEFAULT_LARGE_HEAP_BLOCK_SIZE;
// Freed images kept for reuse (KYTY_IMAGE_POOL): at most 1 GiB, and a 16th of the GPU's memory budget.
static uint64_t g_image_pool_limit = 1024ull << 20;
static void WriteVmaReport(const char* path) {
	if (g_report_allocator == nullptr) return;
	if (g_report_context != nullptr) g_report_context->LogVideoMemory("live");
	char* json = nullptr;
	vmaBuildStatsString(g_report_allocator, &json, VK_TRUE);
	if (FILE* file = std::fopen(path, "wb"); file != nullptr) {
		std::fputs(json, file);
		std::fclose(file);
	}
	vmaFreeStatsString(g_report_allocator, json);
}

bool GraphicContext::CreateAllocator() {
	KYTY_PROFILER_FUNCTION();
	EXIT_IF(instance == nullptr || physical_device == nullptr || device == nullptr ||
	        allocator != nullptr);

	VmaVulkanFunctions functions {};
	functions.vkGetInstanceProcAddr = VULKAN_HPP_DEFAULT_DISPATCHER.vkGetInstanceProcAddr;
	functions.vkGetDeviceProcAddr   = VULKAN_HPP_DEFAULT_DISPATCHER.vkGetDeviceProcAddr;
	// (KYTY_WAIT_LOG: null without it, and VMA takes the driver's own, as above.)
	functions.vkAllocateMemory = WaitLog::Allocate(VULKAN_HPP_DEFAULT_DISPATCHER.vkAllocateMemory, physical_device_memory_properties);
	functions.vkFreeMemory     = WaitLog::Free(VULKAN_HPP_DEFAULT_DISPATCHER.vkFreeMemory);

	VmaAllocatorCreateInfo info {};
	info.instance         = instance;
	info.physicalDevice   = physical_device;
	info.device           = device;
	info.pVulkanFunctions = &functions;
	info.vulkanApiVersion = VULKAN_TARGET_API_VERSION;
	info.flags = VMA_ALLOCATOR_CREATE_BUFFER_DEVICE_ADDRESS_BIT;
	if (memory_budget_ext_enabled) {
		info.flags |= VMA_ALLOCATOR_CREATE_EXT_MEMORY_BUDGET_BIT;
	}
	// VMA's blocks: 64 MiB on a GPU with less than 13 GiB of video memory (KYTY_SIMULATE_VRAM_MB counts), VMA's 256 MiB
	// on bigger ones. Such a GPU runs past its budget and the driver keeps part of the game's memory in system memory: 1-1
	// tours with 8 GB, each order once: walk 70.0 vs 67.4 and 72.2 vs 69.6 fps, spin 68.3 vs 65.9 and 71.4 vs 69.1, the
	// route's later two thirds 2-6% faster in both (the free space inside the blocks no smaller, 787 vs 545 MiB at the
	// end: it is where the driver puts the smaller blocks). KYTY_VMA_BLOCK_MB=<n>: n MiB.
	{
		uint64_t video = 0;
		for (uint32_t heap = 0; heap < physical_device_memory_properties.memoryHeapCount; heap++)
			if (physical_device_memory_properties.memoryHeaps[heap].flags & vk::MemoryHeapFlagBits::eDeviceLocal)
				video = std::max<uint64_t>(video, physical_device_memory_properties.memoryHeaps[heap].size);
		if (const char* simulate = std::getenv("KYTY_SIMULATE_VRAM_MB"); simulate != nullptr && *simulate != '\0')
			video = std::min<uint64_t>(video, std::strtoull(simulate, nullptr, 10) << 20u);
		const char* text = std::getenv("KYTY_VMA_BLOCK_MB");
		if (text != nullptr && std::strtoull(text, nullptr, 10) > 0) {
			info.preferredLargeHeapBlockSize = std::strtoull(text, nullptr, 10) << 20u;
		} else if (video != 0 && video < (uint64_t {13} << 30u)) {
			info.preferredLargeHeapBlockSize = uint64_t {64} << 20u;
		}
		if (info.preferredLargeHeapBlockSize != 0) g_block = info.preferredLargeHeapBlockSize;
	}

	// (KYTY_SPARE_BLOCK: the call above, or the one that hands over a block kept ready.)
	if (const auto ready = SpareBlock::Start({functions.vkAllocateMemory != nullptr ? functions.vkAllocateMemory : VULKAN_HPP_DEFAULT_DISPATCHER.vkAllocateMemory,
	                                                functions.vkFreeMemory != nullptr ? functions.vkFreeMemory : VULKAN_HPP_DEFAULT_DISPATCHER.vkFreeMemory, device},
	                                               physical_device_memory_properties,
	                                               g_block, LiveSwitch::AtStart("small_blocks") != 0 && g_block > SmallBlock ? SmallBlock : 0, RereadBudget);
	    ready != nullptr) {
		functions.vkAllocateMemory = ready;
		functions.vkFreeMemory     = SpareBlock::FreeCall();
	}

	const auto result = static_cast<vk::Result>(vmaCreateAllocator(&info, &allocator));
	if (result != vk::Result::eSuccess) {
		LOGF("vmaCreateAllocator failed: %s\n", vk::to_string(result).c_str());
		return false;
	}
	// KYTY_SIMULATE_VRAM_MB=<n>: a GPU with n MiB of video memory, for tests on a bigger one. Unlike an allocator limit
	// (what VMA puts in system memory types the driver still places in video memory while there is room), the rest of
	// the largest device-local heap is taken here at the highest priority and kept, so the driver and OS move the game's
	// memory to system memory as on such a GPU. Budget and usage (GetTotalMemoryBudget, GetDeviceMemoryUsage) leave it
	// out.
	if (const char* simulate = std::getenv("KYTY_SIMULATE_VRAM_MB"); simulate != nullptr) {
		const uint64_t simulated = std::strtoull(simulate, nullptr, 10) << 20u;
		uint32_t       heap      = 0;
		for (uint32_t i = 1; i < physical_device_memory_properties.memoryHeapCount; i++) {
			if (physical_device_memory_properties.memoryHeaps[i].size > physical_device_memory_properties.memoryHeaps[heap].size &&
			    (physical_device_memory_properties.memoryHeaps[i].flags & vk::MemoryHeapFlagBits::eDeviceLocal))
				heap = i;
		}
		uint32_t type = UINT32_MAX;
		for (uint32_t i = 0; i < physical_device_memory_properties.memoryTypeCount && type == UINT32_MAX; i++) {
			const auto& candidate = physical_device_memory_properties.memoryTypes[i];
			if (candidate.heapIndex == heap && candidate.propertyFlags == vk::MemoryPropertyFlagBits::eDeviceLocal) type = i;
		}
		const uint64_t size = physical_device_memory_properties.memoryHeaps[heap].size;
		for (uint64_t left = simulated > 0 && simulated < size ? size - simulated : 0; left > 0 && type != UINT32_MAX;) {
			const uint64_t                    chunk = std::min<uint64_t>(left, uint64_t {1} << 30u);
			vk::MemoryPriorityAllocateInfoEXT priority {};
			priority.priority = 1.0f;
			vk::MemoryAllocateInfo info {};
			info.pNext           = memory_priority_enabled ? &priority : nullptr;
			info.allocationSize  = chunk;
			info.memoryTypeIndex = type;
			vk::DeviceMemory memory = nullptr;
			if (device.allocateMemory(&info, nullptr, &memory) != vk::Result::eSuccess) break;
			simulation_ballast.push_back(memory);
			simulation_ballast_bytes += chunk;
			left -= chunk;
		}
		std::printf("Simulated video memory: %" PRIu64 " MiB of heap %u (%" PRIu64 " MiB) taken, priorities %s\n",
		            simulation_ballast_bytes >> 20u, heap, size >> 20u, memory_priority_enabled ? "on" : "off");
	}
	{
		vk::PhysicalDeviceIDProperties id {};
		vk::PhysicalDeviceProperties2  device_properties {};
		device_properties.pNext = &id;
		physical_device.getProperties2(&device_properties);
		if (id.deviceLUIDValid) (void)LocalPlatform::OpenVideoMemoryAdapter(id.deviceLUID.data());
	}
	// Frame generation's and super resolution's own allocations (FSR's about 1.3 GiB at 2560x1440: interpolation, optical
	// flow, its swapchain; DLSS-G's alike; outside this allocator but in its budget) leave the game that much less, so a
	// budget short of 12 GiB after them counts as small (a 16 GB card whose budget other programs had cut to 12.2 GiB ran
	// out with FSR; issue #215: a 16 GB RTX 5080 with DLSS-G and DLSS ran out with the texture pools kept).
	const uint64_t reserved = Libs::Graphics::FrameGen::VideoMemoryReserve();
	small_video_memory      = GetTotalMemoryBudget() < (uint64_t {12} << 30u) + reserved;
	uint64_t video_memory   = 0; // (the largest device-local heap, less a simulation's ballast)
	for (uint32_t i = 0; i < physical_device_memory_properties.memoryHeapCount; i++)
		if (physical_device_memory_properties.memoryHeaps[i].flags & vk::MemoryHeapFlagBits::eDeviceLocal)
			video_memory = std::max<uint64_t>(video_memory, physical_device_memory_properties.memoryHeaps[i].size);
	reduce_texture_levels = video_memory - std::min(video_memory, simulation_ballast_bytes) <= (uint64_t {12} << 30u);
	if (reserved != 0) {
		std::printf("Video memory: %" PRIu64 " MiB of budget, %" PRIu64 " MiB of it left to frame generation and super "
		            "resolution: %s\n",
		            GetTotalMemoryBudget() >> 20u, reserved >> 20u,
		            small_video_memory ? "the game's use sized as on a card short of video memory (texture pools retire)"
		                               : "room enough for the game's");
	}
	// The game buffers' pool (graphicContext.h): VMA's device-local type for them, VMA's block sizes (dedicated memory
	// for big ones, as in the default pools).
	if (const char* defrag = std::getenv("KYTY_BUFFER_DEFRAG");
	    defrag == nullptr ? small_video_memory : std::strcmp(defrag, "0") != 0) {
		VkBufferCreateInfo buffer {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
		buffer.size  = uint64_t {64} << 10u;
		buffer.usage = static_cast<VkBufferUsageFlags>(AllFlags | vk::BufferUsageFlagBits::eShaderDeviceAddress);
		VmaAllocationCreateInfo allocation {};
		allocation.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
		uint32_t type    = 0;
		VmaPoolCreateInfo pool {};
		if (vmaFindMemoryTypeIndexForBufferInfo(allocator, &buffer, &allocation, &type) == VK_SUCCESS) {
			pool.memoryTypeIndex = type;
			if (vmaCreatePool(allocator, &pool, &game_buffer_pool) != VK_SUCCESS) game_buffer_pool = nullptr;
		}
		std::printf("Game buffers: %s\n", game_buffer_pool != nullptr ? "own pool, compacted (KYTY_BUFFER_DEFRAG=0 turns it off)"
		                                                               : "pool failed, default pools");
	}
	if (LiveSwitch::AtStart("small_blocks") != 0 && g_block > SmallBlock && !small_video_memory && game_buffer_pool == nullptr) MakeSmallPool();
	LogVideoMemory("start");
	g_report_allocator          = allocator;
	g_report_context            = this;
	LiveCounters::g_vma_report = WriteVmaReport;
	g_image_pool_limit         = std::min<uint64_t>(1024ull << 20, GetTotalMemoryBudget() / 16);
	return true;
}

static void DestroyImagePool(VmaAllocator allocator);
static uint64_t DeadImageBytes(); // (the image pool's: LogBlocks)

// KYTY_SMALL_BLOCKS (small_blocks, 1 with the weave, 0 without; read at the start): the small things of video memory in blocks of 64 MiB
// of their own, on cards whose blocks are 256 MiB.
//
// Why. The driver gets a block back only when nothing lies in it. While a level loads, its buffers and textures are made between those of
// the level before, which go some 20 s later: then every block holds a few that stay. In 27 minutes through five worlds on a 16 GB card
// no block of the first minute ever goes back, one of them for the sake of 0.3 MiB; at the end 4.5 GB of the 14.2 in use are room
// between things. All that watches the video memory in use goes by whole blocks: past the caches' critical level the
// large areas get no memory of their own any more (KYTY_BUFFER_PIECES), so that each time one grows it is made anew, which takes more
// blocks and keeps the card there.
// - What goes in: things of 16 MiB and less, some 99 in 100: the game's buffers, the tiler's scratch buffers, and images that shaders
//   only sample. A block of 64 MiB is empty sooner, and what is larger no longer has them between itself and the next: it fits again
//   where another large one was. What the GPU draws into stays where it was: few come and go.
// - Of the buffers those of 2 MiB and less alone. A texture there is of 5.4 MiB at most but for one in a hundred, and so is the room one
//   leaves: a buffer of 13 MiB fits into 14 of 104 blocks that have 2.4 GB of room between them, and a block is fetched for it.
//   KYTY_SMALL_BLOCKS=2: up to 16 MiB, as the textures.
// - Not where blocks are 64 MiB already (a card under 13 GiB), nor where the game's buffers have a pool of their own (on a card short of video
//   memory, or with KYTY_BUFFER_DEFRAG=1): that one marks them its own way.
// - A block of 64 MiB is fetched from AMD's Windows driver in 2.3 ms, one of 256 in 6.0. How many there are costs a submission nothing
//   there (16 to 128 of them).
// VMA doesn't look whether a thing may lie in the memory type of a pool it is named. The specification does: the types are the same for
// all buffers of the same usages, a buffer of fewer usages has at least these; and the same for all colour images of optimal tiling,
// whatever their format, size and other usages, but for a few flags (IsSmallImage). So the pool is made if one of each kind has the same.
void GraphicContext::MakeSmallPool() {
	VkBufferCreateInfo buffer {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
	buffer.size  = uint64_t {64} << 10u;
	buffer.usage = static_cast<VkBufferUsageFlags>(AllFlags | vk::BufferUsageFlagBits::eShaderDeviceAddress);
	VkImageCreateInfo image {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
	image.imageType   = VK_IMAGE_TYPE_2D;
	image.format      = VK_FORMAT_R8G8B8A8_UNORM;
	image.extent      = {256, 256, 1};
	image.mipLevels   = 1;
	image.arrayLayers = 1;
	image.samples     = VK_SAMPLE_COUNT_1_BIT;
	image.tiling      = VK_IMAGE_TILING_OPTIMAL;
	image.usage       = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
	VmaAllocationCreateInfo allocation {};
	allocation.requiredFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
	allocation.usage         = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
	uint32_t          of_buffers = UINT32_MAX, of_images = UINT32_MAX;
	VmaPoolCreateInfo pool {};
	pool.blockSize = SmallBlock;
	if (vmaFindMemoryTypeIndexForBufferInfo(allocator, &buffer, &allocation, &of_buffers) == VK_SUCCESS &&
	    vmaFindMemoryTypeIndexForImageInfo(allocator, &image, &allocation, &of_images) == VK_SUCCESS && of_buffers == of_images) {
		pool.memoryTypeIndex = of_buffers;
		if (vmaCreatePool(allocator, &pool, &small_pool) != VK_SUCCESS) small_pool = nullptr;
	}
	if (small_pool != nullptr) small_pool_type = of_buffers, SpareBlock::SmallPoolThere();
	if (LiveSwitch::AtStart("small_blocks") == 2) small_buffer = SmallThing;
	std::printf("Small blocks: %s (KYTY_SMALL_BLOCKS=0 turns them off)\n",
	            small_pool == nullptr        ? "no pool: this driver wants buffers and textures in different memory, or gave none"
	            : small_buffer == SmallThing ? "things of video memory of 16 MiB and less in blocks of 64 MiB"
	                                         : "textures of 16 MiB and less, buffers of 2, in blocks of 64 MiB");
}

void GraphicContext::AskSmallPool(VmaAllocationCreateInfo& info, uint64_t bytes) const {
	if (small_pool == nullptr || bytes > SmallThing) return;
	info.pool = small_pool;
	// (A pool with a block size of its own takes a new block past the system's budget too, where the others go elsewhere: so near it only
	// the room it has.)
	VmaBudget budgets[VK_MAX_MEMORY_HEAPS] {};
	vmaGetHeapBudgets(allocator, budgets);
	const auto& heap = budgets[physical_device_memory_properties.memoryTypes[small_pool_type].heapIndex];
	if (heap.usage + SmallBlock > heap.budget) info.flags |= VMA_ALLOCATION_CREATE_NEVER_ALLOCATE_BIT;
}

void GraphicContext::AskGamePool(VmaAllocationCreateInfo& info, uint64_t bytes, uint64_t address) const {
	info.pool      = game_buffer_pool;
	info.pUserData = BufferMark(address); // (SparseBlocks; in a pool of their own Register writes over it)
	if (game_buffer_pool == nullptr && bytes <= small_buffer) AskSmallPool(info, bytes);
}

VkResult GraphicContext::CreateSmallBuffer(const VkBufferCreateInfo& create, VmaAllocationCreateInfo& info, VkBuffer& buffer, VmaAllocation& memory) const {
	if (create.size <= small_buffer) AskSmallPool(info, create.size);
	const auto result = vmaCreateBuffer(allocator, &create, &info, &buffer, &memory, nullptr);
	return result != VK_SUCCESS && LeaveSmallPool(info) ? vmaCreateBuffer(allocator, &create, &info, &buffer, &memory, nullptr) : result;
}

bool GraphicContext::LeaveSmallPool(VmaAllocationCreateInfo& info) const {
	if (small_pool == nullptr || info.pool != small_pool) return false;
	info.pool = nullptr;
	info.flags &= ~static_cast<VmaAllocationCreateFlags>(VMA_ALLOCATION_CREATE_NEVER_ALLOCATE_BIT);
	return true;
}

// KYTY_HOLES_FIRST (holes_first, 1 with the weave, 0 without; `set` live; only beside the pool above): a hole is room.
//
// What is asked whether the card has room for it (a memory for one of the game's large areas, KYTY_BUFFER_PIECES; a hidden texture,
// KYTY_HIDDEN_AHEAD) would else be held against the video memory in use, by whole blocks, and as if it took a new one. But the blocks have
// room between things, 2 to 4 GB of it on a 16 GB card after some worlds, and what goes there takes nothing of the card. An area refused is
// made anew at each growth instead, in memory of its own, which can keep a card that has passed the line past it for good.
// So the allocator is asked first, for a place in a block it has: no block is fetched under its lock. No place: the card's figure decides.
// And up to that line, whatever else waits: what is drawn needs some of that room, or fetches blocks in its stead (HiddenAhead::RoomKept).
// 2: hidden scenery by the card's figure alone, and the holes filled to the brim.
bool GraphicContext::HolesFirst() const {
	static const auto& on = LiveSwitch::FindBase("holes_first");
	return small_pool != nullptr && on.load(std::memory_order_relaxed) != 0;
}

bool GraphicContext::HolesAlways() const {
	static const auto& on = LiveSwitch::FindBase("holes_first");
	return small_pool != nullptr && on.load(std::memory_order_relaxed) == 1 && CanReportMemoryUsage(); // (no figure: no line to come near)
}

bool GraphicContext::InSmallBlocks(VmaAllocation allocation) const {
	return small_pool != nullptr && allocation != nullptr && allocation->GetParentPool() == small_pool;
}

uint64_t GraphicContext::SmallRoom() const {
	if (small_pool == nullptr) return 0;
	VmaStatistics statistics {};
	vmaGetPoolStatistics(allocator, small_pool, &statistics);
	return statistics.blockBytes - std::min(statistics.blockBytes, statistics.allocationBytes);
}

// KYTY_LARGE_HOLES (large_holes, 1 with the weave, 0 without; `set` live; only beside the pool above): near the line where the caches clear a small
// texture takes room between the large things before a block is fetched for it.
//
// Why. The two kinds of blocks don't share their room. Large things come and go, a game's area of 120 MiB for one of 100, and leave holes: 0.7 to
// 0.8 GB of them in some twenty blocks late in a session on a 16 GB card. There a player walked into a yard that asked for 0.8 GB of new textures
// within 12 seconds. The small blocks had 0.5 GB of room, ten more were fetched, and the card stood past the line, where little is made ahead any more.
// - From 512 MiB under the line on only: farther away a large thing is to find its hole whole (KYTY_SMALL_BLOCKS).
// - 256 MiB of such room stay for the large things, and none goes into a block that is empty: it can go back, and one texture would hold all of it.
//   The fullest block with a hole for it is taken.
// - Textures alone: a buffer the card wrote can stay for good (KYTY_EMPTY_BLOCKS), and nothing empties a large block.
// - A dead one there isn't kept for reuse: it would hold what the next large thing needs.
// - Hidden scenery makes nothing there, and the room there counts for nothing it leaves for what is drawn (HiddenAhead::RoomKept): it would take the
//   small blocks' room for it, and what is drawn next would go among the large things. (The allocator fed with a recorded hour ten times over: past the
//   line 12 % of the time so, never without it.)
void GraphicContext::NoteLine(uint64_t line) const {
	static const auto& on = LiveSwitch::FindBase("large_holes");
	large_holes_above.store(small_pool != nullptr && on.load(std::memory_order_relaxed) != 0 && CanReportMemoryUsage() ? line - std::min(line, LargeHolesNear) : UINT64_MAX,
	                        std::memory_order_relaxed);
}

static void SortNow(VmaBlockVector& blocks);

// The room in the larger blocks but for an empty one, the fullest first from here on. 0 while somebody else has them: the driver's next one may be on its way.
static uint64_t LargeRoom(VmaBlockVector& blocks) {
	if (!blocks.GetMutex().TryLockWrite()) return 0;
	SortNow(blocks);
	uint64_t room = 0;
	for (size_t i = 0; i < blocks.GetBlockCount(); ++i)
		if (const auto& data = *blocks.GetBlock(i)->m_pMetadata; !data.IsEmpty()) room += data.GetSumFreeSize();
	blocks.GetMutex().UnlockWrite();
	return room;
}

static bool AloneInBlock(VmaBlockVector& blocks, VmaAllocation memory) {
	const VmaMutexLockRead lock(blocks.GetMutex(), true);
	return memory->GetBlock()->m_pMetadata->GetAllocationCount() == 1;
}

// An image of the kind the small blocks take, in a hole of theirs, else in one between the large things. False: there is none, and no block was fetched.
static bool CreateInHole(const GraphicContext& graphics, const vk::ImageCreateInfo& image_info, uint64_t bytes, VulkanImage& image) {
	for (const bool large: {false, true}) {
		if (large && LargeRoom(*graphics.allocator->m_pBlockVectors[graphics.small_pool_type]) < GraphicContext::LargeHolesLeft + bytes) return false;
		VmaAllocationCreateInfo info {}; // (one of its own: what is asked for after this may be system memory)
		graphics.AskHole(info, bytes);
		if (large) info.pool = nullptr, info.flags |= VMA_ALLOCATION_CREATE_STRATEGY_MIN_MEMORY_BIT;
		VkImage       native = VK_NULL_HANDLE;
		VmaAllocation memory = nullptr;
		if (vmaCreateImage(graphics.allocator, static_cast<const vk::ImageCreateInfo::NativeType*>(image_info), &info, &native, &memory, nullptr) != VK_SUCCESS) continue;
		if (large && AloneInBlock(*graphics.allocator->m_pBlockVectors[graphics.small_pool_type], memory)) { // (an empty one after all)
			VULKAN_HPP_DEFAULT_DISPATCHER.vkDestroyImage(static_cast<VkDevice>(graphics.device), native, nullptr);
			ReclaimMemory(graphics, memory);
			return false;
		}
		image.image = native, image.allocation = memory, image.apart = large;
		if (large) LiveCounters::Add(LiveCounters::LargeHoleTextures), LiveCounters::Add(LiveCounters::LargeHoleBytes, memory->GetSize());
		return true;
	}
	return false;
}

void GraphicContext::AskHole(VmaAllocationCreateInfo& info, uint64_t bytes) const {
	info.pool           = bytes <= SmallThing ? small_pool : nullptr;
	info.memoryTypeBits = 1u << small_pool_type; // (not the video memory the processor sees, which is for other things)
	info.requiredFlags |= VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
	info.flags |= VMA_ALLOCATION_CREATE_NEVER_ALLOCATE_BIT;
	// (Every 30 of its operations the allocator has the driver tell it the budget, with its lock held: here, before, without it.)
	VmaBudget budgets[VK_MAX_MEMORY_HEAPS] {};
	vmaGetHeapBudgets(allocator, budgets);
}

// Whether an image may lie in the small things' pool: a colour image of the game's that shaders only sample, without what may ask for other
// memory. (Not the emulator's own, the presented frame's copies: they stay as long as the window does, and nothing moves them out of a block
// that is to be emptied.)
static bool IsSmallImage(const vk::ImageCreateInfo& info, bool guest_texture) {
	constexpr auto apart = vk::ImageCreateFlagBits::eSparseBinding | vk::ImageCreateFlagBits::eSparseResidency |
	                       vk::ImageCreateFlagBits::eSparseAliased | vk::ImageCreateFlagBits::eProtected |
	                       vk::ImageCreateFlagBits::eSplitInstanceBindRegions;
	return guest_texture && info.pNext == nullptr && info.tiling == vk::ImageTiling::eOptimal && !(info.flags & apart) &&
	       GraphicContext::IsTextureUsage(info.usage) && !vk::hasDepthComponent(info.format) && !vk::hasStencilComponent(info.format);
}

// About what an image takes: its levels' texel blocks.
static uint64_t ImageBytes(const vk::ImageCreateInfo& info) {
	const auto block  = vk::blockExtent(info.format);
	uint64_t   blocks = 0;
	for (uint32_t level = 0; level < info.mipLevels; ++level) {
		const uint64_t width = std::max(info.extent.width >> level, 1u), height = std::max(info.extent.height >> level, 1u),
		               depth = std::max(info.extent.depth >> level, 1u);
		blocks += ((width + block[0] - 1u) / block[0]) * ((height + block[1] - 1u) / block[1]) * ((depth + block[2] - 1u) / block[2]);
	}
	return blocks * vk::blockSize(info.format) * info.arrayLayers * static_cast<uint32_t>(info.samples);
}

// (KYTY_HIDDEN_AHEAD's; only empty ones, as the game buffers' pool.)
void GraphicContext::DestroyAheadPools() {
	FreeAheadImages();
	for (auto* pool: {&ahead_buffer_pool, &ahead_image_pool}) {
		if (*pool == nullptr) continue;
		VmaStatistics statistics {};
		vmaGetPoolStatistics(allocator, *pool, &statistics);
		if (statistics.allocationCount == 0) vmaDestroyPool(allocator, *pool);
		*pool = nullptr;
	}
}

void GraphicContext::DestroyAllocator() {
	if (allocator == nullptr) {
		return;
	}
	SpareBlock::Stop(); // (its thread reads the budget through what goes next)
	LiveCounters::g_vma_report = nullptr;
	g_report_allocator         = nullptr;
	g_report_context           = nullptr;
	FlushBufferReclaimer();
	DestroyImagePool(allocator);
	if (game_buffer_pool != nullptr) {
		// (Only empty: a buffer still alive frees its memory into it later.)
		VmaStatistics statistics {};
		vmaGetPoolStatistics(allocator, game_buffer_pool, &statistics);
		if (statistics.allocationCount == 0) vmaDestroyPool(allocator, game_buffer_pool);
		game_buffer_pool = nullptr;
	}
	if (small_pool != nullptr) {
		VmaStatistics statistics {}; // (as the game buffers' pool)
		vmaGetPoolStatistics(allocator, small_pool, &statistics);
		if (statistics.allocationCount == 0) vmaDestroyPool(allocator, small_pool);
		small_pool = nullptr;
	}
	DestroyAheadPools();
	vmaDestroyAllocator(allocator);
	allocator = nullptr;
	for (const auto memory: simulation_ballast) device.freeMemory(memory);
	simulation_ballast.clear();
	simulation_ballast_bytes = 0;
}

void GraphicContext::LogMemoryBudget() const {
	if (allocator == nullptr || physical_device == nullptr) {
		return;
	}

	const auto& properties = GetPhysicalDeviceMemoryProperties();
	VmaBudget   budgets[VK_MAX_MEMORY_HEAPS] {};
	vmaGetHeapBudgets(allocator, budgets);
	for (uint32_t i = 0; i < properties.memoryHeapCount; i++) {
		LOGF("VMA heap %u: usage=%" PRIu64 ", budget=%" PRIu64 ", allocation=%" PRIu64
		     ", blocks=%" PRIu64 "\n",
		     i, static_cast<uint64_t>(budgets[i].usage), static_cast<uint64_t>(budgets[i].budget),
		     static_cast<uint64_t>(budgets[i].statistics.allocationBytes),
		     static_cast<uint64_t>(budgets[i].statistics.blockBytes));
	}
}

void GraphicContext::RefreshMemoryBudget() {
	static std::atomic<uint32_t> frame {0};
	if (allocator != nullptr) vmaSetCurrentFrameIndex(allocator, frame.fetch_add(1, std::memory_order_relaxed) + 1);
}

bool GraphicContext::QueryLocalVideoMemory(uint64_t* usage, uint64_t* budget) const {
	if (!LocalPlatform::QueryVideoMemory(usage, budget)) return false;
	*usage -= std::min(*usage, simulation_ballast_bytes);
	*budget -= std::min(*budget, simulation_ballast_bytes);
	return true;
}

uint64_t GraphicContext::DriverVideoMemory() const {
	uint64_t video = 0, budget = 0, own = 0;
	if (allocator == nullptr || !QueryLocalVideoMemory(&video, &budget)) return 0;
	VmaBudget budgets[VK_MAX_MEMORY_HEAPS] {};
	vmaGetHeapBudgets(allocator, budgets);
	for (uint32_t heap = 0; heap < physical_device_memory_properties.memoryHeapCount; heap++)
		if (physical_device_memory_properties.memoryHeaps[heap].flags & vk::MemoryHeapFlagBits::eDeviceLocal)
			own += budgets[heap].statistics.blockBytes;
	own += SpareBlock::Held();
	return video - std::min(video, own);
}

void GraphicContext::LogVideoMemory(const char* label) const {
	uint64_t video = 0, budget = 0, shared = 0;
	if (allocator == nullptr || !QueryLocalVideoMemory(&video, &budget) || !LocalPlatform::QuerySharedGpuMemory(&shared)) return;
	// VMA's memory by kind of memory type: device-local (video memory), the driver's system memory type without
	// flags (NVIDIA places it in video memory while there is room), host-visible.
	VmaTotalStatistics statistics {};
	vmaCalculateStatistics(allocator, &statistics);
	uint64_t local = 0, plain = 0, host = 0;
	const auto& properties = GetPhysicalDeviceMemoryProperties();
	for (uint32_t type = 0; type < properties.memoryTypeCount; type++) {
		const auto flags = properties.memoryTypes[type].propertyFlags;
		const auto bytes = statistics.memoryType[type].statistics.blockBytes;
		if (flags & vk::MemoryPropertyFlagBits::eDeviceLocal) local += bytes;
		else if (flags & vk::MemoryPropertyFlagBits::eHostVisible) host += bytes;
		else plain += bytes;
	}
	// What of the plain type the GPU's system memory does not hold is in video memory; the rest of the video memory in
	// use is the driver's own (pipelines, shader local memory, descriptors).
	const uint64_t plain_in_system = std::min(plain, shared - std::min(shared, host));
	const uint64_t plain_in_video  = plain - plain_in_system;
	const uint64_t driver          = video - std::min(video, local + plain_in_video + SpareBlock::Held());
	std::printf("Video memory (%s): %" PRIu64 " MiB in use of %" PRIu64 " MiB (VMA device-local %" PRIu64 " MiB, plain type %" PRIu64
	            " MiB in video memory, driver %" PRIu64 " MiB); GPU system memory %" PRIu64 " MiB (plain type %" PRIu64
	            " MiB, host-visible %" PRIu64 " MiB)\n",
	            label, video >> 20u, budget >> 20u, local >> 20u, plain_in_video >> 20u, driver >> 20u, shared >> 20u,
	            plain_in_system >> 20u, host >> 20u);
	std::fflush(stdout);
}

// (A function, not a lambda: one more would renumber this file's others, and the compiler's profile knows them by number.)
static bool MovedMuch(uint64_t now, uint64_t told) {
	return (now > told ? now - told : told - now) >= (uint64_t {256} << 20u);
}

void GraphicContext::LogBlocks(uint64_t flip, uint64_t line) const {
	if (allocator == nullptr) return;
	VmaBudget budgets[VK_MAX_MEMORY_HEAPS] {};
	vmaGetHeapBudgets(allocator, budgets);
	VmaStatistics video {}, pool {};
	for (uint32_t heap = 0; heap < physical_device_memory_properties.memoryHeapCount; heap++) {
		if (!(physical_device_memory_properties.memoryHeaps[heap].flags & vk::MemoryHeapFlagBits::eDeviceLocal)) continue;
		video.blockCount += budgets[heap].statistics.blockCount;
		video.blockBytes += budgets[heap].statistics.blockBytes;
		video.allocationBytes += budgets[heap].statistics.allocationBytes;
	}
	const uint64_t room = video.blockBytes - std::min(video.blockBytes, video.allocationBytes);
	// (The GPU thread's.)
	static uint64_t told_blocks = 0, told_room = 0, lines = 0;
	static auto     told_at = std::chrono::steady_clock::time_point {};
	const auto      now     = std::chrono::steady_clock::now();
	if (!MovedMuch(video.blockBytes, told_blocks) && !MovedMuch(room, told_room) && now - told_at < std::chrono::minutes(5)) return;
	if (lines++ >= 1000) return;
	if (lines == 1000) std::printf("Video memory blocks: no more lines like the next\n");
	told_blocks = video.blockBytes, told_room = room, told_at = now;
	if (small_pool != nullptr) vmaGetPoolStatistics(allocator, small_pool, &pool);
	std::printf("Video memory blocks (flip %" PRIu64 "): %u from the driver, %" PRIu64 " MiB, %" PRIu64 " MiB of it room between things; %u of them the small things', %" PRIu64
	            " MiB, room %" PRIu64 "; %" PRIu64 " MiB of dead images kept for reuse; in use %" PRIu64 " MiB, the caches clear from %" PRIu64 "\n",
	            flip, video.blockCount, static_cast<uint64_t>(video.blockBytes) >> 20u, room >> 20u, pool.blockCount, static_cast<uint64_t>(pool.blockBytes) >> 20u,
	            static_cast<uint64_t>(pool.blockBytes - pool.allocationBytes) >> 20u, DeadImageBytes() >> 20u, GetDeviceMemoryUsage() >> 20u, line >> 20u);
	std::fflush(stdout);
}

uint64_t GraphicContext::GetDeviceMemoryUsage() const {
	if (!CanReportMemoryUsage() || allocator == nullptr) {
		return 0;
	}
	const uint64_t spare = SpareBlock::Held(); // (KYTY_SPARE_BLOCK; before the figures, else one let go between the two would be missing from it)
	VmaBudget budgets[VK_MAX_MEMORY_HEAPS] {};
	vmaGetHeapBudgets(allocator, budgets);
	const bool discrete =
	    physical_device_properties.deviceType == vk::PhysicalDeviceType::eDiscreteGpu;
	uint64_t usage = 0;
	for (uint32_t heap = 0; heap < physical_device_memory_properties.memoryHeapCount; heap++) {
		const bool device_local =
		    static_cast<bool>(physical_device_memory_properties.memoryHeaps[heap].flags &
		                      vk::MemoryHeapFlagBits::eDeviceLocal);
		if (!discrete || device_local) {
			usage += budgets[heap].usage;
		}
	}
	return usage - std::min(usage, simulation_ballast_bytes + spare);
}

uint64_t GraphicContext::VideoMemoryTaken(uint64_t bytes) noexcept {
	return bytes > g_block / 2 ? bytes : g_block; // (VmaAllocator_T::AllocateMemoryOfType; for heaps over 1 GiB)
}

uint64_t GraphicContext::GetVideoMemoryRoom() const {
	// (Without VK_EXT_memory_budget VMA counts only its own blocks against a guessed budget: no figure to go by.)
	if (allocator == nullptr || !CanReportMemoryUsage()) {
		return 0;
	}
	const uint64_t spare = SpareBlock::Held(); // (given back as soon as the room is needed)
	VmaBudget budgets[VK_MAX_MEMORY_HEAPS] {};
	vmaGetHeapBudgets(allocator, budgets);
	const auto& heaps = physical_device_memory_properties.memoryHeaps;
	uint32_t    video = UINT32_MAX;
	for (uint32_t heap = 0; heap < physical_device_memory_properties.memoryHeapCount; heap++) {
		const bool larger = video == UINT32_MAX || heaps[heap].size > heaps[video].size;
		if ((heaps[heap].flags & vk::MemoryHeapFlagBits::eDeviceLocal) && larger) video = heap;
	}
	if (video == UINT32_MAX) {
		return 0;
	}
	// (The driver's usage holds KYTY_SIMULATE_VRAM_MB's ballast: the room left is the same.)
	const auto& budget = budgets[video];
	const uint64_t used = budget.usage - std::min<uint64_t>(budget.usage, spare);
	return budget.budget > used ? budget.budget - used : 0;
}

uint64_t GraphicContext::GetTotalMemoryBudget() const {
	if (allocator == nullptr) {
		return 0;
	}
	const uint64_t spare = SpareBlock::Held(); // (KYTY_SPARE_BLOCK)
	VmaBudget budgets[VK_MAX_MEMORY_HEAPS] {};
	vmaGetHeapBudgets(allocator, budgets);
	const bool discrete =
	    physical_device_properties.deviceType == vk::PhysicalDeviceType::eDiscreteGpu;
	uint64_t budget = 0;
	uint64_t local  = 0;
	uint64_t usage  = 0;
	for (uint32_t heap = 0; heap < physical_device_memory_properties.memoryHeapCount; heap++) {
		const auto& properties = physical_device_memory_properties.memoryHeaps[heap];
		const bool  device_local =
		    static_cast<bool>(properties.flags & vk::MemoryHeapFlagBits::eDeviceLocal);
		if (device_local) {
			local += properties.size;
		}
		if (!discrete || device_local) {
			budget += CanReportMemoryUsage() ? budgets[heap].budget : properties.size;
			usage += CanReportMemoryUsage() ? budgets[heap].usage : 0;
		}
	}
	budget -= std::min(budget, simulation_ballast_bytes);
	usage -= std::min(usage, simulation_ballast_bytes + spare);
	local -= std::min(local, simulation_ballast_bytes);
	if (discrete) {
		return budget - std::min<uint64_t>(budget / 8, 1024ull * 1024 * 1024);
	}
	constexpr uint64_t system_reserve = 8ull * 1024 * 1024 * 1024;
	const auto         available      = budget > usage ? budget - usage : uint64_t {0};
	return std::max(local, available > system_reserve ? available - system_reserve : uint64_t {0});
}

// (videoMemory.h)
int64_t VideoMemoryOf(const GraphicContext& graphics, VmaAllocation allocation) {
	VmaAllocationInfo info {};
	vmaGetAllocationInfo(graphics.allocator, allocation, &info);
	const auto& memory = graphics.physical_device_memory_properties;
	return info.memoryType < memory.memoryTypeCount &&
	               (memory.memoryTypes[info.memoryType].propertyFlags & vk::MemoryPropertyFlagBits::eDeviceLocal)
	           ? static_cast<int64_t>(info.size)
	           : 0;
}

int64_t TallyImage(const GraphicContext& graphics, VmaAllocation allocation, int sign) {
	const int64_t video = VideoMemoryOf(graphics, allocation);
	OverlayTally::g_image_bytes.fetch_add(sign * video, std::memory_order_relaxed);
	if (video != 0) return video;
	VmaAllocationInfo info {};
	vmaGetAllocationInfo(graphics.allocator, allocation, &info);
	OverlayTally::g_images_outside.fetch_add(sign * static_cast<int64_t>(info.size), std::memory_order_relaxed);
	return 0;
}

// (Functions, not lambdas: one more would renumber this file's others, and tools/pgo's profile knows them by number.)
static uint64_t TallyNow(const std::atomic<int64_t>& bytes) {
	return static_cast<uint64_t>(std::max<int64_t>(bytes.load(std::memory_order_relaxed), 0));
}
static uint64_t Rest(uint64_t whole, uint64_t part) {
	return whole - std::min(whole, part);
}

VideoMemory ReadVideoMemory(const GraphicContext& graphics) {
	VideoMemory video;
	if (graphics.allocator == nullptr) return video;
	const uint64_t spare = SpareBlock::Held(); // (KYTY_SPARE_BLOCK: blocks kept ready, which the allocator doesn't know of; before the figures)
	VmaBudget budgets[VK_MAX_MEMORY_HEAPS] {};
	vmaGetHeapBudgets(graphics.allocator, budgets);
	const auto& memory = graphics.physical_device_memory_properties;
	uint64_t    blocks = 0, allocated = 0, outside = 0;
	for (uint32_t heap = 0; heap < memory.memoryHeapCount; ++heap) {
		if (!(memory.memoryHeaps[heap].flags & vk::MemoryHeapFlagBits::eDeviceLocal)) {
			outside += budgets[heap].statistics.blockBytes;
			continue;
		}
		video.used += budgets[heap].usage;
		video.budget += budgets[heap].budget;
		blocks += budgets[heap].statistics.blockBytes;
		allocated += budgets[heap].statistics.allocationBytes;
	}
	// (Windows' own figures where there are any: a Vulkan heap's hold NVIDIA's system memory type as well.)
	uint64_t used = 0, budget = 0;
	if (graphics.QueryLocalVideoMemory(&used, &budget)) video.used = used, video.budget = budget;
	video.textures = TallyNow(OverlayTally::g_image_bytes);
	video.buffers  = TallyNow(OverlayTally::g_buffer_bytes);
	video.other    = Rest(allocated, video.textures + video.buffers);
	blocks += spare;
	video.reserved = Rest(blocks, allocated);
	video.driver   = Rest(video.used, blocks);
	// The images made outside video memory. Where Windows says how much of the PC's memory the GPU uses, only what of that
	// the allocator's other memory there (staging, readbacks) doesn't explain: NVIDIA's driver places such images in video
	// memory while there is room. And what Windows moved out of video memory: more held there than it counts.
	const uint64_t images = TallyNow(OverlayTally::g_images_outside);
	uint64_t       shared = 0;
	video.in_ram          = LocalPlatform::QuerySharedGpuMemory(&shared)
	                            ? std::min(images, Rest(shared, Rest(outside, images))) + std::min(Rest(blocks, video.used), shared)
	                            : images;
	return video;
}

// Recycling of freed images (KYTY_IMAGE_POOL). The game aliases transient render
// targets in one heap, so the texture cache deletes and re-creates the same few
// images every frame. An image reaches DeleteImage only after the GPU is done
// with it; a new image always starts in eUndefined layout, so reusing the VkImage
// and its memory for identical creation parameters is equivalent to a fresh
// allocation.
extern "C" {
volatile std::atomic<uint32_t> kyty_local_image_pool_mode {1};
}
namespace {
struct PooledImage {
	std::array<uint32_t, 10> key {};
	VkImage                  image      = VK_NULL_HANDLE;
	VmaAllocation            allocation = nullptr;
	uint64_t                 bytes      = 0;
};
std::mutex               g_image_pool_mutex;
std::vector<PooledImage> g_image_pool;
uint64_t                 g_image_pool_bytes = 0;
std::atomic<uint64_t>    g_pairs_held {0}; // (HoldPairs)
std::atomic<uint32_t>    g_image_pool_trims {0};

// (What of the pool's limit is left to it. Read under its mutex or not: the holder changes it once a flip.)
uint64_t ImagePoolRoom() {
	return g_image_pool_limit - std::min(g_image_pool_limit, g_pairs_held.load(std::memory_order_relaxed));
}

std::array<uint32_t, 10> ImagePoolKey(const vk::ImageCreateInfo& info) {
	return {static_cast<uint32_t>(static_cast<VkImageCreateFlags>(info.flags)), static_cast<uint32_t>(info.imageType),
	        static_cast<uint32_t>(info.format), info.extent.width, info.extent.height, info.extent.depth,
	        info.mipLevels, info.arrayLayers,
	        static_cast<uint32_t>(info.samples) | (static_cast<uint32_t>(info.tiling) << 16u),
	        static_cast<uint32_t>(static_cast<VkImageUsageFlags>(info.usage))};
}
std::array<uint32_t, 10> ImagePoolKey(const VulkanImage& image) {
	vk::ImageCreateInfo info {};
	info.flags       = image.flags;
	info.imageType   = image.image_type;
	info.format      = image.format;
	info.extent      = image.extent;
	info.mipLevels   = image.mip_levels;
	info.arrayLayers = image.layers;
	info.samples     = static_cast<vk::SampleCountFlagBits>(image.samples);
	info.tiling      = vk::ImageTiling::eOptimal;
	info.usage       = image.usage;
	return ImagePoolKey(info);
}
} // namespace

static std::mutex g_ahead_pools_mutex; // (the hidden scenery helper's: held while an image may be freed into them, or something looked for there, and by who gives one back; before the one above)

static uint64_t DeadImageBytes() {
	const std::scoped_lock lock(g_image_pool_mutex);
	return g_image_pool_bytes;
}

static void DestroyImagePool(VmaAllocator allocator) {
	std::scoped_lock lock(g_image_pool_mutex);
	for (const auto& pooled: g_image_pool) {
		vmaDestroyImage(allocator, pooled.image, pooled.allocation);
	}
	g_image_pool.clear();
	g_image_pool_bytes = 0;
}

uint32_t GraphicContext::ImagePoolTrims() noexcept {
	return g_image_pool_trims.load(std::memory_order_relaxed);
}
uint64_t GraphicContext::ImagePoolLimit() noexcept {
	return g_image_pool_limit;
}
void GraphicContext::HoldPairs(uint64_t bytes) noexcept {
	g_pairs_held.store(bytes, std::memory_order_relaxed);
}

void GraphicContext::TrimImagePool() {
	g_image_pool_trims.fetch_add(1, std::memory_order_relaxed);
	if (allocator != nullptr) {
		const std::scoped_lock pools(g_ahead_pools_mutex);
		DestroyImagePool(allocator);
	}
	FreeAheadImages();
}

// Out of video memory: the first few times say so in the log, with the heaps' budgets.
void GraphicContext::ReportMemoryFallback(const char* what, uint64_t bytes) const {
	static std::atomic<uint32_t> reported {0};
	if (reported.fetch_add(1, std::memory_order_relaxed) >= 8) return;
	std::printf("Vulkan: video memory full, %s (%" PRIu64 " bytes)\n", what, bytes);
	VmaBudget budgets[VK_MAX_MEMORY_HEAPS] {};
	vmaGetHeapBudgets(allocator, budgets);
	for (uint32_t i = 0; i < GetPhysicalDeviceMemoryProperties().memoryHeapCount; i++) {
		std::printf("  heap %u: usage %" PRIu64 " MiB of budget %" PRIu64 " MiB\n", i, budgets[i].usage >> 20u,
		            budgets[i].budget >> 20u);
	}
	std::fflush(stdout);
}

// Issue #228: an RX 9070 with 5.4 GB of its 15.4 GB of video memory free refused a 108 MB buffer at a world load, the
// PC's RAM nearly full (2 GB of 24 GB left), and the emulator exited: which memory refused it was not known.
void GraphicContext::DescribeAllocationFailure(const char* what, uint64_t bytes) const {
	static std::atomic<uint32_t> described {0};
	if (described.fetch_add(1, std::memory_order_relaxed) >= 4) return;
	VmaTotalStatistics statistics {};
	vmaCalculateStatistics(allocator, &statistics);
	const auto commit = LocalPlatform::SystemCommit();
	std::printf("Vulkan: %s of %" PRIu64 " MiB not made: VMA holds %u memory objects (the GPU's limit %u); the PC has %" PRIu64
	            " MiB of RAM left and %" PRIu64 " MiB to commit of %" PRIu64 " MiB\n",
	            what, bytes >> 20u, statistics.total.statistics.blockCount, physical_device_properties.limits.maxMemoryAllocationCount,
	            LocalPlatform::AvailablePhysicalMemory() >> 20u, commit.available >> 20u, commit.limit >> 20u);
	// The driver asked directly for the same size (with a device address, as VMA asks), in the first memory type of each
	// kind: video memory, and system memory the CPU sees.
	const auto& memory = GetPhysicalDeviceMemoryProperties();
	for (const bool video: {true, false}) {
		for (uint32_t type = 0; type < memory.memoryTypeCount; type++) {
			const auto flags = memory.memoryTypes[type].propertyFlags;
			if (static_cast<bool>(flags & vk::MemoryPropertyFlagBits::eDeviceLocal) != video ||
			    (!video && !(flags & vk::MemoryPropertyFlagBits::eHostVisible)))
				continue;
			vk::MemoryAllocateFlagsInfo address {};
			address.flags = vk::MemoryAllocateFlagBits::eDeviceAddress;
			vk::MemoryAllocateInfo info {};
			info.pNext           = &address;
			info.allocationSize  = std::max<uint64_t>(bytes, uint64_t {64} << 10u);
			info.memoryTypeIndex = type;
			vk::DeviceMemory probe  = nullptr;
			const auto       result = device.allocateMemory(&info, nullptr, &probe);
			if (result == vk::Result::eSuccess) device.freeMemory(probe, nullptr);
			std::printf("  the driver for the same size in memory type %u (heap %u, %s): %s\n", type,
			            memory.memoryTypes[type].heapIndex, video ? "video memory" : "system memory", vk::to_string(result).c_str());
			break;
		}
	}
	std::fflush(stdout);
}

bool GraphicContext::RetryAllocation(const char* what, uint64_t bytes, const std::function<bool()>& create) {
	DescribeAllocationFailure(what, bytes);
	const auto start = std::chrono::steady_clock::now();
	for (int attempt = 0; attempt < 100; attempt++) {
		std::this_thread::sleep_for(std::chrono::milliseconds(100));
		TrimImagePool();
		if (create()) {
			const auto waited = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start);
			std::printf("Vulkan: %s of %" PRIu64 " MiB made after waiting %lld ms\n", what, bytes >> 20u,
			            static_cast<long long>(waited.count()));
			std::fflush(stdout);
			return true;
		}
	}
	std::printf("Vulkan: %s of %" PRIu64 " MiB still not made after 10 s\n", what, bytes >> 20u);
	std::fflush(stdout);
	return false;
}

// The textures made in the host-preferred type (CreateImage): the memory type VMA chose and its heap (a heap Vulkan lists as system
// memory: every sample over PCIe, unless the driver keeps the type in video memory, as NVIDIA's Windows driver does while there is
// room: the Video memory lines' plain type), printed at every further 256 MiB of them (the GPU thread's; not freed counts).
void GraphicContext::NoteHostPreferredTexture(VmaAllocation allocation, double host_at) {
	// (The GPU thread makes the textures, the present thread its frame image: both reach here.)
	static std::mutex mutex;
	std::scoped_lock  lock(mutex);
	static uint64_t   images = 0, bytes = 0, system_bytes = 0, next = 0;
	VmaAllocationInfo info {};
	vmaGetAllocationInfo(allocator, allocation, &info);
	const auto& memory = GetPhysicalDeviceMemoryProperties();
	const bool  system = info.memoryType < memory.memoryTypeCount &&
	                    !(memory.memoryHeaps[memory.memoryTypes[info.memoryType].heapIndex].flags & vk::MemoryHeapFlagBits::eDeviceLocal);
	images++;
	bytes += info.size;
	system_bytes += system ? info.size : 0;
	if (bytes < next) return;
	next = bytes + (uint64_t {256} << 20u);
	// (Each heap's usage against its budget, VK_EXT_memory_budget through VMA: where the no-flags images actually live.)
	VmaBudget budgets[VK_MAX_MEMORY_HEAPS] {};
	vmaGetHeapBudgets(allocator, budgets);
	std::string heaps;
	for (uint32_t heap = 0; heap < memory.memoryHeapCount; heap++) {
		char part[96];
		std::snprintf(part, sizeof(part), "%s heap %u (%s) %" PRIu64 " of %" PRIu64 " MiB", heap == 0 ? "" : ",", heap,
		              (memory.memoryHeaps[heap].flags & vk::MemoryHeapFlagBits::eDeviceLocal) ? "video" : "system",
		              static_cast<uint64_t>(budgets[heap].usage) >> 20u, static_cast<uint64_t>(budgets[heap].budget) >> 20u);
		heaps += part;
	}
	std::printf("Textures placed past the threshold (from %.2f of the budget, KYTY_TEXTURE_HOST_AT; mode %s): %" PRIu64 " made, %" PRIu64
	            " MiB, %" PRIu64 " MiB of them in a heap listed as system memory (memory type %u now; where the driver keeps them: the Video memory "
	            "lines' plain type); heaps:%s\n",
	            host_at, std::getenv("KYTY_TEXTURE_HOST_MODE") != nullptr ? std::getenv("KYTY_TEXTURE_HOST_MODE") : "host", images,
	            bytes >> 20u, system_bytes >> 20u, info.memoryType, heaps.c_str());
	std::fflush(stdout);
}

bool GraphicContext::CreateImage(const vk::ImageCreateInfo& image_info, VulkanImage& image, bool guest_texture) {
	KYTY_PROFILER_FUNCTION();
	EXIT_IF(allocator == nullptr || image.image != nullptr || image.allocation != nullptr);

	if (kyty_local_image_pool_mode.load(std::memory_order_relaxed) != 0 && image_info.pNext == nullptr &&
	    image_info.tiling == vk::ImageTiling::eOptimal &&
	    image_info.initialLayout == vk::ImageLayout::eUndefined) {
		const auto key = ImagePoolKey(image_info);
		std::scoped_lock lock(g_image_pool_mutex);
		for (auto it = g_image_pool.begin(); it != g_image_pool.end(); ++it) {
			if (it->key != key) {
				continue;
			}
			image.image      = it->image;
			image.allocation = it->allocation;
			g_image_pool_bytes -= it->bytes;
			g_image_pool.erase(it);
			TallyImage(*this, image.allocation, 1);
			image.format     = image_info.format;
			image.image_type = image_info.imageType;
			image.extent     = image_info.extent;
			image.layers     = image_info.arrayLayers;
			image.mip_levels = image_info.mipLevels;
			image.samples    = static_cast<uint32_t>(image_info.samples);
			image.usage      = image_info.usage;
			image.flags      = image_info.flags;
			image.state      = {.layout = image_info.initialLayout};
			image.subresource_states.clear();
			return true;
		}
	}

	VmaAllocationCreateInfo alloc_info {};
	alloc_info.requiredFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
	// On a GPU that cannot hold the game's working set (small_video_memory: Boletaria uses ~11 GB), an image only
	// sampled and copied (a block-compressed texture) goes to the driver's memory type without flags once half the
	// budget is in use: NVIDIA places it in video memory while there is room and in system memory after, so render
	// targets, depth, storage images and buffers, which the GPU reads and writes every frame, keep video memory (it
	// fails device-local allocations past its video memory: what came last went to system memory, 8 GB at 1-1:
	// 22 fps, textures yielding: ~45). It counts that type under the video memory heap: on 8 GB, half is reached
	// before the first texture.
	// KYTY_TEXTURE_HOST_AT=<fraction> (boot env, (0, 1], default 0.5: the half above): the budget use from which textures go to that
	// type (PR #284: on Linux, where that type is system memory, the 1-1 pixel-heavy table draws read such textures over PCIe).
	static const double host_at = [] {
		const char*  value    = std::getenv("KYTY_TEXTURE_HOST_AT");
		const double fraction = value != nullptr ? std::strtod(value, nullptr) : 0.0;
		const double used     = fraction > 0.0 && fraction <= 1.0 ? fraction : 0.5;
		// (The bench's engage line: read at the first image, early in the boot.)
		if (value != nullptr) std::printf("Textures: host-preferred from %.2f of the budget (KYTY_TEXTURE_HOST_AT=%s)\n", used, value);
		return used;
	}();
	// KYTY_TEXTURE_HOST_MODE (boot env; default: the above): pd = past the threshold a guest texture may go anywhere but prefers video
	// memory (requiredFlags 0, preferredFlags DEVICE_LOCAL, no AUTO_PREFER_HOST: VMA, given AUTO_PREFER_HOST and no host access, marks
	// DEVICE_LOCAL not preferred, vk_mem_alloc.h ~4347, so those textures asked for a type outside video memory up front, the driver never
	// choosing): system memory only when video memory fails; and the emulator's own images (the presenter's frame, frame generation's
	// inputs, the HUD source) always video memory, as render targets are.
	static const bool prefer_device = [] {
		const char* value = std::getenv("KYTY_TEXTURE_HOST_MODE");
		const bool  pd    = value != nullptr && std::strcmp(value, "pd") == 0;
		if (pd) std::printf("Textures: host mode pd (KYTY_TEXTURE_HOST_MODE=pd: guest textures prefer video memory past the threshold, "
		                    "the emulator's images always video memory)\n");
		return pd;
	}();
	const bool texture = IsTextureUsage(image_info.usage) && (!prefer_device || guest_texture);
	const bool host_preferred =
	    texture && small_video_memory &&
	    static_cast<double>(GetDeviceMemoryUsage()) >= static_cast<double>(GetTotalMemoryBudget()) * host_at;
	if (host_preferred) {
		alloc_info.requiredFlags = 0;
		if (prefer_device) alloc_info.preferredFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
		else alloc_info.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST;
	}
	if (small_pool != nullptr && IsSmallImage(image_info, guest_texture)) AskSmallPool(alloc_info, ImageBytes(image_info));
	const uint64_t above = alloc_info.pool != nullptr ? large_holes_above.load(std::memory_order_relaxed) : UINT64_MAX; // (KYTY_LARGE_HOLES)
	const bool     holes = above != UINT64_MAX && GetDeviceMemoryUsage() > above;
	vk::Result result = vk::Result::eSuccess;
	const auto create = [&] {
		vk::Image::CType native_image = VK_NULL_HANDLE;
		result                        = static_cast<vk::Result>(
		    vmaCreateImage(allocator, static_cast<const vk::ImageCreateInfo::NativeType*>(image_info),
		                   &alloc_info, &native_image, &image.allocation, nullptr));
		image.image = native_image;
		return result == vk::Result::eSuccess;
	};
	// Out of video memory: without the freed images kept for reuse, then in system memory (slower
	// to sample, but the game goes on).
	if (!(holes && CreateInHole(*this, image_info, ImageBytes(image_info), image)) && !create() && !(LeaveSmallPool(alloc_info) && create())) {
		TrimImagePool();
		if (!create()) {
			alloc_info.requiredFlags  = 0;
			alloc_info.preferredFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
			const bool created        = create();
			VmaAllocationInfo allocated {};
			if (created) vmaGetAllocationInfo(allocator, image.allocation, &allocated);
			if (created) {
				ReportMemoryFallback("an image is in system memory", allocated.size);
			} else {
				// (Which memory ran out: OUT_OF_HOST_MEMORY is the system's commit, OUT_OF_DEVICE_MEMORY the GPU's.)
				const auto what = "an image could not be created (" + vk::to_string(result) + ")";
				ReportMemoryFallback(what.c_str(), 0);
				// (No retry here: an image that may fail, a texture pool's view, is drawn without it instead.)
				vk::Image      probe = nullptr;
				vk::DeviceSize size  = 0;
				if (device.createImage(&image_info, nullptr, &probe) == vk::Result::eSuccess) {
					size = device.getImageMemoryRequirements(probe).size;
					device.destroyImage(probe, nullptr);
				}
				DescribeAllocationFailure("an image", size);
				return false;
			}
		}
	}

	OverlayTally::g_made_bytes.fetch_add(static_cast<uint64_t>(TallyImage(*this, image.allocation, 1)), std::memory_order_relaxed);
	if (host_preferred) NoteHostPreferredTexture(image.allocation, host_at);
	image.format     = image_info.format;
	image.image_type = image_info.imageType;
	image.extent     = image_info.extent;
	image.layers     = image_info.arrayLayers;
	image.mip_levels = image_info.mipLevels;
	image.samples    = static_cast<uint32_t>(image_info.samples);
	image.usage      = image_info.usage;
	image.flags      = image_info.flags;
	image.state      = {.layout = image_info.initialLayout};
	image.subresource_states.clear();

	return true;
}

// (KYTY_HIDDEN_AHEAD) What TagAheadImage marks an allocation with, and those handed over.
static int                                            g_ahead_image_tag = 0;
static std::mutex                                     g_ahead_images_mutex;
static std::vector<std::pair<VkImage, VmaAllocation>> g_ahead_images;
static std::atomic<bool>                              g_ahead_images_any {false};

static void FreePooledImage(VmaAllocator allocator, VkImage image, VmaAllocation allocation) {
	VmaAllocationInfo info {};
	vmaGetAllocationInfo(allocator, allocation, &info);
	if (info.pUserData != &g_ahead_image_tag) {
		vmaDestroyImage(allocator, image, allocation);
		return;
	}
	const std::scoped_lock lock(g_ahead_images_mutex);
	g_ahead_images.emplace_back(image, allocation);
	g_ahead_images_any.store(true, std::memory_order_release);
}

void GraphicContext::TagAheadImage(VmaAllocation allocation) {
	vmaSetAllocationUserData(allocator, allocation, &g_ahead_image_tag);
}

void GraphicContext::FreeAheadImages() {
	if (!g_ahead_images_any.load(std::memory_order_acquire)) return;
	const std::scoped_lock                         pools(g_ahead_pools_mutex);
	std::vector<std::pair<VkImage, VmaAllocation>> images;
	{
		const std::scoped_lock lock(g_ahead_images_mutex);
		images.swap(g_ahead_images);
		g_ahead_images_any.store(false, std::memory_order_release);
	}
	for (const auto& [image, allocation]: images) vmaDestroyImage(allocator, image, allocation);
}

// (In a block of the small things: neither a larger one, nor memory of its own, nor the hidden scenery helper's pool.)
static bool InSmallBlock(VmaAllocator allocator, VmaAllocation allocation) {
	VmaAllocationInfo2 info {};
	vmaGetAllocationInfo2(allocator, allocation, &info);
	return info.blockSize == GraphicContext::SmallBlock && info.dedicatedMemory == VK_FALSE && info.allocationInfo.pUserData != &g_ahead_image_tag;
}

// (KYTY_HOLES_FIRST, HiddenAhead::KeepRoom.) Not what the GPU draws into: the game makes the same few of those again every frame. Their
// vmaDestroyImage is the caller's time; the pool's lock is held for one walk over it.
uint64_t GraphicContext::DropDeadTextures(uint64_t bytes, bool later) const {
	std::array<PooledImage, 32> gone;
	size_t                      count = 0;
	uint64_t                    sum   = 0;
	{
		const std::scoped_lock lock(g_image_pool_mutex);
		size_t                 kept = 0;
		for (size_t at = 0; at < g_image_pool.size(); ++at) {
			const auto& dead = g_image_pool[at];
			if (sum < bytes && count < gone.size() && dead.bytes <= SmallThing &&
			    IsTextureUsage(static_cast<vk::ImageUsageFlags>(static_cast<VkImageUsageFlags>(dead.key.back()))) &&
			    InSmallBlock(allocator, dead.allocation)) {
				sum += dead.bytes;
				gone[count++] = dead;
			} else if (kept++ != at) {
				g_image_pool[kept - 1] = dead;
			}
		}
		g_image_pool.resize(kept);
		g_image_pool_bytes -= sum;
	}
	for (size_t i = 0; i < count; ++i) {
		if (!later) {
			FreePooledImage(allocator, gone[i].image, gone[i].allocation);
			continue;
		}
		VULKAN_HPP_DEFAULT_DISPATCHER.vkDestroyImage(static_cast<VkDevice>(device), gone[i].image, nullptr); // (none of the helper's own: InSmallBlock)
		ReclaimMemory(*this, gone[i].allocation);
	}
	return sum;
}

void GraphicContext::DeleteImage(VulkanImage& image) {
	KYTY_PROFILER_FUNCTION();
	EXIT_IF(allocator == nullptr || image.image == nullptr || image.allocation == nullptr);
	TallyImage(*this, image.allocation, -1);

	// (What was in one of the larger blocks' holes, or was let go for room: KYTY_IDLE_FIRST. The GPU is done with it. Its memory by the reclaimer: with
	// the last thing in a block the driver takes that back, 3 to 4 ms.)
	if (image.apart) {
		VULKAN_HPP_DEFAULT_DISPATCHER.vkDestroyImage(static_cast<VkDevice>(device), static_cast<VkImage>(image.image), nullptr);
		ReclaimMemory(*this, image.allocation);
		leaving.fetch_sub(std::exchange(image.leaves, 0), std::memory_order_relaxed);
		image.image = nullptr, image.allocation = nullptr, image.apart = false;
		return;
	}
	if (kyty_local_image_pool_mode.load(std::memory_order_relaxed) != 0) {
		VmaAllocationInfo allocation_info {};
		vmaGetAllocationInfo(allocator, image.allocation, &allocation_info);
		std::scoped_lock lock(g_image_pool_mutex);
		g_image_pool.push_back({ImagePoolKey(image), image.image, image.allocation, allocation_info.size});
		g_image_pool_bytes += allocation_info.size;
		while (g_image_pool_bytes > ImagePoolRoom() && !g_image_pool.empty()) {
			auto& oldest = g_image_pool.front();
			FreePooledImage(allocator, oldest.image, oldest.allocation);
			g_image_pool_bytes -= oldest.bytes;
			g_image_pool.erase(g_image_pool.begin());
		}
		image.image      = nullptr;
		image.allocation = nullptr;
		return;
	}
	FreePooledImage(allocator, image.image, image.allocation);
	image.image      = nullptr;
	image.allocation = nullptr;
}

VkDeviceMemory GraphicContext::MemoryOf(VmaAllocation allocation) const {
	if (allocation == nullptr) return VK_NULL_HANDLE;
	VmaAllocationInfo info {};
	vmaGetAllocationInfo(allocator, allocation, &info);
	return info.deviceMemory;
}

void GraphicContext::MarkImage(VmaAllocation allocation, uint64_t address) const {
	if (small_pool == nullptr || allocation == nullptr || allocation->GetUserData() == &g_ahead_image_tag) return;
	vmaSetAllocationUserData(allocator, allocation, ImageMark(address));
}

// The dead images' memory, sorted. (The image pool's lock is held.)
static std::vector<VmaAllocation> DeadOnes() {
	std::vector<VmaAllocation> dead;
	dead.reserve(g_image_pool.size());
	for (const auto& image: g_image_pool) dead.push_back(image.allocation);
	std::ranges::sort(dead);
	return dead;
}

// What lives in the block, but for the dead images. False: something that is none of the three by its mark; or more than `most` bytes, or than
// `most_with` with a texture or a scratch buffer among it. (The pool's lock is held.)
static bool LooksLike(const VmaBlockMetadata& data, const std::vector<VmaAllocation>& dead, uint64_t most, uint64_t most_with, GraphicContext::SparseBlock& block) {
	block.buffers.clear(), block.textures.clear(), block.scratch = 0, block.bytes = 0;
	for (auto handle = data.GetAllocationListBegin(); handle != VK_NULL_HANDLE; handle = data.GetNextAllocation(handle)) {
		auto* const allocation = static_cast<VmaAllocation>(data.GetAllocationUserData(handle));
		const auto  mark       = allocation != nullptr ? reinterpret_cast<uint64_t>(allocation->GetUserData()) : 0;
		if ((mark & 1u) != 0) block.buffers.push_back(mark & ~uint64_t {1});
		else if (std::ranges::binary_search(dead, allocation)) continue; // (a dead one keeps the mark it had)
		else if ((mark & 2u) != 0) block.textures.push_back({mark & ~uint64_t {2}, allocation, allocation->GetSize(), allocation->GetAlignment()});
		else if (allocation != nullptr && allocation->GetUserData() == GraphicContext::ScratchMark()) block.scratch++;
		else return false;
		block.bytes += allocation->GetSize();
		if (block.bytes > std::max(most, most_with)) return false;
	}
	block.with = !block.textures.empty() || block.scratch != 0 || block.bytes > most;
	return !block.with || block.bytes <= most_with;
}

// The allocator offers the first of a pool's blocks with room, and lets only its last one go when that is empty. Both are right once the fullest come
// first, but it sorts by one swap a call: after a level's textures have gone, hundreds of pairs can be out of order. Its whole
// sort, a defragmentation's, is private: an explicit instantiation may name it.
static void SortNow(VmaBlockVector& blocks);
template <void (VmaBlockVector::*Sort)()>
struct SortOf {
	friend void SortNow(VmaBlockVector& blocks) { (blocks.*Sort)(); }
};
template struct SortOf<&VmaBlockVector::SortByFreeSize>;

void GraphicContext::SortBlocks(VmaPool pool) {
	auto&                   blocks = pool->m_BlockVector;
	const VmaMutexLockWrite lock(blocks.GetMutex(), true);
	SortNow(blocks);
}

static std::pair<bool, uint64_t> FewestFirst(const GraphicContext::SparseBlock& block) { return {block.with, block.bytes}; }

std::vector<GraphicContext::SparseBlock> GraphicContext::SparseBlocks(uint64_t most, uint64_t most_with, const std::vector<VkDeviceMemory>& but) const {
	std::vector<SparseBlock> found;
	if (small_pool == nullptr) return found;
	const std::unique_lock pools(g_ahead_pools_mutex, std::try_to_lock);
	if (!pools.owns_lock()) return found;
	const std::scoped_lock lock(g_image_pool_mutex); // (before the blocks' own, as DeleteImage)
	const auto             dead = DeadOnes();
	std::vector<std::pair<VkDeviceMemory, uint64_t>> gone; // (how much of each block they hold: a fuller one isn't walked)
	for (const auto& image: g_image_pool) gone.emplace_back(MemoryOf(image.allocation), image.bytes);
	std::ranges::sort(gone);
	SparseBlock            here;
	for (const auto pool: {small_pool, ahead_buffer_pool}) {
		if (pool == nullptr) continue;
		auto& blocks = pool->m_BlockVector;
		// (Not waited for: the helper has its pool's while the driver gives it a block.)
		if (!blocks.GetMutex().TryLockWrite()) continue;
		if (pool == small_pool) SortNow(blocks);
		for (size_t i = 0; i < blocks.GetBlockCount(); ++i) {
			const auto* const block = blocks.GetBlock(i);
			const auto&       data  = *block->m_pMetadata;
			uint64_t live = data.GetSize() - data.GetSumFreeSize();
			for (auto at = std::ranges::lower_bound(gone, std::pair {block->GetDeviceMemory(), uint64_t {0}}); at != gone.end() && at->first == block->GetDeviceMemory(); ++at)
				live -= std::min(live, at->second);
			if (data.IsEmpty() || live > std::max(most, most_with) || std::ranges::find(but, block->GetDeviceMemory()) != but.end() ||
			    !LooksLike(data, dead, most, pool == small_pool ? most_with : 0, here))
				continue;
			here.memory = block->GetDeviceMemory();
			found.push_back(here);
		}
		blocks.GetMutex().UnlockWrite();
	}
	std::ranges::stable_sort(found, {}, FewestFirst); // (no lambda: one more would renumber this file's others, by which the compiler's profile knows them)
	return found;
}

GraphicContext::Lives GraphicContext::LivesIn(VkDeviceMemory memory, SparseBlock& block) const {
	if (small_pool == nullptr) return Lives::Gone;
	const std::scoped_lock lock(g_image_pool_mutex);
	const auto             dead   = DeadOnes();
	auto&                  blocks = small_pool->m_BlockVector;
	const VmaMutexLockRead read(blocks.GetMutex(), true);
	for (size_t i = 0; i < blocks.GetBlockCount(); ++i) {
		if (blocks.GetBlock(i)->GetDeviceMemory() != memory) continue;
		block.memory = memory;
		return LooksLike(*blocks.GetBlock(i)->m_pMetadata, dead, SmallBlock, SmallBlock, block) ? Lives::Known : Lives::Other;
	}
	return Lives::Gone;
}

// (What lies in the small things' block of that memory, but for `size` of it: a thing moved to one that holds less would be moved again a while later.)
static uint64_t HeldBeside(VmaPool pool, VkDeviceMemory memory, uint64_t size) {
	auto&                  blocks = pool->m_BlockVector;
	const VmaMutexLockRead lock(blocks.GetMutex(), true);
	for (size_t i = 0; i < blocks.GetBlockCount(); ++i) {
		const auto* const block = blocks.GetBlock(i);
		if (block->GetDeviceMemory() != memory) continue;
		const uint64_t used = block->m_pMetadata->GetSize() - block->m_pMetadata->GetSumFreeSize();
		return used - std::min(used, size);
	}
	return 0;
}

bool GraphicContext::CreateBufferElsewhere(uint64_t size, uint64_t address, const SparseBlock& from, VkBuffer& buffer, VmaAllocation& memory) const {
	VkBufferCreateInfo info {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO}; // (as Buffer::Buffer makes a game buffer)
	info.size  = size;
	info.usage = static_cast<VkBufferUsageFlags>(AllFlags | vk::BufferUsageFlagBits::eShaderDeviceAddress);
	const uint32_t families[] {queue_family, readback_family};
	if (readback_family != static_cast<uint32_t>(-1)) {
		info.sharingMode           = VK_SHARING_MODE_CONCURRENT;
		info.queueFamilyIndexCount = 2;
		info.pQueueFamilyIndices   = families;
	}
	VmaAllocationCreateInfo allocation {};
	AskHole(allocation, size);
	allocation.pUserData = BufferMark(address);
	VmaAllocationInfo place {};
	if (vmaCreateBuffer(allocator, &info, &allocation, &buffer, &memory, &place) != VK_SUCCESS) return false;
	if (place.deviceMemory != from.memory && HeldBeside(small_pool, place.deviceMemory, place.size) >= std::max<uint64_t>(from.bytes, 1)) return true;
	VULKAN_HPP_DEFAULT_DISPATCHER.vkDestroyBuffer(static_cast<VkDevice>(device), buffer, nullptr);
	ReclaimMemory(*this, memory); // (an empty block would go with it)
	return false;
}

uint32_t GraphicContext::DropDeadTexturesIn(VkDeviceMemory memory, uint32_t most) const {
	std::array<PooledImage, 8> gone;
	uint32_t                   count = 0;
	{
		const std::scoped_lock lock(g_image_pool_mutex);
		size_t                 kept = 0;
		for (size_t at = 0; at < g_image_pool.size(); ++at) {
			const auto& dead = g_image_pool[at];
			if (count < most && count < gone.size() && MemoryOf(dead.allocation) == memory) {
				g_image_pool_bytes -= dead.bytes;
				gone[count++] = dead;
			} else if (kept++ != at) {
				g_image_pool[kept - 1] = dead;
			}
		}
		g_image_pool.resize(kept);
	}
	// (None of the helper's own among them: those lie in its pools.)
	for (uint32_t i = 0; i < count; ++i) {
		VULKAN_HPP_DEFAULT_DISPATCHER.vkDestroyImage(static_cast<VkDevice>(device), gone[i].image, nullptr);
		ReclaimMemory(*this, gone[i].allocation);
	}
	return count;
}

// (The allocator lets that block go with a later thing freed in the pool, whoever frees it: the GPU thread, with a dead texture, would wait for the
// driver. So a page is taken in another block, and the reclaimer frees it, the blocks sorted.)
void GraphicContext::SweepEmptyBlock(bool look) const {
	if (small_pool == nullptr) return;
	if (look) {
		auto& blocks = small_pool->m_BlockVector;
		if (!blocks.GetMutex().TryLockRead()) return;
		size_t empty = 0;
		for (size_t i = 0; i < blocks.GetBlockCount(); ++i) empty += blocks.GetBlock(i)->m_pMetadata->IsEmpty() ? 1u : 0u;
		const bool others = empty < blocks.GetBlockCount();
		blocks.GetMutex().UnlockRead();
		if (empty == 0 || !others) return;
	}
	constexpr uint64_t Page = uint64_t {16} << 10u;
	VkMemoryRequirements needs {};
	needs.size = needs.alignment = Page;
	needs.memoryTypeBits         = 1u << small_pool_type;
	VmaAllocationCreateInfo info {};
	AskHole(info, Page);
	VmaAllocation page = nullptr;
	if (vmaAllocateMemory(allocator, &needs, &info, &page, nullptr) == VK_SUCCESS) ReclaimMemory(*this, page, /*sorted=*/true);
}

bool GraphicContext::HolesFor(const SparseBlock& from) const {
	constexpr size_t           Most = 64;
	std::vector<VmaAllocation> places;
	bool                       all = true;
	for (const auto& texture: from.textures) {
		VkMemoryRequirements needs {};
		needs.size           = texture.size;
		needs.alignment      = texture.alignment;
		needs.memoryTypeBits = 1u << small_pool_type;
		if (needs.size < uint64_t {1} << 20u) continue;
		VmaAllocationCreateInfo info {};
		AskHole(info, needs.size);
		info.pool = small_pool; // (where it lies: chosen by its texels, and with the driver's padding it can be larger than what is asked for there)
		// (By CreateImageElsewhere's rule. The dead textures are there still, so this very block may be offered first: held too, and the next asked for.)
		for (bool elsewhere = false; all && !elsewhere;) {
			VmaAllocation     place = nullptr;
			VmaAllocationInfo where {};
			all = places.size() < Most && vmaAllocateMemory(allocator, &needs, &info, &place, &where) == VK_SUCCESS;
			if (!all) break;
			places.push_back(place);
			elsewhere = where.deviceMemory != from.memory && HeldBeside(small_pool, where.deviceMemory, where.size) >= from.bytes;
		}
		if (!all) break;
	}
	for (const auto place: places) ReclaimMemory(*this, place); // (whoever frees in the pool may pay for an empty block: not this thread)
	return all;
}

bool GraphicContext::CreateImageElsewhere(const VulkanImage& like, uint64_t address, const SparseBlock& from, VulkanImage& made) const {
	vk::ImageCreateInfo info {}; // (as Image::Image makes one)
	info.flags         = like.flags;
	info.imageType     = like.image_type;
	info.format        = like.format;
	info.extent        = like.extent;
	info.mipLevels     = like.mip_levels;
	info.arrayLayers   = like.layers;
	info.samples       = static_cast<vk::SampleCountFlagBits>(like.samples);
	info.tiling        = vk::ImageTiling::eOptimal;
	info.usage         = like.usage;
	info.initialLayout = vk::ImageLayout::eUndefined;
	VmaAllocationCreateInfo allocation {};
	AskHole(allocation, like.allocation->GetSize());
	allocation.pool      = small_pool; // (as HolesFor)
	allocation.pUserData = ImageMark(address);
	VkImage           image  = VK_NULL_HANDLE;
	VmaAllocation     memory = nullptr;
	VmaAllocationInfo place {};
	if (vmaCreateImage(allocator, static_cast<const vk::ImageCreateInfo::NativeType*>(info), &allocation, &image, &memory, &place) != VK_SUCCESS) return false;
	if (place.deviceMemory == from.memory || HeldBeside(small_pool, place.deviceMemory, place.size) < std::max<uint64_t>(from.bytes, 1)) {
		VULKAN_HPP_DEFAULT_DISPATCHER.vkDestroyImage(static_cast<VkDevice>(device), image, nullptr);
		ReclaimMemory(*this, memory);
		return false;
	}
	made.format     = like.format;
	made.image_type = like.image_type;
	made.extent     = like.extent;
	made.layers     = like.layers;
	made.mip_levels = like.mip_levels;
	made.samples    = like.samples;
	made.usage      = like.usage;
	made.flags      = like.flags;
	made.state      = {.layout = info.initialLayout};
	made.subresource_states.clear();
	made.image      = image;
	made.allocation = memory;
	return true;
}

extern "C" {
extern volatile std::atomic<uint32_t> kyty_local_buffer_reclaim_mode; // (streamBuffer.cpp)
}

// (Under the mutex: the GPU thread looks for blocks there, SparseBlocks.)
void GraphicContext::SetAheadBufferPool(VmaPool pool) {
	const std::scoped_lock lock(g_ahead_pools_mutex);
	ahead_buffer_pool = pool;
}

uint32_t GraphicContext::EmptyAheadPools() const {
	VmaStatistics statistics {};
	uint32_t      empty = 0;
	if (ahead_image_pool != nullptr) vmaGetPoolStatistics(allocator, ahead_image_pool, &statistics), empty |= statistics.allocationCount == 0 ? 1u : 0u;
	if (ahead_buffer_pool != nullptr) vmaGetPoolStatistics(allocator, ahead_buffer_pool, &statistics), empty |= statistics.allocationCount == 0 ? 2u : 0u;
	return empty;
}

// The allocator keeps one empty block of a pool as long as there is the pool. What was made in them is freed by the helper's own thread (images:
// FreeAheadImages, under the mutex, whoever calls it) or by the buffers' reclaimer, which is held meanwhile: nobody is inside.
void GraphicContext::ReturnAheadPools(uint32_t which) {
	const std::scoped_lock lock(g_ahead_pools_mutex);
	if (g_ahead_images_any.load(std::memory_order_acquire)) return;
	VmaStatistics statistics {};
	if ((which & 1u) != 0 && ahead_image_pool != nullptr) {
		vmaGetPoolStatistics(allocator, ahead_image_pool, &statistics);
		if (statistics.allocationCount == 0) vmaDestroyPool(allocator, std::exchange(ahead_image_pool, nullptr));
	}
	// (Another who holds the reclaimer compacts the game buffers' own pool. Without a reclaimer a buffer is freed by whoever lets it go.)
	if ((which & 2u) == 0 || ahead_buffer_pool == nullptr || game_buffer_pool != nullptr || kyty_local_buffer_reclaim_mode.load(std::memory_order_relaxed) == 0) return;
	vmaGetPoolStatistics(allocator, ahead_buffer_pool, &statistics);
	if (statistics.allocationCount != 0 || !HoldBufferFrees()) return;
	vmaDestroyPool(allocator, std::exchange(ahead_buffer_pool, nullptr));
	ReleaseBufferFrees();
}

} // namespace Libs::Graphics
