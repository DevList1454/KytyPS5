// askingLock.cpp's part for the test programs that link the page manager and the memory tracker alone, without the live switches and
// the wait log: a waiter gives its processor away at once.
#include "graphics/host_gpu/pageManager.h"
#include "graphics/host_gpu/regionManager.h"

namespace Libs::Graphics {

void TrackingSpinLock::AskOn(uint32_t /*spins*/) const noexcept {
	YieldCpu();
}
void TrackingSpinLock::GiveWay(uint32_t& /*spins*/) const noexcept {
	do YieldCpu();
	while (Held());
}
void AskForPageRegion(const std::atomic_flag& /*lock*/, uint32_t /*spins*/) noexcept {
	TrackingSpinLock::YieldCpu();
}

} // namespace Libs::Graphics
