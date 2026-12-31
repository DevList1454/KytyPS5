#pragma once

#include "loader/demonsSoulsSmoothStepFilter.h"

#include <cstdint>
#include <cstring>
#include <string_view>

#if defined(__x86_64__) || defined(_M_X64)
#ifndef XBYAK_NO_EXCEPTION
#define XBYAK_NO_EXCEPTION
#endif
#include <xbyak/xbyak.h>
#endif

namespace Loader {
struct Program;
namespace DemonsSoulsSmoothStep {
void Install(Program* program);
void Clear();

// 01.007.000: clock, timer and reset arguments, clock spill, step, next load.
inline constexpr std::string_view StepCall =
    "e8 ?? ?? ?? ?? 48 8b bb f0 28 00 00 41 0f b6 f5 c5 fb 11 45 c0 e8 ?? ?? ?? ?? 48 8b 83 e8 28 00 00";
inline constexpr size_t CallAt = 0x15;
inline constexpr std::string_view Prologue =
    "55 48 89 e5 41 56 53 48 8d 05 ?? ?? ?? ?? 48 8d 0d ?? ?? ?? ?? 48 89 fb 41 89 f6 48 8b 00 "
    "c5 fa 2a 80 00 98 22 00 48 8b 01 c5 fa 5e 40 28 48 8d 05 ?? ?? ?? ?? 48 8b 38 c5 fa 11 05 ?? ?? ?? ?? "
    "48 85 ff 74 05 e8 ?? ?? ?? ?? 48 8d 7b 08 e8 ?? ?? ?? ?? ff 43 34 75 12 c5 fa 10 0d ?? ?? ?? ?? "
    "c5 f2 5a d1 c5 fb 5c d2";
inline constexpr size_t ClampAt = 0x13e;
inline constexpr std::string_view Clamp =
    "45 84 f6 74 10 c5 f8 28 d9 c5 fa 11 4b 20 c7 43 28 00 00 00 00 48 8b 05 ?? ?? ?? ?? c5 d8 57 e4 "
    "c5 fa 10 00 c5 fa c2 e4 01 c4 e3 79 4a c1 40 c5 f8 2e c3 76 09 c5 f8 28 d8 c5 fa 11 43 20 "
    "48 8b 05 ?? ?? ?? ?? c5 fa 10 00 c5 f8 2e d8 76 09 c5 f8 28 d8 c5 fa 11 43 20 c5 fa 11 5b 24";

// Offsets of the disp32 fields in Prologue and Clamp respectively.
inline constexpr size_t ExpectedStore = 0x3c, ExpectedLoad = 0x5c, MinLoad = 0x18, MaxLoad = 0x41;

inline uint64_t RipTarget(const uint8_t* code, size_t at) {
	int32_t displacement = 0;
	std::memcpy(&displacement, code + at, sizeof(displacement));
	return reinterpret_cast<uint64_t>(code) + at + sizeof(displacement) + static_cast<int64_t>(displacement);
}

struct ClampPointers {
	uint64_t minimum = 0, maximum = 0;
	bool readable = false;

	// Cache both success and failure for this pair. The floats themselves can change every frame.
	template <typename IsReadable>
	bool Resolve(uint64_t min_address, uint64_t max_address, uint64_t expected_address, IsReadable is_readable) {
		if (minimum == min_address && maximum == max_address) return readable;
		minimum = min_address;
		maximum = max_address;
		readable = minimum && maximum && minimum != maximum && minimum != expected_address && maximum != expected_address &&
		           is_readable(minimum, sizeof(float)) && is_readable(maximum, sizeof(float));
		return readable;
	}
};

// The game has already advanced the clock and written both steps. Leave its rounding state alone.
inline Filter::Result ApplyStep(Filter& filter, uint8_t* timer, bool reset, float leftover, float expected,
                                float minimum, float maximum) {
	double now = 0;
	std::memcpy(&now, timer + 0x10, sizeof(now));
	const auto result = filter.Update(now, reset, expected, minimum, maximum, leftover);
	if (result.replace) {
		std::memcpy(timer + 0x20, &result.step, sizeof(result.step));
		std::memcpy(timer + 0x24, &result.step, sizeof(result.step));
	}
	return result;
}

#if defined(__x86_64__) || defined(_M_X64)
inline void EmitThunk(Xbyak::CodeGenerator& c, const void* original, const void* callback) {
	using namespace Xbyak::util;
	// Entry RSP is 8 mod 16. Save the arguments and the unconsumed float without touching any register.
	c.push(rdi);
	c.push(rsi);
	c.push(qword[rdi + 0x24]);
	c.call(original);

	c.pushfq();
	for (const auto& reg: {rax, rcx, rdx, rsi, rdi, r8, r9, r10, r11}) c.push(reg);
	constexpr int frame = 512 + 16 * 16 + 16, args = frame + 10 * 8;
	c.sub(rsp, frame);
	constexpr uint8_t save_fp[] {0x48, 0x0f, 0xae, 0x04, 0x24}; // FXSAVE64 [rsp]
	c.db(save_fp, sizeof(save_fp));
	// FXSAVE omits the upper halves. Even a compiler's vzeroupper would lose them.
	for (int i = 0; i < 16; ++i) c.vextractf128(ptr[rsp + 512 + 16 * i], Xbyak::Ymm(i), 1);
	c.vzeroupper();
	c.cld();
	c.fninit();
	c.mov(dword[rsp + 768], 0x1f80);
	c.ldmxcsr(ptr[rsp + 768]);
	c.mov(rdi, ptr[rsp + args + 16]);
	c.movzx(esi, Xbyak::util::byte[rsp + args + 8]);
	c.movss(xmm0, ptr[rsp + args]);
	c.mov(rax, reinterpret_cast<uint64_t>(callback));
	c.call(rax); // SysV (timer, reset, leftover)
	c.fxrstor64(ptr[rsp]);
	for (int i = 0; i < 16; ++i) c.vinsertf128(Xbyak::Ymm(i), Xbyak::Ymm(i), ptr[rsp + 512 + 16 * i], 1);
	c.add(rsp, frame);
	for (const auto& reg: {r11, r10, r9, r8, rdi, rsi, rdx, rcx, rax}) c.pop(reg);
	c.popfq();
	c.lea(rsp, ptr[rsp + 24]);
	c.ret();
}
#endif
} // namespace DemonsSoulsSmoothStep
} // namespace Loader
