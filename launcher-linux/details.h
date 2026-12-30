#ifndef KYTY_LAUNCHER_LINUX_DETAILS_H
#define KYTY_LAUNCHER_LINUX_DETAILS_H

#include "settings.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <string>
#include <vector>

// The details under the graphics presets, launcher-windows' Details.cs: the same settings, keys and values, so that one
// launcher-settings.json means the same in both. Each detail of Demon's Souls' picture has the game's own value first, what
// the presets give it, and the game's setting a value needs (KYTY_GAME_CONVARS; none at the game's own). None goes above the
// game's own picture. A key holds "" while the detail is as the preset has it.
namespace Details {

struct Detail {
	std::string              id; // its text; its key in launcher-settings.json is "detail_" and this
	std::vector<std::string> values;
	std::string              medium, low, lowest; // what the presets give it (Ultra, High: Preset)
	std::string              variable;    // "" for the textures (KYTY_TEXTURE_REDUCE)
	std::string              off;         // what the variable gets at "off"
	std::string              section;     // the heading it stands under
	std::vector<std::string> labels;      // what the values are called; none: their numbers
	std::string              unit;        // the numbers' text, "" as they are

	[[nodiscard]] std::string Key() const { return "detail_" + id; }
	[[nodiscard]] std::string Preset(const std::string& quality) const {
		// (Ultra and High differ in the textures alone, and in those from the preset not chosen, "auto".)
		if (variable.empty() && (quality == "ultra" || quality == "high")) return quality == "ultra" ? "0" : "1";
		return quality == "lowest" ? lowest : quality == "low" ? low : quality == "medium" ? medium : values.front();
	}
};

inline const std::vector<Detail>& All() {
	static const std::vector<std::string> on_off {"on", "off"}, switched {"detail.on", "detail.off"};
	static const std::vector<std::string> high_low {"level.high", "level.low"};
	static const std::vector<Detail>      details {
        // (KYTY_TEXTURE_REDUCE: how many of a large texture's largest levels are left out; "auto": the emulator's choice, one on
        // a card of 12 GB or less, else none; the page shows which it is: ShownValue.)
        {"textures", {"auto", "0", "1", "2"}, "1", "2", "2", "", "", "graphics.models", {}, ""},
        {"distance", {"1080", "720", "480"}, "1080", "720", "480", "r_forceViewportHeightForPixelSizeCalc", "", "graphics.models", {}, ""},
        {"sunshadows", {"250", "125", "60"}, "125", "60", "60", "sunShadowMaxDistance", "", "graphics.shadows", {}, "unit.metres"},
        {"lampshadows", on_off, "on", "off", "off", "r_enableSpotShadows", "false", "graphics.shadows", switched, ""},
        {"ambientshadows", on_off, "on", "off", "off", "r_enableAmbientShadowing", "false", "graphics.shadows", switched, ""},
        // (Particles: the game's Low; its own is Dynamic, High or Low by what there is to draw.)
        {"particles", on_off, "off", "off", "off", "particleResolution", "1", "graphics.effects", high_low, ""},
        // (Those on in every preset are the player's alone.)
        {"reflections", on_off, "on", "on", "on", "r_ssrMethod", "0", "graphics.effects", switched, ""},
        {"decals", on_off, "on", "off", "off", "r_projectedDecalEnable", "false", "graphics.effects", switched, ""},
        {"bloom", on_off, "on", "on", "on", "r_bloomEnable", "false", "graphics.camera", switched, ""},
        {"depthoffield", on_off, "on", "on", "on", "r_dofEnable", "false", "graphics.camera", switched, ""},
        // (On: as much as the game's own options and its scenes ask for.)
        {"motionblur", on_off, "on", "on", "on", "r_motionBlurEnable", "false", "graphics.camera", switched, ""},
        {"filmgrain", on_off, "on", "on", "on", "filmGrain_enable", "false", "graphics.camera", switched, ""},
    };
	return details;
}

// The presets: Ultra (all as the game has it), High, Medium, Low and Lowest. "standard" in the file is the one not chosen,
// as earlier launchers wrote it (a preset they don't know they show as their Standard): the textures are left to the
// emulator, which halves the large ones on a card of 12 GB or less, so there it is High and elsewhere Ultra.
inline const std::vector<std::string>& Presets() {
	static const std::vector<std::string> presets {"ultra", "high", "medium", "low", "lowest"};
	return presets;
}

// The preset saved, "standard" for anything else.
inline std::string Quality(const Settings& settings) {
	auto value = settings.Str("quality");
	for (auto& c: value)
		c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
	return std::find(Presets().begin(), Presets().end(), value) != Presets().end() ? value : "standard";
}

inline std::string Get(const Settings& settings, const Detail& detail) {
	const auto own = settings.Str(detail.Key());
	return std::find(detail.values.begin(), detail.values.end(), own) != detail.values.end() ? own : detail.Preset(Quality(settings));
}

// Whether a detail is set apart from the preset ("Custom").
inline bool Custom(const Settings& settings) {
	return std::any_of(All().begin(), All().end(),
	                   [&](const Detail& detail) { return Get(settings, detail) != detail.Preset(Quality(settings)); });
}

// Whether the emulator halves large textures by itself on a card with this memory (vma.cpp's reduce_texture_levels).
inline bool SmallCard(uint64_t video_memory) {
	return video_memory != 0 && video_memory <= (uint64_t {12} << 30u);
}

// The preset while none is chosen, and the one the page shows.
inline std::string Default(bool small_card) {
	return small_card ? "high" : "ultra";
}
inline std::string Shown(const Settings& settings, bool small_card) {
	const auto quality = Quality(settings);
	return Custom(settings) ? "custom" : quality == "standard" ? Default(small_card) : quality;
}

// The preset chosen: every detail as it has them.
inline void Choose(Settings& settings, const std::string& preset, bool small_card) {
	settings.Set("quality", preset == Default(small_card) ? std::string("standard") : preset);
	for (const auto& detail: All())
		settings.Set(detail.Key(), std::string());
}

// A detail's value as the page shows it: the emulator's own choice of textures as what it is on this card.
inline std::string ShownValue(const std::string& value, bool small_card) {
	return value == "auto" ? (small_card ? "1" : "0") : value;
}

// Whether choosing this brings the large textures whole to a card the emulator halves them on: asked first (not where they
// are whole already).
inline bool FillsCard(const Settings& settings, const std::string& row, const std::string& value, bool small_card) {
	return small_card && ((row == "quality" && value == "ultra") || (row == "textures" && value == "0")) &&
	       ShownValue(Get(settings, All().front()), small_card) != "0";
}

// A detail chosen. (A value the preset has anyway is not kept: the detail follows the preset again. Where all are then as
// another preset has them, it is that preset: Ultra with its textures at 1024 is High.)
inline void Set(Settings& settings, const Detail& chosen, const std::string& value, bool small_card) {
	settings.Set(chosen.Key(), value == ShownValue(chosen.Preset(Quality(settings)), small_card) ? std::string() : value);
	for (const auto& preset: Presets()) {
		if (std::all_of(All().begin(), All().end(), [&](const Detail& detail) {
			    return ShownValue(Get(settings, detail), small_card) == ShownValue(detail.Preset(preset), small_card);
		    })) {
			Choose(settings, preset, small_card);
			return;
		}
	}
}

// KYTY_TEXTURE_REDUCE's value for what is chosen ("": not set).
inline std::string Textures(const Settings& settings) {
	const auto value = Get(settings, All().front());
	return value == "auto" ? std::string() : value;
}

// The game's settings for what is chosen, as KYTY_GAME_CONVARS takes them.
inline std::string Variables(const Settings& settings) {
	std::string out;
	for (const auto& detail: All()) {
		const auto value = Get(settings, detail);
		if (detail.variable.empty() || value == detail.values.front()) continue;
		out += (out.empty() ? "" : ";") + detail.variable + "=" + (value == "off" ? detail.off : value);
	}
	return out;
}

} // namespace Details

#endif // KYTY_LAUNCHER_LINUX_DETAILS_H
