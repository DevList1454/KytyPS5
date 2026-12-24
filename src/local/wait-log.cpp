#include <vulkan/vulkan_core.h>

#include "wait-log.h"

#include "common/threads.h"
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
#include <utility>
#include <vector>
#include <x86intrin.h>

namespace WaitLog {
namespace {

using Clock = std::chrono::steady_clock;

constexpr double Told = 2.0; // ms: a wait that long is a line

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

// Room for one more line of a kind, at most `most` a session; the last says that no more come: a log without them is no log without waits.
struct Lines {
	const char*           kind;
	uint32_t              most;
	std::atomic<uint32_t> told {0};
	bool                  Room() {
		const auto line = told.fetch_add(1, std::memory_order_relaxed);
		if (line == most) std::printf("Wait log: %u lines of %s: no more are told\n", most, kind);
		return line < most;
	}
};
Lines g_memory_lines {"video memory", 200}, g_weave_lines {"the weave's threads", 200};

// A call for video memory over, begun at `begin`: counted where the GPU thread made it, told where it took long.
void Note(Clock::time_point begin, const char* what) {
	const double ms = std::chrono::duration<double, std::milli>(Clock::now() - begin).count();
	if (LiveCensus::g_render) LiveCounters::Add(LiveCounters::VideoMemoryWaitUs, static_cast<uint64_t>(ms * 1000.0));
	if (ms < Told || !g_memory_lines.Room()) return;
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
constexpr size_t   Words      = 40; // (the driver's frames, the allocator's, then the emulator's)
constexpr size_t   MostPlaces = 6;  // (of one standing: those after are counted alone)
constexpr uint32_t MostWaits  = 4000;

using Stack = std::array<uint64_t, Words>;
struct Watched {
	uint64_t                 thread = 0, stack_low = 0, stack_high = 0;
	const std::atomic<bool>* idle = nullptr;
};
struct Place {
	Stack    stack {};
	uint32_t looks = 0;
};

// Whether the thread stood in a call of the system's: its next instruction follows a `syscall`. Else it was at a page fault, ready and
// without a processor, or at work, its count of run time not brought up to date yet.
bool InSystemCall(uint64_t address) {
	uint64_t base = 0;
	if (address < 0x10000 || !LocalPlatform::ModuleOf(reinterpret_cast<const void*>(address), &base, nullptr, 0)) return false;
	const auto* const code = reinterpret_cast<const uint8_t*>(address);
	return code[-2] == 0x0f && code[-1] == 0x05;
}

// A stack as text: each address as its module's name and offset, the innermost first.
std::string Said(const Place& place) {
	std::string said = InSystemCall(place.stack[0]) ? "" : " (in no system call: a page fault, no processor, or at work)";
	for (const auto address: place.stack) {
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
		said += text;
	}
	return said;
}

void Look(Watched watched, double told_ms) {
	LocalPlatform::SetThreadName("Kyty.WaitWatch");
	LocalPlatform::MakeCriticalThread(); // (not itself switched away while it holds the thread it looks at)
	LocalPlatform::PrepareSampling();
	Lines              lines {"the GPU thread's waits", MostWaits};
	std::vector<Place> places; // (of the standing now)
	uint32_t           more = 0;
	places.reserve(MostPlaces);
	Stack stack {};
	// A look: the thread's run time and the clocks then.
	struct At {
		uint64_t          cycles = 0, tsc = 0;
		Clock::time_point time;
	};
	const auto look = [&watched] { return At {LocalPlatform::ThreadCycles(watched.thread), __rdtsc(), Clock::now()}; };
	const auto since = [](const At& from, const At& to) { return std::chrono::duration<double, std::milli>(to.time - from.time).count(); };
	bool was_idle = false;                       // (at the last look: what lies before this one may be the game's silence still)
	At   last = look(), from = last, own = last; // (the last look; the one a standing now is counted from: the last before it, some of it
	                                             // work; and told from: the same, but behind a look that a line has told already)
	for (;;) {
		Common::Thread::SleepMicro(500); // (a look a millisecond; sleep_for's 1 ms makes it two, and a wait of 3 ms may fill none of those)
		const At   before = std::exchange(last, look());
		const bool idle   = watched.idle->load(std::memory_order_relaxed);
		// (Less than a twentieth of the time since the last look: it stood, but for a moment at most.)
		const bool   stood = (last.cycles - before.cycles) * 20 < last.tsc - before.tsc;
		const double ms    = since(from, last);
		if (stood && !idle && !was_idle) {
			if (ms < told_ms / 2) continue; // (from half on. Told only if it lasts)
			stack.fill(0);
			if (!LocalPlatform::SampleThread(watched.thread, watched.stack_low, watched.stack_high, stack.data(), stack.size())) continue;
			if (!places.empty() && places.back().stack == stack) places.back().looks++;
			else if (places.size() < MostPlaces) places.push_back({stack, 1});
			else more++;
			continue;
		}
		bool told = false;
		if (!places.empty()) {
			// What of the time from the look before it to the one after it wasn't on a processor. (The game's silence after it: not the last.)
			const At&    end = idle ? before : last;
			const auto   off = [&](const At& begin) {
				return since(begin, end) * (1.0 - static_cast<double>(end.cycles - begin.cycles) / static_cast<double>(end.tsc - begin.tsc));
			};
			if (off(from) >= told_ms && lines.Room()) {
				told = true;
				std::string said;
				for (const auto& place: places) said += (said.empty() ? "" : "; then, looks " + std::to_string(place.looks) + ", at") + Said(place);
				if (more != 0) said += "; then " + std::to_string(more) + " looks more elsewhere";
				std::printf("[tsc %llu] GPU thread wait %.1f ms, by %.1f ms of looking, %zu place%s, looks %u, at%s%s, unix_ms=%lld\n",
				            static_cast<unsigned long long>(end.tsc), off(own), since(own, end), places.size(), places.size() == 1 ? "" : "s", places.front().looks,
				            said.c_str(), own.tsc != from.tsc ? "; its start may be in the line before" : "", static_cast<long long>(UnixMs()));
				std::fflush(stdout);
			}
			places.clear(), more = 0;
		}
		from     = idle || was_idle ? last : before;
		own      = told ? last : from;
		was_idle = idle;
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

void Weave(int64_t ns, const char* what) noexcept {
	if (Mode() < 1) return;
	LiveCounters::Add(LiveCounters::WeaveHoldWaitUs, static_cast<uint64_t>(ns) / 1000u);
	if (static_cast<double>(ns) < Told * 1e6 || !g_weave_lines.Room()) return;
	std::printf("[tsc %llu] Weave wait %.1f ms on the GPU thread, %s, unix_ms=%lld\n",
	            static_cast<unsigned long long>(__rdtsc()), static_cast<double>(ns) / 1e6, what, static_cast<long long>(UnixMs()));
	std::fflush(stdout);
}

void Watch(uint64_t thread, uint64_t stack_low, uint64_t stack_high, const std::atomic<bool>& idle) {
	const int64_t mode = Mode();
	if (mode < 2) return;
#if defined(_WIN32)
	const Watched watched {thread, stack_low, stack_high, &idle};
	std::thread(Look, watched, static_cast<double>(mode)).detach();
	std::printf("Wait log: the GPU thread looked at once a millisecond, each wait of %lld ms and more told (KYTY_WAIT_LOG)\n", static_cast<long long>(mode));
#else
	(void)thread, (void)stack_low, (void)stack_high, (void)idle;
	std::printf("Wait log: the GPU thread's waits aren't told on this system (KYTY_WAIT_LOG=%lld)\n", static_cast<long long>(mode));
#endif
	std::fflush(stdout);
}

} // namespace WaitLog
