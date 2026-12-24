// SPDX-License-Identifier: GPL-2.0-or-later
using System;
using System.Collections.Generic;
using System.Linq;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Threading;

namespace KytyLauncher {

// The mouse over the settings. One row is lit, the one the note beside the list is about: both turn to another row at once
// as the mouse comes onto it, always together, and stay as they are where there is no row (a heading, the note, outside).
// Only a mouse on its way from the lit row to its note crosses other rows without turning them.
partial class MainWindow {
	struct Passed {
		public Point At;
		public int Time;
	}

	const int PathTime = 60;           // (the mouse's way is read from its last 60 ms)
	const double Hurried = 0.3;        // (units a millisecond: slower than this it has arrived where it is)
	readonly List<Passed> path = new List<Passed>();
	readonly DispatcherTimer arrived = new DispatcherTimer(DispatcherPriority.Input) { Interval = TimeSpan.FromMilliseconds(40) };
	Point mouseAt = new Point(double.NaN, double.NaN);
	double mouseMoved;  // since the last key or button, while the focus is shown
	bool fromLit;       // the mouse was on the lit row and has gone straight on towards the note
	RowView crossed;    // the row it is crossing then
	int wheeled = int.MinValue;

	void ListenToMouse() {
		PreviewMouseMove += (s, e) => { if (Mouse.Captured == null) MouseAt(e.GetPosition(Root), e.Timestamp); }; // (not while a list is open or a slider held)
		PreviewMouseWheel += (s, e) => wheeled = Environment.TickCount;
		arrived.Tick += (s, e) => {
			arrived.Stop();
			if (crossed != null && rows.Contains(crossed)) TurnTo(crossed);
		};
	}

	void MouseAt(Point at, int time) {
		// (Told again where it is when the page moves beneath it: not a move.)
		if (at == mouseAt) return;
		var step = double.IsNaN(mouseAt.X) ? 0 : (at - mouseAt).Length;
		mouseAt = at;
		// A key or a controller's button gave the focus its frame: the mouse takes over once it is really moved.
		if (Ui.GetFocusShown(this) || padKind != "") {
			mouseMoved += step;
			if (mouseMoved < 6) return;
			Ui.SetFocusShown(this, false);
			SetPad("");
		}
		path.Add(new Passed { At = at, Time = time });
		while (path.Count > 1 && unchecked(time - path[0].Time) > PathTime) path.RemoveAt(0);
		if (page == "play" || sheet == null) return;
		var onWay = TowardsNote();
		var row = RowAt(at);
		arrived.Stop();
		crossed = null;
		if (row == null) fromLit &= onWay;
		else if (row.Item == CurrentItem()) fromLit = true;
		else if (fromLit && onWay) {
			crossed = row;
			arrived.Start();
		} else TurnTo(row);
	}

	void TurnTo(RowView row) {
		crossed = null;
		fromLit = true;
		SetCurrent(row.Item.Id);
	}

	RowView RowAt(Point at) {
		var hit = Root.InputHitTest(at) as DependencyObject;
		return hit == null ? null : RowOf(rows, hit);
	}

	// Whether the mouse, going on as it goes, comes to the note.
	bool TowardsNote() {
		var first = path[0];
		var last = path[path.Count - 1];
		var time = unchecked(last.Time - first.Time);
		var way = last.At - first.At;
		if (time <= 0 || way.X < 4 || way.Length / time < Hurried) return false;
		var top = noteScroll.TranslatePoint(new Point(0, 0), Root);
		var height = last.At.Y + way.Y / way.X * (top.X - last.At.X);
		return height > top.Y - 30 && height < top.Y + noteScroll.ActualHeight + 30;
	}

	// The wheel moved the page: the row now under the mouse. (Moved by the keys or a controller, the focus's row stays lit.)
	void PageMoved() {
		if (double.IsNaN(mouseAt.X) || Mouse.Captured != null || unchecked((uint)(Environment.TickCount - wheeled)) > 400) return;
		var row = RowAt(mouseAt);
		if (row != null && row.Item != CurrentItem()) TurnTo(row);
	}
}

}
