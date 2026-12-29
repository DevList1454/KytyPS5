#ifndef EMULATOR_SRC_LOCAL_SPARE_BLOCK_H_
#define EMULATOR_SRC_LOCAL_SPARE_BLOCK_H_

// KYTY_SPARE_BLOCK (spare_block, 3 with the weave, 0 without; the variable decides at the start, `set` later): so many blocks of video
// memory at the most kept ready, so that the GPU thread doesn't fetch one from the driver while the game is played.
//
// The allocator (VMA) asks the driver for 256 MiB at a time, 64 on cards of less than 13 GiB, when a buffer or an image finds no room
// in the blocks it has. On AMD's Windows driver that is 5 to 9 ms of the thread that asked: twice in the first 1.1 s after a new
// player got control, frames of 17 ms between ones of 9 (KytyPS5 v3 S413), and ten times in eight walks through m02_01's hall.
// - A thread of its own fetches a block just as the allocator last asked for one, 100 ms after anybody's last call for video memory. The
//   allocator's next request of exactly that kind, by the GPU thread, gets it at once. (Calls for memory wake it, to have the driver's
//   figure of what is in use read again 25 ms or more after the last of them; once a block was dear it looks by itself every 250 ms, 25
//   while one is wanted.)
// - The allocator keeps one empty block itself and gives a second back to the driver, 3 to 4 ms of the thread that freed it last; moments
//   later the GPU thread needed one again: in 13 s of a walk at the Inner Ward six went back and six were fetched, once three in 13 ms,
//   of which the one spare served one (KytyPS5 v3 S415). So a block given back that is of the very kind asked for last is kept, up to
//   the switch's number with the one fetched ahead (none is fetched while one is kept), and handed over like that one.
// - While the driver serves that fetch it serves nobody else's: a call of the GPU thread's own for video memory waits for the rest of
//   it (measured, S414: 8 MiB 4.4 ms instead of 0.4). So the 100 ms; and a request for the very block under way waits for that one
//   and never fetches a second. Submissions, pipelines and descriptors aren't held up; the card itself has 0.2 ms of work with it.
// - Only where it pays: the GPU thread's own last fetch took 1 ms or longer on this card.
// - Each costs its size in video memory, held earlier than needed, or longer. Fetched only with 1 GiB to spare under the line where the
//   caches make room; kept, and given back one by one, 512 MiB under it; at the end, and as soon as the driver refuses the allocator memory, which then asks again. The
//   caches' figures of what is in use and of what they may use are without it (Held): none lets go of anything sooner for it.
// - Where the small things of video memory have blocks of 64 MiB of their own (KYTY_SMALL_BLOCKS), up to as many of those are kept beside.
// Each block made, kept, handed over or given back is a line of the log (400 of each size at the most, and the counts at the end); counted, with
// those the GPU thread fetched itself: spare_block_made, _kept, _used, _missed, _wait_us.

#include <cstdint>

namespace SpareBlock {

#ifdef VULKAN_CORE_H_ // (vma.cpp, which has Vulkan's header before this one; others need not take it in)
struct Driver {
	PFN_vkAllocateMemory allocate = nullptr;
	PFN_vkFreeMemory     free     = nullptr;
	VkDevice             device   = nullptr;
};
// Before the allocator is made: the call it is to ask for memory with; null where the switch is off (then as without this). `block`: the
// size the allocator asks for blocks in; `small_block`: that of its small things' pool, or 0; `refresh`: has the driver's figure of the memory in
// use read again.
[[nodiscard]] PFN_vkAllocateMemory Start(const Driver& driver, const VkPhysicalDeviceMemoryProperties& types, uint64_t block, uint64_t small_block, void (*refresh)());
// That pool is made: the keeper of its blocks begins (a driver may not have it, or a card too little memory).
void SmallPoolThere() noexcept;
// ... and the call it is to give memory back with, where Start gave one.
[[nodiscard]] PFN_vkFreeMemory FreeCall() noexcept;
#endif
// Before the allocator goes: the thread ended, the spare given back.
void Stop();
// The process is to end without that: its threads leave the driver, waited for a second at the most. The allocator may go on asking: it
// gets memory from the driver from then on.
void End();
// The GPU thread, each flip: the video memory in use without the spare (0: not known), and the line above which the caches make room.
void AtFlip(uint64_t used, uint64_t line) noexcept;
// What of the memory the driver says is in use may be the spare's (never less than is): the caches' figure is without it.
[[nodiscard]] uint64_t Held() noexcept;

} // namespace SpareBlock

#endif // EMULATOR_SRC_LOCAL_SPARE_BLOCK_H_
