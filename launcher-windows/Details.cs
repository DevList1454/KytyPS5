// SPDX-License-Identifier: GPL-2.0-or-later
using System;
using System.Collections.Generic;
using System.Linq;

namespace KytyLauncher {

// One detail of Demon's Souls' picture: the values it can take, the game's own first, what each graphics preset gives it, and
// the game's settings a value needs (KYTY_GAME_CONVARS; none at the game's own). None goes above the game's own picture.
sealed class Detail {
	public string Id, Section; // the setting on the Graphics page, and the heading it stands under
	public string Key;         // its key in launcher-settings.json, "" as the preset has it
	public string[] Values;
	public string Ultra, High, Medium, Low, Lowest; // what the presets give it (null, and the one not chosen: the first value)
	public string[] Labels;    // what the values are called; null: their numbers, in Unit
	public string Unit;
	public Func<string, string> Variable = value => null;

	public string Preset(string quality) {
		return (quality == "lowest" ? Lowest : quality == "low" ? Low : quality == "medium" ? Medium : quality == "high" ? High : quality == "ultra" ? Ultra : null) ?? Values[0];
	}
	public string Get(Settings settings) {
		var own = settings.Str(Key);
		return Values.Contains(own) ? own : Preset(Details.Quality(settings));
	}
	public bool Own(Settings settings) {
		return Get(settings) != Preset(Details.Quality(settings));
	}
}

// The details under the graphics presets, Ultra (all as the game has it), High, Medium, Low and Lowest. "standard" in the
// file is the one not chosen, as earlier launchers wrote it (a preset they don't know they show as their Standard): the
// textures are left to the emulator, which halves the large ones on a card of 12 GB or less, so there it is High and
// elsewhere Ultra. Play names what differs from the game's own one by one, not as run-windows.ps1 -Quality, whose "low" and
// "lowest" are the earlier launchers': the script in a player's folder may be older. (small: LauncherContext.SmallCard.)
static class Details {
	public const string On = "on", Off = "off";

	static Detail Level(string section, string id, string variable, string[] values, string medium, string low, string lowest, string unit = null) {
		return new Detail { Id = id, Section = section, Key = "detail_" + id, Values = values, Unit = unit,
			Medium = medium, Low = low, Lowest = lowest, Variable = value => value == values[0] ? null : variable + "=" + value };
	}
	// (low: Low and Lowest.)
	static Detail Switch(string section, string id, string variable, string off, string medium, string low, string on = "on", string none = "off") {
		return new Detail { Id = id, Section = section, Key = "detail_" + id, Values = new[] { On, Off }, Labels = new[] { on, none },
			Medium = medium, Low = low, Lowest = low, Variable = value => value == On ? null : variable + "=" + off };
	}

	// KYTY_TEXTURE_REDUCE: how many of a large texture's largest levels are left out ("auto": the emulator's own choice, one on
	// a card of 12 GB or less, else none; the page shows which it is: Shown).
	public static readonly Detail Textures = new Detail { Id = "textures", Section = "sec.models", Key = "detail_textures", Values = new[] { "auto", "0", "1", "2" }, Ultra = "0", High = "1", Medium = "1", Low = "2", Lowest = "2" };
	public static readonly Detail[] All = {
		Textures,
		Level("sec.models", "distance", "r_forceViewportHeightForPixelSizeCalc", new[] { "1080", "720", "480" }, "1080", "720", "480"),
		Level("sec.shadows", "sunshadows", "sunShadowMaxDistance", new[] { "250", "125", "60" }, "125", "60", "60", "unit.metres"),
		Switch("sec.shadows", "lampshadows", "r_enableSpotShadows", "false", On, Off),
		Switch("sec.shadows", "ambientshadows", "r_enableAmbientShadowing", "false", On, Off),
		// (Particles: the game's Low; its own is Dynamic, High or Low by what there is to draw.)
		Switch("sec.effects", "particles", "particleResolution", "1", Off, Off, "level.high", "level.low"),
		// (Those On in every preset are the player's alone.)
		Switch("sec.effects", "reflections", "r_ssrMethod", "0", On, On),
		Switch("sec.effects", "decals", "r_projectedDecalEnable", "false", On, Off),
		Switch("sec.camera", "bloom", "r_bloomEnable", "false", On, On),
		Switch("sec.camera", "depthoffield", "r_dofEnable", "false", On, On),
		// (On: as much as the game's own options and its scenes ask for.)
		Switch("sec.camera", "motionblur", "r_motionBlurEnable", "false", On, On),
		Switch("sec.camera", "filmgrain", "filmGrain_enable", "false", On, On),
	};

	public static readonly string[] Presets = { "ultra", "high", "medium", "low", "lowest" };
	const string Automatic = "standard";

	// The preset as saved, "standard" for anything else.
	public static string Quality(Settings settings) {
		var value = settings.Str("quality").ToLowerInvariant();
		return Presets.Contains(value) ? value : Automatic;
	}
	// Whether a detail is set apart from the preset (the page's "Custom").
	public static bool Custom(Settings settings) {
		return All.Any(detail => detail.Own(settings));
	}
	// The preset while none is chosen, and the one the page shows.
	public static string Default(bool small) {
		return small ? "high" : "ultra";
	}
	public static string Shown(Settings settings, bool small) {
		var quality = Quality(settings);
		return Custom(settings) ? "custom" : quality == Automatic ? Default(small) : quality;
	}
	// The preset chosen: every detail as it has them.
	public static void Choose(Settings settings, string preset, bool small) {
		settings.Set("quality", preset == Default(small) ? Automatic : preset);
		foreach (var detail in All) settings.Set(detail.Key, "");
	}
	// A detail's value as the page shows it: the emulator's own choice of textures as what it is on this card.
	public static string Shown(string value, bool small) {
		return value == "auto" ? small ? "1" : "0" : value;
	}
	// A detail chosen. (A value the preset has anyway is not kept: the detail follows the preset again. Where all are then as
	// another preset has them, it is that preset: Ultra with its textures at 1024 is High.)
	public static void Set(Settings settings, Detail chosen, string value, bool small) {
		settings.Set(chosen.Key, value == Shown(chosen.Preset(Quality(settings)), small) ? "" : value);
		var same = Presets.FirstOrDefault(preset => All.All(detail => Shown(detail.Get(settings), small) == Shown(detail.Preset(preset), small)));
		if (same != null) Choose(settings, same, small);
	}
	// The game's settings for what is chosen, as KYTY_GAME_CONVARS takes them.
	public static List<string> Variables(Settings settings) {
		return All.Select(detail => detail.Variable(detail.Get(settings))).Where(variable => variable != null).ToList();
	}
}
}
