// SPDX-License-Identifier: GPL-2.0-or-later
using System.Windows;
using System.Windows.Controls;

namespace KytyLauncher {

// A message with one button, in the window's own look (a controller can close it, unlike Windows' message box).
sealed class Notice : Window {
	Notice(string text) {
		Title = Strings.T("app.name");
		Width = 640;
		SizeToContent = SizeToContent.Height;
		ResizeMode = ResizeMode.NoResize;
		ShowInTaskbar = false;
		SetResourceReference(BackgroundProperty, "WindowBrush");
		WindowStartupLocation = WindowStartupLocation.CenterOwner;
		var ok = new Button { Content = Strings.T("ok"), IsDefault = true, IsCancel = true, MinWidth = 120, HorizontalAlignment = HorizontalAlignment.Right,
			Margin = new Thickness(0, 22, 0, 0), Style = (Style)Application.Current.FindResource("FlatButton") };
		ok.Click += (s, e) => Close();
		var stack = new StackPanel { Margin = new Thickness(28) };
		stack.Children.Add(new TextBlock { Text = text, Style = (Style)Application.Current.FindResource("Body") });
		stack.Children.Add(ok);
		Content = stack;
		SourceInitialized += (s, e) => Native.DarkTitle(new System.Windows.Interop.WindowInteropHelper(this).Handle);
		Loaded += (s, e) => ok.Focus();
	}

	public static void Show(Window owner, string text) {
#if LAUNCHER_TESTS
		if (Outside.Watched) {
			Outside.Note("notice " + text);
			return;
		}
#endif
		new Notice(text) { Owner = owner }.ShowDialog();
	}
}

}
