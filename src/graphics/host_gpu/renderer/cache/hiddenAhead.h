#ifndef EMULATOR_SRC_GRAPHICS_HOST_GPU_RENDERER_HIDDENAHEAD_H_
#define EMULATOR_SRC_GRAPHICS_HOST_GPU_RENDERER_HIDDENAHEAD_H_
// KYTY_HIDDEN_AHEAD (live hidden_ahead; 0 without the weave): scenery the game holds in memory without showing it gets its
// buffers on the graphics card before the frame that shows it, drawing nothing.
//
// Why. Demon's Souls keeps what lies behind the next line in memory, hidden, and switches it on in one frame: a hall (m02_01) of
// some 1,100 buffers and 106 textures the emulator had never met, made, copied and write-protected there, 47 ms where a frame
// takes 9. The game's own lists name them (src/local/section-lists.h) from the moment a zone is entered.
//
// One helper thread reads the lists and makes what they name, near things first:
// - what the player would see from here by the game's own rule for size, asked again each second as they walk;
// - buffers: the ranges that share a 16 KiB page as one run (the buffer cache gives such a page one buffer);
// - each run's pages watched before they are read (src/local/ahead-table.h), its bytes copied over the card's copy engine in
//   batches of at most 256 KB. The graphics queue does nothing for it.
// What is finished waits in a table of its own. No cache knows of it, so a frame that uses none of it pays nothing. The first
// draw that would have made a buffer (BufferCache::NewBuffer) takes the finished one: registered, its watch handed to the
// memory tracker, pages the game wrote since left CPU-dirty for that draw's own upload.
//
// Whatever is in doubt is made as it would have been: a run not ready, one a registered buffer reaches into, GPU-written bytes,
// a page mapped twice.
//
// Which processor time. The helper runs below normal priority, off the GPU thread's core, and only while the weave's workers
// have no parcel to make (Weave::WorkLeft), which it asks between two pieces of a batch. While it holds a lock another thread
// may want, it runs at the priority of the game's threads.
// Which video memory: made only while what is in use stays 256 MiB under the collector's critical level (512 once it was short).
#include "ahead-table.h"
#include "section-lists.h"

#include "graphics/host_gpu/vulkanCommon.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <thread>
#include <unordered_map>
#include <vector>
#include <vk_mem_alloc.h>

namespace Libs::Graphics {

struct GraphicContext;
class Buffer;
class BufferCache;
class CommandScheduler;
class GpuResourceManager;
class PageManager;

class HiddenAhead final: private Ahead::Pages {
public:
	using Clock = std::chrono::steady_clock;

	// A buffer over a run of the game's memory, made and filled by the helper.
	struct Run final: Ahead::Piece {
		VkBuffer              buffer     = VK_NULL_HANDLE;
		VmaAllocation         allocation = nullptr;
		VkDeviceAddress       address    = 0;
		uint64_t              copied     = 0; // its bytes on the card so far
		std::vector<uint32_t> owners;         // the packages that name it (their serials)
	};

	HiddenAhead(GraphicContext& graphics, CommandScheduler& scheduler, PageManager& pages, GpuResourceManager& resources);
	// (Never destroyed: a game thread may still ask it about a write while the caches go. Stop leaves it empty.)

	// Where the weave is meant to run, or the switch's variable asks for it: the helper started.
	void Start();
	// The helper joined and all it made let go, before the caches and the page manager go.
	void Stop();

	// The one that runs, for any thread's writes; null while nothing is made ahead.
	[[nodiscard]] static HiddenAhead* Active() noexcept { return s_active.load(std::memory_order_acquire); }
	// The emulator wrote guest memory through its second view, or makes it writable: see Ahead::Table::Written.
	static void NoteWrite(uint64_t address, uint64_t size) {
		if (auto* ahead = Active(); ahead != nullptr) [[unlikely]] ahead->m_buffers.Written(address, size);
	}
	// A write fault: true when a watch here ended with it.
	[[nodiscard]] bool WriteFault(uint64_t address);
	void               Unmapped(uint64_t address, uint64_t size);

	[[nodiscard]] Ahead::Table& Buffers() { return m_buffers; }
	// The copy engine's timeline and the value it has reached: what waits on it sees every finished run's bytes.
	[[nodiscard]] VkSemaphore Timeline() const { return m_semaphore; }
	[[nodiscard]] uint64_t    Reached() const { return m_reached.load(std::memory_order_acquire); }

private:
	struct Backing final: SectionLists::Memory {
		bool Read(uint64_t address, void* data, uint64_t size) override;
	};
	// A package that is hidden, or about to be shown: what its lists hold, once they read the same twice.
	struct Entry {
		SectionLists::Package             package;
		SectionLists::Contents            contents;
		uint32_t                          serial = 0;
		bool                              sure   = false; // read the same twice
		Clock::time_point                 read {}, shown {}; // (`shown`: when it left the hidden state; 0: it hasn't)
		std::set<SectionLists::Range>     asked;          // the ranges runs were made of
	};
	struct Slice { // of a run, on its way in the batch
		std::shared_ptr<Run> run;
		uint64_t             offset = 0, size = 0, staged = 0;
	};

	// Ahead::Pages
	bool Mapped(uint64_t address, uint64_t size) override;
	void Watch(uint64_t address, uint64_t size) override;
	void Unwatch(uint64_t address, uint64_t size) override;

	void Main();
	[[nodiscard]] bool Quiet(); // waits until the workers have nothing to do; false: stopping
	void               Look(Clock::time_point now);
	void               Forget(std::map<uint64_t, Entry>::iterator entry);
	void               ForgetAll();
	void               Choose(Clock::time_point now, bool sure); // (`sure`: a package's lists read the same twice just now)
	void               AddRuns(Entry& entry, const std::vector<SectionLists::Range>& ranges);
	bool               Make(Clock::time_point now); // one batch; false: nothing to do
	[[nodiscard]] bool Begin(Run& run);             // its buffer; false: none for now
	void               LetGo();
	[[nodiscard]] bool OpenLane();
	void               Submit();
	void               Report(Clock::time_point now);
	[[nodiscard]] bool Room(uint64_t bytes, Clock::time_point now);

	GraphicContext&     m_graphics;
	CommandScheduler&   m_scheduler;
	PageManager&        m_pages;
	GpuResourceManager& m_resources;
	Ahead::Table        m_buffers;

	static inline std::atomic<HiddenAhead*> s_active {nullptr};
	std::atomic<int64_t>*                   m_switch = nullptr;
	std::atomic<bool>                       m_stop {false};
	std::thread                             m_thread;

	// --- The helper's alone ---
	Backing                                   m_backing;
	uint64_t                                  m_manager = 0;
	SectionLists::World                       m_world;
	std::map<uint64_t, Entry>                 m_entries; // by their package's address
	uint32_t                                  m_serials = 0;
	SectionLists::View                        m_view; // the last choice's
	std::map<uint64_t, std::shared_ptr<Run>>  m_runs;    // every run not let go, by where it begins
	std::deque<std::shared_ptr<Run>>          m_waiting;
	Clock::time_point                         m_next_look {}, m_next_choice {}, m_next_usage {}, m_last_work {};
	bool                                      m_again = false; // a package is on its way: looked at sooner
	uint64_t                                  m_usage = 0;
	bool                                      m_short = false;
	struct {
		uint64_t runs = 0, bytes = 0, packages = 0, let_go = 0, skipped = 0, refused = 0;
	} m_told;

	// The lane: the copy engine's queue, a command buffer, a timeline, the staging memory.
	VkCommandPool           m_pool      = VK_NULL_HANDLE;
	VkCommandBuffer         m_command   = VK_NULL_HANDLE;
	VkSemaphore             m_semaphore = VK_NULL_HANDLE;
	uint64_t                m_value     = 0;
	std::atomic<uint64_t>   m_reached {0};
	std::unique_ptr<Buffer> m_staging;
	std::vector<Slice>      m_slices;
	bool                    m_lane_failed = false;
};

} // namespace Libs::Graphics

#endif // EMULATOR_SRC_GRAPHICS_HOST_GPU_RENDERER_HIDDENAHEAD_H_
