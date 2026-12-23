#include "graphics/host_gpu/renderer/pipeline/shaderAhead.h"

#include "common/assert.h"

#include <chrono>

namespace Libs::Graphics::ShaderAhead {

int64_t NowNs() noexcept {
	return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

void NoteSync(LiveCounters::Id first, Why why, int64_t begin) {
	const auto of = first + 2u * static_cast<uint32_t>(why);
	LiveCounters::Add(static_cast<LiveCounters::Id>(of));
	LiveCounters::Add(static_cast<LiveCounters::Id>(of + 1u), static_cast<uint64_t>(NowNs() - begin) / 1000u);
}

void Job::Do() {
	uint32_t queued = Queued;
	if (!m_state.compare_exchange_strong(queued, Running, std::memory_order_acq_rel)) return; // (dropped)
	bool made = false;
	try {
		// (What a job meets that would end the emulator ends the job: the GPU thread meets it itself, or never.)
		Common::RecoverableExitScope recoverable;
		made = Run();
	} catch (const Common::RecoverableExit&) {
	}
	m_state.store(made ? Done : Failed, std::memory_order_release);
}

} // namespace Libs::Graphics::ShaderAhead
