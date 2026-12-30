using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Threading.Tasks;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using System.Windows.Threading;

namespace KytyLauncher {

// The launcher's window: the menu on the left, the Play page (PlayPage.cs) or a page of settings (SettingsPage.cs, from
// Catalog.cs) beside it. The mouse, the keyboard and a controller (Navigation.cs, Gamepad.cs) all reach everything in it.
partial class MainWindow : Window {
	const double MenuWidth = 240;

	// (--screenshot pictures: no game art.)
	public static bool ScreenshotNoArt;

	readonly LauncherContext context;
	readonly Commands commands;
	Catalog catalog;
	readonly DispatcherTimer saveTimer = new DispatcherTimer { Interval = TimeSpan.FromMilliseconds(300) };
	GameInfo game = new GameInfo();
	bool gameLoading; // (a .zar's param.json is being read)
	StoreState storeState = StoreState.Unknown;
	Task<StoreState> storeTask;
	DateTime storeCheckedAt = DateTime.MinValue;

	// The page shown ("play", a PageInfo's id, or "changed": the settings that differ from their defaults), and where
	// "changed" goes back to.
	string page = "play", cameFrom = "play";
	bool filling; // the menu is being made or set from here: its selection is not a choice
	double zoom = 1, width = 1280, height = 800; // the scale, and the window's size in the layout's own units

	Settings S { get { return context.Settings; } }

	static string T(string key) {
		return Strings.T(key);
	}

	static string F(string key, params object[] values) {
		return Strings.F(key, values);
	}

	T2 Res<T2>(string key) where T2 : class {
		return FindResource(key) as T2;
	}

	public MainWindow(LauncherContext context) {
		InitializeComponent();
		this.context = context;
		commands = new Commands(context);
		saveTimer.Tick += (s, e) => SaveNow();
		Host.SizeChanged += (s, e) => Fit();
		Nav.SelectionChanged += (s, e) => {
			var item = Nav.SelectedItem as ListBoxItem;
			if (!filling && item != null) Go((string)item.Tag);
		};
		Activated += (s, e) => CheckStore(false);
		Closing += (s, e) => SaveNow();
		SourceInitialized += (s, e) => Native.DarkTitle(new System.Windows.Interop.WindowInteropHelper(this).Handle);
		// (A small screen: the window fits its work area, whatever its scaling.)
		var area = SystemParameters.WorkArea;
		MinHeight = Math.Min(MinHeight, area.Height);
		MinWidth = Math.Min(MinWidth, area.Width);
		if (Height > area.Height - 16) Height = Math.Max(MinHeight, area.Height - 16);
		if (Width > area.Width - 16) Width = Math.Max(MinWidth, area.Width - 16);
		ListenToKeys();
		Question.MouseLeftButtonDown += (s, e) => Answer(false); // (beside the panel)
		Build();
		// (Enter plays at once, as the window opens.)
		Loaded += (s, e) => primary.Focus();
	}

	// ------------------------------------------------------------------ building the window

	void Build() {
		catalog = new Catalog(context, commands) {
			PrecompileTime = PrecompileTime(),
			CheatState = CheatState,
			CheatFile = () => game.Found ? game.TitleId : "<title id>",
		};
		AppName.Text = T("app.name");
		AppBy.Text = T("app.by");
		AppVersion.Text = LauncherContext.Version;
		filling = true;
		Nav.Items.Clear();
		AddToMenu("play", T("page.play"));
		Nav.Items.Add(new ListBoxItem { Style = Res<Style>("NavLine") });
		foreach (var info in catalog.Pages) {
			if (info.Apart) Nav.Items.Add(new ListBoxItem { Style = Res<Style>("NavLine") });
			AddToMenu(info.Id, info.Title);
		}
		filling = false;
		LoadGame(S.GamePath);
		Go(page);
	}

	void AddToMenu(string id, string title) {
		Nav.Items.Add(new ListBoxItem { Content = title, Tag = id, Style = Res<Style>("NavItem") });
	}

	// The page `id` shown, from its top.
	void Go(string id) {
		if (id != "changed" && page != id) undo = null;
		if (id == "changed" && page != "changed") cameFrom = page;
		page = id;
		filling = true;
		Nav.SelectedItem = Nav.Items.Cast<ListBoxItem>().FirstOrDefault(item => (string)item.Tag == id);
		filling = false;
		var play = id == "play";
		PlayHost.Visibility = play ? Visibility.Visible : Visibility.Collapsed;
		PageHost.Visibility = Bar.Visibility = play ? Visibility.Collapsed : Visibility.Visible;
		if (play) BuildPlay();
		else BuildSettings(false);
		ShowVeil(play);
		ShowHints();
	}

	// ------------------------------------------------------------------ scale

	// Up from 1280 x 800 everything grows together, to one and a half times. Below it the page rearranges, down to
	// 1100 x 690; in a window smaller than that everything shrinks together, so it always fits.
	public static double ZoomFor(double width, double height) {
		var ratio = Math.Min(width / 1280, height / 800);
		return ratio >= 1 ? Math.Min(ratio, 1.5) : Math.Min(1, Math.Min(width / 1100, height / 690));
	}

	void Fit() {
		if (Host.ActualWidth < 1 || Host.ActualHeight < 1) return;
		zoom = ZoomFor(Host.ActualWidth, Host.ActualHeight);
		width = Host.ActualWidth / zoom;
		height = Host.ActualHeight / zoom;
		Root.LayoutTransform = Math.Abs(zoom - 1) < 0.001 ? Transform.Identity : new ScaleTransform(zoom, zoom);
		Root.Width = width;
		Root.Height = height;
		Resources["Hair"] = Math.Max(1, 1 / zoom);
		FitPlay();
		FitSettings();
		FitScene();
	}

	// ------------------------------------------------------------------ saving

	// A setting changed: written soon (once for a slider being dragged), and at once before anything reads the file.
	void SaveSoon() {
		saveTimer.Stop();
		saveTimer.Interval = TimeSpan.FromMilliseconds(300);
		saveTimer.Start();
	}

	bool unsaved; // the last writing failed: tried again every 2 s and as the window closes, and the bar says so

	void SaveNow() {
		if (!saveTimer.IsEnabled) return;
		saveTimer.Stop();
		var failed = !S.Save();
		if (failed) {
			saveTimer.Interval = TimeSpan.FromSeconds(2);
			saveTimer.Start();
		}
		if (failed == unsaved) return;
		unsaved = failed;
		if (page != "play" && Bar.Child != null) RefreshBar();
	}

	// ------------------------------------------------------------------ the game and its shaders

	void SetGame(string path) {
		S.Set("game", path);
		SaveSoon();
		choosing = false;
		LoadGame(path);
		if (page == "play") {
			BuildPlay();
			FocusPlay();
		}
	}

	// The game at `path`: its name, art and checks (a .zar's param.json comes from the precompile program, off this thread).
	void LoadGame(string path) {
		var zar = path.EndsWith(".zar", StringComparison.OrdinalIgnoreCase) && File.Exists(path);
		gameLoading = zar;
		if (!zar) {
			ApplyGame(GameInfo.Read(path, context.PrecompileTool, context.Root));
			return;
		}
		ApplyGame(new GameInfo { Path = path });
		var tool = context.PrecompileTool;
		Task.Run(() => GameInfo.Read(path, tool, context.Root)).ContinueWith(task => Dispatcher.BeginInvoke(new Action(() => {
			if (S.GamePath != path) return;
			gameLoading = false;
			playBuilt = false; // (the page said the game was being looked at, whatever its shaders' state)
			ApplyGame(task.Result);
		})));
	}

	void ApplyGame(GameInfo info) {
		game = info;
		ImageSource picture = null;
		if (info.Picture != null && !ScreenshotNoArt) {
			try {
				var image = new BitmapImage();
				image.BeginInit();
				image.CacheOption = BitmapCacheOption.OnLoad; // (the file stays free)
				image.DecodePixelWidth = 1920;
				image.UriSource = new Uri(info.Picture);
				image.EndInit();
				image.Freeze();
				picture = image;
			} catch (Exception) {
			}
		}
		SetPicture(picture);
		storeTask = null;
		CheckStore(true);
	}

	// The precompiled shaders' state, asked of the precompile program (at most every 30 s: also when the window comes back
	// to the front after a precompile).
	void CheckStore(bool force) {
		if (!game.Found) {
			SetStore(StoreState.Unknown);
			return;
		}
		if (!force && (storeTask != null && !storeTask.IsCompleted || (DateTime.Now - storeCheckedAt).TotalSeconds < 30)) return;
		storeCheckedAt = DateTime.Now;
		if (storeTask == null) SetStore(ShaderStore.Made(context, game) ? StoreState.Checking : StoreState.None);
		var checkedGame = game;
		var task = ShaderStore.CheckAsync(context, checkedGame);
		storeTask = task;
		task.ContinueWith(t => Dispatcher.BeginInvoke(new Action(() => {
			if (game == checkedGame && storeTask == task) SetStore(t.Result);
		})));
	}

	void SetStore(StoreState state) {
		var same = storeState == state && playBuilt;
		storeState = state;
		if (page == "play" && !same) BuildPlay();
	}

	// (run-windows.ps1's estimate: 55 minutes on 22 processors.)
	static string PrecompileTime() {
		var minutes = (int)(Math.Ceiling(55.0 * 22 / Math.Max(1, Environment.ProcessorCount) / 10) * 10);
		return minutes < 90 ? F("duration.minutes", minutes) : F("duration.hours", minutes / 60.0);
	}

	string CheatState() {
		if (!game.Found) return T("cheats.noGame");
		var file = game.CheatFile(context.Root);
		if (file == null) return T("cheats.noFile");
		int on, total;
		CheatsWindow.Count(file, out on, out total);
		return F("cheats.count", on, total);
	}

	// ------------------------------------------------------------------ what the buttons do

	void Play() {
		if (!game.Playable && !gameLoading) {
			Go("play");
			FocusPlay();
			return;
		}
		SaveNow();
		Process process;
		try {
			process = commands.StartPlay();
		} catch (Exception e) {
			Notice.Show(this, F("error.start", e.Message));
			return;
		}
		if (process == null || !S.Bool("reopen_launcher")) {
			Close();
			return;
		}
		// (Launcher page, "Return here after the game": hidden while the game's window - run.cmd's - is open.)
		Hide();
		process.EnableRaisingEvents = true;
		process.Exited += (s, e) => Dispatcher.BeginInvoke(new Action(() => {
			Show();
			Activate();
		}));
		if (process.HasExited) {
			Show();
			Activate();
		}
	}

	void Precompile(string option) {
		SaveNow();
		try {
			var process = commands.Start(commands.PrecompileArguments(option));
			if (process == null) return;
			// (Its window closed: the Play page shows at once whether the shaders are done.)
			process.EnableRaisingEvents = true;
			process.Exited += (s, e) => Dispatcher.BeginInvoke(new Action(() => CheckStore(true)));
		} catch (Exception e) {
			Notice.Show(this, F("error.start", e.Message));
		}
	}

	void Act(string act) {
		switch (act) {
			case "streamline.download": Open("https://github.com/NVIDIA-RTX/Streamline/releases"); break;
			case "fsr.download": Open("https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK/releases/tag/v2.4.0"); break;
			case "streamline.choose": ChooseFolder("dialog.streamline", S.Str("streamline"), context.UseStreamlineFolder); break;
			case "fsr.choose": ChooseFolder("dialog.fsr", "", context.UseFsrFolder); break;
			case "keys":
				try {
					SaveNow();
					new KeyboardControlsWindow(S) { Owner = this }.ShowDialog();
				} catch (Exception error) {
					Notice.Show(this, error.Message);
				}
				break;
			case "cheats": ChooseCheats(); break;
			case "precompile": Precompile(""); break;
			case "hints": Precompile("-ExportHints"); break;
			case "logs": OpenLogs(); break;
			case "readme": OpenReadme(); break;
			case "root": OpenFolder(context.Root); break;
			case "copy": CopyReport(); break;
		}
	}

	void ChooseFolder(string title, string current, Func<string, string> use) {
		var dir = FolderPicker.Pick(this, T(title), current);
		if (dir == null) return;
		string problem;
		Mouse.OverrideCursor = Cursors.Wait;
		try {
			problem = use(dir);
		} finally {
			Mouse.OverrideCursor = null;
		}
		if (problem != null) {
			Notice.Show(this, problem);
			return;
		}
		SaveSoon();
		BuildSettings(true);
	}

	void ChooseCheats() {
		var file = game.CheatFile(context.Root);
		if (file == null) {
			Notice.Show(this, T(game.Found ? "cheats.noFile" : "cheats.noGame"));
			return;
		}
		CheatsWindow.Edit(this, file);
		RefreshSettings();
	}

	static void Open(string address) {
#if LAUNCHER_TESTS
		if (Outside.Watched) {
			Outside.Note("open " + address);
			return;
		}
#endif
		try {
			Process.Start(new ProcessStartInfo(address) { UseShellExecute = true });
		} catch (Exception) {
		}
	}

	void OpenLogs() {
		var folder = context.LogsFolder();
		try {
			Directory.CreateDirectory(folder);
		} catch (Exception) {
		}
		OpenFolder(folder);
	}

	static void OpenFolder(string folder) {
#if LAUNCHER_TESTS
		if (Outside.Watched) {
			Outside.Note("folder " + folder);
			return;
		}
#endif
		try {
			Process.Start(new ProcessStartInfo("explorer.exe", "\"" + folder + "\"") { UseShellExecute = true });
		} catch (Exception) {
		}
	}

	void OpenReadme() {
		var file = context.Readme();
		if (file == null) return;
#if LAUNCHER_TESTS
		if (Outside.Watched) {
			Outside.Note("readme " + file);
			return;
		}
#endif
		try {
			Process.Start(new ProcessStartInfo("notepad.exe", "\"" + file + "\"") { UseShellExecute = true });
		} catch (Exception) {
		}
	}

	// What a problem report needs, in English whatever the window's language.
	void CopyReport() {
		var windows = Environment.OSVersion.Version;
		var lines = new List<string> { "KytyPS5-DSW " + LauncherContext.Version };
		lines.AddRange(context.Gpus.Select(g => "Graphics card: " + g.Name + (g.Memory >= 1UL << 30 ? ", " + Math.Round(g.Memory / 1073741824.0) + " GB" : "") +
			(g.Driver.Length != 0 ? ", driver " + g.Driver : "")));
		lines.Add("Processor: " + Native.ProcessorName() + ", " + Environment.ProcessorCount + " threads");
		lines.Add("Memory: " + Math.Round(context.RamBytes / 1073741824.0) + " GB");
		lines.Add("Windows: " + (windows.Build >= 22000 ? "11" : "10") + ", build " + windows.Build);
		if (game.Found) lines.Add("Game: " + game.TitleId + " " + game.Version);
		try {
			Clipboard.SetDataObject(string.Join("\r\n", lines), true);
			ShowMessage(T("copied"));
		} catch (Exception) {
			// (Another program holds the clipboard.)
		}
	}

	// ------------------------------------------------------------------ test pictures

	// The window drawn at a size without showing it: each page into <folder>\<n>-<page>.png (--screenshot).
	public void SaveScreenshots(string folder, Size size) {
		Directory.CreateDirectory(folder);
		if (storeTask != null) {
			try {
				if (storeTask.Wait(60000)) SetStore(storeTask.Result);
			} catch (Exception) {
			}
		}
		var names = new List<string> { "play" };
		names.AddRange(catalog.Pages.Select(p => p.Id));
		names.Add("changed");
		for (int i = 0; i < names.Count; i++) {
			Go(names[i]);
			SavePicture(Path.Combine(folder, (i + 1) + "-" + names[i] + ".png"), size);
		}
	}

	public void LayOut(Size size) {
		Host.Measure(size);
		Host.Arrange(new Rect(size));
		Host.UpdateLayout();
	}

	public void SavePicture(string file, Size size) {
		LayOut(size);
		// (At the screen's own scaling, which the layout is rounded for: at another a hairline can fall between two dots.)
		var dpi = VisualTreeHelper.GetDpi(this);
		var bitmap = new RenderTargetBitmap((int)Math.Round(size.Width * dpi.DpiScaleX), (int)Math.Round(size.Height * dpi.DpiScaleY), dpi.PixelsPerInchX, dpi.PixelsPerInchY,
			PixelFormats.Pbgra32);
		var backdrop = new DrawingVisual();
		using (var dc = backdrop.RenderOpen()) dc.DrawRectangle(Background, null, new Rect(size));
		bitmap.Render(backdrop);
		bitmap.Render(Host);
		var encoder = new PngBitmapEncoder();
		encoder.Frames.Add(BitmapFrame.Create(bitmap));
		using (var stream = File.Create(file)) encoder.Save(stream);
	}
}

}
