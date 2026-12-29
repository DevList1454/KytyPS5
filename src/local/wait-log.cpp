#include <vulkan/vulkan_core.h>

#include "wait-log.h"

#include "common/threads.h"
#include "live-census.h"
#include "live-counters.h"
#include "live-switch.h"
#include "local-platform.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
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
Lines g_memory_lines {"video memory", 200}, g_weave_lines {"the weave's threads", 200}, g_lock_lines {"the GPU thread's locks", 200}, g_other_lock_lines {"other threads' locks", 200};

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

// What each piece of the driver's memory the allocator has is, by its handle: a call that gives one back has nothing but that.
struct Kind {
	uint64_t size = 0;
	uint32_t type = 0;
	bool     own  = false; // (one buffer's or image's: VMA says so to the driver. Not for a piece's own, KYTY_BUFFER_PIECES: many buffers')
};
std::mutex                                g_kinds_mutex;
std::unordered_map<VkDeviceMemory, Kind>& g_kinds = *new std::unordered_map<VkDeviceMemory, Kind>; // (the allocator goes late)

void Describe(char (&what)[128], const Kind& kind, const char* done) {
	const auto flags = kind.type < g_types.memoryTypeCount ? g_types.memoryTypes[kind.type].propertyFlags : 0u;
	std::snprintf(what, sizeof(what), "%.1f MiB %s, %s (type %u: %s%s)", static_cast<double>(kind.size) / (1024.0 * 1024.0), done,
	              kind.own ? "one buffer's or image's own" : "a block of many", kind.type, (flags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) != 0u ? "the card's" : "the PC's",
	              (flags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) != 0u ? ", the processor sees it" : "");
}

VKAPI_ATTR VkResult VKAPI_CALL TimedAllocate(VkDevice device, const VkMemoryAllocateInfo* info, const VkAllocationCallbacks* callbacks,
                                             VkDeviceMemory* memory) {
	const auto begin  = Clock::now();
	const auto result = g_allocate(device, info, callbacks, memory);
	Kind       kind {info->allocationSize, info->memoryTypeIndex};
	for (const auto* next = static_cast<const VkBaseInStructure*>(info->pNext); next != nullptr; next = next->pNext)
		kind.own |= next->sType == VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO;
	char what[128];
	Describe(what, kind, result == VK_SUCCESS ? "taken" : "refused");
	Note(begin, what);
	if (result == VK_SUCCESS) {
		const std::scoped_lock lock(g_kinds_mutex);
		g_kinds[*memory] = kind;
	}
	return result;
}

VKAPI_ATTR void VKAPI_CALL TimedFree(VkDevice device, VkDeviceMemory memory, const VkAllocationCallbacks* callbacks) {
	Kind kind;
	{
		const std::scoped_lock lock(g_kinds_mutex); // (before the driver has it back and may give its handle to another)
		if (const auto found = g_kinds.find(memory); found != g_kinds.end()) kind = found->second, g_kinds.erase(found);
	}
	const auto begin = Clock::now();
	g_free(device, memory, callbacks);
	char what[128];
	Describe(what, kind, "given back");
	Note(begin, what);
}

#if defined(_WIN32)
constexpr size_t   Words      = 40; // (the driver's frames, the allocator's, then the emulator's)
constexpr size_t   MostPlaces = 6;  // (of one standing: those after are counted alone)
constexpr uint32_t MostWaits  = 4000;

using Stack = std::array<uint64_t, Words>;
struct Watched {
	uint64_t                 thread = 0, stack_low = 0, stack_high = 0;
	const std::atomic<bool>* idle = nullptr;
	const int64_t* idle_ns        = nullptr; // (that thread's own count: read whole, as it stands)
	int64_t (*last_flip)()        = nullptr;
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
std::string Said(const Place& place, bool places_only = false) {
	std::string said = places_only || InSystemCall(place.stack[0]) ? "" : " (in no system call: a page fault, no processor, or at work)";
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

// Where the GPU thread was in a frame of 20 ms and more, from its 20th ms on: its looks by the innermost two calls made in the
// emulator's own module (their return addresses: at work, the instruction itself is another at each look), the most frequent first.
class LongFrame {
public:
	static constexpr double From = 20.0, Every = 2.0; // ms (a look a millisecond made such a frame 3.6 % longer at the desk)

	LongFrame() { (void)LocalPlatform::ModuleOf(reinterpret_cast<const void*>(&UnixMs), &m_exe, nullptr, 0); }
	void Add(const Stack& stack) {
		std::array<uint64_t, 2> own {};
		size_t                  found = 0;
		for (size_t i = 1; i < stack.size() && found < own.size(); ++i) {
			const auto address = stack[i];
			if (address == 0) break;
			if (uint64_t base = 0; LocalPlatform::ModuleOf(reinterpret_cast<const void*>(address), &base, nullptr, 0) && base == m_exe) own[found++] = address;
		}
		m_looks++;
		for (auto& spot: m_spots)
			if (spot.own == own) {
				spot.place.looks++;
				return;
			}
		if (m_spots.size() < Most) m_spots.push_back({own, {stack, 1}});
	}
	// The frame is over (`ended`, the flip's time): told and forgotten.
	void End(int64_t ended) {
		if (m_looks == 0) return;
		if (m_lines.Room()) {
			std::ranges::stable_sort(m_spots, [](const Spot& a, const Spot& b) { return a.place.looks > b.place.looks; });
			std::string said;
			uint32_t    told = 0;
			for (size_t i = 0; i < std::min(m_spots.size(), Told); ++i) {
				auto place = m_spots[i].place;
				std::fill(place.stack.begin() + Deep, place.stack.end(), 0);
				said += (i == 0 ? " " : "; ") + std::to_string(place.looks) + " at" + Said(place, true);
				told += place.looks;
			}
			std::printf("[tsc %llu] GPU thread long frame, %u looks from its 20th ms on:%s; %u elsewhere, flip_ns=%lld, unix_ms=%lld\n",
			            static_cast<unsigned long long>(__rdtsc()), m_looks, said.c_str(), m_looks - told, static_cast<long long>(ended),
			            static_cast<long long>(UnixMs()));
			std::fflush(stdout);
		}
		m_spots.clear();
		m_looks = 0;
	}

private:
	static constexpr size_t Most = 64, Told = 8, Deep = 14;
	struct Spot {
		std::array<uint64_t, 2> own {};
		Place                   place;
	};
	std::vector<Spot> m_spots;
	uint32_t          m_looks = 0;
	uint64_t          m_exe   = 0;
	Lines             m_lines {"the GPU thread's long frames", 1000};
};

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
	LongFrame long_frame;
	int64_t   frame = 0, idle_then = 0; // (the flip it began with, and what the thread had waited for the game by then)
	bool      over  = false;            // (a long frame ended since the last look)
	At        looked;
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
		// (A frame already long: where the thread is, at work or not.)
		const int64_t flip = watched.last_flip != nullptr ? watched.last_flip() : 0;
		const int64_t idled = watched.idle_ns != nullptr ? __atomic_load_n(watched.idle_ns, __ATOMIC_RELAXED) : 0;
		if (over) long_frame.End(frame), over = false; // (a look later: the GPU thread's own line of that frame is printed piece by piece)
		if (flip != frame) frame = flip, idle_then = idled, over = true;
		if (flip != 0 && !idle && static_cast<double>(last.time.time_since_epoch().count() - flip - (idled - idle_then)) >= LongFrame::From * 1e6 &&
		    since(looked, last) >= LongFrame::Every - 0.3) {
			looked = last;
			stack.fill(0);
			if (LocalPlatform::SampleThread(watched.thread, watched.stack_low, watched.stack_high, stack.data(), stack.size())) long_frame.Add(stack);
		}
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

bool Telling() noexcept {
	return Mode() >= 1;
}

void Counted(int64_t ns) noexcept {
	if (Mode() >= 1 && LiveCensus::g_render) LiveCounters::Add(LiveCounters::LockWaitUs, static_cast<uint64_t>(ns) / 1000u);
}

void Asked(int64_t ns, int64_t away, const char* what, uint32_t holder) noexcept {
	const bool drawing = LiveCensus::g_render;
	if (Mode() < 1 || ns < Long.count() || !(drawing ? g_lock_lines : g_other_lock_lines).Room()) return;
	char thread[32] = "the GPU thread", who[64] = "", gone[96] = "";
	if (!drawing) std::snprintf(thread, sizeof(thread), "thread %u", LocalPlatform::ThreadId());
	if (away * 10 > ns) std::snprintf(gone, sizeof(gone), "; %.1f of it at one time without the processor it gave away", static_cast<double>(away) / 1e6);
	if (holder != 0) std::snprintf(who, sizeof(who), "; thread %u had it %s", holder, away * 2 > ns ? "before that" : "last");
	std::printf("[tsc %llu] Lock wait %.1f ms on %s, for %s%s%s, unix_ms=%lld\n", static_cast<unsigned long long>(__rdtsc()),
	            static_cast<double>(ns) / 1e6, thread, what, gone, who, static_cast<long long>(UnixMs()));
	std::fflush(stdout);
}

void Holder(const std::atomic<uint32_t>& owner, int64_t ns) noexcept {
#if defined(_WIN32)
	const uint32_t holder = owner.load(std::memory_order_relaxed);
	if (Mode() < 2 || holder == 0 || holder == LocalPlatform::ThreadId()) return;
	static std::atomic<int64_t> last {0};
	const int64_t               now  = Clock::now().time_since_epoch().count();
	int64_t                     then = last.load(std::memory_order_relaxed);
	static Lines                lines {"the locks' holders", 400};
	if (now - then < 5'000'000 || !last.compare_exchange_strong(then, now, std::memory_order_relaxed) || !lines.Room()) return;
	const uint64_t thread = LocalPlatform::OpenThreadForSampling(holder);
	if (thread == 0) return;
	Place      place;
	const bool got   = LocalPlatform::SampleThread(thread, 0, 0, place.stack.data(), place.stack.size());
	const bool still = owner.load(std::memory_order_relaxed) == holder; // (let go meanwhile, its stack may be from after that; let go and
	                                                                            // taken again isn't told from kept)
	LocalPlatform::CloseThreadForSampling(thread);
	std::printf("[tsc %llu] Lock holder: thread %u, %.1f ms into a wait of thread %u for it, %s, at%s, unix_ms=%lld\n", static_cast<unsigned long long>(__rdtsc()),
	            holder, static_cast<double>(ns) / 1e6, LocalPlatform::ThreadId(), still ? "had it still" : "had let go of it by then", got ? Said(place).c_str() : " (not seen)",
	            static_cast<long long>(UnixMs()));
	std::fflush(stdout);
#else
	(void)owner, (void)ns;
#endif
}

void Taken::Wait(const char* what) {
	const auto begin = Clock::now();
	m_mutex.lock();
	m_waited = std::max<int64_t>((Clock::now() - begin).count(), 1), m_what = what;
	Counted(m_waited);
}
void Taken::Tell() const { Asked(m_waited, 0, m_what, 0); }

void Watch(uint64_t thread, uint64_t stack_low, uint64_t stack_high, const std::atomic<bool>& idle, const int64_t* idle_ns, int64_t (*last_flip)()) {
	const int64_t mode = Mode();
	if (mode < 2) return;
#if defined(_WIN32)
	const Watched watched {thread, stack_low, stack_high, &idle, idle_ns, last_flip};
	std::thread(Look, watched, static_cast<double>(mode)).detach();
	std::printf("Wait log: the GPU thread looked at once a millisecond, each wait of %lld ms and more told (KYTY_WAIT_LOG)\n", static_cast<long long>(mode));
#else
	(void)thread, (void)stack_low, (void)stack_high, (void)idle, (void)idle_ns, (void)last_flip;
	std::printf("Wait log: the GPU thread's waits aren't told on this system (KYTY_WAIT_LOG=%lld)\n", static_cast<long long>(mode));
#endif
	std::fflush(stdout);
}

} // namespace WaitLog
