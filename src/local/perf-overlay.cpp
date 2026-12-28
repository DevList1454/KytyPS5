#include "perf-overlay.h"

#include "fresh-memory.h"
#include "live-census.h"
#include "local-platform.h"
#include "overlay-tally.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <mutex>
#include <string_view>
#include <thread>
#include <type_traits>
#include <utility>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <intrin.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <psapi.h>
#include <tlhelp32.h>
#include <cwchar>
#include <cwctype>
#undef min
#undef max
#else
#include <cpuid.h>
#include <dlfcn.h>
#if defined(__linux__)
#include <dirent.h>
#include <time.h>
#include <unistd.h>
#endif
#endif

// The detailed panel's sampling (a diagnostic switch, poked live): 1 the GPU's sensors, 2 the cores' clocks (performance
// counters), 4 the rest (processor times, threads, memory); 0 none.
extern "C" {
[[gnu::used]] volatile std::atomic<uint32_t> kyty_local_overlay_sampling {7};
}

namespace PerfOverlay {

namespace {

// Each flip's time and the render thread's totals at it (one writer: the GPU thread).
struct FlipNote {
	std::atomic<int64_t>  ns {0}, idle_ns {0};
	std::atomic<int64_t>  waits_ns[LiveCensus::Waits] {};
	std::atomic<uint64_t> made_bytes {0};
	std::atomic<uint32_t> work[GpuThreadWork::Kinds] {};
};
constexpr size_t      Ring = 8192;
FlipNote              g_ring[Ring];
std::atomic<uint64_t> g_flips {0};

// How often each kind of work was met on the GPU thread, since the start (the work sampler's; it runs while the panel is on).
std::atomic<uint32_t> g_work[GpuThreadWork::Kinds] {};
constexpr int64_t     WorkSampleNs = 500'000;

std::mutex g_long_mutex;
LongFrame  g_long;           // (g_long_mutex) seconds_ago unset
int64_t    g_long_end_ns = 0; // (g_long_mutex)

// A frame that long, and half as long again as the one before it, is a stutter; one of 5 s or more a pause.
constexpr int64_t StutterNs = 20'000'000, PauseNs = 5'000'000'000;
bool IsStutter(int64_t frame_ns, int64_t before_ns) {
	return frame_ns > StutterNs && frame_ns < PauseNs && frame_ns * 2 > before_ns * 3;
}

std::atomic<const char*> g_upscale_name {nullptr};
std::atomic<uint64_t>    g_upscale_heights {0}; // render | output << 32
std::atomic<bool>        g_upscale_done {false};
std::atomic<int64_t>     g_upscale_ns {0};
std::atomic<const char*> g_fsr_name {"FSR"};

std::mutex            g_threads_mutex;
std::vector<uint64_t> g_new_threads; // (g_threads_mutex) the game's threads the sampling thread has not taken over yet

std::mutex     g_machine_mutex;
Machine        g_machine; // (g_machine_mutex)
std::once_flag g_machine_started;

int64_t NowNs() {
	return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
	    .count();
}

int64_t FlipNs(uint64_t flip) {
	return g_ring[flip % Ring].ns.load(std::memory_order_relaxed);
}

// The render thread's part of the time from flip `a` to flip `b`, each kind divided by `frames`.
Split SplitOf(const FlipNote& a, const FlipNote& b, double frames) {
	const auto ms = [&](const std::atomic<int64_t>& from, const std::atomic<int64_t>& to) {
		return static_cast<double>(to.load(std::memory_order_relaxed) - from.load(std::memory_order_relaxed)) / 1e6 / frames;
	};
	Split split;
	split.frame    = ms(a.ns, b.ns);
	split.guest    = ms(a.idle_ns, b.idle_ns);
	split.shaders  = ms(a.waits_ns[LiveCensus::WaitCompile], b.waits_ns[LiveCensus::WaitCompile]);
	split.record   = ms(a.waits_ns[LiveCensus::WaitRecord], b.waits_ns[LiveCensus::WaitRecord]);
	split.gpu      = ms(a.waits_ns[LiveCensus::WaitGpu], b.waits_ns[LiveCensus::WaitGpu]) +
	                 ms(a.waits_ns[LiveCensus::WaitFlip], b.waits_ns[LiveCensus::WaitFlip]);
	split.readback = ms(a.waits_ns[LiveCensus::WaitReadback], b.waits_ns[LiveCensus::WaitReadback]) +
	                 ms(a.waits_ns[LiveCensus::WaitDownload], b.waits_ns[LiveCensus::WaitDownload]);
	// The work: the time not waited, by how often each kind was met. (Fewer than 8 in all say nothing.)
	uint32_t met[GpuThreadWork::Kinds] {}, all = 0;
	for (uint32_t kind = 0; kind < GpuThreadWork::Kinds; ++kind) {
		met[kind] = b.work[kind].load(std::memory_order_relaxed) - a.work[kind].load(std::memory_order_relaxed);
		if (kind != GpuThreadWork::Waiting) all += met[kind];
	}
	split.by_kind = all >= 8;
	for (uint32_t kind = 0; split.by_kind && kind < GpuThreadWork::Kinds; ++kind)
		if (kind != GpuThreadWork::Waiting) split.work[kind] = split.Work() * met[kind] / all;
	return split;
}

// The processor's brand string without trademarks, generation and core count ("Intel Core i9-14900K").
std::string CpuName() {
	char brand[49] {};
#if defined(_WIN32)
	int regs[4] {};
	__cpuid(regs, static_cast<int>(0x80000000u));
	if (static_cast<uint32_t>(regs[0]) < 0x80000004u) return {};
	for (int i = 0; i < 3; ++i) {
		__cpuid(regs, static_cast<int>(0x80000002u) + i);
		std::memcpy(brand + 16 * i, regs, 16);
	}
#else
	uint32_t regs[4] {};
	if (__get_cpuid_max(0x80000000u, nullptr) < 0x80000004u) return {};
	for (uint32_t i = 0; i < 3; ++i) {
		__get_cpuid(0x80000002u + i, &regs[0], &regs[1], &regs[2], &regs[3]);
		std::memcpy(brand + 16 * i, regs, 16);
	}
#endif
	std::string name = brand;
	for (const std::string_view text: {"(R)", "(TM)", "(tm)", " CPU", " Processor"})
		for (size_t at; (at = name.find(text)) != std::string::npos;) name.erase(at, text.size());
	for (const std::string_view tail: {" @", " with "})
		if (const auto at = name.find(tail); at != std::string::npos) name.erase(at);
	if (const auto at = name.find("-Core"); at != std::string::npos) { // "AMD Ryzen 9 5950X 16-Core"
		const auto word  = name.rfind(' ', at);
		const auto first = word == std::string::npos ? at : word;
		name.erase(first, at + 5 - first);
	}
	if (const auto at = name.find(" Gen "); at != std::string::npos && at < 6) name.erase(0, at + 5); // "13th Gen "
	std::string compact;
	for (const char c: name)
		if (c != ' ' || (!compact.empty() && compact.back() != ' ')) compact.push_back(c);
	while (!compact.empty() && compact.back() == ' ') compact.pop_back();
	return compact;
}

void Publish(Machine&& machine) {
	machine.valid = true;
	std::lock_guard lock(g_machine_mutex);
	g_machine = std::move(machine);
}

// The game's memory: what of its 64 KiB granules was ever written (fresh-memory.h), so at most as much is resident.
uint64_t GameMemory() {
	const auto* state = FreshMemory::Get();
	if (state == nullptr) return 0;
	uint64_t granules = 0;
	for (uint64_t word = 0; word < (state->granules + 63) / 64; ++word)
		granules += static_cast<uint64_t>(std::popcount(state->written[word].load(std::memory_order_relaxed)));
	return std::min(granules << FreshMemory::GranuleBits, state->size);
}

// Other programs' part of the processor: all of its busy time less this process's, over the last 5 s of samples.
class OtherPrograms {
public:
	// (In one unit of time each: the processors' time in all, what of it was busy, and this process's.)
	float Note(uint64_t all, uint64_t busy, uint64_t own) {
		m_samples[m_count % m_samples.size()] = {all, busy, own};
		++m_count;
		const auto&  first = m_samples[m_count <= m_samples.size() ? 0 : m_count % m_samples.size()];
		const double time = static_cast<double>(all - first.all), used = static_cast<double>(busy - first.busy),
		             ours = static_cast<double>(own - first.own);
		return time > 0 ? static_cast<float>(std::clamp((used - ours) / time, 0.0, 1.0)) : 0.0f;
	}
	void Reset() { m_count = 0; }

private:
	struct Sample {
		uint64_t all, busy, own;
	};
	std::array<Sample, 11> m_samples {};
	size_t                 m_count = 0;
};

// The link's best while sampled.
void KeepBestLink(Machine* machine, uint32_t (&best)[2]) {
	if (machine->pcie_generation * machine->pcie_lanes > best[0] * best[1]) best[0] = machine->pcie_generation, best[1] = machine->pcie_lanes;
	machine->pcie_generation = best[0], machine->pcie_lanes = best[1];
}

// A driver's library, loaded by name from where the system keeps it.
struct Library {
#if defined(_WIN32)
	HMODULE handle = nullptr;
	bool    Open(const wchar_t* name) {
		handle = LoadLibraryExW(name, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
		return handle != nullptr;
	}
	template <typename Function>
	bool Load(Function& function, const char* symbol) const {
		function = reinterpret_cast<Function>(reinterpret_cast<void*>(GetProcAddress(handle, symbol)));
		return function != nullptr;
	}
#else
	void* handle = nullptr;
	bool  Open(const char* name) {
		handle = dlopen(name, RTLD_NOW | RTLD_LOCAL);
		return handle != nullptr;
	}
	template <typename Function>
	bool Load(Function& function, const char* symbol) const {
		function = reinterpret_cast<Function>(dlsym(handle, symbol));
		return function != nullptr;
	}
#endif
};

// NVIDIA's management library (the driver's), the few calls the panel makes by their C ABI.
struct Nvml {
	using Init    = int (*)();
	using Count   = int (*)(unsigned int*);
	using ByIndex = int (*)(unsigned int, void**);
	using Uuid    = int (*)(void*, char*, unsigned int);
	using Rates   = int (*)(void*, unsigned int*);      // nvmlUtilization_t: GPU and memory %
	using Value   = int (*)(void*, int, unsigned int*); // a temperature by sensor, a clock by kind
	using Power   = int (*)(void*, unsigned int*);      // milliwatts
	static constexpr int TemperatureGpu = 0, ClockGraphics = 0;

	Library library;
	Rates   rates       = nullptr;
	Value   temperature = nullptr, clock = nullptr;
	Power   power       = nullptr;
	Power   link_generation = nullptr, link_width = nullptr; // (not asked of an old driver that lacks them)
	void*   device          = nullptr;

	bool Open(const GpuId& gpu) {
#if defined(_WIN32)
		if (!library.Open(L"nvml.dll")) {
			// (Drivers before 2019 kept it with nvidia-smi.)
			wchar_t path[MAX_PATH] {};
			if (ExpandEnvironmentStringsW(L"%ProgramW6432%\\NVIDIA Corporation\\NVSMI\\nvml.dll", path, MAX_PATH) != 0)
				library.handle = LoadLibraryExW(path, nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
			if (library.handle == nullptr) return false;
		}
#else
		if (!library.Open("libnvidia-ml.so.1")) return false;
#endif
		Init    init     = nullptr;
		Count   count    = nullptr;
		ByIndex by_index = nullptr;
		Uuid    get_uuid = nullptr;
		if (!library.Load(init, "nvmlInit_v2") || !library.Load(count, "nvmlDeviceGetCount_v2") ||
		    !library.Load(by_index, "nvmlDeviceGetHandleByIndex_v2") || !library.Load(get_uuid, "nvmlDeviceGetUUID") ||
		    !library.Load(rates, "nvmlDeviceGetUtilizationRates") || !library.Load(temperature, "nvmlDeviceGetTemperature") ||
		    !library.Load(clock, "nvmlDeviceGetClockInfo") || !library.Load(power, "nvmlDeviceGetPowerUsage") || init() != 0)
			return false;
		(void)library.Load(link_generation, "nvmlDeviceGetCurrPcieLinkGeneration");
		(void)library.Load(link_width, "nvmlDeviceGetCurrPcieLinkWidth");
		// NVML's id of a GPU is the Vulkan device's UUID ("GPU-xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx").
		char        wanted[48] {};
		const auto& u = gpu.uuid;
		std::snprintf(wanted, sizeof(wanted), "GPU-%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x", u[0],
		              u[1], u[2], u[3], u[4], u[5], u[6], u[7], u[8], u[9], u[10], u[11], u[12], u[13], u[14], u[15]);
		unsigned int devices = 0;
		if (count(&devices) != 0) return false;
		for (unsigned int i = 0; i < devices && device == nullptr; ++i) {
			void* handle = nullptr;
			char  text[96] {};
			if (by_index(i, &handle) == 0 && get_uuid(handle, text, sizeof(text)) == 0 && Same(text, wanted)) device = handle;
		}
		// (One NVIDIA GPU: that one.)
		if (device == nullptr && devices == 1) (void)by_index(0, &device);
		return device != nullptr;
	}
	static bool Same(const char* a, const char* b) {
		for (; *a != '\0' && std::tolower(static_cast<unsigned char>(*a)) == *b; ++a, ++b) {}
		return std::tolower(static_cast<unsigned char>(*a)) == *b;
	}

	void Sample(Machine* machine) const {
		unsigned int load[2] {}, value = 0;
		if (rates(device, load) == 0) {
			machine->gpu_load  = load[0];
			machine->gpu_valid = true;
		}
		if (temperature(device, TemperatureGpu, &value) == 0) machine->gpu_temperature = value;
		if (clock(device, ClockGraphics, &value) == 0) machine->gpu_clock = value;
		if (power(device, &value) == 0) machine->gpu_power = (value + 500) / 1000;
		if (link_generation != nullptr && link_generation(device, &value) == 0) machine->pcie_generation = value;
		if (link_width != nullptr && link_width(device, &value) == 0) machine->pcie_lanes = value;
	}
};

#if defined(_WIN32)

// AMD's display library (the driver's atiadlxx.dll): the sensors of its performance log, by their numbers there.
struct Adl {
	enum Sensor { Clock = 1, TemperatureEdge = 8, Activity = 19, AsicPower = 23, LinkSpeed = 40, LinkLanes = 41, BoardPower = 73 };
	struct AdapterInfo {
		int  size, index;
		char udid[256];
		int  bus, device, function, vendor;
		char name[256], display[256];
		int  present, exists;
		char driver[256], driver_ext[256], pnp[256];
		int  os_index;
	};
	struct Log {
		int size;
		struct {
			int supported, value;
		} sensors[256];
	};
	using Allocate = void*(__stdcall*)(int);
	using Create   = int (*)(Allocate, int, void**);
	using Count    = int (*)(void*, int*);
	using Info     = int (*)(void*, AdapterInfo*, int);
	using Query    = int (*)(void*, int, Log*);

	Library library;
	Query   query   = nullptr;
	void*   context = nullptr;
	int     adapter = -1;
	Log     log {};

	static void* __stdcall Memory(int size) { return std::malloc(static_cast<size_t>(size)); }

	bool Open(const GpuId& gpu) {
		Create create = nullptr;
		Count  count  = nullptr;
		Info   info   = nullptr;
		int    found  = 0;
		if (!library.Open(L"atiadlxx.dll") || !library.Load(create, "ADL2_Main_Control_Create") ||
		    !library.Load(count, "ADL2_Adapter_NumberOfAdapters_Get") || !library.Load(info, "ADL2_Adapter_AdapterInfo_Get") ||
		    !library.Load(query, "ADL2_New_QueryPMLogData_Get") || create(&Memory, 1, &context) != 0 ||
		    count(context, &found) != 0 || found <= 0)
			return false;
		std::vector<AdapterInfo> adapters(static_cast<size_t>(found));
		if (info(context, adapters.data(), found * static_cast<int>(sizeof(AdapterInfo))) != 0) return false;
		// (An adapter is listed once a display output. The Vulkan device's by its place on the bus; that not known, the
		// first one.)
		for (const auto& a: adapters)
			if (adapter < 0 && static_cast<uint32_t>(a.bus) == gpu.pci_bus && static_cast<uint32_t>(a.device) == gpu.pci_device &&
			    static_cast<uint32_t>(a.function) == gpu.pci_function)
				adapter = a.index;
		if (adapter < 0 && gpu.pci_bus == 0 && gpu.pci_device == 0) adapter = adapters.front().index;
		return adapter >= 0;
	}

	void Sample(Machine* machine) {
		if (query(context, adapter, &log) != 0) return;
		const auto value = [&](Sensor sensor) {
			return log.sensors[sensor].supported != 0 ? static_cast<uint32_t>(std::max(log.sensors[sensor].value, 0)) : 0u;
		};
		machine->gpu_valid       = log.sensors[Activity].supported != 0;
		machine->gpu_load        = std::min(value(Activity), 100u);
		machine->gpu_clock       = value(Clock);
		machine->gpu_temperature = value(TemperatureEdge);
		machine->gpu_power       = log.sensors[BoardPower].supported != 0 ? value(BoardPower) : value(AsicPower);
		// (The generation less one: 3 on a PCIe 4.0 x16 board that took 28.8 GB/s. It is the board's link; Windows' own
		// property of the GPU has the one inside the card, between its bridge and its chip.)
		if (log.sensors[LinkSpeed].supported != 0 && value(LinkSpeed) < 6 && value(LinkLanes) != 0) {
			machine->pcie_generation = value(LinkSpeed) + 1;
			machine->pcie_lanes      = value(LinkLanes);
		}
	}
};

// The logical processors' effective clocks as Task Manager shows them: each one's nominal frequency times its
// "% Processor Performance" (performance counters, pdh.dll).
struct Clocks {
	using Open    = PDH_STATUS(WINAPI*)(LPCWSTR, DWORD_PTR, PDH_HQUERY*);
	using Add     = PDH_STATUS(WINAPI*)(PDH_HQUERY, LPCWSTR, DWORD_PTR, PDH_HCOUNTER*);
	using Collect = PDH_STATUS(WINAPI*)(PDH_HQUERY);
	using Array   = PDH_STATUS(WINAPI*)(PDH_HCOUNTER, DWORD, LPDWORD, LPDWORD, PPDH_FMT_COUNTERVALUE_ITEM_W);

	Collect              collect     = nullptr;
	Array                array       = nullptr;
	PDH_HQUERY           query       = nullptr;
	PDH_HCOUNTER         performance = nullptr, frequency = nullptr;
	std::vector<uint8_t> buffer;

	bool Start() {
		Library pdh;
		Open    open = nullptr;
		Add     add  = nullptr;
		return pdh.Open(L"pdh.dll") && pdh.Load(open, "PdhOpenQueryW") && pdh.Load(add, "PdhAddEnglishCounterW") &&
		       pdh.Load(collect, "PdhCollectQueryData") && pdh.Load(array, "PdhGetFormattedCounterArrayW") &&
		       open(nullptr, 0, &query) == ERROR_SUCCESS &&
		       add(query, L"\\Processor Information(*)\\% Processor Performance", 0, &performance) == ERROR_SUCCESS &&
		       add(query, L"\\Processor Information(*)\\Processor Frequency", 0, &frequency) == ERROR_SUCCESS &&
		       collect(query) == ERROR_SUCCESS;
	}

	// Each instance "0,<processor>" of processor group 0 (not "_Total" and "0,_Total").
	void Read(PDH_HCOUNTER counter, std::vector<double>* values) {
		DWORD bytes = 0, items = 0;
		if (array(counter, PDH_FMT_DOUBLE, &bytes, &items, nullptr) != PDH_MORE_DATA) return;
		buffer.resize(bytes);
		auto* item = reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(buffer.data());
		if (array(counter, PDH_FMT_DOUBLE, &bytes, &items, item) != ERROR_SUCCESS) return;
		for (DWORD i = 0; i < items; ++i) {
			const wchar_t* name = item[i].szName;
			if (name == nullptr || name[0] != L'0' || name[1] != L',' || std::iswdigit(name[2]) == 0) continue;
			const auto index = std::wcstoul(name + 2, nullptr, 10);
			const auto status = item[i].FmtValue.CStatus;
			if (index < values->size() && (status == PDH_CSTATUS_VALID_DATA || status == PDH_CSTATUS_NEW_DATA))
				(*values)[index] = item[i].FmtValue.doubleValue;
		}
	}

	void Sample(size_t cpus, std::vector<uint32_t>* mhz) {
		if (collect(query) != ERROR_SUCCESS) return;
		std::vector<double> percent(cpus, -1.0), nominal(cpus, -1.0);
		Read(performance, &percent);
		Read(frequency, &nominal);
		mhz->assign(cpus, 0);
		for (size_t i = 0; i < cpus; ++i)
			if (percent[i] >= 0.0 && nominal[i] > 0.0) (*mhz)[i] = static_cast<uint32_t>(nominal[i] * percent[i] / 100.0 + 0.5);
	}
};

// Each logical processor's idle, kernel (idle included) and user time (NtQuerySystemInformation's
// SystemProcessorPerformanceInformation).
struct ProcessorTimes {
	LARGE_INTEGER idle, kernel, user, dpc, interrupt;
	ULONG         interrupts;
};
using QuerySystemInformation = LONG(NTAPI*)(ULONG, PVOID, ULONG, PULONG);

// A thread's run time between samples, by its handle (cycles, which are TSC ticks: precise over half a second).
struct WatchedThread {
	HANDLE   handle = nullptr;
	uint64_t last   = 0;

	// Its load over the last `ticks` of the TSC (0 at the first call).
	float Load(uint64_t ticks) {
		ULONG64 cycles = 0;
		if (handle == nullptr || QueryThreadCycleTime(handle, &cycles) == 0) return 0;
		const uint64_t before = std::exchange(last, cycles);
		return before != 0 && ticks != 0
		           ? static_cast<float>(std::clamp(static_cast<double>(cycles - before) / static_cast<double>(ticks), 0.0, 1.0))
		           : 0.0f;
	}
	[[nodiscard]] bool Ended() const {
		DWORD code = 0;
		return GetExitCodeThread(handle, &code) != 0 && code != STILL_ACTIVE;
	}
};

// This process's thread with a name (null: none yet).
HANDLE FindThread(const wchar_t* name) {
	HANDLE      found    = nullptr;
	const DWORD process  = GetCurrentProcessId();
	HANDLE      snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
	if (snapshot == INVALID_HANDLE_VALUE) return nullptr;
	THREADENTRY32 entry {};
	entry.dwSize = sizeof(entry);
	for (BOOL more = Thread32First(snapshot, &entry); more != 0 && found == nullptr; more = Thread32Next(snapshot, &entry)) {
		if (entry.th32OwnerProcessID != process) continue;
		HANDLE thread = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ThreadID);
		if (thread == nullptr) continue;
		PWSTR description = nullptr;
		if (SUCCEEDED(GetThreadDescription(thread, &description)) && description != nullptr) {
			if (std::wcscmp(description, name) == 0) found = thread;
			LocalFree(description);
		}
		if (found != thread) CloseHandle(thread);
	}
	CloseHandle(snapshot);
	return found;
}

// The emulator's own memory in RAM: the pages no other mapping holds, so without the game's (a mapping of its own).
// (Windows from 10 22H2 on says it; before, the working set less the game's.)
uint64_t EmulatorMemory(uint64_t game) {
	struct Counters {
		PROCESS_MEMORY_COUNTERS_EX base;
		SIZE_T                     private_working_set;
		ULONG64                    shared_commit;
	} counters {};
	counters.base.cb = sizeof(counters);
	if (K32GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters),
	                            sizeof(counters)) != 0 &&
	    counters.private_working_set != 0)
		return counters.private_working_set;
	const uint64_t all = LocalPlatform::ProcessMemory().working_set;
	return all - std::min(all, game);
}

// The memory modules by the firmware's table (SMBIOS, structure 17: one for each place a module can be in).
void ReadModules(Machine* machine) {
	constexpr DWORD      Smbios = 0x52534D42; // 'RSMB'
	std::vector<uint8_t> table(GetSystemFirmwareTable(Smbios, 0, nullptr, 0));
	if (table.size() < 8 || GetSystemFirmwareTable(Smbios, 0, table.data(), static_cast<DWORD>(table.size())) != table.size()) return;
	const auto word = [&](size_t at) { return static_cast<uint32_t>(table[at] | table[at + 1] << 8u); };
	for (size_t at = 8; at + 4 <= table.size();) {
		const uint8_t type = table[at], length = table[at + 1];
		if (type == 127 || length < 4 || at + length > table.size()) return;
		if (type == 17 && length >= 0x22 && word(at + 0x0C) != 0) { // (its size: 0 is an empty place)
			++machine->ram_modules;
			machine->ram_speed = std::max(machine->ram_speed, word(at + 0x20) != 0 ? word(at + 0x20) : word(at + 0x15));
			if (table[at + 0x0E] == 0x0B) machine->ram_soldered = true; // (a row of chips)
		}
		// (Its texts follow, up to two zeros.)
		for (at += length; at + 1 < table.size() && (table[at] != 0 || table[at + 1] != 0);) ++at;
		at += 2;
	}
}

void Run(GpuId gpu) {
	LocalPlatform::SetThreadName("Kyty.Overlay");
	(void)SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
	Nvml       nvml;
	Adl        adl;
	const bool nvidia = gpu.vendor == 0x10de && nvml.Open(gpu);
	const bool amd    = gpu.vendor == 0x1002 && adl.Open(gpu);
	Clocks     clocks;
	const bool have_clocks = clocks.Start();
	const auto query       = reinterpret_cast<QuerySystemInformation>(
        reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQuerySystemInformation")));
	const size_t cpus = std::min<size_t>(GetActiveProcessorCount(0), 64);
	// The efficiency class of each logical processor (group 0).
	std::vector<uint8_t> classes(cpus, 0);
	{
		ULONG length = 0;
		(void)GetSystemCpuSetInformation(nullptr, 0, &length, GetCurrentProcess(), 0);
		std::vector<uint8_t> buffer(length);
		if (length != 0 && GetSystemCpuSetInformation(reinterpret_cast<SYSTEM_CPU_SET_INFORMATION*>(buffer.data()), length,
		                                              &length, GetCurrentProcess(), 0)) {
			for (ULONG offset = 0; offset < length;) {
				const auto* info = reinterpret_cast<const SYSTEM_CPU_SET_INFORMATION*>(buffer.data() + offset);
				if (info->Type == CpuSetInformation && info->CpuSet.Group == 0 && info->CpuSet.LogicalProcessorIndex < cpus)
					classes[info->CpuSet.LogicalProcessorIndex] = info->CpuSet.EfficiencyClass;
				offset += info->Size;
			}
		}
	}
	const std::string           cpu_name = CpuName();
	WatchedThread               present;
	std::vector<WatchedThread>  game;
	std::vector<ProcessorTimes> last(cpus), now(cpus);
	uint64_t                    last_tsc = 0, samples = 0;
	OtherPrograms               others;
	uint32_t                    link[2] {};
	Machine                     modules;
	ReadModules(&modules);
	// (first: no last sample to take differences from.)
	for (bool first = true;; std::this_thread::sleep_for(std::chrono::milliseconds(500))) {
		const uint32_t parts = kyty_local_overlay_sampling.load(std::memory_order_relaxed);
		if (parts == 0 || Level() < 2) {
			first = true;
			others.Reset();
			continue;
		}
		Machine machine;
		machine.ram_modules  = modules.ram_modules;
		machine.ram_speed    = modules.ram_speed;
		machine.ram_soldered = modules.ram_soldered;
		machine.gpu_name     = gpu.name;
		machine.cpu_name     = cpu_name;
		machine.core_class   = classes;
		const uint64_t tsc   = __rdtsc();
		const uint64_t ticks = first ? 0 : tsc - last_tsc;
		last_tsc             = tsc;
		// (Each part's time: a slow one is logged.)
		const auto timed = [&](const char* what, auto&& part) {
			const auto start = std::chrono::steady_clock::now();
			part();
			const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
			if (ms >= 5.0 || samples < 2) std::printf("Overlay sample: %s %.2f ms\n", what, ms);
		};
		if (nvidia && (parts & 1u) != 0) timed("GPU", [&] { nvml.Sample(&machine); });
		if (amd && (parts & 1u) != 0) timed("GPU", [&] { adl.Sample(&machine); });
		KeepBestLink(&machine, link);
		if (have_clocks && (parts & 2u) != 0) timed("clocks", [&] { clocks.Sample(cpus, &machine.core_clock); });
		if ((parts & 4u) != 0)
			timed("threads and memory", [&] {
				// Processors: the load of each since the last sample (busy = kernel + user - idle).
				ULONG returned = 0;
				if (query != nullptr &&
				    query(8, now.data(), static_cast<ULONG>(now.size() * sizeof(ProcessorTimes)), &returned) == 0) {
					machine.core_load.assign(cpus, 0.0f);
					for (size_t i = 0; i < cpus && !first; ++i) {
						const auto idle  = static_cast<double>(now[i].idle.QuadPart - last[i].idle.QuadPart);
						const auto total = static_cast<double>(now[i].kernel.QuadPart - last[i].kernel.QuadPart +
						                                       now[i].user.QuadPart - last[i].user.QuadPart);
						if (total > 0) machine.core_load[i] = static_cast<float>(std::clamp(1.0 - idle / total, 0.0, 1.0));
					}
					last = now;
					uint64_t all = 0, idle = 0;
					for (const auto& times: now) {
						all += static_cast<uint64_t>(times.kernel.QuadPart + times.user.QuadPart);
						idle += static_cast<uint64_t>(times.idle.QuadPart);
					}
					FILETIME created, ended, kernel, user;
					if (GetProcessTimes(GetCurrentProcess(), &created, &ended, &kernel, &user) != 0) {
						const auto time = [](const FILETIME& of) { return uint64_t {of.dwHighDateTime} << 32u | of.dwLowDateTime; };
						machine.other_programs = others.Note(all, all - idle, time(kernel) + time(user));
					}
				}
				SYSTEM_POWER_STATUS power {};
				machine.on_battery = GetSystemPowerStatus(&power) != 0 && power.ACLineStatus == 0;
				// (The search goes through every thread of the PC, about 14 ms: without one, again only every 10 s.)
				if (present.handle == nullptr && samples % 20 == 0) present.handle = FindThread(L"Kyty.Present");
				machine.present_thread = present.Load(ticks);
				std::vector<uint64_t> started;
				{
					std::lock_guard lock(g_threads_mutex);
					started.swap(g_new_threads);
				}
				for (const auto id: started)
					if (HANDLE thread = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, static_cast<DWORD>(id)); thread != nullptr)
						game.push_back({thread, 0});
				std::erase_if(game, [](const WatchedThread& thread) {
					const bool ended = thread.Ended();
					if (ended) CloseHandle(thread.handle);
					return ended;
				});
				for (auto& thread: game) machine.game_thread = std::max(machine.game_thread, thread.Load(ticks));
				MEMORYSTATUSEX status {};
				status.dwLength = sizeof(status);
				if (GlobalMemoryStatusEx(&status) != 0) {
					machine.ram_total = status.ullTotalPhys;
					machine.ram_used  = status.ullTotalPhys - status.ullAvailPhys;
				}
				machine.ram_game     = GameMemory();
				machine.ram_emulator = EmulatorMemory(machine.ram_game);
			});
		samples++;
		if (!first) Publish(std::move(machine));
		first = false;
	}
}

#else

#if defined(__linux__)
struct CpuTimes {
	uint64_t total = 0, idle = 0;
};

std::vector<CpuTimes> ReadCpuTimes() {
	std::vector<CpuTimes> result;
	if (FILE* file = std::fopen("/proc/stat", "re")) {
		char line[512];
		while (std::fgets(line, sizeof(line), file)) {
			if (std::strncmp(line, "cpu", 3) != 0 || line[3] < '0' || line[3] > '9') continue;
			unsigned int id = 0;
			unsigned long long user = 0, nice = 0, system = 0, idle = 0, wait = 0, irq = 0, softirq = 0, steal = 0;
			if (std::sscanf(line, "cpu%u %llu %llu %llu %llu %llu %llu %llu %llu", &id, &user, &nice, &system,
			                &idle, &wait, &irq, &softirq, &steal) < 5 || id >= 65536)
				continue;
			if (result.size() <= id) result.resize(id + 1);
			// Guest times are already included in user/nice, so do not add them a second time.
			result[id] = {user + nice + system + idle + wait + irq + softirq + steal, idle + wait};
		}
		std::fclose(file);
	}
	return result;
}

std::vector<uint32_t> ReadCpuClocks() {
	std::vector<uint32_t> result;
	if (FILE* file = std::fopen("/proc/cpuinfo", "re")) {
		char line[512];
		unsigned int id = 65536;
		while (std::fgets(line, sizeof(line), file)) {
			unsigned int processor = 0;
			double mhz = 0;
			if (std::sscanf(line, "processor : %u", &processor) == 1) {
				id = processor;
				if (id < 65536 && result.size() <= id) result.resize(id + 1, 0);
			} else if (id < result.size() && std::sscanf(line, "cpu MHz : %lf", &mhz) == 1 && mhz > 0)
				result[id] = static_cast<uint32_t>(mhz);
		}
		std::fclose(file);
	}
	return result;
}

// The number a file holds (-1: none).
int64_t ReadNumber(const std::string& path) {
	int64_t value = -1;
	if (FILE* file = std::fopen(path.c_str(), "re")) {
		long long read = 0;
		if (std::fscanf(file, "%lld", &read) == 1) value = read;
		std::fclose(file);
	}
	return value;
}

int64_t ReadHex(const std::string& path) {
	unsigned long long read = 0;
	int                found = 0;
	if (FILE* file = std::fopen(path.c_str(), "re")) {
		found = std::fscanf(file, "%llx", &read);
		std::fclose(file);
	}
	return found == 1 ? static_cast<int64_t>(read) : -1;
}

// The amdgpu driver's files of the GPU at that place on the bus: its load, its sensors under hwmon and its link's.
struct Sysfs {
	std::string device, sensors, link;

	bool Open(const GpuId& gpu) {
		char path[96];
		std::snprintf(path, sizeof(path), "/sys/bus/pci/devices/%04x:%02x:%02x.%x/", gpu.pci_domain, gpu.pci_bus, gpu.pci_device,
		              gpu.pci_function);
		if (ReadNumber(std::string(path) + "gpu_busy_percent") < 0) return false;
		device = path;
		if (auto* folder = opendir((device + "hwmon").c_str())) {
			while (const auto* entry = readdir(folder))
				if (std::strncmp(entry->d_name, "hwmon", 5) == 0) sensors = device + "hwmon/" + entry->d_name + "/";
			closedir(folder);
		}
		// (The board's link: the topmost of the card's own bridges, above the chip, has it.)
		link = device;
		for (std::string above = device + "../"; ReadHex(above + "vendor") == 0x1002 && ReadHex(above + "class") >> 8 == 0x0604; above += "../")
			link = above;
		return true;
	}
	void Sample(Machine* machine) const {
		// ("16.0 GT/s PCIe": 2.5, 5, 8, 16, 32 and 64 are generations 1 to 6.)
		if (FILE* file = std::fopen((link + "current_link_speed").c_str(), "re")) {
			double speed = 0;
			if (std::fscanf(file, "%lf", &speed) == 1 && speed > 0)
				machine->pcie_generation = speed < 4 ? 1 : speed < 7 ? 2 : speed < 12 ? 3 : speed < 24 ? 4 : speed < 48 ? 5 : 6;
			std::fclose(file);
		}
		machine->pcie_lanes = static_cast<uint32_t>(std::max<int64_t>(ReadNumber(link + "current_link_width"), 0));
		const auto value = [](int64_t read, int64_t unit) { return read > 0 ? static_cast<uint32_t>(read / unit) : 0u; };
		const auto load  = ReadNumber(device + "gpu_busy_percent");
		machine->gpu_valid = load >= 0;
		machine->gpu_load  = static_cast<uint32_t>(std::clamp<int64_t>(load, 0, 100));
		if (sensors.empty()) return;
		machine->gpu_clock       = value(ReadNumber(sensors + "freq1_input"), 1'000'000);
		machine->gpu_temperature = value(ReadNumber(sensors + "temp1_input"), 1'000);
		const auto average       = ReadNumber(sensors + "power1_average");
		machine->gpu_power       = value(average > 0 ? average : ReadNumber(sensors + "power1_input"), 1'000'000);
	}
};

// This process's CPU time in /proc/stat's ticks, all of its threads'.
uint64_t OwnTicks() {
	timespec   time {};
	const auto ticks = static_cast<uint64_t>(std::max(sysconf(_SC_CLK_TCK), 1L));
	if (clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &time) != 0) return 0;
	return static_cast<uint64_t>(time.tv_sec) * ticks + static_cast<uint64_t>(time.tv_nsec) * ticks / 1'000'000'000u;
}

// Whether a battery is being drained (a laptop off its charger).
bool OnBattery() {
	bool drained = false;
	if (auto* folder = opendir("/sys/class/power_supply")) {
		while (const auto* entry = readdir(folder)) {
			if (entry->d_name[0] == '.') continue;
			const auto text = [&](const char* name) {
				char value[32] {};
				if (FILE* file = std::fopen((std::string("/sys/class/power_supply/") + entry->d_name + name).c_str(), "re")) {
					if (std::fgets(value, sizeof(value), file) == nullptr) value[0] = '\0';
					std::fclose(file);
				}
				return std::string(value);
			};
			// (A controller's or a mouse's battery says so: its scope is "Device".)
			drained |= text("/type").starts_with("Battery") && !text("/scope").starts_with("Device") && text("/status").starts_with("Discharging");
		}
		closedir(folder);
	}
	return drained;
}

// A thread's CPU time in seconds (-1: it ended).
double TaskSeconds(uint64_t thread) {
	double     seconds = -1;
	const long ticks   = sysconf(_SC_CLK_TCK);
	if (FILE* file = std::fopen(("/proc/self/task/" + std::to_string(thread) + "/stat").c_str(), "re")) {
		char line[1024] {};
		if (std::fgets(line, sizeof(line), file) != nullptr) {
			const char*        rest = std::strrchr(line, ')');
			unsigned long long user = 0, system = 0;
			if (rest != nullptr && ticks > 0 &&
			    std::sscanf(rest + 2, "%*c %*d %*d %*d %*d %*d %*u %*u %*u %*u %*u %llu %llu", &user, &system) == 2)
				seconds = static_cast<double>(user + system) / static_cast<double>(ticks);
		}
		std::fclose(file);
	}
	return seconds;
}
#endif

void Run(GpuId gpu) {
	LocalPlatform::SetThreadName("Kyty.Overlay");
	const std::string cpu_name = CpuName();
	Nvml              nvml;
	const bool        nvidia = gpu.vendor == 0x10de && nvml.Open(gpu);
#if defined(__linux__)
	Sysfs                                    sysfs;
	const bool                               amd = gpu.vendor == 0x1002 && sysfs.Open(gpu);
	std::vector<CpuTimes>                    last;
	std::vector<std::pair<uint64_t, double>> game; // (each of the game's threads and its CPU time at the last sample)
	double                                   last_present = 0;
	int64_t                                  last_ns      = 0;
	OtherPrograms                            others;
#endif
	uint32_t link[2] {};
	for (;; std::this_thread::sleep_for(std::chrono::milliseconds(500))) {
		const auto parts = kyty_local_overlay_sampling.load(std::memory_order_relaxed);
		if (parts == 0 || Level() < 2) {
#if defined(__linux__)
			last_ns = 0;
			others.Reset();
#endif
			continue;
		}
		Machine machine;
		machine.gpu_name  = gpu.name;
		machine.cpu_name  = cpu_name;
		machine.ram_total = LocalPlatform::PhysicalMemory();
		if (nvidia && (parts & 1u) != 0) nvml.Sample(&machine);
#if defined(__linux__)
		if (amd && (parts & 1u) != 0) sysfs.Sample(&machine);
		if ((parts & 4u) != 0) {
			const int64_t ns      = NowNs();
			const double  seconds = last_ns != 0 ? static_cast<double>(ns - last_ns) / 1e9 : 0;
			last_ns               = ns;
			machine.ram_used      = machine.ram_total - std::min(machine.ram_total, LocalPlatform::AvailablePhysicalMemory());
			machine.ram_game      = GameMemory();
			machine.ram_emulator  = LocalPlatform::ProcessMemory().private_bytes; // (resident, not shared)
			auto now              = ReadCpuTimes();
			machine.core_load.resize(now.size(), 0);
			machine.core_class.resize(now.size(), 0);
			for (size_t i = 0; i < now.size() && i < last.size() && seconds > 0; ++i) {
				if (last[i].total == 0 || now[i].total <= last[i].total || now[i].idle < last[i].idle) continue;
				const auto total     = now[i].total - last[i].total;
				const auto idle      = std::min(total, now[i].idle - last[i].idle);
				machine.core_load[i] = static_cast<float>(static_cast<double>(total - idle) / static_cast<double>(total));
			}
			uint64_t all = 0, idle = 0;
			for (const auto& times: now) all += times.total, idle += times.idle;
			machine.other_programs = others.Note(all, all - idle, OwnTicks());
			machine.on_battery     = OnBattery();
			last                   = std::move(now);
			const auto load_of = [&](double before, double after) {
				return seconds > 0 && before > 0 && after >= before ? static_cast<float>(std::min((after - before) / seconds, 1.0)) : 0.0f;
			};
			const double present   = LocalPlatform::NamedThreadsCpuSeconds("Kyty.Present");
			machine.present_thread = load_of(std::exchange(last_present, present), present);
			{
				std::lock_guard lock(g_threads_mutex);
				for (const auto id: g_new_threads) game.emplace_back(id, 0.0);
				g_new_threads.clear();
			}
			for (auto& [id, before]: game) {
				const double after  = TaskSeconds(id);
				machine.game_thread = std::max(machine.game_thread, load_of(before, after));
				before              = after;
			}
			std::erase_if(game, [](const auto& thread) { return thread.second < 0; });
		}
		if ((parts & 2u) != 0) machine.core_clock = ReadCpuClocks();
#endif
		KeepBestLink(&machine, link);
		Publish(std::move(machine));
	}
}

#endif

// The GPU thread's label looked at while the detailed panel is on: every WorkSampleNs, on Windows by its timer's steps every
// millisecond. (Its own thread: Run's samples take
// milliseconds.) Every 30 s a log line with what it found.
void SampleWork() {
	LocalPlatform::SetThreadName("Kyty.OverlayWork");
#if defined(_WIN32)
	// (A timer of its own resolution, Windows 10 1803 on; else Sleep's 1 to 15.6 ms, which only samples less.)
	const HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, 0x2 /*CREATE_WAITABLE_TIMER_HIGH_RESOLUTION*/, TIMER_ALL_ACCESS);
#endif
	const auto rest = [&] {
#if defined(_WIN32)
		LARGE_INTEGER due;
		due.QuadPart = -WorkSampleNs / 100;
		if (timer != nullptr && SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE) != 0)
			(void)WaitForSingleObject(timer, INFINITE);
		else Sleep(1);
#else
		std::this_thread::sleep_for(std::chrono::nanoseconds(WorkSampleNs));
#endif
	};
	uint32_t told[GpuThreadWork::Kinds] {};
	int64_t  told_ns = 0;
	for (;;) {
		const auto* watched = GpuThreadWork::g_watched.load(std::memory_order_acquire);
		if (watched == nullptr || Level() < 2) {
			told_ns = 0;
			std::this_thread::sleep_for(std::chrono::milliseconds(200));
			continue;
		}
		const uint8_t kind = watched->load(std::memory_order_relaxed);
		if (kind < GpuThreadWork::Kinds) g_work[kind].fetch_add(1, std::memory_order_relaxed);
		if (const int64_t now = NowNs(); told_ns == 0 || now - told_ns >= 30'000'000'000) {
			static constexpr const char* names[] = {"commands", "compute", "weaving", "own draws", "uploads",
			                                        "page protection", "game requests", "submits", "waiting"};
			static_assert(std::size(names) == GpuThreadWork::Kinds);
			uint32_t met[GpuThreadWork::Kinds] {}, all = 0;
			for (uint32_t k = 0; k < GpuThreadWork::Kinds; ++k) {
				const auto count = g_work[k].load(std::memory_order_relaxed);
				all += met[k]    = count - std::exchange(told[k], count);
			}
			if (told_ns != 0 && all != 0) {
				std::string line;
				for (uint32_t k = 0; k < GpuThreadWork::Kinds; ++k) {
					char part[48];
					std::snprintf(part, sizeof(part), "%s%s %.1f %%", k != 0 ? ", " : "", names[k], 100.0 * met[k] / all);
					line += part;
				}
				std::printf("Overlay: the GPU thread's time over %.0f s, %u samples: %s\n", static_cast<double>(now - told_ns) / 1e9, all, line.c_str());
			}
			told_ns = now;
		}
		rest();
	}
}

} // namespace

std::atomic<int>& LevelState() {
	static std::atomic<int> level = [] {
		const char* value = std::getenv("KYTY_FPS_HUD");
		if (value == nullptr || *value == '\0' || std::string_view(value) == "0") return 0;
		return std::atoi(value) >= 2 ? 2 : 1;
	}();
	return level;
}

int Level() {
	return LevelState().load(std::memory_order_relaxed);
}

int CycleLevel() {
	auto& level = LevelState();
	int   next  = (level.load(std::memory_order_relaxed) + 1) % 3;
	level.store(next, std::memory_order_relaxed);
	return next;
}

void NoteFlip(int64_t now_ns, int64_t idle_ns) {
	const auto flip = g_flips.load(std::memory_order_relaxed);
	auto&      note = g_ring[flip % Ring];
	note.ns.store(now_ns, std::memory_order_relaxed);
	note.idle_ns.store(idle_ns, std::memory_order_relaxed);
	for (uint32_t wait = 0; wait < LiveCensus::Waits; ++wait)
		note.waits_ns[wait].store(LiveCensus::g_outer_waits_ns[0][wait], std::memory_order_relaxed);
	note.made_bytes.store(OverlayTally::g_made_bytes.load(std::memory_order_relaxed), std::memory_order_relaxed);
	for (uint32_t kind = 0; kind < GpuThreadWork::Kinds; ++kind)
		note.work[kind].store(g_work[kind].load(std::memory_order_relaxed), std::memory_order_relaxed);
	g_flips.store(flip + 1, std::memory_order_release);
	static int64_t frame_before = 0; // (the GPU thread's)
	const auto&    before       = g_ring[(flip + Ring - 1) % Ring];
	const int64_t  frame        = flip != 0 ? now_ns - before.ns.load(std::memory_order_relaxed) : 0;
	if (frame_before != 0 && IsStutter(frame, frame_before)) {
		std::lock_guard lock(g_long_mutex);
		g_long.valid      = true;
		g_long.split      = SplitOf(before, note, 1);
		g_long.made_bytes = note.made_bytes.load(std::memory_order_relaxed) - before.made_bytes.load(std::memory_order_relaxed);
		g_long_end_ns     = now_ns;
	}
	frame_before = frame;
}

Summary Summarize(double seconds) {
	Summary    summary;
	const auto flips = g_flips.load(std::memory_order_acquire);
	const auto from  = NowNs() - static_cast<int64_t>(seconds * 1e9);
	// (Frame k: from flip k - 1 to flip k; the ones that ended since `from`.)
	std::vector<double> times;
	uint64_t            oldest = flips;
	for (uint64_t k = flips; k >= 2 && flips - k < Ring / 2;) {
		--k;
		if (FlipNs(k) < from) break;
		times.push_back(static_cast<double>(FlipNs(k) - FlipNs(k - 1)) / 1e6);
		oldest = k;
	}
	if (times.empty()) return summary;
	summary.frames = times.size();
	summary.fps    = static_cast<double>(times.size()) / seconds;
	summary.split  = SplitOf(g_ring[(oldest - 1) % Ring], g_ring[(flips - 1) % Ring], static_cast<double>(times.size()));
	std::sort(times.begin(), times.end(), std::greater<>());
	const size_t worst = (times.size() + 99) / 100;
	double       sum   = 0;
	for (size_t i = 0; i < worst; ++i) sum += times[i];
	summary.low1   = sum > 0 ? 1000.0 * static_cast<double>(worst) / sum : 0;
	summary.p99_ms = times[times.size() / 100];
	summary.max_ms = times.front();
	return summary;
}

void Graph(double seconds, size_t slots, std::vector<float>* longest_ms, std::vector<uint8_t>* stutter, double* phase) {
	longest_ms->assign(slots, -1.0f);
	stutter->assign(slots, 0);
	const auto    flips = g_flips.load(std::memory_order_acquire);
	const int64_t now = NowNs(), step = std::max<int64_t>(static_cast<int64_t>(seconds * 1e9 / static_cast<double>(slots)), 1);
	const int64_t first = now / step - static_cast<int64_t>(slots) + 1;
	*phase              = static_cast<double>(now % step) / static_cast<double>(step);
	for (uint64_t k = flips; k >= 3 && flips - k < Ring / 2;) {
		--k;
		const int64_t end = FlipNs(k), start = FlipNs(k - 1), slot = end / step - first;
		if (slot < 0) break;
		if (slot >= static_cast<int64_t>(slots)) continue; // (flipped since `now`)
		const auto ms    = static_cast<float>(static_cast<double>(end - start) / 1e6);
		auto&      value = (*longest_ms)[static_cast<size_t>(slot)];
		value            = std::max(value, ms);
		if (IsStutter(end - start, start - FlipNs(k - 2))) (*stutter)[static_cast<size_t>(slot)] = 1;
		// (The steps it spans whole.)
		for (int64_t inside = std::max<int64_t>(start / step - first + 1, 0); inside < slot; ++inside)
			(*longest_ms)[static_cast<size_t>(inside)] = ms;
	}
	// (No frame ended yet in the newest steps: as the last one.)
	for (size_t i = 1; i < slots; ++i)
		if ((*longest_ms)[i] < 0) (*longest_ms)[i] = (*longest_ms)[i - 1];
}

LongFrame LastLongFrame() {
	std::lock_guard lock(g_long_mutex);
	LongFrame       frame = g_long;
	frame.seconds_ago     = static_cast<double>(NowNs() - g_long_end_ns) / 1e9;
	return frame;
}

void NoteUpscale(const char* name, uint32_t render_height, uint32_t output_height, bool done) {
	g_upscale_name.store(name, std::memory_order_relaxed);
	g_upscale_heights.store(render_height | static_cast<uint64_t>(output_height) << 32u, std::memory_order_relaxed);
	g_upscale_done.store(done, std::memory_order_relaxed);
	g_upscale_ns.store(NowNs(), std::memory_order_release);
}

Upscale Upscaling() {
	Upscale    upscale;
	const auto noted = g_upscale_ns.load(std::memory_order_acquire);
	if (noted == 0 || NowNs() - noted > 500'000'000) return upscale;
	const auto heights    = g_upscale_heights.load(std::memory_order_relaxed);
	upscale.name          = g_upscale_name.load(std::memory_order_relaxed);
	upscale.render_height = static_cast<uint32_t>(heights);
	upscale.output_height = static_cast<uint32_t>(heights >> 32u);
	upscale.done          = g_upscale_done.load(std::memory_order_relaxed);
	return upscale;
}

void SetFsrName(const char* name) {
	g_fsr_name.store(name, std::memory_order_relaxed);
}

const char* FsrName() {
	return g_fsr_name.load(std::memory_order_relaxed);
}

void NoteGameThread(uint64_t os_thread_id) {
	std::lock_guard lock(g_threads_mutex);
	// (Taken over by the sampling thread; without it, with the detailed panel never on, the oldest go.)
	if (g_new_threads.size() >= 1024) g_new_threads.erase(g_new_threads.begin());
	g_new_threads.push_back(os_thread_id);
}

void StartMachine(const GpuId& gpu) {
	std::call_once(g_machine_started, [&] {
		std::thread(Run, gpu).detach();
		std::thread(SampleWork).detach();
	});
}

Machine LatestMachine() {
	std::lock_guard lock(g_machine_mutex);
	return g_machine;
}

} // namespace PerfOverlay
