// The slow way of the locks that ask again and again (regionManager.h), past their first 512 pauses. A unit of its own: lock() keeps
// its shape and its profile, and the clock is read here alone.
#include "graphics/host_gpu/regionManager.h"

#include "wait-log.h"

#include <chrono>

namespace Libs::Graphics {

void TrackingSpinLock::AskOn(uint32_t spins) const noexcept {
	using Clock = std::chrono::steady_clock;
	thread_local Clock::time_point since {};
	thread_local uint32_t          holder = 0; // (the last seen, by its thread's number)
	if (!WaitLog::Telling()) return YieldCpu();
	if (spins == 512) since = Clock::now(), holder = 0; // (this wait's first time here)
	if (const auto owner = m_owner.load(std::memory_order_relaxed); owner != 0) holder = owner;
	YieldCpu();
	if (m_lock.test(std::memory_order_relaxed)) return;
	// (Free, as far as this thread can see: the wait is over. If another is quicker, what follows is a wait of its own.)
	const auto now = Clock::now();
	WaitLog::Asked((now - since).count(), TextureCacheLock::Is(this) ? "the texture cache's lock" : "a memory region's lock", holder);
	since = now;
}

void TrackingSpinLock::GiveWay() const noexcept {
	uint32_t spins = 512;
	do AskOn(spins++);
	while (Held());
}

} // namespace Libs::Graphics
