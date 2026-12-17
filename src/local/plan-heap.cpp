// KYTY_PLAN_HEAP (local-platform.h): the shader IR's heap, a unit of its own so that the IR (ir/Value.cpp, whose
// allocators call it whatever the switch says) links without the rest of the platform layer: the emulator and the IR's
// test programs (scalar_provenance_tests, resource_materialization_tests, resource_tracking_tests) list it.
#include "local-platform.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace LocalPlatform {

#if defined(_WIN32)

// (NoteMimallocHeap: main's heap choice, before any IR is made.)
static std::atomic<bool> g_plan_mimalloc {false};

void NoteMimallocHeap(bool mimalloc) {
	g_plan_mimalloc.store(mimalloc, std::memory_order_relaxed);
}

// (PlanHeap: the variable read and the heap made once.)
static void* MakePlanHeap() {
	const char* value = std::getenv("KYTY_PLAN_HEAP");
	if (value == nullptr || std::strcmp(value, "1") != 0) return nullptr;
	if (g_plan_mimalloc.load(std::memory_order_relaxed)) {
		std::printf("Plan heap (KYTY_PLAN_HEAP=1): not made, mimalloc being this process's heap (its threads' arenas); "
		            "the IR stays on it\n");
		std::fflush(stdout);
		return nullptr;
	}
	HANDLE heap = HeapCreate(0, 0, 0);
	if (heap == nullptr) {
		std::printf("Plan heap (KYTY_PLAN_HEAP=1): not made (error %lu); the IR stays on the process heap\n", GetLastError());
		std::fflush(stdout);
		return nullptr;
	}
	ULONG front_end = 2; // (the low-fragmentation heap: on by default since Vista; asked for all the same)
	const bool lfh  = HeapSetInformation(heap, HeapCompatibilityInformation, &front_end, sizeof(front_end)) != 0;
	std::printf("Plan heap (KYTY_PLAN_HEAP=1): the shader IR's values on a heap of their own (low-fragmentation front end "
	            "%s)\n",
	            lfh ? "on" : "not set");
	std::fflush(stdout);
	return heap;
}

void* PlanHeap() {
	static void* const heap = MakePlanHeap();
	return heap;
}

void* PlanHeapAllocate(void* heap, size_t bytes) {
	return HeapAlloc(static_cast<HANDLE>(heap), 0, bytes);
}

void PlanHeapFree(void* heap, void* block) {
	(void)HeapFree(static_cast<HANDLE>(heap), 0, block);
}

#else

// (PlanHeap: Windows only; glibc gives threads arenas of their own.)
static void* NoPlanHeap() {
	const char* value = std::getenv("KYTY_PLAN_HEAP");
	if (value != nullptr && std::strcmp(value, "1") == 0) {
		std::printf("Plan heap (KYTY_PLAN_HEAP=1): Windows only; the IR stays on the process heap\n");
		std::fflush(stdout);
	}
	return nullptr;
}

void* PlanHeap() {
	static void* const heap = NoPlanHeap();
	return heap;
}

void* PlanHeapAllocate(void* /*heap*/, size_t /*bytes*/) {
	return nullptr;
}

void PlanHeapFree(void* /*heap*/, void* /*block*/) {}

void NoteMimallocHeap(bool /*mimalloc*/) {}

#endif

} // namespace LocalPlatform
