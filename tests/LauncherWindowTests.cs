// SPDX-License-Identifier: GPL-2.0-or-later
// The Windows launcher's window, drawn without being shown (built into a KytyLauncher.exe of its own by
// Test-LauncherWindow.ps1, never into a release's):
//   --test layout <file> <languages> <pc> ...   every page, size and state of the PCs named (LauncherContext.Simulate): no text
//                                         cut off, outside its place or under another, none smaller than the design's
//   --test file <file>                    the window opened, every page looked at, and closed: launcher-settings.json as it was
//   --test keys <file> <pc> ...           every control of every page reached by the directions alone, and shown while it is
// What went wrong is written to <file>; the exit code is 0 when nothing did.
using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Text;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Controls.Primitives;
using System.Windows.Input;
using System.Windows.Media;

namespace KytyLauncher {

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
		try {
			switch (args[1]) {
				case "layout": Layout(args[3].Split('+'), args.Skip(4).ToArray()); break;
				case "file": File1(); break;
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

	static MainWindow Window(string pc, string language) {
		LauncherContext.Simulate = pc;
		var context = new LauncherContext();
		context.Settings.ReadOnly = true;
		if (pc.Contains("nogame")) context.Settings.Set("game", "");
		if (pc.Contains("badgame")) context.Settings.Set("game", "C:\\not\\a\\game");
		Strings.Language = Strings.Named(language);
		return new MainWindow(context);
	}

	static void Layout(string[] languages, string[] pcs) {
		foreach (var pc in pcs)
			foreach (var language in languages) {
				var window = Window(pc, language);
				foreach (var view in window.TestViews())
					foreach (var size in Sizes) {
						window.LayOut(size);
						views++;
						Look(window, pc + " " + language + " " + view + " " + size.Width + "x" + size.Height);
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
	static void Look(MainWindow window, string where) {
		var root = (FrameworkElement)window.FindName("Root");
		var bar = (FrameworkElement)window.FindName("Bar");
		var all = new List<FrameworkElement>();
		Collect(root, all);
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
		var before = File.Exists(path) ? File.ReadAllBytes(path) : null;
		var window = new MainWindow(new LauncherContext()) { Left = -20000, Top = 0, WindowStartupLocation = WindowStartupLocation.Manual, ShowActivated = false, ShowInTaskbar = false };
		window.Show();
		foreach (var view in window.TestViews()) {
			window.UpdateLayout();
			views++;
		}
		window.Close();
		var after = File.Exists(path) ? File.ReadAllBytes(path) : null;
		if (before == null ? after != null : after == null || !before.SequenceEqual(after)) Problem("launcher-settings.json changed");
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
				foreach (var problem in window.TestController().Concat(window.TestMouse()).Concat(window.TestDirections(ref views))) Problem(pc + " " + size.Width + "x" + size.Height + ": " + problem);
			}
			window.Close();
		}
	}
}

partial class MainWindow {
	// Each page, with "Show more" open and closed, the note short and long, a controller's button row shown and not, and the
	// changed settings, one after another; its name as it is shown.
	internal IEnumerable<string> TestViews() {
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
		var kept = S.Copy();
		foreach (var item in catalog.Items.Where(i => i.Default != null && i.Id != "uilang").ToList()) {
			if (item.Kind == Kind.Switch) item.Set(!(bool)item.Default());
			else if (item.Kind == Kind.Slider) item.Set(item.Max == (int)item.Default() ? item.Min : item.Max);
			else if (item.Kind == Kind.Text) item.Set("-RenderHeight 900 -Set KYTY_DLSS_PRESET=E");
			else item.Set(item.Options().Last(o => o.Blocked == null).Value);
		}
		foreach (var id in new[] { "changed", "display", "graphics", "emulation", "play" }) {
			Go(id);
			yield return id + " all changed";
		}
		Go("audio");
		Reset(catalog.Items.Where(i => i.Changed && i.Id != "uilang").ToList(), T("reset.allDone"));
		yield return "after reset all";
		S.Restore(kept);
		undo = null;
		saveTimer.Stop();
		catalog.HeightsFromSettings();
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

	// The controller's test again where another window came to the front meanwhile: the launcher then rightly takes no button.
	internal List<string> TestController() {
		for (int run = 0; run < 5; run++) {
			var gone = false;
			EventHandler left = (s, e) => gone = true;
			Activate();
			Deactivated += left;
			var wrong = TestButtons();
			Deactivated -= left;
			if (!gone && IsActive) return wrong;
		}
		return new List<string> { "the window does not stay in front: run it again" };
	}

	// A controller's buttons: a list opened, moved in, chosen from and left; a switch; the reset; the pages; its button row.
	List<string> TestButtons() {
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
	internal List<string> TestDirections(ref int views) {
		var wrong = new List<string>();
		foreach (var open in new[] { false, true })
			foreach (var id in PageOrder.Concat(new[] { "changed" }).ToList()) {
				opened.Clear();
				if (open) foreach (var p in catalog.Pages) opened.Add(p.Id);
				Go(id);
				UpdateLayout();
				var wanted = lines.SelectMany(Stops).Where(c => !(c is RadioButton)).Concat(lines.SelectMany(Stops).Where(c => c is RadioButton)).ToList();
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
				wrong.AddRange(wanted.Where(c => !reached.Contains(c)).Select(c => id + ": not reached: " + c.GetType().Name + " " + c.Tag));
				Press("back");
				if (!Within(Keyboard.FocusedElement as DependencyObject, id == "changed" ? (DependencyObject)Root : Nav)) wrong.Add(id + ": B does not lead to the menu");
			}
		return wrong;
	}
}

}
