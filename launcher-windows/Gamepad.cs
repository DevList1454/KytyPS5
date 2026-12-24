// SPDX-License-Identifier: GPL-2.0-or-later
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Threading;

namespace KytyLauncher {

// A controller's buttons as the window's directions and actions: Xbox controllers (and those Steam or a driver shows as
// one) through XInput, Sony's DualSense and DualShock 4 through Windows' joystick calls, over USB or Bluetooth. Read on a
// thread of its own, and only while the launcher is in front.
sealed class Gamepad {
	public volatile bool Active;
	readonly Action<string, string> pressed; // ("xbox" or "ps", the press)

	const int RepeatFirst = 420, RepeatNext = 110;
	static readonly HashSet<string> Repeats = new HashSet<string> { "up", "down", "left", "right", "scrollUp", "scrollDown" };

	// One controller: what is held on it and since when.
	sealed class Source {
		public string Kind;
		public readonly Dictionary<string, int> Held = new Dictionary<string, int>(); // (the press, and when it repeats next)
	}

	readonly Dictionary<string, Source> sources = new Dictionary<string, Source>();
	// The controller in use. A controller seen twice (a DualSense that Steam or a driver also shows as an Xbox one) presses
	// each button twice: the other is not read until the one in use has been still for a moment.
	Source inUse;
	int lastPress;

	public Gamepad(Action<string, string> pressed) {
		this.pressed = pressed;
		new Thread(Read) { IsBackground = true, Name = "Controller" }.Start();
	}

	void Read() {
		var nextLook = 0;
		var xbox = new List<uint>();
		var sony = new List<uint>();
		while (true) {
			Thread.Sleep(Active ? 12 : 150);
			if (!Active) {
				// (Read anew when the window is back: a button still held then is not a press.)
				sources.Clear();
				inUse = null;
				continue;
			}
			// (Asking for controllers that are not there is slow: which there are is looked up every two seconds.)
			var now = Environment.TickCount;
			if (now - nextLook >= 0) {
				nextLook = now + 2000;
				xbox = XInput.Connected();
				sony = Joystick.Sony();
			}
			foreach (var index in xbox) {
				var on = XInput.Read(index);
				if (on != null) Take("xbox" + index, "xbox", on, now);
			}
			foreach (var id in sony) {
				var on = Joystick.Read(id);
				if (on != null) Take("sony" + id, "ps", on, now);
			}
		}
	}

	void Take(string id, string kind, HashSet<string> on, int now) {
		Source source;
		if (!sources.TryGetValue(id, out source)) {
			sources[id] = source = new Source { Kind = kind };
			// (Held as it was found: not a press.)
			foreach (var press in on) source.Held[press] = int.MaxValue;
		}
		foreach (var press in new List<string>(source.Held.Keys))
			if (!on.Contains(press)) source.Held.Remove(press);
		foreach (var press in on) {
			int again;
			var held = source.Held.TryGetValue(press, out again);
			if (held && (again == int.MaxValue || !Repeats.Contains(press) || now - again < 0)) continue;
			source.Held[press] = now + (held ? RepeatNext : RepeatFirst);
			if (inUse != null && inUse != source && (inUse.Held.Count != 0 || now - lastPress < 400)) continue;
			inUse = source;
			lastPress = now;
			pressed(source.Kind, press);
		}
	}

	static void Stick(HashSet<string> on, double x, double y, double scroll) {
		if (Math.Abs(x) > 0.6 || Math.Abs(y) > 0.6) on.Add(Math.Abs(x) > Math.Abs(y) ? (x > 0 ? "right" : "left") : (y > 0 ? "down" : "up"));
		if (Math.Abs(scroll) > 0.5) on.Add(scroll > 0 ? "scrollDown" : "scrollUp");
	}

	static class XInput {
		[StructLayout(LayoutKind.Sequential)]
		struct State {
			public uint Packet;
			public ushort Buttons;
			public byte LeftTrigger, RightTrigger;
			public short LeftX, LeftY, RightX, RightY;
		}

		[DllImport("xinput1_4.dll")]
		static extern uint XInputGetState(uint index, out State state);

		static readonly KeyValuePair<int, string>[] Buttons = {
			new KeyValuePair<int, string>(0x0001, "up"), new KeyValuePair<int, string>(0x0002, "down"), new KeyValuePair<int, string>(0x0004, "left"),
			new KeyValuePair<int, string>(0x0008, "right"), new KeyValuePair<int, string>(0x0010, "play"), new KeyValuePair<int, string>(0x0100, "previous"),
			new KeyValuePair<int, string>(0x0200, "next"), new KeyValuePair<int, string>(0x1000, "ok"), new KeyValuePair<int, string>(0x2000, "back"),
			new KeyValuePair<int, string>(0x4000, "reset"), new KeyValuePair<int, string>(0x8000, "more") };

		public static List<uint> Connected() {
			var list = new List<uint>();
			for (uint i = 0; i < 4; i++) if (Read(i) != null) list.Add(i);
			return list;
		}

		public static HashSet<string> Read(uint index) {
			State state;
			try {
				if (XInputGetState(index, out state) != 0) return null;
			} catch (Exception) {
				return null; // (a Windows without XInput)
			}
			var on = new HashSet<string>();
			foreach (var button in Buttons) if ((state.Buttons & button.Key) != 0) on.Add(button.Value);
			Stick(on, state.LeftX / 32768.0, -state.LeftY / 32768.0, -state.RightY / 32768.0);
			return on;
		}
	}

	static class Joystick {
		[StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
		struct Caps {
			public ushort Maker, Product;
			[MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)] public string Name;
			public uint XMin, XMax, YMin, YMax, ZMin, ZMax, NumButtons, PeriodMin, PeriodMax, RMin, RMax, UMin, UMax, VMin, VMax, Has, MaxAxes, NumAxes, MaxButtons;
			[MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)] public string Key;
			[MarshalAs(UnmanagedType.ByValTStr, SizeConst = 260)] public string Driver;
		}

		[StructLayout(LayoutKind.Sequential)]
		struct Info {
			public uint Size, Flags, X, Y, Z, R, U, V, Buttons, ButtonNumber, Pov, Reserved1, Reserved2;
		}

		[DllImport("winmm.dll", CharSet = CharSet.Unicode)]
		static extern uint joyGetDevCapsW(UIntPtr id, out Caps caps, uint size);

		[DllImport("winmm.dll")]
		static extern uint joyGetPosEx(uint id, ref Info info);

		[DllImport("winmm.dll")]
		static extern uint joyConfigChanged(uint flags);

		// (Sony's USB maker number; the DualSense, its Edge and the DualShock 4 name their buttons in one order.)
		public static List<uint> Sony() {
			var list = new List<uint>();
			try {
				for (uint id = 0; id < 16; id++) {
					Caps caps;
					if (joyGetDevCapsW(new UIntPtr(id), out caps, (uint)Marshal.SizeOf(typeof(Caps))) == 0 && caps.Maker == 0x054C && Read(id) != null) list.Add(id);
				}
				// (One connected since the start is listed only after this.)
				if (list.Count == 0) joyConfigChanged(0);
			} catch (Exception) {
			}
			return list;
		}

		// Square, Cross, Circle, Triangle, L1, R1, L2, R2, Create, Options: bits 0 to 9; the pad's cross as an angle.
		public static HashSet<string> Read(uint id) {
			var info = new Info { Size = (uint)Marshal.SizeOf(typeof(Info)), Flags = 0xFF };
			if (joyGetPosEx(id, ref info) != 0) return null;
			var on = new HashSet<string>();
			var names = new[] { "reset", "ok", "back", "more", "previous", "next", null, null, null, "play" };
			for (int i = 0; i < names.Length; i++) if (names[i] != null && (info.Buttons >> i & 1) != 0) on.Add(names[i]);
			if (info.Pov < 36000) on.Add(new[] { "up", "right", "down", "left" }[(info.Pov + 4500) / 9000 % 4]);
			// (Left stick X, Y; right stick Z, R: 0 to 65535.)
			Stick(on, info.X / 32767.5 - 1, info.Y / 32767.5 - 1, info.R / 32767.5 - 1);
			return on;
		}
	}
}

}
