// The keeper of spare blocks of one size (spare-block.cpp, which has this once for each size, in a namespace of its own, with Quiet).
namespace {

using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

constexpr auto     Flipping = 50ms;                   // (the last flip no older: the game is shown, not held at a load)
constexpr auto     Look     = 25ms;                   // (while a spare is wanted: whether it may be fetched)
constexpr auto     Watch    = 250ms;                  // (while there is one: whether its room is needed)
constexpr auto     Refused  = 30s;                    // (no spare after the driver refused somebody memory)
constexpr uint64_t RoomMade = uint64_t {1024} << 20u; // (under the line, beside the spare: made; kept)
constexpr uint64_t RoomKept = uint64_t {512} << 20u;
constexpr int64_t  Dear     = 1'000'000;              // ns: a fetch that takes the GPU thread so long is worth a spare
constexpr uint32_t Most     = 8;                      // held at once, whatever the switch says

// Who has the spare's handle: nobody has one; its thread is at the driver for it; it lies ready; somebody is taking it out.
enum State : uint32_t { None, Fetching, Ready, Leaving };

Driver                           g_driver;
VkPhysicalDeviceMemoryProperties g_types {};
uint64_t                         g_block      = 0;
void (*g_refresh)()                           = nullptr;
std::atomic<int64_t>*            g_on         = nullptr;
std::atomic<uint32_t>            g_state {None};
VkDeviceMemory                   g_memory     = VK_NULL_HANDLE; // (Ready, and Leaving: whoever set that)
std::atomic<uint32_t>            g_type {UINT32_MAX};           // the memory type of the block the GPU thread asked for last; none yet
std::atomic<uint32_t>            g_spare_type {UINT32_MAX};     // the spare's own (set before it is fetched)
std::atomic<bool>                g_dear {false};
std::atomic<int64_t>             g_last_call {0}, g_last_refusal {0}, g_last_flip {0}; // steady-clock ns
std::atomic<uint64_t>            g_used {0}, g_line {0}, g_held {0};
// When the driver's figure is to be read again (steady-clock ns; 0: not): at once after a block came or went between the allocator and here,
// and a look after every call for memory (Call).
std::atomic<int64_t>             g_due {0};
// Blocks given back to the driver from here so far: who was refused memory asks again if any went since it asked.
std::atomic<uint64_t>            g_gone {0};
// The calls for memory and to give it back: the allocator's, of any size and on any thread, whoever answers them, and this unit's own to
// the driver; when the last one returned (steady-clock ns). After each the driver's figure is read again.
std::atomic<uint64_t>            g_begun {0}, g_ended {0};
std::atomic<int64_t>             g_returned {0};
void Wake();
struct Call {
	Call() { g_begun.fetch_add(1, std::memory_order_release); }
	~Call();
};
std::atomic<bool>                g_over {false};  // (Stop or End has begun: nothing is kept any more)
std::atomic<bool>                g_left {false};  // (the thread is through)
// The blocks of such a kind the allocator has, by handle, with their type; and those it gave back that are kept, the last one first out.
struct Stock {
	std::mutex                                   mutex; // (held for a look or a move, no call under it)
	std::unordered_map<VkDeviceMemory, uint32_t> out;
	std::array<std::pair<VkDeviceMemory, uint32_t>, Most> kept {};
	uint32_t                                     count = 0, leaving = 0; // (leaving: taken out, not yet the driver's again)
};
Stock&                           g_stock = *new Stock; // (never freed, as those below)
// (Never freed, as the thread's object: a program may end while it sleeps in them, and glibc's pthread_cond_destroy waits for a waiter.)
std::mutex&                      g_mutex = *new std::mutex; // (g_stop's, and the sleep's)
std::condition_variable&         g_wake  = *new std::condition_variable;
bool                             g_stop = false, g_news = false;
std::thread*                     g_thread = nullptr; // (never freed while it runs: a program that ends without Stop ends with it running)

int64_t Now() {
	return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch()).count();
}
double Ms(int64_t ns) {
	return static_cast<double>(ns) / 1e6;
}
long long UnixMs() {
	return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}
bool On() {
	return g_on->load(std::memory_order_relaxed) != 0;
}
// How many may be held, the one fetched ahead among them.
uint32_t Limit() {
	return static_cast<uint32_t>(std::clamp<int64_t>(g_on->load(std::memory_order_relaxed), 0, Most));
}
uint32_t Kept() {
	const std::scoped_lock lock(g_stock.mutex);
	return g_stock.count;
}
uint32_t Ahead() {
	return g_state.load(std::memory_order_acquire) != None ? 1u : 0u;
}
// Those held now, the stock's lock held: kept, on their way back to the driver, and the one fetched ahead (on its way in or out too).
uint32_t HeldLocked() {
	return g_stock.count + g_stock.leaving + Ahead();
}
uint32_t HeldNow() {
	const std::scoped_lock lock(g_stock.mutex);
	return HeldLocked();
}
// The driver's figure to be read again a look from now, unless it is due already: whether it wasn't.
bool ReadLater(int64_t now) {
	int64_t none = 0;
	return g_due.compare_exchange_strong(none, now + std::chrono::nanoseconds(Look).count());
}
Call::~Call() {
	const auto now = Now();
	g_returned.store(now); // (this and the look at g_due in one order for all with Main's: it is due already and that reading sees this, or it is made due)
	g_ended.fetch_add(1, std::memory_order_release);
	if (ReadLater(now)) Wake();
}

// The driver's figure read again, on this unit's thread. The allocator adds up what came and went since, but it books a block before it
// asks for it, and one refused or given back only once the call has returned: read in between, here or by the allocator itself (every 30
// of its operations), its figure is that block wrong until the next reading. So the last one is a look after the last call returned.
void Refresh() {
	const auto from = Now() - std::chrono::nanoseconds(Look).count();
	g_refresh();
	if (g_returned.load() >= from) (void)ReadLater(Now());
}

std::atomic<uint32_t> g_lines {0}; // (of all kinds: a counter in the function would be one for each kind)
template <typename... Args>
void Line(const char* format, Args... args) {
	const auto line = g_lines.fetch_add(1, std::memory_order_relaxed);
	if (line >= 400) return;
	std::printf(format, args...);
	if (line == 399) std::printf("Spare block: no more lines like these (400 so far); the counters go on\n");
	std::fflush(stdout);
}

// Whether the caches leave room for so many blocks, `under` their line beside them.
bool Room(uint64_t blocks, uint64_t under) {
	const auto used = g_used.load(std::memory_order_relaxed);
	return used != 0 && used + blocks * g_block + under <= g_line.load(std::memory_order_relaxed);
}

void Wake() {
	{
		const std::scoped_lock lock(g_mutex);
		g_news = true;
	}
	g_wake.notify_one();
}

// The request is for a block of many as the allocator makes them: its size, the card's own memory which the processor doesn't see,
// and nothing said with it but that buffers in it may have addresses.
bool ForABlock(const VkMemoryAllocateInfo& info, const VkAllocationCallbacks* callbacks) {
	if (info.allocationSize != g_block || !Wanted() || callbacks != nullptr || info.memoryTypeIndex >= g_types.memoryTypeCount) return false;
	const auto flags = g_types.memoryTypes[info.memoryTypeIndex].propertyFlags;
	if ((flags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) == 0 || (flags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) != 0) return false;
	const auto* next = static_cast<const VkMemoryAllocateFlagsInfo*>(info.pNext);
	return next != nullptr && next->sType == VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO && next->pNext == nullptr &&
	       next->flags == VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT;
}

// The driver asked for a block as ForABlock knows it.
VkResult Fetch(uint32_t type, VkDeviceMemory* memory) {
	const Call call;
	VkMemoryAllocateFlagsInfo flags {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO};
	flags.flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT;
	VkMemoryAllocateInfo info {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
	info.pNext           = &flags;
	info.allocationSize  = g_block;
	info.memoryTypeIndex = type;
	return g_driver.allocate(g_driver.device, &info, nullptr, memory);
}

void Set(State state) {
	g_state.store(state, std::memory_order_release);
	g_state.notify_all();
}

// The spare taken out, by whoever is first; null where there is none, or none of that type. One under way is waited for. Leaving
// after it: whoever has it says when it is gone (Set None).
VkDeviceMemory TakeOut(uint32_t type) {
	for (;;) {
		uint32_t state = g_state.load(std::memory_order_acquire);
		if (state == None) return VK_NULL_HANDLE;
		if (state != Ready) {
			g_state.wait(state, std::memory_order_acquire);
			continue;
		}
		if (!g_state.compare_exchange_strong(state, Leaving, std::memory_order_acq_rel)) continue;
		// (Its type is written before it is fetched and stands until it is gone: asked here, not before the wait.)
		if (type != UINT32_MAX && type != g_spare_type.load(std::memory_order_relaxed)) {
			Set(Ready);
			return VK_NULL_HANDLE;
		}
		return std::exchange(g_memory, VK_NULL_HANDLE);
	}
}

// The spare back to the driver, whoever asks: true where there was one; also where another gave it back while this one waited, or took
// it, or its fetch was refused (then the caller asks the driver once for nothing).
bool GiveBack(const char* why) {
	if (g_state.load(std::memory_order_acquire) == None) return false;
	const auto memory = TakeOut(UINT32_MAX);
	if (memory == VK_NULL_HANDLE) return true;
	const auto begin = Now();
	{
		const Call call;
		g_driver.free(g_driver.device, memory, nullptr);
	}
	g_gone.fetch_add(1, std::memory_order_release);
	Set(None); // (not before: its thread takes it out of the caches' figure then)
	Wake();
	Line("Spare block: given back in %.1f ms: %s, unix_ms=%lld\n", Ms(Now() - begin), why, UnixMs());
	return true;
}

// A kept one of that type taken; null: none.
VkDeviceMemory TakeKept(uint32_t type) {
	const std::scoped_lock lock(g_stock.mutex);
	for (uint32_t i = g_stock.count; i-- > 0;) {
		if (g_stock.kept[i].second != type) continue;
		const auto memory = g_stock.kept[i].first;
		std::copy(g_stock.kept.begin() + i + 1, g_stock.kept.begin() + g_stock.count, g_stock.kept.begin() + i);
		g_stock.count--;
		return memory;
	}
	return VK_NULL_HANDLE;
}

// So many of the kept ones back to the driver, those of another type than `type` first, or `only` those (UINT32_MAX: any), while more than
// `leave` are there: how many went. (So many at the most: one kept meanwhile stays. And not below `leave`: one taken meanwhile counts.)
uint32_t GiveBackKept(uint32_t many, uint32_t leave, uint32_t type, const char* why, bool only = false) {
	uint32_t gone = 0;
	for (; gone < many; ++gone) {
		VkDeviceMemory memory = VK_NULL_HANDLE;
		{
			const std::scoped_lock lock(g_stock.mutex);
			if (g_stock.count <= leave) break;
			const auto end   = g_stock.kept.begin() + g_stock.count;
			const auto other = std::find_if(g_stock.kept.begin(), end, [&](const auto& kept) { return type != UINT32_MAX && kept.second != type; });
			const auto which = other != end || only ? other : g_stock.kept.begin();
			if (which == end) break;
			memory = which->first;
			std::copy(which + 1, end, which);
			g_stock.count--;
			g_stock.leaving++; // (the card's until the driver has it: in the caches' figure of those held, and waited for below)
		}
		const auto begin = Now();
		{
			const Call call;
			g_driver.free(g_driver.device, memory, nullptr);
		}
		{
			const std::scoped_lock lock(g_stock.mutex);
			g_stock.leaving--;
			g_gone.fetch_add(1, std::memory_order_release);
		}
		g_gone.notify_all();
		Wake();
		Line("Spare block: a kept one given back in %.1f ms: %s, unix_ms=%lld\n", Ms(Now() - begin), why, UnixMs());
	}
	return gone;
}

// Those another thread is giving back waited for.
void AwaitLeaving() {
	for (;;) {
		const auto gone = g_gone.load(std::memory_order_acquire);
		{
			const std::scoped_lock lock(g_stock.mutex);
			if (g_stock.leaving == 0) return;
		}
		g_gone.wait(gone, std::memory_order_acquire);
	}
}

VKAPI_ATTR VkResult VKAPI_CALL Allocate(VkDevice device, const VkMemoryAllocateInfo* info, const VkAllocationCallbacks* callbacks, VkDeviceMemory* memory) {
	const bool kind  = ForABlock(*info, callbacks);
	const bool block = LiveCensus::g_render && kind; // (another thread's own time is its own)
	const auto begin = Now();
	const Call call;
	const auto out   = [&](VkDeviceMemory taken) {
		if (!kind) return;
		const std::scoped_lock lock(g_stock.mutex);
		g_stock.out[taken] = info->memoryTypeIndex;
	};
	if (block && On()) {
		auto spare = TakeKept(info->memoryTypeIndex);
		if (spare == VK_NULL_HANDLE) {
			spare = TakeOut(info->memoryTypeIndex);
			if (spare != VK_NULL_HANDLE) Set(None); // (the allocator's now)
			else spare = TakeKept(info->memoryTypeIndex); // (one kept since: then none was fetched)
		}
		if (spare != VK_NULL_HANDLE) {
			out(spare);
			const auto waited = Now() - begin;
			*memory           = spare;
			g_due.store(Now(), std::memory_order_release);
			LiveCounters::Add(LiveCounters::SpareBlockUsed);
			LiveCounters::Add(LiveCounters::SpareBlockWaitUs, static_cast<uint64_t>(waited) / 1000u);
			g_last_call.store(Now(), std::memory_order_relaxed);
			Wake();
			Line("Spare block: %llu MiB handed to the GPU thread after %.3f ms, unix_ms=%lld\n", static_cast<unsigned long long>(g_block >> 20u), Ms(waited), UnixMs());
			return VK_SUCCESS;
		}
	}
	const auto gone   = g_gone.load(std::memory_order_acquire);
	auto       result = g_driver.allocate(device, info, callbacks, memory);
	const auto took   = Now() - begin;
	if (result < 0) {
		g_last_refusal.store(Now(), std::memory_order_relaxed); // (nothing is kept from here on, for a while)
		(void)GiveBackKept(Most, 0, UINT32_MAX, "the driver refused somebody memory");
		const bool spare = GiveBack("the driver refused somebody memory");
		AwaitLeaving(); // (another that was refused, or this unit's thread, may have them in its hand)
		if (spare || g_gone.load(std::memory_order_acquire) != gone) result = g_driver.allocate(device, info, callbacks, memory);
	}
	if (result == VK_SUCCESS) out(*memory);
	g_last_call.store(Now(), std::memory_order_relaxed);
	if (block && result == VK_SUCCESS) {
		g_dear.store(took >= Dear, std::memory_order_relaxed);
		g_type.store(info->memoryTypeIndex, std::memory_order_relaxed);
		if (On()) {
			LiveCounters::Add(LiveCounters::SpareBlockMissed);
			Wake();
		}
	}
	return result;
}


// The allocator gives memory back (an empty block it needs no more: it keeps one itself). A block of the kind the GPU thread asked
// for last is kept, if there is room; everything else goes to the driver. The driver would want the same of it: that no command the
// GPU has yet to end uses it. Its bytes are whatever was written last, as those of any room the allocator hands out again.
VKAPI_ATTR void VKAPI_CALL Free(VkDevice device, VkDeviceMemory memory, const VkAllocationCallbacks* callbacks) {
	const Call call;
	uint32_t   type = UINT32_MAX, now = 0;
	bool       keep = false;
	{
		const std::scoped_lock lock(g_stock.mutex);
		if (const auto found = g_stock.out.find(memory); found != g_stock.out.end()) {
			type = found->second;
			g_stock.out.erase(found);
		}
		const auto refusal = std::max(g_last_refusal.load(std::memory_order_relaxed), OtherRefusal());
		now                = HeldLocked() + 1;
		keep = type != UINT32_MAX && callbacks == nullptr && !g_over.load(std::memory_order_relaxed) && now <= Limit() && g_stock.count < Most &&
		       g_dear.load(std::memory_order_relaxed) && type == g_type.load(std::memory_order_relaxed) && Room(now, RoomKept) &&
		       (refusal == 0 || Now() - refusal >= std::chrono::nanoseconds(Refused).count());
		if (keep) {
			// (Out of the caches' figure from here on, and out of the allocator's as this returns, until the driver is asked again (g_due):
			// less than is in use for a look, never more.)
			g_held.fetch_add(g_block, std::memory_order_relaxed);
			g_due.store(Now(), std::memory_order_release);
			g_stock.kept[g_stock.count++] = {memory, type};
		}
	}
	if (!keep) return g_driver.free(device, memory, callbacks);
	LiveCounters::Add(LiveCounters::SpareBlockKept);
	Wake();
	Line("Spare block: %llu MiB kept, given back by the allocator, %u held now, unix_ms=%lld\n", static_cast<unsigned long long>(g_block >> 20u), now, UnixMs());
}

// Whether a spare may be fetched now, there being room: nobody is at the driver for memory or to give some back, and nobody was for memory
// a moment ago.
bool May(int64_t now) {
	const auto ns = [](auto time) { return std::chrono::duration_cast<std::chrono::nanoseconds>(time).count(); };
	const auto refusal = std::max(g_last_refusal.load(std::memory_order_relaxed), OtherRefusal());
	const auto ended = g_ended.load(std::memory_order_acquire); // (before those begun: one that ends in between is one under way)
	return ended == g_begun.load(std::memory_order_acquire) && !OtherFetches() && now - g_last_call.load(std::memory_order_relaxed) >= ns(Quiet) &&
	       now - g_last_flip.load(std::memory_order_relaxed) <= ns(Flipping) && (refusal == 0 || now - refusal >= ns(Refused));
}

// A block fetched ahead, the state Fetching.
void FetchAhead() {
	// (Counted from before the driver has it to after it has it no more: the caches' figure never holds it, and is its size too low until
	// the reading a look after the fetch.)
	g_held.fetch_add(g_block, std::memory_order_relaxed);
	const auto type = g_type.load(std::memory_order_relaxed);
	g_spare_type.store(type, std::memory_order_relaxed); // (read by whoever takes it out, after Ready)
	const auto     begin  = Now();
	VkDeviceMemory memory = VK_NULL_HANDLE;
	const auto     result = Fetch(type, &memory);
	const auto     took   = Now() - begin;
	g_memory              = memory;
	if (result < 0) g_last_refusal.store(Now(), std::memory_order_relaxed);
	else LiveCounters::Add(LiveCounters::SpareBlockMade);
	Set(result < 0 ? None : Ready);
	Line("Spare block: %llu MiB %s in %.1f ms, unix_ms=%lld\n", static_cast<unsigned long long>(g_block >> 20u), result < 0 ? "refused by the driver" : "taken ahead", Ms(took), UnixMs());
}

void Work() {
	LocalPlatform::SetThreadName("Kyty.Spare");
	std::unique_lock lock(g_mutex);
	while (!g_stop) {
		const bool have = g_state.load(std::memory_order_acquire) == Ready;
		const bool want = !have && Kept() == 0 && On() && g_dear.load(std::memory_order_relaxed) && g_type.load(std::memory_order_relaxed) != UINT32_MAX;
		g_news          = false;
		lock.unlock();
		// The kept ones first: as many as the switch says and the caches leave room for, and of the kind asked for.
		if (const auto kept = Kept(); kept != 0) {
			const uint32_t spare = Ahead(), limit = Limit(), type = g_type.load(std::memory_order_relaxed);
			uint32_t       leave = std::min(kept, limit - std::min(limit, spare));
			const char*    why   = !On() ? "switched off" : "fewer are asked for";
			while (leave != 0 && !Room(leave + spare, RoomKept)) leave--, why = "the caches will need the room";
			uint32_t gone = GiveBackKept(kept - leave, leave, type, why);
			gone += GiveBackKept(Most, 0, type, "another kind is asked for", /*only=*/true);
			if (gone != 0) g_last_call.store(Now(), std::memory_order_relaxed);
		}
		if (have) {
			const bool other = g_type.load(std::memory_order_relaxed) != g_spare_type.load(std::memory_order_relaxed);
			if (const char* why = !On() ? "switched off" : !Room(1, RoomKept) ? "the caches will need the room" : other ? "another kind is asked for" : nullptr;
			    why != nullptr && GiveBack(why))
				g_last_call.store(Now(), std::memory_order_relaxed);
		} else if (uint32_t none = None; want && Room(1, RoomMade) && May(Now()) && g_state.compare_exchange_strong(none, Fetching, std::memory_order_acq_rel)) {
			// (From None alone: one that somebody has just taken out, and may put back, isn't written over. One kept since it was wanted will do;
			// and somebody may have gone to the driver since, or been refused.)
			if (Kept() != 0 || !May(Now())) Set(None);
			else FetchAhead();
		}
		// (Handed over, given back or refused: the driver's figure read again, then they are counted no more. Counted before those held are:
		// one kept meanwhile is in both, or in neither.)
		const uint64_t counted = g_held.load(std::memory_order_acquire), held = uint64_t {HeldNow()} * g_block;
		int64_t        due  = g_due.load(std::memory_order_acquire);
		const bool     read = due != 0 && Now() >= due;
		if (read) (void)g_due.compare_exchange_strong(due, 0); // (another came: again)
		if (read || counted > held) Refresh();
		if (counted > held) g_held.fetch_sub(counted - held, std::memory_order_relaxed);
		lock.lock();
		if (g_stop || g_news) continue;
		const bool ready = g_state.load(std::memory_order_acquire) == Ready || Kept() != 0;
		const auto news  = [] { return g_stop || g_news; };
		if (g_due.load(std::memory_order_relaxed) != 0) g_wake.wait_for(lock, Look, news);
		else if (ready) g_wake.wait_for(lock, Watch, news);
		else if (On() && g_dear.load(std::memory_order_relaxed)) g_wake.wait_for(lock, Room(1, RoomMade) ? Look : Watch, news);
		else g_wake.wait(lock, news); // (nobody asked for a block yet, or it isn't dear here, or the switch is off: the next call for memory wakes it, or AtFlip as the switch is set)
	}
}

void Main() {
	Work();
	g_left.store(true, std::memory_order_release);
}

} // namespace

PFN_vkAllocateMemory Start(const Driver& driver, const VkPhysicalDeviceMemoryProperties& types, uint64_t block, void (*refresh)()) {
	if (LiveSwitch::AtStart("spare_block") == 0 || driver.allocate == nullptr || driver.free == nullptr || g_thread != nullptr) return nullptr;
	g_driver  = driver;
	g_types   = types;
	g_block   = block;
	g_refresh = refresh;
	g_on      = &LiveSwitch::FindBase("spare_block");
	g_stop    = false;
	g_over    = false;
	g_left    = false;
	g_thread  = new std::thread(Main);
	// (The switch itself follows once the weave runs.)
	std::printf("Spare block: on, %llu MiB kept ready once the GPU thread's own fetch took 1 ms or longer; with those the allocator gives back %u held at the most (KYTY_SPARE_BLOCK=0: off)\n",
	            static_cast<unsigned long long>(block >> 20u), static_cast<uint32_t>(std::clamp<int64_t>(LiveSwitch::AtStart("spare_block"), 0, Most)));
	std::fflush(stdout);
	return Allocate;
}

PFN_vkFreeMemory FreeCall() noexcept {
	return Free;
}

// The thread told to end, and whether it has.
void Leave() {
	g_over = true;
	{
		const std::scoped_lock lock(g_mutex);
		g_stop = true;
	}
	g_wake.notify_all();
}
bool Left() { return g_left.load(std::memory_order_acquire); }

void Stop() {
	if (g_thread == nullptr) return;
	Leave();
	g_thread->join();
	delete std::exchange(g_thread, nullptr);
	(void)GiveBack("the emulator ends");
	(void)GiveBackKept(Most, 0, UINT32_MAX, "the emulator ends");
	g_type.store(UINT32_MAX, std::memory_order_relaxed);
	g_spare_type.store(UINT32_MAX, std::memory_order_relaxed);
	g_dear.store(false, std::memory_order_relaxed);
	g_held.store(0, std::memory_order_relaxed);
}

void AtFlip(uint64_t used, uint64_t line) noexcept {
	if (g_on == nullptr) return;
	g_used.store(used, std::memory_order_relaxed);
	g_line.store(line, std::memory_order_relaxed);
	g_last_flip.store(Now(), std::memory_order_relaxed);
	static int64_t was = -1; // (the GPU thread's)
	if (const auto on = g_on->load(std::memory_order_relaxed); std::exchange(was, on) != on) Wake();
}

uint64_t Held() noexcept {
	return g_held.load(std::memory_order_relaxed);
}

// (For the other keeper: whether this one's thread is at the driver for a block, and when anybody was last refused memory, steady-clock ns.)
[[maybe_unused]] static bool Fetches() noexcept {
	std::atomic_thread_fence(std::memory_order_seq_cst); // (what the asker has said of itself comes before)
	return g_state.load(std::memory_order_acquire) == Fetching;
}
[[maybe_unused]] static int64_t Refusal() noexcept {
	return g_last_refusal.load(std::memory_order_relaxed);
}
