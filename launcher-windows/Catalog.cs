// SPDX-License-Identifier: GPL-2.0-or-later
using System;
using System.Collections.Generic;
using System.Globalization;
using System.Linq;

namespace KytyLauncher {

enum Kind { Switch, Choice, List, Slider, Text, Buttons }

// One value a setting can take: its text, the value, and why it can't be picked now (null: it can).
sealed class Option {
	public string Label { get; private set; } // (properties: the lists' templates bind to them)
	public string Blocked { get; private set; }
	public object Value { get; private set; }

	public Option(string label, object value, string blocked = null) {
		Label = label;
		Value = value;
		Blocked = blocked;
	}

	public override string ToString() {
		return Label;
	}
}

// A button in a setting's row: its text and what the window does for it (MainWindow.Act).
sealed class RowButton {
	public string Text, Act;
}

// A setting as the pages show it. What it reads and writes in launcher-settings.json is here alone: a key is written
// only by Set, when the player changes that setting, so opening and closing the window changes no saved choice.
sealed class Item {
	public string Id, Section;       // Section: the heading it stands under, null none
	public Kind Kind;
	public bool More, Experimental;  // More: under "Show more"
	public int[] Issues = new int[0];
	public string[] Keys = new string[0]; // the keys Set writes (tests)
	public Func<object> Get, Default;     // Default null: nothing to reset
	public Action<object> Set;
	public Func<List<Option>> Options;
	public Func<string> Blocked = () => null; // why it is greyed out, null: it is not
	public Func<object, string> Warning = value => null; // what the player is asked before a value is taken, null: nothing
	public bool Even;                         // its control as wide as every other such row's (the Graphics page)
	public Func<string> Name, Short, Speed, Memory, Long;
	public int Min, Max, Step;
	public Func<int, string> Unit = v => v.ToString(CultureInfo.InvariantCulture);
	public Func<List<RowButton>> Buttons;
	public PageInfo Page;

	public bool Changed { get { return Default != null && Blocked() == null && !Equals(Get(), Default()); } }

	// A value as the note and the list of changes name it.
	public string Word(object value) {
		if (Kind == Kind.Slider) return Unit((int)value);
		if (Options != null) {
			var option = Options().FirstOrDefault(o => Equals(o.Value, value));
			if (option != null) return option.Label;
		}
		if (value is bool) return Strings.T((bool)value ? "on" : "off");
		var text = Convert.ToString(value, CultureInfo.InvariantCulture);
		return text.Length == 0 ? Strings.T("empty") : text;
	}
}

sealed class PageInfo {
	public string Id;
	public bool Apart;            // a line above it in the menu
	public Func<string> MoreName; // what "Show more" holds
	public readonly List<Item> Items = new List<Item>();
	public string Title { get { return Strings.T("page." + Id); } }
	public string Rule { get { return Strings.T("page." + Id + ".rule"); } }
}

// The settings, page by page, for this PC (a setting for hardware it does not have is left out).
sealed class Catalog {
	// The window's sizes for each aspect ratio of the 3D.
	static readonly Dictionary<string, string[]> ResolutionsByRatio = new Dictionary<string, string[]> {
		{ "16:9", new[] { "1280x720", "1600x900", "1920x1080", "2560x1440", "3840x2160" } },
		{ "21:9", new[] { "2560x1080", "3440x1440", "3840x1600", "5120x2160" } },
		{ "32:9", new[] { "3840x1080", "5120x1440", "7680x2160" } },
	};
	// The height Demon's Souls renders its 3D at (run-windows.ps1 -RenderHeight); its output and UI stay 3840x2160. The
	// upscalers' usual shares among them (issue #129): Ultra Quality 77% (1664 of 4K, 832 of 1080p), Quality 66.7%
	// (1440), Balanced 58% (1256), Performance 50% (1080), Ultra Performance 33% (720).
	static readonly int[] RenderHeights = { 2160, 1800, 1664, 1620, 1512, 1440, 1296, 1256, 1152, 1080, 900, 832, 720 };
	// Below 720 with the 1080p output only (issue #129): DLSS's Balanced, Performance and Ultra Performance there; the
	// game's TAA down to 540 (from 360 its picture is too soft).
	static readonly int[] LowRenderHeights = { 630, 540, 360 };
	// The 1440p output's (DLSS or FSR 3, PR #165): DLAA, Ultra Quality 1104, Quality 960, Balanced 840, Performance 720,
	// Ultra Performance 480 (its third; the emulator raises a height between the third and the half to the half).
	static readonly int[] Output1440Heights = { 1440, 1152, 1104, 1080, 960, 840, 720, 480 };

	readonly LauncherContext context;
	readonly Commands commands;
	// The render height last chosen for the upscalers ("render_dlss") and for the game's TAA ("render"): a height the
	// chosen output does not take comes back with an output that does.
	readonly Dictionary<string, int> renderWanted = new Dictionary<string, int>();
	public readonly List<PageInfo> Pages = new List<PageInfo>();

	public string PrecompileTime = ""; // "about 80 minutes" (MainWindow)
	public Func<string> CheatState = () => "", CheatFile = () => "";

	public Catalog(LauncherContext context, Commands commands) {
		this.context = context;
		this.commands = commands;
		foreach (var key in new[] { "render", "render_dlss" }) renderWanted[key] = S.Int(key);
		Display();
		Graphics();
		Audio();
		Controls();
		Game();
		Emulation();
		Advanced();
		Launcher();
	}

	Settings S { get { return context.Settings; } }
	public IEnumerable<Item> Items { get { return Pages.SelectMany(p => p.Items); } }

	public Item Find(string id) {
		return Items.First(i => i.Id == id);
	}

	static string T(string key) {
		return Strings.T(key);
	}

	static string F(string key, params object[] values) {
		return Strings.F(key, values);
	}

	PageInfo Page(string id, bool apart = false) {
		var page = new PageInfo { Id = id, Apart = apart, MoreName = () => "" };
		Pages.Add(page);
		return page;
	}

	Item Add(string id, string section, Kind kind, params string[] keys) {
		var page = Pages.Last();
		var item = new Item { Id = id, Section = section, Kind = kind, Keys = keys, Page = page, Name = () => T(id), Short = () => T(id + ".s"),
			Long = () => T(id + ".m") };
		page.Items.Add(item);
		return item;
	}

	Item AddSwitch(string id, string section, string key, bool standard) {
		var item = Add(id, section, Kind.Switch, key);
		item.Get = () => S.Bool(key);
		item.Set = value => S.Set(key, (bool)value);
		item.Default = () => standard;
		return item;
	}

	// ------------------------------------------------------------------ Display

	void Display() {
		var page = Page("display");
		page.MoreName = () => T(context.AmdGpu ? "more.displayAmd" : "more.display");
		var mode = Add("mode", "sec.screen", Kind.Choice, "fullscreen", "render", "render_dlss");
		mode.Options = () => new List<Option> { new Option(T("mode.window"), false), new Option(T("mode.full"), true) };
		mode.Get = () => S.Bool("fullscreen");
		mode.Set = value => {
			S.Set("fullscreen", (bool)value);
			FitRender();
		};
		mode.Default = () => false;

		var resolution = Add("resolution", "sec.screen", Kind.List, "resolution", "render", "render_dlss");
		resolution.Options = () => {
			var list = Resolutions().Select(size => new Option(SizeText(size), size)).ToList();
			// (A size written into the file by hand is shown, not replaced.)
			if (!list.Any(o => (string)o.Value == commands.Resolution)) list.Add(new Option(SizeText(commands.Resolution), commands.Resolution));
			return list;
		};
		resolution.Get = () => commands.Resolution;
		resolution.Set = value => {
			S.Set("resolution", (string)value);
			FitRender();
		};
		resolution.Default = () => NearestResolution("2560x1440");

		var ratio = Add("ratio", "sec.screen", Kind.Choice, "ratio", "resolution", "render", "render_dlss");
		ratio.Options = () => ResolutionsByRatio.Keys.Select(r => new Option(r, r)).ToList();
		ratio.Get = () => Ratio;
		ratio.Set = value => {
			S.Set("ratio", (string)value);
			// (The new shape's size nearest in height.)
			S.Set("resolution", NearestResolution(commands.Resolution));
			FitRender();
		};
		ratio.Default = () => "16:9";

		AddSwitch("widebars", "sec.screen", "wide_bars", false).Blocked = () => Ratio == "16:9" ? T("widebars.why") : null;
		AddSwitch("aspect", "sec.screen", "aspect", true).Blocked = () => !S.Bool("fullscreen") ? T("aspect.why") : Ratio != "16:9" ? T("aspect.whyWide") : null;
		AddSwitch("hdr", "sec.screen", "hdr", false);

		// (The 30 fps lock and "up to 120 fps" in one row; the lock wins, as in Commands.PlayCommand.)
		var fps = Add("fps", "sec.rate", Kind.Choice, "fps30", "fps120");
		fps.Options = () => new[] { "30", "60", "120" }.Select(v => new Option(v, v)).ToList();
		fps.Get = () => S.Bool("fps30") ? "30" : S.Bool("fps120") ? "120" : "60";
		fps.Set = value => {
			S.Set("fps30", (string)value == "30");
			S.Set("fps120", (string)value == "120");
		};
		fps.Default = () => "60";
		fps.Speed = () => T("fps.v");
		AddSwitch("vsync", "sec.rate", "vsync", false);
		AddSwitch("lowlatency", "sec.rate", "lowlatency", false);
		var hud = Add("hud", "sec.rate", Kind.Choice, "hud");
		hud.Options = () => new List<Option> { new Option(T("off"), 0), new Option(T("hud.rate"), 1), new Option(T("hud.detailed"), 2) };
		hud.Get = () => Math.Min(2, Math.Max(0, S.Int("hud")));
		hud.Set = value => S.Set("hud", (int)value);
		hud.Default = () => 0;

		Experiment(AddSwitch("vrrflips", null, "vrr_flips", false), 221);
		Experiment(AddSwitch("presentdirect", null, "present_direct", false), 37);
		if (context.AmdGpu) Experiment(AddSwitch("antilag", null, "antilag", false), 80);
	}

	static void Experiment(Item item, params int[] issues) {
		item.More = item.Section == null && item.Id != "keepresident" && item.Id != "reserve";
		item.Experimental = true;
		item.Issues = issues;
	}

	string Ratio { get { return ResolutionsByRatio.ContainsKey(S.Str("ratio")) ? S.Str("ratio") : "16:9"; } }

	string[] Resolutions() {
		return ResolutionsByRatio[Ratio];
	}

	static string SizeText(string size) {
		return size.Replace("x", " × ");
	}

	// `wanted` when it is one of the ratio's sizes, else the one nearest its height.
	string NearestResolution(string wanted) {
		var list = Resolutions();
		if (Array.IndexOf(list, wanted) >= 0) return wanted;
		int height;
		var parts = (wanted ?? "").Split('x');
		if (parts.Length < 2 || !int.TryParse(parts[1], out height)) height = 1440;
		return list.OrderBy(size => Math.Abs(int.Parse(size.Split('x')[1]) - height)).First();
	}

	// ------------------------------------------------------------------ Graphics

	// DLSS where it runs (an NVIDIA RTX card with Streamline), FSR on any graphics card: the PS5 Pro path, whose render
	// height is its own setting (render_dlss); else the game's TAA's (render).
	public bool Upscales { get { return commands.Dlss || commands.FsrUpscaler; } }
	string RenderKey { get { return Upscales ? "render_dlss" : "render"; } }

	void Graphics() {
		var rtx = context.RtxGpu;
		var page = Page("graphics");
		// (The graphics card's row: on a PC with more than one, or with a card saved that is no longer there.)
		var pickGpu = context.Gpus.Count > 1 || S.Str("gpu").Length != 0;
		page.MoreName = () => T(rtx ? pickGpu ? "more.graphicsRtxGpu" : "more.graphicsRtx" : pickGpu ? "more.graphicsGpu" : "more.graphics");

		// (Choosing a preset sets every detail back to it; "Custom" shows that one is apart, and can't be chosen itself.)
		var quality = Add("quality", "sec.preset", Kind.List, new[] { "quality" }.Concat(Details.All.Select(d => d.Key)).ToArray());
		quality.Options = () => Details.Presets.Select(v => new Option(T("quality." + v), v))
			.Concat(new[] { new Option(T("quality.custom"), "custom", Details.Custom(S) ? null : T("quality.customWhy")) }).ToList();
		quality.Get = () => Details.Shown(S, context.SmallCard);
		quality.Set = value => { if ((string)value != "custom") Details.Choose(S, (string)value, context.SmallCard); };
		quality.Default = () => Details.Default(context.SmallCard);
		quality.Warning = value => (string)value == "ultra" ? FullTextures() : null;
		quality.Speed = () => T("quality.v");
		// A card of 12 GB or less gets its new textures in the PC's memory once half of its own is in use; on, they stay on
		// the card while there is room (KYTY_TEXTURE_HOST_MODE=pd, vma.cpp CreateImage). A larger card has that rule only while
		// frame generation, an upscaler or other programs leave it less than 12 GB.
		foreach (var detail in Details.All.Where(d => d.Section == Details.Textures.Section)) AddDetail(detail);
		var cardTextures = Add("cardtextures", Details.Textures.Section, Kind.Choice, "card_textures");
		cardTextures.Options = () => new List<Option> { new Option(T("on"), true), new Option(T("off"), false) };
		cardTextures.Get = () => S.Bool("card_textures");
		cardTextures.Set = value => S.Set("card_textures", (bool)value);
		cardTextures.Default = () => false;
		cardTextures.Experimental = true;
		cardTextures.Speed = () => T("cardtextures.v");
		cardTextures.Memory = () => T("cardtextures.mem");

		foreach (var detail in Details.All.Where(d => d.Section != Details.Textures.Section)) AddDetail(detail);

		// "fsr" in the file is AMD's runtime where the emulator finds it (FSR 4 on the Radeon cards AMD lists), else the FSR
		// 3 built in, as before this row told them apart. FSR 3 chosen here is kept in fsr_version, which only then sends
		// KYTY_FSR_RUNTIME=0 (Commands.PlayCommand): a player whose FSR 4 works keeps it without choosing anything.
		var upscaler = Add("upscaler", "sec.upscaling", Kind.Choice, "upscaler", "fsr_version", "render", "render_dlss");
		upscaler.Options = () => {
			var list = new List<Option> { new Option(T("upscaler.game"), "") };
			if (rtx) list.Add(new Option(T("upscaler.dlss"), "dlss", context.FrameGenAvailable ? null : T("why.streamline")));
			list.Add(new Option(T("upscaler.fsr3"), "fsr3"));
			if (context.OffersFsr4) list.Add(new Option(T("upscaler.fsr4"), "fsr4", context.Fsr.Runtime ? null : T("why.fsrFolder")));
			// (No upscaler and no anti-aliasing: run-windows.ps1 -Antialiasing off, issue #220.)
			list.Add(new Option(T("upscaler.off"), "off"));
			return list;
		};
		upscaler.Get = () => {
			switch (S.Str("upscaler")) {
				// (A DLSS chosen on this PC stays saved while its runtime is missing; the game then runs its own TAA.)
				case "dlss": return commands.Dlss ? "dlss" : "";
				case "fsr": return context.OffersFsr4 && context.Fsr.Runtime && !commands.Fsr3Chosen ? "fsr4" : "fsr3";
				case "off": return "off";
				default: return "";
			}
		};
		upscaler.Set = value => {
			var chosen = (string)value;
			S.Set("upscaler", chosen == "fsr3" || chosen == "fsr4" ? "fsr" : chosen);
			if (chosen == "fsr3" || chosen == "fsr4") S.Set("fsr_version", chosen == "fsr3" && context.OffersFsr4 ? "3" : "");
			FitRender();
		};
		upscaler.Default = () => "";
		upscaler.Short = () => T(rtx ? context.FrameGenAvailable ? "upscaler.s.rtx" : "upscaler.s.rtxNone"
			: !context.OffersFsr4 ? "upscaler.s.other" : context.Fsr.Runtime ? "upscaler.s.amd" : "upscaler.s.amdNone");
		upscaler.Speed = () => T("upscaler.v");
		upscaler.Long = () => T(rtx ? "upscaler.m.rtx" : context.OffersFsr4 ? "upscaler.m.amd" : "upscaler.m.other");

		if (rtx) {
			var streamline = Add("streamline", "sec.upscaling", Kind.Buttons);
			streamline.Short = () => T(context.FrameGenAvailable ? "streamline.found" : "streamline.s");
			streamline.Buttons = () => Folder(context.FrameGenAvailable, "streamline");
		}
		var fsrdir = Add("fsrdir", "sec.upscaling", Kind.Buttons);
		fsrdir.More = rtx;
		if (rtx) fsrdir.Section = null;
		// (The chosen folder's files are put next to the emulator: once they are there, there is nothing left to choose.)
		fsrdir.Short = () => T(context.Fsr.Complete ? context.OffersFsr4 ? "fsrdir.own4" : "fsrdir.own" : context.Fsr.Some ? "fsrdir.part" : context.FsrAvailable ? "fsrdir.ownGen" : "fsrdir.s");
		fsrdir.Long = () => T(context.OffersFsr4 || rtx ? "fsrdir.m" : "fsrdir.mOther");
		fsrdir.Buttons = () => context.Fsr.Complete || context.Fsr.OptiScaler ? new List<RowButton> { new RowButton { Text = T("button.folderShort"), Act = "root" } } : Folder(false, "fsr");

		var render = Add("render", "sec.upscaling", Kind.List, "render", "render_dlss");
		render.Options = () => {
			var heights = AllowedHeights();
			var saved = S.Int(RenderKey);
			if (!heights.Contains(saved)) heights.Add(saved);
			return heights.Select(h => new Option(RenderLabel(h), h)).ToList();
		};
		render.Get = () => S.Int(RenderKey);
		render.Set = value => {
			S.Set(RenderKey, (int)value);
			renderWanted[RenderKey] = (int)value;
		};
		render.Default = () => {
			var heights = AllowedHeights();
			return heights.Contains(StandardHeight) ? StandardHeight : heights[0];
		};
		render.Speed = () => T("render.v");
		render.Long = () => {
			var size = RenderSize();
			return F("render.m", size.Key, size.Value);
		};

		// The upscaler's sharpening (KYTY_DLSS_SHARPNESS, KYTY_FSR_SHARPNESS): one row for the chosen upscaler, each with a
		// value of its own: DLSS none by default (the game's own TAA sharpens, DLSS does not: issue #224), FSR its 0.6
		// (issue #227).
		var levels = new[] { "0", "0.3", "0.6", "0.9" };
		var sharpen = Add("sharpen", "sec.upscaling", Kind.Choice, "dlss_sharpness", "fsr_sharpness");
		sharpen.Options = () => new List<Option> { new Option(T("off"), "0"), new Option("30%", "0.3"), new Option("60%", "0.6"), new Option("90%", "0.9") };
		sharpen.Default = () => commands.Dlss ? "0" : "0.6";
		sharpen.Get = () => {
			var value = S.Str(commands.Dlss ? "dlss_sharpness" : "fsr_sharpness");
			return levels.Contains(value) ? value : sharpen.Default();
		};
		sharpen.Set = value => S.Set(commands.Dlss ? "dlss_sharpness" : "fsr_sharpness", Equals(value, sharpen.Default()) ? "" : (string)value);
		sharpen.Blocked = () => Upscales ? null : T(rtx ? "sharpen.whyRtx" : "sharpen.why");
		sharpen.Long = () => T(rtx ? "sharpen.mRtx" : "sharpen.m");

		// (FSR's frame generation wins over DLSS's, as in Commands.PlayCommand; a saved one whose files are missing shows as
		// off, stays saved, and is back with them.)
		var framegen = Add("framegen", "sec.framegen", rtx ? Kind.List : Kind.Choice, "fsr", "framegen");
		framegen.Options = () => {
			var list = new List<Option> { new Option(T("off"), 0), new Option(T("framegen.fsr"), 1, context.FsrAvailable ? null : T("why.fsrFolder")) };
			for (int x = 2; rtx && x <= 6; x++)
				list.Add(new Option(F(x == 2 ? "framegen.dlss" : "framegen.dlss50", x), x, context.FrameGenAvailable ? null : T("why.streamline")));
			return list;
		};
		framegen.Get = () => context.FsrAvailable && S.Bool("fsr") ? 1 : context.FrameGenAvailable && S.Int("framegen") >= 2 ? Math.Min(6, S.Int("framegen")) : 0;
		framegen.Set = value => {
			S.Set("fsr", (int)value == 1);
			S.Set("framegen", (int)value >= 2 ? (int)value : 0);
		};
		framegen.Default = () => 0;
		framegen.Short = () => T(rtx ? context.FrameGenAvailable ? "framegen.sRtx" : context.FsrAvailable ? "framegen.sRtxFsr" : "framegen.sRtxNone"
			: context.FsrAvailable ? "framegen.s" : "framegen.sNone");
		framegen.Speed = () => T("framegen.v");
		// (DLSS with FSR frame generation: DLSS upscales through Streamline, AMD's runtime generates past it.)
		framegen.Long = () => T(rtx ? "framegen.mRtx" : "framegen.m") + (commands.Dlss && (int)framegen.Get() == 1 ? " " + T("framegen.pair") : "");

		var output = Add("output", null, Kind.List, "output", "render", "render_dlss");
		output.More = true;
		output.Options = () => new List<Option> { new Option(T("output.auto"), "auto"), new Option("4K (PS5)", "4k"), new Option("1440p", "1440p"),
			new Option("1080p", "1080p") };
		output.Get = () => {
			var value = S.Str("output");
			return value == "4k" || value == "1440p" || value == "1080p" ? value : "auto";
		};
		output.Set = value => {
			S.Set("output", (string)value);
			FitRender();
		};
		output.Default = () => "auto";
		output.Short = () => S.Str("output") == "1440p" && !Upscales ? T(rtx ? "output.s1440Rtx" : "output.s1440")
			: (string)output.Get() == "auto" ? F("output.sAuto", commands.HdOutput ? "1080p" : "4K") : T("output.s");
		output.Speed = () => T("output.v");
		output.Long = () => T(rtx ? "output.mRtx" : "output.m");

		if (rtx) {
			// The DLSS model (KYTY_DLSS_PRESET): the DLSS version's own choice, its transformer or its CNN model.
			var model = Add("dlssmodel", null, Kind.List, "dlss_preset");
			model.More = true;
			model.Options = () => {
				var list = new List<Option> { new Option(T("dlssmodel.auto"), ""), new Option(T("dlssmodel.k"), "K"), new Option(T("dlssmodel.m"), "M"),
					new Option(T("dlssmodel.l"), "L"), new Option(T("dlssmodel.e"), "E") };
				var saved = S.Str("dlss_preset");
				if (!list.Any(o => (string)o.Value == saved)) list.Add(new Option(F("dlssmodel.other", saved), saved));
				return list;
			};
			model.Get = () => S.Str("dlss_preset");
			model.Set = value => S.Set("dlss_preset", (string)value);
			model.Default = () => "";
			model.Speed = () => T("dlssmodel.v");
			model.Long = () => T("dlssmodel.more");
			model.Blocked = () => commands.Dlss ? null : T("dlssmodel.why");
		}
		if (pickGpu) {
			var gpu = Add("gpu", null, Kind.List, "gpu");
			gpu.More = true;
			gpu.Options = () => {
				var list = new List<Option> { new Option(T("gpu.auto"), "") };
				list.AddRange(context.Gpus.Select(card => new Option(GpuInfo.ShortName(card.Name), card.Name)));
				if (!list.Any(o => (string)o.Value == S.Str("gpu"))) list.Add(new Option(GpuInfo.ShortName(S.Str("gpu")), S.Str("gpu")));
				return list;
			};
			gpu.Get = () => S.Str("gpu");
			gpu.Set = value => S.Set("gpu", (string)value);
			gpu.Default = () => "";
		}
		foreach (var item in page.Items.Where(i => i.Kind == Kind.Choice || i.Kind == Kind.List)) item.Even = true;
	}

	// Asked before the large textures come whole on a card of 12 GB or less (not where they are already).
	string FullTextures() {
		return context.SmallCard && Details.Shown(Details.Textures.Get(S), true) != "0" ? F("textures.full", Math.Round(context.Card.Memory / 1073741824.0)) : null;
	}

	// A detail's row: its default is the preset's value, so that only what the player set apart counts as changed.
	void AddDetail(Detail detail) {
		var item = Add(detail.Id, detail.Section, Kind.Choice, new[] { "quality" }.Concat(Details.All.Select(d => d.Key)).ToArray());
		if (detail == Details.Textures) {
			item.Options = () => new List<Option> { new Option("2048", "0"), new Option("1024", "1"), new Option("512", "2") };
			item.Memory = () => T("textures.mem");
			item.Warning = value => (string)value == "0" ? FullTextures() : null;
		} else {
			item.Options = () => detail.Values.Select((v, i) => new Option(detail.Labels != null ? T(detail.Labels[i]) : detail.Unit != null ? F(detail.Unit, v) : v, v)).ToList();
		}
		item.Get = () => Details.Shown(detail.Get(S), context.SmallCard);
		item.Set = value => Details.Set(S, detail, (string)value, context.SmallCard);
		item.Default = () => Details.Shown(detail.Preset(Details.Quality(S)), context.SmallCard);
		// (Those a test showed to be faster.)
		if (Strings.Has(detail.Id + ".v")) item.Speed = () => T(detail.Id + ".v");
	}

	static List<RowButton> Folder(bool found, string act) {
		var list = new List<RowButton>();
		if (!found) list.Add(new RowButton { Text = T("button.download"), Act = act + ".download" });
		list.Add(new RowButton { Text = T(found ? "button.changeFolder" : "button.choose"), Act = act + ".choose" });
		return list;
	}

	int StandardHeight { get { return Upscales ? 1080 : 1440; } }

	// The output's lines: 1080 (the 1080p output), 1440 (1440p with an upscaler) or 2160.
	int OutputLines { get { return commands.HdOutput ? 1080 : commands.Output1440 ? 1440 : 2160; } }

	double RatioAspect() {
		switch (Ratio) {
			case "21:9": return 64.0 / 27.0;
			case "32:9": return 32.0 / 9.0;
			default: return 16.0 / 9.0;
		}
	}

	// The highest render height whose 3D at the ratio fits the game's render target memory, made for 3840x2160: no more of
	// the GPU's 64 KiB tiles (256x128, 128x128, 128x64, 64x64 pixels) than 3840x2160 (the emulator's FitsRenderTargets).
	int MaxRenderHeight() {
		var aspectValue = RatioAspect();
		var tiles = new[] { new[] { 256, 128 }, new[] { 128, 128 }, new[] { 128, 64 }, new[] { 64, 64 } };
		for (int h = 2160; h >= 720; h -= 8) {
			var w = Math.Floor(h * aspectValue / 8.0 + 0.5) * 8;
			var fits = true;
			foreach (var tile in tiles) {
				if (Math.Ceiling(w / tile[0]) * Math.Ceiling((double)h / tile[1]) > Math.Ceiling(3840.0 / tile[0]) * Math.Ceiling(2160.0 / tile[1])) fits = false;
			}
			if (fits) return h;
		}
		return 720;
	}

	// The heights the ratio allows (with an upscaler those its output takes: 1080 and up for 4K, up to 1080 for 1080p; below
	// 720 with the 1080p output only).
	List<int> AllowedHeights() {
		var most = MaxRenderHeight();
		var lines = OutputLines;
		var allowed = lines == 1440 ? Output1440Heights.Where(h => h <= most).ToList()
		              : RenderHeights.Where(h => h <= most && (!Upscales || (lines == 1080 ? h <= 1080 : h >= 1080 || h == 720))).ToList();
		if (lines == 1080) allowed.AddRange(LowRenderHeights.Where(h => Upscales || h >= 540));
		return allowed;
	}

	// After a change of the window, the ratio, the output or the upscaler: the height last chosen for this upscaler where it
	// is allowed now, a higher one as the highest allowed, another as the upscaler's default.
	void FitRender() {
		var key = RenderKey;
		var allowed = AllowedHeights();
		var wanted = renderWanted[key];
		var fit = wanted > MaxRenderHeight() ? allowed[0] : allowed.Contains(wanted) ? wanted : allowed.Contains(StandardHeight) ? StandardHeight : allowed[0];
		if (S.Int(key) != fit) S.Set(key, fit);
	}

	// After "undo" or a reset: the saved heights are the chosen ones.
	public void HeightsFromSettings() {
		foreach (var key in new[] { "render", "render_dlss" }) renderWanted[key] = S.Int(key);
	}

	string RenderLabel(int height) {
		if (Upscales) return Strings.Paren(height.ToString(CultureInfo.InvariantCulture), SuperResolutionMode(height));
		switch (height) {
			case 2160: return Strings.Paren("2160", T("render.native"));
			case 1512: return Strings.Paren("1512", "PS5 Pro");
			case 1440: return Strings.Paren("1440", "PS5");
			default: return height.ToString(CultureInfo.InvariantCulture);
		}
	}

	// The upscaler's mode a render height runs in: the emulator picks it from the height's share of the game's output
	// (frame-gen.cpp: 95% DLAA, 62% Quality, 55% Balanced, 45% Performance, less Ultra Performance). From 72% it is named
	// Ultra Quality (77% the usual share), DLSS's Quality mode with more lines.
	string SuperResolutionMode(int height) {
		var share = (double)height / OutputLines;
		// (FSR names the same modes; at the output's own size it is FSR's native anti-aliasing.)
		var native = commands.FsrUpscaler ? "fsr.native" : "dlss.dlaa";
		return T(share >= 0.95 ? native : share >= 0.72 ? "dlss.ultraquality" : share >= 0.62 ? "dlss.quality" : share >= 0.55 ? "dlss.balanced"
			: share >= 0.45 ? "dlss.performance" : "dlss.ultra");
	}

	// The 3D's size as the emulator will render it (its caps: the 1080p and 1440p outputs' 3D is at most their height; the
	// PS5 Pro path's 4K output takes 1080 at least, or 720 for its ultra performance; the 1440p output 720, or 480).
	public KeyValuePair<int, int> RenderSize() {
		var h = S.Int(RenderKey);
		var lines = OutputLines;
		if (lines < 2160 && h > lines) h = lines;
		var least = lines == 1440 ? 720 : 1080;
		if (Upscales && lines != 1080 && h < least && h != lines / 3) h = least;
		return new KeyValuePair<int, int>((int)(Math.Floor(h * RatioAspect() / 8.0 + 0.5) * 8), h);
	}

	// ------------------------------------------------------------------ Audio, Controls, Game

	void Audio() {
		Page("audio");
		// What the game is told its sound goes to (KYTY_AUDIO_OUTPUT, issue #207): it mixes for it.
		var output = Add("audiooutput", null, Kind.List, "audio_output");
		output.Options = () => new List<Option> { new Option(T("audiooutput.tv"), ""), new Option(T("audiooutput.headphones"), "headphones"),
			new Option(T("audiooutput.amplifier"), "amplifier"), new Option(T("audiooutput.soundbar"), "soundbar") };
		output.Get = () => {
			var value = S.Str("audio_output");
			return value == "headphones" || value == "amplifier" || value == "soundbar" ? value : "";
		};
		output.Set = value => S.Set("audio_output", (string)value);
		output.Default = () => "";
		// (The speaker's switch and its volume in one row: the switch off is 0, as in Commands.PlayCommand.)
		var speaker = AddSlider("speaker", null, 0, 100, 5, v => v.ToString(CultureInfo.InvariantCulture), "pad_speaker", "pad_speaker_volume");
		speaker.Get = () => S.Bool("pad_speaker") ? Clamp(S.Int("pad_speaker_volume"), 0, 100) : 0;
		speaker.Set = value => {
			S.Set("pad_speaker", (int)value != 0);
			if ((int)value != 0) S.Set("pad_speaker_volume", (int)value);
		};
		speaker.Default = () => 100;
	}

	static int Clamp(int value, int min, int max) {
		return Math.Max(min, Math.Min(max, value));
	}

	Item AddSlider(string id, string section, int min, int max, int step, Func<int, string> unit, params string[] keys) {
		var item = Add(id, section, Kind.Slider, keys);
		item.Min = min;
		item.Max = max;
		item.Step = step;
		item.Unit = unit;
		item.Get = () => Clamp(S.Int(keys[0]), min, max);
		item.Set = value => S.Set(keys[0], (int)value);
		return item;
	}

	void Controls() {
		Page("controls");
		Func<int, string> percent = v => v.ToString(CultureInfo.InvariantCulture) + "%";
		AddSlider("vibration", "sec.controller", 0, 400, 10, percent, "pad_vibration").Default = () => 200;
		AddSlider("length", "sec.controller", 5, 500, 5, v => F("length.unit", v), "pad_vibration_ms").Default = () => 60;
		AddSlider("haptics", "sec.controller", 5, 400, 5, percent, "pad_actuator").Default = () => 400;
		AddSwitch("keyboard", "sec.keyboard", "keyboard_prompts", false);
		var keys = Add("keys", "sec.keyboard", Kind.Buttons);
		keys.Buttons = () => new List<RowButton> { new RowButton { Text = T("button.edit"), Act = "keys" } };
	}

	void Game() {
		Page("game");
		var language = Add("language", null, Kind.List, "language");
		language.Options = () => Strings.ConsoleLanguages.Select((name, i) => new Option(name, i)).ToList();
		language.Get = () => Clamp(S.Int("language"), 0, Strings.ConsoleLanguages.Length - 1);
		language.Set = value => S.Set("language", (int)value);
		language.Default = () => 1;
		// The start-up skip (SkipIntro.cs, KYTY_SKIP_INTRO=2), off by default; not offered where the game gets a
		// KYTY_SKIP_INTRO anyway (the Command-line options, the launcher's environment), which wins.
		var skip = AddSwitch("skipintro", null, "skip_intro", false);
		skip.Blocked = () => commands.SkipIntroSetElsewhere == null ? null : SkipIntro.Description(commands.SkipIntroSetElsewhere);
		skip.Get = () => S.Bool("skip_intro") && commands.SkipIntroSetElsewhere == null;
		skip.Long = () => SkipIntro.Description(null);
		var cheats = AddSwitch("cheats", null, "cheats", false);
		cheats.Short = () => F("cheats.s", CheatState());
		cheats.Long = () => F("cheats.m", CheatFile());
		cheats.Buttons = () => new List<RowButton> { new RowButton { Text = T("button.pick"), Act = "cheats" } };
	}

	// ------------------------------------------------------------------ Emulation, Advanced, Launcher

	void Emulation() {
		Page("emulation", true);
		var precompile = Add("precompile", "sec.shaders", Kind.Buttons);
		precompile.Short = () => F("precompile.s", PrecompileTime);
		precompile.Buttons = () => new List<RowButton> { new RowButton { Text = T("button.compile"), Act = "precompile" } };
		if (context.EfficiencyMask != 0) AddSwitch("ecores", "sec.shaders", "ecores", false);

		// The weave (Weave.cs) and mode 4 (Mode4.cs): the emulator runs one of the two, mode 4 first, each offered only where
		// it would not stand it down.
		var translation = Add("translation", "sec.processor", Kind.Choice, "weave", "mode4");
		Func<string> weaveWhy = () => Weave.Description(commands.WeaveVerdict), mode4Why = () => Mode4.Description(commands.Mode4Verdict);
		translation.Options = () => new List<Option> { new Option(T("glance.weave"), "weave", weaveWhy()), new Option(T("glance.mode4"), "mode4", mode4Why()),
			new Option(T("off"), "off") };
		translation.Get = () => commands.Mode4On ? "mode4" : commands.WeaveOn ? "weave" : "off";
		translation.Set = value => {
			S.Set("weave", (string)value == "weave");
			S.Set("mode4", (string)value == "mode4");
		};
		translation.Default = () => weaveWhy() == null ? "weave" : "off";
		translation.Blocked = () => weaveWhy() != null && mode4Why() != null ? weaveWhy() : null;
		translation.Speed = () => T("translation.v");
		// (Why one of the two can't be chosen here, for who can't rest a mouse on it; for both, it stands under the name.)
		translation.Long = () => T("translation.m") + (translation.Blocked() != null || weaveWhy() == null && mode4Why() == null ? ""
			: weaveWhy() != null ? " " + T("glance.weave") + ": " + weaveWhy() : " " + T("glance.mode4") + ": " + mode4Why());
		translation.Memory = () => F("translation.mem", Weave.ExtraMemoryMb, Mode4.ExtraMemoryGb);
		translation.Issues = new[] { 358, 335 };

		// The core reservation (ReserveCore.cs): offered while the weave is on.
		var reserve = AddSwitch("reserve", "sec.processor", "reserve_core", false);
		reserve.Experimental = true;
		reserve.Get = () => commands.ReserveOn;
		reserve.Blocked = () => ReserveCore.Description(commands.ReserveGate);

		var safe = AddSwitch("safegpu", "sec.stability", "safegpu", false);
		safe.Speed = () => T("safegpu.v");
	}

	void Advanced() {
		Page("advanced");
		AddSwitch("redzone", null, "redzone", true);
		var resident = AddSwitch("keepresident", null, "keep_resident", false);
		Experiment(resident, 50);
		resident.Memory = () => T("keepresident.mem");
		var hints = Add("hints", null, Kind.Buttons);
		hints.Buttons = () => new List<RowButton> { new RowButton { Text = T("button.export"), Act = "hints" } };
		// Options for the game's start as on a run.cmd line (Commands.ExtraOptions): saved as typed.
		var extra = Add("extra", null, Kind.Text, "extra_args");
		extra.Get = () => S.Str("extra_args");
		extra.Set = value => S.Set("extra_args", ((string)value).Trim());
		extra.Default = () => "";
		extra.Long = () => F("extra.m", context.RtxGpu ? "-Set KYTY_DLSS_PRESET=E" : "-Set KYTY_FSR_SHARPNESS=0.3");
	}

	void Launcher() {
		Page("launcher", true);
		var language = Add("uilang", null, Kind.List, "ui_language");
		language.Options = () => new List<Option> { new Option(T("uilang.auto"), ""), new Option("English", "en"), new Option("中文（简体）", "zh"),
			new Option("Русский", "ru") };
		language.Get = () => {
			var value = S.Str("ui_language");
			return value == "en" || value == "zh" || value == "ru" ? value : "";
		};
		language.Set = value => S.Set("ui_language", (string)value);
		language.Default = () => "";
		AddSwitch("reopen", null, "reopen_launcher", false);
		var files = Add("files", null, Kind.Buttons);
		files.Buttons = () => new List<RowButton> { new RowButton { Text = T("button.logsShort"), Act = "logs" },
			new RowButton { Text = "README", Act = "readme" }, new RowButton { Text = T("button.folderShort"), Act = "root" } };
		var version = Add("version", null, Kind.Buttons);
		version.Name = () => T("version") + " " + LauncherContext.Version;
		version.Long = () => T("version.m") + " " + T("credit");
		version.Buttons = () => new List<RowButton> { new RowButton { Text = T("button.copy"), Act = "copy" } };
	}
}

}
