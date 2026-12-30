// SPDX-License-Identifier: GPL-2.0-or-later
// The Linux launcher's details beside the graphics presets (launcher-linux/details.h), the counterpart of what
// LauncherExpectedTests.cs writes down for the Windows launcher: what each preset sets; each detail's saved value and
// variable, written here by hand; a preset chosen again takes them back; the question before 2048 on a small card; an extra
// option's pair wins; another game gets no Demon's Souls setting; their text in English, Chinese, Portuguese and Russian.
//
//   cmake --build <build> --target kyty_launcher_details_tests && ctest -R launcher_details
#include "commands.h"
#include "details.h"
#include "game.h"
#include "platform.h"
#include "settings.h"
#include "strings.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>
#include <unistd.h>

namespace fs = std::filesystem;
using Pairs  = std::vector<std::pair<std::string, std::string>>;

static int      g_checks = 0;
static fs::path g_root;

static void Check(bool value, const std::string& message) {
	++g_checks;
	if (!value) {
		std::printf("FAIL: %s\n", message.c_str());
		std::exit(1);
	}
}

// Play's KYTY_GAME_CONVARS and KYTY_TEXTURE_REDUCE ("-": not set) with these settings.
static std::pair<std::string, std::string> Play(const Pairs& settings, const char* title = "PPSA01341") {
	static int      plays = 0;
	LauncherContext context {LauncherContext::Bare {}};
	context.root                = g_root;
	context.settings            = std::make_unique<Settings>(g_root / ("play-" + std::to_string(++plays) + ".json"));
	context.settings->read_only = true;
	for (const auto& [key, value]: settings)
		context.settings->Set(key, value);
	GameInfo game;
	game.title_id     = title;
	const auto launch = Commands(context).Play(game, true);
	const auto value  = [&](const char* name) {
        for (const auto& [key, text]: launch.set)
            if (key == name) return text;
        return std::string("-");
	};
	return {value("KYTY_GAME_CONVARS"), value("KYTY_TEXTURE_REDUCE")};
}

int main() {
	g_root = fs::temp_directory_path() / ("kyty-details-test-" + std::to_string(getpid()));
	fs::remove_all(g_root);
	fs::create_directories(g_root);

	// The presets: all that each gives the game, written here by hand.
	const std::string medium = "sunShadowMaxDistance=125;particleResolution=1";
	const std::string rest   = "sunShadowMaxDistance=60;r_enableSpotShadows=false;r_enableAmbientShadowing=false;"
	                           "particleResolution=1;r_projectedDecalEnable=false";
	const std::string low    = "r_forceViewportHeightForPixelSizeCalc=720;" + rest;
	const std::string lowest = "r_forceViewportHeightForPixelSizeCalc=480;" + rest;
	Check(Play({}) == std::pair<std::string, std::string>("-", "-"), "a new player's start sets something");
	Check(Play({{"quality", "extreme"}}) == std::pair<std::string, std::string>("-", "-"), "a preset no launcher wrote sets something");
	Check(Play({{"quality", "standard"}}) == std::pair<std::string, std::string>("-", "-"), "none chosen sets something");
	Check(Play({{"quality", "ultra"}}) == std::pair<std::string, std::string>("-", "0"), "Ultra");
	Check(Play({{"quality", "high"}}) == std::pair<std::string, std::string>("-", "1"), "High");
	Check(Play({{"quality", "medium"}}) == std::pair<std::string, std::string>(medium, "1"), "Medium");
	Check(Play({{"quality", "low"}}) == std::pair<std::string, std::string>(low, "2"), "Low");
	Check(Play({{"quality", "low"}}, "PPSA99999") == std::pair<std::string, std::string>("-", "2"), "another game gets Low's settings");
	Check(Play({{"quality", "LOWEST"}}) == std::pair<std::string, std::string>(lowest, "2"), "Lowest");
	Check(Play({{"quality", "lowest"}, {"detail_reflections", "maybe"}, {"detail_sunshadows", "500"}}).first == lowest,
	      "a value no launcher wrote is sent");

	// Each detail alone: its key, its value, what Play sets.
	const std::vector<std::vector<std::string>> expected {
	    {"textures", "0", "-", "0"},
	    {"textures", "1", "-", "1"},
	    {"textures", "2", "-", "2"},
	    {"sunshadows", "125", "sunShadowMaxDistance=125", "-"},
	    {"sunshadows", "60", "sunShadowMaxDistance=60", "-"},
	    {"lampshadows", "off", "r_enableSpotShadows=false", "-"},
	    {"ambientshadows", "off", "r_enableAmbientShadowing=false", "-"},
	    {"distance", "720", "r_forceViewportHeightForPixelSizeCalc=720", "-"},
	    {"distance", "480", "r_forceViewportHeightForPixelSizeCalc=480", "-"},
	    {"decals", "off", "r_projectedDecalEnable=false", "-"},
	    {"particles", "off", "particleResolution=1", "-"},
	    {"reflections", "off", "r_ssrMethod=0", "-"},
	    {"bloom", "off", "r_bloomEnable=false", "-"},
	    {"depthoffield", "off", "r_dofEnable=false", "-"},
	    {"motionblur", "off", "r_motionBlurEnable=false", "-"},
	    {"filmgrain", "off", "filmGrain_enable=false", "-"},
	};
	size_t named = 0;
	for (const auto& line: expected) {
		const auto sent = Play({{"detail_" + line[0], line[1]}});
		Check(sent.first == line[2] && sent.second == line[3], line[0] + " = " + line[1] + ": " + sent.first + ", " + sent.second);
	}
	for (const auto& detail: Details::All()) {
		named += detail.values.size() - 1;
		Check(Settings(g_root / "new.json").Str(detail.Key()).empty(), detail.id + " is apart in a new file");
	}
	Check(named == expected.size(), "a value has no expected result written down");

	// Lowest with its lamp shadows back, and no anti-aliasing beside a detail.
	Check(Play({{"quality", "lowest"}, {"detail_lampshadows", "on"}}) ==
	          std::pair<std::string, std::string>("r_forceViewportHeightForPixelSizeCalc=480;sunShadowMaxDistance=60;"
	                                              "r_enableAmbientShadowing=false;particleResolution=1;r_projectedDecalEnable=false",
	                                              "2"),
	      "Lowest with its lamp shadows");
	Check(Play({{"upscaler", "off"}, {"detail_reflections", "off"}}).first ==
	          "r_ssrMethod=0;r_aaMethod=0;r_aaEnableTemporalProjectMatrixJitter=false",
	      "no anti-aliasing beside a detail");
	Check(Play({{"detail_reflections", "off"}, {"extra_args", "KYTY_GAME_CONVARS=r_fps=1"}}).first == "r_fps=1", "the extra option lost");
	Check(Play({{"detail_reflections", "off"}, {"detail_textures", "2"}}, "PPSA99999") == std::pair<std::string, std::string>("-", "2"),
	      "another game gets Demon's Souls' settings");

	// What the preset has anyway is not kept; a preset chosen takes every detail back.
	Settings settings(g_root / "page.json");
	settings.Set("quality", "medium");
	const auto& sun = Details::All()[2];
	Details::Set(settings, sun, "60", false);
	Check(Details::Custom(settings) && settings.Str("detail_sunshadows") == "60", "a detail set apart is not kept");
	Details::Set(settings, sun, "125", false);
	Check(!Details::Custom(settings) && settings.Str("detail_sunshadows").empty(), "the preset's own value is kept");
	Details::Set(settings, sun, "250", false);
	Details::Choose(settings, "lowest", false);
	Check(!Details::Custom(settings) && Details::Get(settings, sun) == "60" && settings.Str("quality") == "lowest",
	      "a preset leaves a detail apart");

	// None chosen: Ultra, and High on a card of 12 GB or less; Ultra where the memory is not known.
	const uint64_t gib = uint64_t {1} << 30u;
	Check(Details::SmallCard(12 * gib) && Details::SmallCard(8 * gib) && !Details::SmallCard(12 * gib + 1) && !Details::SmallCard(0), "a small card");
	const auto& textures = Details::All().front();
	const auto  is       = [&](const char* saved, const char* shown, bool small_card) {
        return settings.Str("quality") == saved && Details::Shown(settings, small_card) == shown;
	};
	for (const bool small_card: {false, true}) {
		const char* own   = small_card ? "high" : "ultra";
		const char* other = small_card ? "ultra" : "high";
		settings.Set("quality", "standard");
		Check(is("standard", own, small_card) && Details::ShownValue(Details::Get(settings, textures), small_card) == (small_card ? "1" : "0"),
		      "the preset while none is chosen");
		Details::Choose(settings, other, small_card);
		Check(is(other, other, small_card), "the other of Ultra and High, chosen");
		Details::Choose(settings, own, small_card);
		Check(is("standard", own, small_card), "the card's own preset, chosen");
		// A detail that makes it another preset is that preset; else it is Custom.
		Details::Set(settings, textures, small_card ? "0" : "1", small_card);
		Check(is(other, other, small_card) && settings.Str("detail_textures").empty(), "Ultra with High's textures, or High with Ultra's");
		Details::Set(settings, textures, small_card ? "1" : "0", small_card);
		Check(is("standard", own, small_card), "and back");
		Details::Set(settings, textures, "2", small_card);
		Check(is("standard", "custom", small_card) && settings.Str("detail_textures") == "2", "textures of no such preset");
		Details::Choose(settings, "low", small_card);
		Details::Set(settings, Details::All()[1], "480", small_card);
		Check(is("lowest", "lowest", small_card), "Low with Lowest's distant detail");
	}

	// Asked before the large textures come whole to a small card, by either way, and not where they are whole already.
	const auto asked = [&](const char* quality, const char* own, const char* row, const char* value, bool small_card) {
		settings.Set("quality", quality);
		settings.Set("detail_textures", own);
		return Details::FillsCard(settings, row, value, small_card);
	};
	Check(asked("standard", "", "quality", "ultra", true) && asked("low", "", "quality", "ultra", true) &&
	          asked("standard", "", "textures", "0", true) && asked("medium", "", "textures", "0", true),
	      "full textures on a small card, not asked");
	Check(!asked("standard", "", "quality", "ultra", false) && !asked("low", "", "textures", "0", false) &&
	          !asked("medium", "0", "quality", "ultra", true) && !asked("ultra", "", "quality", "low", true) &&
	          !asked("low", "", "quality", "high", true) && !asked("low", "", "textures", "1", true) && !asked("low", "", "distance", "0", true),
	      "asked for nothing");

	// Their text, its own in each language.
	std::vector<std::string> keys {"quality.custom", "textures.full", "warning.accept"};
	for (const auto& preset: Details::Presets())
		keys.push_back("quality." + preset);
	for (const auto& detail: Details::All()) {
		keys.push_back(detail.id);
		keys.push_back(detail.id + ".desc");
		keys.push_back(detail.section);
		for (const auto& label: detail.labels)
			keys.push_back(label);
	}
	for (const auto language: {Strings::Language::Chinese, Strings::Language::Portuguese, Strings::Language::Russian}) {
		for (const auto& key: keys) {
			Strings::Current          = Strings::Language::English;
			const std::string english = Strings::T(key.c_str());
			Strings::Current          = language;
			// ("Ultra" is Portuguese as well.)
			const bool same = key == "quality.ultra" && language == Strings::Language::Portuguese;
			Check(english != key && (Strings::T(key.c_str()) != english || same), key + " is not its own");
		}
	}

	fs::remove_all(g_root);
	std::printf("Launcher details tests passed (%d checks).\n", g_checks);
	return 0;
}
