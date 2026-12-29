#ifndef EMULATOR_SRC_LOCAL_WAIT_LOG_H_
#define EMULATOR_SRC_LOCAL_WAIT_LOG_H_

// KYTY_WAIT_LOG (wait_log, 1 with the weave, 0 without; read once, as the video memory's allocator is made): what the GPU thread stood
// in where no counter of a slow frame's line told. Of 115 walks through m02_01's hall 56 have a frame of 20 ms and more with 4 ms or
// more of that kind. In the eight whose GPU thread was sampled two causes of 2 ms and more were seen: Windows handing out a block of
// video memory (ten times, 3.9 to 7.0 ms), and a weave worker waited for at a safepoint (2.3 ms), which stands while Windows has
// taken its processor away: up to 3.3 ms in the middle of its work, in a recording. One of 10.8 ms, 0.6 s after the hall, is still
// without a cause: no block came in that frame (KytyPS5 v3 S412).
// - 1 and more: both of those are told, a line for each call or sleep of 2 ms and more, and a slow frame's line has the GPU thread's time in them
//   (video_memory_wait_us, weave_hold_wait_us; elapsed time, the calls' own work with it). The clock is read where a block is taken or
//   given back, some hundred times a session, and where that thread goes to sleep at a safepoint, past its 50 us of spinning.
//   And any thread's wait at a lock that is asked for again and again (TrackingSpinLock, a page region's), with the thread seen
//   with it last, and the GPU thread's for the table of mapped memory: such a waiter isn't asleep, it looks as if it worked. Its time
//   is lock_wait_us in a slow frame's line. The clock is read past the lock's first 512 pauses alone; a lock let go between two
//   looks right there isn't counted. (KytyPS5 v3 S414: a game thread that gave its processor away with the texture cache's lock in
//   hand kept it for up to 2.1 ms in a recording.)
// - 2 and more (Windows; for a bench, not for play): a thread of its own looks at the GPU thread's run time once a millisecond.
//   Where that stood still for so many ms, and the thread wasn't waiting for the game, its stack is taken, once a look, and the line
//   says where it stood, one place after another, and how long in all, to a millisecond: a lock of whatever kind, the driver,
//   the disk. Of a wait of 2 or 3 ms the place may be wrong (one in twenty at the desk): the thread was at work again when it was
//   looked at. Of two waits one right after the other the look they share is told with the first: the second may read as less than so
//   many ms. Next to the game's silence up to a look on each side isn't counted: a wait of 3 ms, or of 4 between two silences, may be
//   missed there. Taking a stack holds the thread for some microseconds.
//   Once a frame is 20 ms old, the game's silence in it not counted, it looks at the thread at work too, every 2 ms, and tells at the frame's end where it was how
//   often: a line "GPU thread long frame", beside the frame's own. Such a frame is some 2 % longer for it.

#include <atomic>
#include <chrono>
#include <cstdint>
#include <shared_mutex>

namespace WaitLog {

#ifdef VULKAN_CORE_H_ // (vma.cpp, which has Vulkan's header before this one; others need not take it in)
// The two calls the video memory's allocator goes through, timed; null where the log is off, or `real` is.
[[nodiscard]] PFN_vkAllocateMemory Allocate(PFN_vkAllocateMemory real, const VkPhysicalDeviceMemoryProperties& types);
[[nodiscard]] PFN_vkFreeMemory     Free(PFN_vkFreeMemory real);
#endif

// The GPU thread slept `ns` for the weave's threads (weave.cpp, Stall): `what`, where: "at a safepoint", for a worker in a draw.
void Weave(int64_t ns, const char* what) noexcept;

// Whether waits are told at all.
[[nodiscard]] bool Telling() noexcept;
// A wait for a lock so long gets a line (steady-clock ns).
constexpr std::chrono::nanoseconds Long {2'000'000};
// The GPU thread's time at such locks counted (lock_wait_us; another thread's isn't).
void Counted(int64_t ns) noexcept;
// This thread waited `ns` for `what`, asking again and again past the first pauses, and it looks free now. `away`: the longest of it at
// one time without the processor the thread gave away itself; where that is most of it, the lock may have been free long before.
// `holder`: who had it when the thread looked last before that, by the thread's number (0: not known). The line is printed with
// whatever locks the thread has in its hand, some tens of microseconds to the log's pipe.
void Asked(int64_t ns, int64_t away, const char* what, uint32_t holder) noexcept;

// At 2: a thread has asked for such a lock for `ns`, HolderAt or longer, and `owner` says who has it: that thread's stack taken, in a line of
// its own ("Lock holder"), and whether it still had the lock right after. One look a 5 ms, whoever asks: many ask at once. The lines of a wait
// alone said who, not what it did: one of the game's threads had it some 5 ms each time, four times in one launch (KytyPS5 v3 S415).
constexpr std::chrono::nanoseconds HolderAt {1'000'000};
void Holder(const std::atomic<uint32_t>& owner, int64_t ns) noexcept;

// A shared mutex taken alone (a lock_guard), the wait for it told as Asked's.
class Taken {
public:
	Taken(std::shared_mutex& mutex, const char* what): m_mutex(mutex) {
		if (!mutex.try_lock()) Wait(what);
	}
	~Taken() {
		m_mutex.unlock();
		if (m_waited != 0) [[unlikely]] Tell(); // (not with it in hand: whoever faults on a watched page wants it)
	}
	Taken(const Taken&)            = delete;
	Taken& operator=(const Taken&) = delete;

private:
	void Wait(const char* what);
	void Tell() const;

	std::shared_mutex& m_mutex;
	int64_t            m_waited = 0; // (ns, and for what)
	const char*        m_what   = nullptr;
};

// The GPU thread, once it is known (live-control.h, Start): its handle, its stack, whether it waits for the game now (gpu-idle.h),
// how long it waited for the game so far (g_render_idle_ns, its own), and when the last flip was (LastFlipNs).
void Watch(uint64_t thread, uint64_t stack_low, uint64_t stack_high, const std::atomic<bool>& idle, const int64_t* idle_ns, int64_t (*last_flip)());

} // namespace WaitLog

#endif // EMULATOR_SRC_LOCAL_WAIT_LOG_H_
