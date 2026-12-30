#include "strings.h"

#include <cstdlib>
#include <cstring>
#include <string_view>
#include <unordered_map>

namespace Strings {

Language Current = Language::English;

namespace {

using Table = std::unordered_map<std::string_view, const char*>;

const Table& English() {
	static const Table table {
	    {"output.1440", "1440p (DLSS / FSR 3)"},
	    {"output.1440NoUpscaler",
	     "1440p needs DLSS or FSR 3 as the upscaler; with the game's TAA the output stays 4K."},
	    {"render.capped1440", "Demon's Souls' 3D at {0}x{1} (1440 at most with the 1440p output)."},
	    {"render.raised1440", "Demon's Souls' 3D at {0}x{1} (with the 1440p output 720 at least, "
	                          "or 480 for its Ultra Performance)."},
	    {"summary.1440", "1440p output"},
	    {"button.desktop", "Add to the applications menu"},
	    {"desktop.done", "KytyPS5 is in the applications menu now ({0})."},
	    {"desktop.failed", "The menu entry could not be written: {0}"},
	    {"app.subtitle", "PS5 emulator for Linux"},
	    {"nav.play", "Play"},
	    {"nav.display", "Display"},
	    {"nav.graphics", "Graphics"},
	    {"nav.game", "Game"},
	    {"nav.shaders", "Shaders"},
	    {"nav.advanced", "Advanced"},
	    {"nav.experimental", "Experimental"},
	    {"nav.hint",
	     "In the game: F8 switches the performance overlay."},

	    {"play.choose", "Choose your game"},
	    {"play.checks", "Checks"},
	    {"play.gamebox", "Game"},
	    {"play.summary", "Current settings"},
	    {"button.folder", "Folder…"},
	    {"button.zar", ".zar…"},
	    {"button.play", "PLAY"},
	    {"button.precompile", "Precompile shaders"},
	    {"button.hints", "Export shader hints"},
	    {"button.logs", "Logs folder"},
	    {"button.readme", "README"},
	    {"button.root", "Emulator folder"},
	    {"button.cheats", "Choose…"},
	    {"button.getdlss", "Download and build DLSS…"},
	    {"button.getfsr4", "Download and build FSR 4…"},
	    {"game.none", "No game chosen: choose the folder with eboot.bin and sce_sys (the game "
	                  "dump), or a .zar archive of it."},
	    {"game.bad", "Not a game: no sce_sys/param.json there (a .zar needs kyty_shader_precompile "
	                 "next to the launcher)."},
	    {"game.loading", "Reading the game…"},
	    {"game.ok", "{0} · {1} · version {2}"},
	    {"gpu.ok", "{0} · {1} GB video memory"},
	    {"gpu.okNoMemory", "{0}"},
	    {"gpu.none", "No Vulkan graphics card found (is its Vulkan driver installed?)"},
	    {"ram.ok", "{0} GB of RAM"},
	    {"ram.low", "{0} GB of RAM: close other programs while playing (the emulator takes about "
	                "14 GB while a save loads)"},
	    {"shaders.checking", "Precompiled shaders: checking…"},
	    {"shaders.current", "Shaders precompiled for this graphics card"},
	    {"shaders.outdated", "Shaders: precompile again (only what is new is compiled)"},
	    {"shaders.outdatedAll", "Shaders: precompile again (this time all of them, once: a newer translation; the current ones work until then)"},
	    {"shaders.none",
	     "Shaders not precompiled yet: the game stutters the first time each effect appears"},
	    {"shaders.unknown", "Precompiled shaders: not known (start the game once)"},
	    {"dlss.ok", "DLSS ready (libkyty_dlss.so found)"},
	    {"dlss.noRtx", "DLSS needs an NVIDIA RTX graphics card"},
	    {"dlss.noLibrary", "DLSS: download and build its runtime once (Graphics page)"},
	    {"fsr.ok", "AMD FSR 3 ready (built in)"},
	    {"emulator.missing",
	     "No kyty_emulator next to the launcher (build it with ./build-linux.sh)"},

	    {"summary.window", "{0} window"},
	    {"summary.fullscreen", "{0} fullscreen"},
	    {"summary.render", "3D {0}p"},
	    {"summary.taa", "game's TAA"},
	    {"summary.noAa", "no anti-aliasing"},
	    {"summary.dlss", "DLSS"},
	    {"summary.fsr3", "FSR 3"},
	    {"summary.fsr", "FSR 3 frame generation"},
	    {"summary.hd", "1080p output"},
	    {"summary.hdr", "HDR"},
	    {"summary.vsync", "VSync"},
	    {"summary.fps120", "up to 120 fps"},
	    {"summary.options", "Options"},
	    {"summary.presentDirect", "direct presentation"},
	    {"summary.vrrFlips", "VRR flips"},
	    {"summary.wideBars", "16:9 movies and menus"},
	    {"summary.antilag", "Anti-Lag"},
	    {"summary.fps30", "30 fps lock"},
	    {"summary.mode4", "mode 4"},
	    {"summary.weaveOff", "weave off"},
	    {"summary.skipIntro", "start-up movies skipped"},
	    {"summary.cardTextures", "textures on the card"},
	    {"summary.extra", "extra options"},
	    {"summary.mangohud", "MangoHud"},
	    {"summary.gamemode", "GameMode"},

	    {"display.title", "Display"},
	    {"display.window", "Window"},
	    {"display.rate", "Frame rate"},
	    {"resolution", "Resolution"},
	    {"resolution.desc", "The window's size; in fullscreen the screen mode."},
	    {"ratio", "Aspect ratio"},
	    {"ratio.desc", "21:9 and 32:9 show more to the sides; the HUD keeps its shape."},
	    {"ratio.169", "16:9 (PS5)"},
	    {"widebars", "Movies and menus at 16:9 (black bars)"},
	    {"widebars.desc", "With 21:9 or 32:9: the intro, the movies, the title screen, the loading screens and "
	                      "the menus at 16:9 with black bars at the sides, not stretched (off: stretched to the "
	                      "width)."},
	    {"fullscreen", "Fullscreen"},
	    {"aspect", "Keep the aspect ratio (black bars)"},
	    {"aspect.desc", "In fullscreen on a screen of another shape."},
	    {"hdr", "HDR"},
	    {"hdr.desc", "Needs HDR turned on in the desktop's display settings (for example KDE "
	                 "Plasma 6, GNOME 48 or newer, or "
	                 "gamescope) and a Vulkan driver that offers it; SDR otherwise."},
	    {"fps120", "Up to 120 fps"},
	    {"fps120.desc", "The game's own frames above 60; movies stay at 60."},
	    {"vsync", "VSync"},
	    {"vsync.desc", "Frames wait for the display's refresh (Vulkan FIFO); VRR displays keep "
	                   "adapting. Off: mailbox, which "
	                   "doesn't tear either but renders past the refresh rate."},
	    {"lowlatency", "Low latency"},
	    {"lowlatency.desc", "One finished frame waits for the screen instead of about two: at 60 "
	                        "Hz about 15-23 ms from the "
	                        "game's frame to the screen instead of about 30. A late frame is then "
	                        "no longer covered, so the "
	                        "pacing is a little less even."},

	    {"graphics.title", "Graphics"},
	    {"graphics.resolution", "Resolution and upscaling"},
	    {"graphics.preset", "Preset"},
	    {"graphics.models", "Textures and models"},
	    {"graphics.shadows", "Shadows"},
	    {"graphics.effects", "Effects"},
	    {"graphics.camera", "Camera"},
	    {"level.high", "High"},
	    {"level.low", "Low"},
	    {"unit.metres", "{0} m"},
	    {"detail.on", "On"},
	    {"detail.off", "Off"},
	    {"graphics.fg", "Frame generation"},
	    {"render", "3D render height"},
	    {"render.desc",
	     "Demon's Souls' 3D at {0}x{1}; higher is sharper and needs more of the graphics card."},
	    {"render.capped", "Demon's Souls' 3D at {0}x{1} (1080 at most with the 1080p output)."},
	    {"render.raised",
	     "Demon's Souls' 3D at {0}x{1} (with DLSS's 4K output 1080 at least, or 720 for its Ultra "
	     "Performance)."},
	    {"render.native", "native 4K"},
	    {"render.pro", "PS5 Pro"},
	    {"render.ps5", "PS5"},
	    {"upscaler", "Upscaler"},
	    {"upscaler.game", "Game (PS5)"},
	    {"upscaler.dlss", "DLSS (PS5 Pro path)"},
	    {"upscaler.fsr", "FSR 3 (PS5 Pro path)"},
	    {"upscaler.fsrNote", "AMD FSR 3 in place of Sony's PS5 Pro upscaler, on any graphics card "
	                         "(built in, nothing to "
	                         "download): sharper than the game's stretch. Each render height shows "
	                         "the mode it runs in with "
	                         "the chosen game output."},
	    {"upscaler.fsr4", "FSR 4 (PS5 Pro path, AMD Radeon)"},
	    {"upscaler.fsr4Note", "AMD FSR 4 (4.1.2) in place of Sony's PS5 Pro upscaler, from AMD's own DLLs run natively "
	                          "(ffx-vk-linux): the RX 6000 series and newer. If it cannot start, the emulator says why "
	                          "in its log and uses FSR 3."},
	    {"upscaler.fsr4Missing", "FSR 4 needs libffx_vk_linux.so and AMD's amd_fidelityfx_loader_vk.dll and "
	                             "amd_fidelityfx_upscaler_vk.dll (FSR SDK 2.4) in the emulator's fsr4 folder: "
	                             "get-fsr4-linux.sh (FSR 4 runtime, below) builds the one and downloads the others. "
	                             "Until then FSR 3 runs."},
	    {"upscaler.fsr4NoAmd", "FSR 4 is for AMD Radeon graphics cards; FSR 3 runs here."},
	    {"summary.fsr4", "FSR 4"},
	    {"summary.fsr4lite", "FSR 4 Lite"},
	    {"upscaler.fsr4Model", "FSR 4 model"},
	    {"upscaler.fsr4ModelStandard", "Standard"},
	    {"upscaler.fsr4ModelLite", "Lite"},
	    {"upscaler.fsr4ModelNote", "Lite is AMD's smaller FSR 4 model, the one AMD gives integrated GPUs: faster, with "
	                               "a picture of its own. Standard, the graphics card's own model, is the default."},
	    {"fsr.native", "Native AA"},
	    {"upscaler.off", "Off (no anti-aliasing)"},
	    {"upscaler.offNote", "Demon's Souls without its own anti-aliasing (TAA) and the camera "
	                         "jitter that comes with it: a sharper, steadier picture, with jagged "
	                         "edges and shimmer on fine detail. The 3D at the render height below, "
	                         "stretched to the output as the game does."},
	    {"upscaler.ok", "DLSS in place of Sony's PS5 Pro upscaler: sharper than the game's "
	                    "stretch. Each render height "
	                    "shows the DLSS mode it runs in with the chosen game output."},
	    {"upscaler.noRtx",
	     "DLSS needs an NVIDIA RTX graphics card: here the game's own TAA makes the picture."},
	    {"upscaler.noLibrary",
	     "DLSS needs its runtime: Download and build DLSS under Frame generation (once)."},
	    {"output", "Game output"},
	    {"output.auto", "Automatic"},
	    {"output.4k", "4K (PS5)"},
	    {"output.1080", "1080p"},
	    {"output.autoNow", "Automatic: 1080p for a 16:9 game window (in full screen, the screen) "
	                       "at most 1080 lines high, "
	                       "4K otherwise. Here: {0}."},
	    {"output.desc", "1080p: the game's HD layout, its effects and HUD at 1920x1080; less work "
	                    "for the graphics card. With DLSS, DLSS makes the 1080p picture from the "
	                    "3D (for 1080p screens). 1440p: DLSS or FSR 3 makes a 2560x1440 picture "
	                    "(for 1440p screens), the HUD in its HD layout scaled to it."},
	    {"dlssmodel", "DLSS model"},
	    {"dlssmodel.auto", "Automatic"},
	    {"dlssmodel.k", "Transformer (preset K)"},
	    {"dlssmodel.e", "CNN (preset E)"},
	    {"dlssmodel.m", "Transformer 2 (preset M, DLSS 4.5)"},
	    {"dlssmodel.l", "Transformer 2, sharpest (preset L, DLSS 4.5)"},
	    {"dlssmodel.desc", "With DLSS: Automatic leaves the model to the DLSS version. Transformer "
	                       "is the newer, sharper "
	                       "model; CNN the older one, lighter on RTX 20 and 30 cards, where the "
	                       "transformer model costs more. M and L are DLSS 4.5's second transformer "
	                       "models (L sharper, M faster), with a DLSS 4.5 runtime."},
	    {"sharpen", "Sharpening"},
	    {"sharpen.off", "Off"},
	    {"sharpen.desc", "With DLSS or FSR 3: sharpens the upscaler's picture (RCAS). DLSS is Off by "
	                     "default: the game's own TAA sharpens its image, DLSS doesn't, so fine detail "
	                     "looks softer. FSR 3 is at 60% by default, its own sharpening. Each upscaler "
	                     "keeps its own setting. Higher levels can show halos on edges."},
	    {"dlss.dlaa", "DLAA"},
	    {"dlss.ultraquality", "Ultra Quality"},
	    {"dlss.quality", "Quality"},
	    {"dlss.balanced", "Balanced"},
	    {"dlss.performance", "Performance"},
	    {"dlss.ultra", "Ultra Performance"},
	    {"quality", "Graphics preset"},
	    {"quality.ultra", "Ultra"},
	    {"quality.high", "High"},
	    {"quality.medium", "Medium"},
	    {"quality.low", "Low"},
	    {"quality.lowest", "Lowest"},
	    {"quality.desc", "Every setting below at once. Ultra: all as the game has it. High: the same, with textures at 1024; the default with 12 GB of video memory or less. Medium: also sun shadows to 125 m, low particles. Low: textures at 512, sun shadows to 60 m, distant detail at 720, no lamp or ambient shadows, no decals (blood, scorch marks). Lowest: as Low, with distant detail at 480. Medium and each step below it are faster, whether the processor or the graphics card is the limit. Custom: what you set below."},
	    {"quality.custom", "Custom"},
	    {"textures", "Texture resolution"},
	    {"textures.desc", "The size of the game’s large textures, per side. Most are 2048 at full size; the few larger ones shrink by the same share. Lower looks softer up close. At the Inner Ward, 512 took about 4.7 GB less on the card and 1.9 GB less RAM than 2048 (on Windows). With 12 GB of video memory or less 1024 is the default; 2048 can be slow there."},
	    {"textures.full", "2048 textures may stutter on this card\n\nThey can fill all {0} GB of its memory. 1024 was picked because it leaves room and looks very similar."},
	    {"warning.accept", "Use 2048 anyway"},
	    {"sunshadows", "Sun shadow distance"},
	    {"sunshadows.desc", "How far away the sun still casts shadows; 250 m is the game’s own. Shorter is faster."},
	    {"lampshadows", "Torch and lamp shadows"},
	    {"lampshadows.desc", "Shadows cast by lights other than the sun. Off is faster; these lights then shine through walls and objects, so some places look brighter."},
	    {"ambientshadows", "Ambient shadows"},
	    {"ambientshadows.desc", "Soft shadows of characters and objects away from direct light. Off is faster."},
	    {"distance", "Distant detail"},
	    {"distance.desc", "The picture height the game picks its models for; 1080 is the game’s own. Lower is faster, but simpler models come nearer: steps and lanterns lose parts, and you may see models change as you walk."},
	    {"decals", "Decals"},
	    {"decals.desc", "Blood, scorch marks and dirt laid onto surfaces. Off is faster."},
	    {"particles", "Particles"},
	    {"particles.desc", "How finely fire, smoke and dust are drawn. High: the game lowers them by itself in busy scenes. Low: always low, and faster."},
	    {"reflections", "Screen reflections"},
	    {"reflections.desc", "What is on the screen, mirrored in wet or polished surfaces. Off is a little faster; the game's simpler reflections stay."},
	    {"bloom", "Bloom"},
	    {"bloom.desc", "The glow around fire and bright light. A matter of taste: no clear difference in speed."},
	    {"depthoffield", "Depth of field"},
	    {"depthoffield.desc", "Blur on things very near or far away. A matter of taste: no clear difference in speed."},
	    {"motionblur", "Motion blur"},
	    {"motionblur.desc", "Blur while the view or a character moves fast. Off: none at all. On: as the game's own options have it."},
	    {"filmgrain", "Film grain"},
	    {"filmgrain.desc", "Fine noise over the picture, as on film. Off: none at all. On: as the game's own options and scenes have it, which can be none. No difference in speed."},
	    {"framegen", "DLSS frame generation"},
	    {"framegen.off", "Off"},
	    {"framegen.ok", "NVIDIA RTX 40 or newer (3x and up: RTX 50). Shown frames = the game's "
	                    "frames x the multiplier; "
	                    "with VSync they are capped at the display's refresh (a 60 Hz display at "
	                    "2x runs the game at 30 "
	                    "fps)."},
	    {"framegen.noRtx", "Needs an NVIDIA RTX 40 or newer graphics card."},
	    {"framegen.noLibrary", "Needs DLSS's runtime: Download and build DLSS below (once)."},
	    {"dlssruntime", "DLSS runtime"},
	    {"dlssruntime.desc",
	     "Runs get-dlss-linux.sh in a terminal: it downloads NVIDIA's DLSS SDK and builds "
	     "libkyty_dlss.so next to the emulator. When git or a C++ compiler is missing it offers to "
	     "install them (y/N, then your password). Nothing of NVIDIA's comes with the emulator."},
	    {"dlssruntime.found", "found in {0}"},
	    {"dlssruntime.none", "not built yet"},
	    {"dlssruntime.noScript", "get-dlss-linux.sh is not next to the launcher"},
	    {"fsr4runtime", "FSR 4 runtime"},
	    {"fsr4runtime.desc",
	     "Runs get-fsr4-linux.sh in a terminal: it builds ffx-vk-linux's libffx_vk_linux.so on this PC and "
	     "downloads AMD's two FSR SDK 2.4 DLLs (about 36 MB) from AMD's GitHub, both into the emulator's fsr4 folder. "
	     "It needs git, cmake, a C++ compiler and the development packages it names when they are missing. "
	     "Nothing of AMD's comes with the emulator. (In a source checkout it builds the library only.)"},
	    {"fsr4runtime.found", "found in {0}"},
	    {"fsr4runtime.none", "not built yet"},
	    {"fsr4runtime.noScript", "get-fsr4-linux.sh is not next to the launcher"},
	    {"fsr", "AMD FSR 3 frame generation (2x, any graphics card; instead of DLSS frame generation)"},
	    {"fsr.desc", "One generated frame between two of the game's, from its depth and motion. "
	                 "With VSync the shown "
	                 "frames are capped at the display's refresh."},

	    {"game.title", "Game"},
	    {"game.console", "Console"},
	    {"game.controller", "Controller"},
	    {"keyboardprompts", "Keyboard and mouse prompts"},
	    {"keyboardcontrols", "Keyboard controls"},
	    {"keyboardcontrols.edit", "Edit controls…"},
	    {"keyboardcontrols.desc", "Remap keys and mouse buttons, preview matching labels and adjust mouse sensitivity. Changes apply on Play when keyboard prompts are enabled."},
	    {"keyboardprompts.desc", "Optional English key icons, applied on Play. Turning this off restores the original icons on the next Play. Uses your edited controls for this launch and generates matching icons. Defaults: E interact, Space dodge/back, R item, F two-hand, Shift/Ctrl left actions, left/right mouse attacks, middle mouse lock-on, X left-stick press, WASD move, arrows D-pad, Esc menu, Tab/Backspace touchpad. Press F7 to capture/release the mouse for camera control. Turning this off also stops applying these bindings; your saved controls are unchanged. Static labels also appear with a controller. Requires an extracted PPSA01341 v1.07 game folder."},
	    {"kbd.title", "Keyboard and mouse controls"},
	    {"kbd.intro", "Click an action, then press a key or mouse button. Assigning an input already used by another action swaps the two. F7 captures/releases the mouse in-game; F7, F8, F11 and Pause cannot be rebound."},
	    {"kbd.status", "Changes apply with matching prompts on the next Play when the prompt option is enabled."},
	    {"kbd.sensitivity", "Mouse sensitivity (0.1–5; blank keeps existing)"},
	    {"kbd.stop", "Stop capture"},
	    {"kbd.reset", "Reset defaults"},
	    {"kbd.save", "Save"},
	    {"kbd.press", "Press an input…"},
	    {"kbd.capture", "Press a key, mouse button or scroll wheel. Use Stop capture to cancel."},
	    {"kbd.updated", "Binding updated. Save to keep it."},
	    {"kbd.swapped", "Swapped with {0}"},
	    {"kbd.resetdone", "Default layout restored in the editor. Save to keep it."},
	    {"kbd.repair", " You can repair it here or reset defaults."},
	    {"kbd.saveerror", "The layout could not be saved: {0}"},
	    {"kbd.nopreview", "The key labels cannot be drawn: {0}"},
	    {"kbd.action.0", "Interact / confirm"},
	    {"kbd.action.1", "Dodge / back"},
	    {"kbd.action.2", "Use item"},
	    {"kbd.action.3", "Two-hand weapon"},
	    {"kbd.action.4", "Guard / left attack"},
	    {"kbd.action.5", "Parry / left strong attack"},
	    {"kbd.action.6", "Left stick press"},
	    {"kbd.action.7", "Attack"},
	    {"kbd.action.8", "Strong attack"},
	    {"kbd.action.9", "Lock on"},
	    {"kbd.action.10", "Menu"},
	    {"kbd.action.11", "Switch spell"},
	    {"kbd.action.12", "Switch item"},
	    {"kbd.action.13", "Switch left weapon"},
	    {"kbd.action.14", "Switch right weapon"},
	    {"kbd.action.15", "Touchpad / left"},
	    {"kbd.action.16", "Touchpad right"},
	    {"kbd.action.17", "Move forward"},
	    {"kbd.action.18", "Move back"},
	    {"kbd.action.19", "Move left"},
	    {"kbd.action.20", "Move right"},
	    {"game.cheats", "Cheats"},
	    {"language", "Console language"},
	    {"language.desc",
	     "The language the game is told; it decides which text and voices it has."},
	    {"audiooutput", "Audio output"},
	    {"audiooutput.tv", "TV"},
	    {"audiooutput.headphones", "Headphones"},
	    {"audiooutput.amplifier", "AV amplifier"},
	    {"audiooutput.soundbar", "Soundbar"},
	    {"audiooutput.desc", "What the game is told its sound goes to, as on a PS5. The game mixes its sound "
	                         "for it and shows it in Settings > Sound."},
	    {"skipintro", "Skip the start-up movies"},
	    {"skipintro.desc", "Goes straight to the title screen, skipping the start-up logos and the opening "
	                       "cinematic."},
	    {"skipintro.set", "{0}={1} is set in the extra options or the environment the launcher was started in, and the "
	                      "game gets that."},
	    {"cheats", "Cheats"},
	    {"cheats.desc", "_Patches/<title id>.json (GoldHEN style): the emulator applies the cheats "
	                    "left on in it."},
	    {"cheats.count", "{0} of {1} on"},
	    {"cheats.noFile", "No cheat file for this game"},
	    {"cheats.noGame", "Choose the game first"},

	    {"shaders.title", "Shaders"},
	    {"shaders.precompile", "Precompile"},
	    {"shaders.share", "Share"},
	    {"duration.minutes", "about {0} minutes"},
	    {"duration.hours", "about {0} hours"},
	    {"precompile.desc", "Runs precompile-linux.sh in a terminal: compiles every shader of the "
	                        "game for this graphics "
	                        "card once, {0} on this PC with the processor fully loaded. Closing "
	                        "its window stops it, and "
	                        "the next run continues. Needed again after a graphics driver update."},
	    {"precompile.quick",
	     "Quick: only the shaders as recorded play used them (about half the time)"},
	    {"ecores", "Precompile on the efficiency cores only (slower, the PC stays responsive)"},
	    {"ecores.none", "This processor has one kind of core."},
	    {"hints.desc", "The shaders your play recorded, without the game's code, as "
	                   "my-hints-<game>.hints: attached to a "
	                   "GitHub issue, the next packages precompile them for everyone."},

	    {"advanced.title", "Advanced"},
	    {"advanced.stability", "Overlay and stability"},
	    {"advanced.launcher", "Launcher"},
	    {"hud", "Performance overlay"},
	    {"hud.off", "Off"},
	    {"hud.rate", "Frame rate"},
	    {"hud.detailed", "Detailed"},
	    {"hud.desc", "Top right of the game image: the frame rate and frame times; Detailed adds "
	                 "the graphics card, "
	                 "processor and memory. F8 in the game switches it."},
	    {"mangohud", "MangoHud"},
	    {"mangohud.desc", "MangoHud's overlay (frame rate, processor and graphics card load, "
	                      "temperatures, power) over the "
	                      "game."},
	    {"mangohud.missing", "MangoHud is not installed (your distribution's mangohud package)."},
	    {"gamemode", "GameMode"},
	    {"gamemode.desc", "Runs the game through GameMode (gamemoderun): the system switches to its performance "
	                      "settings (processor governor, priorities) while the game runs."},
	    {"gamemode.missing", "GameMode is not installed (your distribution's gamemode package)."},
	    {"safegpu", "Safe GPU mode"},
	    {"safegpu.desc", "Prevents the crashes that come from the graphics card hanging ('device "
	                     "lost', a black screen while "
	                     "the driver recovers): the game's compute work runs one step after "
	                     "another. About 37% lower frame "
	                     "rate. Leave it off if the game runs without such crashes."},
	    {"uilang", "Launcher language"},
	    {"uilang.auto", "Automatic"},
	    {"uiscale", "Interface size"},
	    {"uiscale.auto", "Automatic"},
	    {"terminal", "Terminal"},
	    {"terminal.auto", "Automatic"},
	    {"terminal.desc", "The window the game's log, the precompile and DLSS's build run in."},
	    {"terminal.none",
	     "No terminal program found: the game starts without its log window (its log goes to the "
	     "logs "
	     "folder), and the precompile and DLSS's build can't be started from here."},
	    {"credit", "The settings follow the Windows launcher (launcher-windows)."},
	    {"advanced.gpu", "Graphics card"},
	    {"gpu", "Graphics card to use"},
	    {"gpu.auto", "Automatic"},
	    {"gpu.desc", "For PCs with more than one graphics card: the game and the shader precompile "
	                 "both use the one chosen. "
	                 "Automatic takes the first dedicated graphics card. After changing it, "
	                 "precompile the shaders again "
	                 "(Shaders page)."},
	    {"advanced.extra", "Extra options"},
	    {"extra", "Extra options"},
	    {"extra.desc", "Added to the game's start: KEY=VALUE sets an emulator switch (KYTY_...; "
	                   "KEY= turns one off) and "
	                   "replaces the launcher's, an --option value goes to the emulator's command "
	                   "line. \"Double quotes\" "
	                   "keep spaces. If the game no longer starts, clear this box."},

	    {"experimental.title", "Experimental"},
	    {"experimental.intro",
	     "Options still being tried out. They can help on some PCs and make things worse on "
	     "others: "
	     "turn one on, play a while, and turn it off again if it doesn't help. A note in the "
	     "linked "
	     "issue (what you saw, with your graphics card and display) helps decide what becomes a "
	     "default."},
	    {"experimental.display", "Display"},
	    {"experimental.amd", "AMD graphics cards"},
	    {"experimental.framerate", "Frame rate"},
	    {"experimental.translation", "Command translation"},
	    {"fps30", "Lock to 30 fps (slower PCs)"},
	    {"fps30.desc",
	     "The game runs at a steady 30 fps (like the PS5's cinematic mode) instead of up to 60: "
	     "half the work "
	     "for the processor and the graphics card, even frame times, and the same game speed. For "
	     "PCs that "
	     "swing between 30 and 60; with 2x frame generation it shows 60. Movies and menus stay at "
	     "60. "
	     "Smoothest on 60 Hz and 120 Hz displays or with VRR. Replaces \"Up to 120 fps\"."},
	    {"vrrflips", "Flip frames when ready (VRR displays)"},
	    {"vrrflips.desc",
	     "For a display with G-SYNC, FreeSync or VRR on: each frame goes to the screen as soon as it is "
	     "done instead of on the game's 60 Hz beat, so below 60 fps the motion stays even. A "
	     "display without VRR shows each frame at its next refresh, as before."},
	    {"presentdirect", "Direct presentation (VRR displays)"},
	    {"presentdirect.desc",
	     "Each frame goes to the display as soon as it is ready, instead of through the presenter "
	     "thread that keeps VSync even. On some displays VRR engages only this way. Use it with "
	     "VSync "
	     "off; without VRR the frame pacing can be less even."},
	    {"antilag", "AMD Anti-Lag"},
	    {"antilag.desc",
	     "AMD's driver times the game's frames to cut input lag further, on top of Low latency "
	     "(which it "
	     "turns on too). Tested on Linux; without the driver's support Low latency works alone."},
	    {"antilag.notAmd", "AMD Radeon graphics cards only."},
	    {"experimental.memory", "Video memory"},
	    {"cardtextures", "Keep textures on the card"},
	    {"cardtextures.desc",
	     "For graphics cards with 12 GB or less. Off: once half of the card's memory is in use, new textures can go to the "
	     "PC's memory, which the card reads slowly. On: they stay on the card while it has room; once it is full, the game can "
	     "get slower. 9 to 13% faster in our test, a Radeon limited to 8 GB. Not tested on NVIDIA. With more than 12 GB it "
	     "rarely matters."},
	    {"mode4", "Parallel translation (mode 4)"},
	    {"mode4.desc",
	     "Worker threads translate the game's graphics commands ahead of the render thread, which "
	     "takes their work instead of translating it itself (KYTY_SPECULATE=4): faster where the "
	     "render thread limits the frame rate. It uses about {0} GB more memory than with it off. "
	     "If the game runs worse or shows something wrong, turn it off again."},
	    {"mode4.lowRam",
	     "Needs {0} GB of memory or more: on this PC the emulator would not run it."},
	    {"mode4.fewCores",
	     "Needs {0} logical CPUs on the performance cores, and this PC has {1}: the emulator would not "
	     "run it."},
	    {"weave", "Parallel translation (weave)"},
	    {"weave.desc",
	     "Worker threads translate the game's draws ahead, and the render thread weaves their work back "
	     "in order: faster where the render thread limits the frame rate. On by default; it uses about "
	     "{0} MB more memory than with it off (KYTY_WEAVE=0) and keeps a processor core for the render "
	     "thread. If the game runs worse or shows something wrong, turn it off."},
	    {"weave.mode4",
	     "The extra options turn on mode 4 (KYTY_SPECULATE=4), and the emulator runs one of the two at a "
	     "time."},
	    {"weave.fewCores",
	     "Needs {0} logical CPUs on the performance cores, and this PC has {1}: the emulator would not "
	     "run it."},
	    {"weave.needs", "Needs {0}, which the extra options turn off: the emulator would not run it."},
	    {"feedback", "Feedback: issue #{0}"},

	    {"dialog.game", "The game folder (eboot.bin, sce_sys)"},
	    {"dialog.zar", "The game folder packed into a ZArchive"},
	    {"picker.up", "Up"},
	    {"picker.choose", "Choose this folder"},
	    {"picker.open", "Open"},
	    {"picker.home", "Home"},
	    {"cheatsWindow", "Cheats - {0}"},
	    {"cheats.all", "Select all"},
	    {"cheats.none", "Select none"},
	    {"ok", "OK"},
	    {"cancel", "Cancel"},
	    {"close", "Close"},
	    {"cheats.unreadable", "The cheat file cannot be read:\n{0}\n\n{1}"},
	    {"cheats.empty", "That file holds no cheats:\n{0}"},
	    {"cheats.changed",
	     "The cheat file changed while the window was open; nothing was written."},
	    {"cheats.countChanged", "The number of cheats does not match; nothing was written."},
	    {"cheats.verifyFailed", "The write could not be verified; the backup was put back."},
	    {"error.title", "KytyPS5 launcher"},
	    {"error.start", "Could not start:\n{0}"},
	    {"run.terminal", "Started in a terminal window ({0})."},
	};
	return table;
}

const Table& Chinese() {
	static const Table table {
	    {"output.1440", "1440p（DLSS / FSR 3）"},
	    {"output.1440NoUpscaler",
	     "1440p 需要选择 DLSS 或 FSR 3 作为放大方式；使用游戏自带 TAA 时输出仍为 4K。"},
	    {"render.capped1440", "3D 画面为 {0}x{1}（1440p 输出时最高 1440）。"},
	    {"render.raised1440",
	     "3D 画面为 {0}x{1}（1440p 输出时最低 720，或 480 用于超级性能模式）。"},
	    {"summary.1440", "1440p 输出"},
	    {"button.desktop", "添加到应用程序菜单"},
	    {"desktop.done", "KytyPS5 已添加到应用程序菜单（{0}）。"},
	    {"desktop.failed", "无法写入菜单项：{0}"},
	    {"app.subtitle", "Linux 版 PS5 模拟器"},
	    {"nav.play", "开始游戏"},
	    {"nav.display", "画面"},
	    {"nav.graphics", "画质"},
	    {"nav.game", "游戏"},
	    {"nav.shaders", "着色器"},
	    {"nav.advanced", "高级"},
	    {"nav.experimental", "实验性"},
	    {"nav.hint", "游戏中：F8 切换性能面板。"},

	    {"play.choose", "选择游戏"},
	    {"play.checks", "检查"},
	    {"play.gamebox", "游戏"},
	    {"play.summary", "当前设置"},
	    {"button.folder", "文件夹…"},
	    {"button.zar", ".zar…"},
	    {"button.play", "开始游戏"},
	    {"button.precompile", "预编译着色器"},
	    {"button.hints", "导出着色器提示"},
	    {"button.logs", "日志文件夹"},
	    {"button.readme", "说明文档"},
	    {"button.root", "模拟器文件夹"},
	    {"button.cheats", "选择…"},
	    {"button.getdlss", "下载并构建 DLSS…"},
	    {"game.none", "未选择游戏：请选择包含 eboot.bin 和 sce_sys 的游戏文件夹（游戏 dump），或其 "
	                  ".zar 压缩包。"},
	    {"game.bad",
	     "不是游戏：缺少 sce_sys/param.json（使用 .zar 时启动器旁需要 kyty_shader_precompile）。"},
	    {"game.loading", "正在读取游戏…"},
	    {"game.ok", "{0} · {1} · 版本 {2}"},
	    {"gpu.ok", "{0} · 显存 {1} GB"},
	    {"gpu.okNoMemory", "{0}"},
	    {"gpu.none", "未找到 Vulkan 显卡（是否安装了 Vulkan 驱动？）"},
	    {"ram.ok", "内存 {0} GB"},
	    {"ram.low", "内存 {0} GB：游戏时请关闭其他程序（读取存档时模拟器约占用 14 GB）"},
	    {"shaders.checking", "预编译着色器：检查中…"},
	    {"shaders.current", "着色器已为本显卡预编译"},
	    {"shaders.outdated", "着色器需要重新预编译（只编译新增部分）"},
	    {"shaders.outdatedAll", "着色器需要重新预编译（这次会全部重新编译一遍：换成新的翻译方式；在此之前现有的仍可使用）"},
	    {"shaders.none", "着色器尚未预编译：每种效果第一次出现时会卡顿"},
	    {"shaders.unknown", "预编译着色器：状态未知（请先启动一次游戏）"},
	    {"dlss.ok", "DLSS 可用（已找到 libkyty_dlss.so）"},
	    {"dlss.noRtx", "DLSS 需要 NVIDIA RTX 显卡"},
	    {"dlss.noLibrary", "DLSS：请先下载并构建其运行库（画质页，只需一次）"},
	    {"fsr.ok", "AMD FSR 3 可用（已内置）"},
	    {"emulator.missing", "启动器所在文件夹中没有 kyty_emulator（请用 ./build-linux.sh 构建）"},

	    {"summary.window", "窗口 {0}"},
	    {"summary.fullscreen", "全屏 {0}"},
	    {"summary.render", "3D {0}p"},
	    {"summary.taa", "游戏 TAA"},
	    {"summary.noAa", "无抗锯齿"},
	    {"summary.dlss", "DLSS"},
	    {"summary.fsr3", "FSR 3"},
	    {"summary.fsr", "FSR 3 帧生成"},
	    {"summary.hd", "1080p 输出"},
	    {"summary.hdr", "HDR"},
	    {"summary.vsync", "垂直同步"},
	    {"summary.fps120", "最高 120 帧"},
	    {"summary.options", "选项"},
	    {"summary.presentDirect", "直接呈现"},
	    {"summary.vrrFlips", "VRR 即时翻转"},
	    {"summary.wideBars", "过场与菜单 16:9"},
	    {"summary.antilag", "Anti-Lag"},
	    {"summary.fps30", "锁定 30 帧"},
	    {"summary.mode4", "模式 4"},
	    {"summary.weaveOff", "编织已关闭"},
	    {"summary.skipIntro", "跳过开场影片"},
	    {"summary.cardTextures", "贴图保留在显卡上"},
	    {"summary.extra", "附加参数"},
	    {"summary.mangohud", "MangoHud"},
	    {"summary.gamemode", "GameMode"},

	    {"display.title", "画面"},
	    {"display.window", "窗口"},
	    {"display.rate", "帧率"},
	    {"resolution", "分辨率"},
	    {"resolution.desc", "窗口大小；全屏时为屏幕分辨率。"},
	    {"ratio", "画面比例"},
	    {"ratio.desc", "21:9 与 32:9 能看到两侧更多画面；HUD 保持比例。"},
	    {"ratio.169", "16:9（PS5）"},
	    {"widebars", "过场动画与菜单保持 16:9（黑边）"},
	    {"widebars.desc", "选 21:9 或 32:9 时：片头、过场动画、标题画面、加载画面与菜单保持 16:9，两侧为黑边，"
	                      "不拉伸（关闭时拉伸到整个宽度）。"},
	    {"fullscreen", "全屏"},
	    {"aspect", "保持画面比例（黑边）"},
	    {"aspect.desc", "全屏且屏幕比例不同时生效。"},
	    {"hdr", "HDR"},
	    {"hdr.desc", "需要在桌面的显示设置中打开 HDR（例如 KDE Plasma 6、GNOME 48 或更新版本，或 "
	                 "gamescope），且 Vulkan 驱动支持；否则为 SDR。"},
	    {"fps120", "最高 120 帧"},
	    {"fps120.desc", "游戏本身以超过 60 帧运行；过场动画仍为 60 帧。"},
	    {"vsync", "垂直同步"},
	    {"vsync.desc", "每帧等待显示器刷新（Vulkan FIFO）；VRR 显示器仍可自适应刷新。关闭时为 "
	                   "mailbox：同样无撕裂，但会渲染超过刷新率的帧。"},
	    {"lowlatency", "低延迟"},
	    {"lowlatency.desc", "只让一帧等待显示（而不是约两帧）：60 Hz 下从游戏出帧到显示约 15–23 "
	                        "ms（原约 30 ms）。迟到的帧不再有缓冲，帧间隔会稍不均匀。"},

	    {"graphics.title", "画质"},
	    {"graphics.resolution", "分辨率与超分"},
	    {"graphics.preset", "预设"},
	    {"graphics.models", "贴图与模型"},
	    {"graphics.shadows", "阴影"},
	    {"graphics.effects", "特效"},
	    {"graphics.camera", "镜头"},
	    {"level.high", "高"},
	    {"level.low", "低"},
	    {"unit.metres", "{0} 米"},
	    {"detail.on", "开"},
	    {"detail.off", "关"},
	    {"graphics.fg", "帧生成"},
	    {"render", "3D 渲染高度"},
	    {"render.desc", "3D 画面为 {0}x{1}；越高越清晰，显卡负担越大。"},
	    {"render.capped", "3D 画面为 {0}x{1}（1080p 输出时最高 1080）。"},
	    {"render.raised",
	     "3D 画面为 {0}x{1}（DLSS 的 4K 输出时最低 1080，或 720 用于超级性能模式）。"},
	    {"render.native", "原生 4K"},
	    {"render.pro", "PS5 Pro"},
	    {"render.ps5", "PS5"},
	    {"upscaler", "超分辨率"},
	    {"upscaler.game", "游戏自带（PS5）"},
	    {"upscaler.dlss", "DLSS（PS5 Pro 路径）"},
	    {"upscaler.fsr", "FSR 3（PS5 Pro 路径）"},
	    {"upscaler.fsrNote", "用 AMD FSR 3 替代索尼的 PS5 Pro "
	                         "超分，任何显卡都能用（已内置，无需下载）：比游戏自带的拉伸更清晰。渲"
	                         "染高度列表标出了每个高度在所选游戏输出下对应的模式。"},
	    {"upscaler.fsr4", "FSR 4（PS5 Pro 路径，AMD Radeon）"},
	    {"upscaler.fsr4Note", "用 AMD FSR 4（4.1.2）替代索尼的 PS5 Pro 超分辨率，由 ffx-vk-linux 原生运行 AMD 自己的 "
	                          "DLL：适用于 RX 6000 系列及更新显卡。无法启动时，模拟器会在日志中说明原因并改用 FSR 3。"},
	    {"upscaler.fsr4Missing", "FSR 4 需要模拟器 fsr4 文件夹中的 libffx_vk_linux.so 以及 AMD 的 "
	                             "amd_fidelityfx_loader_vk.dll 和 amd_fidelityfx_upscaler_vk.dll（FSR SDK 2.4）："
	                             "get-fsr4-linux.sh（下方的 FSR 4 运行库）会构建前者并下载后两者。在此之前使用 FSR 3。"},
	    {"upscaler.fsr4NoAmd", "FSR 4 仅适用于 AMD Radeon 显卡；此处使用 FSR 3。"},
	    {"upscaler.fsr4Model", "FSR 4 模型"},
	    {"upscaler.fsr4ModelStandard", "标准"},
	    {"upscaler.fsr4ModelLite", "轻量（Lite）"},
	    {"upscaler.fsr4ModelNote", "Lite 是 AMD 较小的 FSR 4 模型，AMD 将其用于集成显卡：速度更快，画面有其自身特点。"
	                               "标准为显卡自身的模型，也是默认选项。"},
	    {"fsr.native", "原生抗锯齿"},
	    {"upscaler.off", "关闭（无抗锯齿）"},
	    {"upscaler.offNote", "关闭《恶魔之魂》自带的抗锯齿（TAA）及随之而来的镜头抖动：画面更锐利、更稳定，"
	                         "但边缘有锯齿、细节会闪烁。3D 按下方的渲染高度渲染，再像游戏自带那样拉伸到输出分辨率。"},
	    {"upscaler.ok", "用 DLSS 替代索尼的 PS5 Pro "
	                    "超分：比游戏自带的拉伸更清晰。渲染高度列表标出了每个高度在所选游戏输出下对"
	                    "应的 DLSS 模式。"},
	    {"upscaler.noRtx", "DLSS 需要 NVIDIA RTX 显卡：当前由游戏自带的 TAA 生成画面。"},
	    {"upscaler.noLibrary",
	     "DLSS 需要其运行库：请在下方「帧生成」中下载并构建 DLSS（只需一次）。"},
	    {"output", "游戏输出"},
	    {"output.auto", "自动"},
	    {"output.4k", "4K（PS5）"},
	    {"output.1080", "1080p"},
	    {"output.autoNow",
	     "自动：16:9 且游戏窗口（全屏时为屏幕）高度不超过 1080 时用 1080p，否则用 4K。当前：{0}。"},
	    {"output.desc", "1080p：游戏的 HD 布局，特效与 HUD 为 1920x1080；显卡负担更低。配合 DLSS "
	                    "时由 DLSS 把 3D 画面放大到 1080p（适合 1080p 屏幕）。1440p：由 DLSS 或 "
	                    "FSR 3 输出 2560x1440 画面（适合 1440p 屏幕），HUD 按 HD 布局放大。"},
	    {"dlssmodel", "DLSS 模型"},
	    {"dlssmodel.auto", "自动"},
	    {"dlssmodel.k", "Transformer（预设 K）"},
	    {"dlssmodel.e", "CNN（预设 E）"},
	    {"dlssmodel.m", "Transformer 2（预设 M，DLSS 4.5）"},
	    {"dlssmodel.l", "Transformer 2，最清晰（预设 L，DLSS 4.5）"},
	    {"dlssmodel.desc", "使用 DLSS 时生效。自动：由 DLSS "
	                       "版本决定模型。Transformer：更新、更清晰的模型；CNN：旧模型，在 RTX 20 "
	                       "和 30 系显卡上更轻（Transformer 模型在这些显卡上开销更大）。"},
	    {"sharpen", "锐化"},
	    {"sharpen.off", "关闭"},
	    {"sharpen.desc", "使用 DLSS 或 FSR 3 时生效：锐化超分后的画面（RCAS）。DLSS 默认关闭：游戏自带的 TAA "
	                     "会锐化画面，DLSS 不会，所以细节看起来偏软。FSR 3 默认为 60%，即它自带的锐化。"
	                     "两种超分各自保存设置。等级越高，边缘越可能出现光晕。"},
	    {"dlss.dlaa", "DLAA"},
	    {"dlss.ultraquality", "超级质量"},
	    {"dlss.quality", "质量"},
	    {"dlss.balanced", "平衡"},
	    {"dlss.performance", "性能"},
	    {"dlss.ultra", "超级性能"},
	    {"quality", "画质预设"},
	    {"quality.ultra", "超高"},
	    {"quality.high", "高"},
	    {"quality.medium", "中"},
	    {"quality.low", "低"},
	    {"quality.lowest", "最低"},
	    {"quality.desc", "一次设置下方所有选项。超高：全部为游戏原设。高：同样如此，但贴图为 1024；显存 12 GB 及以下时为默认。中：另外日光阴影 125 米，粒子为低。低：贴图 512，日光阴影 60 米，远景细节 720，无灯光阴影和环境阴影，无贴花（血迹、焦痕）。最低：与“低”相同，但远景细节为 480。“中”及以下每低一档都更快，无论瓶颈在处理器还是显卡。自定义：您在下方的设置。"},
	    {"quality.custom", "自定义"},
	    {"textures", "贴图分辨率"},
	    {"textures.desc", "游戏大贴图的边长（像素）。原始大小大多为 2048，少数更大的贴图按相同比例缩小。越低，近处越模糊。在内城，512 比 2048 少用约 4.7 GB 显存和 1.9 GB 内存（Windows 上）。显存 12 GB 及以下时默认为 1024，选 2048 可能变慢。"},
	    {"textures.full", "2048 贴图在这块显卡上可能卡顿\n\n它们可能占满全部 {0} GB 显存。选用 1024 是因为它能留出余量，画面也非常接近。"},
	    {"warning.accept", "仍然使用 2048"},
	    {"sunshadows", "日光阴影距离"},
	    {"sunshadows.desc", "多远之内仍有日光阴影，游戏原设为 250 米。越短越快。"},
	    {"lampshadows", "火把与灯光阴影"},
	    {"lampshadows.desc", "太阳以外的光源投下的阴影。关闭更快，但这些光会穿过墙壁和物体，有些地方会更亮。"},
	    {"ambientshadows", "环境阴影"},
	    {"ambientshadows.desc", "人物和物体在非直射光下的柔和阴影。关闭更快。"},
	    {"distance", "远景细节"},
	    {"distance.desc", "游戏按这个画面高度选择模型，原设为 1080。越低越快，但较近处也用简化模型：台阶和灯笼会缺少细节，走动时可能看到模型切换。"},
	    {"decals", "贴花"},
	    {"decals.desc", "表面上的血迹、焦痕和污渍。关闭更快。"},
	    {"particles", "粒子"},
	    {"particles.desc", "火焰、烟雾和灰尘的精细程度。高：场面繁忙时游戏会自动降低。低：始终为低，也更快。"},
	    {"reflections", "屏幕空间反射"},
	    {"reflections.desc", "潮湿或光滑表面映出屏幕上的景物。关闭会稍快一点，游戏较简单的反射仍会保留。"},
	    {"bloom", "泛光"},
	    {"bloom.desc", "火焰和强光周围的光晕。看个人喜好：速度没有明显差别。"},
	    {"depthoffield", "景深"},
	    {"depthoffield.desc", "很近或很远的物体变得模糊。看个人喜好：速度没有明显差别。"},
	    {"motionblur", "动态模糊"},
	    {"motionblur.desc", "视角或人物快速移动时的模糊。关：完全没有。开：按游戏自身选项。"},
	    {"filmgrain", "胶片颗粒"},
	    {"filmgrain.desc", "画面上如胶片般的细小噪点。关：完全没有。开：按游戏自身选项和场景，也可能没有。速度没有差别。"},
	    {"framegen", "DLSS 帧生成"},
	    {"framegen.off", "关闭"},
	    {"framegen.ok",
	     "需 NVIDIA RTX 40 或更新（3 倍及以上需 RTX 50）。显示帧数 = 游戏帧数 × "
	     "倍数；开启垂直同步时不超过显示器刷新率（60 Hz 显示器用 2 倍时游戏为 30 帧）。"},
	    {"framegen.noRtx", "需要 NVIDIA RTX 40 或更新的显卡。"},
	    {"framegen.noLibrary", "需要 DLSS 运行库：请在下方下载并构建 DLSS（只需一次）。"},
	    {"dlssruntime", "DLSS 运行库"},
	    {"dlssruntime.desc",
	     "在终端中运行 get-dlss-linux.sh：下载 NVIDIA 的 DLSS SDK，并在模拟器旁构建 "
	     "libkyty_dlss.so。缺少 git 或 C++ "
	     "编译器时会询问是否安装（y/N，然后输入密码）。模拟器不附带任何 NVIDIA 文件。"},
	    {"dlssruntime.found", "位于 {0}"},
	    {"dlssruntime.none", "尚未构建"},
	    {"dlssruntime.noScript", "启动器所在文件夹中没有 get-dlss-linux.sh"},
	    {"button.getfsr4", "下载并构建 FSR 4…"},
	    {"fsr4runtime", "FSR 4 运行库"},
	    {"fsr4runtime.desc",
	     "在终端中运行 get-fsr4-linux.sh：在本机构建 ffx-vk-linux 的 libffx_vk_linux.so，并从 AMD 的 GitHub 下载 "
	     "AMD 的两个 FSR SDK 2.4 DLL（约 36 MB），都放入模拟器的 fsr4 文件夹。需要 git、cmake、C++ "
	     "编译器，以及缺少时脚本列出的开发包。模拟器本身不附带任何 AMD 文件。（在源码检出中只构建该库。）"},
	    {"fsr4runtime.found", "位于 {0}"},
	    {"fsr4runtime.none", "尚未构建"},
	    {"fsr4runtime.noScript", "启动器所在文件夹中没有 get-fsr4-linux.sh"},
	    {"fsr", "AMD FSR 3 帧生成（2 倍，任意显卡；替代 DLSS 帧生成）"},
	    {"fsr.desc",
	     "根据游戏的深度与运动，在两帧之间生成一帧。开启垂直同步时显示帧数不超过显示器刷新率。"},

	    {"game.title", "游戏"},
	    {"game.console", "主机"},
	    {"game.controller", "手柄"},
	    {"keyboardprompts", "键盘和鼠标按键提示"},
	    {"keyboardcontrols", "键盘控制"},
	    {"keyboardcontrols.edit", "编辑键位…"},
	    {"keyboardcontrols.desc", "修改键盘和鼠标键位、预览对应图标并调整鼠标灵敏度。启用按键提示后，下次游玩时生效。"},
	    {"keyboardprompts.desc", "可选英文按键图标，点击游玩时应用。关闭后将在下次游玩时恢复原始图标。本次启动应用编辑后的键位并生成对应图标。默认键位：E 互动、空格翻滚/返回、R 道具、F 双持、Shift/Ctrl 左手动作、鼠标左右键攻击、中键锁定、X 对应 L3、WASD 移动、方向键对应十字键、Esc 菜单、Tab/退格对应触摸板。按 F7 捕获/释放鼠标以控制镜头。关闭此选项也会停止应用这些键位；不会修改已保存的键位。使用手柄时也显示这些静态提示。仅支持已解压的 PPSA01341 v1.07。"},
	    {"kbd.title", "键盘和鼠标控制"},
	    {"kbd.intro", "点击动作后按键或鼠标按钮。若输入已用于其他动作，则交换两个动作的键位。游戏内按 F7 捕获/释放鼠标；F7、F8、F11 和 Pause 不可重新绑定。"},
	    {"kbd.status", "启用按键提示选项后，下次游玩时应用键位和对应图标。"},
	    {"kbd.sensitivity", "鼠标灵敏度（0.1–5；留空沿用现有设置）"},
	    {"kbd.stop", "停止捕获"},
	    {"kbd.reset", "恢复默认"},
	    {"kbd.save", "保存"},
	    {"kbd.press", "请按键…"},
	    {"kbd.capture", "请按键、鼠标按钮或滚轮；点击停止捕获取消。"},
	    {"kbd.updated", "键位已更新，保存后生效。"},
	    {"kbd.swapped", "已交换键位：{0}"},
	    {"kbd.resetdone", "已在编辑器中恢复默认键位，保存后生效。"},
	    {"kbd.repair", " 可在此修复或恢复默认设置。"},
	    {"kbd.saveerror", "无法保存键位：{0}"},
	    {"kbd.nopreview", "无法绘制按键标签：{0}"},
	    {"kbd.action.0", "互动 / 确认"},
	    {"kbd.action.1", "翻滚 / 返回"},
	    {"kbd.action.2", "使用道具"},
	    {"kbd.action.3", "双持武器"},
	    {"kbd.action.4", "防御 / 左手攻击"},
	    {"kbd.action.5", "招架 / 左手重击"},
	    {"kbd.action.6", "左摇杆按下"},
	    {"kbd.action.7", "攻击"},
	    {"kbd.action.8", "重击"},
	    {"kbd.action.9", "锁定"},
	    {"kbd.action.10", "菜单"},
	    {"kbd.action.11", "切换法术"},
	    {"kbd.action.12", "切换道具"},
	    {"kbd.action.13", "切换左手武器"},
	    {"kbd.action.14", "切换右手武器"},
	    {"kbd.action.15", "触摸板 / 左侧"},
	    {"kbd.action.16", "触摸板右侧"},
	    {"kbd.action.17", "向前移动"},
	    {"kbd.action.18", "向后移动"},
	    {"kbd.action.19", "向左移动"},
	    {"kbd.action.20", "向右移动"},
	    {"game.cheats", "作弊"},
	    {"language", "主机语言"},
	    {"language.desc", "告诉游戏的系统语言；游戏支持哪些文字与语音由游戏决定。"},
	    {"audiooutput", "音频输出"},
	    {"audiooutput.tv", "电视"},
	    {"audiooutput.headphones", "耳机"},
	    {"audiooutput.amplifier", "AV 功放"},
	    {"audiooutput.soundbar", "条形音箱"},
	    {"audiooutput.desc", "告诉游戏声音输出到哪里（与 PS5 相同）。游戏会按此混音，并显示在“设置 > 声音”中。"},
	    {"skipintro", "跳过开场影片"},
	    {"skipintro.desc", "直接进入标题画面，跳过启动时的标志画面和开场动画。"},
	    {"skipintro.set", "附加参数或启动器所在的环境中已设置 {0}={1}，游戏将使用该值。"},
	    {"cheats", "作弊"},
	    {"cheats.desc", "_Patches/<title id>.json（GoldHEN 格式）：模拟器会应用其中开启的作弊项。"},
	    {"cheats.count", "已开启 {0}/{1} 项"},
	    {"cheats.noFile", "本游戏没有作弊文件"},
	    {"cheats.noGame", "请先选择游戏"},

	    {"shaders.title", "着色器"},
	    {"shaders.precompile", "预编译"},
	    {"shaders.share", "分享"},
	    {"duration.minutes", "约 {0} 分钟"},
	    {"duration.hours", "约 {0} 小时"},
	    {"precompile.desc",
	     "在终端中运行 "
	     "precompile-linux.sh：为本显卡把游戏的所有着色器编译一次，在这台电脑上{0}，期间 CPU "
	     "满载。关闭其窗口即可停止，下次会继续。更新显卡驱动后需要重新预编译。"},
	    {"precompile.quick", "快速：只编译游玩记录中用到的着色器（约一半时间）"},
	    {"ecores", "仅在能效核上预编译（较慢，但电脑仍保持流畅）"},
	    {"ecores.none", "此处理器只有一种核心。"},
	    {"hints.desc", "把你游玩时记录的着色器（不含游戏代码）导出为 my-hints-<game>.hints：附在 "
	                   "GitHub issue 里，之后的版本会为所有人预编译它们。"},

	    {"advanced.title", "高级"},
	    {"advanced.stability", "性能面板与稳定性"},
	    {"advanced.launcher", "启动器"},
	    {"hud", "性能面板"},
	    {"hud.off", "关闭"},
	    {"hud.rate", "帧率"},
	    {"hud.detailed", "详细"},
	    {"hud.desc",
	     "显示在游戏画面右上角：帧率与帧时间；「详细」另含显卡、处理器与内存。游戏中按 F8 切换。"},
	    {"mangohud", "MangoHud"},
	    {"mangohud.desc", "在游戏画面上显示 MangoHud（帧率、处理器与显卡负载、温度、功耗）。"},
	    {"mangohud.missing", "未安装 MangoHud（请安装发行版中的 mangohud 软件包）。"},
	    {"gamemode", "GameMode"},
	    {"gamemode.desc", "通过 GameMode（gamemoderun）运行游戏：游戏运行期间系统切换到性能模式（处理器调频策略、进程优先级等）。"},
	    {"gamemode.missing", "未安装 GameMode（请安装发行版中的 gamemode 软件包）。"},
	    {"safegpu", "安全 GPU 模式"},
	    {"safegpu.desc", "防止显卡挂起导致的崩溃（device "
	                     "lost、驱动恢复时黑屏）：游戏的计算任务逐个执行。帧率约降低 "
	                     "37%。若没有此类崩溃请保持关闭。"},
	    {"uilang", "启动器语言"},
	    {"uilang.auto", "自动"},
	    {"uiscale", "界面大小"},
	    {"uiscale.auto", "自动"},
	    {"terminal", "终端"},
	    {"terminal.auto", "自动"},
	    {"terminal.desc", "显示游戏日志、预编译和 DLSS 构建过程的窗口。"},
	    {"terminal.none", "未找到终端程序：游戏会在没有日志窗口的情况下启动（日志写入日志文件夹），"
	                      "预编译和 DLSS 构建无法从这里启动。"},
	    {"credit", "设置项沿用 Windows 启动器（launcher-windows）。"},
	    {"advanced.gpu", "显卡"},
	    {"gpu", "使用的显卡"},
	    {"gpu.auto", "自动"},
	    {"gpu.desc", "适用于装有多块显卡的电脑：游戏和着色器预编译都使用所选显卡。自动：选第一块独"
	                 "立显卡。更改后请重新预编译着色器（着色器页）。"},
	    {"advanced.extra", "附加参数"},
	    {"extra", "附加参数"},
	    {"extra.desc",
	     "启动游戏时附加：KEY=VALUE 设置模拟器开关（KYTY_...；KEY= "
	     "关闭），并替换启动器自己的同名设置；--选项 值 "
	     "会传给模拟器命令行。用\"双引号\"保留空格。如果游戏因此无法启动，清空此框即可。"},

	    {"experimental.title", "实验性"},
	    {"experimental.intro",
	     "仍在试验中的选项。它们在一些电脑上有帮助，在另一些电脑上可能更糟：打开一项、玩一会儿，没"
	     "有帮助就再关掉。在对应的 issue "
	     "里留言（看到了什么，以及显卡和显示器型号）能帮助决定哪些将来成为默认。"},
	    {"experimental.display", "显示"},
	    {"experimental.amd", "AMD 显卡"},
	    {"experimental.framerate", "帧率"},
	    {"experimental.translation", "命令转译"},
	    {"fps30", "锁定 30 帧（较慢的电脑）"},
	    {"fps30.desc",
	     "游戏稳定在 30 帧（和 PS5 的电影模式一样），而不是最高 60 "
	     "帧：处理器和显卡的工作量减半，帧间隔均匀，游戏速度不变。适合帧率在 30 到 60 "
	     "之间来回跳的电脑；配合 2 倍插帧显示 60 帧。过场动画和菜单仍为 60 帧。在 60 Hz、120 Hz "
	     "显示器上或开启 VRR 时最平稳。打开后「最高 120 帧」不再生效。"},
	    {"vrrflips", "画面完成即翻转（VRR 显示器）"},
	    {"vrrflips.desc",
	     "适用于开启了 G-SYNC、FreeSync 或 VRR 的显示器：每一帧完成后立即送去显示，而不是按游戏 60 Hz 的节拍，帧数低于 60 时画面运动依然均匀。"
	     "不支持 VRR 的显示器仍在下一次刷新时显示每一帧，和以前一样。"},
	    {"presentdirect", "直接呈现（VRR 显示器）"},
	    {"presentdirect.desc",
	     "每一帧准备好后立即送到显示器，不经过为保证垂直同步平稳而设的呈现线程。在某些显示器上，只"
	     "有这样 VRR 才会生效。请在关闭垂直同步时使用；没有 VRR 时帧间隔可能不够均匀。"},
	    {"antilag", "AMD Anti-Lag"},
	    {"antilag.desc", "由 AMD "
	                     "驱动安排游戏帧的时机，在「低延迟」的基础上进一步降低输入延迟（会同时打开"
	                     "低延迟）。已在 Linux 上测试；驱动不支持时只有低延迟生效。"},
	    {"antilag.notAmd", "仅限 AMD Radeon 显卡。"},
	    {"experimental.memory", "显存"},
	    {"cardtextures", "贴图保留在显卡上"},
	    {"cardtextures.desc",
	     "适用于显存 12 GB 及以下的显卡。关：显存用到一半后，新的贴图可能会放进电脑内存，显卡读取较慢。开：只要显存还有空间，贴图就留在显卡上；"
	     "显存占满后，游戏可能变慢。在我们的测试中（Radeon，限制为 8 GB）快 9% 到 13%。未在 NVIDIA 显卡上测试。显存超过 12 GB 时基本没有区别。"},
	    {"mode4", "并行转译（模式 4）"},
	    {"mode4.desc",
	     "由工作线程提前转译游戏的图形命令，渲染线程直接采用它们的结果，而不必自己转译"
	     "（KYTY_SPECULATE=4）：在帧率受渲染线程限制时更快。比关闭时多占用约 {0} GB "
	     "内存。如果游戏变慢或画面出错，请再关掉。"},
	    {"mode4.lowRam", "需要 {0} GB 或更多内存：在这台电脑上模拟器不会启用它。"},
	    {"mode4.fewCores", "需要性能核心上有 {0} 个逻辑处理器，这台电脑只有 {1} 个：模拟器不会启用它。"},
	    {"weave", "并行转译（编织）"},
	    {"weave.desc",
	     "由工作线程提前转译游戏的绘制，渲染线程再按原顺序把结果织回去："
	     "在帧率受渲染线程限制时更快。默认开启；比关闭时（KYTY_WEAVE=0）多占用约 {0} MB 内存，"
	     "并为渲染线程保留一个处理器核心。如果游戏变慢或画面出错，请关掉它。"},
	    {"weave.mode4", "附加参数打开了模式 4（KYTY_SPECULATE=4），而模拟器一次只运行两者中的一个。"},
	    {"weave.fewCores", "需要性能核心上有 {0} 个逻辑处理器，这台电脑只有 {1} 个：模拟器不会启用它。"},
	    {"weave.needs", "需要 {0}，而附加参数把它关掉了：模拟器不会启用它。"},
	    {"feedback", "反馈：issue #{0}"},

	    {"dialog.game", "游戏文件夹（eboot.bin、sce_sys）"},
	    {"dialog.zar", "打包为 ZArchive 的游戏文件夹"},
	    {"picker.up", "上一级"},
	    {"picker.choose", "选择此文件夹"},
	    {"picker.open", "打开"},
	    {"picker.home", "主目录"},
	    {"cheatsWindow", "作弊 - {0}"},
	    {"cheats.all", "全选"},
	    {"cheats.none", "全不选"},
	    {"ok", "确定"},
	    {"cancel", "取消"},
	    {"close", "关闭"},
	    {"cheats.unreadable", "无法读取作弊文件：\n{0}\n\n{1}"},
	    {"cheats.empty", "该文件中没有作弊项：\n{0}"},
	    {"cheats.changed", "窗口打开期间作弊文件被修改，未写入任何内容。"},
	    {"cheats.countChanged", "作弊项数量不一致，未写入任何内容。"},
	    {"cheats.verifyFailed", "写入后校验失败，已恢复备份。"},
	    {"error.title", "KytyPS5 启动器"},
	    {"error.start", "无法启动：\n{0}"},
	    {"run.terminal", "已在终端窗口中启动（{0}）。"},
	};
	return table;
}

const Table& Portuguese() {
	static const Table table {
	    {"output.1440", "1440p (DLSS / FSR 3)"},
	    {"output.1440NoUpscaler", "O 1440p precisa do DLSS ou do FSR 3 como upscaler; com o TAA do "
	                              "jogo a saída fica em 4K."},
	    {"render.capped1440",
	     "O 3D de Demon's Souls em {0}x{1} (no máximo 1440 com a saída 1440p)."},
	    {"render.raised1440", "O 3D de Demon's Souls em {0}x{1} (com a saída 1440p, no mínimo 720, "
	                          "ou 480 para o Ultra Desempenho)."},
	    {"summary.1440", "saída 1440p"},
	    {"button.desktop", "Adicionar ao menu de aplicativos"},
	    {"desktop.done", "O KytyPS5 está no menu de aplicativos agora ({0})."},
	    {"desktop.failed", "Não foi possível gravar a entrada do menu: {0}"},
	    {"app.subtitle", "PS5 Launcher For Linux"},
	    {"nav.play", "Jogar"},
	    {"nav.display", "Tela"},
	    {"nav.graphics", "Gráficos"},
	    {"nav.game", "Jogo"},
	    {"nav.shaders", "Shaders"},
	    {"nav.advanced", "Avançado"},
	    {"nav.experimental", "Experimental"},
	    {"nav.hint",
	     "No jogo: F8 alterna o painel de desempenho."},

	    {"play.choose", "Escolha o seu jogo"},
	    {"play.checks", "Verificações"},
	    {"play.gamebox", "Jogo"},
	    {"play.summary", "Configuração atual"},
	    {"button.folder", "Pasta…"},
	    {"button.zar", ".zar…"},
	    {"button.play", "JOGAR"},
	    {"button.precompile", "Pré-compilar shaders"},
	    {"button.hints", "Exportar dicas de shaders"},
	    {"button.logs", "Pasta de logs"},
	    {"button.readme", "README"},
	    {"button.root", "Pasta do emulador"},
	    {"button.cheats", "Escolher…"},
	    {"button.getdlss", "Baixar e compilar o DLSS…"},
	    {"game.none", "Nenhum jogo escolhido: escolha a pasta com eboot.bin e sce_sys (o dump do "
	                  "jogo) ou um arquivo .zar dela."},
	    {"game.bad", "Não é um jogo: não há sce_sys/param.json ali (um .zar precisa do "
	                 "kyty_shader_precompile ao lado do launcher)."},
	    {"game.loading", "Lendo o jogo…"},
	    {"game.ok", "{0} · {1} · versão {2}"},
	    {"gpu.ok", "{0} · {1} GB de memória de vídeo"},
	    {"gpu.okNoMemory", "{0}"},
	    {"gpu.none", "Nenhuma placa de vídeo Vulkan encontrada (o driver Vulkan está instalado?)"},
	    {"ram.ok", "{0} GB de RAM"},
	    {"ram.low", "{0} GB de RAM: feche outros programas ao jogar (o emulador usa cerca de 14 GB "
	                "ao carregar um save)"},
	    {"shaders.checking", "Shaders pré-compilados: verificando…"},
	    {"shaders.current", "Shaders pré-compilados para esta placa de vídeo"},
	    {"shaders.outdated", "Shaders: pré-compile de novo (só o que é novo é compilado)"},
	    {"shaders.outdatedAll", "Shaders: pré-compile de novo (desta vez todos, uma vez: uma tradução mais nova; os atuais funcionam até lá)"},
	    {"shaders.none", "Shaders ainda não pré-compilados: o jogo engasga na primeira vez que "
	                     "cada efeito aparece"},
	    {"shaders.unknown", "Shaders pré-compilados: desconhecido (inicie o jogo uma vez)"},
	    {"dlss.ok", "DLSS pronto (libkyty_dlss.so encontrada)"},
	    {"dlss.noRtx", "O DLSS precisa de uma placa NVIDIA RTX"},
	    {"dlss.noLibrary", "DLSS: baixe e compile o runtime uma vez (página Gráficos)"},
	    {"fsr.ok", "AMD FSR 3 pronto (embutido)"},
	    {"emulator.missing",
	     "Não há kyty_emulator ao lado do launcher (compile com ./build-linux.sh)"},

	    {"summary.window", "janela {0}"},
	    {"summary.fullscreen", "tela cheia {0}"},
	    {"summary.render", "3D {0}p"},
	    {"summary.taa", "TAA do jogo"},
	    {"summary.noAa", "sem anti-aliasing"},
	    {"summary.dlss", "DLSS"},
	    {"summary.fsr3", "FSR 3"},
	    {"summary.fsr", "geração de quadros FSR 3"},
	    {"summary.hd", "saída 1080p"},
	    {"summary.hdr", "HDR"},
	    {"summary.vsync", "VSync"},
	    {"summary.fps120", "até 120 fps"},
	    {"summary.options", "Opções"},
	    {"summary.presentDirect", "apresentação direta"},
	    {"summary.vrrFlips", "trocas VRR"},
	    {"summary.wideBars", "vídeos e menus em 16:9"},
	    {"summary.antilag", "Anti-Lag"},
	    {"summary.fps30", "trava em 30 fps"},
	    {"summary.mode4", "modo 4"},
	    {"summary.weaveOff", "trama desligada"},
	    {"summary.skipIntro", "vídeos de abertura pulados"},
	    {"summary.cardTextures", "texturas na placa"},
	    {"summary.extra", "opções extras"},
	    {"summary.mangohud", "MangoHud"},
	    {"summary.gamemode", "GameMode"},

	    {"display.title", "Tela"},
	    {"display.window", "Janela"},
	    {"display.rate", "Taxa de quadros"},
	    {"resolution", "Resolução"},
	    {"resolution.desc", "O tamanho da janela; em tela cheia, o modo da tela."},
	    {"ratio", "Proporção"},
	    {"ratio.desc", "21:9 e 32:9 mostram mais dos lados; o HUD mantém a forma."},
	    {"ratio.169", "16:9 (PS5)"},
	    {"widebars", "Vídeos e menus em 16:9 (barras pretas)"},
	    {"widebars.desc", "Com 21:9 ou 32:9: a abertura, os vídeos, a tela de título, as telas de carregamento "
	                      "e os menus em 16:9 com barras pretas nos lados, sem esticar (desligado: esticados na "
	                      "largura)."},
	    {"fullscreen", "Tela cheia"},
	    {"aspect", "Manter a proporção (barras pretas)"},
	    {"aspect.desc", "Em tela cheia numa tela de outro formato."},
	    {"hdr", "HDR"},
	    {"hdr.desc", "Precisa do HDR ligado nas configurações de tela do desktop (por exemplo KDE "
	                 "Plasma 6, GNOME 48 ou mais "
	                 "novo, ou gamescope) e de um driver Vulkan que o ofereça; senão, SDR."},
	    {"fps120", "Até 120 fps"},
	    {"fps120.desc", "Os quadros do próprio jogo acima de 60; os vídeos ficam em 60."},
	    {"vsync", "VSync"},
	    {"vsync.desc",
	     "Os quadros esperam a atualização da tela (Vulkan FIFO); telas VRR continuam se "
	     "adaptando. Desligado: "
	     "mailbox, que também não rasga a imagem, mas renderiza acima da taxa de atualização."},
	    {"lowlatency", "Baixa latência"},
	    {"lowlatency.desc", "Um quadro pronto espera a tela em vez de cerca de dois: a 60 Hz uns "
	                        "15-23 ms do quadro do jogo até "
	                        "a tela em vez de uns 30. Um quadro atrasado deixa de ser coberto, "
	                        "então o ritmo fica um pouco "
	                        "menos uniforme."},

	    {"graphics.title", "Gráficos"},
	    {"graphics.resolution", "Resolução e upscaling"},
	    {"graphics.preset", "Predefinição"},
	    {"graphics.models", "Texturas e modelos"},
	    {"graphics.shadows", "Sombras"},
	    {"graphics.effects", "Efeitos"},
	    {"graphics.camera", "Câmera"},
	    {"level.high", "Alto"},
	    {"level.low", "Baixo"},
	    {"unit.metres", "{0} m"},
	    {"detail.on", "Ligado"},
	    {"detail.off", "Desligado"},
	    {"graphics.fg", "Geração de quadros"},
	    {"render", "Altura de renderização 3D"},
	    {"render.desc", "O 3D de Demon's Souls em {0}x{1}; mais alto é mais nítido e exige mais da "
	                    "placa de vídeo."},
	    {"render.capped", "O 3D de Demon's Souls em {0}x{1} (no máximo 1080 com a saída 1080p)."},
	    {"render.raised", "O 3D de Demon's Souls em {0}x{1} (com a saída 4K do DLSS, no mínimo "
	                      "1080, ou 720 para o Ultra "
	                      "Performance)."},
	    {"render.native", "4K nativo"},
	    {"render.pro", "PS5 Pro"},
	    {"render.ps5", "PS5"},
	    {"upscaler", "Upscaler"},
	    {"upscaler.game", "Jogo (PS5)"},
	    {"upscaler.dlss", "DLSS (caminho do PS5 Pro)"},
	    {"upscaler.fsr", "FSR 3 (caminho do PS5 Pro)"},
	    {"upscaler.fsrNote", "AMD FSR 3 no lugar do upscaler do PS5 Pro da Sony, em qualquer placa "
	                         "de vídeo (embutido, nada "
	                         "a baixar): mais nítido que o esticado do jogo. Cada altura mostra o "
	                         "modo em que roda com a saída "
	                         "escolhida."},
	    {"upscaler.fsr4", "FSR 4 (caminho do PS5 Pro, AMD Radeon)"},
	    {"upscaler.fsr4Note", "AMD FSR 4 (4.1.2) no lugar do upscaler do PS5 Pro da Sony, com as próprias DLLs da AMD "
	                          "rodando nativamente (ffx-vk-linux): a série RX 6000 e mais novas. Se não puder iniciar, o "
	                          "emulador diz o porquê no log e usa o FSR 3."},
	    {"upscaler.fsr4Missing", "O FSR 4 precisa da libffx_vk_linux.so e das DLLs amd_fidelityfx_loader_vk.dll e "
	                             "amd_fidelityfx_upscaler_vk.dll da AMD (FSR SDK 2.4) na pasta fsr4 do emulador: o "
	                             "get-fsr4-linux.sh (Runtime do FSR 4, abaixo) compila a primeira e baixa as outras. "
	                             "Até lá roda o FSR 3."},
	    {"upscaler.fsr4NoAmd", "O FSR 4 é para placas AMD Radeon; aqui roda o FSR 3."},
	    {"upscaler.fsr4Model", "Modelo do FSR 4"},
	    {"upscaler.fsr4ModelStandard", "Padrão"},
	    {"upscaler.fsr4ModelLite", "Lite (leve)"},
	    {"upscaler.fsr4ModelNote", "Lite é o modelo menor do FSR 4, o que a AMD dá às GPUs integradas: mais rápido, com "
	                               "uma imagem própria. O Padrão, o modelo da própria placa, vem escolhido."},
	    {"fsr.native", "AA nativo"},
	    {"upscaler.off", "Desligado (sem anti-aliasing)"},
	    {"upscaler.offNote", "Demon's Souls sem o seu anti-aliasing (TAA) e sem o tremor de câmera "
	                         "que vem com ele: imagem mais nítida e estável, com bordas serrilhadas e "
	                         "cintilação em detalhes finos. O 3D na altura de renderização abaixo, "
	                         "esticado até a saída como o jogo faz."},
	    {"upscaler.ok", "DLSS no lugar do upscaler do PS5 Pro da Sony: mais nítido que o esticado "
	                    "do jogo. Cada altura mostra o "
	                    "modo do DLSS em que roda com a saída escolhida."},
	    {"upscaler.noRtx",
	     "O DLSS precisa de uma placa NVIDIA RTX: aqui o TAA do próprio jogo faz a imagem."},
	    {"upscaler.noLibrary",
	     "O DLSS precisa do runtime: Baixar e compilar o DLSS, em Geração de quadros (uma vez)."},
	    {"output", "Saída do jogo"},
	    {"output.auto", "Automático"},
	    {"output.4k", "4K (PS5)"},
	    {"output.1080", "1080p"},
	    {"output.autoNow", "Automático: 1080p para uma janela 16:9 (em tela cheia, a tela) de no "
	                       "máximo 1080 linhas, 4K nos "
	                       "outros casos. Aqui: {0}."},
	    {"output.desc", "1080p: o layout HD do jogo, efeitos e HUD em 1920x1080; menos trabalho "
	                    "para a placa de vídeo. Com DLSS, o DLSS faz a imagem 1080p a partir do 3D "
	                    "(para telas 1080p). 1440p: o DLSS ou o FSR 3 faz uma imagem 2560x1440 "
	                    "(para telas 1440p), com o HUD do layout HD ampliado para ela."},
	    {"dlssmodel", "Modelo do DLSS"},
	    {"dlssmodel.auto", "Automático"},
	    {"dlssmodel.k", "Transformer (preset K)"},
	    {"dlssmodel.e", "CNN (preset E)"},
	    {"dlssmodel.m", "Transformer 2 (preset M, DLSS 4.5)"},
	    {"dlssmodel.l", "Transformer 2, mais nítido (preset L, DLSS 4.5)"},
	    {"dlssmodel.desc",
	     "Com DLSS: Automático deixa o modelo para a versão do DLSS. Transformer é o modelo mais "
	     "novo e "
	     "nítido; CNN o antigo, mais leve nas RTX 20 e 30, onde o transformer custa mais."},
	    {"sharpen", "Nitidez"},
	    {"sharpen.off", "Desligada"},
	    {"sharpen.desc",
	     "Com DLSS ou FSR 3: aumenta a nitidez da imagem do upscaler (RCAS). No DLSS vem desligada: o "
	     "TAA do próprio jogo aumenta a nitidez da imagem, o DLSS não, então os detalhes finos parecem "
	     "mais suaves. No FSR 3 vem em 60%, a nitidez dele mesmo. Cada upscaler guarda a sua. Níveis "
	     "mais altos podem mostrar halos nas bordas."},
	    {"dlss.dlaa", "DLAA"},
	    {"dlss.ultraquality", "Ultraqualidade"},
	    {"dlss.quality", "Qualidade"},
	    {"dlss.balanced", "Equilibrado"},
	    {"dlss.performance", "Desempenho"},
	    {"dlss.ultra", "Ultra Desempenho"},
	    {"quality", "Predefinição gráfica"},
	    {"quality.ultra", "Ultra"},
	    {"quality.high", "Alta"},
	    {"quality.medium", "Média"},
	    {"quality.low", "Baixa"},
	    {"quality.lowest", "Mínima"},
	    {"quality.desc", "Todas as opções abaixo de uma vez. Ultra: tudo como no próprio jogo. Alta: igual, com texturas em 1024; é a padrão com 12 GB de memória de vídeo ou menos. Média: também sombras do sol até 125 m, partículas baixas. Baixa: texturas em 512, sombras do sol até 60 m, detalhe distante em 720, sem sombras de lâmpadas nem ambientes, sem decalques (sangue, marcas de queimado). Mínima: como a Baixa, com detalhe distante em 480. A Média e cada nível abaixo dela são mais rápidos, seja o limite o processador ou a placa de vídeo. Personalizada: o que você definir abaixo."},
	    {"quality.custom", "Personalizada"},
	    {"textures", "Resolução das texturas"},
	    {"textures.desc", "O tamanho das texturas grandes do jogo, por lado. A maioria é 2048 no tamanho original; as poucas maiores diminuem na mesma proporção. Menor fica mais suave de perto. No Pátio Interno, 512 usou cerca de 4,7 GB a menos na placa e 1,9 GB a menos de RAM que 2048 (no Windows). Com 12 GB de memória de vídeo ou menos, o padrão é 1024; com 2048 o jogo pode ficar lento."},
	    {"textures.full", "Texturas em 2048 podem causar engasgos nesta placa\n\nElas podem encher todos os {0} GB de memória dela. 1024 foi escolhido porque deixa folga e fica muito parecido."},
	    {"warning.accept", "Usar 2048 mesmo assim"},
	    {"sunshadows", "Distância das sombras do sol"},
	    {"sunshadows.desc", "Até que distância o sol ainda projeta sombras; no próprio jogo, 250 m. Quanto menor, mais rápido."},
	    {"lampshadows", "Sombras de tochas e lâmpadas"},
	    {"lampshadows.desc", "Sombras de outras luzes que não o sol. Desligar é mais rápido, mas essas luzes atravessam paredes e objetos, e alguns lugares ficam mais claros."},
	    {"ambientshadows", "Sombras ambientes"},
	    {"ambientshadows.desc", "Sombras suaves de personagens e objetos fora da luz direta. Desligar é mais rápido."},
	    {"distance", "Detalhe distante"},
	    {"distance.desc", "A altura de imagem para a qual o jogo escolhe os modelos; no próprio jogo, 1080. Menor é mais rápido, mas modelos mais simples aparecem mais perto: degraus e lanternas perdem partes, e ao andar dá para ver os modelos mudarem."},
	    {"decals", "Decalques"},
	    {"decals.desc", "Sangue, marcas de queimado e sujeira sobre as superfícies. Desligar é mais rápido."},
	    {"particles", "Partículas"},
	    {"particles.desc", "A nitidez do fogo, da fumaça e da poeira. Alto: o jogo a reduz sozinho em cenas cheias. Baixo: sempre baixa, e mais rápido."},
	    {"reflections", "Reflexos da tela"},
	    {"reflections.desc", "O que está na tela, refletido em superfícies molhadas ou polidas. Desligar é um pouco mais rápido; os reflexos mais simples do jogo ficam."},
	    {"bloom", "Brilho difuso"},
	    {"bloom.desc", "O halo em volta do fogo e das luzes fortes. Questão de gosto: sem diferença clara de velocidade."},
	    {"depthoffield", "Profundidade de campo"},
	    {"depthoffield.desc", "Desfoque do que está muito perto ou longe. Questão de gosto: sem diferença clara de velocidade."},
	    {"motionblur", "Desfoque de movimento"},
	    {"motionblur.desc", "Desfoque quando a câmera ou um personagem se move rápido. Desligado: nenhum. Ligado: conforme as opções do próprio jogo."},
	    {"filmgrain", "Granulação de filme"},
	    {"filmgrain.desc", "Ruído fino sobre a imagem, como em filme. Desligado: nenhum. Ligado: conforme as opções e as cenas do próprio jogo, o que pode ser nenhum. Sem diferença de velocidade."},
	    {"framegen", "Geração de quadros DLSS"},
	    {"framegen.off", "Desligada"},
	    {"framegen.ok",
	     "NVIDIA RTX 40 ou mais nova (3x ou mais: RTX 50). Quadros mostrados = quadros do jogo x o "
	     "multiplicador; com VSync ficam limitados à taxa da tela (uma tela de 60 Hz em 2x roda o "
	     "jogo a 30 "
	     "fps)."},
	    {"framegen.noRtx", "Precisa de uma placa NVIDIA RTX 40 ou mais nova."},
	    {"framegen.noLibrary",
	     "Precisa do runtime do DLSS: Baixar e compilar o DLSS, abaixo (uma vez)."},
	    {"dlssruntime", "Runtime do DLSS"},
	    {"dlssruntime.desc",
	     "Roda o get-dlss-linux.sh num terminal: baixa o SDK do DLSS da NVIDIA e compila a "
	     "libkyty_dlss.so ao lado do emulador. Se faltar git ou um compilador C++, ele oferece "
	     "instalar "
	     "(y/N e depois a sua senha). Nada da NVIDIA vem com o emulador."},
	    {"dlssruntime.found", "encontrado em {0}"},
	    {"dlssruntime.none", "ainda não compilado"},
	    {"dlssruntime.noScript", "o get-dlss-linux.sh não está ao lado do launcher"},
	    {"button.getfsr4", "Baixar e compilar o FSR 4…"},
	    {"fsr4runtime", "Runtime do FSR 4"},
	    {"fsr4runtime.desc",
	     "Roda o get-fsr4-linux.sh num terminal: compila a libffx_vk_linux.so do ffx-vk-linux neste PC e baixa as duas "
	     "DLLs do FSR SDK 2.4 da AMD (cerca de 36 MB) do GitHub da AMD, ambas na pasta fsr4 do emulador. Precisa de "
	     "git, cmake, um compilador C++ e dos pacotes de desenvolvimento que ele lista quando faltam. Nada da AMD vem "
	     "com o emulador. (Num checkout do código-fonte só compila a biblioteca.)"},
	    {"fsr4runtime.found", "encontrado em {0}"},
	    {"fsr4runtime.none", "ainda não compilado"},
	    {"fsr4runtime.noScript", "o get-fsr4-linux.sh não está ao lado do launcher"},
	    {"fsr", "Geração de quadros AMD FSR 3 (2x, qualquer placa de vídeo; no lugar da geração de quadros DLSS)"},
	    {"fsr.desc", "Um quadro gerado entre dois do jogo, a partir da profundidade e do "
	                 "movimento. Com VSync os quadros "
	                 "mostrados ficam limitados à taxa da tela."},

	    {"game.title", "Jogo"},
	    {"game.console", "Console"},
	    {"game.controller", "Controle"},
	    {"keyboardprompts", "Ícones de teclado e mouse"},
	    {"keyboardcontrols", "Controles de teclado"},
	    {"keyboardcontrols.edit", "Editar controles…"},
	    {"keyboardcontrols.desc", "Reatribua teclas e botões do mouse, veja os rótulos correspondentes e ajuste a sensibilidade do mouse. As mudanças valem ao clicar em Jogar, com os ícones de teclado ativados."},
	    {"keyboardprompts.desc", "Ícones de teclas em inglês (opcional), aplicados ao clicar em Jogar. Ao desativar, os ícones originais voltam no próximo Jogar. Usa seus controles editados nesta execução e gera os ícones correspondentes. Padrão: E interagir, Espaço esquivar/voltar, R item, F duas mãos, Shift/Ctrl ações da esquerda, botões esquerdo/direito do mouse atacam, botão do meio fixa o alvo, X pressiona o analógico esquerdo, WASD move, setas no direcional, Esc menu, Tab/Backspace touchpad. Pressione F7 para capturar/liberar o mouse e controlar a câmera. Desativar também interrompe a aplicação desses controles; seus controles salvos não mudam. Os rótulos fixos também aparecem com um controle. Requer uma pasta de jogo PPSA01341 v1.07 extraída."},
	    {"kbd.title", "Controles de teclado e mouse"},
	    {"kbd.intro", "Clique em uma ação e pressione uma tecla ou botão do mouse. Atribuir uma entrada já usada por outra ação troca as duas. F7 captura/libera o mouse no jogo; F7, F8, F11 e Pause não podem ser reatribuídas."},
	    {"kbd.status", "As mudanças valem no próximo Jogar, com os ícones correspondentes, quando a opção de ícones está ativada."},
	    {"kbd.sensitivity", "Sensibilidade do mouse (0,1–5; em branco mantém a atual)"},
	    {"kbd.stop", "Parar captura"},
	    {"kbd.reset", "Restaurar padrão"},
	    {"kbd.save", "Salvar"},
	    {"kbd.press", "Pressione uma entrada…"},
	    {"kbd.capture", "Pressione uma tecla, botão do mouse ou a roda. Use Parar captura para cancelar."},
	    {"kbd.updated", "Controle atualizado. Salve para mantê-lo."},
	    {"kbd.swapped", "Trocado com {0}"},
	    {"kbd.resetdone", "Layout padrão restaurado no editor. Salve para mantê-lo."},
	    {"kbd.repair", " Você pode corrigi-lo aqui ou restaurar o padrão."},
	    {"kbd.saveerror", "Não foi possível salvar o layout: {0}"},
	    {"kbd.nopreview", "Não foi possível desenhar os rótulos das teclas: {0}"},
	    {"kbd.action.0", "Interagir / confirmar"},
	    {"kbd.action.1", "Esquivar / voltar"},
	    {"kbd.action.2", "Usar item"},
	    {"kbd.action.3", "Arma de duas mãos"},
	    {"kbd.action.4", "Defender / ataque esquerdo"},
	    {"kbd.action.5", "Aparar / ataque forte esquerdo"},
	    {"kbd.action.6", "Pressionar analógico esquerdo"},
	    {"kbd.action.7", "Atacar"},
	    {"kbd.action.8", "Ataque forte"},
	    {"kbd.action.9", "Fixar alvo"},
	    {"kbd.action.10", "Menu"},
	    {"kbd.action.11", "Trocar magia"},
	    {"kbd.action.12", "Trocar item"},
	    {"kbd.action.13", "Trocar arma esquerda"},
	    {"kbd.action.14", "Trocar arma direita"},
	    {"kbd.action.15", "Touchpad / esquerda"},
	    {"kbd.action.16", "Touchpad direita"},
	    {"kbd.action.17", "Andar para frente"},
	    {"kbd.action.18", "Andar para trás"},
	    {"kbd.action.19", "Andar para a esquerda"},
	    {"kbd.action.20", "Andar para a direita"},
	    {"game.cheats", "Cheats"},
	    {"language", "Idioma do console"},
	    {"language.desc",
	     "O idioma informado ao jogo; ele decide quais textos e vozes o jogo tem."},
	    {"audiooutput", "Saída de áudio"},
	    {"audiooutput.tv", "TV"},
	    {"audiooutput.headphones", "Fones de ouvido"},
	    {"audiooutput.amplifier", "Amplificador AV"},
	    {"audiooutput.soundbar", "Soundbar"},
	    {"audiooutput.desc", "Para onde o jogo é informado que o som vai, como num PS5. O jogo mixa o som "
	                         "para isso e mostra em Configurações > Som."},
	    {"skipintro", "Pular os vídeos de abertura"},
	    {"skipintro.desc", "Vai direto para a tela de título, pulando os logotipos de inicialização e a "
	                       "cinemática de abertura."},
	    {"skipintro.set", "{0}={1} está definido nas opções extras ou no ambiente em que o launcher foi iniciado, e o "
	                      "jogo recebe esse valor."},
	    {"cheats", "Cheats"},
	    {"cheats.desc", "_Patches/<title id>.json (estilo GoldHEN): o emulador aplica os cheats "
	                    "deixados ligados nele."},
	    {"cheats.count", "{0} de {1} ligados"},
	    {"cheats.noFile", "Não há arquivo de cheats para este jogo"},
	    {"cheats.noGame", "Escolha o jogo primeiro"},

	    {"shaders.title", "Shaders"},
	    {"shaders.precompile", "Pré-compilar"},
	    {"shaders.share", "Compartilhar"},
	    {"duration.minutes", "cerca de {0} minutos"},
	    {"duration.hours", "cerca de {0} horas"},
	    {"precompile.desc",
	     "Roda o precompile-linux.sh num terminal: compila uma vez todos os shaders do jogo para "
	     "esta placa "
	     "de vídeo, {0} neste PC com o processador no máximo. Fechar a janela para; a próxima vez "
	     "continua. Precisa de novo depois de atualizar o driver de vídeo."},
	    {"precompile.quick",
	     "Rápido: só os shaders como o jogo gravado os usou (cerca de metade do tempo)"},
	    {"ecores",
	     "Pré-compilar só nos núcleos de eficiência (mais lento, o PC continua responsivo)"},
	    {"ecores.none", "Este processador tem um só tipo de núcleo."},
	    {"hints.desc", "Os shaders que o seu jogo gravou, sem o código do jogo, como "
	                   "my-hints-<jogo>.hints: anexado a uma "
	                   "issue no GitHub, os próximos pacotes os pré-compilam para todos."},

	    {"advanced.title", "Avançado"},
	    {"advanced.stability", "Painel e estabilidade"},
	    {"advanced.launcher", "Launcher"},
	    {"hud", "Painel de desempenho"},
	    {"hud.off", "Desligado"},
	    {"hud.rate", "Taxa de quadros"},
	    {"hud.detailed", "Detalhado"},
	    {"hud.desc", "No canto superior direito da imagem: taxa e tempos de quadro; Detalhado "
	                 "acrescenta placa de vídeo, "
	                 "processador e memória. F8 no jogo alterna."},
	    {"mangohud", "MangoHud"},
	    {"mangohud.desc", "O painel do MangoHud (taxa de quadros, uso do processador e da placa de "
	                      "vídeo, temperaturas, "
	                      "consumo) sobre o jogo."},
	    {"mangohud.missing",
	     "O MangoHud não está instalado (pacote mangohud da sua distribuição)."},
	    {"gamemode", "GameMode"},
	    {"gamemode.desc", "Executa o jogo pelo GameMode (gamemoderun): o sistema usa suas configurações de "
	                      "desempenho (governador do processador, prioridades) enquanto o jogo roda."},
	    {"gamemode.missing",
	     "O GameMode não está instalado (pacote gamemode da sua distribuição)."},
	    {"safegpu", "Modo GPU seguro"},
	    {"safegpu.desc", "Evita os travamentos que vêm da placa de vídeo parar ('device lost', "
	                     "tela preta enquanto o driver se "
	                     "recupera): o trabalho de computação do jogo roda um passo após o outro. "
	                     "Cerca de 37% menos quadros. "
	                     "Deixe desligado se o jogo roda sem esses travamentos."},
	    {"uilang", "Idioma do launcher"},
	    {"uilang.auto", "Automático"},
	    {"uiscale", "Tamanho da interface"},
	    {"uiscale.auto", "Automático"},
	    {"terminal", "Terminal"},
	    {"terminal.auto", "Automático"},
	    {"terminal.desc",
	     "A janela onde rodam o log do jogo, a pré-compilação e a compilação do DLSS."},
	    {"terminal.none",
	     "Nenhum programa de terminal encontrado: o jogo inicia sem a janela de log (o log vai "
	     "para a pasta "
	     "de logs), e a pré-compilação e a compilação do DLSS não podem ser iniciadas daqui."},
	    {"credit", "As configurações seguem o launcher do Windows (launcher-windows)."},
	    {"advanced.gpu", "Placa de vídeo"},
	    {"gpu", "Placa de vídeo a usar"},
	    {"gpu.auto", "Automático"},
	    {"gpu.desc", "Para PCs com mais de uma placa de vídeo: o jogo e a pré-compilação usam a "
	                 "escolhida. Automático pega a "
	                 "primeira placa dedicada. Depois de mudar, pré-compile os shaders de novo "
	                 "(página Shaders)."},
	    {"advanced.extra", "Opções extras"},
	    {"extra", "Opções extras"},
	    {"extra.desc", "Somadas ao início do jogo: KEY=VALOR define uma chave do emulador "
	                   "(KYTY_...; KEY= desliga uma) e "
	                   "substitui a do launcher; um --opção valor vai para a linha de comando do "
	                   "emulador. \"Aspas duplas\" "
	                   "mantêm espaços. Se o jogo deixar de iniciar, limpe esta caixa."},

	    {"experimental.title", "Experimental"},
	    {"experimental.intro", "Opções ainda em teste. Podem ajudar em alguns PCs e piorar em "
	                           "outros: ligue uma, jogue um "
	                           "pouco e desligue de novo se não ajudar. Um comentário na issue "
	                           "indicada (o que você viu, com a "
	                           "sua placa de vídeo e tela) ajuda a decidir o que vira padrão."},
	    {"experimental.display", "Tela"},
	    {"experimental.amd", "Placas de vídeo AMD"},
	    {"experimental.framerate", "Taxa de quadros"},
	    {"experimental.translation", "Tradução de comandos"},
	    {"fps30", "Travar em 30 fps (PCs mais lentos)"},
	    {"fps30.desc", "O jogo roda a 30 fps estáveis (como o modo cinema do PS5) em vez de até "
	                   "60: metade do trabalho para "
	                   "o processador e a placa de vídeo, tempos de quadro uniformes e a mesma "
	                   "velocidade de jogo. Para PCs "
	                   "que oscilam entre 30 e 60; com geração de quadros 2x mostra 60. Vídeos e "
	                   "menus ficam em 60. Mais "
	                   "suave em telas de 60 Hz e 120 Hz ou com VRR. Substitui \"Até 120 fps\"."},
	    {"vrrflips", "Quadros trocados quando prontos (telas VRR)"},
	    {"vrrflips.desc",
	     "Para telas com G-SYNC, FreeSync ou VRR ligado: cada quadro vai para a tela assim que fica "
	     "pronto, em vez de no ritmo de 60 Hz do jogo, e abaixo de 60 fps o movimento fica regular. "
	     "Uma tela sem VRR mostra cada quadro na próxima atualização, como antes."},
	    {"presentdirect", "Apresentação direta (telas VRR)"},
	    {"presentdirect.desc",
	     "Cada quadro vai para a tela assim que fica pronto, em vez de passar pela thread de "
	     "apresentação que mantém o VSync uniforme. Em algumas telas o VRR só engata assim. Use "
	     "com o "
	     "VSync desligado; sem VRR o ritmo dos quadros pode ficar menos uniforme."},
	    {"antilag", "AMD Anti-Lag"},
	    {"antilag.desc", "O driver da AMD sincroniza os quadros do jogo para cortar ainda mais o "
	                     "atraso dos comandos, além da "
	                     "Baixa latência (que ele também liga). Testado no Linux; sem suporte do "
	                     "driver, só a Baixa latência "
	                     "funciona."},
	    {"antilag.notAmd", "Só placas AMD Radeon."},
	    {"experimental.memory", "Memória de vídeo"},
	    {"cardtextures", "Manter as texturas na placa"},
	    {"cardtextures.desc",
	     "Para placas de vídeo com 12 GB ou menos. Desligado: quando metade da memória da placa está em uso, as novas "
	     "texturas podem ir para a memória do PC, que a placa lê devagar. Ligado: elas ficam na placa enquanto há espaço; "
	     "com a placa cheia, o jogo pode ficar mais lento. De 9 a 13% mais rápido no nosso teste, uma Radeon limitada a "
	     "8 GB. Não testado em placas NVIDIA. Com mais de 12 GB quase não faz diferença."},
	    {"mode4", "Tradução paralela (modo 4)"},
	    {"mode4.desc",
	     "Threads de trabalho traduzem os comandos gráficos do jogo antes da thread de renderização, que "
	     "usa o trabalho delas em vez de traduzir ela mesma (KYTY_SPECULATE=4): mais rápido quando a "
	     "thread de renderização limita a taxa de quadros. Usa cerca de {0} GB a mais de memória do que "
	     "desligada. Se o jogo ficar pior ou mostrar algo errado, desligue de novo."},
	    {"mode4.lowRam", "Precisa de {0} GB de memória ou mais: neste PC o emulador não a usaria."},
	    {"mode4.fewCores",
	     "Precisa de {0} CPUs lógicas nos núcleos de desempenho, e este PC tem {1}: o emulador não a "
	     "usaria."},
	    {"weave", "Tradução paralela (trama)"},
	    {"weave.desc",
	     "Threads de trabalho traduzem antes os desenhos do jogo, e a thread de renderização entrelaça o "
	     "trabalho delas de volta na ordem: mais rápido quando a thread de renderização limita a taxa de "
	     "quadros. Ligada por padrão; usa cerca de {0} MB a mais de memória do que desligada "
	     "(KYTY_WEAVE=0) e reserva um núcleo do processador para a thread de renderização. Se o jogo "
	     "ficar pior ou mostrar algo errado, desligue-a."},
	    {"weave.mode4",
	     "As opções extras ligam o modo 4 (KYTY_SPECULATE=4), e o emulador usa um dos dois de cada vez."},
	    {"weave.fewCores",
	     "Precisa de {0} CPUs lógicas nos núcleos de desempenho, e este PC tem {1}: o emulador não a "
	     "usaria."},
	    {"weave.needs", "Precisa de {0}, que as opções extras desligam: o emulador não a usaria."},
	    {"feedback", "Comentários: issue #{0}"},

	    {"dialog.game", "A pasta do jogo (eboot.bin, sce_sys)"},
	    {"dialog.zar", "A pasta do jogo compactada num ZArchive"},
	    {"picker.up", "Subir"},
	    {"picker.choose", "Escolher esta pasta"},
	    {"picker.open", "Abrir"},
	    {"picker.home", "Pasta pessoal"},
	    {"cheatsWindow", "Cheats - {0}"},
	    {"cheats.all", "Marcar todos"},
	    {"cheats.none", "Desmarcar todos"},
	    {"ok", "OK"},
	    {"cancel", "Cancelar"},
	    {"close", "Fechar"},
	    {"cheats.unreadable", "O arquivo de cheats não pode ser lido:\n{0}\n\n{1}"},
	    {"cheats.empty", "Esse arquivo não tem cheats:\n{0}"},
	    {"cheats.changed",
	     "O arquivo de cheats mudou enquanto a janela estava aberta; nada foi gravado."},
	    {"cheats.countChanged", "O número de cheats não confere; nada foi gravado."},
	    {"cheats.verifyFailed", "Não foi possível conferir a gravação; o backup foi restaurado."},
	    {"error.title", "Launcher do KytyPS5"},
	    {"error.start", "Não foi possível iniciar:\n{0}"},
	    {"run.terminal", "Iniciado numa janela de terminal ({0})."},
	};
	return table;
}

// rigeri1's Russian texts of the Windows launcher (launcher-windows/Strings.cs, KeyboardControlsWindow.cs) wherever the
// English is the same; the Linux launcher's own texts written after them.
const Table& Russian() {
	static const Table table {
	    {"output.1440", "1440p (DLSS / FSR 3)"},
	    {"output.1440NoUpscaler",
	     "Для 1440p нужен апскейлер DLSS или FSR 3; с TAA игры вывод остаётся 4K."},
	    {"render.capped1440", "3D Demon's Souls в {0}x{1} (не выше 1440 при выводе 1440p)."},
	    {"render.raised1440",
	     "3D Demon's Souls в {0}x{1} (при выводе 1440p — не ниже 720 или 480 для Ultra "
	     "Performance)."},
	    {"summary.1440", "вывод 1440p"},
	    {"button.desktop", "Добавить в меню приложений"},
	    {"desktop.done", "KytyPS5 теперь в меню приложений ({0})."},
	    {"desktop.failed", "Не удалось записать пункт меню: {0}"},
	    {"app.subtitle", "Эмулятор PS5 для Linux"},
	    {"nav.play", "Играть"},
	    {"nav.display", "Экран"},
	    {"nav.graphics", "Графика"},
	    {"nav.game", "Игра"},
	    {"nav.shaders", "Шейдеры"},
	    {"nav.advanced", "Дополнительно"},
	    {"nav.experimental", "Экспериментально"},
	    {"nav.hint", "В игре: F8 переключает оверлей производительности."},

	    {"play.choose", "Выберите игру"},
	    {"play.checks", "Проверки"},
	    {"play.gamebox", "Игра"},
	    {"play.summary", "Текущие настройки"},
	    {"button.folder", "Папка…"},
	    {"button.zar", ".zar…"},
	    {"button.play", "ИГРАТЬ"},
	    {"button.precompile", "Прекомпилировать шейдеры"},
	    {"button.hints", "Экспорт подсказок шейдеров"},
	    {"button.logs", "Папка логов"},
	    {"button.readme", "README"},
	    {"button.root", "Папка эмулятора"},
	    {"button.cheats", "Выбрать…"},
	    {"button.getdlss", "Скачать и собрать DLSS…"},
	    {"game.none",
	     "Игра не выбрана: укажите папку с eboot.bin и sce_sys (дамп игры) или её архив .zar."},
	    {"game.bad",
	     "Это не игра: там нет sce_sys/param.json (для .zar рядом с лаунчером нужен "
	     "kyty_shader_precompile)."},
	    {"game.loading", "Чтение игры…"},
	    {"game.ok", "{0} · {1} · версия {2}"},
	    {"gpu.ok", "{0} · {1} ГБ видеопамяти"},
	    {"gpu.okNoMemory", "{0}"},
	    {"gpu.none", "Видеокарта с Vulkan не найдена (установлен ли её драйвер Vulkan?)"},
	    {"ram.ok", "{0} ГБ ОЗУ"},
	    {"ram.low",
	     "{0} ГБ ОЗУ: закрывайте другие программы на время игры (при загрузке сохранения эмулятор "
	     "занимает около 14 ГБ)"},
	    {"shaders.checking", "Прекомпилированные шейдеры: проверка…"},
	    {"shaders.current", "Шейдеры прекомпилированы для этой видеокарты"},
	    {"shaders.outdated",
	     "Шейдеры: нужна повторная прекомпиляция (скомпилируются только новые)"},
	    {"shaders.outdatedAll",
	     "Шейдеры: нужна повторная прекомпиляция (на этот раз все, один раз: новый перевод "
	     "шейдеров; текущие пока работают)"},
	    {"shaders.none",
	     "Шейдеры ещё не прекомпилированы: игра будет подтормаживать при первом появлении каждого "
	     "эффекта"},
	    {"shaders.unknown", "Прекомпилированные шейдеры: неизвестно (запустите игру один раз)"},
	    {"dlss.ok", "DLSS готов (найден libkyty_dlss.so)"},
	    {"dlss.noRtx", "Для DLSS нужна видеокарта NVIDIA RTX"},
	    {"dlss.noLibrary", "DLSS: один раз скачайте и соберите его рантайм (страница «Графика»)"},
	    {"fsr.ok", "AMD FSR 3 готов (встроен)"},
	    {"emulator.missing",
	     "Рядом с лаунчером нет kyty_emulator (соберите его: ./build-linux.sh)"},

	    {"summary.window", "окно {0}"},
	    {"summary.fullscreen", "полный экран {0}"},
	    {"summary.render", "3D {0}p"},
	    {"summary.taa", "TAA игры"},
	    {"summary.noAa", "без сглаживания"},
	    {"summary.dlss", "DLSS"},
	    {"summary.fsr3", "FSR 3"},
	    {"summary.fsr", "генерация кадров FSR 3"},
	    {"summary.hd", "вывод 1080p"},
	    {"summary.hdr", "HDR"},
	    {"summary.vsync", "VSync"},
	    {"summary.fps120", "до 120 fps"},
	    {"summary.options", "Параметры"},
	    {"summary.presentDirect", "прямой вывод"},
	    {"summary.vrrFlips", "VRR-переключения"},
	    {"summary.wideBars", "ролики и меню в 16:9"},
	    {"summary.antilag", "Anti-Lag"},
	    {"summary.fps30", "ограничение 30 fps"},
	    {"summary.mode4", "режим 4"},
	    {"summary.weaveOff", "weave выключен"},
	    {"summary.skipIntro", "заставки при запуске пропущены"},
	    {"summary.cardTextures", "текстуры на видеокарте"},
	    {"summary.extra", "дополнительные параметры"},
	    {"summary.mangohud", "MangoHud"},
	    {"summary.gamemode", "GameMode"},

	    {"display.title", "Экран"},
	    {"display.window", "Окно"},
	    {"display.rate", "Частота кадров"},
	    {"resolution", "Разрешение"},
	    {"resolution.desc", "Размер окна; в полноэкранном режиме — режим экрана."},
	    {"ratio", "Соотношение сторон"},
	    {"ratio.desc", "21:9 и 32:9 показывают больше по сторонам; HUD сохраняет форму."},
	    {"ratio.169", "16:9 (PS5)"},
	    {"widebars", "Ролики и меню в 16:9 (чёрные полосы)"},
	    {"widebars.desc",
	     "При 21:9 или 32:9: вступление, ролики, титульный экран, экраны загрузки и меню — в 16:9 "
	     "с чёрными полосами по бокам, без растяжения (выкл.: растянуты на всю ширину)."},
	    {"fullscreen", "Полный экран"},
	    {"aspect", "Сохранять соотношение сторон (чёрные полосы)"},
	    {"aspect.desc", "В полноэкранном режиме на экране другой формы."},
	    {"hdr", "HDR"},
	    {"hdr.desc",
	     "Нужен HDR, включённый в настройках экрана рабочего стола (например, KDE Plasma 6, GNOME "
	     "48 или новее либо gamescope), и драйвер Vulkan с его поддержкой; иначе будет SDR."},
	    {"fps120", "До 120 fps"},
	    {"fps120.desc", "Собственные кадры игры сверх 60; ролики остаются в 60."},
	    {"vsync", "VSync"},
	    {"vsync.desc",
	     "Кадры ждут обновления экрана (Vulkan FIFO); экраны с VRR продолжают подстраивать "
	     "частоту. Выкл.: mailbox — тоже без разрывов, но кадры рендерятся и сверх частоты "
	     "обновления."},
	    {"lowlatency", "Низкая задержка"},
	    {"lowlatency.desc",
	     "Один готовый кадр ждёт экран вместо примерно двух: при 60 Гц около 15–23 мс от кадра "
	     "игры до экрана вместо примерно 30. Опоздавший кадр при этом больше не маскируется, "
	     "поэтому ритм чуть менее ровный."},

	    {"graphics.title", "Графика"},
	    {"graphics.resolution", "Разрешение и апскейл"},
	    {"graphics.preset", "Пресет"},
	    {"graphics.models", "Текстуры и модели"},
	    {"graphics.shadows", "Тени"},
	    {"graphics.effects", "Эффекты"},
	    {"graphics.camera", "Камера"},
	    {"level.high", "Высоко"},
	    {"level.low", "Низко"},
	    {"unit.metres", "{0} м"},
	    {"detail.on", "Вкл."},
	    {"detail.off", "Выкл."},
	    {"graphics.fg", "Генерация кадров"},
	    {"render", "Разрешение 3D-рендера"},
	    {"render.desc", "3D Demon's Souls в {0}x{1}; выше — чётче и требовательнее к видеокарте."},
	    {"render.capped", "3D Demon's Souls в {0}x{1} (не выше 1080 при выводе 1080p)."},
	    {"render.raised",
	     "3D Demon's Souls в {0}x{1} (при выводе DLSS в 4K — не ниже 1080 или 720 для Ultra "
	     "Performance)."},
	    {"render.native", "нативный 4K"},
	    {"render.pro", "PS5 Pro"},
	    {"render.ps5", "PS5"},
	    {"upscaler", "Апскейлер"},
	    {"upscaler.game", "Игровой (PS5)"},
	    {"upscaler.dlss", "DLSS (путь PS5 Pro)"},
	    {"upscaler.fsr", "FSR 3 (путь PS5 Pro)"},
	    {"upscaler.fsrNote",
	     "AMD FSR 3 вместо апскейлера Sony для PS5 Pro, на любой видеокарте (встроен, скачивать "
	     "ничего не нужно): чётче, чем растяжение игры. Для каждого разрешения рендера показан "
	     "режим, в котором оно работает при выбранном выводе игры."},
	    {"upscaler.fsr4", "FSR 4 (путь PS5 Pro, AMD Radeon)"},
	    {"upscaler.fsr4Note",
	     "AMD FSR 4 (4.1.2) вместо апскейлера Sony для PS5 Pro: собственные DLL от AMD, "
	     "запущенные напрямую (ffx-vk-linux), на картах серии RX 6000 и новее. Если он не сможет "
	     "запуститься, эмулятор укажет причину в логе и использует FSR 3."},
	    {"upscaler.fsr4Missing",
	     "Для FSR 4 в папке fsr4 эмулятора нужны libffx_vk_linux.so и файлы AMD "
	     "amd_fidelityfx_loader_vk.dll и amd_fidelityfx_upscaler_vk.dll (FSR SDK 2.4): "
	     "get-fsr4-linux.sh («Рантайм FSR 4» ниже) соберёт первый и скачает остальные. До этого "
	     "работает FSR 3."},
	    {"upscaler.fsr4NoAmd", "FSR 4 — для видеокарт AMD Radeon; здесь работает FSR 3."},
	    {"upscaler.fsr4Model", "Модель FSR 4"},
	    {"upscaler.fsr4ModelStandard", "Стандартная"},
	    {"upscaler.fsr4ModelLite", "Lite (облегчённая)"},
	    {"upscaler.fsr4ModelNote",
	     "Lite — уменьшенная модель FSR 4, которую AMD даёт встроенным видеокартам: быстрее, но "
	     "картинка у неё своя. По умолчанию выбрана стандартная — собственная модель видеокарты."},
	    {"fsr.native", "Native AA"},
	    {"upscaler.off", "Выкл. (без сглаживания)"},
	    {"upscaler.offNote",
	     "Demon's Souls без собственного сглаживания (TAA) и связанного с ним дрожания камеры: "
	     "картинка чётче и стабильнее, но с рваными краями и мерцанием мелких деталей. 3D в "
	     "заданном ниже разрешении рендера растягивается до вывода, как это делает игра."},
	    {"upscaler.ok",
	     "DLSS вместо апскейлера Sony для PS5 Pro: чётче, чем растяжение игры. Для каждого "
	     "разрешения рендера показан режим DLSS при выбранном выводе игры."},
	    {"upscaler.noRtx",
	     "DLSS нужна видеокарта NVIDIA RTX: здесь картинку строит собственное TAA игры."},
	    {"upscaler.noLibrary",
	     "DLSS нужен его рантайм: «Скачать и собрать DLSS» в разделе «Генерация кадров» (один "
	     "раз)."},
	    {"output", "Вывод игры"},
	    {"output.auto", "Автоматически"},
	    {"output.4k", "4K (PS5)"},
	    {"output.1080", "1080p"},
	    {"output.autoNow",
	     "Автоматически: 1080p для окна игры 16:9 (в полном экране — экрана) высотой не более "
	     "1080 строк, иначе 4K. Сейчас: {0}."},
	    {"output.desc",
	     "1080p: HD-раскладка игры, её эффекты и HUD в 1920x1080; меньше нагрузка на видеокарту. "
	     "С DLSS картинку 1080p из 3D строит DLSS (для экранов 1080p). 1440p: DLSS или FSR 3 "
	     "строит картинку 2560x1440 (для экранов 1440p), HUD в HD-раскладке масштабируется под "
	     "неё."},
	    {"dlssmodel", "Модель DLSS"},
	    {"dlssmodel.auto", "Автоматически"},
	    {"dlssmodel.k", "Transformer (пресет K)"},
	    {"dlssmodel.e", "CNN (пресет E)"},
	    {"dlssmodel.m", "Transformer 2 (пресет M, DLSS 4.5)"},
	    {"dlssmodel.l", "Transformer 2, самый чёткий (пресет L, DLSS 4.5)"},
	    {"dlssmodel.desc",
	     "С DLSS: «Автоматически» оставляет выбор модели за версией DLSS. Transformer — новая, "
	     "более чёткая модель; CNN — старая модель, легче на картах RTX 20 и 30, где трансформер "
	     "требовательнее к ресурсам. M и L — вторые трансформер-модели DLSS 4.5 (L чётче, M "
	     "быстрее), требуют рантайм DLSS 4.5."},
	    {"sharpen", "Резкость"},
	    {"sharpen.off", "Выкл."},
	    {"sharpen.desc",
	     "С DLSS или FSR 3: повышает резкость картинки апскейлера (RCAS). У DLSS по умолчанию "
	     "выкл.: собственное TAA игры повышает резкость, DLSS — нет, поэтому мелкие детали "
	     "выглядят мягче. У FSR 3 по умолчанию 60%, собственная. Каждый апскейлер хранит свою "
	     "настройку. На высоких уровнях возможны ореолы на краях."},
	    {"dlss.dlaa", "DLAA"},
	    {"dlss.ultraquality", "Ultra Quality"},
	    {"dlss.quality", "Quality"},
	    {"dlss.balanced", "Balanced"},
	    {"dlss.performance", "Performance"},
	    {"dlss.ultra", "Ultra Performance"},
	    {"quality", "Пресет графики"},
	    {"quality.ultra", "Ультра"},
	    {"quality.high", "Высокий"},
	    {"quality.medium", "Средний"},
	    {"quality.low", "Низкий"},
	    {"quality.lowest", "Минимальный"},
	    {"quality.desc", "Все настройки ниже сразу. Ультра: всё, как задано в игре. Высокий: то же, но текстуры 1024; при 12 ГБ видеопамяти и меньше он по умолчанию. Средний: ещё тени от солнца до 125 м, низкие частицы. Низкий: текстуры 512, тени от солнца до 60 м, детали вдали 720, без теней от ламп и фоновых теней, без декалей (кровь, следы ожогов). Минимальный: как низкий, но детали вдали 480. Средний и каждая ступень ниже быстрее, что бы ни ограничивало частоту кадров: процессор или видеокарта. Свой: то, что настроено ниже."},
	    {"quality.custom", "Свой"},
	    {"textures", "Размер текстур"},
	    {"textures.desc", "Сторона крупных текстур игры в пикселях. В полном размере большинство — 2048; немногие более крупные уменьшаются во столько же раз. Чем меньше, тем мягче картинка вблизи. Во внутреннем дворе 512 занимали примерно на 4.7 ГБ меньше видеопамяти и на 1.9 ГБ меньше ОЗУ, чем 2048 (в Windows). При 12 ГБ видеопамяти и меньше по умолчанию 1024: с 2048 игра может замедлиться."},
	    {"textures.full", "С текстурами 2048 на этой видеокарте возможны рывки\n\nОни могут занять все {0} ГБ её памяти. Выбраны 1024: с ними остаётся запас, а выглядят они почти так же."},
	    {"warning.accept", "Всё равно 2048"},
	    {"sunshadows", "Дальность теней солнца"},
	    {"sunshadows.desc", "До какого расстояния солнце даёт тени; в самой игре — 250 м. Чем ближе, тем быстрее."},
	    {"lampshadows", "Тени от факелов и ламп"},
	    {"lampshadows.desc", "Тени от всех источников света, кроме солнца. Без них быстрее, но этот свет проходит сквозь стены и предметы, и местами становится светлее."},
	    {"ambientshadows", "Фоновые тени"},
	    {"ambientshadows.desc", "Мягкие тени персонажей и предметов вне прямого света. Без них быстрее."},
	    {"distance", "Детали вдали"},
	    {"distance.desc", "Высота картинки, под которую игра выбирает модели; в самой игре — 1080. Чем ниже, тем быстрее, но упрощённые модели видны ближе: ступени и фонари теряют части, и на ходу бывает видно, как модели меняются."},
	    {"decals", "Декали"},
	    {"decals.desc", "Кровь, следы ожогов и грязь на поверхностях. Без них быстрее."},
	    {"particles", "Частицы"},
	    {"particles.desc", "Насколько чётко рисуются огонь, дым и пыль. Высоко: игра сама снижает чёткость в насыщенных сценах. Низко: всегда, и это быстрее."},
	    {"reflections", "Отражения экрана"},
	    {"reflections.desc", "То, что видно на экране, в мокрых и гладких поверхностях. Без них чуть быстрее; более простые отражения игры остаются."},
	    {"bloom", "Свечение"},
	    {"bloom.desc", "Ореол вокруг огня и яркого света. Дело вкуса: на скорость заметно не влияет."},
	    {"depthoffield", "Глубина резкости"},
	    {"depthoffield.desc", "Размытие очень близкого и далёкого. Дело вкуса: на скорость заметно не влияет."},
	    {"motionblur", "Размытие в движении"},
	    {"motionblur.desc", "Размытие, когда камера или персонаж быстро движется. Выкл.: нет совсем. Вкл.: как задано в настройках самой игры."},
	    {"filmgrain", "Зернистость плёнки"},
	    {"filmgrain.desc", "Мелкий шум поверх картинки, как на киноплёнке. Выкл.: нет совсем. Вкл.: как задано в настройках игры и её сценах, иногда её нет и так. На скорость не влияет."},
	    {"framegen", "Генерация кадров DLSS"},
	    {"framegen.off", "Выкл."},
	    {"framegen.ok",
	     "NVIDIA RTX 40 или новее (3x и выше: RTX 50). Показанные кадры = кадры игры × множитель; "
	     "с VSync они ограничены частотой обновления экрана (экран 60 Гц при 2x запускает игру на "
	     "30 fps)."},
	    {"framegen.noRtx", "Нужна видеокарта NVIDIA RTX 40 или новее."},
	    {"framegen.noLibrary", "Нужен рантайм DLSS: «Скачать и собрать DLSS» ниже (один раз)."},
	    {"dlssruntime", "Рантайм DLSS"},
	    {"dlssruntime.desc",
	     "Запускает get-dlss-linux.sh в терминале: он скачивает DLSS SDK от NVIDIA и собирает "
	     "libkyty_dlss.so рядом с эмулятором. Если нет git или компилятора C++, он предложит их "
	     "установить (y/N, затем ваш пароль). С эмулятором не поставляется ничего от NVIDIA."},
	    {"dlssruntime.found", "найден в {0}"},
	    {"dlssruntime.none", "ещё не собран"},
	    {"dlssruntime.noScript", "рядом с лаунчером нет get-dlss-linux.sh"},
	    {"button.getfsr4", "Скачать и собрать FSR 4…"},
	    {"fsr4runtime", "Рантайм FSR 4"},
	    {"fsr4runtime.desc",
	     "Запускает get-fsr4-linux.sh в терминале: он собирает на этом ПК libffx_vk_linux.so из "
	     "ffx-vk-linux и скачивает с GitHub компании AMD две DLL из FSR SDK 2.4 (около 36 МБ), "
	     "всё в папку fsr4 эмулятора. Нужны git, cmake, компилятор C++ и пакеты для разработки: "
	     "недостающие скрипт назовёт. С эмулятором не поставляется ничего от AMD. (В копии "
	     "исходного кода собирается только библиотека.)"},
	    {"fsr4runtime.found", "найден в {0}"},
	    {"fsr4runtime.none", "ещё не собран"},
	    {"fsr4runtime.noScript", "рядом с лаунчером нет get-fsr4-linux.sh"},
	    {"fsr", "Генерация кадров AMD FSR 3 (2x, любая видеокарта; вместо генерации кадров DLSS)"},
	    {"fsr.desc",
	     "Один сгенерированный кадр между двумя кадрами игры, по её глубине и движению. С VSync "
	     "показанные кадры ограничены частотой обновления экрана."},

	    {"game.title", "Игра"},
	    {"game.console", "Консоль"},
	    {"game.controller", "Геймпад"},
	    {"keyboardprompts", "Подсказки клавиатуры и мыши"},
	    {"keyboardcontrols", "Управление с клавиатуры"},
	    {"keyboardcontrols.edit", "Настроить управление…"},
	    {"keyboardcontrols.desc",
	     "Переназначение клавиш и кнопок мыши, предпросмотр подходящих подсказок и настройка "
	     "чувствительности мыши. Изменения применяются при запуске (Play), если включены "
	     "подсказки клавиатуры."},
	    {"keyboardprompts.desc",
	     "Необязательные английские значки клавиш, применяются при запуске (Play). Отключение "
	     "вернёт оригинальные значки при следующем запуске. Для этого запуска используются ваши "
	     "настройки управления, и генерируются соответствующие значки. По умолчанию: E — "
	     "взаимодействие, Space — перекат/назад, R — предмет, F — двуручный хват, Shift/Ctrl — "
	     "действия слева, левая/правая кнопки мыши — атаки, средняя кнопка — захват цели, X — "
	     "нажатие левого стика, WASD — движение, стрелки — крестовина, Esc — меню, Tab/Backspace "
	     "— тачпад. Нажмите F7, чтобы захватить/отпустить мышь для управления камерой. Отключение "
	     "также прекращает применение этих привязок; сохранённые настройки не меняются. Статичные "
	     "подсказки отображаются и при игре с геймпадом. Требуется распакованная папка игры "
	     "PPSA01341 v1.07."},
	    {"kbd.title", "Управление с клавиатуры и мыши"},
	    {"kbd.intro",
	     "Нажмите на действие, затем нажмите клавишу или кнопку мыши. Если назначить ввод, "
	     "который уже занят другим действием, они поменяются местами. F7 захватывает/отпускает "
	     "мышь в игре; F7, F8, F11 и Pause переназначить нельзя."},
	    {"kbd.status",
	     "Изменения применятся при следующем запуске (Play): если включена опция подсказок, "
	     "значки клавиш обновятся под новое управление."},
	    {"kbd.sensitivity", "Чувствительность мыши (0.1–5; пусто — оставить текущую)"},
	    {"kbd.stop", "Остановить ввод"},
	    {"kbd.reset", "Сбросить раскладку"},
	    {"kbd.save", "Сохранить"},
	    {"kbd.press", "Нажмите ввод…"},
	    {"kbd.capture", "Нажмите клавишу, кнопку или колесо мыши. Для отмены — «Остановить ввод»."},
	    {"kbd.updated", "Управление обновлено. Сохраните, чтобы применить."},
	    {"kbd.swapped", "Поменяно местами с {0}"},
	    {"kbd.resetdone",
	     "В редакторе восстановлена раскладка по умолчанию. Сохраните, чтобы применить."},
	    {"kbd.repair", " Можно исправить здесь вручную или вернуть раскладку по умолчанию."},
	    {"kbd.saveerror", "Не удалось сохранить раскладку: {0}"},
	    {"kbd.nopreview", "Не удалось нарисовать подписи клавиш: {0}"},
	    {"kbd.action.0", "Взаимодействие / подтверждение"},
	    {"kbd.action.1", "Перекат / назад"},
	    {"kbd.action.2", "Использовать предмет"},
	    {"kbd.action.3", "Двуручный хват"},
	    {"kbd.action.4", "Блок / атака слева"},
	    {"kbd.action.5", "Парирование / сильная атака слева"},
	    {"kbd.action.6", "Нажатие левого стика"},
	    {"kbd.action.7", "Атака"},
	    {"kbd.action.8", "Сильная атака"},
	    {"kbd.action.9", "Захват цели"},
	    {"kbd.action.10", "Меню"},
	    {"kbd.action.11", "Смена заклинания"},
	    {"kbd.action.12", "Смена предмета"},
	    {"kbd.action.13", "Смена оружия слева"},
	    {"kbd.action.14", "Смена оружия справа"},
	    {"kbd.action.15", "Тачпад / левая часть"},
	    {"kbd.action.16", "Тачпад / правая часть"},
	    {"kbd.action.17", "Движение вперёд"},
	    {"kbd.action.18", "Движение назад"},
	    {"kbd.action.19", "Движение влево"},
	    {"kbd.action.20", "Движение вправо"},
	    {"game.cheats", "Читы"},
	    {"language", "Язык консоли"},
	    {"language.desc",
	     "Язык, который сообщается игре; от него зависят текст и озвучка (если она есть на этом "
	     "языке)."},
	    {"audiooutput", "Вывод звука"},
	    {"audiooutput.tv", "Телевизор"},
	    {"audiooutput.headphones", "Наушники"},
	    {"audiooutput.amplifier", "AV-усилитель"},
	    {"audiooutput.soundbar", "Саундбар"},
	    {"audiooutput.desc",
	     "Устройство, на которое, как сообщается игре, идёт звук, — как на PS5. Игра микширует "
	     "звук под него и показывает в Настройки > Звук."},
	    {"skipintro", "Пропуск заставок при запуске"},
	    {"skipintro.desc",
	     "Сразу открывает титульный экран, пропуская логотипы при запуске и вступительный ролик."},
	    {"skipintro.set",
	     "{0}={1} задан в дополнительных параметрах или в окружении, из которого запущен лаунчер, "
	     "и игра получит это значение."},
	    {"cheats", "Читы"},
	    {"cheats.desc",
	     "_Patches/<title id>.json (стиль GoldHEN): эмулятор применяет оставленные в нём "
	     "включёнными читы."},
	    {"cheats.count", "включено {0} из {1}"},
	    {"cheats.noFile", "Нет файла читов для этой игры"},
	    {"cheats.noGame", "Сначала выберите игру"},

	    {"shaders.title", "Шейдеры"},
	    {"shaders.precompile", "Прекомпиляция"},
	    {"shaders.share", "Поделиться"},
	    {"duration.minutes", "около {0} минут"},
	    {"duration.hours", "около {0} часов"},
	    {"precompile.desc",
	     "Запускает precompile-linux.sh в терминале: один раз компилирует все шейдеры игры под "
	     "эту видеокарту, {0} на этом ПК с полной загрузкой процессора. Закрытие окна прерывает "
	     "процесс, следующий запуск продолжит его. Нужно повторять после обновления драйвера "
	     "видеокарты."},
	    {"precompile.quick",
	     "Быстро: только те варианты шейдеров, что встретились в записанной игре (примерно вдвое "
	     "быстрее)"},
	    {"ecores",
	     "Прекомпиляция только на энергоэффективных ядрах (медленнее, но ПК остаётся отзывчивым)"},
	    {"ecores.none", "У этого процессора один тип ядер."},
	    {"hints.desc",
	     "Шейдеры, записанные вашей игрой, без кода игры, как my-hints-<game>.hints: приложите к "
	     "issue на GitHub, и следующие пакеты прекомпилируют их для всех."},

	    {"advanced.title", "Дополнительно"},
	    {"advanced.stability", "Оверлей и стабильность"},
	    {"advanced.launcher", "Лаунчер"},
	    {"hud", "Оверлей производительности"},
	    {"hud.off", "Выкл."},
	    {"hud.rate", "Частота кадров"},
	    {"hud.detailed", "Подробный"},
	    {"hud.desc",
	     "В правом верхнем углу изображения игры: частота кадров и время кадра; «Подробный» "
	     "добавляет видеокарту, процессор и память. F8 в игре переключает его."},
	    {"mangohud", "MangoHud"},
	    {"mangohud.desc",
	     "Оверлей MangoHud (частота кадров, загрузка процессора и видеокарты, температуры, "
	     "энергопотребление) поверх игры."},
	    {"mangohud.missing", "MangoHud не установлен (пакет mangohud вашего дистрибутива)."},
	    {"gamemode", "GameMode"},
	    {"gamemode.desc",
	     "Запускает игру через GameMode (gamemoderun): пока игра работает, система переключается "
	     "на настройки производительности (регулятор частоты процессора, приоритеты)."},
	    {"gamemode.missing", "GameMode не установлен (пакет gamemode вашего дистрибутива)."},
	    {"safegpu", "Безопасный режим GPU"},
	    {"safegpu.desc",
	     "Предотвращает вылеты от зависания видеокарты («device lost», чёрный экран, пока драйвер "
	     "восстанавливается): вычислительная работа игры выполняется шаг за шагом. Частота кадров "
	     "ниже примерно на 37%. Оставьте выключенным, если игра работает без таких вылетов."},
	    {"uilang", "Язык лаунчера"},
	    {"uilang.auto", "Автоматически"},
	    {"uiscale", "Размер интерфейса"},
	    {"uiscale.auto", "Автоматически"},
	    {"terminal", "Терминал"},
	    {"terminal.auto", "Автоматически"},
	    {"terminal.desc", "Окно, в котором идут лог игры, прекомпиляция и сборка DLSS."},
	    {"terminal.none",
	     "Программа терминала не найдена: игра запускается без окна лога (лог пишется в папку "
	     "логов), а прекомпиляцию и сборку DLSS отсюда запустить нельзя."},
	    {"credit", "Настройки следуют лаунчеру для Windows (launcher-windows)."},
	    {"advanced.gpu", "Видеокарта"},
	    {"gpu", "Используемая видеокарта"},
	    {"gpu.auto", "Автоматически"},
	    {"gpu.desc",
	     "Для ПК с несколькими видеокартами: игра и прекомпиляция шейдеров используют выбранную. "
	     "«Автоматически» берёт первую дискретную видеокарту. После смены прекомпилируйте шейдеры "
	     "заново (страница «Шейдеры»)."},
	    {"advanced.extra", "Дополнительные параметры"},
	    {"extra", "Дополнительные параметры"},
	    {"extra.desc",
	     "Добавляются к запуску игры: KEY=VALUE задаёт переключатель эмулятора (KYTY_...; KEY= "
	     "выключает его) и заменяет заданный лаунчером, а --option value передаётся в командную "
	     "строку эмулятора. \"Двойные кавычки\" сохраняют пробелы. Если игра перестала "
	     "запускаться, очистите это поле."},

	    {"experimental.title", "Экспериментальные"},
	    {"experimental.intro",
	     "Параметры, которые ещё опробуются. На одних ПК они помогают, на других делают хуже: "
	     "включите один, поиграйте немного и выключите, если не помогло. Заметка в связанном "
	     "issue (что вы увидели, с вашей видеокартой и экраном) помогает решить, что станет "
	     "настройкой по умолчанию."},
	    {"experimental.display", "Экран"},
	    {"experimental.amd", "Видеокарты AMD"},
	    {"experimental.framerate", "Частота кадров"},
	    {"experimental.translation", "Трансляция команд"},
	    {"fps30", "Ограничение 30 fps (слабые ПК)"},
	    {"fps30.desc",
	     "Игра работает стабильно на 30 fps (как кинематографический режим PS5) вместо до 60: "
	     "вдвое меньше работы для процессора и видеокарты, ровное время кадра и та же скорость "
	     "игры. Для ПК, которые колеблются между 30 и 60; с генерацией кадров 2x показывает 60. "
	     "Ролики и меню остаются в 60. Плавнее всего на экранах 60 Гц и 120 Гц или с VRR. "
	     "Заменяет «До 120 fps»."},
	    {"vrrflips", "Переключать кадры по готовности (экраны VRR)"},
	    {"vrrflips.desc",
	     "Для экрана с включёнными G-SYNC, FreeSync или VRR: каждый кадр уходит на экран сразу по "
	     "готовности, а не по такту 60 Гц игры, поэтому ниже 60 fps движение остаётся ровным. "
	     "Экран без VRR показывает каждый кадр на следующем обновлении, как раньше."},
	    {"presentdirect", "Прямой вывод (экраны VRR)"},
	    {"presentdirect.desc",
	     "Каждый кадр уходит на экран сразу по готовности, а не через поток вывода, который "
	     "держит VSync ровным. На некоторых экранах VRR включается только так. Используйте с "
	     "выключенной VSync; без VRR ритм кадров может быть менее ровным."},
	    {"antilag", "AMD Anti-Lag"},
	    {"antilag.desc",
	     "Драйвер AMD дополнительно рассчитывает время кадров игры для снижения задержки ввода, "
	     "поверх «Низкой задержки» (которую он тоже включает). Проверено на Linux; без поддержки "
	     "в драйвере работает только «Низкая задержка»."},
	    {"antilag.notAmd", "Только для видеокарт AMD Radeon."},
	    {"experimental.memory", "Видеопамять"},
	    {"cardtextures", "Текстуры на видеокарте"},
	    {"cardtextures.desc",
	     "Для видеокарт с 12 ГБ памяти и меньше. Выкл.: когда занята половина видеопамяти, новые текстуры могут уходить в "
	     "память ПК, откуда видеокарта читает их медленно. Вкл.: они остаются на видеокарте, пока есть место; когда она "
	     "заполнена, игра может замедлиться. В нашем тесте (Radeon, ограничение 8 ГБ) быстрее на 9–13%. На NVIDIA не "
	     "проверено. Если памяти больше 12 ГБ, разницы почти нет."},
	    {"mode4", "Параллельная трансляция (режим 4)"},
	    {"mode4.desc",
	     "Рабочие потоки транслируют графические команды игры заранее, а поток рендера берёт "
	     "готовую работу вместо того, чтобы транслировать сам (KYTY_SPECULATE=4): быстрее там, "
	     "где частоту кадров ограничивает поток рендера. Занимает примерно на {0} ГБ больше "
	     "памяти, чем в выключенном виде. Если игра работает хуже или что-то показывает неверно, "
	     "выключите снова."},
	    {"mode4.lowRam",
	     "Нужно не менее {0} ГБ памяти: на этом ПК эмулятор не включит эту функцию."},
	    {"mode4.fewCores",
	     "Нужно {0} логических процессоров на производительных ядрах, а у этого ПК их {1}: "
	     "эмулятор не включит эту функцию."},
	    {"weave", "Параллельная трансляция (weave)"},
	    {"weave.desc",
	     "Рабочие потоки заранее транслируют вызовы отрисовки игры, а поток рендера вплетает их "
	     "работу обратно по порядку: быстрее там, где частоту кадров ограничивает поток рендера. "
	     "Включено по умолчанию; занимает примерно на {0} МБ больше памяти, чем в выключенном "
	     "виде (KYTY_WEAVE=0), и держит одно ядро процессора для потока рендера. Если игра "
	     "работает хуже или что-то показывает неверно, выключите."},
	    {"weave.mode4",
	     "Дополнительные параметры включают режим 4 (KYTY_SPECULATE=4), а эмулятор выполняет "
	     "только одно из двух."},
	    {"weave.fewCores",
	     "Нужно {0} логических процессоров на производительных ядрах, а у этого ПК их {1}: "
	     "эмулятор не включит эту функцию."},
	    {"weave.needs",
	     "Нужно {0}, а дополнительные параметры это выключают: эмулятор не включит эту функцию."},
	    {"feedback", "Отзыв: issue #{0}"},

	    {"dialog.game", "Папка игры (eboot.bin, sce_sys)"},
	    {"dialog.zar", "Папка игры, упакованная в ZArchive"},
	    {"picker.up", "Вверх"},
	    {"picker.choose", "Выбрать эту папку"},
	    {"picker.open", "Открыть"},
	    {"picker.home", "Домашняя папка"},
	    {"cheatsWindow", "Читы - {0}"},
	    {"cheats.all", "Выбрать все"},
	    {"cheats.none", "Снять выбор"},
	    {"ok", "ОК"},
	    {"cancel", "Отмена"},
	    {"close", "Закрыть"},
	    {"cheats.unreadable", "Файл читов не удаётся прочитать:\n{0}\n\n{1}"},
	    {"cheats.empty", "В этом файле нет читов:\n{0}"},
	    {"cheats.changed", "Файл читов изменился, пока окно было открыто; ничего не записано."},
	    {"cheats.countChanged", "Количество читов не совпадает; ничего не записано."},
	    {"cheats.verifyFailed",
	     "Запись не удалось проверить; резервная копия возвращена на место."},
	    {"error.title", "Лаунчер KytyPS5"},
	    {"error.start", "Не удалось запустить:\n{0}"},
	    {"run.terminal", "Запущено в окне терминала ({0})."},
	};
	return table;
}

} // namespace

Language FromCode(const std::string& code) {
	if (code == "zh") return Language::Chinese;
	if (code == "pt") return Language::Portuguese;
	if (code == "ru") return Language::Russian;
	if (code == "en") return Language::English;
	return SystemLanguage();
}

Language SystemLanguage() {
	for (const char* name: {"LC_ALL", "LC_MESSAGES", "LANG"}) {
		const char* value = std::getenv(name);
		if (value == nullptr || *value == 0) continue;
		if (std::strncmp(value, "zh", 2) == 0) return Language::Chinese;
		if (std::strncmp(value, "pt", 2) == 0) return Language::Portuguese;
		if (std::strncmp(value, "ru", 2) == 0) return Language::Russian;
		return Language::English;
	}
	return Language::English;
}

const char* T(const char* key) {
	const Table* own = Current == Language::Chinese      ? &Chinese()
	                   : Current == Language::Portuguese ? &Portuguese()
	                   : Current == Language::Russian    ? &Russian()
	                                                     : nullptr;
	if (own != nullptr) {
		if (const auto it = own->find(key); it != own->end()) return it->second;
	}
	if (const auto it = English().find(key); it != English().end()) return it->second;
	return key;
}

std::string F(const char* key, const std::vector<std::string>& values) {
	const std::string_view text = T(key);
	std::string            out;
	for (size_t i = 0; i < text.size(); ++i) {
		if (text[i] == '{' && i + 2 < text.size() && text[i + 1] >= '0' && text[i + 1] <= '9') {
			const size_t close = text.find('}', i);
			const auto   index = static_cast<size_t>(text[i + 1] - '0');
			if (close != std::string_view::npos && index < values.size()) {
				out += values[index];
				i = close;
				continue;
			}
		}
		out += text[i];
	}
	return out;
}

const std::vector<std::string>& ConsoleLanguages() {
	static const std::vector<std::string> english {"Japanese",
	                                               "English (United States)",
	                                               "French (France)",
	                                               "Spanish (Spain)",
	                                               "German",
	                                               "Italian",
	                                               "Dutch",
	                                               "Portuguese (Portugal)",
	                                               "Russian",
	                                               "Korean",
	                                               "Chinese (Traditional)",
	                                               "Chinese (Simplified)",
	                                               "Finnish",
	                                               "Swedish",
	                                               "Danish",
	                                               "Norwegian",
	                                               "Polish",
	                                               "Portuguese (Brazil)",
	                                               "English (United Kingdom)",
	                                               "Turkish",
	                                               "Spanish (Latin America)",
	                                               "Arabic",
	                                               "French (Canada)",
	                                               "Czech",
	                                               "Hungarian",
	                                               "Greek",
	                                               "Romanian",
	                                               "Thai",
	                                               "Vietnamese",
	                                               "Indonesian"};
	static const std::vector<std::string> chinese {"日语",
	                                               "英语（美国）",
	                                               "法语（法国）",
	                                               "西班牙语（西班牙）",
	                                               "德语",
	                                               "意大利语",
	                                               "荷兰语",
	                                               "葡萄牙语（葡萄牙）",
	                                               "俄语",
	                                               "韩语",
	                                               "中文（繁体）",
	                                               "中文（简体）",
	                                               "芬兰语",
	                                               "瑞典语",
	                                               "丹麦语",
	                                               "挪威语",
	                                               "波兰语",
	                                               "葡萄牙语（巴西）",
	                                               "英语（英国）",
	                                               "土耳其语",
	                                               "西班牙语（拉丁美洲）",
	                                               "阿拉伯语",
	                                               "法语（加拿大）",
	                                               "捷克语",
	                                               "匈牙利语",
	                                               "希腊语",
	                                               "罗马尼亚语",
	                                               "泰语",
	                                               "越南语",
	                                               "印尼语"};
	static const std::vector<std::string> portuguese {"Japonês",
	                                                  "Inglês (Estados Unidos)",
	                                                  "Francês (França)",
	                                                  "Espanhol (Espanha)",
	                                                  "Alemão",
	                                                  "Italiano",
	                                                  "Holandês",
	                                                  "Português (Portugal)",
	                                                  "Russo",
	                                                  "Coreano",
	                                                  "Chinês (Tradicional)",
	                                                  "Chinês (Simplificado)",
	                                                  "Finlandês",
	                                                  "Sueco",
	                                                  "Dinamarquês",
	                                                  "Norueguês",
	                                                  "Polonês",
	                                                  "Português (Brasil)",
	                                                  "Inglês (Reino Unido)",
	                                                  "Turco",
	                                                  "Espanhol (América Latina)",
	                                                  "Árabe",
	                                                  "Francês (Canadá)",
	                                                  "Tcheco",
	                                                  "Húngaro",
	                                                  "Grego",
	                                                  "Romeno",
	                                                  "Tailandês",
	                                                  "Vietnamita",
	                                                  "Indonésio"};
	static const std::vector<std::string> russian {"Японский",
	                                               "Английский (США)",
	                                               "Французский (Франция)",
	                                               "Испанский (Испания)",
	                                               "Немецкий",
	                                               "Итальянский",
	                                               "Нидерландский",
	                                               "Португальский (Португалия)",
	                                               "Русский",
	                                               "Корейский",
	                                               "Китайский (традиционный)",
	                                               "Китайский (упрощённый)",
	                                               "Финский",
	                                               "Шведский",
	                                               "Датский",
	                                               "Норвежский",
	                                               "Польский",
	                                               "Португальский (Бразилия)",
	                                               "Английский (Великобритания)",
	                                               "Турецкий",
	                                               "Испанский (Латинская Америка)",
	                                               "Арабский",
	                                               "Французский (Канада)",
	                                               "Чешский",
	                                               "Венгерский",
	                                               "Греческий",
	                                               "Румынский",
	                                               "Тайский",
	                                               "Вьетнамский",
	                                               "Индонезийский"};
	return Current == Language::Chinese      ? chinese
	       : Current == Language::Portuguese ? portuguese
	       : Current == Language::Russian    ? russian
	                                         : english;
}

} // namespace Strings
