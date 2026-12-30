// SPDX-License-Identifier: GPL-2.0-or-later
// The Windows launcher's window, drawn without being shown (built into a KytyLauncher.exe of its own by
// Test-LauncherWindow.ps1, never into a release's):
//   --test layout <file> <languages> <pc> ...   every page, size and state of the PCs named (LauncherContext.Simulate): no text
//                                         cut off, outside its place or under another, none smaller than the design's
//   --test file <file>                    the window opened, every page looked at, and closed: launcher-settings.json as it was
//   --test ways <file>                    what a player can run into: odd paths, a game without its title, a file that cannot be
//                                         written, resets and "Undo", greyed lists
//   --test keys <file> <pc> ...           every control of every page reached by the directions alone, and shown while it is
// What went wrong is written to <file>; the exit code is 0 when nothing did.
using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Text;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Controls.Primitives;
using System.Windows.Input;
using System.Windows.Media;

namespace KytyLauncher {

// What would leave the window - a program started, a page or a folder opened, a dialog - is noted here in its place.
static class Outside {
	public static bool Watched;
	public static readonly List<string> Noted = new List<string>();
	public static string Folder;  // the folder "chosen" in the next dialog
	public static bool? Answer;   // to the next questions, noted and not put; null: they are put
	static string file;           // (KYTY_LAUNCHER_NOTES: --play's notes, for Test-LauncherWindow.ps1)

	public static void FromEnvironment() {
		file = Environment.GetEnvironmentVariable("KYTY_LAUNCHER_NOTES");
		Watched = !string.IsNullOrEmpty(file);
	}

	public static void Note(string text) {
		Noted.Add(text);
		if (!string.IsNullOrEmpty(file)) File.AppendAllText(file, text + "\r\n");
	}

	public static string Pick(string title) {
		Note("pick " + title);
		return Folder;
	}

	// (A program that ends at once, for those who wait for it.)
	public static System.Diagnostics.Process Start(string arguments) {
		Note("start " + arguments);
		return System.Diagnostics.Process.Start(new System.Diagnostics.ProcessStartInfo(Commands.Cmd(), "/c exit 0") { UseShellExecute = false, CreateNoWindow = true });
	}
}

static class LauncherWindowTests {
	static readonly StringBuilder Report = new StringBuilder();
	static int problems, views;

	static readonly HashSet<string> Told = new HashSet<string>();

	// (Each kind of problem once, with the first view that has it.)
	static void Problem(string text) {
		++problems;
		var at = text.IndexOf(": ", StringComparison.Ordinal);
		if (Told.Count < 400 && Told.Add(text.Substring(at + 1))) Report.AppendLine(text);
	}

	public static int Run(string[] args) {
		// (The program must not end with a test's own window: its exit code is the result.)
		Application.Current.ShutdownMode = ShutdownMode.OnExplicitShutdown;
		try {
			switch (args[1]) {
				case "layout": Layout(args[3].Split('+'), args.Skip(4).ToArray()); break;
				case "file": File1(); break;
				case "ways": Ways(); break;
				case "keys": Keys(args.Skip(3).ToArray()); break;
				default: throw new ArgumentException(args[1]);
			}
		} catch (Exception error) {
			Problem(error.ToString());
		}
		Report.AppendLine(views + " views, " + problems + " problems");
		File.WriteAllText(args[2], Report.ToString(), new UTF8Encoding(false));
		return problems == 0 ? 0 : 1;
	}

	// The screens and windows of the design's own sweep: the smallest, the normal, tall, wide, very wide, low.
	static readonly Size[] Sizes = { new Size(900, 560), new Size(960, 460), new Size(1100, 690), new Size(1100, 1000), new Size(1280, 690), new Size(1280, 800), new Size(1366, 700),
		new Size(1600, 860), new Size(1920, 1000), new Size(2560, 1360), new Size(3440, 1360), new Size(1080, 1400), new Size(3840, 1000) };

	// A game's folder with a title, a version and nothing else in it.
	static string Game(string root) {
		var folder = Path.Combine(root, "game-of-the-tests");
		Directory.CreateDirectory(Path.Combine(folder, "sce_sys"));
		foreach (var file in new[] { "eboot.bin|", "sce_sys\\param.json|{\"titleId\": \"PPSA01341\", \"contentVersion\": \"01.007.000\", \"localizedParameters\": {\"defaultLanguage\": \"en-US\", \"en-US\": {\"titleName\": \"Demon's Souls\"}}}" }) {
			var path = Path.Combine(folder, file.Split('|')[0]);
			if (!File.Exists(path)) try { File.WriteAllText(path, file.Substring(file.IndexOf('|') + 1)); } catch (IOException) { } // (another test makes it at the same moment)
		}
		return folder;
	}

	static MainWindow Window(string pc, string language) {
		LauncherContext.Simulate = pc;
		var context = new LauncherContext();
		context.Settings.ReadOnly = true;
		if (pc.Contains("twogpus")) context.Gpus[0].Name = pc.StartsWith("rtx") ? "NVIDIA RTX 5000 Ada Generation Laptop GPU" : "AMD Radeon RX 7900 XTX Phantom Gaming"; // (as long as they get)
		if (context.Settings.GamePath.Length == 0) context.Settings.Set("game", Game(context.Root));
		if (pc.Contains("nogame")) context.Settings.Set("game", "");
		if (pc.Contains("untitled")) {
			var folder = Directory.CreateDirectory(Path.Combine(context.Root, "untitled", "PPSA01341-app0")).FullName;
			using (new FileStream(Path.Combine(folder, "eboot.bin"), FileMode.OpenOrCreate, FileAccess.Read, FileShare.ReadWrite)) context.Settings.Set("game", folder);
		}
		if (pc.Contains("badgame")) context.Settings.Set("game", "C:\\not\\a\\game");
		Strings.Language = Strings.Named(language);
		return new MainWindow(context);
	}

	static void Layout(string[] languages, string[] pcs) {
		foreach (var pc in pcs)
			foreach (var language in languages) {
				var window = Window(pc, language);
				foreach (var view in window.TestViews(pc.Contains("twogpus"))) // (their pages have every setting there is)
					foreach (var size in Sizes) {
						window.LayOut(size);
						views++;
						Look(window, pc + " " + language + " " + view + " " + size.Width + "x" + size.Height, pc.StartsWith("rtx"));
					}
			}
	}

	sealed class Drawn {
		public string Text;
		public Rect Place;
		public FrameworkElement Element;
	}

	static bool Shown(DependencyObject element) {
		for (var at = element; at != null; at = VisualTreeHelper.GetParent(at)) {
			var ui = at as UIElement;
			if (ui != null && ui.Visibility != Visibility.Visible) return false;
		}
		return true;
	}

	static void Collect(DependencyObject root, List<FrameworkElement> found) {
		var ui = root as UIElement;
		if (ui != null && ui.Visibility != Visibility.Visible) return;
		if (root is TextBlock && ((TextBlock)root).ActualWidth > 0 || root is ButtonBase || root is ComboBox || root is Slider || root is TextBox) found.Add((FrameworkElement)root);
		for (int i = 0; i < VisualTreeHelper.GetChildrenCount(root); i++) Collect(VisualTreeHelper.GetChild(root, i), found);
	}

	static string TextOf(TextBlock block) {
		return block.Text.Length != 0 ? block.Text : string.Concat(block.Inlines.OfType<System.Windows.Documents.Run>().Select(r => r.Text));
	}

	// Every text and control: inside the window (the scrolling page: inside its width), not over another, not cut.
	static void Look(MainWindow window, string where, bool rtx) {
		var root = (FrameworkElement)window.FindName("Root");
		var bar = (FrameworkElement)window.FindName("Bar");
		var all = new List<FrameworkElement>();
		Collect(window.TestFront(), all);
		var page = new Rect(0, 0, root.ActualWidth, root.ActualHeight);
		var drawn = new List<Drawn>();
		foreach (var element in all) {
			var place = element.TransformToAncestor(root).TransformBounds(new Rect(element.RenderSize));
			var block = element as TextBlock;
			var inSheet = window.TestInSheet(element);
			if (place.Left < -0.5 || place.Right > page.Right + 0.5 || !inSheet && (place.Top < -0.5 || place.Bottom > page.Bottom + 0.5))
				Problem(where + ": outside the window: " + Name(element) + " " + place);
			if (block == null) continue;
			var text = TextOf(block);
			if (block.FontSize < 17.99) Problem(where + ": small text (" + block.FontSize + "): " + text);
			// (Cut: the text needs more room than its place gives.)
			block = Fresh(block, text);
			var asked = element.ActualWidth;
			block.Measure(new Size(block.TextWrapping == TextWrapping.NoWrap ? double.PositiveInfinity : asked + 0.5, double.PositiveInfinity));
			var clip = System.Windows.Controls.Primitives.LayoutInformation.GetLayoutClip(element);
			if (clip != null) Problem(where + ": cut off: " + text);
			else if (block.DesiredSize.Width > asked + 1.5 || block.DesiredSize.Height > element.ActualHeight + 1.5)
				Problem(where + ": needs " + block.DesiredSize + " has " + asked.ToString("0") + "," + element.ActualHeight.ToString("0") + ": " + text);
			if (text.Trim().Length != 0) drawn.Add(new Drawn { Text = text, Place = place, Element = element });
			if (!rtx && (text.Contains("DLSS") || text.Contains("Streamline"))) Problem(where + ": named without an NVIDIA RTX card: " + text);
		}
		// (No control over a text that is not its own.)
		foreach (var control in all.Where(e => !(e is TextBlock) && !(e is RepeatButton) && !(e.TemplatedParent is ComboBox))) {
			var place = control.TransformToAncestor(root).TransformBounds(new Rect(control.RenderSize));
			foreach (var text in drawn) {
				if (control.IsAncestorOf(text.Element) || text.Element.IsAncestorOf(control) || window.TestInSheet(text.Element) != window.TestInSheet(control)) continue;
				var both = Rect.Intersect(place, text.Place);
				if (!both.IsEmpty && both.Width > 1.5 && both.Height > 3) Problem(where + ": " + Name(control) + " over: " + text.Text);
			}
		}
		for (int i = 0; i < drawn.Count; i++)
			for (int j = i + 1; j < drawn.Count; j++) {
				if (window.TestInSheet(drawn[i].Element) != window.TestInSheet(drawn[j].Element)) continue; // (the page scrolls under the bar)
				if (((Visual)drawn[i].Element).IsAncestorOf(drawn[j].Element)) continue; // (a button within a line of text)
				var both = Rect.Intersect(drawn[i].Place, drawn[j].Place);
				if (!both.IsEmpty && both.Width > 1.5 && both.Height > 3 && drawn[i].Text != drawn[j].Text) Problem(where + ": over each other: " + drawn[i].Text + " | " + drawn[j].Text);
			}
		foreach (var problem in window.TestDesign()) Problem(where + ": " + problem);
	}

	static TextBlock Fresh(TextBlock block, string text) {
		return new TextBlock { Text = text, FontFamily = block.FontFamily, FontSize = block.FontSize, FontWeight = block.FontWeight, LineHeight = block.LineHeight, TextWrapping = block.TextWrapping };
	}

	static string Name(FrameworkElement element) {
		return element is TextBlock ? TextOf((TextBlock)element) : element.GetType().Name + " " + element.Tag;
	}

	// The window as a player opens and closes it, with the settings file as launcher.ps1, an older launcher or a hand left it.
	static void File1() {
		LauncherContext.Simulate = "";
		var path = Path.Combine(new LauncherContext().Root, "launcher-settings.json");
		var mine = File.Exists(path) ? File.ReadAllBytes(path) : null;
		// Values no page has, others whose files or card are away, keys of a newer launcher, a file of long ago, one that is
		// broken, an empty one, none.
		foreach (var text in new[] { null, "",
			"{\"upscaler\": \"dlss\", \"framegen\": 3, \"render\": 1234, \"render_dlss\": 999, \"resolution\": \"1234x567\", \"ratio\": \"4:3\", \"quality\": \"LOW\", \"language\": 99, \"hud\": true, \"gpu\": \"A card that is gone\","
				+ " \"output\": \"8k\", \"pad_vibration\": 999, \"fsr\": true, \"antilag\": true, \"mode4\": true, \"weave\": true, \"fps30\": true, \"fps120\": true, \"skip_intro\": 1, \"game\": \"\\\"C:\\\\nowhere\\\"\","
				+ " \"keyboard_binding_Cross\": \"J\", \"of_tomorrow\": [1, {\"a\": null}]}",
			"{\"output\": \"4k\", \"hud\": true}", "{\"redzone\": fal" }) {
			if (text == null) File.Delete(path); else File.WriteAllText(path, text);
			var before = File.Exists(path) ? File.ReadAllBytes(path) : null;
			var window = Aside(new LauncherContext());
			foreach (var id in window.TestPages()) {
				window.UpdateLayout();
				Pass(5);
				views++;
			}
			Pass(450); // (longer than a change waits to be written)
			window.Close();
			var after = File.Exists(path) ? File.ReadAllBytes(path) : null;
			if (before == null ? after != null : after == null || !before.SequenceEqual(after)) Problem("looking: a file changed: " + (text ?? "none") + " is now " + (after == null ? "none" : File.ReadAllText(path)));
		}
		if (mine != null) File.WriteAllBytes(path, mine); else File.Delete(path);
	}

	// Waits as a program does, its timers and other threads' work going on.
	internal static void Pass(int milliseconds) {
		var frame = new System.Windows.Threading.DispatcherFrame();
		var timer = new System.Windows.Threading.DispatcherTimer { Interval = TimeSpan.FromMilliseconds(milliseconds) };
		timer.Tick += (s, e) => { timer.Stop(); frame.Continue = false; };
		timer.Start();
		System.Windows.Threading.Dispatcher.PushFrame(frame);
	}

	static MainWindow Aside(LauncherContext context) {
		var window = new MainWindow(context) { Left = -20000, Top = 0, WindowStartupLocation = WindowStartupLocation.Manual, ShowActivated = false, ShowInTaskbar = false };
		window.Show();
		window.UpdateLayout();
		return window;
	}

	static void Ways() {
		LauncherContext.Simulate = "";
		Strings.Language = UiLanguage.English;
		var folder = Path.Combine(new LauncherContext().Root, "ways");
		if (Directory.Exists(folder)) Directory.Delete(folder, true);
		Directory.CreateDirectory(Path.Combine(folder, "game"));
		File.WriteAllText(Path.Combine(folder, "game", "eboot.bin"), "");
		File.WriteAllText(Path.Combine(folder, "game.zar"), "");
		var file = Path.Combine(folder, "launcher-settings.json");
		Func<object[], LauncherContext> with = settings => {
			File.Delete(file);
			var context = new LauncherContext(folder, new Settings(file), 32UL << 30, 16);
			for (int i = 0; i + 1 < settings.Length; i += 2) context.Settings.Set((string)settings[i], settings[i + 1]);
			return context;
		};
		Action<string, bool> check = (what, right) => { views++; if (!right) Problem("ways: " + what); };
		// Paths as a hand or Explorer's "Copy as path" leaves them.
		foreach (var path in new[] { "\"" + folder + "\\game\"", "C:\\a|b", "C:\\a\nb", "\"", "<none>" }) {
			var window = Aside(with(new object[] { "game", path, "streamline", path }));
			check("a game path " + path + (path.Contains("game") ? " is not taken" : " is taken"), window.TestPlays() == path.Contains("game"));
			window.Close();
		}
		// A game whose title cannot be read: Play is there, for a folder and for a .zar.
		foreach (var path in new[] { Path.Combine(folder, "game"), Path.Combine(folder, "game.zar") }) {
			var window = Aside(with(new object[] { "game", path }));
			Pass(400);
			check(Path.GetFileName(path) + " without a title: no Play", window.TestPlays());
			check(Path.GetFileName(path) + " without a title: still being looked at", !window.TestText().Contains(Strings.T("play.checking")) && window.TestText().Contains(Strings.T("check.game.unread")));
			window.Close();
		}
		check("a folder without a game has Play", !new Func<bool>(() => { var window = Aside(with(new object[] { "game", folder })); var plays = window.TestPlays(); window.Close(); return plays; })());
		// A settings file that cannot be written for a moment, then as the window closes.
		foreach (var closing in new[] { false, true }) {
			var window = Aside(with(new object[0]));
			File.WriteAllText(file, "{}");
			using (File.Open(file, FileMode.Open, FileAccess.Read, FileShare.Read)) {
				window.TestChoose("display", "vsync", true);
				Pass(500);
				check("a change that is not saved is said to be", window.TestText().Contains(Strings.T("bar.unsaved")));
			}
			if (!closing) Pass(2300);
			check("the bar still says it is not saved", closing || window.TestText().Contains(Strings.T("bar.saved")));
			window.Close();
			check("a change is lost" + (closing ? " as the window closes" : ""), new Settings(file).Bool("vsync"));
		}
		// What each row's button does outside the window, and Play.
		Outside.Watched = true;
		Outside.Folder = Path.Combine(folder, "game"); // (neither NVIDIA's nor AMD's)
		File.WriteAllText(Path.Combine(folder, "README.md"), "");
		var asked = with(new object[] { "game", Path.Combine(folder, "game"), "reopen_launcher", true });
		var buttons = Aside(asked);
		var done = buttons.TestRowButtons();
		foreach (var line in new[] {
			"FSR SDK folder: Download|open https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK/releases/tag/v2.4.0",
			"FSR SDK folder: Choose folder…|pick The unpacked AMD FSR SDK + notice " + Strings.T("dialog.fsrBad"),
			"Key bindings: Edit…|act.keys", "Cheats: Choose…|notice Choose the game first",
			"Files: Logs|folder " + Path.Combine(folder, "logs"), "Files: README|readme " + Path.Combine(folder, "README.md"), "Files: Emulator folder|folder " + folder }) {
			string did;
			var name = line.Split('|')[0];
			check(name + " does: " + (done.TryGetValue(name, out did) ? did : "is not there; there are " + string.Join(", ", done.Keys)), did == line.Substring(name.Length + 1));
		}
		foreach (var line in new[] { "act.precompile| & pause\"", "act.hints| -ExportHints " }) {
			Outside.Noted.Clear();
			buttons.TestAct(line.Split('|')[0]);
			var started = string.Join(" + ", Outside.Noted);
			check(line + " starts: " + started, started.StartsWith("start /s /c ") && started.Contains("precompile-windows.ps1") && started.Contains(line.Split('|')[1]) && started.Contains("-ExportHints") == line.StartsWith("act.hints"));
		}
		Outside.Noted.Clear();
		buttons.TestChoose("display", "vsync", true);
		buttons.TestPress("play");
		var play = string.Join(" + ", Outside.Noted);
		check("Play starts: " + play, play.StartsWith("start /v:on /s /c ") && play.Contains("run-windows.ps1") && play.Contains(" -Prompt ") && play.Contains("-PresentMode Fifo") && play.EndsWith("pause\""));
		check("the last change is not in the file as the game starts", new Settings(file).Bool("vsync"));
		check("the window stays before the game", !buttons.IsVisible);
		Pass(1500);
		check("the window does not come back after the game", buttons.IsVisible);
		buttons.TestChoose("launcher", "reopen", false);
		buttons.TestPress("play");
		Pass(200);
		check("the window stays, though it is not to come back", !Application.Current.Windows.Cast<Window>().Contains(buttons));
		Outside.Watched = false;

		foreach (var pc in new[] { "amd", "rtx" }) {
			var window = Window(pc, "en");
			foreach (var problem in window.TestResets()) Problem("ways: " + pc + ": " + problem);
			foreach (var problem in window.TestWarning(() => Pass(50), pc == "rtx")) Problem("ways: " + pc + ": " + problem);
			if (pc == "rtx") foreach (var problem in window.TestQuestion(() => Pass(50))) Problem("ways: " + pc + ": " + problem);
			views++;
		}
		Strings.Language = UiLanguage.English;
		Directory.Delete(folder, true);
	}

	static void Keys(string[] pcs) {
		foreach (var pc in pcs) {
			var window = Window(pc, "en");
			window.Left = -20000;
			window.Top = 0;
			window.WindowStartupLocation = WindowStartupLocation.Manual;
			window.ShowInTaskbar = false;
			window.Show();
			window.Activate();
			foreach (var size in new[] { new Size(1100, 690), new Size(1296, 839) }) {
				window.Width = size.Width;
				window.Height = size.Height;
				window.UpdateLayout();
				var seen = 0;
				Outside.Watched = false;
				Outside.Answer = false; // (from here a question is noted, not put, and answered with a no)
				foreach (var problem in window.InFront(window.TestButtons).Concat(window.TestDialogs()).Concat(window.InFront(window.TestMouse)).Concat(window.InFront(() => { Outside.Watched = true; return window.TestDirections(out seen); }))) Problem(pc + " " + size.Width + "x" + size.Height + ": " + problem);
				views += seen;
			}
			window.Close();
		}
	}
}

partial class MainWindow {
	// Each page, with "Show more" open and closed, the note short and long, a controller's button row shown and not, and the
	// changed settings, one after another; its name as it is shown.
	internal IEnumerable<string> TestViews(bool everyNote) {
		foreach (var state in new[] { StoreState.Current, StoreState.Checking, StoreState.None, StoreState.Outdated, StoreState.OutdatedAll, StoreState.Unknown }) {
			Go("play");
			SetStore(state);
			foreach (var pad in new[] { "", "ps" }) {
				SetPad(pad);
				yield return "play " + state + " " + pad;
			}
		}
		if (game.Found) {
			choosing = true;
			BuildPlay();
			yield return "play choosing";
			choosing = false;
		}
		foreach (var info in catalog.Pages)
			for (int form = 0; form < 4; form++) {
				opened.Clear();
				if (form % 2 == 1) foreach (var p in catalog.Pages) opened.Add(p.Id);
				noteOpen = form % 2 == 1;
				SetPad(form == 3 ? "xbox" : "");
				Go(info.Id);
				if (form < 2) {
					yield return info.Id + (noteOpen ? " open" : "");
					continue;
				}
				// (The note about each setting in turn.)
				foreach (var item in ShownItems()) {
					SetCurrent(item.Id);
					yield return info.Id + " " + item.Id + (noteOpen ? " open" : "");
				}
			}
		noteOpen = false;
		SetPad("");
		if (context.SmallCard) {
			Go("graphics");
			Ask(catalog.Find("quality").Warning("ultra"), T("warning.accept"), "value.quality", () => { });
			yield return "question";
			Answer(false);
		}
		var kept = S.Copy();
		foreach (var item in catalog.Items.Where(i => i.Default != null && i.Id != "uilang").ToList()) {
			if (item.Kind == Kind.Switch) item.Set(!(bool)item.Default());
			else if (item.Kind == Kind.Slider) item.Set(item.Max == (int)item.Default() ? item.Min : item.Max);
			else if (item.Kind == Kind.Text) item.Set("-RenderHeight 900 -Set KYTY_WEAVE=0");
			else item.Set(item.Options().Where(o => o.Blocked == null && !Equals(o.Value, item.Default())).OrderBy(o => o.Label.Length).Select(o => o.Value).DefaultIfEmpty(item.Default()).Last());
		}
		foreach (var id in new[] { "changed", "display", "graphics", "emulation", "play" }) {
			Go(id);
			yield return id + " all changed";
		}
		// (The notes are longest with everything in them: the rest open, and the way back to the default.)
		noteOpen = true;
		foreach (var info in catalog.Pages) {
			opened.Add(info.Id);
			foreach (var item in info.Items.Where(i => everyNote)) {
				currentRow[info.Id] = item.Id;
				Go(info.Id);
				yield return info.Id + ": the note on " + item.Id;
			}
		}
		noteOpen = false;
		Go("audio");
		Reset(catalog.Items.Where(i => i.Changed && i.Id != "uilang").ToList(), () => T("reset.allDone"));
		yield return "after reset all";
		undo = null;
		message = null;
		unsaved = true;
		RefreshBar();
		yield return "not saved";
		unsaved = false;
		S.Restore(kept);
		undo = null;
		saveTimer.Stop();
		catalog.HeightsFromSettings();
	}

	// Every page looked at as a player does: with "Show more", with every row lit, its note short and long.
	internal IEnumerable<string> TestPages() {
		foreach (var id in PageOrder.Concat(new[] { "changed", "play" }).ToList()) {
			Go(id);
			yield return id;
			if (id == "play") continue;
			opened.Add(id);
			BuildSettings(false);
			foreach (var row in rows.ToList()) {
				SetCurrent(row.Item.Id);
				ToggleNote();
				yield return id + " " + row.Item.Id;
			}
		}
	}

	// Every button of every row pressed, as a mouse would, and what each has done outside the window.
	internal Dictionary<string, string> TestRowButtons() {
		var done = new Dictionary<string, string>();
		foreach (var info in catalog.Pages) {
			opened.Add(info.Id);
			Go(info.Id);
			UpdateLayout();
			foreach (var id in rows.Select(r => r.Item.Id).ToList())
				for (int i = 0; ; i++) {
					var buttons = Seen(rows.First(r => r.Item.Id == id).Frame).OfType<Button>().ToList();
					if (i >= buttons.Count) break;
					var name = AutomationProperties.GetName(buttons[i]);
					// (These open a dialog of the launcher's own, or fill the clipboard.)
					if ((string)buttons[i].Tag == "act.keys" || (string)buttons[i].Tag == "act.copy") {
						done[name] = (string)buttons[i].Tag;
						continue;
					}
					Outside.Noted.Clear();
					buttons[i].RaiseEvent(new RoutedEventArgs(ButtonBase.ClickEvent));
					UpdateLayout();
					done[name] = string.Join(" + ", Outside.Noted);
				}
		}
		return done;
	}

	internal void TestAct(string tag) {
		Go("emulation");
		UpdateLayout();
		if (Tagged(PageHost, tag) == null) {
			opened.Add("advanced");
			Go("advanced");
		}
		TestPress(tag);
	}

	internal void TestPress(string tag) {
		UpdateLayout();
		var button = (Tagged(PageHost, tag) ?? Tagged(Bar, tag)) as Button;
		if (button == null) throw new Exception("no button " + tag + " on " + page);
		button.RaiseEvent(new RoutedEventArgs(ButtonBase.ClickEvent));
	}

	// The controls a player sees in `root`, found by what they are and not by what the launcher counts among them. (The
	// note is reached by Tab and by buttons of its own.)
	List<Control> Seen(DependencyObject root) {
		var found = new List<Control>();
		Action<DependencyObject> look = null;
		look = at => {
			var element = at as UIElement;
			if (element != null && element.Visibility != Visibility.Visible || at == note) return;
			if (at is Button || at is ToggleButton || at is Slider || at is TextBox || at is ComboBox) {
				if (((Control)at).IsEnabled) found.Add((Control)at);
				return;
			}
			for (int i = 0; i < VisualTreeHelper.GetChildrenCount(at); i++) look(VisualTreeHelper.GetChild(at, i));
		};
		look(root);
		return found;
	}

	// Of a choice's buttons one stands for all: left and right move among them.
	static object Together(Control control) {
		return control is RadioButton ? (object)VisualTreeHelper.GetParent(control) : control;
	}

	internal bool TestPlays() { return page == "play" && bigPlay != null && bigPlay.IsVisible; }

	// Every text the window shows, a line each.
	internal string TestText() {
		var text = new StringBuilder();
		Action<DependencyObject> read = null;
		read = at => {
			if (at is UIElement && ((UIElement)at).Visibility != Visibility.Visible) return;
			if (at is TextBlock) text.AppendLine(((TextBlock)at).Text);
			for (int i = 0; i < VisualTreeHelper.GetChildrenCount(at); i++) read(VisualTreeHelper.GetChild(at, i));
		};
		UpdateLayout();
		read(Root);
		return text.ToString();
	}

	internal void TestChoose(string pageId, string id, object value) {
		Go(pageId);
		Choose(catalog.Find(id), value);
	}

	// The question before the large textures come whole, on a card of 12 GB (rtx) and on none larger: asked once for each way to
	// them, nothing taken without a yes, and not asked where they are whole already or are made smaller.
	internal List<string> TestWarning(Action pass, bool small) {
		var wrong = new List<string>();
		Outside.Watched = true;
		LayOut(new Size(1280, 800));
		// (What is saved, the row, the value chosen, and whether it is asked.)
		foreach (var line in new[] { "quality=standard quality ultra asks", "quality=low quality ultra asks", "quality=standard textures 0 asks", "quality=medium textures 0 asks",
			"quality=medium;detail_textures=0 quality ultra no", "quality=ultra textures 1 no", "quality=ultra quality low no", "quality=low quality high no", "quality=low textures 1 no" }) {
			var part = line.Split(' ');
			foreach (var answer in new[] { false, true }) {
				foreach (var key in new[] { "quality" }.Concat(Details.All.Select(d => d.Key))) S.Set(key, key == "quality" ? "standard" : "");
				foreach (var pair in part[0].Split(';')) S.Set(pair.Split('=')[0], pair.Split('=')[1]);
				var asks = small && part[3] == "asks";
				var item = catalog.Find(part[1]);
				if (Equals(item.Get(), part[2])) continue; // (a large card's default)
				var before = S.Copy();
				Outside.Noted.Clear();
				Outside.Answer = answer;
				TestChoose("graphics", part[1], part[2]);
				if (asks && !S.Copy().All(pair => Equals(pair.Value, before[pair.Key]))) wrong.Add(line + " is taken before the answer");
				pass();
				if (Outside.Noted.Count != (asks ? 1 : 0) || asks && !Outside.Noted[0].Contains("12 GB")) wrong.Add(line + " asks " + Outside.Noted.Count + ": " + string.Join(" + ", Outside.Noted));
				if (Equals(item.Get(), part[2]) != (answer || !asks)) wrong.Add(line + ", answered " + answer + ", shows " + item.Get());
				if (asks && !answer && !S.Copy().All(pair => Equals(pair.Value, before[pair.Key]))) wrong.Add(line + " with a no changes something");
			}
		}
		foreach (var key in new[] { "quality" }.Concat(Details.All.Select(d => d.Key))) S.Set(key, key == "quality" ? "standard" : "");
		Outside.Watched = false;
		Outside.Answer = null;
		return wrong;
	}

	// The panel itself, by the keys, a controller's buttons and the mouse: nothing behind it is reached while it is open, and
	// only a yes takes the value.
	internal List<string> TestQuestion(Action pass) {
		var wrong = new List<string>();
		Action<bool, string> check = (right, what) => { if (!right) wrong.Add("the question: " + what); };
		// (Keys told to the window itself: it need not be in front.)
		var source = new System.Windows.Interop.HwndSource(0, 0, 0, 0, 0, "keys", new IntPtr(-3));
		Action<Key> key = k => OnKey(this, new KeyEventArgs(Keyboard.PrimaryDevice, source, 0, k) { RoutedEvent = PreviewKeyDownEvent });
		Action<string> pad = Press;
		Action<Button> click = button => button.RaiseEvent(new RoutedEventArgs(ButtonBase.ClickEvent));
		Outside.Watched = true; // (Play would be noted)
		Outside.Answer = null;
		LayOut(new Size(1280, 800));
		var ways = new Dictionary<string, KeyValuePair<Action, bool>> {
			{ "Enter", new KeyValuePair<Action, bool>(() => key(Key.Enter), false) },
			{ "Space", new KeyValuePair<Action, bool>(() => key(Key.Space), false) },
			{ "Escape", new KeyValuePair<Action, bool>(() => key(Key.Escape), false) },
			{ "left, Escape", new KeyValuePair<Action, bool>(() => { key(Key.Left); key(Key.Escape); }, false) },
			{ "left, Enter", new KeyValuePair<Action, bool>(() => { key(Key.Left); key(Key.Enter); }, true) },
			{ "left, right, Enter", new KeyValuePair<Action, bool>(() => { key(Key.Left); key(Key.Right); key(Key.Enter); }, false) },
			{ "Tab, Space", new KeyValuePair<Action, bool>(() => { key(Key.Tab); key(Key.Space); }, true) },
			{ "Tab, Tab, Enter", new KeyValuePair<Action, bool>(() => { key(Key.Tab); key(Key.Tab); key(Key.Enter); }, false) },
			{ "A", new KeyValuePair<Action, bool>(() => pad("ok"), false) },
			{ "B", new KeyValuePair<Action, bool>(() => pad("back"), false) },
			{ "left, A", new KeyValuePair<Action, bool>(() => { pad("left"); pad("ok"); }, true) },
			{ "every other button, then A", new KeyValuePair<Action, bool>(() => { foreach (var press in new[] { "next", "previous", "play", "more", "reset", "down" }) pad(press); pad("ok"); }, false) },
			{ "every other key, then Escape", new KeyValuePair<Action, bool>(() => { foreach (var k in new[] { Key.PageDown, Key.PageUp, Key.Delete, Key.Home, Key.F, Key.Down }) key(k); key(Key.Escape); }, false) },
			{ "a click on the yes", new KeyValuePair<Action, bool>(() => click(accept), true) },
			{ "a click on Cancel", new KeyValuePair<Action, bool>(() => click(cancel), false) },
			{ "a click beside it", new KeyValuePair<Action, bool>(() => Question.RaiseEvent(new MouseButtonEventArgs(Mouse.PrimaryDevice, 0, MouseButton.Left) { RoutedEvent = MouseLeftButtonDownEvent }), false) },
		};
		foreach (var way in ways)
			foreach (var row in new[] { "quality ultra", "textures 0" }) {
				Details.Choose(S, "high", true);
				Outside.Noted.Clear();
				var part = row.Split(' ');
				var item = catalog.Find(part[0]);
				TestChoose("graphics", part[0], part[1]);
				pass();
				check(asking != null && Question.Visibility == Visibility.Visible && !yes, row + " does not open it with Cancel chosen");
				if (asking == null) continue;
				check(!(Root.InputHitTest(new Point(60, 200)) is DependencyObject behind && Within(behind, Nav)), "the menu behind it takes the mouse");
				check(Equals(item.Get(), part[0] == "quality" ? "high" : "1"), row + " is taken before the answer");
				way.Value.Key();
				check(asking == null && Question.Visibility == Visibility.Collapsed && Question.Children.Count == 0, way.Key + " leaves it open");
				check(Equals(item.Get(), part[1]) == way.Value.Value, way.Key + ": " + row + " is " + item.Get());
				check(page == "graphics" && Outside.Noted.Count == 0, way.Key + " reaches what is behind it: " + page + " " + string.Join(" + ", Outside.Noted));
			}
		// (As the other tests expect it.)
		Details.Choose(S, "standard", true);
		source.Dispose();
		Outside.Watched = false;
		return wrong;
	}

	// What the layout is looked at in: the question while one is open, over the page.
	internal FrameworkElement TestFront() {
		return asking != null ? Question : Root;
	}

	// Resets and what "Undo" brings back, the row led to from the Play page, a greyed list, the links in a note.
	internal List<string> TestResets() {
		var wrong = new List<string>();
		Action<bool, string> check = (right, what) => { if (!right) wrong.Add(what); };
		LayOut(new Size(1280, 800));
		Func<string, bool> button = tag => Tagged(Bar, tag) != null;
		foreach (var where in new[] { "launcher", "changed" }) {
			S.Set("vsync", true);
			S.Set("ui_language", "ru");
			ChangeLanguage();
			Go(where);
			Reset(catalog.Items.Where(i => i.Changed).ToList(), () => T("reset.allDone"));
			check(!S.Bool("vsync") && S.Str("ui_language") == "", where + ": reset all leaves something");
			check(undo != null && button("undo") && message == T("reset.allDone"), where + ": no \"Undo\" after a reset of all with the language");
			S.Set("streamline", "C:\\chosen since");
			S.Set("keyboard_bindings", "changed since");
			Undo();
			check(S.Bool("vsync") && S.Str("ui_language") == "ru" && Strings.Language == UiLanguage.Russian, where + ": \"Undo\" does not bring back all");
			check(S.Str("streamline") == "C:\\chosen since" && S.Str("keyboard_bindings") == "changed since", where + ": \"Undo\" takes back what came after the reset");
			S.Set("vsync", false);
			S.Set("ui_language", "");
			S.Set("streamline", "");
			ChangeLanguage();
		}
		S.Set("vsync", true);
		S.Set("quality", "low");
		Go("graphics");
		LayOut(new Size(1280, 800));
		check(resetPage.IsVisible || resetPage.Visibility == Visibility.Visible, "no \"Reset this page\" on a changed page");
		resetPage.RaiseEvent(new RoutedEventArgs(ButtonBase.ClickEvent));
		check(S.Str("quality") == "standard" && S.Bool("vsync"), "\"Reset this page\": quality " + S.Str("quality") + ", another page's vsync " + S.Bool("vsync"));
		S.Set("vsync", false);
		Go("graphics");
		LayOut(new Size(1280, 800));
		var led = context.RtxGpu ? "streamline" : "fsrdir";
		Highlight(led);
		var frame = rows.First(r => r.Item.Id == led).Frame;
		var background = ((Border)frame.Template.FindName("Bd", frame));
		check(!SystemParameters.ClientAreaAnimation || background.ReadLocalValue(Border.BackgroundProperty) != DependencyProperty.UnsetValue, "the row led to does not glow");
		SetCurrent("upscaler");
		check(background.ReadLocalValue(Border.BackgroundProperty) == DependencyProperty.UnsetValue, "two rows are lit");
		// Greyed: nothing in it can be chosen, whatever the list is told.
		foreach (var info in catalog.Pages) {
			opened.Add(info.Id);
			Go(info.Id);
			LayOut(new Size(1280, 800));
			foreach (var row in rows.ToList()) {
				var options = row.Item.Options == null ? new List<Option>() : row.Item.Options();
				foreach (var option in options.Where(o => row.Item.Blocked() != null || o.Blocked != null)) {
					var before = S.Copy();
					var box = Stops(row.Frame).OfType<ComboBox>().FirstOrDefault();
					if (box != null) box.SelectedItem = box.Items.Cast<Option>().First(o => Equals(o.Value, option.Value));
					else Choose(row.Item, option.Value);
					check(S.Copy().All(pair => Equals(pair.Value, before[pair.Key])), row.Item.Id + ": \"" + option.Label + "\" is greyed and can be chosen");
				}
			}
			foreach (var item in info.Items.Where(i => i.Issues.Length != 0)) {
				SetCurrent(item.Id);
				noteOpen = true;
				RefreshNote();
				LayOut(new Size(1280, 800));
				check(item.Issues.All(issue => Tagged(note, "note.issue" + issue) is Button && ((Button)Tagged(note, "note.issue" + issue)).Focusable), item.Id + ": its issue's link cannot be reached by keys");
			}
		}
		saveTimer.Stop();
		return wrong;
	}

	internal bool TestInSheet(DependencyObject element) {
		return sheet != null && page != "play" && Within(element, sheet);
	}

	// The design's own rules: the settings in the middle of the room beside the menu, the note no wider than a fifth, the
	// lines level with the bar's, no page taller than the window without a way to scroll.
	internal IEnumerable<string> TestDesign() {
		if (page == "play") {
			var top = hero.TranslatePoint(new Point(0, 0), Root).Y;
			if (top < 0) yield return "the Play page is taller than the window by " + -top;
			yield break;
		}
		var left = sheetGrid.TranslatePoint(new Point(Inset, 0), Root).X - MenuWidth;
		var right = width - BarRoom - sheetGrid.TranslatePoint(new Point(sheetGrid.ActualWidth, 0), Root).X;
		if (Math.Abs(left - right) > 14) yield return "not in the middle: " + left + " left, " + right + " right";
		var text = barGrid.TranslatePoint(new Point(0, 0), Root).X - sheetGrid.TranslatePoint(new Point(0, 0), Root).X;
		if (Math.Abs(text) > 1.5) yield return "the bar is off by " + text;
		if (noteScroll.ActualWidth > 0.21 * width) yield return "the note takes " + noteScroll.ActualWidth / width;
		if (noteScroll.ScrollableHeight > 0 && height > 600) yield return "the note needs to scroll by " + noteScroll.ScrollableHeight;
	}

	// A test again where another window came to the front meanwhile: the launcher then rightly takes no button.
	internal List<string> InFront(Func<List<string>> test) {
		for (int run = 0; run < 5; run++) {
			var gone = false;
			EventHandler left = (s, e) => gone = true;
			Activate();
			Deactivated += left;
			var wrong = test();
			Deactivated -= left;
			if (!gone && IsActive) return wrong;
		}
		return new List<string> { "the window does not stay in front: run it again" };
	}

	// B closes a dialog, whichever it is, and nothing is written by that.
	internal List<string> TestDialogs() {
		var wrong = new List<string>();
		Action<bool, string> check = (right, what) => { if (!right) wrong.Add("dialogs: " + what); };
		var cheats = System.IO.Path.Combine(context.Root, "cheats-of-the-tests.json");
		File.WriteAllText(cheats, "{\"mods\": [{\"name\": \"One\", \"enabled\": false}]}");
		var written = File.ReadAllText(cheats);
		foreach (var dialog in new Dictionary<string, Action> { { "a notice", () => Notice.Show(this, "Text") }, { "the cheats", () => CheatsWindow.Edit(this, cheats) },
			{ "the key bindings", () => new KeyboardControlsWindow(S) { Owner = this }.ShowDialog() } }) {
			// (B goes to the window in front: pressed once the dialog is that, which another program can delay.)
			var pressed = false;
			var waited = 0;
			var how = "";
			var timer = new System.Windows.Threading.DispatcherTimer { Interval = TimeSpan.FromMilliseconds(100) };
			timer.Tick += (s, e) => {
				var open = OwnedWindows.Cast<Window>().FirstOrDefault();
				if (open == null) return;
				if (!pressed && open.IsActive) {
					pressed = true;
					waited = 0;
					PadPress("ps", "back");
				} else if (++waited > (pressed ? 10 : 50)) {
					how = pressed ? "B does not close " + dialog.Key : dialog.Key + " does not come to the front: run it again";
					open.Close();
				} else if (!pressed) open.Activate();
			};
			timer.Start();
			dialog.Value();
			timer.Stop();
			check(how == "", how);
		}
		check(File.ReadAllText(cheats) == written, "closing the cheats writes the file");
		File.Delete(cheats);
		Activate();
		return wrong;
	}

	// A controller's buttons: a list opened, moved in, chosen from and left; a switch; the reset; the pages; its button row.
	internal List<string> TestButtons() {
		var wrong = new List<string>();
		Action<bool, string> check = (right, what) => { if (!right) wrong.Add("controller: " + what); };
		var kept = S.Copy();
		Go("display");
		FocusRow("resolution");
		var item = catalog.Find("resolution");
		item.Set("1920x1080");
		RefreshSettings();
		Action<string> pad = press => {
			PadPress("ps", press);
			UpdateLayout();
			System.Windows.Threading.Dispatcher.CurrentDispatcher.Invoke(new Action(() => { }), System.Windows.Threading.DispatcherPriority.ApplicationIdle);
		};
		var box = Stops(rows.First(r => r.Item == item).Frame).First() as ComboBox;
		pad("ok");
		check(box.IsDropDownOpen, "A does not open the list");
		pad("down");
		check((string)item.Get() == "1920x1080", "moving in the list chooses already");
		pad("ok");
		check(!box.IsDropDownOpen && (string)item.Get() == "2560x1440", "A in the list chose " + item.Get());
		pad("ok");
		pad("up");
		pad("back");
		check(!box.IsDropDownOpen && (string)item.Get() == "2560x1440", "B in the list leaves " + item.Get());
		check(Hints.Visibility == Visibility.Visible && padKind == "ps", "the button row is gone after a list");
		pad("left");
		check((string)item.Get() == "1920x1080", "left on a list gives " + item.Get());
		pad("reset");
		check(!item.Changed, "X does not reset");
		foreach (var info in catalog.Pages) {
			opened.Add(info.Id);
			Go(info.Id);
			foreach (var one in info.Items.Where(i => i.Set != null && i.Blocked() == null && i.Id != "uilang" && i.Kind != Kind.Text).ToList()) {
				var before = S.Copy();
				var steps = one.Options != null ? one.Options().Where(o => o.Blocked == null).Select(o => o.Value).ToList() : one.Kind == Kind.Switch ? new List<object> { false, true }
					: new List<object> { one.Min, one.Min + one.Step, one.Min + 2 * one.Step };
				one.Set(steps[0]);
				RefreshSettings();
				FocusRow(one.Id);
				if (one.Kind == Kind.Switch && one.Buttons != null) FocusOn(Stops(rows.First(r => r.Item == one).Frame).OfType<CheckBox>().First());
				var sideways = !(one.Kind == Kind.Switch && one.Buttons != null); // (the cheats: left and right lead to the button beside)
				var way = new List<object>();
				for (int i = 1; i < steps.Count; i++) { PadPress("ps", sideways ? "right" : "ok"); way.Add(one.Get()); }
				check(way.SequenceEqual(steps.Skip(1)), one.Id + ": right gives " + string.Join(" ", way));
				way.Clear();
				for (int i = 1; i < steps.Count; i++) {
					// (Asked first on a card of 12 GB: the focus on Cancel, one to the left the yes, and back on the row after it.)
					var asks = one.Warning(steps[steps.Count - 1 - i]) != null;
					PadPress("ps", sideways ? "left" : "ok");
					if (asks) {
						Dispatcher.Invoke(new Action(() => { }), System.Windows.Threading.DispatcherPriority.ApplicationIdle);
						check(asking != null && Keyboard.FocusedElement == cancel && Equals(one.Get(), steps[steps.Count - i]), one.Id + ": the question does not take the focus");
						PadPress("ps", "left");
						check(Keyboard.FocusedElement == accept, one.Id + ": left does not lead to the yes");
						PadPress("ps", "ok");
						check(asking == null && RowOf(rows, Keyboard.FocusedElement as DependencyObject)?.Item == one, one.Id + ": the focus is not back on the row after the answer");
					}
					way.Add(one.Get());
				}
				check(way.SequenceEqual(Enumerable.Reverse(steps).Skip(1)), one.Id + ": left gives " + string.Join(" ", way));
				if (one.Kind == Kind.Switch) {
					PadPress("ps", "ok");
					check((bool)one.Get(), one.Id + ": A does not turn it on");
					PadPress("ps", "ok");
					check(!(bool)one.Get(), one.Id + ": A does not turn it off");
				}
				S.Restore(before);
				catalog.HeightsFromSettings();
				RefreshSettings();
			}
		}
		// The keyboard's own keys, as they come from it.
		Action<Key> key = pressed => {
			var target = Keyboard.FocusedElement as UIElement ?? this;
			target.RaiseEvent(new KeyEventArgs(Keyboard.PrimaryDevice, PresentationSource.FromVisual(this), 0, pressed) { RoutedEvent = Keyboard.PreviewKeyDownEvent });
			UpdateLayout();
		};
		Func<string> on = () => { var there = RowOf(rows, Keyboard.FocusedElement as DependencyObject); return there == null ? "none" : there.Item.Id; };
		Go("display");
		S.Set("hud", 0);
		RefreshSettings();
		FocusRow("hud");
		foreach (var step in new[] { "Right 1", "Right 2", "Left 1", "Delete 0", "Enter 1", "Space 2" }) {
			key((Key)Enum.Parse(typeof(Key), step.Split(' ')[0]));
			check(S.Int("hud") == int.Parse(step.Split(' ')[1]), "the key " + step + " gives " + S.Int("hud"));
		}
		key(Key.Up);
		check(on() == "lowlatency", "the key Up leads to " + on());
		key(Key.Down);
		check(on() == "hud", "the key Down leads to " + on());
		key(Key.PageDown);
		check(page == "graphics", "Page Down leads to " + page);
		key(Key.PageUp);
		check(page == "display", "Page Up leads to " + page);
		key(Key.Back);
		check(Within(Keyboard.FocusedElement as DependencyObject, Nav), "Backspace does not lead to the menu");
		Enter();
		key(Key.Escape);
		check(Within(Keyboard.FocusedElement as DependencyObject, Nav), "Esc does not lead to the menu");
		Go("display");
		FocusRow("vsync");
		pad("ok");
		check(S.Bool("vsync"), "A does not turn a switch on");
		pad("more");
		check(noteOpen, "Y does not open the note");
		pad("more");
		pad("next");
		check(page == "graphics" && IsKeyboardFocusWithinPage(), "RB leads to " + page);
		pad("back");
		check(Within(Keyboard.FocusedElement as DependencyObject, Nav), "B does not lead to the menu");
		pad("down");
		check(page == "audio", "down in the menu leads to " + page);
		OnKey(this, new KeyEventArgs(Keyboard.PrimaryDevice, PresentationSource.FromVisual(this), 0, Key.LeftShift) { RoutedEvent = Keyboard.PreviewKeyDownEvent });
		check(Hints.Visibility == Visibility.Collapsed, "the button row stays when a key is pressed");
		S.Restore(kept);
		undo = null;
		saveTimer.Stop();
		catalog.HeightsFromSettings();
		return wrong;
	}

	// The mouse over the rows, by the ways a hand moves it (told every 8 ms where it is, as Windows does).
	internal List<string> TestMouse() {
		var wrong = new List<string>();
		Action<bool, string> check = (right, what) => { if (!right) wrong.Add("mouse: " + what); };
		opened.Clear();
		noteOpen = false;
		Go("display");
		UpdateLayout();
		Ui.SetFocusShown(this, false);
		var time = 1000;
		path.Clear(); // (another size's run, by its own clock)
		var seen = new List<string>();
		Func<string> lit = () => string.Join("+", rows.Where(r => Ui.GetCurrent(r.Frame)).Select(r => r.Item.Id));
		Action look = () => {
			if (seen.Count == 0 || seen[seen.Count - 1] != lit()) seen.Add(lit());
			var row = rows.FirstOrDefault(r => r.Item.Id == lit());
			UpdateLayout();
			var shown = string.Join("+", rows.Where(r => ((((Border)r.Frame.Template.FindName("Bd", r.Frame)).Background as SolidColorBrush)?.Color.A ?? 0) > 8).Select(r => r.Item.Id));
			check(shown == lit(), "drawn lit: " + shown + ", meant: " + lit());
			check(row != null && ((TextBlock)note.Children[0]).Text == row.Item.Name(), "lit " + lit() + ", the note about " + ((TextBlock)note.Children[0]).Text);
		};
		Action<Point, Point, double> go = (from, to, speed) => {
			var steps = Math.Max(1, (int)Math.Ceiling((to - from).Length / speed / 8));
			for (int i = 0; i <= steps; i++) {
				time += 8;
				MouseAt(from + (to - from) * i / steps, time);
				look();
			}
		};
		Action<int> rest = ms => {
			var watch = System.Diagnostics.Stopwatch.StartNew();
			while (watch.ElapsedMilliseconds < ms) Dispatcher.Invoke(new Action(() => { }), System.Windows.Threading.DispatcherPriority.ApplicationIdle);
			time += ms;
			look();
		};
		Func<FrameworkElement, double, Point> at = (element, share) => element.TranslatePoint(new Point(element.ActualWidth * share, element.ActualHeight / 2), Root);
		var visible = rows.Where(r => at(r.Frame, 0.2).Y < height - Bar.Height - 10).ToList();
		var names = visible.Select(r => r.Item.Id).ToList();
		foreach (var speed in new[] { 0.2, 1.0 }) {
			go(at(visible[0].Frame, 0.2), at(visible[0].Frame, 0.21), 1);
			rest(80);
			seen.Clear();
			go(at(visible[0].Frame, 0.2), at(visible[visible.Count - 1].Frame, 0.2), speed);
			check(seen.SequenceEqual(names), "down the rows at " + speed + ": " + string.Join(" ", seen));
			seen.Clear();
			go(at(visible[visible.Count - 1].Frame, 0.2), at(visible[0].Frame, 0.25), speed);
			check(seen.SequenceEqual(Enumerable.Reverse(names)), "up the rows at " + speed + ": " + string.Join(" ", seen));
		}
		// Off the rows, onto the menu and a heading: as it was.
		var last = visible[visible.Count - 1];
		go(at(visible[0].Frame, 0.2), at(last.Frame, 0.2), 0.8);
		go(at(last.Frame, 0.2), new Point(100, at(last.Frame, 0.2).Y), 1.5);
		rest(120);
		check(lit() == last.Item.Id, "off the rows, lit: " + lit());
		// From the menu straight to a control: the first row it comes onto lights with it.
		seen.Clear();
		go(new Point(100, at(visible[2].Frame, 0).Y), at(visible[2].Frame, 0.9), 2.5);
		check(lit() == visible[2].Item.Id && seen.Count == 2, "from the menu to a row: " + string.Join(" ", seen));
		// From a low row up to the note's link: only its own row.
		var low = visible[Math.Min(5, visible.Count - 1)];
		go(at(visible[2].Frame, 0.9), at(low.Frame, 0.6), 0.8);
		rest(80);
		var link = (FrameworkElement)Tagged(note, "note.more");
		seen.Clear();
		go(at(low.Frame, 0.6), at(link, 0.5), 1.2);
		rest(120);
		check(seen.SequenceEqual(new[] { low.Item.Id }), "on the way to the note: " + string.Join(" ", seen));
		// The same way, but stopping at an upper row's control: that row, without a move more.
		go(at(link, 0.5), at(low.Frame, 0.5), 0.8);
		rest(80);
		go(at(low.Frame, 0.5), at(visible[1].Frame, 0.93), 1.2);
		rest(120);
		check(lit() == visible[1].Item.Id, "stopped at an upper row, lit: " + lit());
		// The keys move on and the page with them, the mouse lying still: the focus's row. A nudge changes nothing, a move does.
		Ui.SetFocusShown(this, true);
		FocusRow(rows[rows.Count - 1].Item.Id);
		Press("up");
		Press("down");
		UpdateLayout();
		MouseAt(mouseAt, time += 8);
		rest(120);
		check(lit() == rows[rows.Count - 1].Item.Id, "a still mouse took the light from the focus: " + lit());
		MouseAt(mouseAt + new Vector(2, 1), time += 8);
		check(Ui.GetFocusShown(this) && lit() == rows[rows.Count - 1].Item.Id, "a nudge took over from the keys");
		go(mouseAt, mouseAt + new Vector(-40, 30), 0.5);
		check(!Ui.GetFocusShown(this), "the focus's frame stays when the mouse is used");
		return wrong;
	}

	// Down through every line of every page and along each, by the directions a controller gives.
	internal List<string> TestDirections(out int views) {
		views = 0;
		var wrong = new List<string>();
		foreach (var open in new[] { false, true })
			foreach (var id in PageOrder.Concat(new[] { "changed" }).ToList()) {
				opened.Clear();
				if (open) foreach (var p in catalog.Pages) opened.Add(p.Id);
				Go(id);
				UpdateLayout();
				var wanted = Seen(id == "play" ? (DependencyObject)PlayHost : PageHost).Concat(id == "play" ? new List<Control>() : Seen(Bar)).ToList();
				if (wanted.Count < (id == "changed" ? 1 : 3)) wrong.Add(id + ": only " + wanted.Count + " controls seen");
				var reached = new HashSet<Control>();
				FocusOn(lines.SelectMany(Stops).First());
				for (int step = 0; step < 80; step++) {
					UpdateLayout();
					var before = Keyboard.FocusedElement;
					if (before == null) {
						wrong.Add(id + ": no focus (another program's window is in front: run it again)");
						break;
					}
					// (Along the line from its left end.)
					FocusOn(Stops(LineOf(before as DependencyObject)).First());
					for (int along = 0; along < 6; along++) {
						UpdateLayout();
						var focused = Keyboard.FocusedElement as Control;
						if (focused == null) break;
						reached.Add(focused);
						views++;
						var place = focused.TransformToAncestor(Root).TransformBounds(new Rect(focused.RenderSize));
						if (place.Top < -1 || place.Bottom > height + 1 || page != "play" && Within(focused, sheet) && place.Bottom > height - Bar.Height + 1) wrong.Add(id + ": out of view: " + focused.Tag);
						var next = Stops(LineOf(focused)).SkipWhile(c => c != focused).Skip(1).FirstOrDefault();
						if (next == null) break;
						// (Where there is another control to the right, "right" must lead to it, and "left" back.)
						Press("right");
						if (Keyboard.FocusedElement != next) wrong.Add(id + ": right does not lead from " + focused.Tag + " to " + next.Tag);
						Press("left");
						if (Keyboard.FocusedElement != focused) wrong.Add(id + ": left does not lead back to " + focused.Tag);
						FocusOn(next);
					}
					FocusOn((Control)before);
					Press("down");
					if (Keyboard.FocusedElement == before) break;
				}
				var groups = new HashSet<object>(reached.Select(Together));
				wrong.AddRange(wanted.Where(c => !groups.Contains(Together(c))).Select(c => id + ": not reached: " + c.GetType().Name + " " + c.Tag));
				Press("back");
				if (!Within(Keyboard.FocusedElement as DependencyObject, id == "changed" ? (DependencyObject)Root : Nav)) wrong.Add(id + ": B does not lead to the menu");
			}
		return wrong;
	}
}

}
