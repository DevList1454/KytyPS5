#pragma once
// What the GPU thread is doing right now, for the detailed panel (perf-overlay.h): a label the thread writes where it goes
// from one kind of work to another (a store, nothing decided by it), read by a thread of the panel's 1,000 to 2,000 times
// a second while that panel is on. How often a kind is met is its share of the thread's time.

#include <atomic>
#include <cstdint>

namespace GpuThreadWork {

enum Kind : uint8_t {
	Commands, // the game's command buffers read, registers, labels and small writes: what no label below covers
	Compute,  // dispatches made
	Weaving,  // the weave: parcels opened, the workers' draws tested and put in place
	Draws,    // draws this thread makes itself
	Uploads,  // the game's memory brought to the card: buffers, textures, waiting for their copies
	Pages,    // the protection of the game's pages changed, by which its writes are seen
	Requests, // commands the game's threads wait for: maps, unmaps, readbacks
	Submits,  // command buffers closed and handed over
	Waiting,  // blocked (LiveCensus::WaitScope), or without work
	Kinds
};

// Each thread has its own (the weave's workers run some of the same code); only the GPU thread's is looked at.
inline constinit thread_local std::atomic<uint8_t> t_kind {Commands};
inline std::atomic<const std::atomic<uint8_t>*>    g_watched {nullptr}; // (null: before the GPU thread starts, once it stops)

// Work of a kind while this lives; the kind it lies in again after.
class Scope {
public:
	explicit Scope(Kind kind) noexcept: m_before(t_kind.load(std::memory_order_relaxed)) { t_kind.store(kind, std::memory_order_relaxed); }
	~Scope() { t_kind.store(m_before, std::memory_order_relaxed); }
	Scope(const Scope&)            = delete;
	Scope& operator=(const Scope&) = delete;

private:
	uint8_t m_before;
};

} // namespace GpuThreadWork
