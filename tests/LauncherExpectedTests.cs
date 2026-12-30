// SPDX-License-Identifier: GPL-2.0-or-later
// What each of the Windows launcher's settings must do, written down by hand and not taken from the code that does it: which
// settings each PC shows, which are greyed out in a new player's launcher, what a choice is called, what it writes into
// launcher-settings.json (an earlier launcher reads that too) and what Play then sends. Then what the start command must be
// on PCs with other number formats, with a cheat file, with settings of a newer launcher; and whose signatures count.
using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Text.RegularExpressions;
using System.Threading;

namespace KytyLauncher {
static partial class LauncherCatalogTests {
	// PC: its settings, page by page; those greyed out before anything is chosen in (brackets).
	static readonly string[] Shown = {
		"amd: mode resolution ratio (widebars) (aspect) hdr fps vsync lowlatency hud vrrflips presentdirect antilag / quality cardtextures upscaler fsrdir render (sharpen) framegen output / audiooutput speaker"
			+ " / vibration length haptics keyboard keys / language skipintro cheats / precompile translation (reserve) safegpu / redzone keepresident hints extra / uilang reopen files version",
		"amd,fsr4,twogpus,ecores: mode resolution ratio (widebars) (aspect) hdr fps vsync lowlatency hud vrrflips presentdirect antilag / quality cardtextures upscaler fsrdir render (sharpen) framegen output gpu / audiooutput speaker"
			+ " / vibration length haptics keyboard keys / language skipintro cheats / precompile ecores translation (reserve) safegpu / redzone keepresident hints extra / uilang reopen files version",
		"rtx,streamline: mode resolution ratio (widebars) (aspect) hdr fps vsync lowlatency hud vrrflips presentdirect / quality cardtextures upscaler streamline fsrdir render (sharpen) framegen output (dlssmodel) / audiooutput speaker"
			+ " / vibration length haptics keyboard keys / language skipintro cheats / precompile translation (reserve) safegpu / redzone keepresident hints extra / uilang reopen files version",
		"gtx,fewcores: mode resolution ratio (widebars) (aspect) hdr fps vsync lowlatency hud vrrflips presentdirect / quality cardtextures upscaler fsrdir render (sharpen) framegen output / audiooutput speaker"
			+ " / vibration length haptics keyboard keys / language skipintro cheats / precompile (translation) (reserve) safegpu / redzone keepresident hints extra / uilang reopen files version",
	};

	// PC | settings before | setting | value | its name | what is saved | what Play sends (with ! what it no longer does)
	static readonly string[] Expected = {
		"amd | | mode | true | Fullscreen | fullscreen=true | -Fullscreen",
		"amd | | resolution | 1920x1080 | 1920 × 1080 | resolution=1920x1080 | -Width 1920 -Height 1080",
		"amd | | ratio | 21:9 | 21:9 | ratio=21:9;resolution=3440x1440 | -Aspect 21:9",
		"amd | ratio=32:9;resolution=5120x1440 | ratio | 16:9 | 16:9 | ratio=16:9;resolution=2560x1440 | !-Aspect",
		"amd | ratio=21:9;resolution=3440x1440 | widebars | true | On | wide_bars=true | -AspectFit",
		"amd | fullscreen=true | aspect | false | Off | aspect=false | !-AspectFit",
		"amd | | hdr | true | On | hdr=true | -Hdr",
		"amd | | fps | 30 | 30 | fps30=true;fps120=false | KYTY_FLIP_RATE=1",
		"amd | | fps | 120 | 120 | fps30=false;fps120=true | -Fps120",
		"amd | fps120=true | fps | 60 | 60 | fps30=false;fps120=false | !-Fps120",
		"amd | fps30=true | fps | 60 | 60 | fps30=false;fps120=false | !KYTY_FLIP_RATE=1",
		"amd | | vsync | true | On | vsync=true | -PresentMode Fifo",
		"amd | | lowlatency | true | On | lowlatency=true | -LowLatency",
		"amd | | hud | 1 | Frame rate | hud=1 | KYTY_FPS_HUD=1",
		"amd | | hud | 2 | Detailed | hud=2 | KYTY_FPS_HUD=2",
		"amd | | vrrflips | true | On | vrr_flips=true | KYTY_VRR=1",
		"amd | | presentdirect | true | On | present_direct=true | KYTY_PRESENT_DIRECT=1",
		"amd | | antilag | true | On | antilag=true | KYTY_ANTI_LAG=1",
		"amd | | quality | low | Low | quality=low | -Quality low -TextureReduce 1",
		"amd | | quality | lowest | Lowest | quality=lowest | -Quality lowest -TextureReduce 2",
		"amd | | cardtextures | true | On | card_textures=true | KYTY_TEXTURE_HOST_MODE=pd",
		"amd | card_textures=true | cardtextures | false | Off | card_textures=false | !KYTY_TEXTURE_HOST_MODE",
		"amd | | upscaler | fsr3 | FSR 3 | upscaler=fsr | -Upscaler fsr",
		"amd,fsr4 | | upscaler | fsr3 | FSR 3 | upscaler=fsr;fsr_version=3 | KYTY_FSR_RUNTIME=0",
		"amd,fsr4 | upscaler=fsr;fsr_version=3 | upscaler | fsr4 | FSR 4 | upscaler=fsr;fsr_version= | !KYTY_FSR_RUNTIME=0",
		"amd,fsr4 | | upscaler | fsr4 | FSR 4 | upscaler=fsr;fsr_version= | -Upscaler fsr",
		"rtx,streamline | | upscaler | dlss | DLSS | upscaler=dlss | -Upscaler dlss",
		"rtx,streamline | | upscaler | fsr3 | FSR 3 | upscaler=fsr;fsr_version= | -Upscaler fsr",
		"amd | | upscaler | off | Off | upscaler=off | -Antialiasing off",
		"amd | upscaler=fsr | upscaler | | PS5 (TAA) | upscaler= | !-Upscaler fsr",
		"amd | | render | 1080 | 1080 | render=1080;render_dlss=1080 | -RenderHeight 1080",
		"amd | upscaler=fsr | render | 1440 | 1440 (Quality) | render=1440;render_dlss=1440 | -RenderHeight 1440",
		"amd | upscaler=fsr | sharpen | 0 | Off | fsr_sharpness=0 | KYTY_FSR_SHARPNESS=0",
		"amd | upscaler=fsr | sharpen | 0.3 | Low | fsr_sharpness=0.3 | KYTY_FSR_SHARPNESS=0.3",
		"amd | upscaler=fsr | sharpen | 0.9 | High | fsr_sharpness=0.9;dlss_sharpness= | KYTY_FSR_SHARPNESS=0.9",
		"amd | upscaler=fsr;fsr_sharpness=0.9 | sharpen | 0.6 | Medium | fsr_sharpness= | !KYTY_FSR_SHARPNESS",
		"rtx,streamline | upscaler=dlss | sharpen | 0.3 | Low | dlss_sharpness=0.3;fsr_sharpness= | KYTY_DLSS_SHARPNESS=0.3",
		"amd,fsr4 | | framegen | 1 | FSR 2× | fsr=true;framegen=0 | -Fsr",
		"rtx,streamline | | framegen | 2 | DLSS 2× | fsr=false;framegen=2 | -FrameGen 1",
		"rtx,streamline | | framegen | 4 | DLSS 4× (RTX 50) | fsr=false;framegen=4 | -FrameGen 3",
		"rtx,streamline,fsr4 | fsr=true;framegen=3 | framegen | 0 | Off | fsr=false;framegen=0 | !-Fsr",
		"amd | | output | 1080p | 1080p | output=1080p | -HdOutput",
		"amd | upscaler=fsr | output | 1440p | 1440p | output=1440p | -OutputHeight 1440",
		"amd | resolution=1280x720 | output | 4k | 4K (PS5) | output=4k | !-HdOutput",
		"rtx,streamline | upscaler=dlss | dlssmodel | K | | dlss_preset=K | KYTY_DLSS_PRESET=K",
		"amd,twogpus | | gpu | AMD Radeon(TM) Graphics | | gpu=AMD Radeon(TM) Graphics | -Gpu \"AMD Radeon(TM) Graphics\"",
		"amd | | audiooutput | headphones | Headphones | audio_output=headphones | KYTY_AUDIO_OUTPUT=headphones",
		"amd | | audiooutput | amplifier | | audio_output=amplifier | KYTY_AUDIO_OUTPUT=amplifier",
		"amd | | audiooutput | soundbar | | audio_output=soundbar | KYTY_AUDIO_OUTPUT=soundbar",
		"amd | | speaker | 35 | 35 | pad_speaker=true;pad_speaker_volume=35 | KYTY_DUALSENSE_SPEAKER_VOLUME=35",
		"amd | | speaker | 0 | 0 | pad_speaker=false;pad_speaker_volume=100 | KYTY_DUALSENSE_SPEAKER_VOLUME=0",
		"amd | | vibration | 250 | 250% | pad_vibration=250 | KYTY_DUALSENSE_VIBRATION_MOTOR_GAIN=2.5",
		"amd | | length | 100 | 100 ms | pad_vibration_ms=100 | KYTY_DUALSENSE_VIBRATION_MOTOR_MS=100",
		"amd | | haptics | 150 | 150% | pad_actuator=150 | KYTY_DUALSENSE_HAPTICS_GAIN=1.5",
		"amd | | keyboard | true | On | keyboard_prompts=true | -KeyboardMouseControls",
		"amd | | language | 18 | English (United Kingdom) | language=18 | -Language 18",
		"amd | | language | 0 | Japanese | language=0 | -Language 0",
		"amd | | skipintro | true | On | skip_intro=true | KYTY_SKIP_INTRO=2",
		"amd | | translation | mode4 | Mode 4 | mode4=true;weave=false | KYTY_SPECULATE=4",
		"amd | | translation | off | Off | mode4=false;weave=false | KYTY_WEAVE=0",
		"amd | mode4=true;weave=false | translation | weave | Weave | mode4=false;weave=true | !KYTY_SPECULATE=4",
		"amd | | safegpu | true | On | safegpu=true | KYTY_COMPUTE_CHAIN=0",
		"amd | | redzone | false | Off | redzone=false | -NoRedZone",
		"amd | | keepresident | true | On | keep_resident=true | KYTY_RESIDENT_MB=6144",
		"amd | | extra | -Set KYTY_X=1 | | extra_args=-Set KYTY_X=1 | KYTY_X=1",
		"amd | | uilang | ru | Русский | ui_language=ru | ",
		"amd | | reopen | true | On | reopen_launcher=true | ",
	};

	static string Saved(Settings settings, string key) {
		return settings.Copy()[key] is bool ? settings.Bool(key) ? "true" : "false" : settings.Str(key);
	}

	static object Typed(string text, object like) {
		return like is bool ? text == "true" : like is int ? int.Parse(text) : (object)text;
	}

	static LauncherContext PcWith(string words, string settings) {
		var context = Pc(words);
		foreach (var pair in settings.Split(new[] { ';' }, StringSplitOptions.RemoveEmptyEntries)) {
			var key = pair.Substring(0, pair.IndexOf('='));
			context.Settings.Set(key, Typed(pair.Substring(key.Length + 1), context.Settings.Copy()[key]));
		}
		return context;
	}

	static bool Sends(LauncherContext context, string what) {
		return (" " + new Commands(context).PlayCommand(null, true).Replace(",", " ") + " ").Contains(" " + what + " ") || Regex.IsMatch(what, "^KYTY_[A-Z_]+$") && new Commands(context).PlayCommand(null, true).Contains(what);
	}

	static void AsWritten() {
		Strings.Language = UiLanguage.English;
		foreach (var left in new[] { "kyty_core_reserve.exe", "kyty_emulator.exe", "game-path.txt" }) File.Delete(Path.Combine(root, left)); // (of a run that failed)
		foreach (var line in Shown) {
			var pc = line.Substring(0, line.IndexOf(':'));
			var context = Pc(pc);
			var catalog = new Catalog(context, new Commands(context));
			var shows = string.Join(" / ", catalog.Pages.Select(p => string.Join(" ", p.Items.Select(i => i.Blocked() == null ? i.Id : "(" + i.Id + ")"))));
			Check(shows == line.Substring(pc.Length + 2), pc + " shows " + shows);
			Check(!catalog.Items.Any(i => i.Changed), pc + ": changed in a new player's launcher: " + string.Join(" ", catalog.Items.Where(i => i.Changed).Select(i => i.Id)));
			if (!pc.StartsWith("rtx")) Check(!catalog.Pages.Any(p => (p.MoreName() + p.Title + p.Rule).Contains("DLSS")), pc + ": a page names DLSS");
		}
		var tested = new HashSet<string>();
		foreach (var line in Expected) {
			var part = line.Split('|').Select(p => p.Trim()).ToArray();
			var context = PcWith(part[0], part[1]);
			var item = new Catalog(context, new Commands(context)).Find(part[2]);
			var what = part[0] + ": " + part[2] + " = " + part[3];
			tested.Add(part[2]);
			var gone = part[6].StartsWith("!");
			Check(part[6].Length == 0 || Sends(context, part[6].TrimStart('!')) == gone, what + ": " + part[6] + " already as it should become");
			var value = Typed(part[3], item.Get());
			Check(part[4].Length == 0 || item.Word(value) == part[4], what + " is called " + item.Word(value));
			item.Set(value);
			foreach (var pair in part[5].Split(';')) Check(Saved(context.Settings, pair.Split('=')[0]) == pair.Substring(pair.IndexOf('=') + 1), what + " saves " + pair.Split('=')[0] + "=" + Saved(context.Settings, pair.Split('=')[0]));
			Check(part[6].Length == 0 || Sends(context, part[6].TrimStart('!')) != gone, what + ": Play " + (gone ? "still sends " : "does not send ") + part[6].TrimStart('!') + ": " + new Commands(context).PlayCommand(null, true));
		}
		// (Those whose effect needs more than a value: below.)
		tested.UnionWith(new[] { "cheats", "ecores", "reserve" });
		foreach (var pc in Pcs) {
			var context = Pc(pc);
			var untested = new Catalog(context, new Commands(context)).Items.Where(i => i.Set != null && !tested.Contains(i.Id)).Select(i => i.Id).ToList();
			Check(untested.Count == 0, "no expected effect is written down for " + string.Join(", ", untested));
		}

		// The core reservation (its helper beside the emulator; only from the window, whose Windows prompt someone answers).
		File.WriteAllText(Path.Combine(root, "kyty_core_reserve.exe"), "");
		var keeps = Pc("amd", "reserve_core", true);
		File.WriteAllText(Path.Combine(root, "kyty_emulator.exe"), "");
		keeps = Pc("amd", "reserve_core", true);
		// (Windows 11 24H2 on: an earlier Windows cannot, and nothing is sent.)
		Check(new Commands(keeps).PlayCommand(null, false).Contains(" -ReserveCore ") == (Environment.OSVersion.Version.Build >= 26100) && !new Commands(keeps).PlayCommand(null, true).Contains("-ReserveCore"), "the core reservation");
		File.Delete(Path.Combine(root, "kyty_core_reserve.exe"));
		File.Delete(Path.Combine(root, "kyty_emulator.exe"));
		// The efficiency cores left to the precompile.
		var cores = Pc("amd,ecores", "ecores", true);
		Check(new Commands(cores).PrecompileCommand("").Contains(" -Affinity 16711680 ") && !new Commands(Pc("amd,ecores")).PrecompileCommand("").Contains("-Affinity"), "the efficiency cores");
		Check(new Commands(cores).PrecompileCommand("-ExportHints").Contains(" -ExportHints ") && !new Commands(cores).PrecompileCommand("").Contains("-ExportHints"), "the hints");

		// From the window with dialogs and a wait after a crash, from Steam with neither; cmd's delayed expansion for that wait.
		var play = new Commands(Pc("amd"));
		string window = play.PlayArguments(null, false), steam = play.PlayArguments(null, true);
		Check(window.StartsWith("/v:on /s /c \"") && window.EndsWith("& if !errorlevel! neq 0 pause\"") && window.Contains(" -Prompt "), "from the window: " + window);
		Check(steam.StartsWith("/v:on /s /c \"") && !steam.Contains("pause") && !steam.Contains("-Prompt"), "from Steam: " + steam);

		// A cheat file of the game's title.
		var game = Path.Combine(root, "game-with-cheats");
		Directory.CreateDirectory(Path.Combine(game, "sce_sys"));
		Directory.CreateDirectory(Path.Combine(root, "_Patches"));
		File.WriteAllText(Path.Combine(game, "eboot.bin"), "");
		File.WriteAllText(Path.Combine(game, "sce_sys", "param.json"), "{\"titleId\": \"PPSA99999\", \"contentVersion\": \"01.007.000\", \"localizedParameters\": {\"defaultLanguage\": \"en-US\", \"en-US\": {\"titleName\": \"A game\"}}}");
		var patch = Path.Combine(root, "_Patches", "PPSA99999.json");
		Check(!new Commands(Pc("amd", "game", game, "cheats", true)).PlayCommand(null, true).Contains("-Patch"), "cheats without a cheat file");
		File.WriteAllText(patch, "{\"mods\": []}");
		Check(new Commands(Pc("amd", "game", game, "cheats", true)).PlayCommand(null, true).Contains(" -Patch \"" + patch + "\""), "the cheat file is not sent");
		Check(!new Commands(Pc("amd", "game", game)).PlayCommand(null, true).Contains("-Patch"), "cheats sent while they are off");
		var read = GameInfo.Read(game, null, root);
		Check(read.Found && read.Playable && read.TitleId == "PPSA99999" && read.ShortVersion == "1.07" && read.Name == "A game", "the game's title is read as " + read.TitleId + " " + read.ShortVersion + " " + read.Name);
		File.Delete(patch);

		// The game's folder of the launcher before launcher-settings.json.
		var legacy = Path.Combine(root, "game-path.txt");
		File.WriteAllText(legacy, "C:\\Games\\old\r\n");
		Check(new Commands(Pc("amd")).PlayCommand(null, true).Contains(" -Game \"C:\\Games\\old\"") && new Commands(Pc("amd", "game", "D:\\new")).PlayCommand(null, true).Contains(" -Game \"D:\\new\""), "game-path.txt");
		File.Delete(legacy);

		// What this launcher does not know stays in the file (a newer launcher's settings; the key bindings), and the file keeps
		// the byte order mark Windows PowerShell needs to read a folder with other letters than English ones.
		var file = Path.Combine(root, "kept.json");
		File.WriteAllText(file, "{\"game\": \"C:\\\\Игры\\\\游戏\", \"keyboard_binding_Cross\": \"J\", \"of_tomorrow\": {\"a\": [1, 2.5, \"x\"]}, \"redzone\": null}");
		new Settings(file).Save();
		var kept = File.ReadAllText(file);
		Check(kept.Contains("\"keyboard_binding_Cross\": \"J\"") && Regex.IsMatch(kept, "\"of_tomorrow\": \\{\"a\":\\[1,2\\.5,\"x\"\\]\\}") && kept.Contains("Игры\\\\游戏"), "settings it does not know: " + kept);
		Check(File.ReadAllBytes(file).Take(3).SequenceEqual(new byte[] { 0xEF, 0xBB, 0xBF }), "the settings file without its byte order mark");
		File.Delete(file);

		// Numbers for the emulator are written its way, whatever Windows' own.
		var mine = Thread.CurrentThread.CurrentCulture;
		foreach (var culture in new[] { "ru-RU", "de-DE", "zh-CN", "ar-SA", "tr-TR" }) {
			Thread.CurrentThread.CurrentCulture = new CultureInfo(culture);
			var numbers = new Commands(PcWith("amd,ecores", "pad_vibration=250;pad_vibration_ms=200;pad_actuator=150;quality=LOWEST;pad_speaker_volume=35")).PlayCommand(null, true);
			Check(numbers.Contains("KYTY_DUALSENSE_SPEAKER_VOLUME=35,KYTY_DUALSENSE_VIBRATION_MOTOR_GAIN=2.5,KYTY_DUALSENSE_VIBRATION_MOTOR_MS=200,KYTY_DUALSENSE_VIBRATION_MOTOR_DECAY=0.702,KYTY_DUALSENSE_HAPTICS_GAIN=1.5")
				&& numbers.Contains(" -Quality lowest -TextureReduce 2"), culture + ": " + numbers);
		}
		Thread.CurrentThread.CurrentCulture = mine;

		// The same numbers to fill in, in every language.
		foreach (var text in Strings.EveryText()) {
			var holes = text.Value.Select(t => string.Join("", Regex.Matches(t, @"\{\d\}").Cast<Match>().Select(m => m.Value).Distinct().OrderBy(m => m))).Distinct().ToList();
			Check(holes.Count == 1, "not the same to fill in, in every language: " + text.Key);
		}

		Signatures();
		foreach (var button in new[] { "1 up", "2 down", "4 left", "8 right", "16 play", "256 previous", "512 next", "4096 ok", "8192 back", "16384 reset", "32768 more", "32 ", "64 ", "128 " }) {
			var part = button.Split(' ');
			Check(Gamepad.XInput.Held(int.Parse(part[0])) == (part[1].Length == 0 ? 0 : Gamepad.Bit(part[1])), "an Xbox controller's button " + part[0]);
		}
	}

	// Whose signature counts, and that it is looked at: with a file of Windows' .NET, signed by Microsoft inside itself.
	static void Signatures() {
		var signed = typeof(object).Assembly.Location;
		Check(Signature.SignedBy(signed, "Microsoft Corporation"), signed + " is not signed by Microsoft here: another file is needed for this test");
		Check(!Signature.SignedBy(signed, "Advanced Micro Devices") && !Signature.SignedBy(signed, "NVIDIA Corporation"), "Microsoft's signature counts as AMD's or NVIDIA's");
		var folder = Path.Combine(root, "streamline-test");
		if (Directory.Exists(folder)) Directory.Delete(folder, true);
		Directory.CreateDirectory(Path.Combine(folder, "bin", "x64"));
		var file = Path.Combine(folder, "bin", "x64", "sl.interposer.dll");
		File.Copy(signed, file);
		File.SetAttributes(file, FileAttributes.Normal);
		Check(LauncherContext.FindStreamline(folder, "Microsoft Corporation") == Path.GetDirectoryName(file), "the Streamline SDK's bin\\x64 is not looked in");
		Check(LauncherContext.FindStreamline(Path.GetDirectoryName(file), "Microsoft Corporation") == Path.GetDirectoryName(file), "Streamline's own folder");
		Check(LauncherContext.FindStreamline(folder) == null, "a Streamline that is not NVIDIA's");
		var bytes = File.ReadAllBytes(file);
		bytes[bytes.Length / 2] ^= 1;
		File.WriteAllBytes(file, bytes);
		Check(!Signature.SignedBy(file, "Microsoft Corporation") && LauncherContext.FindStreamline(folder, "Microsoft Corporation") == null, "a file changed after it was signed");
		Directory.Delete(folder, true);
	}
}
}
