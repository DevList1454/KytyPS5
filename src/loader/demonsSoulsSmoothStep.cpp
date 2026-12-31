// KYTY_SMOOTH_GAME_STEP=2..32 (try 8): average the clock intervals before the game's update consumes the step.
// The original timer still samples the clock, handles resets and maintains its staged rounding error.
#include "loader/demonsSoulsSmoothStep.h"

#include "common/abi.h"
#include "common/virtualMemory.h"
#include "graphics/host_gpu/hostMemory.h"
#include "graphics/host_gpu/renderer/demonsSouls.h"
#include "kernel/memory.h"
#include "loader/elf.h"
#include "loader/guestCode.h"
#include "loader/runtimeLinker.h"
#include "loader/systemContent.h"

#include <array>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace Loader::DemonsSoulsSmoothStep {
namespace {
constexpr uint64_t PageSize = 0x4000, CaveOffset = 0x8000000 + 22 * PageSize;
uint64_t cave = 0;
std::array<uint8_t, 5> original_call {}, installed_call {};

struct Targets {
	uint64_t call, step, expected, min_slot, max_slot;
	ClampPointers clamps;
	bool reported = false;
};
Targets targets {};
Filter  filter;

template <typename T> T Read(uint64_t address) {
	T value;
	std::memcpy(&value, reinterpret_cast<const void*>(address), sizeof(value));
	return value;
}

// FindUnique has checked the ELF headers. Exclude gaps and the loader's own trampolines.
bool Readable(const Program& program, uint64_t address, size_t size, Elf64_Word flags = PF_R) {
	if (address < program.base_vaddr || size > program.mapped_size) return false;
	const auto offset = address - program.base_vaddr;
	if (offset > program.mapped_size - size) return false;
	for (size_t i = 0; i < program.elf->GetEhdr()->e_phnum; ++i) {
		const auto& segment = program.elf->GetPhdr()[i];
		if ((segment.p_type == PT_LOAD || segment.p_type == PT_OS_RELRO) && (segment.p_flags & flags) == flags &&
		    offset >= segment.p_vaddr && size <= segment.p_memsz && offset - segment.p_vaddr <= segment.p_memsz - size)
			return Libs::Graphics::HostMemoryRangeIsReadable(address, size);
	}
	return false;
}

bool FindTargets(const Program& program, Targets& out) {
	const GuestCode::Pattern call(StepCall), prologue(Prologue), clamp(Clamp);
	const auto found = GuestCode::FindUnique(program, call);
	if (!found || !Readable(program, *found, call.Size(), PF_X)) return false;
	out.call = *found + CallAt;
	out.step = RipTarget(reinterpret_cast<const uint8_t*>(*found), CallAt + 1);
	if (!Readable(program, out.step, ClampAt + clamp.Size(), PF_X)) return false;
	const auto* entry = reinterpret_cast<const uint8_t*>(out.step);
	const auto* tail  = entry + ClampAt;
	if (!prologue.Matches(entry) || !clamp.Matches(tail)) return false;

	out.expected = RipTarget(entry, ExpectedStore);
	// Game constructors populate these slots after installation. Their targets may be on the heap.
	out.min_slot = RipTarget(tail, MinLoad);
	out.max_slot = RipTarget(tail, MaxLoad);
	return out.expected == RipTarget(entry, ExpectedLoad) && Readable(program, out.expected, sizeof(float)) &&
	       out.min_slot != out.max_slot && Readable(program, out.min_slot, sizeof(uint64_t)) &&
	       Readable(program, out.max_slot, sizeof(uint64_t));
}

int StagedMode(const uint8_t* timer) {
	const auto base = Read<uint64_t>(reinterpret_cast<uint64_t>(timer));
	if (!base || base > UINT64_MAX - 0x2d50 ||
	    !Libs::Graphics::HostMemoryRangeIsReadable(base + 0x2d50, sizeof(uint64_t))) return -1;
	const auto flag = Read<uint64_t>(base + 0x2d50);
	return Libs::Graphics::HostMemoryRangeIsReadable(flag, 1) ? int(Read<uint8_t>(flag)) : -1;
}

struct Statistics {
	unsigned frames = 0, bypassed = 0, resets = 0, leftovers = 0, pairs = 0;
	double measured = 0, smoothed = 0, game_change = 0, smooth_change = 0;
	float last_game = 0, last_smooth = 0;
	bool previous = false;

	void Add(const uint8_t* timer, bool reset, float leftover, float game, const Filter::Result& result) {
		++frames;
		if (reset) ++resets;
		if (leftover > 0) ++leftovers;
		// Compare matched intervals only. A skipped update carries time already counted.
		if (result.replace) {
			measured += result.measured;
			smoothed += double(result.step) - std::max(0.0f, leftover);
			if (previous && std::isfinite(game)) {
				game_change += std::abs(double(game) - last_game);
				smooth_change += std::abs(double(result.step) - last_smooth);
				++pairs;
			}
			last_game   = game;
			last_smooth = result.step;
		} else {
			++bypassed;
		}
		previous = result.replace && std::isfinite(game);
		if (smoothed < 30 && frames < 1800) return;
		const double ms = 1000.0 / std::max(1u, pairs);
		std::printf("Demon's Souls smooth step: frames=%u bypassed=%u measured=%.6fs smoothed=%.6fs "
		            "mean_abs_change_game=%.4fms mean_abs_change_smooth=%.4fms resets=%u leftover=%u staged=%d\n",
		            frames, bypassed, measured, smoothed, game_change * ms, smooth_change * ms, resets, leftovers,
		            StagedMode(timer));
		*this = {};
	}
};
Statistics stats;

// One game thread, once per frame. Query mappings only on pointer changes and for periodic reports.
void KYTY_SYSV_ABI AfterStep(uint8_t* timer, unsigned reset, float leftover) {
	const auto base = reinterpret_cast<uint64_t>(timer);
	const float game = Read<float>(base + 0x20);
	auto& clamps = targets.clamps;
	Filter::Result result;
	if (clamps.Resolve(Read<uint64_t>(targets.min_slot), Read<uint64_t>(targets.max_slot), targets.expected,
	                   Libs::Graphics::HostMemoryRangeIsReadable)) {
		const float expected = Read<float>(targets.expected);
		const float minimum = Read<float>(clamps.minimum), maximum = Read<float>(clamps.maximum);
		if (!targets.reported) {
			std::printf("Demon's Souls smooth step: resolved min=%.6fs max=%.6fs expected=%.6fs\n",
			            minimum, maximum, expected);
			targets.reported = true;
		}
		result = ApplyStep(filter, timer, reset != 0, leftover, expected, minimum, maximum);
	} else {
		result = filter.Skip(Read<double>(base + 0x10));
	}
	stats.Add(timer, reset != 0, leftover, game, result);
}

void Failed(const char* reason) {
	std::printf("Demon's Souls smooth step: KYTY_SMOOTH_GAME_STEP requested but not installed (%s)\n", reason);
}
} // namespace

void Install(Program* program) {
	const unsigned window = ParseWindow(std::getenv("KYTY_SMOOTH_GAME_STEP"));
	if (!window || cave) return;
#if defined(__x86_64__) || defined(_M_X64)
	std::string title, version;
	if (!program || program->file_name.filename() != "eboot.bin" || !Libs::Graphics::DemonsSouls::IsSupportedGame() ||
	    !SystemContentParamSfoGetString("TITLE_ID", &title) || title != "PPSA01341" ||
	    !SystemContentParamSfoGetString("APP_VER", &version) || version != "01.007.000")
		return Failed("requires PPSA01341 01.007.000 eboot.bin");
	if (!program->base_vaddr || program->mapped_size > CaveOffset || program->base_vaddr > UINT64_MAX - CaveOffset - PageSize)
		return Failed("unexpected program layout");
	Targets found {};
	if (!FindTargets(*program, found)) return Failed("step call, function or timer globals not verified");

	const auto requested = program->base_vaddr + CaveOffset;
	const auto allocated = Libs::LibKernel::Memory::AllocateRuntimeMemory(
	    requested, PageSize, Common::VirtualMemory::Mode::ExecuteReadWrite, "demons_souls_smooth_step", true);
	if (allocated != requested) {
		if (allocated) Libs::LibKernel::Memory::FreeGuestMemory(allocated, PageSize);
		return Failed("code cave unavailable");
	}
	Xbyak::ClearError();
	Xbyak::CodeGenerator code(PageSize, reinterpret_cast<void*>(allocated));
	EmitThunk(code, reinterpret_cast<const void*>(found.step), reinterpret_cast<const void*>(&AfterStep));
	code.ready();
	if (Xbyak::GetError() || !Common::VirtualMemory::FlushInstructionCache(allocated, code.getSize()) ||
	    !Libs::LibKernel::Memory::ProtectGuestMemory(allocated, PageSize, Common::VirtualMemory::Mode::ExecuteRead, nullptr)) {
		Libs::LibKernel::Memory::FreeGuestMemory(allocated, PageSize);
		return Failed("cannot generate or protect thunk");
	}

	// The whole program precedes the cave, within rel32 range. Guest threads have not started yet.
	static_assert(CaveOffset < INT32_MAX);
	const auto displacement = static_cast<int32_t>(allocated - (found.call + 5));
	installed_call[0] = 0xe8;
	std::memcpy(installed_call.data() + 1, &displacement, sizeof(displacement));
	auto* call = reinterpret_cast<void*>(found.call);
	std::memcpy(original_call.data(), call, original_call.size());
	std::memcpy(call, installed_call.data(), installed_call.size());
	if (!Common::VirtualMemory::FlushInstructionCache(found.call, installed_call.size())) {
		std::memcpy(call, original_call.data(), original_call.size());
		Common::VirtualMemory::FlushInstructionCache(found.call, original_call.size());
		Libs::LibKernel::Memory::FreeGuestMemory(allocated, PageSize);
		return Failed("call patch rolled back");
	}
	targets = found;
	filter  = Filter(window);
	stats   = {};
	cave    = allocated;
	std::printf("Demon's Souls smooth step: installed %u-frame window at eboot+0x%llx\n", window,
	            static_cast<unsigned long long>(targets.call - program->base_vaddr));
#else
	(void)program;
	Failed("requires x86-64");
#endif
}

void Clear() {
	if (!cave) return;
	auto* call = reinterpret_cast<void*>(targets.call);
	if (std::memcmp(call, installed_call.data(), installed_call.size()) == 0) {
		std::memcpy(call, original_call.data(), original_call.size());
		Common::VirtualMemory::FlushInstructionCache(targets.call, original_call.size());
	}
	Libs::LibKernel::Memory::FreeGuestMemory(cave, PageSize);
	cave    = 0;
	targets = {};
}
} // namespace Loader::DemonsSoulsSmoothStep
