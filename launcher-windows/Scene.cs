// SPDX-License-Identifier: GPL-2.0-or-later
using System;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;
using System.Windows.Media.Animation;
using System.Windows.Shapes;

namespace KytyLauncher {

// The game's own art (its dump's sce_sys\pic0.png) as one painting behind the whole window, and over it a veil in the
// window's own colour that decides how much of it shows: most of it on the Play page, a trace behind the settings.
partial class MainWindow {
	static readonly Color Ground = Color.FromRgb(0x12, 0x16, 0x17);
	readonly Image picture = new Image { Stretch = Stretch.Fill };
	readonly Rectangle pictureEnd = new Rectangle(); // (the picture's lower edge fades into the window)
	bool veilForPlay = true;

	static Color Veiled(int alpha) {
		return Color.FromArgb((byte)alpha, Ground.R, Ground.G, Ground.B);
	}

	void SetPicture(ImageSource source) {
		if (Scene.Children.Count == 0) {
			RenderOptions.SetBitmapScalingMode(picture, BitmapScalingMode.HighQuality);
			pictureEnd.Fill = new LinearGradientBrush(new GradientStopCollection { new GradientStop(Veiled(0), 0), new GradientStop(Veiled(0), 0.72),
				new GradientStop(Veiled(255), 0.99) }, new Point(0, 0), new Point(0, 1));
			Scene.Children.Add(picture);
			Scene.Children.Add(pictureEnd);
		}
		picture.Source = source;
		FitScene();
	}

	void ShowVeil(bool play) {
		var swapped = veilForPlay != play;
		veilForPlay = play;
		FitScene();
		if (swapped && IsLoaded && SystemParameters.ClientAreaAnimation)
			Veil.BeginAnimation(OpacityProperty, new DoubleAnimation(0.72, 1, TimeSpan.FromMilliseconds(220)) { EasingFunction = new QuadraticEase() });
	}

	static Border Sheer(Point from, Point to, params object[] stops) {
		// (stops: each an alpha and its distance along the line in units)
		var line = new GradientStopCollection();
		var length = (to - from).Length;
		for (int i = 0; i + 1 < stops.Length; i += 2)
			line.Add(new GradientStop(Veiled(Convert.ToInt32(stops[i])), Math.Max(0, Convert.ToDouble(stops[i + 1])) / length));
		return new Border { Background = new LinearGradientBrush(line, from, to) { MappingMode = BrushMappingMode.Absolute } };
	}

	void FitScene() {
		// From the title down to the window's lower edge.
		var lead = leadHeight > 0 ? leadHeight : 300;
		var empty = picture.Source == null || ChoosingFirst;
		Scene.Visibility = empty ? Visibility.Collapsed : Visibility.Visible;
		if (!empty) {
			// The picture covers the window; the knight (47.7% across, from 56% to 90% down) stands just above the title. Where
			// the whole knight has no room, the castle at the top of the picture shows instead, never a knight without a head.
			var above = height - lead;
			var tall = Math.Max(width * 9 / 16, above / 0.9);
			var wide = tall * 16 / 9;
			var castle = above < 0.36 * tall;
			var left = Math.Min(0, Math.Max(width - wide, (MenuWidth + width) / 2 - 0.477 * wide));
			var top = castle ? 0 : above - 0.9 * tall;
			foreach (var part in new FrameworkElement[] { picture, pictureEnd }) {
				part.Width = wide;
				part.Height = part == pictureEnd ? tall + 2 : tall;
				Canvas.SetLeft(part, left);
				Canvas.SetTop(part, top);
			}
		}
		Veil.Children.Clear();
		if (empty) {
			Veil.Children.Add(new Border { Background = new RadialGradientBrush(new GradientStopCollection { new GradientStop(Color.FromRgb(0x25, 0x30, 0x35), 0),
				new GradientStop(Veiled(0), 0.78) }) { MappingMode = BrushMappingMode.Absolute, Center = new Point(width * 0.6, height * 0.4),
				GradientOrigin = new Point(width * 0.6, height * 0.4), RadiusX = 1100, RadiusY = 620 } });
			if (veilForPlay) return;
		}
		if (veilForPlay) {
			Veil.Children.Add(Sheer(new Point(0, height), new Point(0, height - lead - 150), 255, 0, 255, lead - 80, 0xD9, lead - 30, 0x80, lead + 16,
				0x26, lead + 80, 0, lead + 150));
			Veil.Children.Add(Sheer(new Point(0, 0), new Point(430, 0), 0xF7, 0, 0xE0, 130, 0xA6, 240, 0, 430));
			Veil.Children.Add(Sheer(new Point(width, 0), new Point(width - 130, 0), 0x80, 0, 0, 130));
			return;
		}
		// (Behind the settings: darkest at the lower left, along a line 20 degrees off the vertical.)
		double sin = Math.Sin(20 * Math.PI / 180), cos = Math.Cos(20 * Math.PI / 180), length = width * sin + height * cos;
		var middle = new Point(width / 2, height / 2);
		var half = new Vector(-sin * length / 2, cos * length / 2);
		var veil = Sheer(middle - half, middle + half, 0xD9, 0, 0xEE, length * 0.38, 0xF7, length);
		// (A very wide window shows a little more of the picture past the settings.)
		if (width > 1480)
			veil.OpacityMask = new LinearGradientBrush(new GradientStopCollection { new GradientStop(Colors.Black, 0),
				new GradientStop(Colors.Black, (width / 2 + 740) / (width / 2 + 1100)), new GradientStop(Color.FromArgb(0x99, 0, 0, 0), 1) }, new Point(0, 0),
				new Point(width / 2 + 1100, 0)) { MappingMode = BrushMappingMode.Absolute };
		Veil.Children.Add(veil);
	}
}

}
