#include <vulkan/vulkan_core.h>

#include "spare-block.h"

#include "live-census.h"
#include "live-counters.h"
#include "live-switch.h"
#include "local-platform.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <utility>

namespace SpareBlock {

// One keeper for the allocator's own blocks, one for those of the small things' pool (KYTY_SMALL_BLOCKS): the same code, a thread, a stock
// and a figure each. The allocator's calls come to the small one's first, which hands on whatever isn't of its size: so a request that is
// refused has both give back what they hold. Neither fetches beside the other (the driver serves one at a time): each says that it is about
// to, then looks whether the other has said so, and lets it be then. Nor does the small one for a while after the other was refused one.
static std::atomic<bool> g_pool {false}; // (that pool is there: until then its keeper hands everything on)
namespace Large {
static bool Fetches() noexcept;
}
namespace Small {
static bool Fetches() noexcept;
}
namespace Large {
constexpr auto Quiet = std::chrono::milliseconds(100); // (after anybody's last call for video memory)
static bool    Wanted() { return true; }
static bool    OtherFetches() { return Small::Fetches(); }
static int64_t OtherRefusal() { return 0; }
#include "spare-keeper.inc"
} // namespace Large
namespace Small {
constexpr auto Quiet = std::chrono::milliseconds(130);
static bool    Wanted() { return g_pool.load(std::memory_order_relaxed); }
static bool    OtherFetches() { return Large::Fetches(); }
static int64_t OtherRefusal() { return Large::Refusal(); }
#include "spare-keeper.inc"
} // namespace Small

static bool g_one = false, g_two = false; // (which of them were started)

PFN_vkAllocateMemory Start(const Driver& driver, const VkPhysicalDeviceMemoryProperties& types, uint64_t block, uint64_t small_block, void (*refresh)()) {
	const auto large = Large::Start(driver, types, block, refresh);
	g_one            = large != nullptr;
	if (large == nullptr || small_block == 0) return large;
	const auto both  = Small::Start({large, Large::FreeCall(), driver.device}, types, small_block, refresh);
	g_two            = both != nullptr;
	return g_two ? both : large;
}

void SmallPoolThere() noexcept {
	g_pool.store(true, std::memory_order_relaxed);
}

PFN_vkFreeMemory FreeCall() noexcept {
	return g_two ? Small::FreeCall() : Large::FreeCall();
}

static void Tell() {
	std::printf("Spare block: %llu made, %llu kept, %llu handed over (the GPU thread waited %.1f ms for them), %llu times none was there\n",
	     static_cast<unsigned long long>(LiveCounters::Value(LiveCounters::SpareBlockMade)), static_cast<unsigned long long>(LiveCounters::Value(LiveCounters::SpareBlockKept)), static_cast<unsigned long long>(LiveCounters::Value(LiveCounters::SpareBlockUsed)),
	     static_cast<double>(LiveCounters::Value(LiveCounters::SpareBlockWaitUs)) / 1000.0, static_cast<unsigned long long>(LiveCounters::Value(LiveCounters::SpareBlockMissed)));
	std::fflush(stdout);
}

void Stop() {
	if (!std::exchange(g_one, false)) return;
	Small::Stop(); // (first: it gives back through the other)
	Large::Stop();
	g_pool = false;
	Tell();
}

void End() {
	if (g_one) Large::Leave();
	if (g_two) Small::Leave();
	const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(1);
	while (((g_one && !Large::Left()) || (g_two && !Small::Left())) && std::chrono::steady_clock::now() < until) std::this_thread::sleep_for(std::chrono::milliseconds(1));
	if (g_one) Tell();
}

// (The small one is told what the large one holds as in use: so both together stay as far under the line as each asks for. Told so of each
// other, both let go of all they hold.)
void AtFlip(uint64_t used, uint64_t line) noexcept {
	Large::AtFlip(used, line);
	Small::AtFlip(used == 0 ? 0 : used + Large::Held(), line);
}

uint64_t Held() noexcept {
	return Large::Held() + Small::Held();
}

} // namespace SpareBlock
