#pragma once
// Totals the detailed panel (perf-overlay.h) takes differences of: always summed, a plain addition where the work is
// done, nothing decided by them.

#include <atomic>
#include <cstdint>
#include <x86intrin.h>

namespace OverlayTally {

// TSC ticks: the recording worker's waits for the next chunk (Kyty.Record) and the weave workers' makes, summed over them.
inline std::atomic<uint64_t> g_record_wait_ticks {0};
inline std::atomic<uint64_t> g_weave_make_ticks {0};

// The draws the weave's workers made that the GPU thread put in place of its own (LiveCounters' weave_draws_spliced counts
// their packets, of which one can make several draws).
inline std::atomic<uint64_t> g_worker_draws {0};

// Bytes in video memory of the images and of the buffers alive (those kept for reuse are not), and of all made so far.
inline std::atomic<int64_t>  g_image_bytes {0};
inline std::atomic<int64_t>  g_buffer_bytes {0};
inline std::atomic<uint64_t> g_made_bytes {0};

// (One writer: the recording worker.)
inline void NoteRecordWait(uint64_t since) {
	g_record_wait_ticks.store(g_record_wait_ticks.load(std::memory_order_relaxed) + (__rdtsc() - since),
	                          std::memory_order_relaxed);
}
// (One writer: the GPU thread.)
inline void NoteWorkerDraws(uint32_t draws) {
	g_worker_draws.store(g_worker_draws.load(std::memory_order_relaxed) + draws, std::memory_order_relaxed);
}
inline void NoteWeaveMake(uint64_t since) {
	g_weave_make_ticks.fetch_add(__rdtsc() - since, std::memory_order_relaxed);
}

} // namespace OverlayTally
