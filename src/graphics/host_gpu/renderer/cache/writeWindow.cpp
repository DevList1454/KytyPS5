// KYTY_EMPTY_HANDED (empty_handed, 1 with the weave, 0 without; live): a write fault gives its processor away with nothing in its hand.
//
// A game thread's write into a watched page (GpuResourceManager::HandleFault) holds the table of mapped memory, shared, while
// it asks for the texture cache's lock, and that lock while it asks for the memory region's. Both ask again and again
// (TrackingSpinLock::lock), and past 512 pauses give the processor to whoever is ready there, a thread of lower priority too. On a
// busy PC the next turn comes milliseconds later, and until then everybody waits for what the thread has in its hand: the other
// job threads and the GPU thread for the texture cache, and the GPU thread, asleep and in no counter, for the table, which it
// takes alone at each map and unmap. In a recording of 12 s round m02_01's hall (KytyPS5 v3 S408, read by S414) each of the
// five times the texture cache's lock was held for 0.9 ms and more it was so (2.1 at most, seven threads and the GPU thread
// asking), and threads stood without a processor with the table in hand for up to 9.3 ms.
//
// So here neither lock is waited for with something in hand: each is asked for as long as lock() asks without giving way, and one
// still held then has everything let go, the processor given away, and the fault begun again. A thread Windows takes off by
// itself isn't covered. The functions below are the twins of GpuResourceManager's and BufferCache's
// TryInvalidateCpuWriteWindow and of MemoryTracker's: a change there belongs here too.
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

// Nothing in hand: the processor given away until the lock looks free, once at the least.
template <typename Lock>
void GiveWay(const Lock& lock) noexcept {
	do TrackingSpinLock::YieldCpu();
	while (lock.Held());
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
	if (!images.empty()) m_texture_cache.NoteWriteWindowImages(images, begin, size); // (again in the next round: a notice changes nothing twice)
	return m_memory_tracker.WriteWindowSoon(fault, begin, size, lock, held);
}

void BufferCache::GiveWayToImages() const noexcept {
	GiveWay(m_texture_cache.m_lock);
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
	if (on.load(std::memory_order_relaxed) != 0) {
		for (uint32_t round = 0; round < Rounds; ++round) {
			const TrackingSpinLock* held   = nullptr; // (the region's lock that stayed held; null: the texture cache's)
			const auto              answer = WriteWindowSoon(fault, window_begin, window_size, held);
			if (answer != WindowAnswer::Held) return answer == WindowAnswer::Yes;
			LiveCounters::Add(LiveCounters::WindowLetGo);
			if (held != nullptr) GiveWay(*held);
			else m_buffer_cache.GiveWayToImages();
		}
		LiveCounters::Add(LiveCounters::WindowLetGoOut);
	}
	return TryInvalidateCpuWriteWindow(fault, window_begin, window_size);
}

} // namespace Libs::Graphics
