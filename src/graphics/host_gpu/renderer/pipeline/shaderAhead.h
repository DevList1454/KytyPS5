#ifndef EMULATOR_SRC_GRAPHICS_HOST_GPU_RENDERER_SHADERAHEAD_H_
#define EMULATOR_SRC_GRAPHICS_HOST_GPU_RENDERER_SHADERAHEAD_H_

// What the shaders of hidden scenery need before their first draw (KYTY_HIDDEN_AHEAD, cache/hiddenAhead.h: its helper reads their
// names from the game's lists): their resource plans (KYTY_PLAN_AHEAD) and their recorded pipelines
// (KYTY_PIPELINE_AHEAD, pipelineAhead.h). Three rules hold for every job:
// - The GPU thread never waits for a job. One not done when its draw comes is left, and the thread does the work itself, as
//   without a helper. (The two share locks held for a moment; and on Windows a file's reads through one handle go one after
//   another: the plans' file.)
// - A job holds all it reads, and its result waits in the job until a lookup takes it: nothing is put in its place in between, so
//   no frame pays for what nobody draws with.
// - The helper takes the pipeline cache's lock only where it is free, for a few names at a time, never while it runs a job.

#include <atomic>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <utility>

#include "live-counters.h"

namespace Libs::Graphics::ShaderAhead {

[[nodiscard]] int64_t NowNs() noexcept;

// A draw's shaders by their code's hash (`pixel` 0: it has none); and whether its scenery is shown by now (no part of its identity).
struct Name {
	uint64_t           vertex = 0, pixel = 0;
	bool               shown = false;
	[[nodiscard]] bool operator==(const Name& other) const { return vertex == other.vertex && pixel == other.pixel; }
	[[nodiscard]] auto operator<=>(const Name& other) const { return std::pair(vertex, pixel) <=> std::pair(other.vertex, other.pixel); }
};

// Why the GPU thread had to do itself what a job is for: its shader was never named; the job was still queued or running; it was
// named, and no job was asked for or it failed.
enum class Why : uint32_t { Unnamed, Waiting, Unasked };
// The GPU thread did it itself since `begin`: `first` is the first of six counters, a count and its microseconds for each.
void NoteSync(LiveCounters::Id first, Why why, int64_t begin);

class Job {
public:
	enum State : uint32_t { Queued, Running, Done, Failed, Dropped };

	Job()                      = default;
	Job(const Job&)            = delete;
	Job& operator=(const Job&) = delete;
	virtual ~Job()             = default;

	[[nodiscard]] State Now() const noexcept { return static_cast<State>(m_state.load(std::memory_order_acquire)); }
	// Not wanted any more. True: not begun, and it won't be. False: the helper has it, or it is over.
	bool Drop() noexcept {
		uint32_t queued = Queued;
		return m_state.compare_exchange_strong(queued, Dropped, std::memory_order_acq_rel);
	}
	// The helper: the work, unless it was dropped.
	void Do();

protected:
	virtual bool Run() = 0; // (false: nothing came of it)

private:
	std::atomic<uint32_t> m_state {Queued};
};

// How far LetGoAhead has gone through what is held, a part under each hold of the cache's lock: the maps one after another, each by
// its buckets. (Nothing is added to them meanwhile: the one who asks is the one who lets go.)
struct Walk {
	static constexpr uint32_t Maps    = 3;
	static constexpr size_t   Buckets = 64;
	uint32_t                  map     = 0;
	size_t                    bucket  = 0;
	[[nodiscard]] bool        Over() const noexcept { return map == Maps; }
	// The entries of the next buckets of `held`; f(entry): it goes. Their keys and entries' addresses, to be taken out afterwards.
	template <typename Map, typename F>
	void Next(const Map& held, F&& f) {
		const size_t end = held.bucket_count();
		for (const size_t to = bucket + Buckets < end ? bucket + Buckets : end; bucket < to; ++bucket)
			for (auto at = held.begin(bucket); at != held.end(bucket); ++at) f(*at);
		if (bucket >= end) ++map, bucket = 0;
	}
};

// A job asked for, and which come first: every plan, then each pair's first pipeline, its second, ...
struct Asked {
	static constexpr uint32_t Lanes = 5, LanePlans = 0;
	std::shared_ptr<Job>      job;
	uint32_t                  lane = LanePlans;
};

} // namespace Libs::Graphics::ShaderAhead

#endif // EMULATOR_SRC_GRAPHICS_HOST_GPU_RENDERER_SHADERAHEAD_H_
