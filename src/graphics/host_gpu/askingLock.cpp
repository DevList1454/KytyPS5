// The slow way of the locks that are asked for again and again (regionManager.h's, pageManager.cpp's), past their first 512 pauses. A
// unit of its own: their usual way keeps its shape and its profile, and the clock is read here alone.
// (tests/AskingLockPlain.cpp stands for it in the test programs that link the page manager and the memory tracker alone.)
#include "graphics/host_gpu/pageManager.h"
#include "graphics/host_gpu/regionManager.h"

#include "live-switch.h"
#include "wait-log.h"

#include <algorithm>
#include <chrono>

namespace Libs::Graphics {
namespace {

using Clock = std::chrono::steady_clock;

// One thread's wait at such a lock, from its first time here on.
struct Wait {
	Clock::time_point counted {}, told {}; // (so far)
	Clock::duration   away {};             // the longest at one time without the processor it gave away, since it was told last
	uint32_t          holder = 0;          // who had the lock when it looked last, by the thread's number
	bool              looked = false;      // (KYTY_WAIT_LOG=2: at the holder, once a wait)

	void Begin(Clock::time_point now) { *this = {now, now, {}, 0}; }
	// The lock looks free: counted; and told, once as much has come together that a line is due. (Another thread may be quicker,
	// then the wait goes on: eight that ask at once have it free many times before each has had it.)
	void Free(Clock::time_point now, const char* what) {
		WaitLog::Counted((now - counted).count());
		counted = now;
		if (now - told >= WaitLog::Long) {
			WaitLog::Asked((now - told).count(), away.count(), what, holder);
			counted = told = Clock::now(), away = {}; // (the line's printing isn't waiting)
		}
	}
};

} // namespace

void TrackingSpinLock::AskOn(uint32_t spins) const noexcept {
	if (!WaitLog::Telling()) return YieldCpu();
	thread_local Wait wait;
	const auto        from = Clock::now();
	if (spins == 512) wait.Begin(from);
	if (const auto owner = m_owner.load(std::memory_order_relaxed); owner != 0) wait.holder = owner;
	YieldCpu();
	const auto now = Clock::now();
	wait.away      = std::max(wait.away, now - from);
	if (now - wait.told >= WaitLog::HolderAt && !wait.looked && m_owner.load(std::memory_order_relaxed) != 0)
		wait.looked = true, WaitLog::Holder(m_owner, (now - wait.told).count());
	if (!m_lock.test(std::memory_order_relaxed)) wait.Free(now, TextureCacheLock::Is(this) ? "the texture cache's lock" : "a memory region's lock");
}

void TrackingSpinLock::GiveWay(uint32_t& spins) const noexcept {
	do AskOn(spins++);
	while (Held());
}

// KYTY_PAGE_PATIENCE (page_patience, 200 with the weave, 0 without: at once; live): for so many microseconds of one wait the waiter
// goes on asking, then it gives its processor away. It nearly always has the memory region's lock in its hand here, and a write
// fault the table of mapped memory too, which others and the GPU thread wait for: given away, the processor came back 1.3 ms
// later in a recording (KytyPS5 v3 S408, S414). A holder mostly needs some microseconds for its protections; one that has many to
// give, waits for the address space or has lost its processor itself, longer. (Asked for some four times a second there.)
void AskForPageRegion(const std::atomic_flag& lock, uint32_t spins) noexcept {
	static auto&                   patience = LiveSwitch::FindBase("page_patience");
	thread_local Clock::time_point since {};
	thread_local Wait              wait;
	const auto                     us      = patience.load(std::memory_order_relaxed);
	const bool                     telling = WaitLog::Telling();
	if (us <= 0 && !telling) return TrackingSpinLock::YieldCpu();
	const auto from = Clock::now();
	if (spins == 512) since = from, wait.Begin(from); // (the first time for this lock: the patience isn't begun again within one wait)
	if (from - since < std::chrono::microseconds(us)) {
		for (int i = 0; i < 16; ++i) _mm_pause();
	} else {
		TrackingSpinLock::YieldCpu();
		wait.away = std::max(wait.away, Clock::now() - from);
	}
	if (telling && !lock.test(std::memory_order_relaxed)) wait.Free(Clock::now(), "a page region's lock"); // (who holds such a lock isn't noted)
}

} // namespace Libs::Graphics
