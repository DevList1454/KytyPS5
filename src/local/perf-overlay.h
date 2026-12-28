#ifndef EMULATOR_SRC_LOCAL_PERF_OVERLAY_H_
#define EMULATOR_SRC_LOCAL_PERF_OVERLAY_H_
// The numbers of the performance panel (KYTY_FPS_HUD, drawn by PerfPanel): the guest's frame times (flip to flip) with
// what the render thread did in each, and in the detailed panel the threads' and the machine's: the GPU (NVIDIA: the
// driver's NVML; AMD: the driver's ADL on Windows, amdgpu's sysfs on Linux), video memory, the processor and memory.
#include "gpu-thread-work.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace PerfOverlay {

// 0 off, 1 the frame rate with the frame-time graph, 2 detailed: KYTY_FPS_HUD at start-up (the launcher's Overlay), then
// F8 in the game (CycleLevel).
[[nodiscard]] int Level();
// The next level (off, frame rate, detailed, off...); returns it.
int CycleLevel();

// GPU thread, at each guest flip: the steady-clock time and the render thread's total wait for guest work (ns). (Its
// other waits and the video memory made so far are read here too.)
void NoteFlip(int64_t now_ns, int64_t idle_ns);

// The render thread's part of a frame, in ms: the whole frame, what it waited for, and the rest, its work. The waits
// never overlap: one inside another counts as the outer one's.
struct Split {
	double frame = 0;
	double shaders = 0;  // translating shaders and making pipelines
	double readback = 0; // a readback's copy, a synchronous download
	double record = 0;   // the recording worker
	double gpu = 0;      // the GPU, and an earlier picture to be shown
	double guest = 0;    // the game's next work
	// Its work by kind (GpuThreadWork), as often as each was met while the detailed panel was on; not known without it.
	bool                                     by_kind = false;
	std::array<double, GpuThreadWork::Kinds> work {};
	[[nodiscard]] double Work() const {
		const double rest = frame - shaders - readback - record - gpu - guest;
		return rest > 0 ? rest : 0;
	}
};
struct Summary {
	uint64_t frames = 0;
	double   fps = 0, low1 = 0; // low1: the worst 1% of the frame times as frames per second
	double   p99_ms = 0, max_ms = 0;
	Split    split; // the mean frame
};
// The frames that ended in the last `seconds`.
[[nodiscard]] Summary Summarize(double seconds);

// The frame times of the last `seconds` in `slots` equal steps of time, oldest first: the longest frame that ended in
// each (one of none has the frame that spans it), and whether a stutter did (a frame over 20 ms and half as long again
// as the one before it). The steps lie on the clock, so a frame stays in its step as the graph moves; `phase` (0..1):
// how far the newest step has run.
void Graph(double seconds, size_t slots, std::vector<float>* longest_ms, std::vector<uint8_t>* stutter, double* phase);

// The last stutter: its split, how long ago it ended and the video memory made in it (valid false: none yet).
struct LongFrame {
	bool     valid = false;
	Split    split;
	double   seconds_ago = 0;
	uint64_t made_bytes  = 0;
};
[[nodiscard]] LongFrame LastLongFrame();

// Where the game's 3D is upscaled (the recording worker or the GPU thread, each frame it is): by what, from and to which
// height; `done` false: the upscaler failed and the image was stretched. Upscaling(): within the last half second.
struct Upscale {
	const char* name = nullptr; // (null: none)
	uint32_t    render_height = 0, output_height = 0;
	bool        done = false;
};
void                  NoteUpscale(const char* name, uint32_t render_height, uint32_t output_height, bool done);
[[nodiscard]] Upscale Upscaling();
// FSR as the upscaler that ran names it ("FSR 4", "FSR 3": the runtime decides).
void                      SetFsrName(const char* name);
[[nodiscard]] const char* FsrName();

// A thread of the game's started (its OS thread id): the busiest one's load is shown.
void NoteGameThread(uint64_t os_thread_id);

struct Machine {
	bool        valid = false;
	std::string gpu_name, cpu_name;
	// The GPU's own figures: load %, clock in MHz, temperature in C, power in W (gpu_valid; a value of 0 but the
	// load's: unknown).
	bool     gpu_valid = false;
	uint32_t gpu_load = 0, gpu_clock = 0, gpu_temperature = 0, gpu_power = 0;
	// The logical processors' load (0..1) and efficiency class (a hybrid CPU's E cores have the lower one), their
	// clocks in MHz (Windows: effective, Linux: /proc/cpuinfo; empty: unknown).
	std::vector<float>    core_load;
	std::vector<uint8_t>  core_class;
	std::vector<uint32_t> core_clock;
	// Threads' load (0..1): the presenter's, and the busiest of the game's.
	float present_thread = 0, game_thread = 0;
	// Memory: the machine's in use and in all; the game's (what it has written so far: an upper bound of what is
	// resident) and the emulator's own.
	uint64_t ram_used = 0, ram_total = 0, ram_game = 0, ram_emulator = 0;
	// Other programs' part of the whole processor over the last 5 s (0..1).
	float other_programs = 0;
	// The GPU's link to the board as its driver tells it (its best while sampled: some rest at a lower speed): PCIe
	// generation and lanes; 0: unknown.
	uint32_t pcie_generation = 0, pcie_lanes = 0;
	// The memory modules and what they run at (million transfers a second); soldered chips are no modules. 0: unknown
	// (Linux: its table is the administrator's).
	uint32_t ram_modules = 0, ram_speed = 0;
	bool     ram_soldered = false;
	bool     on_battery   = false;
};
// Which GPU the figures are of: its Vulkan device UUID (NVML) and PCI address (ADL, sysfs; bus 0 and slot 0: unknown).
struct GpuId {
	uint8_t     uuid[16] {};
	uint32_t    vendor = 0;
	uint32_t    pci_domain = 0, pci_bus = 0, pci_device = 0, pci_function = 0;
	std::string name;
};
// Starts the sampling thread (twice a second while the detailed panel is on) at the first call.
void StartMachine(const GpuId& gpu);
// The last sample (valid false before the first).
[[nodiscard]] Machine LatestMachine();

} // namespace PerfOverlay

#endif // EMULATOR_SRC_LOCAL_PERF_OVERLAY_H_
