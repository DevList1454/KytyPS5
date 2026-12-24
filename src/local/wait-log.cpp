#include <vulkan/vulkan_core.h>

#include "wait-log.h"

#include "live-census.h"
#include "live-counters.h"
#include "live-switch.h"
#include "local-platform.h"

#include <array>
#include <chrono>
#include <cstdio>
#include <string>
#include <string_view>
#include <thread>
#include <x86intrin.h>

namespace WaitLog {
namespace {

using Clock = std::chrono::steady_clock;

constexpr double   Told      = 2.0; // ms: a call for video memory that long is a line
constexpr uint32_t MostLines = 200; // (of each kind, a session)

PFN_vkAllocateMemory             g_allocate = nullptr;
PFN_vkFreeMemory                 g_free     = nullptr;
VkPhysicalDeviceMemoryProperties g_types {};

int64_t Mode() {
	static const int64_t mode = LiveSwitch::AtStart("wait_log");
	return mode;
}

int64_t UnixMs() {
	return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

// A call for video memory over, begun at `begin`: counted where the GPU thread made it, told where it took long.
void Note(Clock::time_point begin, const char* what) {
	const double ms = std::chrono::duration<double, std::milli>(Clock::now() - begin).count();
	if (LiveCensus::g_render) LiveCounters::Add(LiveCounters::VideoMemoryWaitUs, static_cast<uint64_t>(ms * 1000.0));
	static std::atomic<uint32_t> lines {0};
	if (ms < Told || lines.fetch_add(1, std::memory_order_relaxed) >= MostLines) return;
	char thread[32] = "the GPU thread";
	if (!LiveCensus::g_render) std::snprintf(thread, sizeof(thread), "thread %u", LocalPlatform::ThreadId());
	std::printf("[tsc %llu] Video memory wait %.1f ms on %s: %s, unix_ms=%lld\n", static_cast<unsigned long long>(__rdtsc()), ms, thread,
	            what, static_cast<long long>(UnixMs()));
	std::fflush(stdout);
}

VKAPI_ATTR VkResult VKAPI_CALL TimedAllocate(VkDevice device, const VkMemoryAllocateInfo* info, const VkAllocationCallbacks* callbacks,
                                             VkDeviceMemory* memory) {
	const auto begin  = Clock::now();
	const auto result = g_allocate(device, info, callbacks, memory);
	bool       own    = false; // (one buffer's or image's: VMA says so to the driver)
	for (const auto* next = static_cast<const VkBaseInStructure*>(info->pNext); next != nullptr; next = next->pNext)
		own |= next->sType == VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO;
	const auto flags = info->memoryTypeIndex < g_types.memoryTypeCount ? g_types.memoryTypes[info->memoryTypeIndex].propertyFlags : 0u;
	char       what[128];
	std::snprintf(what, sizeof(what), "%.1f MiB %s, %s (type %u: %s%s)", static_cast<double>(info->allocationSize) / (1024.0 * 1024.0),
	              result == VK_SUCCESS ? "taken" : "refused", own ? "one buffer's or image's own" : "a block of many", info->memoryTypeIndex,
	              (flags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) != 0u ? "the card's" : "the PC's",
	              (flags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) != 0u ? ", the processor sees it" : "");
	Note(begin, what);
	return result;
}

VKAPI_ATTR void VKAPI_CALL TimedFree(VkDevice device, VkDeviceMemory memory, const VkAllocationCallbacks* callbacks) {
	const auto begin = Clock::now();
	g_free(device, memory, callbacks);
	Note(begin, "a block given back");
}

#if defined(_WIN32)
constexpr size_t Words = 40; // (the driver's frames, the allocator's, then the emulator's)

struct Watched {
	uint64_t                    thread = 0, stack_low = 0, stack_high = 0;
	const std::atomic<int64_t>* idle_since = nullptr;
};

// Whether the thread stood in a call of the system's: its next instruction follows a `syscall`. Else it was at work, its count of run
// time not brought up to date yet, or ready and without a processor.
bool InSystemCall(uint64_t address) {
	uint64_t base = 0;
	if (address < 0x10000 || !LocalPlatform::ModuleOf(reinterpret_cast<const void*>(address), &base, nullptr, 0)) return false;
	const auto* const code = reinterpret_cast<const uint8_t*>(address);
	return code[-2] == 0x0f && code[-1] == 0x05;
}

// Where a stack stood: each address as its module's name and offset, the innermost first.
std::string Place(const std::array<uint64_t, Words>& stack) {
	std::string place;
	for (const auto address: stack) {
		if (address == 0) break;
		uint64_t base = 0;
		char     path[260] {}, text[300];
		if (LocalPlatform::ModuleOf(reinterpret_cast<const void*>(address), &base, path, sizeof(path))) {
			std::string_view name = path;
			name                  = name.substr(name.find_last_of("\\/") + 1);
			name                  = name.substr(0, name.find_last_of('.'));
			std::snprintf(text, sizeof(text), " %.*s+%llx", static_cast<int>(name.size()), name.data(), static_cast<unsigned long long>(address - base));
		} else {
			std::snprintf(text, sizeof(text), " %llx", static_cast<unsigned long long>(address));
		}
		place += text;
	}
	return place;
}

void Look(Watched watched, double told_ms) {
	LocalPlatform::SetThreadName("Kyty.WaitWatch");
	LocalPlatform::MakeCriticalThread(); // (not itself switched away while it holds the thread it looks at)
	LocalPlatform::PrepareSampling();
	std::array<uint64_t, Words> stack {};
	bool                        taken = false;
	uint32_t                    lines = 0;
	uint64_t                    cycles = LocalPlatform::ThreadCycles(watched.thread), tsc = __rdtsc(); // (at the last look)
	uint64_t                    ran_cycles = cycles, ran_tsc = tsc;                                   // (at the last one it had run by)
	auto                        ran = Clock::now();
	while (lines < MostLines) {
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
		const uint64_t now_cycles = LocalPlatform::ThreadCycles(watched.thread), now_tsc = __rdtsc();
		const auto     now  = Clock::now();
		const bool     idle = watched.idle_since->load(std::memory_order_relaxed) != 0;
		// (Less than a twentieth of the time since the last look: it stood, but for a moment at most.)
		const bool stood = (now_cycles - cycles) * 20 < now_tsc - tsc;
		cycles = now_cycles, tsc = now_tsc;
		const double ms = std::chrono::duration<double, std::milli>(now - ran).count();
		if (stood && !idle) {
			if (!taken && ms >= told_ms / 2) { // (early: two looks may lie 2 ms apart. Told only if it lasts)
				stack.fill(0);
				taken = LocalPlatform::SampleThread(watched.thread, watched.stack_low, watched.stack_high, stack.data(), stack.size());
			}
			continue;
		}
		if (taken) {
			// What of the time since it was last seen to run it wasn't on a processor.
			const double off = ms * (1.0 - static_cast<double>(now_cycles - ran_cycles) / static_cast<double>(now_tsc - ran_tsc));
			taken = false;
			if (off >= told_ms) {
				lines++;
				std::printf("[tsc %llu] GPU thread %s %.1f ms, by %.1f ms of looking, at%s, unix_ms=%lld\n", static_cast<unsigned long long>(now_tsc),
				            InSystemCall(stack[0]) ? "wait" : "without a processor, or at work:", off, ms, Place(stack).c_str(),
				            static_cast<long long>(UnixMs()));
				std::fflush(stdout);
			}
		}
		ran = now, ran_cycles = now_cycles, ran_tsc = now_tsc;
	}
}
#endif

} // namespace

PFN_vkAllocateMemory Allocate(PFN_vkAllocateMemory real, const VkPhysicalDeviceMemoryProperties& types) {
	if (Mode() < 1 || real == nullptr) return nullptr;
	g_types    = types;
	g_allocate = real;
	return TimedAllocate;
}

PFN_vkFreeMemory Free(PFN_vkFreeMemory real) {
	if (Mode() < 1 || real == nullptr) return nullptr;
	g_free = real;
	return TimedFree;
}

void Watch(uint64_t thread, uint64_t stack_low, uint64_t stack_high, const std::atomic<int64_t>& idle_since) {
	const int64_t mode = Mode();
	if (mode < 2) return;
#if defined(_WIN32)
	const Watched watched {thread, stack_low, stack_high, &idle_since};
	std::thread(Look, watched, static_cast<double>(mode)).detach();
	std::printf("Wait log: the GPU thread looked at once a millisecond, each wait of %lld ms and more told (KYTY_WAIT_LOG)\n", static_cast<long long>(mode));
#else
	(void)thread, (void)stack_low, (void)stack_high, (void)idle_since;
	std::printf("Wait log: the GPU thread's waits aren't told on this system (KYTY_WAIT_LOG=%lld)\n", static_cast<long long>(mode));
#endif
	std::fflush(stdout);
}

} // namespace WaitLog
