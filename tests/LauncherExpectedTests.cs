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
		"amd: mode resolution ratio (widebars) (aspect) hdr fps vsync lowlatency hud vrrflips presentdirect antilag / quality textures distance cardtextures sunshadows lampshadows ambientshadows particles reflections decals bloom depthoffield motionblur filmgrain upscaler fsrdir render (sharpen) framegen output / audiooutput speaker"
			+ " / vibration length haptics keyboard keys / language skipintro cheats / precompile translation (reserve) safegpu / redzone keepresident hints extra / uilang reopen files version",
		"amd,fsr4,twogpus,ecores: mode resolution ratio (widebars) (aspect) hdr fps vsync lowlatency hud vrrflips presentdirect antilag / quality textures distance cardtextures sunshadows lampshadows ambientshadows particles reflections decals bloom depthoffield motionblur filmgrain upscaler fsrdir render (sharpen) framegen output gpu / audiooutput speaker"
			+ " / vibration length haptics keyboard keys / language skipintro cheats / precompile ecores translation (reserve) safegpu / redzone keepresident hints extra / uilang reopen files version",
		"rtx,streamline: mode resolution ratio (widebars) (aspect) hdr fps vsync lowlatency hud vrrflips presentdirect / quality textures distance cardtextures sunshadows lampshadows ambientshadows particles reflections decals bloom depthoffield motionblur filmgrain upscaler streamline fsrdir render (sharpen) framegen output (dlssmodel) / audiooutput speaker"
			+ " / vibration length haptics keyboard keys / language skipintro cheats / precompile translation (reserve) safegpu / redzone keepresident hints extra / uilang reopen files version",
		"gtx,fewcores: mode resolution ratio (widebars) (aspect) hdr fps vsync lowlatency hud vrrflips presentdirect / quality textures distance cardtextures sunshadows lampshadows ambientshadows particles reflections decals bloom depthoffield motionblur filmgrain upscaler fsrdir render (sharpen) framegen output / audiooutput speaker"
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
		// (None chosen, "standard": Ultra, and High on a card of 12 GB, both as the emulator does by itself, with nothing sent.)
		"amd | | quality | high | High | quality=high | -TextureReduce 1",
		"amd | quality=low | quality | high | High | quality=high | !KYTY_GAME_CONVARS",
		"amd | quality=high | quality | ultra | Ultra | quality=standard | !-TextureReduce",
		"rtx,streamline | | quality | ultra | Ultra | quality=ultra | -TextureReduce 0",
		"rtx,streamline | quality=low | quality | ultra | Ultra | quality=ultra | !KYTY_GAME_CONVARS",
		"rtx,streamline | quality=ultra | quality | high | High | quality=standard | !-TextureReduce",
		"rtx,streamline | quality=low | quality | high | High | quality=standard | !KYTY_GAME_CONVARS",
		"amd | | quality | medium | Medium | quality=medium | -TextureReduce 1",
		"amd | | quality | medium | Medium | quality=medium | KYTY_GAME_CONVARS=sunShadowMaxDistance=125;particleResolution=1",
		"amd | | quality | low | Low | quality=low | -TextureReduce 2",
		"amd | | quality | low | Low | quality=low | KYTY_GAME_CONVARS=r_forceViewportHeightForPixelSizeCalc=720;sunShadowMaxDistance=60;r_enableSpotShadows=false;r_enableAmbientShadowing=false;particleResolution=1;r_projectedDecalEnable=false",
		"amd | | quality | lowest | Lowest | quality=lowest | -TextureReduce 2",
		"amd | | quality | lowest | Lowest | quality=lowest | KYTY_GAME_CONVARS=r_forceViewportHeightForPixelSizeCalc=480;sunShadowMaxDistance=60;r_enableSpotShadows=false;r_enableAmbientShadowing=false;particleResolution=1;r_projectedDecalEnable=false",
		"amd | quality=lowest | quality | ultra | Ultra | quality=standard | !KYTY_GAME_CONVARS",
		"amd | quality=lowest | quality | ultra | Ultra | quality=standard | !-TextureReduce",
		// (A preset chosen again takes back what was set apart; what the preset has anyway is not saved.)
		"amd | detail_reflections=off;detail_sunshadows=60 | quality | medium | Medium | quality=medium;detail_reflections=;detail_sunshadows= | KYTY_GAME_CONVARS=sunShadowMaxDistance=125;particleResolution=1",
		"amd | detail_reflections=off | reflections | on | On | detail_reflections=;quality=standard | !KYTY_GAME_CONVARS",
		"amd | quality=medium;detail_sunshadows=60 | sunshadows | 125 | 125 m | detail_sunshadows=;quality=medium | KYTY_GAME_CONVARS=sunShadowMaxDistance=125;particleResolution=1",
		// (A detail that makes it another preset is that preset.)
		"amd | | textures | 1 | 1024 | detail_textures=;quality=high | -TextureReduce 1",
		"amd | quality=high | textures | 0 | 2048 | detail_textures=;quality=standard | !-TextureReduce",
		"amd | quality=low | distance | 480 | 480 | detail_distance=;quality=lowest | KYTY_GAME_CONVARS=r_forceViewportHeightForPixelSizeCalc=480;sunShadowMaxDistance=60;r_enableSpotShadows=false;r_enableAmbientShadowing=false;particleResolution=1;r_projectedDecalEnable=false",
		"amd | quality=medium;detail_sunshadows=250 | particles | on | High | detail_particles=;detail_sunshadows=;quality=high | !KYTY_GAME_CONVARS",
		"amd | | textures | 2 | 512 | detail_textures=2 | -TextureReduce 2",
		"amd | detail_textures=2 | textures | 0 | 2048 | detail_textures=;quality=standard | !-TextureReduce",
		"amd | quality=lowest | textures | 0 | 2048 | detail_textures=0;quality=lowest | -TextureReduce 0",
		// (A card of 12 GB: 1024 without a choice, and nothing is sent for it.)
		"rtx,streamline | | textures | 0 | 2048 | detail_textures=;quality=ultra | -TextureReduce 0",
		"rtx,streamline | detail_textures=0 | textures | 1 | 1024 | detail_textures=;quality=standard | !-TextureReduce",
		"rtx,streamline | quality=ultra | textures | 1 | 1024 | detail_textures=;quality=standard | !-TextureReduce",
		"amd | | distance | 720 | 720 | detail_distance=720 | KYTY_GAME_CONVARS=r_forceViewportHeightForPixelSizeCalc=720",
		"amd | | distance | 480 | 480 | detail_distance=480 | KYTY_GAME_CONVARS=r_forceViewportHeightForPixelSizeCalc=480",
		"amd | | sunshadows | 125 | 125 m | detail_sunshadows=125 | KYTY_GAME_CONVARS=sunShadowMaxDistance=125",
		"amd | | sunshadows | 60 | 60 m | detail_sunshadows=60 | KYTY_GAME_CONVARS=sunShadowMaxDistance=60",
		"amd | | lampshadows | off | Off | detail_lampshadows=off | KYTY_GAME_CONVARS=r_enableSpotShadows=false",
		"amd | | ambientshadows | off | Off | detail_ambientshadows=off | KYTY_GAME_CONVARS=r_enableAmbientShadowing=false",
		"amd | | particles | off | Low | detail_particles=off | KYTY_GAME_CONVARS=particleResolution=1",
		"amd | detail_particles=off | particles | on | High | detail_particles= | !KYTY_GAME_CONVARS",
		"amd | | reflections | off | Off | detail_reflections=off | KYTY_GAME_CONVARS=r_ssrMethod=0",
		"amd | | decals | off | Off | detail_decals=off | KYTY_GAME_CONVARS=r_projectedDecalEnable=false",
		"amd | | bloom | off | Off | detail_bloom=off | KYTY_GAME_CONVARS=r_bloomEnable=false",
		"amd | | depthoffield | off | Off | detail_depthoffield=off | KYTY_GAME_CONVARS=r_dofEnable=false",
		"amd | | motionblur | off | Off | detail_motionblur=off | KYTY_GAME_CONVARS=r_motionBlurEnable=false",
		"amd | | filmgrain | off | Off | detail_filmgrain=off | KYTY_GAME_CONVARS=filmGrain_enable=false",
		// (The lowest preset with its lamp shadows back, and Medium with its particles.)
		"amd | quality=medium | particles | on | High | detail_particles=on;quality=medium | KYTY_GAME_CONVARS=sunShadowMaxDistance=125",
		"amd | quality=lowest | lampshadows | on | On | detail_lampshadows=on | KYTY_GAME_CONVARS=r_forceViewportHeightForPixelSizeCalc=480;sunShadowMaxDistance=60;r_enableAmbientShadowing=false;particleResolution=1;r_projectedDecalEnable=false",
		// (No anti-aliasing beside a detail: -Set takes the place of what -Antialiasing off names, so both are named.)
		"amd | upscaler=off | reflections | off | Off | detail_reflections=off | KYTY_GAME_CONVARS=r_ssrMethod=0;r_aaMethod=0;r_aaEnableTemporalProjectMatrixJitter=false",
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
		"amd | upscaler=fsr | sharpen | 0.3 | 30% | fsr_sharpness=0.3 | KYTY_FSR_SHARPNESS=0.3",
		"amd | upscaler=fsr | sharpen | 0.9 | 90% | fsr_sharpness=0.9;dlss_sharpness= | KYTY_FSR_SHARPNESS=0.9",
		"amd | upscaler=fsr;fsr_sharpness=0.9 | sharpen | 0.6 | 60% | fsr_sharpness= | !KYTY_FSR_SHARPNESS",
		"rtx,streamline | upscaler=dlss | sharpen | 0.3 | 30% | dlss_sharpness=0.3;fsr_sharpness= | KYTY_DLSS_SHARPNESS=0.3",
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

		// The details: a player's own KYTY_GAME_CONVARS in the extra options takes their place, as it does the preset's; a value
		// no launcher wrote counts as none; and another game gets the textures but none of Demon's Souls' settings.
		var mine2 = new Commands(PcWith("amd", "detail_reflections=off;extra_args=-Set KYTY_GAME_CONVARS=r_fps=1")).PlayCommand(null, true);
		Check(mine2.Contains("KYTY_GAME_CONVARS=r_fps=1") && !mine2.Contains("r_ssrMethod"), "the extra options' settings lost: " + mine2);
		var odd = PcWith("amd", "detail_reflections=maybe;detail_sunshadows=500;detail_textures=-1");
		Check(!Details.Custom(odd.Settings) && new Commands(odd).PlayCommand(null, true) == new Commands(Pc("amd")).PlayCommand(null, true), "a value no launcher wrote is sent");
		var apart = new Commands(PcWith("amd", "detail_reflections=off;detail_textures=2"));
		foreach (var title in new[] { "PPSA01340", "PPSA01341", "PPSA01342", "PPSA99999" })
			Check(apart.PlayCommand(new GameInfo { TitleId = title }, true).Contains("r_ssrMethod") == (title != "PPSA99999") && apart.PlayCommand(new GameInfo { TitleId = title }, true).Contains(" -TextureReduce 2"), "the details of " + title);
		Check(Sends(PcWith("amd", "quality=lowest;detail_lampshadows=on"), "-TextureReduce 2"), "Lowest with its lamp shadows back loses its textures");
		// All that each preset gives the game and nothing else, by hand; one no launcher wrote is none chosen; and none names
		// run-windows.ps1's presets, which in a player's folder may be an older script's (it knows no "medium" and would not start).
		foreach (var line in new[] { "standard||auto", "ultra||0", "high||1", "medium|sunShadowMaxDistance=125;particleResolution=1|1", "low|r_forceViewportHeightForPixelSizeCalc=720;sunShadowMaxDistance=60;r_enableSpotShadows=false;r_enableAmbientShadowing=false;particleResolution=1;r_projectedDecalEnable=false|2",
			"lowest|r_forceViewportHeightForPixelSizeCalc=480;sunShadowMaxDistance=60;r_enableSpotShadows=false;r_enableAmbientShadowing=false;particleResolution=1;r_projectedDecalEnable=false|2", "LOW|r_forceViewportHeightForPixelSizeCalc=720;sunShadowMaxDistance=60;r_enableSpotShadows=false;r_enableAmbientShadowing=false;particleResolution=1;r_projectedDecalEnable=false|2", "extreme||auto" }) {
			var parts = line.Split('|');
			var preset = PcWith("amd", "quality=" + parts[0]);
			var sent = new Commands(preset).PlayCommand(null, true);
			Check(string.Join(";", Details.Variables(preset.Settings)) == parts[1] && Details.Textures.Get(preset.Settings) == parts[2] && !Details.Custom(preset.Settings), "what the preset " + parts[0] + " gives: " + string.Join(";", Details.Variables(preset.Settings)));
			Check(!sent.Contains("-Quality") && sent.Contains("KYTY_GAME_CONVARS") == (parts[1].Length != 0) && (parts[2] != "auto" || sent == new Commands(Pc("amd")).PlayCommand(null, true)), "the preset " + parts[0] + " sends " + sent);
			Check(!new Commands(preset).PlayCommand(new GameInfo { TitleId = "PPSA99999" }, true).Contains("KYTY_GAME_CONVARS"), "another game gets the preset " + parts[0]);
		}
		// Which are called faster: those a test in the game showed to be.
		var page = new Catalog(Pc("amd"), new Commands(Pc("amd")));
		var faster = string.Join(" ", Details.All.Where(d => page.Find(d.Id).Speed != null && page.Find(d.Id).Speed().Length > 3).Select(d => d.Id));
		Check(faster == "distance sunshadows lampshadows ambientshadows particles reflections decals", "called faster: " + faster);
		// "Custom" shows that a detail is apart and can't be chosen itself.
		foreach (var apartNow in new[] { false, true }) {
			var one = PcWith("amd", apartNow ? "quality=low;detail_reflections=off" : "quality=low");
			var preset = new Catalog(one, new Commands(one)).Find("quality");
			var custom = preset.Options().Single(o => (string)o.Value == "custom");
			Check(string.Join("|", preset.Options().Select(o => o.Label)) == "Ultra|High|Medium|Low|Lowest|Custom" && (string)preset.Get() == (apartNow ? "custom" : "low") && custom.Blocked == null == apartNow, "Custom with a detail " + (apartNow ? "apart" : "as the preset has it"));
			preset.Set("custom");
			Check(one.Settings.Str("quality") == "low" && one.Settings.Str("detail_reflections") == (apartNow ? "off" : ""), "choosing Custom changes something");
		}
		// None chosen: Ultra, and High on a card of 12 GB or less (gtx has 11, rtx 12), with nothing sent for it; and choosing the
		// one shown changes nothing.
		foreach (var line in new[] { "amd ultra", "amd,fsr4,twogpus ultra", "rtx high", "rtx,streamline high", "gtx high" }) {
			var one = Pc(line.Split(' ')[0]);
			var before = new Commands(one).PlayCommand(null, true);
			var preset = new Catalog(one, new Commands(one)).Find("quality");
			Check((string)preset.Get() == line.Split(' ')[1] && !preset.Changed && !before.Contains("-TextureReduce") && !before.Contains("KYTY_GAME_CONVARS"), "with nothing chosen " + line + " shows " + preset.Get() + ": " + before);
			preset.Set(preset.Get());
			Check(one.Settings.Str("quality") == "standard" && new Commands(one).PlayCommand(null, true) == before, "the preset shown, chosen on " + line);
		}
		// None goes above the game's own picture.
		foreach (var detail in Details.All.Where(d => d.Values.All(v => Regex.IsMatch(v, "^[0-9]+$"))))
			Check(detail.Values.Select(int.Parse).Max() == int.Parse(detail.Values[0]) && detail.Variable(detail.Values[0]) == null, detail.Id + " goes above the game's own");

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
				&& numbers.Contains(" -TextureReduce 2 -Set KYTY_GAME_CONVARS=r_forceViewportHeightForPixelSizeCalc=480;sunShadowMaxDistance=60;"), culture + ": " + numbers);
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
