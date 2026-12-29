#ifndef EMULATOR_SRC_GRAPHICS_HOST_GPU_RENDERER_STREAMBUFFER_H_
#define EMULATOR_SRC_GRAPHICS_HOST_GPU_RENDERER_STREAMBUFFER_H_

#include "common/abi.h"
#include "common/common.h"
#include "graphics/host_gpu/vulkanCommon.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vector>

VK_DEFINE_HANDLE(VmaAllocation)

namespace Libs::Graphics {

class CommandBuffer;
class CommandScheduler;
struct StreamBufferTestAccess;
struct GraphicContext;

enum class MemoryUsage : uint8_t {
	DeviceLocal,
	Upload,
	Download,
	Stream,
};

inline constexpr vk::BufferUsageFlags ReadFlags =
    vk::BufferUsageFlagBits::eTransferSrc | vk::BufferUsageFlagBits::eUniformBuffer |
    vk::BufferUsageFlagBits::eIndexBuffer | vk::BufferUsageFlagBits::eVertexBuffer |
    vk::BufferUsageFlagBits::eIndirectBuffer;

inline constexpr vk::BufferUsageFlags AllFlags =
    ReadFlags | vk::BufferUsageFlagBits::eTransferDst | vk::BufferUsageFlagBits::eStorageBuffer;

// KYTY_BUFFER_PIECES (bufferPieces.cpp): the card's memory for a piece of the game's memory. The game buffers
// over the piece are bound into it, each at its own place; it goes with the last of them, once the GPU is done (~Buffer). The GPU
// thread's, but for ~BufferMemory, on whichever thread destroys that last one.
class BufferMemory {
public:
	// Null where the card has no room for it, or wants buffers placed otherwise than by 16 KiB (then a buffer gets memory of its own, as
	// without this). `in_hole`: only in room the card's blocks have already (GraphicContext::AskHole).
	[[nodiscard]] static std::shared_ptr<BufferMemory> Make(GraphicContext& graphics, uint64_t cpu_address, vk::BufferUsageFlags flags,
	                                                        uint64_t size, bool in_hole = false);
	~BufferMemory();
	KYTY_CLASS_NO_COPY(BufferMemory);

	[[nodiscard]] uint64_t CpuAddress() const noexcept { return m_cpu_address; }
	[[nodiscard]] uint64_t Size() const noexcept { return m_size; }
	[[nodiscard]] bool     Holds(uint64_t address, uint64_t size) const noexcept {
		return address >= m_cpu_address && size <= m_size && address - m_cpu_address <= m_size - size;
	}

	// The buffers bound here and let go (BufferCache::DeleteBuffer) in the command buffer `serial` (CommandScheduler::CommandSerial): its
	// commands may still use the bytes [address, address + size), over which another buffer may be made before it ends.
	void LetGo(uint64_t serial, uint64_t address, uint64_t size) {
		if (serial != m_let_go_serial) m_let_go.clear(), m_let_go_serial = serial;
		m_let_go.emplace_back(address, size);
	}
	// One of its buffers is the cache's no more: `joined` into one over the same bytes, or let go.
	void Unused(bool joined, uint64_t serial, uint64_t address, uint64_t size) {
		m_users--, m_used -= size;
		if (!joined) LetGo(serial, address, size);
	}
	// How many of its buffers the cache has. At 0 it goes once the GPU is done, and no new one is bound into it.
	[[nodiscard]] uint32_t Users() const noexcept { return m_users; }
	[[nodiscard]] uint64_t Used() const noexcept { return m_used; } // (their bytes)
	[[nodiscard]] bool LetGoIn(uint64_t serial, uint64_t address, uint64_t size) const noexcept {
		if (serial != m_let_go_serial) return false;
		for (const auto& [begin, bytes]: m_let_go)
			if (begin < address + size && address < begin + bytes) return true;
		return false;
	}

private:
	friend class Buffer;
	BufferMemory(GraphicContext& graphics, uint64_t cpu_address, uint64_t size): m_graphics(graphics), m_cpu_address(cpu_address), m_size(size) {}

	GraphicContext&   m_graphics;
	uint64_t          m_cpu_address = 0, m_size = 0;
	VkBuffer          m_whole      = VK_NULL_HANDLE; // (over all of it: what the allocator made it for, and the device fault report's)
	VmaAllocation     m_allocation = nullptr;
	int64_t           m_tallied    = 0; // its bytes in OverlayTally
	vk::DeviceAddress m_address    = 0;
	uint32_t          m_users         = 0;
	uint64_t          m_used          = 0;
	uint64_t          m_let_go_serial = 0;
	std::vector<std::pair<uint64_t, uint64_t>> m_let_go;
};

class Buffer {
public:
	Buffer(GraphicContext& graphics, CommandScheduler& scheduler, MemoryUsage usage,
	       uint64_t cpu_address, vk::BufferUsageFlags flags, uint64_t size);
	// A game buffer bound to `allocation` (a defragmentation pass's destination: BufferCache::Defragment).
	Buffer(GraphicContext& graphics, CommandScheduler& scheduler, uint64_t cpu_address, vk::BufferUsageFlags flags,
	       uint64_t size, VmaAllocation allocation);
	// A game buffer over one the hidden scenery's helper made and filled, as the first constructor would have made it
	// (KYTY_HIDDEN_AHEAD): `buffer`, `allocation` and `address` are its own from here on.
	Buffer(GraphicContext& graphics, CommandScheduler& scheduler, uint64_t cpu_address, uint64_t size, VkBuffer buffer,
	       VmaAllocation allocation, VkDeviceAddress address);
	// A game buffer bound into `memory`, at the place of its guest addresses there (KYTY_BUFFER_PIECES; the piece holds them).
	Buffer(GraphicContext& graphics, CommandScheduler& scheduler, uint64_t cpu_address, vk::BufferUsageFlags flags,
	       uint64_t size, std::shared_ptr<BufferMemory> memory);
	~Buffer();
	KYTY_CLASS_NO_COPY(Buffer);

	// (Null too for one bound into a piece's memory: that is nobody's alone.)
	[[nodiscard]] VmaAllocation Allocation() const noexcept { return m_allocation; }
	[[nodiscard]] BufferMemory* Memory() const noexcept { return m_memory.get(); }
	// Defragmentation: the allocation it is destroyed without (a moved buffer's memory, which the pass frees), and the
	// one it takes (the moved allocation, now at its memory).
	void                        ReleaseAllocation() noexcept { m_allocation = nullptr; }
	void                        AdoptAllocation(VmaAllocation allocation) noexcept { m_allocation = allocation; }

	[[nodiscard]] vk::Buffer         Handle() const noexcept { return m_buffer; }
	[[nodiscard]] uint64_t           Size() const noexcept { return m_size; }
	[[nodiscard]] std::span<uint8_t> Mapped() const noexcept { return m_mapped; }
	[[nodiscard]] bool               IsCoherent() const noexcept { return m_coherent; }
	// A device-local buffer that got system memory (video memory over budget when it was made): the GPU reads it over
	// the bus.
	[[nodiscard]] bool               IsInSystemMemory() const noexcept { return m_in_system_memory; }
	[[nodiscard]] bool               HasDeviceAddress() const noexcept { return m_device_address != 0; }
	[[nodiscard]] MemoryUsage        Usage() const noexcept { return m_usage; }
	[[nodiscard]] uint64_t           CpuAddress() const noexcept { return m_cpu_address; }
	[[nodiscard]] vk::DeviceAddress BufferDeviceAddress() const noexcept;
	[[nodiscard]] uint64_t           Offset(uint64_t address) const noexcept {
		return address - m_cpu_address;
	}
	[[nodiscard]] bool IsInBounds(uint64_t address, uint64_t size) const noexcept;
	[[nodiscard]] uint64_t End() const noexcept { return m_cpu_address + m_size; }
	// KYTY_BUFFER_PIECES (BufferCache::FindPast): the last `bytes` of a buffer just made are none of its own: room behind its end for a copy
	// of what the game's memory holds there, which other buffers own. `past`: how many of them are the same as those buffers' now (0: none;
	// the GPU thread's to change, a weave worker reads it).
	void                   KeepRoom(uint64_t bytes) noexcept;
	[[nodiscard]] uint64_t Room() const noexcept { return m_room; }
	// Whether a binding of the range may be made of this buffer: its own bytes, or, only read, bytes from its own on into those behind it.
	// (Nearly always its own: asked for every binding, so written out here; `at` wraps round for an address before it.)
	[[nodiscard]] bool Serves(uint64_t address, uint64_t size, bool is_written = false) const noexcept {
		const auto at = address - m_cpu_address;
		if (size <= m_size && at <= m_size - size) [[likely]] return true;
		return !is_written && at < m_size && at + size <= m_size + past.load(std::memory_order_acquire);
	}
	// How much of a range that begins in it is its own.
	[[nodiscard]] uint64_t OwnPart(uint64_t address, uint64_t size) const noexcept { return std::min(size, End() - address); }
	std::atomic<uint64_t>  past {0};
	void               IncreaseStreamScore(int score) noexcept { stream_score += score; }
	[[nodiscard]] int  StreamScore() const noexcept { return stream_score; }
	void               Write(uint64_t offset, const void* source, uint64_t size);
	void               Flush(uint64_t offset, uint64_t size);
	void               Invalidate(uint64_t offset, uint64_t size);
	void CopyFrom(CommandBuffer& command, const Buffer& source, uint64_t source_offset,
	              uint64_t destination_offset, uint64_t size,
	              vk::AccessFlags source_before      = vk::AccessFlagBits::eMemoryWrite,
	              vk::AccessFlags destination_before = vk::AccessFlagBits::eMemoryRead |
	                                                   vk::AccessFlagBits::eMemoryWrite,
	              vk::AccessFlags source_after       = vk::AccessFlagBits::eMemoryRead |
	                                                   vk::AccessFlagBits::eMemoryWrite,
	              vk::AccessFlags destination_after  = vk::AccessFlagBits::eMemoryRead |
	                                                   vk::AccessFlagBits::eMemoryWrite);
	// A guest copy in a run of copies (CommandBuffer::CopyRunHandle: the run's barriers).
	void CopyInRun(CommandBuffer& command, const Buffer& source, uint64_t source_offset, uint64_t destination_offset,
	               uint64_t size);
	void Fill(uint64_t offset, uint64_t size, uint32_t value);

	// BufferCache state lives directly on the resource (is_deleted also read by a speculative translation's thread).
	std::atomic<bool> is_deleted {false};
	int    stream_score = 0;
	size_t lru_id       = 0;
	// The flip of its last use (BufferCache::TouchBuffer: bound, or read through pointers from its pages,
	// EnsureBdaReadable), not the stale-buffer retirement's pass over it.
	mutable uint64_t used_tick = 0;
	// A shader read it through the BDA page table while no buffer held its pages (FaultManager): such reads touch no
	// LRU entry, so the stale-buffer retirement passes it over (BufferCache::RunGarbageCollector).
	bool bda_read = false;
	// KYTY_TABLE_UPLOAD (src/local/table-uploads.h): its pages were uploaded for table draws and left clean, so their
	// held entries may read it with no use noted in the LRU: probed by the stale-buffer retirement before it goes
	// (BufferCache::RetireStaleBuffers). `table_probe`: the collector tick of its last probe (0: none yet).
	bool     table_kept  = false;
	uint64_t table_probe = 0;
	// The command buffer (CommandScheduler::CommandSerial) that last recorded a copy or fill into it or an image's
	// bytes (TextureCache::DownloadImageData): writes that need not synchronize their pages first (a shader's write
	// does, BufferCache::ObtainBuffer). Uploads into it then stay in order in that buffer (UploadPrologue).
	uint64_t written_serial = 0;

protected:
	[[nodiscard]] GraphicContext&   Graphics() const noexcept { return *m_graphics; }
	[[nodiscard]] CommandScheduler& Scheduler() const noexcept { return *m_scheduler; }

private:
	[[nodiscard]] vk::BufferMemoryBarrier Barrier(uint64_t offset, uint64_t size,
	                                              vk::AccessFlags source,
	                                              vk::AccessFlags destination) const;

	GraphicContext*               m_graphics    = nullptr;
	CommandScheduler*             m_scheduler   = nullptr;
	MemoryUsage                   m_usage       = MemoryUsage::DeviceLocal;
	uint64_t                      m_cpu_address = 0;
	vk::DeviceAddress             m_device_address = 0;
	vk::Buffer                    m_buffer     = nullptr;
	VmaAllocation                 m_allocation = nullptr;
	// Its bytes in OverlayTally::g_buffer_bytes, taken off as it goes: it may have no allocation by then (ReleaseAllocation).
	int64_t                       m_tallied = 0;
	uint64_t                      m_size;
	bool                          m_coherent = false;
	bool                          m_in_system_memory = false;
	std::span<uint8_t>            m_mapped;
	std::shared_ptr<BufferMemory> m_memory;
	uint64_t                      m_room = 0;
};

class StreamBuffer final: public Buffer {
public:
	StreamBuffer(GraphicContext& graphics, CommandScheduler& scheduler, MemoryUsage usage,
	             uint64_t size, vk::BufferUsageFlags flags = AllFlags);

	[[nodiscard]] std::pair<uint8_t*, uint64_t> Map(uint64_t size, uint64_t alignment = 0,
	                                                bool allow_wait = true);
	void                                        Commit();
	[[nodiscard]] uint64_t Copy(const void* source, uint64_t size, uint64_t alignment = 0);
	// Copy without waiting for the GPU: none (nothing mapped or committed) when the ring's space is still in use. A
	// speculation's thread uses it: it may hold a lock the GPU thread takes (the catalog), and the tick it would wait
	// for may be one only the GPU thread submits.
	[[nodiscard]] std::optional<uint64_t> TryCopy(const void* source, uint64_t size, uint64_t alignment = 0);
	// KYTY_STAGING_STATS: an upload the caller sends around the ring (a temporary buffer, the
	// large path), counted with its use.
	void NoteBypass(uint64_t size);
	// What was fenced with `pending` (a speculative translation's work: CommandScheduler::PendingTick and up) gets
	// `tick`.
	void ResolvePendingTicks(uint64_t pending, uint64_t tick) noexcept;

private:
	friend struct StreamBufferTestAccess;

	struct Watch {
		uint64_t tick        = 0;
		uint64_t upper_bound = 0;
	};

	[[nodiscard]] static bool NormalizeReservation(bool coherent, uint64_t atom, uint64_t& size,
	                                               uint64_t& alignment);
	[[nodiscard]] bool        WaitPendingOperations(const std::vector<Watch>& watches,
	                                                std::optional<size_t>     invalidation_mark,
	                                                uint64_t requested_upper_bound, bool allow_wait,
	                                                size_t& wait_cursor, uint64_t& wait_bound);

	// KYTY_STAGING_STATS=1 (diagnostics): an upload ring's use, printed each 10 s (Map): the bytes
	// through it, its laps, the waits for the GPU, the most in flight (reserved and not yet read
	// by the GPU: the size it needs), the reservations refused (too large, or a wait not allowed)
	// and the uploads sent around it.
	struct UseStats {
		uint64_t bytes = 0, maps = 0, laps = 0, waits = 0, wait_us = 0, largest = 0;
		uint64_t second_bytes = 0, busiest = 0, in_flight = 0;
		uint64_t refused = 0, refused_bytes = 0, bypassed = 0, bypassed_bytes = 0;
		std::chrono::steady_clock::time_point since {}, second {};
	};
	[[nodiscard]] uint64_t InFlight();
	void                   NoteUse(uint64_t size, bool wrap);
	void                   NoteRefusal(uint64_t size);

	UseStats              m_use;
	uint64_t              m_offset      = 0;
	uint64_t              m_mapped_size = 0;
	std::vector<Watch>    m_current_watches;
	size_t                m_current_watch_cursor = 0;
	std::optional<size_t> m_invalidation_mark;
	std::vector<Watch>    m_previous_watches;
	size_t                m_wait_cursor = 0;
	uint64_t              m_wait_bound  = 0;
};

// The buffer reclaimer frees no memory from HoldBufferFrees (false: a free runs now) to ReleaseBufferFrees: a defragmentation
// pass's moves must stay allocated until it ends (BufferCache::Defragment; streamBuffer.cpp).
[[nodiscard]] bool HoldBufferFrees();
void               ReleaseBufferFrees();
// Memory freed there, nothing bound to it any more: a block that empties with it goes back to the driver on that thread (some 2.5 ms). `sorted`: the
// small things' blocks are sorted right before (GraphicContext::SweepEmptyBlock).
void               ReclaimMemory(const GraphicContext& graphics, VmaAllocation allocation, bool sorted = false);

} // namespace Libs::Graphics

#endif // EMULATOR_SRC_GRAPHICS_HOST_GPU_RENDERER_STREAMBUFFER_H_
