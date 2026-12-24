// KYTY_EMPTY_HANDED (empty_handed, 1 with the weave, 0 without; live): a write fault gives its processor away for one of the two
// locks that are asked for again and again with neither of them, nor the table of mapped memory, in its hand.
//
// A game thread's write into a watched page (GpuResourceManager::HandleFault) holds the table of mapped memory, shared, while
// it asks for the texture cache's lock, and that lock while it asks for the memory region's. Both ask again and again
// (TrackingSpinLock::lock), and past 512 pauses give the processor to whoever is ready there, a thread of lower priority too. On a
// busy PC the next turn may come milliseconds later, and until then everybody waits for what the thread has in its hand: the other
// job threads and the GPU thread for the texture cache, and the GPU thread, asleep and in no counter, for the table, which it
// takes alone at each map and unmap. In a recording of 12 s round m02_01's hall (KytyPS5 v3 S408, read by S414) that kept the
// texture cache's lock for 2.1, 1.1 and 1.1 ms, once with six threads and the GPU thread asking, and threads stood without a
// processor with the table in hand for up to 9.3 ms; the GPU thread met some 1 ms of it twice. With every processor busy, at the
// desk, it waited up to 31 ms.
//
// So here neither lock is waited for with something in hand: each is asked for as long as lock() asks without giving way, and one
// still held then has everything let go, the processor given away, and the fault begun again. Not covered, as before: a thread
// Windows takes off by itself, and the sleeping ones further in (the downloads' mutex, the address space's, a page region's lock).
// The functions below are the twins of GpuResourceManager's and BufferCache's TryInvalidateCpuWriteWindow and of MemoryTracker's:
// a change there belongs here too. They stand aside where the originals keep the texture cache's lock to the end
// (KYTY_WRITE_WINDOW_HANDOFF=0) or it may have readers (its shared mode, on for good once
// KYTY_SPECULATE=4 has run in the session: they could turn every try away).
// (A unit of its own: nothing the PGO profile covers is in it.)
#include "graphics/host_gpu/renderer/cache/bufferCache.h"
#include "graphics/host_gpu/renderer/cache/gpuResourceManager.h"
#include "graphics/host_gpu/renderer/cache/textureCache.h"

#include "kernel/memory.h"

#include "live-counters.h"
#include "live-switch.h"

#include <atomic>
#include <immintrin.h>
#include <mutex>
#include <shared_mutex>

extern "C" {
extern volatile std::atomic<uint32_t> kyty_local_write_window_handoff_mode; // (textureCache.cpp)
}

namespace Libs::Graphics {
namespace {

constexpr uint32_t Pauses = 512; // (TrackingSpinLock::lock's: so long it asks without giving way)
constexpr uint32_t Rounds = 64;  // (begun again so often; then as without the switch, so that it ends)

// `lock` taken within so many pauses, or not at all. (One this thread has already: lock(), which ends the emulator with a word.)
template <typename Lock>
[[nodiscard]] bool TakeSoon(Lock& lock) noexcept {
	for (uint32_t pauses = 0; !lock.try_lock(); ++pauses) {
		if (lock.OwnedByCurrentThread()) lock.lock();
		if (pauses == Pauses) return false;
		_mm_pause();
	}
	return true;
}

} // namespace

WindowAnswer MemoryTracker::WriteWindowSoon(uint64_t fault, uint64_t begin, uint64_t size, std::unique_lock<TextureCacheLock>& images,
                                            const TrackingSpinLock*& held) noexcept {
	CheckNotInUploadCallback();
	if (!GuestRange {begin, size}.Valid() || size <= TRACKER_PAGE_SIZE || begin % TRACKER_PAGE_SIZE || size % TRACKER_PAGE_SIZE ||
	    fault < begin || fault - begin >= size || begin / TRACKER_REGION_SIZE != (begin + size - 1) / TRACKER_REGION_SIZE)
		return WindowAnswer::No;
	auto* const manager = m_regions[begin / TRACKER_REGION_SIZE].load(std::memory_order_acquire);
	if (manager == nullptr) return WindowAnswer::No;
	if (!TakeSoon(manager->lock)) {
		held = &manager->lock; // (a region's manager lives as long as the tracker)
		return WindowAnswer::Held;
	}
	const std::scoped_lock lock(std::adopt_lock, manager->lock);
	images.unlock();
	if (manager->IsModified<DirtySource::Gpu>(begin - manager->GetCpuAddr(), size)) return WindowAnswer::No;
	// (The GPU ownership check and the permission change under one region lock.)
	manager->ChangeState<DirtySource::Cpu, true>(begin, size);
	LiveCounters::Add(LiveCounters::WindowPages, size / TRACKER_PAGE_SIZE);
	LiveCounters::AddGranule(begin, LiveCounters::GWindowPages, size / TRACKER_PAGE_SIZE);
	return WindowAnswer::Yes;
}

WindowAnswer BufferCache::WriteWindowSoon(uint64_t fault, uint64_t begin, uint64_t size, const TrackingSpinLock*& held) {
	if (!GuestRange {begin, size}.Valid()) return WindowAnswer::No;
	// (Image -> buffer region -> page: the lock order.)
	if (!TakeSoon(m_texture_cache.m_lock)) return WindowAnswer::Held;
	std::unique_lock lock(m_texture_cache.m_lock, std::adopt_lock);
	const auto       images = m_texture_cache.FindImagesInRegion(begin, size, true);
	if (!images.empty() && !m_texture_cache.WriteWindowPassesImages(images, begin, size)) return WindowAnswer::No;
	if (m_texture_cache.HasPendingDownload(begin, size)) return WindowAnswer::No;
	if (!images.empty()) m_texture_cache.NoteWriteWindowImages(images, begin, size); // (again in the next round: the same ranges, their count one further)
	return m_memory_tracker.WriteWindowSoon(fault, begin, size, lock, held);
}

bool BufferCache::WindowsLetGo() const noexcept {
	return kyty_local_write_window_handoff_mode.load(std::memory_order_relaxed) != 0 && !m_texture_cache.m_lock.SharedMode();
}

void BufferCache::GiveWayToImages(uint32_t& spins) const noexcept {
	m_texture_cache.m_lock.GiveWay(spins);
}

WindowAnswer GpuResourceManager::WriteWindowSoon(uint64_t fault, uint64_t window_begin, uint64_t window_size, const TrackingSpinLock*& held) {
	GuestRange selected {};
	uint64_t   mapping_epoch;
	{
		std::shared_lock mapped_lock(m_mapped_ranges_mutex);
		mapping_epoch = m_mapping_epoch;
		m_mapped_ranges.ForEachIntersection(window_begin, window_size, [&](RangeSet::Range range) {
			if (fault >= range.address && fault - range.address < range.size) {
				const auto begin = (range.address + TRACKER_PAGE_SIZE - 1) & ~(TRACKER_PAGE_SIZE - 1);
				const auto end   = (range.address + range.size) & ~(TRACKER_PAGE_SIZE - 1);
				if (begin < end) selected = {begin, end - begin};
			}
		});
	}
	if (selected.size <= TRACKER_PAGE_SIZE || fault < selected.address || fault - selected.address >= selected.size ||
	    !LibKernel::Memory::IsUniqueGuestBackingRange(selected.address, selected.size))
		return WindowAnswer::No;
	// (Kernel backing queries not while the table is held.)
	std::shared_lock mapped_lock(m_mapped_ranges_mutex);
	if (mapping_epoch != m_mapping_epoch || !m_mapped_ranges.Contains(selected.address, selected.size)) return WindowAnswer::No;
	return m_buffer_cache.WriteWindowSoon(fault, selected.address, selected.size, held);
}

bool GpuResourceManager::WriteWindow(uint64_t fault, uint64_t window_begin, uint64_t window_size) {
	static auto& on = LiveSwitch::FindBase("empty_handed");
	if (on.load(std::memory_order_relaxed) != 0 && m_buffer_cache.WindowsLetGo()) {
		uint32_t spins = 512; // (of all rounds together: one wait to the log)
		for (uint32_t round = 0; round < Rounds; ++round) {
			const TrackingSpinLock* held   = nullptr; // (the region's lock that stayed held; null: the texture cache's)
			const auto              answer = WriteWindowSoon(fault, window_begin, window_size, held);
			if (answer != WindowAnswer::Held) return answer == WindowAnswer::Yes;
			LiveCounters::Add(LiveCounters::WindowLetGo);
			// (Nothing in hand: the processor given away until the lock looks free, once at the least.)
			if (held != nullptr) held->GiveWay(spins);
			else m_buffer_cache.GiveWayToImages(spins);
		}
		LiveCounters::Add(LiveCounters::WindowLetGoOut);
	}
	return TryInvalidateCpuWriteWindow(fault, window_begin, window_size);
}

} // namespace Libs::Graphics
