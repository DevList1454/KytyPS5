// SPDX-License-Identifier: GPL-2.0-or-later
using System;
using System.Linq;
using System.Text.RegularExpressions;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Shapes;

namespace KytyLauncher {

// The Play page: the game's name and Play, the checks, and the settings at a glance. On the first run, and whenever the
// shaders need doing again, three steps in their place (choose the game, precompile, play).
partial class MainWindow {
	bool playBuilt;
	bool choosing;        // "Change" pressed: step 1 again, with the game still there to go back to
	double leadHeight;    // from the title down to the window's lower edge
	StackPanel hero;
	TextBlock heroTitle;
	Button bigPlay, primary; // (Play where the game is ready; the page's red button: Play, or the step to take now)

	bool ChoosingGame { get { return choosing || !game.Playable && !gameLoading; } }
	bool ChoosingFirst { get { return !game.Playable && !gameLoading && page == "play"; } }
	bool ShadersToDo { get { return storeState == StoreState.None || storeState == StoreState.Outdated || storeState == StoreState.OutdatedAll; } }

	TextBlock Text(string text, string style = "Desc") {
		return new TextBlock { Text = text, Style = Res<Style>(style) };
	}

	Button MakeButton(string text, string style, string tag, Action click) {
		var button = new Button { Content = text, Style = Res<Style>(style), Tag = tag };
		button.Click += (s, e) => click();
		return button;
	}

	// Elements side by side, `gap` apart, each as wide as its share.
	static Grid Shared(double gap, double[] shares, params UIElement[] children) {
		var grid = new Grid();
		for (int i = 0; i < children.Length; i++) {
			if (i > 0) grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(gap) });
			grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(shares[i], GridUnitType.Star) });
			Grid.SetColumn(children[i], i * 2);
			grid.Children.Add(children[i]);
		}
		return grid;
	}

	static readonly double[] Five = { 1, 1.12, 0.92, 0.92, 1.04 }, Three = { 1, 1, 1 };

	void BuildPlay() {
		var focused = FocusedTag(PlayHost);
		playBuilt = true;
		PlayHost.Children.Clear();
		lines.Clear();
		hero = new StackPanel { Margin = new Thickness(36, 0, 36, 26), VerticalAlignment = ChoosingFirst ? VerticalAlignment.Center : VerticalAlignment.Bottom };
		hero.SizeChanged += (s, e) => MeasureLead();
		heroTitle = new TextBlock { FontFamily = Res<FontFamily>("SerifFont"), Foreground = Brushes.White };
		// (A longer name in another language shrinks to one line.)
		var titleBox = new Viewbox { Child = heroTitle, StretchDirection = StretchDirection.DownOnly, HorizontalAlignment = HorizontalAlignment.Left };
		var line = new TextBlock { Style = Res<Style>("Body"), Foreground = new SolidColorBrush(Color.FromRgb(0xDC, 0xDE, 0xDB)), Margin = new Thickness(0, 7, 0, 0) };
		var titles = new StackPanel { VerticalAlignment = VerticalAlignment.Bottom };
		titles.Children.Add(titleBox);
		titles.Children.Add(line);
		var name = game.Name.Length != 0 ? game.Name : game.Found ? game.TitleId : NameOf(game.Path);
		bigPlay = primary = null;
		if (ChoosingGame || ShadersToDo) {
			heroTitle.Text = ChoosingFirst ? T("play.first") : name;
			line.Text = ChoosingFirst ? T("play.first.s") : storeState == StoreState.Outdated || storeState == StoreState.OutdatedAll ? T("play.update")
				: storeState == StoreState.None ? T("play.oneLeft") : T("play.fine");
			hero.Children.Add(titles);
			Line(Steps());
			var checks = Shared(28, Three, GpuCheck(), RamCheck(), UpscalerCheck());
			checks.Margin = new Thickness(0, 26, 0, 0);
			Line(checks);
		} else {
			heroTitle.Text = name;
			line.Text = gameLoading || storeState == StoreState.Checking ? T("play.checking") : storeState == StoreState.Current && !RamLow ? T("play.ready") : T("play.fine");
			bigPlay = primary = MakeButton(T("play"), "PlayButton", "play", Play);
			bigPlay.FontSize = 30;
			bigPlay.Height = 78;
			bigPlay.Padding = new Thickness(0);
			bigPlay.VerticalAlignment = VerticalAlignment.Bottom;
			var lead = new DockPanel();
			DockPanel.SetDock(bigPlay, Dock.Right);
			lead.Children.Add(bigPlay);
			titles.Margin = new Thickness(0, 0, 32, 0);
			lead.Children.Add(titles);
			Line(lead);
			var checks = Shared(16, Five, GameCheck(), GpuCheck(), RamCheck(), ShaderCheck(), UpscalerCheck());
			checks.Margin = new Thickness(0, 26, 0, 0);
			Line(checks);
			var hair = new Border { Margin = new Thickness(0, 18, 0, 14), Background = new LinearGradientBrush(Color.FromArgb(0x29, 255, 255, 255),
				Color.FromArgb(0x14, 255, 255, 255), 0) };
			hair.SetResourceReference(HeightProperty, "Hair");
			hero.Children.Add(hair);
			Line(Glance());
		}
		PlayHost.Children.Add(hero);
		FitPlay();
		FitScene();
		if (focused != null) FocusTag(PlayHost, focused);
		else if (IsLoaded && (Keyboard.FocusedElement == null || Keyboard.FocusedElement == this)) primary.Focus();
	}

	// (Its folder's or file's name; a path in the settings file can hold characters no path has.)
	static string NameOf(string path) {
		return path.IndexOfAny(System.IO.Path.GetInvalidPathChars()) >= 0 ? path : System.IO.Path.GetFileNameWithoutExtension(path);
	}

	void Line(FrameworkElement element) {
		hero.Children.Add(element);
		lines.Add(element);
	}

	void FitPlay() {
		if (hero == null) return;
		heroTitle.FontSize = Math.Max(44, Math.Min(54, 0.056 * width - 17));
		if (bigPlay != null) bigPlay.Width = Math.Max(230, Math.Min(300, 0.33 * width - 122));
	}

	void MeasureLead() {
		if (page != "play" || hero.VerticalAlignment != VerticalAlignment.Bottom) return;
		var now = hero.ActualHeight + hero.Margin.Bottom + (Hints.Visibility == Visibility.Visible ? Hints.Height : 0);
		if (Math.Abs(now - leadHeight) < 0.5) return;
		leadHeight = now;
		FitScene();
	}

	void FocusPlay() {
		UpdateLayout();
		FocusOn(primary);
	}

	// ------------------------------------------------------------------ the checks

	enum Mark { Good, Warn, Wait }

	FrameworkElement Check(Mark mark, string name, string text, UIElement extra = null) {
		var circle = new Border { Width = 28, Height = 28, CornerRadius = new CornerRadius(14), Margin = new Thickness(0, 0, 10, 0),
			Background = Res<Brush>(mark == Mark.Good ? "GoodFillBrush" : mark == Mark.Warn ? "WarnFillBrush" : "WaitFillBrush"),
			Child = new TextBlock { Text = mark == Mark.Good ? "✓" : mark == Mark.Warn ? "!" : "–", FontWeight = FontWeights.Bold, HorizontalAlignment = HorizontalAlignment.Center,
				VerticalAlignment = VerticalAlignment.Center, Foreground = Res<Brush>(mark == Mark.Good ? "GoodBrush" : mark == Mark.Warn ? "WarnBrush" : "TextDimBrush") } };
		var head = new DockPanel();
		DockPanel.SetDock(circle, Dock.Left);
		head.Children.Add(circle);
		head.Children.Add(new TextBlock { Text = name, Style = Res<Style>("Body"), FontWeight = FontWeights.SemiBold, Foreground = Brushes.White, VerticalAlignment = VerticalAlignment.Center });
		var stack = new StackPanel();
		stack.Children.Add(head);
		var value = Text(text);
		value.Margin = new Thickness(0, 3, 0, 0);
		stack.Children.Add(value);
		if (extra != null) stack.Children.Add(extra);
		AutomationProperties.SetName(stack, name + ": " + text);
		return stack;
	}

	FrameworkElement GameCheck() {
		if (gameLoading) return Check(Mark.Wait, T("check.game"), T("check.shaders.checking"));
		return Check(game.Found ? Mark.Good : Mark.Warn, T("check.game"), game.Found ? F("check.game.ok", game.ShortVersion) : T("check.game.unread"), MakeButton(T("button.change"), "LinkButton", "change", () => {
			choosing = true;
			BuildPlay();
			FocusPlay();
		}));
	}

	// "RX 9070 XT, 16 GB": the card without its maker's name.
	FrameworkElement GpuCheck() {
		var card = context.Gpus.FirstOrDefault(g => g.Name == S.Str("gpu")) ?? context.Gpus.FirstOrDefault();
		if (card == null) return Check(Mark.Warn, T("check.gpu"), T("check.gpu.none"));
		var name = Regex.Replace(card.Name, @"^(NVIDIA GeForce|NVIDIA|AMD Radeon|AMD|Intel\(R\)|Intel)\s+(?=\S)", "");
		return Check(Mark.Good, T("check.gpu"), card.Memory >= 1UL << 30 ? F("check.gpu.ok", name, Math.Round(card.Memory / 1073741824.0)) : name);
	}

	double RamGb { get { return Math.Round(context.RamBytes / 1073741824.0); } }
	bool RamLow { get { return RamGb <= 20; } }

	FrameworkElement RamCheck() {
		return Check(RamLow ? Mark.Warn : Mark.Good, T("check.ram"), F(RamLow ? "check.ram.low" : "check.ram.ok", RamGb));
	}

	FrameworkElement ShaderCheck() {
		if (gameLoading || storeState == StoreState.Checking) return Check(Mark.Wait, T("check.shaders"), T("check.shaders.checking"));
		return storeState == StoreState.Current ? Check(Mark.Good, T("check.shaders"), T("check.shaders.ok"))
			: Check(Mark.Wait, T("check.shaders"), T("check.shaders.unknown"));
	}

	// FSR 4 or DLSS: ready, or a suggestion to set it up that can be put away for good.
	FrameworkElement UpscalerCheck() {
		if (context.FrameGenAvailable) return Check(Mark.Good, "DLSS", T("check.ready"));
		if (context.Fsr.Runtime && context.OffersFsr4) return Check(Mark.Good, "FSR", T("check.fsr4"));
		// (Suggested for the Radeon cards AMD lists for FSR 4; the Graphics page offers it to every AMD card.)
		var rtx = context.RtxGpu;
		var name = rtx ? "DLSS" : "FSR 4";
		var hide = rtx ? "hide_dlss_setup" : "hide_fsr4_setup";
		var fits = rtx || context.Gpus.Any(g => Regex.IsMatch(g.Name, @"\bRX\s*[679]\d{3}\b"));
		if (!fits || S.Bool(hide)) return Check(Mark.Good, "FSR", T("check.fsr3"));
		var setUp = MakeButton(F("check.setup", name), "LinkButton", "setup", () => {
			Go("graphics");
			Highlight(rtx ? "streamline" : "fsrdir");
		});
		var cross = MakeButton("✕", "BareButton", "dismiss", () => {
			S.Set(hide, true);
			SaveSoon();
			BuildPlay();
			if (padKind != "" || Ui.GetFocusShown(this)) FocusPlay();
		});
		cross.Margin = new Thickness(18, 0, 0, 0);
		cross.VerticalAlignment = VerticalAlignment.Center;
		cross.ToolTip = F("check.dismiss", name);
		AutomationProperties.SetName(cross, F("check.dismiss", name));
		var both = new StackPanel { Orientation = Orientation.Horizontal };
		both.Children.Add(setUp);
		both.Children.Add(cross);
		return Check(Mark.Good, "FSR", T("check.fsr3"), both);
	}

	// ------------------------------------------------------------------ the settings at a glance

	FrameworkElement Glance() {
		var quality = (string)catalog.Find("quality").Get();
		var translation = (string)catalog.Find("translation").Get();
		var moving = T(translation == "weave" ? "glance.weave" : translation == "mode4" ? "glance.mode4" : "glance.off");
		if (commands.ReserveOn) moving = F("glance.core", moving);
		return Shared(16, Five,
			Tile("display", F("glance.display", S.Str("resolution").Replace("x", " × "), catalog.Find("fps").Get())),
			Tile("graphics", F("glance.graphics", T(quality == "standard" ? "quality.short" : "quality." + quality), catalog.RenderSize().Value)),
			Tile("audio", catalog.Find("audiooutput").Word(catalog.Find("audiooutput").Get())),
			Tile("controls", T(S.Bool("keyboard_prompts") ? "glance.keyboard" : "glance.controller")),
			Tile("emulation", moving));
	}

	FrameworkElement Tile(string id, string text) {
		var info = catalog.Pages.First(p => p.Id == id);
		var head = new StackPanel { Orientation = Orientation.Horizontal };
		head.Children.Add(Text(info.Title));
		if (info.Items.Any(i => i.Changed)) head.Children.Add(Dot(8));
		var stack = new StackPanel();
		stack.Children.Add(head);
		var value = Text(text);
		value.Foreground = Brushes.White;
		stack.Children.Add(value);
		var button = new Button { Content = stack, Style = Res<Style>("BareButton"), Tag = "tile." + id };
		AutomationProperties.SetName(button, info.Title + ": " + text);
		button.Click += (s, e) => {
			Go(id);
			Enter();
		};
		return button;
	}

	// The blue dot: this differs from its default.
	FrameworkElement Dot(double left) {
		var dot = new Ellipse { Width = 10, Height = 10, Fill = Res<Brush>("MarkBrush"), Margin = new Thickness(left, 0, 0, 0), VerticalAlignment = VerticalAlignment.Center };
		AutomationProperties.SetName(dot, T("changed"));
		return dot;
	}

	// ------------------------------------------------------------------ the three steps

	enum Stage { Done, Now, Wait }

	FrameworkElement Steps() {
		var first = ChoosingGame;
		var bad = !game.Playable && S.GamePath.Length != 0;
		var folder = MakeButton(T("button.choose"), "StepButton", "folder", BrowseGame);
		primary = folder;
		var zar = MakeButton(T("button.zarFile"), "FlatButton", "zar", BrowseZar);
		var gameStep = first
			? choosing ? Step(1, Stage.Now, T("step.game"), T("step.game.s"), folder, zar, MakeButton(T("back"), "FlatButton", "back", StopChoosing))
				: Step(1, Stage.Now, T("step.game"), T(bad ? "step.game.bad" : "step.game.s"), folder, zar)
			: Step(1, Stage.Done, T("step.gameDone"), F("step.gameDone.s", game.Name.Length != 0 ? game.Name : game.TitleId, game.ShortVersion),
				MakeButton(T("button.change"), "FlatButton", "change", () => {
					choosing = true;
					BuildPlay();
					FocusPlay();
				}));
		var time = PrecompileTime();
		var shaders = storeState == StoreState.Outdated ? T("step.shaders.new") : storeState == StoreState.OutdatedAll ? F("step.shaders.all", time) : F("step.shaders.s", time);
		var shaderStep = choosing && !ShadersToDo ? Step(2, Stage.Done, T("step.shaders"), T("check.shaders.ok"))
			: first ? Step(2, Stage.Wait, T("step.shaders"), shaders)
			: Step(2, Stage.Now, T("step.shaders"), shaders, primary = MakeButton(T("button.compile"), "StepButton", "precompile", () => Precompile("")));
		var playStep = first ? Step(3, Stage.Wait, T("step.play"), T("step.play.s"))
			: Step(3, Stage.Wait, T("step.play"), T(storeState == StoreState.None ? "step.play.stutter" : "step.play.old"), MakeButton(T("play.anyway"), "FlatButton", "play", Play));
		var steps = Shared(28, Three, gameStep, shaderStep, playStep);
		steps.Margin = new Thickness(0, 24, 0, 0);
		return steps;
	}

	void StopChoosing() {
		choosing = false;
		BuildPlay();
		FocusPlay();
	}

	FrameworkElement Step(int number, Stage stage, string title, string text, params UIElement[] buttons) {
		var brush = stage == Stage.Done ? Res<Brush>("GoodLineBrush") : stage == Stage.Now ? Brushes.White : Res<Brush>("BorderHoverBrush");
		var circle = new Border { Width = 42, Height = 42, CornerRadius = new CornerRadius(21), BorderThickness = new Thickness(2), BorderBrush = brush, HorizontalAlignment = HorizontalAlignment.Left,
			Background = stage == Stage.Now ? Brushes.White : stage == Stage.Done ? Res<Brush>("GoodFillBrush") : Brushes.Transparent,
			Child = new TextBlock { Text = stage == Stage.Done ? "✓" : number.ToString(), FontSize = 20, FontWeight = FontWeights.SemiBold, HorizontalAlignment = HorizontalAlignment.Center,
				VerticalAlignment = VerticalAlignment.Center, Foreground = stage == Stage.Now ? Res<Brush>("WindowBrush") : stage == Stage.Done ? Res<Brush>("GoodBrush") : Res<Brush>("TextDimBrush") } };
		var head = new Grid();
		// (The line to the next step.)
		if (number < 3) head.Children.Add(new Rectangle { Height = 2, Margin = new Thickness(54, 0, -16, 0), VerticalAlignment = VerticalAlignment.Center,
			Fill = stage == Stage.Done ? Res<Brush>("GoodLineBrush") : new SolidColorBrush(Color.FromArgb(0x33, 255, 255, 255)) });
		head.Children.Add(circle);
		var dock = new DockPanel();
		DockPanel.SetDock(head, Dock.Top);
		dock.Children.Add(head);
		if (buttons.Length != 0) {
			var row = new WrapPanel { Margin = new Thickness(0, 6, 0, 0), HorizontalAlignment = HorizontalAlignment.Left };
			foreach (var button in buttons) {
				((FrameworkElement)button).Margin = new Thickness(0, 6, button == buttons[buttons.Length - 1] ? 0 : 9, 0);
				row.Children.Add(button);
			}
			DockPanel.SetDock(row, Dock.Bottom);
			dock.Children.Add(row);
		}
		var words = new StackPanel();
		words.Children.Add(new TextBlock { Text = title, Style = Res<Style>("Body"), FontSize = 20, FontWeight = FontWeights.SemiBold, Margin = new Thickness(0, 12, 0, 4),
			Foreground = stage == Stage.Wait ? Res<Brush>("TextDimBrush") : Brushes.White });
		words.Children.Add(Text(text, stage == Stage.Now ? "Body" : "Desc"));
		dock.Children.Add(words);
		return dock;
	}

	void BrowseGame() {
		var current = S.GamePath;
		var chosen = FolderPicker.Pick(this, T("dialog.game"), System.IO.Directory.Exists(current) ? current : null);
		if (chosen != null) SetGame(chosen);
	}

	void BrowseZar() {
		var current = S.GamePath;
		var dialog = new Microsoft.Win32.OpenFileDialog { Title = T("dialog.zar"), Filter = "ZArchive (*.zar)|*.zar" };
		if (System.IO.File.Exists(current)) dialog.InitialDirectory = System.IO.Path.GetDirectoryName(current);
		if (dialog.ShowDialog(this) == true) SetGame(dialog.FileName);
	}
}

}
