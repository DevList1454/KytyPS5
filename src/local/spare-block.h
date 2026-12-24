#ifndef EMULATOR_SRC_LOCAL_SPARE_BLOCK_H_
#define EMULATOR_SRC_LOCAL_SPARE_BLOCK_H_

// KYTY_SPARE_BLOCK (spare_block, 1 with the weave, 0 without; the variable decides at the start, `set` later): one block of video
// memory kept ready, so that the GPU thread doesn't fetch one from the driver while the game is played.
//
// The allocator (VMA) asks the driver for 256 MiB at a time, 64 on cards of less than 13 GiB, when a buffer or an image finds no room
// in the blocks it has. On AMD's Windows driver that is 5 to 9 ms of the thread that asked: twice in the first 1.1 s after a new
// player got control, frames of 17 ms between ones of 9 (KytyPS5 v3 S413), and ten times in eight walks through m02_01's hall.
// - A thread of its own (asleep until a block was dear, then with a look every 250 ms, 25 while one is wanted) fetches a block just as the allocator last asked for one, 100 ms after anybody's last
//   call for video memory. The allocator's next request of exactly that kind, by the GPU thread, gets it at once.
// - While the driver serves that fetch it serves nobody else's: a call of the GPU thread's own for video memory waits for the rest of
//   it (measured, S414: 8 MiB 4.4 ms instead of 0.4). So the 100 ms; and a request for the very block under way waits for that one
//   and never fetches a second. Submissions, pipelines and descriptors aren't held up; the card itself has 0.2 ms of work with it.
// - Only where it pays: the GPU thread's own last fetch took 1 ms or longer on this card.
// - It costs its size in video memory, held earlier than needed. Only with 1 GiB to spare under the line where the caches make
//   room; given back 512 MiB under it, at the end, and as soon as the driver refuses the allocator memory, which then asks again. The
//   caches' figures of what is in use and of what they may use are without it (Held): none lets go of anything sooner for it.
// Each block made, handed over, missed or given back is a line of the log, and counted: spare_block_made, _used, _missed, _wait_us.

#include <cstdint>

namespace SpareBlock {

#ifdef VULKAN_CORE_H_ // (vma.cpp, which has Vulkan's header before this one; others need not take it in)
struct Driver {
	PFN_vkAllocateMemory allocate = nullptr;
	PFN_vkFreeMemory     free     = nullptr;
	VkDevice             device   = nullptr;
};
// Before the allocator is made: the call it is to ask for memory with; null where the switch is off (then as without this). `block`: the
// size the allocator asks for blocks in; `refresh`: has the driver's figure of the memory in use read again.
[[nodiscard]] PFN_vkAllocateMemory Start(const Driver& driver, const VkPhysicalDeviceMemoryProperties& types, uint64_t block, void (*refresh)());
#endif
// Before the allocator goes: the thread ended, the spare given back.
void Stop();
// The GPU thread, each flip: the video memory in use without the spare (0: not known), and the line above which the caches make room.
void AtFlip(uint64_t used, uint64_t line) noexcept;
// What of the memory the driver says is in use may be the spare's (never less than is): the caches' figure is without it.
[[nodiscard]] uint64_t Held() noexcept;

} // namespace SpareBlock

#endif // EMULATOR_SRC_LOCAL_SPARE_BLOCK_H_
