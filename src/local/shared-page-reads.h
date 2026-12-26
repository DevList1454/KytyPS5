#ifndef EMULATOR_SRC_LOCAL_SHARED_PAGE_READS_H_
#define EMULATOR_SRC_LOCAL_SHARED_PAGE_READS_H_
// KYTY_SHARED_PAGE_READS (live shared_page_reads): a game thread's read of bytes no GPU work wrote, on a page that holds
// other bytes GPU work in flight writes, answered at once with the game's own bytes.
//
// Why. The protection that tells the emulator of the game's reads works by pages of 4 KiB. The game's allocator puts its
// own objects beside small buffers the GPU writes, on one page: at Demon's Souls' Inner Ward some 1,060 pages are written
// in part in every frame, with 2.9 MiB of other bytes on them (v3 S425). A read of such an object faults like a read of
// the buffer, and waits for the GPU's work in flight: 0.5 to 0.7 ms. Which objects lie so is decided once, by a load's
// allocations; where it is one the game reads just before it submits its next work, every frame of that visit waits for
// it (Q059, Q071: 0.34 ms a frame on Windows, 0.9 on Linux; three Windows launches and one Linux load traced, each by an
// instruction of one function that reads a pipeline's own state). The console has one memory and no such wait. The
// emulator knows the bytes GPU work wrote exactly (BufferCache::m_gpu_modified_ranges): this asks it.
//
// The rule, for a fault of a game thread's read (BufferCache::ReadMemory, once self_serve has declined):
// - The instruction is a plain integer load (loader/guestLoad.h) whose bytes lie on one page. Anything else: today's path.
// - None of its bytes is GPU-written (HasGpuDirtyBytes, under the ranges' lock). Else today's path: a result of the GPU's.
// - The GPU thread, at the guest command today's read makes too, finds a GPU write in flight on the page (InflightWriteTick:
//   the question that sends today's readback behind the graphics queue; it dates the writes noted since the last such
//   question, as there), no image over it or on its way back to it, and the bytes still not GPU-written. No write in
//   flight: today's path, which reads the page back at once and opens it.
// - Then the load is done with the bytes of the guest memory's backing, and the thread goes on. The page stays as it is:
//   GPU-owned, protected, its GPU-written bytes neither read nor given back.
// - The thread's next reads of the page, while that write is in flight, are answered without the GPU thread.
// - A thread gets Questions answers from the GPU thread (some 15 us each) and Again without it (some 2.4 us) while the
//   writes it was answered about are in flight, whatever the pages; then today's path, which waits and opens a window of
//   pages. So a loop over such pages takes at most some 0.14 ms longer than today's one wait.
// - Not with guard pages (KYTY_READ_GUARD, on by default on Windows PCs of 20 GiB of RAM or less) or KYTY_WRITE_GUARD: as
//   today there (SharedPageFault).
// Why the bytes are right: the CPU's writes reach a GPU-owned page only after a readback gives it back, so no byte of it
// that GPU work did not write is newer anywhere than in the backing; and a GPU write recorded after the question may be
// seen or not, as on the console.
//
// Value 2, the verify value: the answer is made and kept, today's path runs, and the bytes it leaves are compared with the
// answer before the page is given back (shared_page_mismatch; shared_page_unsettled where the page's region changed
// meanwhile). It doesn't try the answers without the GPU thread, nor loader/guestLoad.h.
#include "loader/guestLoad.h"

#include <cstdint>

namespace SharedPageReads {

constexpr uint32_t Questions = 4;  // a thread's reads answered by the GPU thread while the writes they were about are in flight
constexpr uint32_t Again     = 32; // ... and its other reads of those pages, answered without it

// A read fault being handled on this thread: its registers (the exception handler's scope).
struct Fault {
	void*             context  = nullptr; // the thread's registers (Loader::DecodeGuestLoad)
	uint64_t          address  = 0;       // the byte that faulted
	bool              answered = false;   // `value` stands for the read: the handler finishes the instruction with it
	uint64_t          value    = 0;
	uint64_t          tick     = 0;       // the write in flight on the page (at most the tick open then)
	uint64_t          epoch    = 0;       // (value 2) the change count of the page's tracker region at the answer
	Loader::GuestLoad load;
};

inline thread_local Fault* t_fault = nullptr;

// Set around the handling of a read fault, nested faults of the handler's own code each with their own.
class Scope final {
public:
	explicit Scope(Fault* fault): m_outer(t_fault) { t_fault = fault; }
	~Scope() { t_fault = m_outer; }
	Scope(const Scope&)            = delete;
	Scope& operator=(const Scope&) = delete;

private:
	Fault* m_outer;
};

} // namespace SharedPageReads

#endif // EMULATOR_SRC_LOCAL_SHARED_PAGE_READS_H_
