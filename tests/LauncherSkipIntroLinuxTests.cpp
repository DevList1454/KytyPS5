// SPDX-License-Identifier: GPL-2.0-or-later
// The Linux launcher's start-up skip (launcher-linux/skip_intro.h), the counterpart of LauncherSkipIntroTests.cs: off by
// default, kept in launcher-settings.json, KYTY_SKIP_INTRO=2 in Play's variables only when on, nothing of it when a
// KYTY_SKIP_INTRO is set for the game anyway (an extra option's pair, else the launcher's environment), which wins and
// is not cleared; its text in English, Chinese, Portuguese and Russian; ru as the window's
// language. At the end the Experimental page's "Keep textures on the card": off by default, KYTY_TEXTURE_HOST_MODE=pd when on.
//
//   cmake --build <build> --target kyty_launcher_skip_intro_tests && ctest -R launcher_skip_intro
#include "commands.h"
#include "game.h"
#include "platform.h"
#include "settings.h"
#include "skip_intro.h"
#include "strings.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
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

static void Fill(LauncherContext& context, const fs::path& root, bool skip, const std::string& extra) {
	static int plays = 0;
	context.root     = root;
	context.settings = std::make_unique<Settings>(root / ("play-" + std::to_string(++plays) + ".json"));
	context.settings->read_only = true;
	context.settings->Set("skip_intro", skip);
	context.settings->Set("extra_args", extra);
}

// Play's launch (Commands::Play).
static Launch Play(const fs::path& root, bool skip, const std::string& extra) {
	LauncherContext context {LauncherContext::Bare {}};
	Fill(context, root, skip, extra);
	return Commands(context).Play(GameInfo {}, true);
}

// The KYTY_SKIP_INTRO the game would get without the switch (Commands::SkipIntroSetElsewhere).
static std::optional<std::string> Elsewhere(const fs::path& root, const std::string& extra) {
	LauncherContext context {LauncherContext::Bare {}};
	Fill(context, root, true, extra);
	return Commands(context).SkipIntroSetElsewhere();
}

static const std::string* Value(const std::vector<std::pair<std::string, std::string>>& set, const std::string& key) {
	for (const auto& [name, value]: set)
		if (name == key) return &value;
	return nullptr;
}

static bool Is(const std::string* value, const char* text) {
	return value != nullptr && *value == text;
}

int main() {
	const fs::path root = fs::temp_directory_path() / ("kyty-skip-intro-test-" + std::to_string(getpid()));
	fs::remove_all(root);
	fs::create_directories(root);
	unsetenv("KYTY_SKIP_INTRO");

	// Off by default, in a new settings file and in one written before the switch existed; kept on and off, other keys
	// kept.
	const auto path = root / "launcher-settings.json";
	Check(!Settings(path).Bool("skip_intro"), "on by default");
	std::ofstream(path) << "{\"cheats\": true}";
	Check(!Settings(path).Bool("skip_intro"), "on in a file without it");
	{
		Settings settings(path);
		settings.Set("skip_intro", true);
		Check(settings.Save(), "not saved");
	}
	Check(Settings(path).Bool("skip_intro"), "not kept on");
	Check(Settings(path).Bool("cheats"), "another key lost");
	{
		Settings settings(path);
		settings.Set("skip_intro", false);
		Check(settings.Save(), "not saved");
	}
	Check(!Settings(path).Bool("skip_intro"), "not kept off");

	// Play: off, no KYTY_SKIP_INTRO; on, KYTY_SKIP_INTRO=2 and nothing else changed. It is never in the cleared list.
	const auto off = Play(root, false, "");
	const auto on  = Play(root, true, "");
	Check(Value(off.set, "KYTY_SKIP_INTRO") == nullptr, "off sets KYTY_SKIP_INTRO");
	Check(Is(Value(on.set, "KYTY_SKIP_INTRO"), "2"), "on does not set KYTY_SKIP_INTRO=2");
	Check(on.set.size() == off.set.size() + 1, "on sets more than KYTY_SKIP_INTRO");
	for (const auto& launch: {off, on})
		Check(std::find(launch.unset.begin(), launch.unset.end(), "KYTY_SKIP_INTRO") == launch.unset.end(),
		      "KYTY_SKIP_INTRO cleared");
	Check(!Elsewhere(root, ""), "not offered with nothing set");

	// An extra option's pair wins, on or off, and the switch is not offered then.
	for (const bool skip: {false, true}) {
		Check(Is(Value(Play(root, skip, "KYTY_SKIP_INTRO=1").set, "KYTY_SKIP_INTRO"), "1"), "the extra option's 1 lost");
		Check(Is(Value(Play(root, skip, "KYTY_SKIP_INTRO=0").set, "KYTY_SKIP_INTRO"), "0"), "the extra option's 0 lost");
	}
	Check(Elsewhere(root, "KYTY_SKIP_INTRO=1") == std::optional<std::string>("1"), "the extra option not seen");
	Check(Elsewhere(root, "KYTY_SKIP_INTRO=") == std::optional<std::string>("0"), "the empty extra option (0) not seen");
	// The launcher's environment (the game inherits it) wins too, and an extra option beats it.
	setenv("KYTY_SKIP_INTRO", "1", 1);
	Check(Value(Play(root, true, "").set, "KYTY_SKIP_INTRO") == nullptr, "set over the environment's");
	Check(Elsewhere(root, "") == std::optional<std::string>("1"), "the environment not seen");
	Check(Elsewhere(root, "KYTY_SKIP_INTRO=0") == std::optional<std::string>("0"), "the extra option does not beat it");
	unsetenv("KYTY_SKIP_INTRO");

	// Russian from its code (--lang, ui_language) and from the environment, as the other languages.
	Check(Strings::FromCode("ru") == Strings::Language::Russian, "ru: not Russian");
	unsetenv("LC_MESSAGES");
	setenv("LC_ALL", "ru_RU.UTF-8", 1);
	Check(Strings::FromCode("") == Strings::Language::Russian, "ru_RU.UTF-8: not Russian");
	setenv("LC_ALL", "C", 1);
	Check(Strings::FromCode("") == Strings::Language::English, "C: not English");

	// The text, its own in each language (T falls back to English for a key a language lacks); the set line names the
	// value that wins.
	const char* keys[] = {"skipintro", "skipintro.desc", "skipintro.set", "summary.skipIntro",
	                      "experimental.memory", "cardtextures", "cardtextures.desc", "summary.cardTextures"};
	Strings::Current = Strings::Language::English;
	std::vector<std::string> english;
	for (const char* key: keys) {
		english.emplace_back(Strings::T(key));
		Check(english.back() != key, std::string("English: ") + key + " missing");
	}
	for (const auto language: {Strings::Language::Chinese, Strings::Language::Portuguese, Strings::Language::Russian}) {
		Strings::Current = language;
		for (size_t i = 0; i < std::size(keys); ++i)
			Check(Strings::T(keys[i]) != english[i] && std::string(Strings::T(keys[i])) != keys[i],
			      std::string(keys[i]) + " is not its own");
	}
	for (const auto language: {Strings::Language::English, Strings::Language::Chinese, Strings::Language::Portuguese,
	                           Strings::Language::Russian}) {
		Strings::Current = language;
		Check(Strings::F("skipintro.set", {"KYTY_SKIP_INTRO", "1"}).find("KYTY_SKIP_INTRO=1") != std::string::npos, "set");
	}
	Strings::Current = Strings::Language::English;

	// "Keep textures on the card": off by default, its variable alone when on, an extra option's in its place, the shell's
	// not cleared.
	Check(!Settings(root / "new.json").Bool("card_textures"), "textures: on by default");
	const auto textures = [&](bool on, const std::string& extra) {
		LauncherContext context {LauncherContext::Bare {}};
		Fill(context, root, false, extra);
		context.settings->Set("card_textures", on);
		return Commands(context).Play(GameInfo {}, true);
	};
	const auto without = textures(false, ""), with = textures(true, "");
	Check(Value(without.set, "KYTY_TEXTURE_HOST_MODE") == nullptr, "textures: set while off");
	Check(Is(Value(with.set, "KYTY_TEXTURE_HOST_MODE"), "pd") && with.set.size() == without.set.size() + 1, "textures: on");
	Check(Is(Value(textures(true, "KYTY_TEXTURE_HOST_MODE=host").set, "KYTY_TEXTURE_HOST_MODE"), "host"), "textures: the extra option lost");
	Check(std::find(without.unset.begin(), without.unset.end(), "KYTY_TEXTURE_HOST_MODE") == without.unset.end(), "textures: the shell's cleared");

	fs::remove_all(root);
	std::printf("Launcher start-up skip tests passed (%d checks).\n", g_checks);
	return 0;
}
