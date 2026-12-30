// SPDX-License-Identifier: GPL-2.0-or-later
using System;
using System.Collections.Generic;
using System.Linq;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Controls.Primitives;
using System.Windows.Input;
using System.Windows.Media;

namespace KytyLauncher {

// Moving about without a mouse. A page is a stack of lines (its head, its rows, the bar): up and down go from line to line,
// left and right along a line or change its value. The arrow keys and a controller do the same; what a controller's buttons
// do now stands at the window's lower edge while one is in use.
partial class MainWindow {
	readonly List<FrameworkElement> lines = new List<FrameworkElement>();
	Gamepad gamepad;
	string padKind = ""; // "" no controller in use, "xbox" or "ps" (how its buttons are named)

	void ListenToKeys() {
		ListenToMouse();
		PreviewKeyDown += OnKey;
		PreviewMouseDown += (s, e) => {
			Ui.SetFocusShown(this, false);
			SetPad("");
		};
		GotKeyboardFocus += (s, e) => ShowHints();
		gamepad = new Gamepad((kind, press) => Dispatcher.BeginInvoke(new Action(() => PadPress(kind, press))));
		gamepad.Start();
		// (Read only while a window of the launcher is in front: the game has the controller to itself.)
		Application.Current.Activated += (s, e) => gamepad.Active = true;
		Application.Current.Deactivated += (s, e) => gamepad.Active = false;
	}

	// ------------------------------------------------------------------ what can take the focus

	static bool IsStop(DependencyObject element) {
		var control = element as Control;
		return control != null && control.Focusable && control.IsEnabled && (control is ButtonBase || control is Selector || control is Slider || control is TextBox);
	}

	// The controls of a line, left to right; of a choice, the one chosen.
	static IEnumerable<Control> Stops(DependencyObject root) {
		var element = root as UIElement;
		if (element != null && element.Visibility != Visibility.Visible) yield break;
		if (IsStop(root)) {
			var part = root as RadioButton;
			if (part == null || KeyboardNavigation.GetIsTabStop(part)) yield return (Control)root;
			yield break;
		}
		for (int i = 0; i < VisualTreeHelper.GetChildrenCount(root); i++)
			foreach (var stop in Stops(VisualTreeHelper.GetChild(root, i))) yield return stop;
	}

	static bool Within(DependencyObject element, DependencyObject ancestor) {
		for (var at = element; at != null; at = at is Visual ? VisualTreeHelper.GetParent(at) : LogicalTreeHelper.GetParent(at))
			if (at == ancestor) return true;
		return false;
	}

	FrameworkElement LineOf(DependencyObject element) {
		return lines.FirstOrDefault(line => Within(element, line));
	}

	static RowView RowOf(IEnumerable<RowView> rows, DependencyObject element) {
		return rows.FirstOrDefault(row => Within(element, row.Frame));
	}

	bool IsKeyboardFocusWithinPage() {
		var focused = Keyboard.FocusedElement as DependencyObject;
		return focused != null && LineOf(focused) != null;
	}

	// ------------------------------------------------------------------ the focus kept while a page is made again

	static string FocusedTag(DependencyObject root) {
		var focused = Keyboard.FocusedElement as FrameworkElement;
		if (focused == null || root == null || !Within(focused, root)) return null;
		for (DependencyObject at = focused; at != null && at != root; at = VisualTreeHelper.GetParent(at)) {
			var tag = (at as FrameworkElement)?.Tag as string;
			if (tag != null) return tag;
		}
		return null;
	}

	void FocusTag(DependencyObject root, string tag) {
		UpdateLayout();
		var element = Tagged(root, tag);
		var stop = element == null ? null : Stops(element).FirstOrDefault();
		if (stop != null) stop.Focus();
	}

	static DependencyObject Tagged(DependencyObject root, string tag) {
		if ((root as FrameworkElement)?.Tag as string == tag) return root;
		for (int i = 0; i < VisualTreeHelper.GetChildrenCount(root); i++) {
			var found = Tagged(VisualTreeHelper.GetChild(root, i), tag);
			if (found != null) return found;
		}
		return null;
	}

	void FocusOn(Control stop) {
		stop.Focus();
		var line = LineOf(stop);
		if (page == "play" || sheet == null || line == null || !Within(line, sheetGrid)) return;
		// (The line in view with a little room; the first one with the page's title.)
		var top = line.TranslatePoint(new Point(0, 0), sheetGrid).Y;
		if (line == lines[0] || rows.Count != 0 && line == rows[0].Frame) sheet.ScrollToTop();
		else if (top - 12 < sheet.VerticalOffset) sheet.ScrollToVerticalOffset(top - 12);
		else if (top + line.ActualHeight + 12 > sheet.VerticalOffset + sheet.ViewportHeight) sheet.ScrollToVerticalOffset(top + line.ActualHeight + 12 - sheet.ViewportHeight);
	}

	void FocusRow(string id) {
		UpdateLayout();
		var row = rows.FirstOrDefault(r => r.Item.Id == id);
		var stop = row == null ? null : Stops(row.Frame).LastOrDefault();
		if (stop != null) FocusOn(stop);
	}

	// Into the page: Play, or the setting the note is about.
	void Enter() {
		UpdateLayout();
		if (page == "play") {
			FocusPlay();
			return;
		}
		var current = CurrentItem();
		var row = current == null ? null : rows.FirstOrDefault(r => r.Item == current);
		var stop = (row == null ? null : Stops(row.Frame).FirstOrDefault()) ?? lines.SelectMany(Stops).FirstOrDefault();
		if (stop != null) FocusOn(stop);
	}

	void ToMenu() {
		var item = Nav.SelectedItem as ListBoxItem ?? Nav.Items.Cast<ListBoxItem>().First(i => (string)i.Tag == (cameFrom ?? "play"));
		item.Focus();
	}

	// ------------------------------------------------------------------ a direction or a button

	IEnumerable<string> PageOrder { get { return new[] { "play" }.Concat(catalog.Pages.Select(p => p.Id)); } }

	void Press(string press) {
		if (asking != null) {
			PressInQuestion(press);
			return;
		}
		Ui.SetFocusShown(this, true);
		mouseMoved = 0;
		var focused = Keyboard.FocusedElement as DependencyObject;
		var order = PageOrder.ToList();
		switch (press) {
			case "previous":
			case "next":
				var at = order.IndexOf(page == "changed" ? cameFrom : page) + (press == "next" ? 1 : -1);
				Go(order[(at + order.Count) % order.Count]);
				Enter();
				return;
			case "more":
				if (page != "play" && CurrentItem() != null) ToggleNote();
				return;
			case "play":
				Play();
				return;
		}
		if (focused == null || !Within(focused, this)) {
			Enter();
			return;
		}
		if (Within(focused, Nav)) {
			var here = order.IndexOf((focused as ListBoxItem)?.Tag as string);
			if (press == "up" || press == "down") {
				Go(order[(here + (press == "down" ? 1 : -1) + order.Count) % order.Count]);
				ToMenu();
			} else if (press == "right" || press == "ok") Enter();
			return;
		}
		var line = LineOf(focused);
		var row = RowOf(rows, focused);
		if (press == "back") {
			if (choosing) StopChoosing();
			else if (page == "changed") {
				Go(cameFrom);
				Enter();
			} else ToMenu();
			return;
		}
		if (line == null) {
			Enter();
			return;
		}
		switch (press) {
			case "reset":
				if (row != null) ResetOne(row.Item);
				return;
			case "ok":
				Confirm(focused, row);
				return;
			case "left":
			case "right":
				var way = press == "right" ? 1 : -1;
				if (row != null && page != "changed" && TakesDirections(row.Item, focused) && Adjust(row.Item, way, false)) return;
				var along = Stops(line).ToList();
				var next = along.IndexOf(focused as Control) + way;
				if (next >= 0 && next < along.Count) FocusOn(along[next]);
				else if (way < 0 && row == null) ToMenu();
				return;
			case "up":
			case "down":
				var stacked = lines.Where(l => Stops(l).Any()).ToList();
				var to = stacked.IndexOf(line) + (press == "down" ? 1 : -1);
				if (to < 0 || to >= stacked.Count) return;
				var middle = Middle((FrameworkElement)focused);
				FocusOn(Stops(stacked[to]).OrderBy(stop => Math.Abs(Middle(stop) - middle)).First());
				return;
		}
	}

	double Middle(FrameworkElement element) {
		return element.TranslatePoint(new Point(element.ActualWidth / 2, 0), Root).X;
	}

	// (A switch with a button beside it - the cheats - leaves left and right to move between the two; A turns it on or off.)
	static bool TakesDirections(Item item, DependencyObject focused) {
		return !(focused is Button) && !(item.Kind == Kind.Switch && item.Buttons != null);
	}

	void Confirm(DependencyObject focused, RowView row) {
		var combo = focused as ComboBox;
		if (combo != null) combo.IsDropDownOpen = row.Item.Blocked() == null;
		else if (focused is CheckBox) Adjust(row.Item, (bool)row.Item.Get() ? -1 : 1, false);
		else if (focused is RadioButton) Adjust(row.Item, 1, true);
		else if (focused is Button) ((Button)focused).RaiseEvent(new RoutedEventArgs(ButtonBase.ClickEvent));
	}

	// One step up or down for a setting; true where the direction was for it.
	bool Adjust(Item item, int way, bool around) {
		if (item.Kind == Kind.Buttons || item.Kind == Kind.Text) return false;
		if (item.Blocked() != null) return true;
		if (item.Kind == Kind.Switch) Choose(item, way > 0);
		else if (item.Kind == Kind.Slider) Choose(item, Math.Max(item.Min, Math.Min(item.Max, (int)item.Get() + way * item.Step)));
		else {
			var value = item.Get();
			var options = item.Options().Where(o => o.Blocked == null || Equals(o.Value, value)).ToList();
			var to = options.FindIndex(o => Equals(o.Value, value)) + way;
			if (around) to = (to + options.Count) % options.Count;
			if (to >= 0 && to < options.Count) Choose(item, options[to].Value);
			if (item.Kind == Kind.Choice) FocusTag(PageHost, "value." + item.Id);
		}
		return true;
	}

	// ------------------------------------------------------------------ the keyboard

	void OnKey(object sender, KeyEventArgs e) {
		SetPad("");
		var key = e.Key;
		if (asking != null) {
			if (key == Key.System) return; // (Alt+F4)
			e.Handled = true;
			KeyInQuestion(key, e.IsRepeat);
			return;
		}
		var focused = Keyboard.FocusedElement as DependencyObject;
		var combo = focused as ComboBox;
		if (focused is ComboBoxItem || combo != null && combo.IsDropDownOpen) return; // (an open list moves by itself)
		if (key == Key.Tab) Ui.SetFocusShown(this, true);
		if (Keyboard.Modifiers != ModifierKeys.None) return;
		string press = null;
		switch (key) {
			case Key.Up: press = "up"; break;
			case Key.Down: press = "down"; break;
			case Key.PageUp: press = "previous"; break;
			case Key.PageDown: press = "next"; break;
		}
		if (press == null && !(focused is TextBox))
			switch (key) {
				case Key.Left: press = "left"; break;
				case Key.Right: press = "right"; break;
				case Key.Back: press = "back"; break;
				case Key.Delete: press = "reset"; break;
				case Key.Enter:
				case Key.Space:
					// (A button takes them itself.)
					if (focused is Button) Ui.SetFocusShown(this, true);
					else press = "ok";
					break;
			}
		if (key == Key.Escape) press = "back";
		if (press == null) return;
		e.Handled = true;
		Press(press);
	}

	// ------------------------------------------------------------------ a controller

	void PadPress(string kind, string press) {
		var active = Application.Current.Windows.Cast<Window>().FirstOrDefault(w => w.IsActive);
		if (active == null) return;
		if (active != this) {
			PressInDialog(active, press);
			return;
		}
		SetPad(kind);
		if (asking != null) {
			PressInQuestion(press);
			return;
		}
		var focused = Keyboard.FocusedElement as DependencyObject;
		var combo = focused as ComboBox ?? (focused is ComboBoxItem ? ItemsControl.ItemsControlFromItemContainer(focused) as ComboBox : null);
		if (combo != null && combo.IsDropDownOpen) {
			SendKey(press == "up" ? Key.Up : press == "down" ? Key.Down : press == "ok" ? Key.Enter : press == "back" ? Key.Escape : Key.None);
			return;
		}
		if (press.StartsWith("scroll")) {
			if (page != "play") ScrollBy(press == "scrollDown" ? 40 : -40);
			return;
		}
		Press(press);
	}

	void ScrollBy(double distance) {
		if (noteScroll.ScrollableHeight > 0) noteScroll.ScrollToVerticalOffset(noteScroll.VerticalOffset + distance);
		else sheet.ScrollToVerticalOffset(sheet.VerticalOffset + distance);
	}

	// A key for WPF's own handling, inside this window only (it does not come by OnKey, which takes the player's keys).
	static void SendKey(Key key) {
		var target = Keyboard.FocusedElement as Visual;
		var source = target == null || key == Key.None ? null : PresentationSource.FromVisual(target);
		if (source == null) return;
		InputManager.Current.ProcessInput(new KeyEventArgs(Keyboard.PrimaryDevice, source, Environment.TickCount, key) { RoutedEvent = Keyboard.KeyDownEvent });
	}

	// The dialogs (the cheats, the key bindings, a message): the directions move the focus, the buttons press and close.
	static void PressInDialog(Window dialog, string press) {
		var focused = Keyboard.FocusedElement as UIElement;
		switch (press) {
			case "ok":
				if (focused is CheckBox) ((CheckBox)focused).IsChecked = ((CheckBox)focused).IsChecked != true;
				else if (focused is Button) ((Button)focused).RaiseEvent(new RoutedEventArgs(ButtonBase.ClickEvent));
				return;
			case "back":
				dialog.Close();
				return;
			case "up":
			case "down":
			case "left":
			case "right":
				Ui.SetFocusShown(dialog, true);
				if (focused == null || !focused.IsDescendantOf(dialog)) {
					dialog.MoveFocus(new TraversalRequest(FocusNavigationDirection.First));
					return;
				}
				// (Where nothing lies that way: the next or the previous one.)
				if (focused.PredictFocus(press == "up" ? FocusNavigationDirection.Up : press == "down" ? FocusNavigationDirection.Down : press == "left" ? FocusNavigationDirection.Left
				    : FocusNavigationDirection.Right) is UIElement there) there.Focus();
				else focused.MoveFocus(new TraversalRequest(press == "up" || press == "left" ? FocusNavigationDirection.Previous : FocusNavigationDirection.Next));
				return;
		}
	}

	// ------------------------------------------------------------------ the buttons at the window's lower edge

	void SetPad(string kind) {
		if (padKind == kind) return;
		padKind = kind;
		Hints.Visibility = kind == "" ? Visibility.Collapsed : Visibility.Visible;
		if (kind != "") Mouse.OverrideCursor = null;
		MeasureLead();
		FitSettings();
		ShowHints();
	}

	void ShowHints() {
		if (padKind == "") return;
		var panel = new StackPanel { Orientation = Orientation.Horizontal, UseLayoutRounding = false };
		Action<string, string, string, string> hint = (xbox, ps, name, text) => {
			if (panel.Children.Count != 0) ((FrameworkElement)panel.Children[panel.Children.Count - 1]).Margin = new Thickness(0, 0, 26, 0);
			var one = new StackPanel { Orientation = Orientation.Horizontal };
			foreach (var sign in (padKind == "ps" ? ps : xbox).Split(' ')) one.Children.Add(Glyph(sign, name == "wide"));
			one.Children.Add(new TextBlock { Text = text, VerticalAlignment = VerticalAlignment.Center });
			panel.Children.Add(one);
		};
		var focused = Keyboard.FocusedElement as DependencyObject;
		var menu = focused != null && Within(focused, Nav);
		var row = focused == null || page == "play" || asking != null ? null : RowOf(rows, focused);
		var live = row != null && row.Item.Blocked() == null;
		if (menu) hint("A", "✕", "", T("pad.open"));
		else if (row != null && page != "changed" && (focused is RadioButton || focused is ComboBox || focused is Slider)) {
			if (live) hint("◂▸", "◂▸", "wide", T("pad.change"));
			if (live && focused is ComboBox) hint("A", "✕", "", T("pad.open"));
		} else if (row != null && focused is CheckBox) {
			if (live) hint("A", "✕", "", T((bool)row.Item.Get() ? "pad.off" : "pad.on"));
		} else hint("A", "✕", "", T("pad.select"));
		if (!menu) hint("B", "○", "", T(asking != null ? "cancel" : page == "changed" || choosing ? "back" : "pad.menu"));
		if (row != null && row.Item.Changed) hint("X", "□", "", T("reset"));
		if (row != null) hint("Y", "△", "", T(noteOpen ? "less" : "more"));
		if (asking == null) hint("LB RB", "L1 R1", "wide", T("pad.page"));
		if (asking == null && game.Found) hint("☰", "OPTIONS", "wide", T("play"));
		Hints.Child = new Viewbox { Child = panel, StretchDirection = StretchDirection.DownOnly, HorizontalAlignment = HorizontalAlignment.Left };
	}

	static Border Glyph(string sign, bool wide) {
		return new Border { MinWidth = 30, Height = 30, CornerRadius = new CornerRadius(wide ? 6 : 15), BorderBrush = (Brush)Application.Current.FindResource("BrightBrush"),
			BorderThickness = new Thickness(2), Padding = new Thickness(wide ? 5 : 0, 0, wide ? 5 : 0, 0), Margin = new Thickness(0, 0, 8, 0), VerticalAlignment = VerticalAlignment.Center,
			Child = new TextBlock { Text = sign, FontWeight = FontWeights.SemiBold, FontSize = 18, Foreground = Brushes.White,
				HorizontalAlignment = HorizontalAlignment.Center, VerticalAlignment = VerticalAlignment.Center } };
	}
}

}
