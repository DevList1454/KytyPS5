// SPDX-License-Identifier: GPL-2.0-or-later
// The Windows launcher's start-up skip (launcher-windows/SkipIntro.cs): off by default, kept in launcher-settings.json,
// KYTY_SKIP_INTRO=2 in Play's command only when on, nothing of it when a KYTY_SKIP_INTRO is set for the game anyway (a
// Command-line options' -Set pair, else the launcher's environment), which wins; its text in English, Chinese and Russian.
// The repository's folder is the argument.
using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;

namespace KytyLauncher {
static class LauncherSkipIntroTests {
	const ulong GiB = 1UL << 30;
	static int checks;
	static void Check(bool value, string message) {
		++checks;
		if (!value) throw new Exception(message);
	}
	static Commands NewCommands(string root, bool skip, string extra) {
		var settings = new Settings(Path.Combine(root, "play-" + Guid.NewGuid().ToString("N") + ".json"));
		settings.Set("skip_intro", skip);
		settings.Set("extra_args", extra);
		return new Commands(new LauncherContext(root, settings, 16 * GiB, 16));
	}
	// Play's -Set pairs (Commands.PlayCommand).
	static List<string> PlaySets(string root, bool skip, string extra) {
		var parts = NewCommands(root, skip, extra).PlayCommand(null, true).Split(' ');
		var at    = Array.IndexOf(parts, "-Set");
		return at < 0 || at + 1 >= parts.Length ? new List<string>() : parts[at + 1].Split(',').ToList();
	}
	static int Main(string[] args) {
		var root = Path.Combine(Path.GetTempPath(), "kyty-skip-intro-test-" + Guid.NewGuid().ToString("N"));
		Directory.CreateDirectory(root);
		try {
			Environment.SetEnvironmentVariable("KYTY_SKIP_INTRO", null);

			// Off by default, in a new settings file and in one written before the switch existed; kept on and off, other
			// keys kept.
			var path = Path.Combine(root, "launcher-settings.json");
			Check(!new Settings(path).Bool("skip_intro"), "on by default");
			File.WriteAllText(path, "{\"cheats\": true}");
			Check(!new Settings(path).Bool("skip_intro"), "on in a file without it");
			var settings = new Settings(path);
			settings.Set("skip_intro", true);
			settings.Save();
			Check(new Settings(path).Bool("skip_intro"), "not kept on");
			Check(new Settings(path).Bool("cheats"), "another key lost");
			settings.Set("skip_intro", false);
			settings.Save();
			Check(!new Settings(path).Bool("skip_intro"), "not kept off");

			// Play: off, no KYTY_SKIP_INTRO; on, KYTY_SKIP_INTRO=2 and nothing else changed.
			var off = PlaySets(root, false, "");
			var on  = PlaySets(root, true, "");
			Console.WriteLine("Play's -Set, off: " + string.Join(",", off));
			Console.WriteLine("Play's -Set, on:  " + string.Join(",", on));
			Check(!off.Any(s => s.StartsWith("KYTY_SKIP_INTRO=")), "off sends KYTY_SKIP_INTRO");
			Check(on.Except(off).SequenceEqual(new[] { "KYTY_SKIP_INTRO=2" }) && off.Except(on).Count() == 0,
			      "on adds more or less than KYTY_SKIP_INTRO=2");
			Check(NewCommands(root, true, "").SkipIntroSetElsewhere == null, "offered with nothing set");

			// The Command-line options' own pair wins, on or off, and the switch is not offered then.
			foreach (var skip in new[] { false, true }) {
				var one = PlaySets(root, skip, "-Set KYTY_SKIP_INTRO=1");
				Check(one.Count(s => s.StartsWith("KYTY_SKIP_INTRO=")) == 1 && one.Contains("KYTY_SKIP_INTRO=1"),
				      "the options' KYTY_SKIP_INTRO=1 lost (" + skip + ")");
				var zero = PlaySets(root, skip, "-Set KYTY_SKIP_INTRO=0");
				Check(zero.Count(s => s.StartsWith("KYTY_SKIP_INTRO=")) == 1 && zero.Contains("KYTY_SKIP_INTRO=0"),
				      "the options' KYTY_SKIP_INTRO=0 lost (" + skip + ")");
			}
			Check(NewCommands(root, true, "-Set KYTY_SKIP_INTRO=1").SkipIntroSetElsewhere == "1", "the options' pair not seen");
			Check(NewCommands(root, true, "-Set KYTY_SKIP_INTRO=").SkipIntroSetElsewhere == "0",
			      "the options' empty pair (0, as run-windows.ps1 makes it) not seen");
			Check(NewCommands(root, true, "-Set KYTY_SKIP_INTRO=1").SkipIntroSet == null, "a pair sent beside the options'");
			// The launcher's environment (the game inherits it) wins too, and an options' pair beats it.
			Environment.SetEnvironmentVariable("KYTY_SKIP_INTRO", "1");
			Check(!PlaySets(root, true, "").Any(s => s.StartsWith("KYTY_SKIP_INTRO=")), "sent over the environment's");
			Check(NewCommands(root, true, "").SkipIntroSetElsewhere == "1", "the environment not seen");
			Check(NewCommands(root, true, "-Set KYTY_SKIP_INTRO=0").SkipIntroSetElsewhere == "0",
			      "the options' pair does not beat the environment");
			Environment.SetEnvironmentVariable("KYTY_SKIP_INTRO", null);

			// The text, its own in each language (T falls back to English for a key a language lacks); the set line names
			// the value that wins.
			var keys = new[] { "skipintro", "skipintro.desc", "skipintro.set", "summary.skipIntro" };
			Strings.Language = UiLanguage.English;
			var english = keys.ToDictionary(k => k, k => Strings.T(k));
			foreach (var key in keys) Check(english[key] != key, "English: " + key + " missing");
			foreach (var language in new[] { UiLanguage.Chinese, UiLanguage.Russian }) {
				Strings.Language = language;
				foreach (var key in keys)
					Check(Strings.T(key) != english[key] && Strings.T(key) != key, language + ": " + key + " is not its own");
			}
			foreach (var language in new[] { UiLanguage.English, UiLanguage.Chinese, UiLanguage.Russian }) {
				Strings.Language = language;
				Check(SkipIntro.Description(null) == Strings.T("skipintro.desc"), language + ": desc");
				Check(SkipIntro.Description("1").Contains("KYTY_SKIP_INTRO=1"), language + ": set");
			}
			Strings.Language = UiLanguage.English;
			Console.WriteLine("Launcher start-up skip tests passed (" + checks + " checks).");
			return 0;
		} catch (Exception error) {
			Console.WriteLine("FAIL: " + error.Message);
			return 1;
		} finally {
			try {
				Directory.Delete(root, true);
			} catch (Exception) {
			}
		}
	}
}
}
