#ifndef EMULATOR_SRC_GRAPHICS_PRESENTATION_PERFPANEL_H_
#define EMULATOR_SRC_GRAPHICS_PRESENTATION_PERFPANEL_H_
// The performance panel (KYTY_FPS_HUD, F8): the frame rate with the frame-time graph, or the detailed one. Drawn into an
// ImGui draw list from the numbers given; it asks nothing of the emulator itself.

#include "graphics/host_gpu/videoMemory.h"
#include "imgui.h"
#include "local/perf-overlay.h"

#include <cstdint>
#include <string>
#include <vector>

namespace Libs::Graphics::PerfPanel {

// Roboto Condensed (src/fonts), embedded.
struct Fonts {
	ImFont* regular  = nullptr;
	ImFont* semibold = nullptr;
	ImFont* bold     = nullptr;
};
[[nodiscard]] Fonts AddFonts(ImFontAtlas& atlas);

// This build as the detailed panel names it: a release's tag, else the commit it was made from.
[[nodiscard]] std::string Version();

struct Data {
	bool detailed = false;

	// The frames shown a second, generated ones too; the rest are the game's own frames.
	uint32_t             fps = 0;
	PerfOverlay::Summary summary;     // (of the last GraphSeconds)
	std::vector<float>   graph_ms;    // PerfOverlay::Graph's
	std::vector<uint8_t> graph_stutter;
	double               graph_phase = 0;
	// Under the graph, each side only where it has a text: the upscaler ("FSR 4", "1080", "2160"; one height: the output's
	// own) and frame generation ("2x", "from 81").
	std::string upscaler, upscale_from, upscale_to, generator, generated_from;

	// The detailed panel's.
	std::string            version;
	PerfOverlay::Machine   machine;
	PerfOverlay::LongFrame long_frame;
	VideoMemory            video;
	double                 record_load = 0, weave_load = 0, upload_load = 0; // 0..1 (the weave's: its workers' mean)
	uint32_t               weave_workers = 0;                                // (0: the weave is off)
	double                 parcels = 0, parcels_opened = 0, parcels_late = 0, parcels_refused = 0; // a frame
	double                 draws_workers = 0, draws_own = 0;                                       // a frame
	double                 upload_bytes = 0, readbacks = 0, page_faults = 0;                       // a frame
	double                 presented = 0, replaced = 0;                                            // a second
	uint64_t               compiles = 0; // pipelines made in play, and the time they took
	double                 compile_ms = 0;
	double                 slowest_read_ms = 0; // of the game's small file reads in the last 30 s
	bool                   safe_gpu_mode = false; // KYTY_COMPUTE_CHAIN=0
	bool                   mode4         = false; // KYTY_SPECULATE=4, in the weave's place
};

// The graph's length, and its steps for each panel (PerfOverlay::Graph).
constexpr double     GraphSeconds = 10.0;
[[nodiscard]] size_t GraphSlots(bool detailed);

// What most likely slows this PC, of what the panel knows (the first that applies, the costliest first); empty: nothing
// stands out.
[[nodiscard]] std::string StandsOut(const Data& data);

// Draws the panel with its top right corner at `corner`; `unit`: a 1080th of the picture's height. Returns its size.
ImVec2 Draw(ImDrawList& list, const Fonts& fonts, const Data& data, ImVec2 corner, float unit);
// A small panel of text (lines at '\n') in the same style, with a progress bar where `fraction` is 0 or more.
ImVec2 DrawNote(ImDrawList& list, const Fonts& fonts, const std::string& text, float fraction, ImVec2 corner, float unit);

} // namespace Libs::Graphics::PerfPanel

#endif // EMULATOR_SRC_GRAPHICS_PRESENTATION_PERFPANEL_H_
