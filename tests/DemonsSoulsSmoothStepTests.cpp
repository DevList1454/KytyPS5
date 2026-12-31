#include "common/abi.h"
#include "loader/demonsSoulsSmoothStep.h"
#include "loader/guestCode.h"

#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>

namespace {
using namespace Loader::DemonsSoulsSmoothStep;
constexpr float E = 1.0f / 59.94f, MaxStep = 0.1f;

void Check(bool pass, const char* text) {
	if (!pass) {
		std::fprintf(stderr, "smooth step: %s\n", text);
		std::abort();
	}
}

void TestPatterns() {
	using Loader::GuestCode::Pattern;
	// PPSA01341 01.007.000: eboot+0xb27f62, +0xb280e0 and +0xb2821e.
	constexpr std::array<uint8_t, 33> call {
	    0xe8, 0x09, 0x9c, 0xd0, 0xff, 0x48, 0x8b, 0xbb, 0xf0, 0x28, 0x00, 0x00, 0x41, 0x0f, 0xb6, 0xf5,
	    0xc5, 0xfb, 0x11, 0x45, 0xc0, 0xe8, 0x64, 0x01, 0x00, 0x00, 0x48, 0x8b, 0x83, 0xe8, 0x28, 0x00,
	    0x00};
	constexpr std::array<uint8_t, 104> entry {
	    0x55, 0x48, 0x89, 0xe5, 0x41, 0x56, 0x53, 0x48, 0x8d, 0x05, 0xba, 0xe1, 0x43, 0x02, 0x48, 0x8d,
	    0x0d, 0x93, 0x28, 0x3e, 0x02, 0x48, 0x89, 0xfb, 0x41, 0x89, 0xf6, 0x48, 0x8b, 0x00, 0xc5, 0xfa,
	    0x2a, 0x80, 0x00, 0x98, 0x22, 0x00, 0x48, 0x8b, 0x01, 0xc5, 0xfa, 0x5e, 0x40, 0x28, 0x48, 0x8d,
	    0x05, 0x9b, 0x42, 0x46, 0x02, 0x48, 0x8b, 0x38, 0xc5, 0xfa, 0x11, 0x05, 0x80, 0x33, 0x45, 0x02,
	    0x48, 0x85, 0xff, 0x74, 0x05, 0xe8, 0x66, 0x5c, 0x0b, 0x00, 0x48, 0x8d, 0x7b, 0x08, 0xe8, 0x3d,
	    0x9a, 0xd0, 0xff, 0xff, 0x43, 0x34, 0x75, 0x12, 0xc5, 0xfa, 0x10, 0x0d, 0x60, 0x33, 0x45, 0x02,
	    0xc5, 0xf2, 0x5a, 0xd1, 0xc5, 0xfb, 0x5c, 0xd2};
	constexpr std::array<uint8_t, 93> tail {
	    0x45, 0x84, 0xf6, 0x74, 0x10, 0xc5, 0xf8, 0x28, 0xd9, 0xc5, 0xfa, 0x11, 0x4b, 0x20, 0xc7, 0x43,
	    0x28, 0x00, 0x00, 0x00, 0x00, 0x48, 0x8b, 0x05, 0xf6, 0x0b, 0x45, 0x02, 0xc5, 0xd8, 0x57, 0xe4,
	    0xc5, 0xfa, 0x10, 0x00, 0xc5, 0xfa, 0xc2, 0xe4, 0x01, 0xc4, 0xe3, 0x79, 0x4a, 0xc1, 0x40, 0xc5,
	    0xf8, 0x2e, 0xc3, 0x76, 0x09, 0xc5, 0xf8, 0x28, 0xd8, 0xc5, 0xfa, 0x11, 0x43, 0x20, 0x48, 0x8b,
	    0x05, 0xcd, 0x0c, 0x45, 0x02, 0xc5, 0xfa, 0x10, 0x00, 0xc5, 0xf8, 0x2e, 0xd8, 0x76, 0x09, 0xc5,
	    0xf8, 0x28, 0xd8, 0xc5, 0xfa, 0x11, 0x43, 0x20, 0xc5, 0xfa, 0x11, 0x5b, 0x24};
	const Pattern site(StepCall), start(Prologue), end(Clamp);
	Check(site.Valid() && site.Size() == call.size() && site.Matches(call.data()), "call pattern");
	Check(start.Valid() && start.Size() == entry.size() && start.Matches(entry.data()), "step prologue");
	Check(end.Valid() && end.Size() == tail.size() && end.Matches(tail.data()), "reset, clamps and store");
	auto target = [](const auto& code, size_t at, uint64_t base) {
		return RipTarget(code.data(), at) - reinterpret_cast<uint64_t>(code.data()) + base;
	};
	Check(call[CallAt] == 0xe8 && 0xb27f62 + CallAt == 0xb27f77 && target(call, CallAt + 1, 0xb27f62) == 0xb280e0,
	      "step call displacement");
	Check(target(call, 1, 0xb27f62) == 0x831b70, "negative clock displacement");
	Check(target(entry, ExpectedStore, 0xb280e0) == 0x2f7b4a0 && target(entry, ExpectedLoad, 0xb280e0) == 0x2f7b4a0,
	      "expected step store and reload");
	Check(0xb280e0 + ClampAt == 0xb2821e && target(tail, MinLoad, 0xb2821e) == 0x2f78e30 &&
	      target(tail, MaxLoad, 0xb2821e) == 0x2f78f30, "min and max pointer slots");
	auto moved = call;
	moved[CallAt + 1] ^= 1;
	Check(site.Matches(moved.data()), "relocated call");
	moved[CallAt] = 0xe9;
	Check(!site.Matches(moved.data()), "patched call");
	auto changed = tail;
	changed.back() = 0x20;
	Check(!end.Matches(changed.data()), "changed unconsumed step store");
}

void TestClampPointers() {
	ClampPointers clamps;
	unsigned queries = 0;
	constexpr uint64_t expected = 0x1000, minimum = 0x2000, maximum = 0x3000;
	auto readable = [&](uint64_t address, size_t size) {
		++queries;
		Check(size == sizeof(float), "check the entire clamp float");
		return address == minimum || address == maximum;
	};
	Check(!clamps.Resolve(0, 0, expected, readable), "slots still empty on first callback");
	Check(!clamps.Resolve(minimum, 0, expected, readable), "only one constructor has run");
	Check(!clamps.Resolve(minimum, minimum, expected, readable), "aliased clamps");
	Check(!clamps.Resolve(expected, maximum, expected, readable), "clamp aliases expected step");
	Check(queries == 0, "reject invalid pairs before querying mappings");
	Check(!clamps.Resolve(minimum, 0x4000, expected, readable), "unreadable maximum");
	Check(!clamps.Resolve(minimum, 0x4000, expected, readable) && queries == 2, "cache failed check");
	Check(clamps.Resolve(minimum, maximum, expected, readable) && queries == 4, "retry after maximum changes");
	Check(clamps.minimum == minimum && clamps.maximum == maximum, "cache resolved pointers");
	Check(clamps.Resolve(minimum, maximum, expected, readable) && queries == 4, "reuse successful check");
	Check(!clamps.Resolve(0, maximum, expected, readable), "invalidate when minimum disappears");
	Check(clamps.Resolve(minimum, maximum, expected, readable) && queries == 6, "retry after minimum changes");
}

void TestWindow() {
	Check(ParseWindow(nullptr) == 0, "unset");
	for (const char* value: {"", "0", "1", "33", "-8", "+8", " 8", "8 ", "8.0", "8x", "4294967304"})
		Check(ParseWindow(value) == 0, "invalid window");
	Check(ParseWindow("2") == 2 && ParseWindow("8") == 8 && ParseWindow("32") == 32, "valid windows");
}

void TestPacing(unsigned window) {
	Filter filter(window);
	double now = 100;
	Check(!filter.Update(now, false, E, -1, MaxStep, 0).replace, "first sample belongs to the game");
	// Both 60 Hz and the game's own limit, starting with a late frame.
	for (double interval: {1.0 / 60, double(E)}) {
		const double start = now;
		for (int i = 1; i <= 6000; ++i) {
			now = start + i * interval + (i % 3 == 1 ? 0.0015 : i % 3 == 2 ? -0.0015 : 0);
			const auto r = filter.Update(now, false, E, -1, MaxStep, 0);
			Check(r.replace && r.step == E, "constant 60 fps step despite clock jitter");
		}
		filter.Update(now, true, E, -1, MaxStep, 0);
	}
	for (unsigned i = 0; i < window * 3; ++i) {
		now += 0.022;
		const auto r = filter.Update(now, false, E, -1, MaxStep, 0);
		Check(r.replace && r.step >= E && r.step <= 0.022001, "ramp to 22 ms");
		if (i >= window) Check(std::abs(r.step - 0.022) < 1e-8, "steady 22 ms");
	}
	// A single long interval is spread over exactly one window, even after a load pause.
	for (double delay: {0.070, 25.0}) {
		for (unsigned i = 0; i <= window; ++i) {
			now += i == 0 ? delay : 0.022;
			const auto r = filter.Update(now, false, E, -1, MaxStep, 0);
			const double limited = std::min(delay, double(MaxStep));
			const double extra   = i == window ? 0 : (limited - 0.022) / window;
			Check(std::abs(r.measured - (i == 0 ? limited : 0.022)) < 1e-10, "limit before averaging");
			Check(std::abs(r.step - (0.022 + extra)) < 1e-8, "one long frame");
		}
	}
	for (unsigned i = 0; i < window + 4; ++i) {
		now += 10;
		const auto r = filter.Update(now, false, E, -1, MaxStep, 0);
		Check(r.step <= MaxStep && (i < window || r.step == MaxStep), "repeated load pauses");
	}
	Check(!filter.Update(now, true, E, -1, MaxStep, 0.08f).replace, "reset bypasses filter");
	Check(filter.Update(now + E, false, E, -1, MaxStep, 0).step == E, "reset clears history and carry");
}

void TestSum(unsigned window) {
	Filter filter(window);
	double now = 0, issued = 0, measured = 0, variation = 0, raw_variation = 0;
	double rounding = 0;
	double last = E, raw = E;
	float leftover = 0;
	filter.Update(now, false, E, -1, MaxStep, 0);
	for (int i = 0; i < 100000; ++i) {
		const double dt = i % 1783 == 21 ? 3.0 : 0.018 + (i * 13 % 19) * 0.00055;
		now += dt;
		const auto r = filter.Update(now, false, E, -1, MaxStep, leftover);
		Check(r.replace && r.step >= E && r.step <= MaxStep, "step bounds");
		issued += double(r.step) - leftover;
		rounding += 0.5 * std::numeric_limits<float>::epsilon() * r.step;
		measured += std::min(dt, double(MaxStep));
		const double fresh = double(r.step) - leftover;
		variation += std::abs(fresh - last);
		raw_variation += std::abs(r.measured - raw);
		last = fresh;
		raw  = r.measured;
		leftover = i % 509 < 2 ? r.step : 0;
	}
	Check(variation < raw_variation * 0.65, "reduced jitter");
	Check(std::abs(issued - measured) < measured * 0.002, "long-run speed within 0.2 percent");
	// Drain the ring. At a full reserve, rounding down can discard up to half an ulp per step.
	for (unsigned i = 0; i < window; ++i) {
		now += E;
		const auto r = filter.Update(now, false, E, -1, MaxStep, leftover);
		issued += double(r.step) - leftover;
		rounding += 0.5 * std::numeric_limits<float>::epsilon() * r.step;
		measured += E;
		leftover = 0;
	}
	Check(std::abs(measured - issued - 0.002) < rounding, "drift bounded by float rounding");
}

void TestLeftover() {
	Filter filter;
	double now = 0;
	filter.Update(now, false, E, -1, MaxStep, 0);
	float owed = 0;
	for (int i = 1; i <= 7; ++i) {
		now += E;
		const auto r = filter.Update(now, false, E, -1, MaxStep, owed);
		Check(std::abs(r.step - std::min(double(MaxStep), i * double(E))) < 1e-7, "unconsumed updates");
		owed = r.step;
	}
	now += E;
	const auto next = filter.Update(now, false, E, -1, MaxStep, 0);
	Check(next.replace && next.step == E, "combined cap overflow is dropped");
}

void TestStalledUpdates(unsigned window) {
	for (float minimum: {-1.0f, 0.008f}) {
		Filter filter(window);
		double now = 0;
		filter.Update(now, false, E, minimum, MaxStep, 0);
		for (int i = 0; i < 600; ++i) {
			now += MaxStep;
			const auto r = filter.Update(now, false, E, minimum, MaxStep, MaxStep);
			Check(r.replace && r.step == MaxStep, "unconsumed time fills the entire cap");
		}
		unsigned slow = 0;
		for (unsigned i = 1; i <= 3 * window; ++i) {
			now += 0.020;
			const auto r = filter.Update(now, false, E, minimum, MaxStep, 0);
			if (r.step > 0.025f) ++slow;
			const double mean = 0.020 + (MaxStep - 0.020) * (window - std::min(i, window)) / window;
			Check(r.replace && std::abs(r.step - mean) < 1e-8, "only the moving average survives a stall");
		}
		Check(slow <= window, "no prolonged catch-up after 600 stalled frames");
	}
}

void TestLoweredMinimum(unsigned window) {
	Filter filter(window);
	double now = 0;
	filter.Update(now, false, E, -1, MaxStep, 0);
	constexpr float minimum = 0.008f;
	for (double dt: {0.012, 0.004}) {
		for (unsigned i = 0; i < window; ++i) {
			now += dt;
			const auto r = filter.Update(now, false, E, minimum, MaxStep, 0);
			Check(r.replace && r.step >= minimum && r.step < E, "explicit minimum allows steps below expected");
			if (i + 1 == window)
				Check(std::abs(r.step - std::max(dt, double(minimum))) < 1e-8, "respect lowered minimum");
		}
	}
}

void TestBadInputs() {
	constexpr float nan = std::numeric_limits<float>::quiet_NaN(), inf = std::numeric_limits<float>::infinity();
	Filter filter;
	filter.Update(1, false, E, -1, MaxStep, 0);
	Check(!filter.Update(0, false, E, -1, MaxStep, 0).replace, "clock moved backwards");
	Check(filter.Update(E, false, E, -1, MaxStep, 0).step == E, "reseed on backwards clock");
	for (float bad: {nan, inf, -inf, 0.0f, -0.1f}) {
		Check(!filter.Update(1, false, bad, -1, MaxStep, 0).replace, "bad expected step");
		Check(!filter.Update(2, false, E, -1, bad, 0).replace, "bad maximum");
	}
	for (float bad: {nan, inf, -inf}) {
		Check(!filter.Update(bad, false, E, -1, MaxStep, 0).replace, "bad timestamp");
		Check(!filter.Update(3, false, E, bad, MaxStep, 0).replace, "bad minimum");
		Check(!filter.Update(4, false, E, -1, MaxStep, bad).replace, "bad leftover");
	}
	Check(!filter.Update(5, false, E, 0.2f, MaxStep, 0).replace, "inverted clamp");
	Check(filter.Update(5 + double(E), false, E, -1, MaxStep, 0).step == E, "recover on next valid interval");
	Check(!filter.Update(5.5, false, E, -1, MaxStep, 100).replace, "implausible leftover");
	filter.Update(6, true, E, -1, MaxStep, 0);
	Check(filter.Update(6 + double(E), false, E, 0.025f, MaxStep, 0).step == 0.025f, "explicit minimum");
	Check(!filter.Update(nan, false, E, -1, MaxStep, 0).replace, "missing clock");
	Check(!filter.Update(8, false, E, -1, MaxStep, 0).replace, "need a fresh clock sample");
	Check(filter.Update(8 + double(E), false, E, -1, MaxStep, 0).step == E, "recovery after invalid samples");
	filter.Update(9, false, E, -1, MaxStep, MaxStep);
	Check(!filter.Skip(10).replace, "unresolved clamps leave the game step alone");
	const auto resumed = filter.Update(10 + double(E), false, E, -1, MaxStep, 0);
	Check(resumed.replace && resumed.measured == E && resumed.step == E, "reseed from the last bypassed clock sample");
}

#if defined(__x86_64__) || defined(_M_X64)
Filter test_filter;
uint8_t* callback_timer = nullptr;
unsigned callback_reset = 0, callbacks = 0;
float    callback_leftover = 0;

void KYTY_SYSV_ABI Callback(uint8_t* timer, unsigned reset, float leftover) {
	callback_timer    = timer;
	callback_reset    = reset;
	callback_leftover = leftover;
	++callbacks;
	ApplyStep(test_filter, timer, reset != 0, leftover, E, -1, MaxStep);
}

void TestThunk() {
	using namespace Xbyak::util;
	constexpr float game = 0.025f, pending = 0.012f;
	std::array<uint8_t, 0x40> timer {};
	std::array<uint64_t, 5> observed {};
	std::array<uint8_t, 512> vectors {};
	for (size_t i = 0; i < vectors.size(); ++i) vectors[i] = static_cast<uint8_t>(i * 13 + 5);
	const auto volatile_regs = {rax, rcx, rdx, rsi, rdi, r8, r9, r10, r11};
	Xbyak::ClearError();
	Xbyak::CodeGenerator c(4096);
	const auto* original = c.getCurr();
	c.mov(rax, reinterpret_cast<uint64_t>(observed.data()));
	c.mov(ptr[rax], rdi);
	c.mov(ptr[rax + 8], rsi);
	c.mov(ptr[rax + 16], rsp);
	c.inc(qword[rax + 24]);
	c.mov(rax, std::bit_cast<uint64_t>(double(E)));
	c.mov(ptr[rdi + 0x10], rax);
	c.mov(dword[rdi + 0x20], std::bit_cast<uint32_t>(game));
	c.mov(dword[rdi + 0x24], std::bit_cast<uint32_t>(game));
	c.mov(dword[rdi + 0x28], 0x12345678);
	c.mov(rax, reinterpret_cast<uint64_t>(vectors.data()));
	for (int i = 0; i < 16; ++i) c.vmovdqu(Xbyak::Ymm(i), ptr[rax + 32 * i]);
	c.mov(dword[rsp - 8], 0x5fa0);
	c.ldmxcsr(ptr[rsp - 8]);
	c.mov(word[rsp - 8], 0x077f);
	c.fldcw(ptr[rsp - 8]);
	c.fld1();
	unsigned index = 0;
	for (const auto& reg: volatile_regs) c.mov(reg, UINT64_C(0xaabbccdd00000000) + ++index);
	c.cmp(rax, r11);
	c.ret();

	const auto* callback = c.getCurr();
	c.mov(rax, reinterpret_cast<uint64_t>(&observed[4]));
	c.mov(ptr[rax], rsp);
	c.sub(rsp, 8);
	c.mov(rax, reinterpret_cast<uint64_t>(&Callback));
	c.call(rax);
	c.add(rsp, 8);
	c.fninit();
	c.vzeroall();
	for (const auto& reg: volatile_regs) c.xor_(reg, reg);
	c.ret();

	const auto* thunk = c.getCurr();
	EmitThunk(c, original, callback);

	// SysV (timer, reset, target, snapshot). Restore the runner's FP environment before returning to C++.
	const auto* run = c.getCurr();
	c.push(r12);
	c.mov(r12, rcx);
	c.sub(rsp, 512);
	constexpr uint8_t save_fp[] {0x48, 0x0f, 0xae, 0x04, 0x24};
	c.db(save_fp, sizeof(save_fp));
	c.fninit();
	c.call(rdx);
	unsigned offset = 0;
	for (const auto& reg: volatile_regs) {
		c.mov(ptr[r12 + offset], reg);
		offset += 8;
	}
	c.pushfq();
	c.pop(qword[r12 + offset]);
	c.stmxcsr(ptr[r12 + offset + 8]);
	c.fnstcw(ptr[r12 + offset + 12]);
	c.fstp(qword[r12 + offset + 16]);
	for (int i = 0; i < 16; ++i) c.vmovdqu(ptr[r12 + offset + 24 + 32 * i], Xbyak::Ymm(i));
	c.vzeroupper();
	c.fxrstor64(ptr[rsp]);
	c.add(rsp, 512);
	c.pop(r12);
	c.ret();
	c.ready();
	Check(!Xbyak::GetError(), "thunk generation");

	using Run = KYTY_SYSV_ABI void (*)(uint8_t*, uint64_t, const void*, void*);
	const auto runner = reinterpret_cast<Run>(reinterpret_cast<uintptr_t>(run));
	for (unsigned reset: {0u, 1u}) {
		std::array<uint8_t, 9 * 8 + 24 + 512> direct {}, hooked {};
		const uint64_t argument = 0xabcdef00u | reset;
		runner(timer.data(), argument, original, direct.data());
		observed.fill(0);
		timer.fill(0);
		std::memcpy(timer.data() + 0x24, &pending, sizeof(pending));
		test_filter.Update(0, true, E, -1, MaxStep, 0);
		const auto before = callbacks;
		runner(timer.data(), argument, thunk, hooked.data());
		Check(observed[0] == reinterpret_cast<uint64_t>(timer.data()) && observed[1] == argument && observed[3] == 1,
		      "original receives both arguments once");
		Check(observed[2] % 16 == 8 && observed[4] % 16 == 8, "both callees have aligned stacks");
		Check(callback_timer == timer.data() && callbacks == before + 1 && callback_reset == reset &&
		      callback_leftover == pending, "callback gets saved timer, SIL and entry leftover");
		Check(direct == hooked, "GPRs, flags, MXCSR, x87 and YMM state survive callback");
		float step = 0, unconsumed = 0;
		uint32_t rounding = 0;
		std::memcpy(&step, timer.data() + 0x20, sizeof(step));
		std::memcpy(&unconsumed, timer.data() + 0x24, sizeof(unconsumed));
		std::memcpy(&rounding, timer.data() + 0x28, sizeof(rounding));
		Check(step == (reset ? game : E + pending) && step == unconsumed, "both timer stores and reset bypass");
		Check(rounding == 0x12345678, "game rounding state untouched");
	}
}
#endif
} // namespace

int main() {
	TestPatterns();
	TestClampPointers();
	TestWindow();
	for (unsigned window: {2u, 8u, 32u}) {
		TestPacing(window);
		TestSum(window);
		TestStalledUpdates(window);
		TestLoweredMinimum(window);
	}
	TestLeftover();
	TestBadInputs();
#if defined(__x86_64__) || defined(_M_X64)
	TestThunk();
#endif
	std::puts("Demon's Souls smooth step tests passed");
}
