// SPDX-License-Identifier: GPL-2.0-or-later
using System;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Media.Animation;

namespace KytyLauncher {

// A question about a choice, on a panel over the dimmed page and part of the window. While it is open the mouse, the keys and
// a controller reach its two answers alone; "Cancel" is the one chosen at first, and what Escape, B and a click beside the
// panel do.
partial class MainWindow {
	Action asking;       // what a yes does; null: no question is open
	bool yes;            // the answer the keys are on
	string askedFrom;    // the control the focus goes back to
	Button accept, cancel;

	// text: its title, an empty line, the rest.
	void Ask(string text, string acceptText, string from, Action take) {
#if LAUNCHER_TESTS
		if (Outside.Watched && Outside.Answer != null) {
			Outside.Note("question " + text);
			if (Outside.Answer == true) take();
			return;
		}
#endif
		var parts = text.Split(new[] { "\n\n" }, 2, StringSplitOptions.None);
		var panel = new StackPanel();
		panel.Children.Add(new TextBlock { Text = parts[0], FontFamily = Res<FontFamily>("SerifFont"), FontSize = 24, Foreground = Brushes.White, TextWrapping = TextWrapping.Wrap });
		panel.Children.Add(new TextBlock { Text = parts[1], Style = Res<Style>("Body"), Margin = new Thickness(0, 12, 0, 0) });
		var buttons = new StackPanel { Orientation = Orientation.Horizontal, HorizontalAlignment = HorizontalAlignment.Right, Margin = new Thickness(0, 24, 0, 0) };
		accept = new Button { Content = acceptText, MinWidth = 130, Margin = new Thickness(0, 0, 12, 0), Style = Res<Style>("FlatButton") };
		cancel = new Button { Content = T("cancel"), MinWidth = 130, Style = Res<Style>("FlatButton") };
		accept.Click += (s, e) => Answer(true);
		cancel.Click += (s, e) => Answer(false);
		buttons.Children.Add(accept);
		buttons.Children.Add(cancel);
		panel.Children.Add(buttons);
		var card = new Border { Style = Res<Style>("Card"), Padding = new Thickness(28, 24, 28, 24), Width = 600, HorizontalAlignment = HorizontalAlignment.Center,
			VerticalAlignment = VerticalAlignment.Center, Child = panel };
		card.MouseLeftButtonDown += (s, e) => e.Handled = true;
		Question.Children.Clear();
		Question.Children.Add(card);
		Question.Visibility = Visibility.Visible;
		if (IsLoaded && SystemParameters.ClientAreaAnimation) Question.BeginAnimation(OpacityProperty, new DoubleAnimation(0, 1, TimeSpan.FromMilliseconds(130)));
		asking = take;
		askedFrom = from;
		Turn(false);
	}

	void Turn(bool to) {
		yes = to;
		(yes ? accept : cancel).Focus();
		ShowHints();
	}

	void Answer(bool taken) {
		var take = asking;
		if (take == null) return;
		asking = null;
		Question.Visibility = Visibility.Collapsed;
		Question.Children.Clear();
		if (taken) take();
		FocusTag(PageHost, askedFrom);
		ShowHints();
	}

	// (Everything else a key or a button does waits for the answer.)
	void PressInQuestion(string press) {
		Ui.SetFocusShown(this, true);
		switch (press) {
			case "left":
			case "up": Turn(true); break;
			case "right":
			case "down": Turn(false); break;
			case "ok": Answer(yes); break;
			case "back": Answer(false); break;
		}
	}

	// (repeated: a key still held from the choice before the question answers nothing.)
	void KeyInQuestion(Key key, bool repeated) {
		switch (key) {
			case Key.Left:
			case Key.Up: PressInQuestion("left"); break;
			case Key.Right:
			case Key.Down: PressInQuestion("right"); break;
			case Key.Tab: PressInQuestion(yes ? "right" : "left"); break;
			case Key.Enter:
			case Key.Space: if (!repeated) PressInQuestion("ok"); break;
			case Key.Escape:
			case Key.Back: if (!repeated) PressInQuestion("back"); break;
		}
	}
}

}
