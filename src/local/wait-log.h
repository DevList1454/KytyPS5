#ifndef EMULATOR_SRC_LOCAL_WAIT_LOG_H_
#define EMULATOR_SRC_LOCAL_WAIT_LOG_H_

// KYTY_WAIT_LOG (wait_log, 1 with the weave, 0 without; read once, as the video memory's allocator is made): what the GPU thread stood
// in where no counter of a slow frame's line tells. A new player's frame of 36 ms, 0.6 s after m02_01's hall, held 10.8 ms of waiting
// that nothing named; of 115 walks through that hall 56 have such a frame. In the eight whose GPU thread was sampled, all ten waits of 3 ms
// and more outside the counters were for Windows, handing out a block of video memory (KytyPS5 v3 S412).
// - 1 and more: each of the allocator's calls for video memory that takes 2 ms and more is a line: how long, on whose thread, how much,
//   a block of many buffers and images or one's own. A slow frame's line has the GPU thread's time in them (video_memory_wait_us).
//   The clock is read where a block is taken or given back, some hundred times a session, and nowhere else.
// - 2 and more (Windows; for a bench, not for play; not beside a live `prof`): a thread of its own looks at the GPU thread's run time
//   once a millisecond. Where that stood still for so many ms, and the thread wasn't waiting for the game, it takes its stack, once,
//   and says where it stood and how long: a lock of whatever kind, the driver, the disk. It holds the GPU thread only while that
//   stands anyway.

#include <atomic>
#include <cstdint>

namespace WaitLog {

#ifdef VULKAN_CORE_H_ // (vma.cpp, which has Vulkan's header before this one; others need not take it in)
// The two calls the video memory's allocator goes through, timed; null where the log is off, or `real` is.
[[nodiscard]] PFN_vkAllocateMemory Allocate(PFN_vkAllocateMemory real, const VkPhysicalDeviceMemoryProperties& types);
[[nodiscard]] PFN_vkFreeMemory     Free(PFN_vkFreeMemory real);
#endif

// The GPU thread, once it is known (live-control.h, Start): its handle, its stack, since when it has been waiting for the game (0: it isn't).
void Watch(uint64_t thread, uint64_t stack_low, uint64_t stack_high, const std::atomic<int64_t>& idle_since);

} // namespace WaitLog

#endif // EMULATOR_SRC_LOCAL_WAIT_LOG_H_
