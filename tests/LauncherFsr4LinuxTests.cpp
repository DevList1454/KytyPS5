// SPDX-License-Identifier: GPL-2.0-or-later
// The Linux launcher's FSR 4 model and runtime (launcher-linux/commands.cpp, platform.cpp): fsr4_model "standard" by
// default and kept in launcher-settings.json; Play's FFXVK_FSR4_MODEL=lite only with FSR 4 chosen and in place and Lite
// chosen, else the variable in the cleared list so that one exported in the shell does not reach the game; an extra
// option's pair winning; get-fsr4-linux.sh found at the root and run for the emulator's folder; the texts in English,
// Chinese, Portuguese and Russian.
//
//   cmake --build <build> --target kyty_launcher_fsr4_tests && ctest -R launcher_fsr4
#include "commands.h"
#include "game.h"
#include "platform.h"
#include "settings.h"
#include "strings.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>
#include <unistd.h>

namespace fs = std::filesystem;

static int g_checks = 0;
static void Check(bool value, const std::string& message) {
	++g_checks;
	if (!value) {
		std::printf("FAIL: %s\n", message.c_str());
		std::exit(1);
	}
}

struct Case {
	std::string upscaler = "fsr4";
	std::string model    = "standard";
	std::string extra;
	bool        amd     = true;
	bool        runtime = true; // libffx_vk_linux.so and AMD's DLLs in the emulator's fsr4 folder
};

static void Touch(const fs::path& path) {
	fs::create_directories(path.parent_path());
	std::ofstream(path) << "";
}

// A package folder: kyty_emulator, and its fsr4 folder with what Fsr4Folder looks for when `runtime`.
static fs::path Package(const fs::path& root, bool runtime) {
	static int packages = 0;
	const auto folder   = root / ("package-" + std::to_string(++packages));
	Touch(folder / "kyty_emulator");
	if (runtime) {
		Touch(folder / "fsr4" / "libffx_vk_linux.so");
		Touch(folder / "fsr4" / "amd_fidelityfx_upscaler_vk.dll");
	}
	return folder;
}

static void Fill(LauncherContext& context, const fs::path& root, const Case& c) {
	static int plays = 0;
	context.root     = Package(root, c.runtime);
	context.emulator = context.root / "kyty_emulator";
	context.amd      = c.amd;
	context.settings = std::make_unique<Settings>(root / ("play-" + std::to_string(++plays) + ".json"));
	context.settings->read_only = true;
	context.settings->Set("upscaler", c.upscaler);
	context.settings->Set("fsr4_model", c.model);
	context.settings->Set("extra_args", c.extra);
}

static Launch Play(const fs::path& root, const Case& c) {
	LauncherContext context {LauncherContext::Bare {}};
	Fill(context, root, c);
	return Commands(context).Play(GameInfo {}, true);
}

static const std::string* Value(const Launch& launch, const std::string& key) {
	for (const auto& [name, value]: launch.set)
		if (name == key) return &value;
	return nullptr;
}

static bool Is(const std::string* value, const char* text) {
	return value != nullptr && *value == text;
}

static bool Cleared(const Launch& launch, const std::string& key) {
	return std::find(launch.unset.begin(), launch.unset.end(), key) != launch.unset.end();
}

int main() {
	const fs::path root = fs::temp_directory_path() / ("kyty-fsr4-test-" + std::to_string(getpid()));
	fs::remove_all(root);
	fs::create_directories(root);
	unsetenv("KYTY_FSR4_DIR");
	unsetenv("FFXVK_FSR4_MODEL");

	// "standard" by default, in a new settings file and in one written before the key existed; kept, other keys kept.
	const auto path = root / "launcher-settings.json";
	Check(Settings(path).Str("fsr4_model") == "standard", "not standard by default");
	std::ofstream(path) << "{\"cheats\": true}";
	Check(Settings(path).Str("fsr4_model") == "standard", "not standard in a file without it");
	{
		Settings settings(path);
		settings.Set("fsr4_model", "lite");
		Check(settings.Save(), "not saved");
	}
	Check(Settings(path).Str("fsr4_model") == "lite", "lite not kept");
	Check(Settings(path).Bool("cheats"), "another key lost");

	// FSR 4 in place, Lite chosen: FSR 4 with FFXVK_FSR4_MODEL=lite, not cleared.
	Case lite;
	lite.model      = "lite";
	const auto on   = Play(root, lite);
	Check(Is(Value(on, "KYTY_UPSCALER"), "fsr") && Is(Value(on, "KYTY_FSR4"), "1"), "Lite: FSR 4 not asked for");
	Check(Is(Value(on, "FFXVK_FSR4_MODEL"), "lite"), "Lite: FFXVK_FSR4_MODEL=lite not set");
	Check(!Cleared(on, "FFXVK_FSR4_MODEL"), "Lite: FFXVK_FSR4_MODEL cleared");

	// Standard: FSR 4, no FFXVK_FSR4_MODEL, and the variable cleared; one exported in the shell does not pass either.
	setenv("FFXVK_FSR4_MODEL", "lite", 1);
	const auto standard = Play(root, Case {});
	unsetenv("FFXVK_FSR4_MODEL");
	Check(Is(Value(standard, "KYTY_FSR4"), "1"), "Standard: FSR 4 not asked for");
	Check(Value(standard, "FFXVK_FSR4_MODEL") == nullptr, "Standard sets FFXVK_FSR4_MODEL");
	Check(Cleared(standard, "FFXVK_FSR4_MODEL"), "Standard: FFXVK_FSR4_MODEL not cleared");
	Check(on.set.size() == standard.set.size() + 1, "Lite sets more than FFXVK_FSR4_MODEL");
	Check(Commands::Script(standard).find("unset") != std::string::npos &&
	          Commands::Script(standard).find("FFXVK_FSR4_MODEL") != std::string::npos,
	      "Standard's script does not clear FFXVK_FSR4_MODEL");

	// Lite chosen but no FSR 4 running: FSR 3 chosen, FSR 4 not in place, no Radeon. Never the variable, always cleared.
	for (const auto& [name, c]: std::vector<std::pair<std::string, Case>> {
	         {"FSR 3", {"fsr", "lite", "", true, true}},
	         {"no runtime", {"fsr4", "lite", "", true, false}},
	         {"no Radeon", {"fsr4", "lite", "", false, true}},
	         {"the game's upscaler", {"", "lite", "", true, true}}}) {
		const auto launch = Play(root, c);
		Check(Value(launch, "KYTY_FSR4") == nullptr, name + ": KYTY_FSR4 set");
		Check(Value(launch, "FFXVK_FSR4_MODEL") == nullptr, name + ": FFXVK_FSR4_MODEL set");
		Check(Cleared(launch, "FFXVK_FSR4_MODEL"), name + ": FFXVK_FSR4_MODEL not cleared");
	}

	// An extra option's pair wins: lite over Standard, an empty one removes Lite's (and the variable is cleared then).
	Case extra_lite;
	extra_lite.extra   = "FFXVK_FSR4_MODEL=lite";
	const auto forced  = Play(root, extra_lite);
	Check(Is(Value(forced, "FFXVK_FSR4_MODEL"), "lite"), "the extra option's lite lost");
	Check(!Cleared(forced, "FFXVK_FSR4_MODEL"), "the extra option's lite cleared");
	Case extra_none    = lite;
	extra_none.extra   = "FFXVK_FSR4_MODEL=";
	const auto removed = Play(root, extra_none);
	Check(Value(removed, "FFXVK_FSR4_MODEL") == nullptr, "the extra option's empty pair did not remove Lite's");
	Check(Cleared(removed, "FFXVK_FSR4_MODEL"), "the extra option's empty pair: not cleared");

	// get-fsr4-linux.sh: found at the root, run there for the emulator's folder.
	{
		LauncherContext context {LauncherContext::Bare {}};
		Fill(context, root, Case {});
		Check(Commands(context).GetFsr4().argv.size() == 2, "GetFsr4: not the script and the emulator's folder");
		context.fsr4_script = context.root / "get-fsr4-linux.sh";
		const auto launch   = Commands(context).GetFsr4();
		Check(launch.argv.size() == 2 && launch.argv[0] == context.fsr4_script.string(), "GetFsr4: not the script");
		Check(fs::path(launch.argv[1]) == fs::canonical(context.root), "GetFsr4: not the emulator's folder");
		Check(launch.directory == context.root, "GetFsr4: not run at the root");
	}

	// The texts, their own in each language (T falls back to English for a key a language lacks).
	const char* keys[] = {"upscaler.fsr4",          "upscaler.fsr4Note",         "upscaler.fsr4Missing",
	                      "upscaler.fsr4NoAmd",     "upscaler.fsr4Model",        "upscaler.fsr4ModelStandard",
	                      "upscaler.fsr4ModelLite", "upscaler.fsr4ModelNote",    "button.getfsr4",
	                      "fsr4runtime",            "fsr4runtime.desc",          "fsr4runtime.found",
	                      "fsr4runtime.none",       "fsr4runtime.noScript"};
	Strings::Current = Strings::Language::English;
	std::vector<std::string> english;
	for (const char* key: keys) {
		english.emplace_back(Strings::T(key));
		Check(english.back() != key, std::string("English: ") + key + " missing");
	}
	Check(std::string(Strings::T("upscaler.fsr4Missing")).find("get-fsr4-linux.sh") != std::string::npos,
	      "the missing-runtime note does not name the script");
	Check(std::string(Strings::T("upscaler.fsr4ModelNote")).find("same quality") == std::string::npos,
	      "the Lite note claims the same quality");
	for (const auto language: {Strings::Language::Chinese, Strings::Language::Portuguese, Strings::Language::Russian}) {
		Strings::Current = language;
		for (size_t i = 0; i < std::size(keys); ++i)
			Check(Strings::T(keys[i]) != english[i] && std::string(Strings::T(keys[i])) != keys[i],
			      std::string(keys[i]) + " is not its own");
		Check(Strings::F("fsr4runtime.found", {"/x/fsr4"}).find("/x/fsr4") != std::string::npos, "found: no folder");
	}
	Strings::Current = Strings::Language::English;

	fs::remove_all(root);
	std::printf("Launcher FSR 4 tests passed (%d checks).\n", g_checks);
	return 0;
}
