// SPDX-License-Identifier: GPL-2.0-or-later
using System;
using System.Collections.Generic;
using System.Globalization;
using System.Linq;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Controls.Primitives;
using System.Windows.Documents;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Media.Animation;
using System.Windows.Shapes;

namespace KytyLauncher {

// A page of settings: the list, and beside it a slim note about the setting the mouse rests on or the focus is in. The two
// stay in the middle of a wide window and scroll as one page; the note stays in view. Below them the bar: what was changed,
// and Play.
partial class MainWindow {
	// (A row reaches Inset past its text on both sides, so that its light and its frame stand clear of the text.)
	// (EvenWidth: an even row's control, whatever its values.)
	const double EvenWidth = 312;
	const double ListMost = 760, NoteGap = 44, Inset = 14, LeftRoom = 45 - Inset, RightRoom = 34, BarRoom = 11;

	// A row on the page: its setting, its frame, and how its controls take the setting's present value.
	sealed class RowView {
		public Item Item;
		public ContentControl Frame;
		public Action Refresh;
	}

	readonly List<RowView> rows = new List<RowView>();
	readonly Dictionary<string, string> currentRow = new Dictionary<string, string>(); // (each page's setting the note is about)
	readonly HashSet<string> opened = new HashSet<string>();                           // (the pages whose "Show more" was pressed)
	readonly TranslateTransform noteShift = new TranslateTransform();
	bool noteOpen;           // "More": stays as the player leaves it
	bool refreshing;         // the controls are being set from the settings: their events are not choices
	ScrollViewer sheet, noteScroll;
	Grid sheetGrid, barGrid;
	StackPanel list, note;
	Button resetPage;
	Dictionary<string, object> undo; // what the last reset changed, as it was before, for "Undo"
	string message;                  // the bar's message in place of the count of changes

	PageInfo ShownPage { get { return catalog.Pages.FirstOrDefault(p => p.Id == page); } }

	List<Item> ShownItems() {
		if (page == "changed") return catalog.Items.Where(i => i.Changed).ToList();
		var info = ShownPage;
		return info == null ? new List<Item>() : info.Items.Where(i => !i.More || opened.Contains(page)).ToList();
	}

	Item CurrentItem() {
		string id;
		currentRow.TryGetValue(page, out id);
		var shown = ShownItems();
		return shown.FirstOrDefault(i => i.Id == id) ?? shown.FirstOrDefault();
	}

	// ------------------------------------------------------------------ building

	void BuildSettings(bool keepPlace) {
		var focused = keepPlace ? FocusedTag(PageHost) ?? FocusedTag(Bar) : null;
		var place = keepPlace && sheet != null ? sheet.VerticalOffset : 0;
		if (!keepPlace) message = null;
		PageHost.Children.Clear();
		rows.Clear();
		lines.Clear();
		sheetGrid = Columns();
		sheetGrid.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });
		sheetGrid.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });
		sheetGrid.Margin = new Thickness(LeftRoom, 0, RightRoom, 0);
		var head = page == "changed" ? ChangedHead() : PageHead(ShownPage);
		head.Margin = new Thickness(Inset, 26, 0, 8);
		Grid.SetColumnSpan(head, 3);
		sheetGrid.Children.Add(head);
		lines.Add(head);
		list = new StackPanel { Margin = new Thickness(0, 0, 0, 18) };
		Grid.SetRow(list, 1);
		sheetGrid.Children.Add(list);
		if (page == "changed") foreach (var item in ShownItems()) AddRow(item, ChangedRow(item));
		else BuildList(ShownPage);
		note = new StackPanel { Margin = new Thickness(0, 0, 0, 5) }; // (room for the last line's underline)
		// (The text never needs its own bar at the usual sizes; in a very low window it scrolls.)
		noteScroll = new ScrollViewer { Content = note, VerticalScrollBarVisibility = ScrollBarVisibility.Auto, HorizontalScrollBarVisibility = ScrollBarVisibility.Disabled,
			Focusable = false, VerticalAlignment = VerticalAlignment.Top, Margin = new Thickness(0, 8, 0, 0), RenderTransform = noteShift };
		Grid.SetRow(noteScroll, 1);
		Grid.SetColumn(noteScroll, 2);
		sheetGrid.Children.Add(noteScroll);
		sheet = new ScrollViewer { Content = sheetGrid, Style = Res<Style>("Sheet") };
		sheet.ScrollChanged += (s, e) => {
			KeepNote();
			PageMoved();
		};
		noteScroll.SizeChanged += (s, e) => KeepNote();
		// (The rows bring themselves into view: Navigation.cs.)
		sheetGrid.RequestBringIntoView += (s, e) => e.Handled = true;
		PageHost.Children.Add(sheet);
		BuildBar();
		RefreshSettings();
		FitSettings();
		if (place > 0) {
			UpdateLayout();
			sheet.ScrollToVerticalOffset(place);
		}
		if (focused != null) FocusTag(PageHost, focused);
	}

	static Grid Columns() {
		var grid = new Grid { HorizontalAlignment = HorizontalAlignment.Center };
		grid.ColumnDefinitions.Add(new ColumnDefinition());
		grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(NoteGap - Inset) });
		grid.ColumnDefinitions.Add(new ColumnDefinition());
		return grid;
	}

	void FitSettings() {
		if (sheetGrid == null) return;
		var noteWidth = Math.Floor(Math.Max(Math.Min(228, 0.207 * width), Math.Min(290, 0.16 * width + 34))); // (at most about a fifth of the window)
		var listWidth = Math.Floor(Math.Min(ListMost, width - MenuWidth - LeftRoom - Inset - RightRoom - BarRoom - NoteGap - noteWidth));
		foreach (var grid in new[] { sheetGrid, barGrid }) {
			grid.ColumnDefinitions[0].Width = new GridLength(listWidth + 2 * Inset);
			grid.ColumnDefinitions[2].Width = new GridLength(noteWidth);
		}
		noteScroll.MaxHeight = Math.Max(120, height - Bar.Height - (Hints.Visibility == Visibility.Visible ? Hints.Height : 0) - 28);
	}

	// The note beside the first setting, and in view as the list scrolls.
	void KeepNote() {
		var top = list.TranslatePoint(new Point(0, 0), sheetGrid).Y + 8;
		var most = Math.Max(0, sheetGrid.ActualHeight - top - noteScroll.ActualHeight);
		noteShift.Y = Math.Min(most, Math.Max(0, sheet.VerticalOffset + 14 - top));
	}

	DockPanel Head(string title, string rule, params UIElement[] buttons) {
		var head = new DockPanel();
		var right = new StackPanel { Orientation = Orientation.Horizontal, VerticalAlignment = VerticalAlignment.Top };
		foreach (var button in buttons) right.Children.Add(button);
		DockPanel.SetDock(right, Dock.Right);
		head.Children.Add(right);
		var left = new StackPanel { Margin = new Thickness(0, 0, 20, 0) };
		left.Children.Add(Text(title, "PageTitle"));
		var line = Text(rule);
		line.Margin = new Thickness(0, 4, 0, 0);
		left.Children.Add(line);
		head.Children.Add(left);
		return head;
	}

	FrameworkElement PageHead(PageInfo info) {
		resetPage = MakeButton(T("reset.page"), "FlatButton", "reset.page", () => Reset(info.Items.Where(i => i.Changed).ToList(), () => F("reset.pageDone", info.Title)));
		return Head(info.Title, info.Rule, resetPage);
	}

	FrameworkElement ChangedHead() {
		resetPage = null;
		var from = cameFrom == "play" ? T("page.play") : catalog.Pages.First(p => p.Id == cameFrom).Title;
		var back = MakeButton(F("changed.back", from), "FlatButton", "back", () => {
			Go(cameFrom);
			Enter();
		});
		if (ShownItems().Count == 0) return Head(T("changed.title"), T("changed.noneRule"), back);
		var all = MakeButton(T("reset.all"), "FlatButton", "reset.all", () => Reset(catalog.Items.Where(i => i.Changed).ToList(), () => T("reset.allDone")));
		all.Margin = new Thickness(10, 0, 0, 0);
		return Head(T("changed.title"), T("changed.rule"), back, all);
	}

	void BuildList(PageInfo info) {
		string section = null;
		foreach (var item in info.Items.Where(i => !i.More)) {
			if (item.Section != null && item.Section != section) AddSection(T(item.Section));
			section = item.Section;
			AddRow(item, null);
		}
		var more = info.Items.Where(i => i.More).ToList();
		if (more.Count == 0) return;
		if (opened.Contains(info.Id)) {
			AddSection(info.MoreName());
			foreach (var item in more) AddRow(item, null);
			return;
		}
		var link = MakeButton(F("showMore", more.Count, info.MoreName()), "LinkButton", "showMore", () => {
			opened.Add(info.Id);
			currentRow[info.Id] = more[0].Id;
			BuildSettings(true);
			if (Ui.GetFocusShown(this)) FocusRow(more[0].Id);
		});
		var row = new DockPanel { Margin = new Thickness(Inset, 16, Inset, 0), LastChildFill = false };
		row.Children.Add(link);
		if (more.Any(i => i.Changed)) row.Children.Add(Dot(10));
		list.Children.Add(row);
		lines.Add(row);
	}

	void AddSection(string title) {
		var heading = Text(title, "SectionTitle");
		heading.Margin = new Thickness(Inset, list.Children.Count == 0 ? 6 : 20, Inset, 4);
		list.Children.Add(heading);
	}

	// ------------------------------------------------------------------ a row

	// `right`: what stands at the right in place of the setting's own controls (the list of changes).
	void AddRow(Item item, RowView view) {
		view = view ?? SettingRow(item);
		view.Item = item;
		var id = item.Id;
		view.Frame.Tag = "row." + id;
		view.Frame.PreviewMouseDown += (s, e) => SetCurrent(id);
		// (By the keys or a controller. The focus also comes back by itself, as a list closes or the window returns: the mouse's
		// row stays lit then.)
		view.Frame.IsKeyboardFocusWithinChanged += (s, e) => { if (view.Frame.IsKeyboardFocusWithin && Ui.GetFocusShown(this)) SetCurrent(id); };
		rows.Add(view);
		list.Children.Add(view.Frame);
		lines.Add(view.Frame);
	}

	// The lit row and the note, always about the same setting.
	void SetCurrent(string id) {
		var before = CurrentItem();
		currentRow[page] = id;
		if (before == null || before.Id == id) return;
		EndGlow();
		foreach (var row in rows) Ui.SetCurrent(row.Frame, row.Item.Id == id);
		RefreshNote();
	}

	RowView SettingRow(Item item) {
		var view = new RowView { Frame = new ContentControl { Style = Res<Style>("Row") } };
		var name = new TextBlock { Text = item.Name(), Style = Res<Style>("Body"), VerticalAlignment = VerticalAlignment.Center };
		var dot = Dot(0);
		var names = new WrapPanel();
		names.Children.Add(name);
		// (The gap before the tag belongs to what stands before it: on a line of its own the tag begins where the name does.)
		dot.Margin = item.Experimental ? new Thickness(0, 0, 10, 0) : new Thickness(10, 0, 0, 0);
		if (item.Experimental) name.Margin = new Thickness(0, 0, 10, 0);
		names.Children.Add(dot);
		if (item.Experimental) names.Children.Add(new Border { UseLayoutRounding = false, BorderBrush = Res<Brush>("BorderHoverBrush"), BorderThickness = new Thickness(1), CornerRadius = new CornerRadius(4),
			Padding = new Thickness(7, 0, 7, 1), Child = new TextBlock { Text = T("experimental"), Foreground = Res<Brush>("TextDimBrush"), FontSize = 18 } });
		var why = Text("");
		var left = new StackPanel { VerticalAlignment = VerticalAlignment.Center, Margin = new Thickness(0, 0, 16, 0) };
		left.Children.Add(names);
		left.Children.Add(why);
		var right = new StackPanel { Orientation = Orientation.Horizontal, VerticalAlignment = VerticalAlignment.Center };
		Action controls = Controls(item, right);
		var dock = new DockPanel();
		DockPanel.SetDock(right, Dock.Right);
		dock.Children.Add(right);
		dock.Children.Add(left);
		view.Frame.Content = dock;
		view.Refresh = () => {
			var blocked = item.Blocked();
			Ui.SetOff(right, blocked != null);
			name.Foreground = Res<Brush>(blocked != null ? "OffBrush" : "TextBrush");
			why.Text = blocked ?? "";
			why.Visibility = blocked != null ? Visibility.Visible : Visibility.Collapsed;
			dot.Visibility = item.Changed ? Visibility.Visible : Visibility.Collapsed;
			controls();
			foreach (var control in right.Children.OfType<FrameworkElement>().Where(c => !(c is Button))) {
				AutomationProperties.SetName(control, item.Name());
				AutomationProperties.SetHelpText(control, blocked ?? item.Short());
			}
		};
		return view;
	}

	RowView ChangedRow(Item item) {
		var view = new RowView { Frame = new ContentControl { Style = Res<Style>("Row") } };
		var left = new StackPanel { VerticalAlignment = VerticalAlignment.Center, Margin = new Thickness(0, 0, 16, 0) };
		left.Children.Add(Text(item.Name(), "Body"));
		var was = Text("");
		left.Children.Add(was);
		var right = new StackPanel { Orientation = Orientation.Horizontal, VerticalAlignment = VerticalAlignment.Center };
		var value = Text("", "Body");
		value.Foreground = Brushes.White;
		value.VerticalAlignment = VerticalAlignment.Center;
		value.MaxWidth = 220;
		value.Margin = new Thickness(0, 0, 12, 0);
		right.Children.Add(value);
		var reset = MakeButton(T("reset"), "FlatButton", "reset." + item.Id, () => ResetOne(item));
		AutomationProperties.SetName(reset, T("reset") + ": " + item.Name());
		right.Children.Add(reset);
		var dock = new DockPanel();
		DockPanel.SetDock(right, Dock.Right);
		dock.Children.Add(right);
		dock.Children.Add(left);
		view.Frame.Content = dock;
		view.Refresh = () => {
			value.Text = item.Word(item.Get());
			was.Text = F("changed.row", item.Page.Title, item.Word(item.Default()));
		};
		return view;
	}

	// The setting's controls put into `right`; returns how they take its present value.
	Action Controls(Item item, StackPanel right) {
		foreach (var button in item.Kind == Kind.Buttons || item.Buttons != null ? item.Buttons() : new List<RowButton>()) {
			var act = button.Act;
			var made = MakeButton(button.Text, "FlatButton", "act." + act, () => Act(act));
			if (right.Children.Count != 0) made.Margin = new Thickness(10, 0, 0, 0);
			AutomationProperties.SetName(made, item.Name() + ": " + button.Text);
			right.Children.Add(made);
		}
		switch (item.Kind) {
			case Kind.Switch: return SwitchControl(item, right);
			case Kind.Choice: return ChoiceControl(item, right);
			case Kind.List: return ListControl(item, right);
			case Kind.Slider: return SliderControl(item, right);
			case Kind.Text: return TextControl(item, right);
			default: return () => { };
		}
	}

	Action SwitchControl(Item item, StackPanel right) {
		var box = new CheckBox { Style = Res<Style>("Switch"), Tag = "value." + item.Id, Margin = new Thickness(right.Children.Count == 0 ? 0 : 14, 0, 0, 0) };
		Action show = () => {
			var was = refreshing;
			refreshing = true;
			box.IsChecked = (bool)item.Get();
			refreshing = was;
		};
		// (Checked and Unchecked, not Click: a screen reader turns it without one.)
		RoutedEventHandler turned = (s, e) => {
			if (refreshing) return;
			if (item.Blocked() == null) Choose(item, box.IsChecked == true);
			show(); // (greyed out: as it was)
		};
		box.Checked += turned;
		box.Unchecked += turned;
		right.Children.Add(box);
		return show;
	}

	// Side by side, or a list where the texts are too wide for that (another language).
	Action ChoiceControl(Item item, StackPanel right) {
		var parts = new StackPanel { Orientation = Orientation.Horizontal };
		var group = new Grid { Tag = "value." + item.Id };
		group.Children.Add(new Rectangle { Style = Res<Style>("SegmentEdge") });
		group.Children.Add(parts);
		string made = null;
		var fits = true;
		var buttons = new List<RadioButton>();
		Action show = () => {
			var was = refreshing;
			refreshing = true;
			var value = item.Get();
			foreach (var button in buttons) {
				button.IsChecked = Equals(((Option)button.Tag).Value, value);
				KeyboardNavigation.SetIsTabStop(button, button.IsChecked == true || buttons.All(b => !Equals(((Option)b.Tag).Value, value)));
			}
			refreshing = was;
		};
		Action fill = () => {
			var options = item.Options();
			var now = string.Join("|", options.Select(o => o.Label + (o.Blocked == null ? "" : "\n" + o.Blocked)));
			if (made != now) {
				made = now;
				var had = buttons.Any(b => b.IsKeyboardFocused);
				parts.Children.Clear();
				buttons.Clear();
				for (int i = 0; i < options.Count; i++) {
					var option = options[i];
					if (i > 0) {
						var between = new Border { Background = Res<Brush>("BorderBrush"), Margin = new Thickness(0, 1, 0, 1) };
						between.SetResourceReference(WidthProperty, "Hair");
						parts.Children.Add(between);
					}
					var button = new RadioButton { Content = option.Label, Style = Res<Style>("Segment"), GroupName = "choice." + item.Id, IsEnabled = option.Blocked == null,
						Tag = option, Margin = new Thickness(i == 0 ? 1 : 0, 1, i == options.Count - 1 ? 1 : 0, 1), ToolTip = option.Blocked };
					if (item.Even) button.Padding = new Thickness(5, 5, 5, 6);
					Ui.SetCorners(button, new CornerRadius(i == 0 ? 5 : 0, i == options.Count - 1 ? 5 : 0, i == options.Count - 1 ? 5 : 0, i == 0 ? 5 : 0));
					button.Checked += (s, e) => {
						if (refreshing) return;
						if (item.Blocked() == null) Choose(item, option.Value);
						else show();
					};
					buttons.Add(button);
					parts.Children.Add(button);
				}
				if (item.Even) fits = Spread(buttons);
				if (had) Dispatcher.BeginInvoke(new Action(() => FocusTag(PageHost, "value." + item.Id)));
			}
			show();
		};
		fill();
		group.Measure(new Size(double.PositiveInfinity, double.PositiveInfinity));
		if (item.Even ? !fits : group.DesiredSize.Width > 345) return ListControl(item, right);
		right.Children.Add(group);
		return fill;
	}

	// An even row's values shared out over its width: alike where the longest fits its share, else each its own room and as much
	// more; false where they need more than there is.
	static bool Spread(List<RadioButton> buttons) {
		var room = EvenWidth - 2 - (buttons.Count - 1); // (the edge and the lines between them)
		var needs = buttons.Select(button => {
			button.Measure(new Size(double.PositiveInfinity, double.PositiveInfinity));
			return Math.Ceiling(button.DesiredSize.Width - button.Margin.Left - button.Margin.Right);
		}).ToList();
		var share = Math.Floor(room / buttons.Count);
		var more = Math.Floor((room - needs.Sum()) / buttons.Count);
		for (int i = 0; i < buttons.Count; i++) buttons[i].Width = needs.Max() <= share ? share : needs[i] + Math.Max(0, more);
		buttons[buttons.Count - 1].Width += Math.Max(0, room - buttons.Sum(button => button.Width));
		return more >= 0;
	}

	Action ListControl(Item item, StackPanel right) {
		var box = new ComboBox { Tag = "value." + item.Id };
		var style = new Style(typeof(ComboBoxItem), (Style)FindResource(typeof(ComboBoxItem)));
		var blocked = new DataTrigger { Binding = new System.Windows.Data.Binding("Blocked") { Converter = new HasText() }, Value = true };
		blocked.Setters.Add(new Setter(IsEnabledProperty, false));
		blocked.Setters.Add(new Setter(ToolTipProperty, new System.Windows.Data.Binding("Blocked")));
		style.Triggers.Add(blocked);
		box.ItemContainerStyle = style;
		string made = null;
		box.SelectionChanged += (s, e) => {
			var option = box.SelectedItem as Option;
			if (!refreshing && option != null) Choose(item, option.Value);
		};
		box.DropDownOpened += (s, e) => { if (item.Blocked() != null) box.IsDropDownOpen = false; };
		// (The wheel over a closed list scrolls the page; it changes no setting.)
		box.PreviewMouseWheel += (s, e) => {
			if (box.IsDropDownOpen) return;
			e.Handled = true;
			sheet.ScrollToVerticalOffset(sheet.VerticalOffset - e.Delta * 0.6);
		};
		right.Children.Add(box);
		return () => {
			var options = item.Options();
			var now = string.Join("|", options.Select(o => o.Label + (o.Blocked == null ? "" : "\n")));
			var was = refreshing;
			refreshing = true;
			if (made != now) {
				made = now;
				box.ItemsSource = options;
				// (As wide as its longest text, within what the row can give.)
				var longest = options.Max(o => {
					var text = Text(o.Label);
					text.Measure(new Size(double.PositiveInfinity, double.PositiveInfinity));
					return text.DesiredSize.Width;
				});
				box.Width = Math.Max(item.Even ? EvenWidth : 250, Math.Min(380, Math.Ceiling(longest) + 50));
			}
			box.SelectedIndex = options.FindIndex(o => Equals(o.Value, item.Get()));
			box.ToolTip = null;
			refreshing = was;
		};
	}

	sealed class HasText : System.Windows.Data.IValueConverter {
		public object Convert(object value, Type target, object parameter, CultureInfo culture) {
			return value != null;
		}

		public object ConvertBack(object value, Type target, object parameter, CultureInfo culture) {
			throw new NotSupportedException();
		}
	}

	Action SliderControl(Item item, StackPanel right) {
		var bar = new Slider { Minimum = item.Min, Maximum = item.Max, SmallChange = item.Step, LargeChange = item.Step * 4, TickFrequency = item.Step, IsSnapToTickEnabled = true,
			IsMoveToPointEnabled = true, Tag = "value." + item.Id };
		var value = Text("", "Body");
		value.MinWidth = 62;
		value.TextAlignment = TextAlignment.Right;
		value.VerticalAlignment = VerticalAlignment.Center;
		value.Margin = new Thickness(12, 0, 0, 0);
		bar.ValueChanged += (s, e) => { if (!refreshing) Choose(item, (int)Math.Round(e.NewValue)); };
		right.Children.Add(bar);
		right.Children.Add(value);
		return () => {
			var was = refreshing;
			refreshing = true;
			if (Math.Abs(bar.Value - (int)item.Get()) > 0.01) bar.Value = (int)item.Get();
			value.Text = item.Unit((int)item.Get());
			refreshing = was;
		};
	}

	Action TextControl(Item item, StackPanel right) {
		var box = new TextBox { Width = 270, Tag = "value." + item.Id };
		box.TextChanged += (s, e) => { if (!refreshing) Choose(item, box.Text); };
		right.Children.Add(box);
		return () => {
			var was = refreshing;
			refreshing = true;
			// (While typing, the spaces at its end stay in the box.)
			if (box.Text.Trim() != (string)item.Get()) box.Text = (string)item.Get();
			refreshing = was;
		};
	}

	// ------------------------------------------------------------------ choosing, resetting

	// The player's choice: the only way a setting is written.
	void Choose(Item item, object value) {
		if (Equals(item.Get(), value is string && item.Kind == Kind.Text ? ((string)value).Trim() : value)) return;
		// (Greyed out: the arrows and letters typed on a list would still choose.)
		if (item.Blocked() != null || item.Options != null && item.Options().Any(o => o.Blocked != null && Equals(o.Value, value))) {
			RefreshSettings();
			return;
		}
		// (Asked once the list has closed; until the answer the row shows what there is.)
		var warning = item.Warning(value);
		if (warning != null) {
			RefreshSettings();
			Dispatcher.BeginInvoke(new Action(() => Ask(warning, T("warning.accept"), "value." + item.Id, () => Take(item, value))));
			return;
		}
		Take(item, value);
	}

	void Take(Item item, object value) {
		item.Set(value);
		undo = null;
		message = null;
		SaveSoon();
		if (item.Id == "uilang") ChangeLanguage();
		else RefreshSettings();
	}

	void ChangeLanguage() {
		Strings.Language = Strings.Named(S.Str("ui_language"));
		var focused = FocusedTag(PageHost);
		var hero = page;
		Build();
		if (hero != "play" && focused != null) FocusTag(PageHost, focused);
	}

	void ResetOne(Item item) {
		if (item.Changed) Reset(new List<Item> { item }, () => F("reset.done", item.Name(), item.Word(item.Default())));
	}

	void Reset(List<Item> items, Func<string> done) {
		var before = S.Copy();
		// (First what stands under the present upscaler, then the rest, then what those brought back.)
		foreach (var item in items.Where(i => i.Id == "render" || i.Id == "sharpen").Concat(items)) item.Set(item.Default());
		foreach (var item in items.Where(i => i.Changed)) item.Set(item.Default());
		catalog.HeightsFromSettings();
		SaveSoon();
		// (Only what the reset changed goes back: a folder or a key binding chosen since stays.)
		var after = S.Copy();
		undo = before.Where(pair => !Equals(pair.Value, after[pair.Key])).ToDictionary(pair => pair.Key, pair => pair.Value);
		if (items.Any(i => i.Id == "uilang")) ChangeLanguage();
		message = done(); // (in the language there is now)
		if (items.Any(i => i.Id == "uilang")) RefreshBar();
		else if (page == "changed") Redraw();
		else RefreshSettings();
	}

	void Undo() {
		if (undo == null) return;
		S.Restore(undo);
		undo = null;
		message = null;
		catalog.HeightsFromSettings();
		SaveSoon();
		var language = Strings.Named(S.Str("ui_language"));
		if (language != Strings.Language) ChangeLanguage();
		else Redraw();
	}

	// The page made again where it is, the focus back on what it was on or near it.
	void Redraw() {
		var shown = Ui.GetFocusShown(this);
		BuildSettings(true);
		if (shown && !IsKeyboardFocusWithinPage()) Enter();
	}

	void ShowMessage(string text) {
		message = text;
		undo = null;
		if (page != "play") RefreshBar();
	}

	void RefreshSettings() {
		if (page == "play" || sheet == null) return;
		refreshing = true;
		var current = CurrentItem();
		foreach (var row in rows) {
			row.Refresh();
			Ui.SetCurrent(row.Frame, current != null && row.Item.Id == current.Id);
		}
		refreshing = false;
		if (resetPage != null) resetPage.Visibility = ShownPage.Items.Any(i => i.Changed) ? Visibility.Visible : Visibility.Hidden;
		RefreshNote();
		RefreshBar();
		ShowHints();
	}

	// ------------------------------------------------------------------ the note

	void RefreshNote() {
		var focused = FocusedTag(note);
		note.Children.Clear();
		var item = CurrentItem();
		if (item == null) return;
		var name = Text(item.Name(), "Body");
		name.FontWeight = FontWeights.SemiBold;
		name.Foreground = Brushes.White;
		note.Children.Add(name);
		AddNote(item.Short());
		if (item.Speed != null) AddNote(F("note.speed", item.Speed()));
		if (noteOpen) {
			AddNote(item.Long());
			if (item.Memory != null) AddNote(F("note.memory", item.Memory()));
			if (item.Issues.Length != 0) note.Children.Add(IssueLinks(item.Issues));
		}
		if (item.Changed) {
			var standard = Text("");
			standard.Margin = new Thickness(0, 8, 0, 0);
			var dot = Dot(0);
			dot.Margin = new Thickness(0, 0, 9, 0);
			standard.Inlines.Add(new InlineUIContainer(dot) { BaselineAlignment = BaselineAlignment.Center });
			standard.Inlines.Add(new Run(F("note.default", item.Word(item.Default())) + "  "));
			standard.Inlines.Add(new InlineUIContainer(MakeButton(T("reset"), "LinkButton", "note.reset", () => ResetOne(item))) { BaselineAlignment = BaselineAlignment.TextBottom });
			note.Children.Add(standard);
		}
		var more = MakeButton(T(noteOpen ? "less" : "more"), "LinkButton", "note.more", ToggleNote);
		more.Margin = new Thickness(0, 8, 0, 0);
		note.Children.Add(more);
		if (focused != null) FocusTag(note, focused);
	}

	void AddNote(string text) {
		var line = Text(text);
		line.Margin = new Thickness(0, 6, 0, 0);
		note.Children.Add(line);
	}

	void ToggleNote() {
		noteOpen = !noteOpen;
		RefreshNote();
		ShowHints();
	}

	TextBlock IssueLinks(int[] issues) {
		var text = Text("");
		text.Margin = new Thickness(0, 6, 0, 0);
		text.Inlines.Add(new Run(T("note.issue")));
		for (int i = 0; i < issues.Length; i++) {
			if (i > 0) text.Inlines.Add(new Run(", "));
			var address = "https://github.com/chenxiao07/KytyPS5/issues/" + issues[i];
			var link = MakeButton("issue #" + issues[i], "LinkButton", "note.issue" + issues[i], () => Open(address));
			text.Inlines.Add(new InlineUIContainer(link) { BaselineAlignment = BaselineAlignment.TextBottom });
		}
		return text;
	}

	// ------------------------------------------------------------------ the bar

	StackPanel barLeft;

	void BuildBar() {
		barGrid = Columns();
		barGrid.Margin = new Thickness(LeftRoom, 0, RightRoom + BarRoom, 0);
		var dock = new DockPanel { VerticalAlignment = VerticalAlignment.Center, Margin = new Thickness(Inset, 0, 0, 0) };
		Grid.SetColumnSpan(dock, 3);
		var play = MakeButton(T("play"), "PlayButton", "play", Play);
		DockPanel.SetDock(play, Dock.Right);
		dock.Children.Add(play);
		barLeft = new StackPanel { Orientation = Orientation.Horizontal, Margin = new Thickness(0, 0, 16, 0) };
		dock.Children.Add(barLeft);
		barGrid.Children.Add(dock);
		Bar.Child = barGrid;
		lines.Add(barGrid);
	}

	void RefreshBar() {
		var focused = FocusedTag(barLeft);
		barLeft.Children.Clear();
		var changes = catalog.Items.Count(i => i.Changed);
		var text = Text(unsaved ? T("bar.unsaved") : message ?? T(changes == 0 ? "bar.defaults" : "bar.saved"));
		text.VerticalAlignment = VerticalAlignment.Center;
		text.MaxWidth = 460;
		if (message != null) {
			barLeft.Children.Add(text);
			if (undo != null) {
				var back = MakeButton(T("undo"), "FlatButton", "undo", Undo);
				back.Margin = new Thickness(16, 0, 0, 0);
				barLeft.Children.Add(back);
			}
		} else {
			if (changes != 0 && page != "changed") {
				var label = new StackPanel { Orientation = Orientation.Horizontal };
				var dot = Dot(0);
				dot.Margin = new Thickness(0, 0, 10, 0);
				label.Children.Add(dot);
				var count = changes == 1 ? T("changed.count1") : F("changed.count", changes);
				label.Children.Add(new TextBlock { Text = count });
				var open = new Button { Content = label, Style = Res<Style>("FlatButton"), Tag = "changes", Margin = new Thickness(0, 0, 16, 0) };
				AutomationProperties.SetName(open, count);
				open.Click += (s, e) => {
					Go("changed");
					Enter();
				};
				barLeft.Children.Add(open);
			}
			barLeft.Children.Add(text);
		}
		if (focused != null) FocusTag(barLeft, focused);
	}

	// ------------------------------------------------------------------ led here from the Play page

	void Highlight(string id) {
		var item = catalog.Find(id);
		if (item.More && !opened.Contains(page)) {
			opened.Add(page);
			BuildSettings(false);
		}
		SetCurrent(id);
		UpdateLayout();
		FocusRow(id);
		var row = rows.First(r => r.Item.Id == id);
		var glow = new SolidColorBrush(Color.FromArgb(0x33, 255, 255, 255));
		var frame = row.Frame.Template.FindName("Bd", row.Frame) as Border;
		if (frame == null || !SystemParameters.ClientAreaAnimation) return;
		EndGlow();
		frame.Background = glow;
		glowing = frame;
		var fade = new ColorAnimation(Color.FromArgb(0x14, 255, 255, 255), TimeSpan.FromSeconds(1.3)) { BeginTime = TimeSpan.FromSeconds(1.1) };
		fade.Completed += (s, e) => { if (glowing == frame) EndGlow(); };
		glow.BeginAnimation(SolidColorBrush.ColorProperty, fade);
	}

	Border glowing; // the row led to, while it glows: until another row is the current one

	void EndGlow() {
		if (glowing != null) glowing.ClearValue(Border.BackgroundProperty);
		glowing = null;
	}
}

}
