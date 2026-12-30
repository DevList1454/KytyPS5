using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Text;
using System.Text.RegularExpressions;

namespace KytyLauncher {

// The command lines the buttons run: run-windows.ps1 and precompile-windows.ps1 in a console window of their own, as
// launcher.ps1 started them (Get-PlayCommand, Get-PrecompileCommand), so run.cmd and the launcher stay one path.
sealed class Commands {
	readonly LauncherContext context;

	public Commands(LauncherContext context) {
		this.context = context;
	}

	Settings S { get { return context.Settings; } }

	// Windows PowerShell and cmd.exe by their paths: a PC whose PATH lacks their folder did not know "powershell"
	// (issue #55), and a file named "cmd" in the working folder made Windows ask which app should open it (issue #47).
	static string PowerShell() {
		var exe = Path.Combine(Environment.SystemDirectory, "WindowsPowerShell", "v1.0", "powershell.exe");
		return File.Exists(exe) ? "\"" + exe + "\"" : "powershell";
	}

	public static string Cmd() {
		var comspec = Environment.GetEnvironmentVariable("ComSpec");
		return !string.IsNullOrEmpty(comspec) && File.Exists(comspec) ? comspec : Path.Combine(Environment.SystemDirectory, "cmd.exe");
	}

	public bool Dlss { get { return context.FrameGenAvailable && S.Str("upscaler") == "dlss"; } }
	// Mode 4's gate (Mode4.Check) on the variables as the game will see them: the Command-line options' -Set pair, else
	// the launcher's own environment, which the game inherits.
	public Mode4.Verdict Mode4Verdict {
		get { return Mode4.Check(context.RamBytes, (uint)Math.Max(0, context.PerformanceCpus), GameVariables()); }
	}
	// The variables as the game will see them: the Command-line options' -Set pair, else the launcher's own environment.
	Func<string, string> GameVariables() {
		var sets = ExtraOptions().Where(option => IsSet(option.Key) && option.Value != null).Select(option => option.Value).ToList();
		return name => Mode4.FromSetOptions(sets, name) ?? Environment.GetEnvironmentVariable(name);
	}
	// Mode 4 (the Emulation page's Parallel translation): on, and offered on this PC (gated here, at Play: the saved choice
	// stays as it was where it is not offered).
	public bool Mode4On { get { return Mode4.Set(S.Bool("mode4"), Mode4Verdict) != null; } }
	// The weave's gate (Weave.Check) on the same variables, mode 4's gate among them.
	public Weave.Verdict WeaveVerdict {
		get {
			return Weave.Check(Mode4Verdict, (uint)Math.Max(0, context.PerformanceCpus), (uint)Environment.ProcessorCount,
			                   GameVariables());
		}
	}
	// The weave (the same setting): on, offered on this PC, and no mode 4 sent (the emulator runs one of the two, mode 4
	// first; the page offers one choice, and this keeps a settings file with both on to what the emulator would run).
	public bool WeaveOn { get { return Weave.On(S.Bool("weave"), WeaveVerdict, Mode4On); } }
	// The weave keeps a core for its render thread (src/local/local-platform.cpp RenderCoreChoice): KYTY_RENDER_CORE set
	// to a CPU or auto; or unset with no KYTY_RENDER_CPUS, which run-windows.ps1 sets itself on a CPU with efficiency cores
	// (it places the render thread on the performance cores, and then no core is kept).
	public bool KeepsCore {
		get {
			var variables = GameVariables();
			var core = variables("KYTY_RENDER_CORE");
			if (!string.IsNullOrEmpty(core)) return core != "off" && core != "0";
			return string.IsNullOrEmpty(variables("KYTY_RENDER_CPUS")) && context.EfficiencyMask == 0;
		}
	}
	// The Emulation page's core reservation (ReserveCore.cs): its gate, with the weave as Play would send it; and on
	// and offered, when Play starts its helper before the game.
	public ReserveCore.Gate ReserveGate {
		get { return ReserveCore.Check(WeaveOn, KeepsCore, ReserveCore.Helper(context.EmulatorExe)); }
	}
	public bool ReserveOn { get { return S.Bool("reserve_core") && ReserveGate == ReserveCore.Gate.Available; } }
	// The Game page's start-up skip (SkipIntro.cs): the KYTY_SKIP_INTRO the game would get without it (null: none, and the
	// switch is offered), and Play's pair for it.
	public string SkipIntroSetElsewhere { get { return SkipIntro.SetElsewhere(GameVariables()); } }
	public string SkipIntroSet { get { return SkipIntro.Set(S.Bool("skip_intro"), SkipIntroSetElsewhere); } }
	// AMD's FSR upscaling: FSR 3 built into the emulator, any graphics card, or AMD's runtime where the emulator finds it
	// (FSR 4 on the Radeon cards AMD lists for it).
	public bool FsrUpscaler { get { return S.Str("upscaler") == "fsr"; } }
	// FSR 3 chosen on the Graphics page beside FSR 4: the built-in one, whatever runtime is there. Never set by itself, so
	// settings saved before the choice existed start the game as they did.
	public bool Fsr3Chosen { get { return S.Str("fsr_version") == "3"; } }

	// The game window's size as "<width>x<height>", which run-windows.ps1 takes as two numbers: another text in the file (put
	// there by hand) is the usual size.
	public string Resolution {
		get {
			var size = Regex.Match(S.Str("resolution"), @"^\s*(\d{3,5})\s*[xX×]\s*(\d{3,5})\s*$");
			return size.Success ? size.Groups[1].Value + "x" + size.Groups[2].Value : "2560x1440";
		}
	}

	// The game window's height in pixels: in full screen the display's, else the chosen size's (a window larger than the
	// display is shrunk by the emulator); 0 when unknown.
	public static int WindowHeight(string resolution, bool fullscreen, int display) {
		if (fullscreen) return display;
		var parts = (resolution ?? "").Split('x');
		int height;
		if (parts.Length < 2 || !int.TryParse(parts[1], out height)) return 0;
		return display > 0 && height > display ? display : height;
	}

	// Game output "Automatic": the game's 1080p output for a 16:9 game window (or screen, in full screen) at most 1080
	// lines high, which shows it pixel for pixel and saves the 4K post-processing; 4K otherwise.
	public static bool AutoHdOutput(string resolution, bool fullscreen, string ratio, int display) {
		var height = WindowHeight(resolution, fullscreen, display);
		return ratio == "16:9" && height > 0 && height <= 1080;
	}

	public bool HdOutput {
		get {
			var output = S.Str("output");
			return output == "1080p" ||
			       (output == "auto" && AutoHdOutput(Resolution, S.Bool("fullscreen"), S.Str("ratio"), context.DisplayHeight));
		}
	}

	// Game output "1440p", with DLSS or FSR 3 only: the PS5 Pro path's output at 2560x1440 (run-windows.ps1 -OutputHeight,
	// KYTY_OUTPUT_HEIGHT: a 1440p screen gets the upscaler's own picture). The game's TAA has no such output: 4K.
	public bool Output1440 { get { return S.Str("output") == "1440p" && (Dlss || FsrUpscaler); } }

	// direct (--play, a start from Steam or a shortcut, maybe with only a gamepad at hand): no dialogs (-Prompt) and no
	// wait for a key after a crash.
	public string PlayCommand(GameInfo game = null, bool direct = false) {
		var size = Resolution.Split('x');
		var arguments = new List<string> { "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", Quote(Path.Combine(context.Root, "run-windows.ps1")) };
		if (!direct) arguments.Add("-Prompt");
		// (The core reservation: run-windows.ps1 starts its helper with Windows' prompt before the game. Not
		// in a direct start, where nobody may be at the keyboard to answer it.)
		if (ReserveOn && !direct) arguments.Add("-ReserveCore");
		arguments.AddRange(new[] { "-Follow", "-Width", size[0], "-Height", size[1], "-Language", Number(S.Int("language")) });
		var ratio = S.Str("ratio");
		var wide = ratio == "21:9" || ratio == "32:9";
		// (-AspectFit: the 16:9 picture between black bars on a screen of another shape; with 21:9 or 32:9 the frames without
		// the 3D view, the movies, the title and the loading screens, which fill the screen stretched otherwise: "wide_bars",
		// in a window too.)
		if (S.Bool("fullscreen")) {
			arguments.Add("-Fullscreen");
			if (S.Bool("aspect") && !wide) arguments.Add("-AspectFit");
		}
		if (wide && S.Bool("wide_bars")) arguments.Add("-AspectFit");
		if (!S.Bool("redzone")) arguments.Add("-NoRedZone");
		// (The 30 fps lock: KYTY_FLIP_RATE=1 below, at 60 Hz: up to 120 fps it would be 60.)
		if (S.Bool("fps120") && !S.Bool("fps30")) arguments.Add("-Fps120");
		// Presents wait for the display's refresh (Vulkan FIFO): no tearing, and G-SYNC/FreeSync displays keep adapting.
		if (S.Bool("vsync")) arguments.AddRange(new[] { "-PresentMode", "Fifo" });
		// (AMD Anti-Lag, an experiment, works on top of low latency.)
		// (Only with an AMD card, as it is only offered there: the choice stays saved, and earlier launchers' window took it back.)
		var antiLag = S.Bool("antilag") && context.AmdGpu;
		if (S.Bool("lowlatency") || antiLag) arguments.Add("-LowLatency");
		if (S.Bool("hdr")) arguments.Add("-Hdr");
		// The cheats file of this title, when it has one: the emulator applies the mods left enabled in it.
		if (S.Bool("cheats")) {
			var patch = (game ?? GameInfo.Read(S.GamePath, context.PrecompileTool, context.Root)).CheatFile(context.Root);
			if (patch != null) arguments.AddRange(new[] { "-Patch", Quote(patch) });
		}
		var dlss = Dlss;
		// The upscaler's own render height (a chosen height is always passed: without one the game follows the window);
		// DLSS and FSR 3 share the PS5 Pro path's.
		var height = dlss || FsrUpscaler ? S.Int("render_dlss") : S.Int("render");
		if (height > 0) arguments.AddRange(new[] { "-RenderHeight", Number(height) });
		if (wide) arguments.AddRange(new[] { "-Aspect", ratio });
		// The graphics preset and what is set apart from it (Details.cs): the textures here, the game's settings below.
		var textures = Details.Textures.Get(S);
		if (textures != "auto") arguments.AddRange(new[] { "-TextureReduce", textures });
		var fsrOn = context.FsrAvailable && S.Bool("fsr");
		if (fsrOn) arguments.Add("-Fsr");
		var frameGen = S.Int("framegen");
		if (!fsrOn && context.FrameGenAvailable && frameGen >= 2) arguments.AddRange(new[] { "-FrameGen", Number(frameGen - 1) });
		if (dlss) arguments.AddRange(new[] { "-Upscaler", "dlss" });
		else if (FsrUpscaler) arguments.AddRange(new[] { "-Upscaler", "fsr" });
		// No anti-aliasing: Demon's Souls' TAA and its camera jitter off (the game's own upscaling stays).
		else if (S.Str("upscaler") == "off") arguments.AddRange(new[] { "-Antialiasing", "off" });
		// (With DLSS too: its PS5 Pro path then makes the 1080p output, the 3D at most 1080 high.)
		if (HdOutput) arguments.Add("-HdOutput");
		else if (Output1440) arguments.AddRange(new[] { "-OutputHeight", "1440" });
		if (context.FrameGenAvailable && ((!fsrOn && frameGen >= 2) || dlss)) arguments.AddRange(new[] { "-StreamlineDir", Quote(context.Streamline) });
		AddGpu(arguments);
		var sets = new List<string>();
		// (-Set takes the place of what -Antialiasing off gives the game, so that is named here too. A game whose title was
		// not read gets them as well: only a game with Demon's Souls' command-line file reads them.)
		var variables = Details.Variables(S);
		if (variables.Count != 0 && (game == null || game.DemonsSouls)) {
			if (S.Str("upscaler") == "off") variables.AddRange(new[] { "r_aaMethod=0", "r_aaEnableTemporalProjectMatrixJitter=false" });
			sets.Add("KYTY_GAME_CONVARS=" + string.Join(";", variables));
		}
		if (FsrUpscaler && Fsr3Chosen) sets.Add("KYTY_FSR_RUNTIME=0");
		// The emulator's panel at the top right of the game image: the frame rate and frame times, or with the GPU,
		// processor and memory too (F8 in the game switches it).
		var hud = S.Int("hud");
		if (hud >= 1) sets.Add("KYTY_FPS_HUD=" + Number(Math.Min(hud, 2)));
		// Safe GPU mode: Demon's Souls' compute work one dispatch after another (no GPU hangs, ~37% slower).
		if (S.Bool("safegpu")) sets.Add("KYTY_COMPUTE_CHAIN=0");
		// Experiments: each frame presented as it is handed over (variable refresh rate displays, issue #37), and AMD Anti-Lag.
		if (S.Bool("present_direct")) sets.Add("KYTY_PRESENT_DIRECT=1");
		// Frames flip as soon as they are done, not on the 60 Hz vblanks (VRR displays, issue #221).
		if (S.Bool("vrr_flips")) sets.Add("KYTY_VRR=1");
		if (antiLag) sets.Add("KYTY_ANTI_LAG=1");
		// The game's 3D view at most every 2nd vblank: a steady 30 fps at the same game speed (movies and menus keep 60).
		if (S.Bool("fps30")) sets.Add("KYTY_FLIP_RATE=1");
		// Memory kept in RAM against the MEMORY_MANAGEMENT blue screen (issue #50): a 6 GB working-set floor, no trims of its own.
		if (S.Bool("keep_resident")) sets.AddRange(new[] { "KYTY_RESIDENT_MB=6144", "KYTY_WORKING_SET_TRIM=0" });
		// A small card's textures kept in its own memory while there is room (12 GB or less; Catalog.cs).
		if (S.Bool("card_textures")) sets.Add("KYTY_TEXTURE_HOST_MODE=pd");
		// The parallel translation (mode 4), where it is offered: nothing otherwise, so the emulator runs as without it.
		if (Mode4On) sets.Add("KYTY_SPECULATE=4");
		// The weave: on by default in the emulator; turned off here, KYTY_WEAVE=0 where it is offered and mode 4 not sent.
		else if (Weave.Set(S.Bool("weave"), WeaveVerdict, false) is string weaveOff) sets.Add(weaveOff);
		// The audio output the game is told (it mixes for it; a TV when none is set, issue #207).
		var audioOutput = S.Str("audio_output");
		if (audioOutput == "headphones" || audioOutput == "amplifier" || audioOutput == "soundbar") sets.Add("KYTY_AUDIO_OUTPUT=" + audioOutput);
		// The start-up skip (Game page): KYTY_SKIP_INTRO=2 when on, unless the game gets a KYTY_SKIP_INTRO anyway.
		if (SkipIntroSet is string skipIntro) sets.Add(skipIntro);
		// The DualSense speaker's own volume (0 when the switch above is off; the haptics stay), then what a hit feels
		// like: the motor drive as a percent of the mainline 2.0x, and the length of one drive report. Each is sent only
		// when moved off the emulator's own default, so an untouched launcher plays exactly as before.
		var padVolume = S.Bool("pad_speaker") ? Math.Max(0, Math.Min(S.Int("pad_speaker_volume"), 100)) : 0;
		if (padVolume != 100) sets.Add("KYTY_DUALSENSE_SPEAKER_VOLUME=" + Number(padVolume));
		var padStrength = Math.Max(0, Math.Min(S.Int("pad_vibration"), 400));
		if (padStrength != 200) sets.Add("KYTY_DUALSENSE_VIBRATION_MOTOR_GAIN=" + (padStrength / 100.0).ToString("0.##", CultureInfo.InvariantCulture));
		var padLength = Math.Max(5, Math.Min(S.Int("pad_vibration_ms"), 500));
		if (padLength != 60) {
			sets.Add("KYTY_DUALSENSE_VIBRATION_MOTOR_MS=" + Number(padLength));
			// The report's own length cannot lengthen the tail by itself: the hold falls to its floor first and
			// the fade stops there, so a longer report is never seen. The decay decides how long that takes, and
			// the slider scales both - 20 ms is a tap (0.35 per report), 60 ms the emulator's own 0.6, 500 ms a
			// long rumble (0.92).
			var padDecay = padLength <= 60
				? 0.30 + (0.60 - 0.30) * (padLength - 5) / 55.0
				: 0.60 + (0.92 - 0.60) * (padLength - 60) / 440.0;
			sets.Add("KYTY_DUALSENSE_VIBRATION_MOTOR_DECAY=" + padDecay.ToString("0.###", CultureInfo.InvariantCulture));
		}
		// The actuators (the sustained part of a hit - a spell's whole charge is mostly these). A percent of the
		// emulator's 4.0, sent only when moved.
		var padActuator = Math.Max(5, Math.Min(S.Int("pad_actuator"), 400));
		if (padActuator != 400) sets.Add("KYTY_DUALSENSE_HAPTICS_GAIN=" + (padActuator / 100.0).ToString("0.##", CultureInfo.InvariantCulture));
		// The DLSS model chosen on the Graphics page (a preset letter; none: the DLSS version's own choice).
		var preset = S.Str("dlss_preset");
		if (dlss && preset.Length == 1 && preset[0] >= 'A' && preset[0] <= 'O') sets.Add("KYTY_DLSS_PRESET=" + preset);
		// The sharpening chosen there: DLSS's (KYTY_DLSS_SHARPNESS, 0-1; none: not sharpened), FSR 3's (KYTY_FSR_SHARPNESS;
		// none: its 0.6).
		var sharpness = S.Str("dlss_sharpness");
		if (dlss && (sharpness == "0.3" || sharpness == "0.6" || sharpness == "0.9")) sets.Add("KYTY_DLSS_SHARPNESS=" + sharpness);
		var fsrSharpness = S.Str("fsr_sharpness");
		if (FsrUpscaler && (fsrSharpness == "0" || fsrSharpness == "0.3" || fsrSharpness == "0.9")) sets.Add("KYTY_FSR_SHARPNESS=" + fsrSharpness);
		// The Advanced page's extra options: their -Set pairs join (or replace) the launcher's own.
		var extra = ExtraOptions();
		if (S.Bool("keyboard_prompts"))
			extra.RemoveAll(option => string.Equals(option.Key, "-KeyboardMouseControls", StringComparison.OrdinalIgnoreCase) ||
					string.Equals(option.Key, "-KeyboardMouseBindings", StringComparison.OrdinalIgnoreCase));
		foreach (var option in extra) {
			if (!IsSet(option.Key) || option.Value == null) continue;
			foreach (var pair in Regex.Split(option.Value, ",(?=[A-Za-z_][A-Za-z0-9_]*=)")) {
				var key = pair.Split('=')[0];
				sets.RemoveAll(set => string.Equals(set.Split('=')[0], key, StringComparison.OrdinalIgnoreCase));
				sets.Add(pair);
			}
		}
		if (sets.Count != 0) arguments.AddRange(new[] { "-Set", string.Join(",", sets) });
		var gamePath = S.GamePath;
		if (gamePath.Length != 0) arguments.AddRange(new[] { "-Game", Quote(gamePath) });
		// Their other options in place of the launcher's of the same name (run-windows.ps1 takes each once), else added.
		foreach (var option in extra) {
			if (IsSet(option.Key)) continue;
			var at = arguments.FindIndex(RunArgumentsStart, a => string.Equals(a, option.Key, StringComparison.OrdinalIgnoreCase));
			if (at >= 0) arguments.RemoveRange(at, at + 1 < arguments.Count && !arguments[at + 1].StartsWith("-") ? 2 : 1);
			arguments.Add(option.Key);
			if (option.Value != null) arguments.Add(option.Value.IndexOf(' ') >= 0 ? Quote(option.Value) : option.Value);
		}
		// Applied after Advanced options so artwork and edited bindings agree for this launch.
		// Both GUI Play and --play use this command; no persistent input config is changed.
		if (S.Bool("keyboard_prompts")) arguments.AddRange(new[] { "-KeyboardMouseControls", "-KeyboardMouseBindings", KeyboardLayout.Read(S).Encoded() });
		// The console stays for the live log; after a crash it waits for a key (not when direct).
		return PowerShell() + " " + string.Join(" ", arguments) + (direct ? "" : " & if !errorlevel! neq 0 pause");
	}

	// (Where run-windows.ps1's own arguments start: after -NoProfile -ExecutionPolicy Bypass -File <script>.)
	const int RunArgumentsStart = 5;
	// Characters cmd would take itself in the command line (/v:on: ! too), and quotes: an option holding one is left out.
	static readonly char[] CmdCharacters = { '&', '|', '<', '>', '^', '!', '%', '"' };

	// The graphics card chosen on the Advanced page (a PC with more than one), by its name: the game and the precompile
	// both use it (run-windows.ps1 / precompile-windows.ps1 -Gpu; issue #132).
	void AddGpu(List<string> arguments) {
		var gpu = S.Str("gpu");
		if (gpu.Length != 0 && gpu.IndexOfAny(CmdCharacters) < 0) arguments.AddRange(new[] { "-Gpu", Quote(gpu) });
	}

	static bool IsSet(string name) {
		return string.Equals(name, "-Set", StringComparison.OrdinalIgnoreCase);
	}

	// The Advanced page's extra options (settings extra_args), written as on a run.cmd line: each -Name with its value (the
	// next part when it does not start with -), "double quotes" keeping spaces in one. A value without a name is left out,
	// as is an option holding a character cmd would take itself.
	public List<KeyValuePair<string, string>> ExtraOptions() {
		var parts = new List<string>();
		var part = new StringBuilder();
		bool quoted = false, any = false;
		foreach (var c in S.Str("extra_args")) {
			if (c == '"') {
				quoted = !quoted;
				any = true;
			} else if (char.IsWhiteSpace(c) && !quoted) {
				if (any) parts.Add(part.ToString());
				part.Clear();
				any = false;
			} else {
				part.Append(c);
				any = true;
			}
		}
		if (any) parts.Add(part.ToString());
		var options = new List<KeyValuePair<string, string>>();
		for (int i = 0; i < parts.Count; i++) {
			var name = parts[i];
			if (name.Length < 2 || name[0] != '-') continue;
			var value = i + 1 < parts.Count && !parts[i + 1].StartsWith("-") ? parts[++i] : null;
			if (name.IndexOfAny(CmdCharacters) >= 0 || (value != null && value.IndexOfAny(CmdCharacters) >= 0)) continue;
			options.Add(new KeyValuePair<string, string>(name, value));
		}
		return options;
	}

	public Process StartPlay(bool direct = false) {
		var game = GameInfo.Read(S.GamePath, context.PrecompileTool, context.Root);
		KeyboardPrompts.Apply(game, S.Bool("keyboard_prompts"), S.Bool("keyboard_prompts") ? KeyboardLayout.Read(S) : null);
		return Start(PlayArguments(game.Found ? game : null, direct), direct);
	}

	public string PlayArguments(GameInfo game = null, bool direct = false) {
		return "/v:on /s /c \"" + PlayCommand(game, direct) + "\"";
	}

	public string PrecompileCommand(string option) {
		var arguments = new List<string> { "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", Quote(Path.Combine(context.Root, "precompile-windows.ps1")) };
		if (!string.IsNullOrEmpty(option)) arguments.Add(option);
		if (S.Bool("ecores") && context.EfficiencyMask != 0) arguments.AddRange(new[] { "-Affinity", context.EfficiencyMask.ToString(CultureInfo.InvariantCulture) });
		AddGpu(arguments);
		var gamePath = S.GamePath;
		if (gamePath.Length != 0) arguments.AddRange(new[] { "-Game", Quote(gamePath) });
		return PowerShell() + " " + string.Join(" ", arguments) + " & pause";
	}

	public string PrecompileArguments(string option) {
		return "/s /c \"" + PrecompileCommand(option) + "\"";
	}

	// (--play: the console minimized, so that the game's window is the one in front.)
	public Process Start(string cmdArguments, bool minimized = false) {
#if LAUNCHER_TESTS
		if (Outside.Watched) return Outside.Start(cmdArguments);
#endif
		return Process.Start(new ProcessStartInfo(Cmd(), cmdArguments) { UseShellExecute = true, WorkingDirectory = context.Root,
			WindowStyle = minimized ? ProcessWindowStyle.Minimized : ProcessWindowStyle.Normal });
	}

	// (A backslash at its end is doubled: with the quotation mark after it, "D:\" would run on into the next argument.)
	internal static string Quote(string text) {
		var end = text.Length;
		while (end > 0 && text[end - 1] == '\\') end--;
		return "\"" + text + text.Substring(end) + "\"";
	}

	static string Number(int value) {
		return value.ToString(CultureInfo.InvariantCulture);
	}
}

}
