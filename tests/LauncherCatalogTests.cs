// SPDX-License-Identifier: GPL-2.0-or-later
// The Windows launcher's settings (launcher-windows/Catalog.cs), on simulated PCs and with many saved files: looking at a
// setting writes nothing; each option of each setting writes only that setting's own keys, is what the setting then shows,
// and "reset" and "undo" bring the default and the old choice back; the merged rows show what Play sends; FSR 4 set up for
// an earlier launcher stays FSR 4 with nothing chosen; every text is there in every language. No window, no game files.
using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Linq;

namespace KytyLauncher {
static class LauncherCatalogTests {
	static int checks;
	static string root;

	static void Check(bool value, string message) {
		++checks;
		if (!value) throw new Exception(message);
	}

	static readonly string[] Pcs = { "amd", "amd,fsr4", "amd,fsr3,twogpus", "rtx", "rtx,streamline", "rtx,streamline,fsr4,ecores", "gtx", "gtx,fsr4", "amd,lowram,fewcores", "amd,ecores" };

	static LauncherContext Pc(string words, params object[] settings) {
		LauncherContext.Simulate = words;
		var path = Path.Combine(root, "launcher-settings.json");
		File.Delete(path);
		var context = new LauncherContext();
		for (int i = 0; i + 1 < settings.Length; i += 2) context.Settings.Set((string)settings[i], settings[i + 1]);
		return context;
	}

	static bool Same(object a, object b) {
		return Convert.ToString(a, CultureInfo.InvariantCulture) == Convert.ToString(b, CultureInfo.InvariantCulture);
	}

	static List<string> Different(Dictionary<string, object> before, Dictionary<string, object> after) {
		return after.Where(pair => !before.ContainsKey(pair.Key) || !Same(before[pair.Key], pair.Value)).Select(pair => pair.Key).ToList();
	}

	static List<string> Sets(LauncherContext context) {
		var parts = new Commands(context).PlayCommand(null, true).Split(' ');
		var at = Array.IndexOf(parts, "-Set");
		return at < 0 ? new List<string>() : parts[at + 1].Split(',').ToList();
	}

	static void EveryOption(string pc, params object[] settings) {
		var context = Pc(pc, settings);
		var catalog = new Catalog(context, new Commands(context));
		var start = context.Settings.Copy();
		foreach (var item in catalog.Items) {
			// (Looking.)
			foreach (var language in new[] { UiLanguage.English, UiLanguage.Chinese, UiLanguage.Russian }) {
				Strings.Language = language;
				foreach (var text in new[] { item.Name(), item.Short(), item.Long(), item.Speed == null ? "x" : item.Speed(), item.Memory == null ? "x" : item.Memory(), item.Blocked() ?? "x" })
					Check(!string.IsNullOrEmpty(text) && !System.Text.RegularExpressions.Regex.IsMatch(text, @"^[a-z]+[a-z0-9]*\.[A-Za-z0-9.]+$") && !text.Contains("{0}"), pc + " " + language + ": " + item.Id + " lacks a text: " + text);
				if (pc.StartsWith("amd") || pc.StartsWith("gtx"))
					foreach (var text in new[] { item.Name(), item.Short(), item.Long() }.Concat(item.Options == null ? new string[0] : item.Options().Select(o => o.Label)))
						Check(!text.Contains("DLSS") && !text.Contains("Streamline"), pc + ": " + item.Id + " names DLSS: " + text);
			}
			Strings.Language = UiLanguage.English;
			var ignored = item.Changed;
			Check(Different(start, context.Settings.Copy()).Count == 0, pc + ": looking at " + item.Id + " wrote " + string.Join(",", Different(start, context.Settings.Copy())));
			if (item.Set == null) continue;
			// (Each value it can take.)
			var values = item.Options != null ? item.Options().Where(o => o.Blocked == null).Select(o => o.Value).ToList()
				: item.Kind == Kind.Switch ? new List<object> { true, false } : item.Kind == Kind.Slider ? new List<object> { item.Min, item.Max, item.Min + item.Step } : new List<object> { "-X", "" };
			foreach (var value in values) {
				context.Settings.Restore(start);
				catalog.HeightsFromSettings();
				if (item.Blocked() != null) break;
				item.Set(value);
				var wrote = Different(start, context.Settings.Copy());
				Check(wrote.All(item.Keys.Contains), pc + ": " + item.Id + " = " + value + " wrote " + string.Join(",", wrote));
				Check(Equals(item.Get(), value), pc + ": " + item.Id + " = " + value + " shows " + item.Get());
				if (item.Default == null) continue;
				item.Set(item.Default());
				Check(!item.Changed && item.Word(item.Get()).Length != 0, pc + ": " + item.Id + " is not at its default after a reset");
			}
			context.Settings.Restore(start);
			catalog.HeightsFromSettings();
			Check(Different(start, context.Settings.Copy()).Count == 0, pc + ": undo left something of " + item.Id);
		}
	}

	static object Shows(LauncherContext context, string id) {
		return new Catalog(context, new Commands(context)).Find(id).Get();
	}

	// "FSR SDK folder": AMD's files put next to the emulator, all or none, over nothing. `sdk`: AMD's unpacked SDK, or null
	// (then only what needs no file of AMD's).
	static void FsrFolder(string sdk) {
		var names = new[] { "amd_fidelityfx_framegeneration_vk.dll", "amd_fidelityfx_loader_vk.dll", "amd_fidelityfx_upscaler_vk.dll" };
		var folder = Path.Combine(root, "fsr-package");
		Func<string> there = () => string.Join(" ", Directory.GetFileSystemEntries(folder).Select(Path.GetFileName).OrderBy(n => n, StringComparer.Ordinal));
		Func<LauncherContext> package = () => {
			if (Directory.Exists(folder)) Directory.Delete(folder, true);
			Directory.CreateDirectory(folder);
			LauncherContext.Simulate = "";
			return new LauncherContext(folder, new Settings(Path.Combine(folder, "launcher-settings.json")), 0, 0);
		};
		// Files of the right names that are not AMD's.
		var fake = Path.Combine(root, "fsr-fake");
		Directory.CreateDirectory(fake);
		foreach (var name in names) File.WriteAllText(Path.Combine(fake, name), "not AMD's");
		var context = package();
		Check(context.UseFsrFolder(fake) == Strings.T("dialog.fsrBad") && there() == "" && !context.Fsr.Runtime, "files that are not AMD's are taken");
		Check(context.UseFsrFolder(Path.Combine(root, "nowhere")) == Strings.T("dialog.fsrBad"), "a folder that is not there");
		if (sdk == null) return;
		var before = context.Settings.Copy();
		Check(context.UseFsrFolder(sdk) == null && there() == string.Join(" ", names) && context.Fsr.Runtime && context.Fsr.FrameGeneration, "AMD's files are not put next to the emulator: " + there());
		Check(Different(before, context.Settings.Copy()).Count == 0, "the folder is saved");
		Check(FsrFiles.Find(sdk).All(file => File.ReadAllBytes(file).SequenceEqual(File.ReadAllBytes(Path.Combine(folder, Path.GetFileName(file))))), "a copy differs");
		// Again, and beside one of them: nothing there is written again.
		var kept = Path.Combine(folder, names[2]);
		File.SetLastWriteTimeUtc(kept, new DateTime(2020, 1, 1, 0, 0, 0, DateTimeKind.Utc));
		File.Delete(Path.Combine(folder, names[1]));
		Check(context.UseFsrFolder(sdk) == null && there() == string.Join(" ", names) && File.GetLastWriteTimeUtc(kept).Year == 2020, "a file already there is replaced");
		// Someone else's file of that name stays, and nothing is put beside it.
		context = package();
		File.WriteAllText(Path.Combine(folder, names[2]), "mine");
		Check(context.UseFsrFolder(sdk) == Strings.F("dialog.fsrOther", names[2]) && there() == names[2] && File.ReadAllText(Path.Combine(folder, names[2])) == "mine", "another's file: " + there());
		// Windows refuses the last one: the others are taken away again.
		context = package();
		Directory.CreateDirectory(Path.Combine(folder, names[1] + ".part"));
		var problem = context.UseFsrFolder(sdk);
		Check(problem != null && problem != Strings.T("dialog.fsrBad") && there() == names[1] + ".part" && !context.Fsr.Runtime, "a copy that failed leaves " + there());
		Directory.Delete(folder, true);
	}

	static int Main(string[] args) {
		root = Path.GetDirectoryName(System.Reflection.Assembly.GetExecutingAssembly().Location);
		try {
			File.WriteAllText(Path.Combine(root, "run-windows.ps1"), ""); // (what LauncherContext takes for the launcher's folder)
			var random = new Random(410);
			foreach (var pc in Pcs) {
				EveryOption(pc);
				EveryOption(pc, "upscaler", "fsr", "ratio", "21:9", "fullscreen", true, "output", "1080p", "fps30", true, "fps120", true, "mode4", true);
				EveryOption(pc, "upscaler", "dlss", "framegen", 4, "fsr", true, "output", "1440p", "render_dlss", 480, "resolution", "1920x1200", "render", 1234, "gpu", "Old card", "dlss_preset", "J");
				EveryOption(pc, "upscaler", "off", "weave", false, "pad_speaker", false, "pad_speaker_volume", 35, "language", 77, "quality", "LOW", "extra_args", "-Set KYTY_SKIP_INTRO=1,KYTY_WEAVE=0");
			}

			// The merged rows show what Play sends.
			Check((string)Shows(Pc("amd", "fps30", true, "fps120", true), "fps") == "30", "30 does not win over 120");
			Check((int)Shows(Pc("rtx,streamline,fsr4", "fsr", true, "framegen", 3), "framegen") == 1, "FSR frame generation does not win over DLSS's");
			Check((int)Shows(Pc("rtx,streamline", "fsr", true, "framegen", 3), "framegen") == 3, "DLSS frame generation lost without FSR's files");
			Check((string)Shows(Pc("amd", "mode4", true, "weave", true), "translation") == "mode4", "mode 4 does not win over the weave");
			Check((string)Shows(Pc("amd,lowram", "mode4", true, "weave", true), "translation") == "weave", "mode 4 shown where it is not offered");
			Check((int)Shows(Pc("amd", "pad_speaker", false, "pad_speaker_volume", 35), "speaker") == 0, "the speaker's switch does not win over its volume");

			// FSR 4 set up for an earlier launcher: "fsr" saved, no fsr_version. Shown as FSR 4 and started as before.
			var old = Pc("amd,fsr4", "upscaler", "fsr");
			Check((string)Shows(old, "upscaler") == "fsr4" && !Sets(old).Any(s => s.StartsWith("KYTY_FSR_RUNTIME")), "an FSR 4 player loses it");
			// Without AMD's files it is the FSR 3 built in, and becomes FSR 4 once they are there, as before.
			Check((string)Shows(Pc("amd", "upscaler", "fsr"), "upscaler") == "fsr3", "FSR without AMD's files is not shown as FSR 3");
			// FSR 3 chosen beside it, and back.
			var catalog = new Catalog(old, new Commands(old));
			catalog.Find("upscaler").Set("fsr3");
			Check(old.Settings.Str("upscaler") == "fsr" && Sets(old).Contains("KYTY_FSR_RUNTIME=0"), "FSR 3 chosen does not turn AMD's runtime off");
			catalog.Find("upscaler").Set("fsr4");
			Check(old.Settings.Str("upscaler") == "fsr" && !Sets(old).Any(s => s.StartsWith("KYTY_FSR_RUNTIME")), "FSR 4 chosen again keeps it off");
			// On an RTX PC "FSR 3" is the row's one FSR: choosing it changes nothing about the runtime.
			var rtx = Pc("rtx,streamline,fsr4");
			new Catalog(rtx, new Commands(rtx)).Find("upscaler").Set("fsr3");
			Check(rtx.Settings.Str("fsr_version") == "" && (string)Shows(rtx, "upscaler") == "fsr3", "FSR on an RTX PC");
			FsrFolder(args.Length != 0 ? args[0] : null);

			// A DLSS saved while its files are away stays saved.
			var away = Pc("rtx", "upscaler", "dlss", "framegen", 2);
			Check((string)Shows(away, "upscaler") == "" && away.Settings.Str("upscaler") == "dlss", "DLSS without its files");
			var other = new Catalog(away, new Commands(away));
			other.Find("vsync").Set(true);
			Check(away.Settings.Str("upscaler") == "dlss" && away.Settings.Int("framegen") == 2, "another setting drops a saved DLSS");

			// A render height comes back with the output that takes it.
			var tall = Pc("amd", "render", 2160);
			var heights = new Catalog(tall, new Commands(tall));
			heights.Find("ratio").Set("21:9");
			Check(tall.Settings.Int("render") < 2160, "21:9 keeps 2160");
			heights.Find("ratio").Set("16:9");
			Check(tall.Settings.Int("render") == 2160 && tall.Settings.Str("resolution") == "2560x1440", "16:9 does not bring 2160 and the size back");

			// A Sony controller's reports, each kind it sends: the DualSense's over USB, its short and its full one over
			// Bluetooth, the DualShock 4's over USB and its full one over Bluetooth.
			Func<int, int, int, byte[]> report = (id, sticks, buttons) => {
				var bytes = new byte[78];
				bytes[0] = (byte)id;
				for (int i = 0; i < 4; i++) bytes[sticks + i] = 128;
				bytes[buttons] = 8;
				return bytes;
			};
			foreach (var kind in new[] { new[] { 0x01, 1, 8, 0, 0 }, new[] { 0x01, 1, 5, 1, 0 }, new[] { 0x31, 2, 9, 1, 0 }, new[] { 0x01, 1, 5, 0, 1 }, new[] { 0x11, 3, 7, 1, 1 } }) {
				Func<byte[], int> held = bytes => SonyPad.Parse(bytes, kind[3] != 0, kind[4] != 0);
				var name = "report 0x" + kind[0].ToString("x") + (kind[3] != 0 ? " Bluetooth" : " USB") + (kind[4] != 0 ? " DualShock 4" : "");
				Check(held(report(kind[0], kind[1], kind[2])) == 0, name + ": something held at rest");
				foreach (var press in new[] { "0 0 up", "0 2 right", "0 4 down", "0 6 left", "0 24 reset", "0 40 ok", "0 72 back", "0 136 more", "1 1 previous", "1 2 next", "1 32 play" }) {
					var parts = press.Split(' ');
					var bytes = report(kind[0], kind[1], kind[2]);
					bytes[kind[2] + int.Parse(parts[0])] = byte.Parse(parts[1]);
					Check(held(bytes) == Gamepad.Bit(parts[2]), name + ": " + parts[2]);
				}
				foreach (var stick in new[] { "0 0 left", "0 255 right", "1 0 up", "1 255 down", "3 0 scrollUp", "3 255 scrollDown" }) {
					var parts = stick.Split(' ');
					var bytes = report(kind[0], kind[1], kind[2]);
					bytes[kind[1] + int.Parse(parts[0])] = byte.Parse(parts[1]);
					Check(held(bytes) == Gamepad.Bit(parts[2]), name + ": the stick " + parts[2]);
				}
			}
			Check(SonyPad.Parse(new byte[78], true, false) == -1, "a report of another kind is read");

			// Every text has its Chinese and Russian, its own unless it is a name or a number.
			var missing = Strings.Untranslated().ToList();
			Check(missing.Count == 0, "not translated: " + string.Join(", ", missing));
			Console.WriteLine("Launcher catalog tests passed (" + checks + " checks).");
			return 0;
		} catch (Exception error) {
			Console.WriteLine("FAIL: " + error.Message);
			return 1;
		}
	}
}
}
