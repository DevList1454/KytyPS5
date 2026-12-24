// SPDX-License-Identifier: GPL-2.0-or-later
using System.Windows;

namespace KytyLauncher {

// What the styles (Theme.xaml) ask of the window: whether the focus is shown (the keyboard or a controller is in use),
// whether a setting is greyed out (it still takes the focus, so that its reason can be read), whether a row is the one
// the note is about, and the corners of a choice's ends.
public static class Ui {
	public static readonly DependencyProperty FocusShownProperty = DependencyProperty.RegisterAttached("FocusShown", typeof(bool), typeof(Ui),
		new FrameworkPropertyMetadata(false, FrameworkPropertyMetadataOptions.Inherits));
	public static readonly DependencyProperty OffProperty = DependencyProperty.RegisterAttached("Off", typeof(bool), typeof(Ui),
		new FrameworkPropertyMetadata(false, FrameworkPropertyMetadataOptions.Inherits));
	public static readonly DependencyProperty CurrentProperty = DependencyProperty.RegisterAttached("Current", typeof(bool), typeof(Ui),
		new FrameworkPropertyMetadata(false));
	public static readonly DependencyProperty CornersProperty = DependencyProperty.RegisterAttached("Corners", typeof(CornerRadius), typeof(Ui),
		new FrameworkPropertyMetadata(new CornerRadius(0)));

	public static bool GetFocusShown(DependencyObject element) { return (bool)element.GetValue(FocusShownProperty); }
	public static void SetFocusShown(DependencyObject element, bool value) { element.SetValue(FocusShownProperty, value); }
	public static bool GetOff(DependencyObject element) { return (bool)element.GetValue(OffProperty); }
	public static void SetOff(DependencyObject element, bool value) { element.SetValue(OffProperty, value); }
	public static bool GetCurrent(DependencyObject element) { return (bool)element.GetValue(CurrentProperty); }
	public static void SetCurrent(DependencyObject element, bool value) { element.SetValue(CurrentProperty, value); }
	// The focus shown from the first key on, and no longer once the mouse is used.
	public static void FollowKeys(Window window) {
		window.PreviewKeyDown += (s, e) => SetFocusShown(window, true);
		window.PreviewMouseDown += (s, e) => SetFocusShown(window, false);
	}

	public static CornerRadius GetCorners(DependencyObject element) { return (CornerRadius)element.GetValue(CornersProperty); }
	public static void SetCorners(DependencyObject element, CornerRadius value) { element.SetValue(CornersProperty, value); }
}

}
