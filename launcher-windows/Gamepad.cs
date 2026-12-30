// SPDX-License-Identifier: GPL-2.0-or-later
using System;
using System.Collections.Generic;
using System.Linq;
using System.Runtime.InteropServices;
using System.Text;
using System.Text.RegularExpressions;
using System.Threading;
using Microsoft.Win32.SafeHandles;

namespace KytyLauncher {

// LAUNCHER_CONTROLLER (KytyLauncher.csproj; not set in a release): the launcher read by a controller. Left out for now:
// Microsoft's machine-learning check on VirusTotal took all four builds with it for a trojan, and one of two without. The
// tests set it.
#if LAUNCHER_CONTROLLER
// A controller's buttons as the window's directions and actions: Xbox controllers (and those Steam or a driver shows as
// one) through XInput, Sony's DualSense and DualShock 4 by their own reports (SonyPad), over USB or Bluetooth. Read on
// threads of its own, and only while the launcher is in front.
sealed class Gamepad {
	// What can be held, a bit each.
	static readonly string[] Presses = { "up", "down", "left", "right", "ok", "back", "reset", "more", "previous", "next", "play", "scrollUp", "scrollDown" };
	const int Repeating = 0xF | 3 << 11; // (the directions and the scrolling repeat while they are held)
	const int RepeatFirst = 420, RepeatNext = 110;

	public volatile bool Active;
	readonly Action<string, string> pressed; // ("xbox" or "ps", the press)

	internal static int Bit(string press) {
		return 1 << Array.IndexOf(Presses, press);
	}

	// One controller: what is held on it, and when each repeats next.
	sealed class Source {
		public int Held, Ignored; // (Ignored: held as the controller was found, until it is let go)
		public readonly int[] Again = new int[Presses.Length];
	}

	readonly Dictionary<string, Source> sources = new Dictionary<string, Source>();
	readonly Dictionary<string, SonyPad> sony = new Dictionary<string, SonyPad>();
	// The controller in use. A controller seen twice (a DualSense that Steam or a driver also shows as an Xbox one) presses
	// each button twice: the other is not read until the one in use has been still for a moment.
	Source inUse;
	int lastPress;

	public Gamepad(Action<string, string> pressed) {
		this.pressed = pressed;
	}

	public void Start() {
		new Thread(Read) { IsBackground = true, Name = "Controller" }.Start();
	}

	void Read() {
		var xbox = new List<uint>();
		var looked = 0;
		var look = true; // (which controllers there are is looked up as the window comes to the front, then every second)
		while (true) {
			Thread.Sleep(Active ? 12 : 60);
			if (!Active) {
				if (look) continue;
				// (Read anew when the window is back: a button still held then is not a press. The game has the controller alone.)
				look = true;
				sources.Clear();
				inUse = null;
				foreach (var pad in sony.Values) pad.Close();
				sony.Clear();
				continue;
			}
			var now = Environment.TickCount;
			if (look || unchecked(now - looked) >= 1000) {
				look = false;
				looked = now;
				xbox = XInput.Connected();
				var there = SonyPad.Paths();
				foreach (var gone in sony.Where(p => p.Value.Gone || !there.Contains(p.Key)).Select(p => p.Key).ToList()) {
					sony[gone].Close();
					sony.Remove(gone);
					Gone(gone);
				}
				foreach (var path in there.Where(p => !sony.ContainsKey(p))) {
					var pad = SonyPad.Open(path);
					if (pad != null) sony[path] = pad;
				}
			}
			foreach (var index in xbox) {
				var held = XInput.Read(index);
				if (held >= 0) Take("xbox" + index, "xbox", held, now);
				else Gone("xbox" + index);
			}
			foreach (var pad in sony)
				if (pad.Value.Held >= 0) Take(pad.Key, "ps", pad.Value.Held, now);
		}
	}

	// A controller unplugged, a button still held on it perhaps: it no longer keeps the others out.
	internal void Gone(string id) {
		Source source;
		if (!sources.TryGetValue(id, out source)) return;
		if (inUse == source) inUse = null;
		sources.Remove(id);
	}

	internal void Take(string id, string kind, int on, int now) {
		Source source;
		if (!sources.TryGetValue(id, out source)) sources[id] = source = new Source { Ignored = on };
		source.Ignored &= on;
		var before = source.Held;
		source.Held = on & ~source.Ignored;
		for (int i = 0; i < Presses.Length; i++) {
			var bit = 1 << i;
			if ((source.Held & bit) == 0) continue;
			var held = (before & bit) != 0;
			if (held && ((Repeating & bit) == 0 || unchecked(now - source.Again[i]) < 0)) continue;
			source.Again[i] = unchecked(now + (held ? RepeatNext : RepeatFirst));
			if (inUse != null && inUse != source && (inUse.Held != 0 || unchecked(now - lastPress) < 400)) continue;
			inUse = source;
			lastPress = now;
			pressed(kind, Presses[i]);
		}
	}

	// The sticks: the left one as a direction, the right one scrolls. Each -1 to 1, right and down positive.
	internal static int Sticks(double x, double y, double scroll) {
		var on = 0;
		if (Math.Abs(x) > 0.6 || Math.Abs(y) > 0.6) on |= Bit(Math.Abs(x) > Math.Abs(y) ? (x > 0 ? "right" : "left") : (y > 0 ? "down" : "up"));
		if (Math.Abs(scroll) > 0.5) on |= Bit(scroll > 0 ? "scrollDown" : "scrollUp");
		return on;
	}

	internal static class XInput {
		[StructLayout(LayoutKind.Sequential)]
		struct State {
			public uint Packet;
			public ushort Buttons;
			public byte LeftTrigger, RightTrigger;
			public short LeftX, LeftY, RightX, RightY;
		}

		[DllImport("xinput1_4.dll")]
		static extern uint XInputGetState(uint index, out State state);

		static readonly KeyValuePair<int, int>[] Buttons = new[] { "up", "down", "left", "right", "play", null, null, null, "previous", "next", null, null, "ok", "back", "reset", "more" }
			.Select((press, i) => new KeyValuePair<int, int>(1 << i, press == null ? 0 : Bit(press))).ToArray();

		// (Asking for a controller that is not there is slow.)
		public static List<uint> Connected() {
			var list = new List<uint>();
			for (uint i = 0; i < 4; i++) if (Read(i) >= 0) list.Add(i);
			return list;
		}

		// What is held, or -1 without a controller.
		public static int Read(uint index) {
			State state;
			try {
				if (XInputGetState(index, out state) != 0) return -1;
			} catch (Exception) {
				return -1; // (a Windows without XInput)
			}
			return Sticks(state.LeftX / 32768.0, -state.LeftY / 32768.0, -state.RightY / 32768.0) | Held(state.Buttons);
		}

		public static int Held(int buttons) {
			var on = 0;
			foreach (var button in Buttons) if ((buttons & button.Key) != 0) on |= button.Value;
			return on;
		}
	}
}

// A DualSense, DualSense Edge or DualShock 4 by its own reports: found in Windows' list of input devices, so one switched on
// later is found too, and read whichever way it reports (over Bluetooth a short report, or the full one once a game has
// asked for it, which Windows' joystick calls do not understand).
sealed class SonyPad {
	readonly SafeFileHandle handle;
	readonly bool bluetooth, dualShock4;
	volatile int held = -1;
	volatile bool gone, closing;

	public int Held { get { return held; } } // (-1: nothing heard yet)
	public bool Gone { get { return gone; } }

	SonyPad(SafeFileHandle handle, bool bluetooth, bool dualShock4) {
		this.handle = handle;
		this.bluetooth = bluetooth;
		this.dualShock4 = dualShock4;
		new Thread(Listen) { IsBackground = true, Name = "Sony controller" }.Start();
	}

	public static List<string> Paths() {
		var paths = new List<string>();
		uint count = 0, size = (uint)Marshal.SizeOf(typeof(Device));
		GetRawInputDeviceList(null, ref count, size);
		var devices = new Device[count + 8];
		count = (uint)devices.Length;
		var got = GetRawInputDeviceList(devices, ref count, size);
		if (got == uint.MaxValue) return paths;
		for (int i = 0; i < got; i++) {
			if (devices[i].Type != 2) continue; // (RIM_TYPEHID: neither a mouse nor a keyboard)
			uint length = 512;
			var name = new StringBuilder((int)length);
			if (GetRawInputDeviceInfoW(devices[i].Handle, 0x20000007 /* RIDI_DEVICENAME */, name, ref length) == uint.MaxValue) continue;
			if (Model.IsMatch(name.ToString())) paths.Add(name.ToString());
		}
		return paths;
	}

	// (Sony's maker number with the DualSense's, the Edge's and the DualShock 4's two product numbers.)
	static readonly Regex Model = new Regex("VID[_&](0002)?054C.*PID[_&](0CE6|0DF2|05C4|09CC)", RegexOptions.IgnoreCase);

	public static SonyPad Open(string path) {
		var bluetooth = path.IndexOf("00001124", StringComparison.Ordinal) >= 0; // (Bluetooth's HID service)
		var dualShock4 = Regex.IsMatch(path, "PID[_&](05C4|09CC)", RegexOptions.IgnoreCase);
		var handle = CreateFileW(path, 0xC0000000 /* read, write */, 3 /* shared */, IntPtr.Zero, 3 /* there already */, 0, IntPtr.Zero);
		var writes = !handle.IsInvalid;
		if (!writes) handle = CreateFileW(path, 0x80000000, 3, IntPtr.Zero, 3, 0, IntPtr.Zero);
		if (handle.IsInvalid) return null;
		if (writes && !bluetooth && !dualShock4) Light(handle);
		return new SonyPad(handle, bluetooth, dualShock4);
	}

	// A DualSense on a cable stays dark until a program speaks to it: its light bar and the middle player light on. (Over
	// Bluetooth it lights by itself, and being spoken to would change how it reports to every other program.)
	static void Light(SafeFileHandle handle) {
		foreach (var report in new[] { LightReport(true), LightReport(false) }) {
			int written;
			if (WriteFile(handle, report, 48, out written, IntPtr.Zero)) continue;
			WriteFile(handle, report, report.Length, out written, IntPtr.Zero); // (the Edge's report is longer)
		}
	}

	// `setup`: the lights handed to the program; then the blue of a first player, as the emulator's own (SDL's) sets it.
	static byte[] LightReport(bool setup) {
		var report = new byte[64];
		report[0] = 2;
		if (setup) {
			report[39] = 2; // (the light bar's setup is in this report: its own start-up light out)
			report[42] = 2;
			return report;
		}
		report[2] = 0x04 | 0x10; // (the light bar and the player lights are in this report)
		report[44] = 0x04;
		report[45] = 0;
		report[46] = 0;
		report[47] = 64;
		return report;
	}

	public void Close() {
		closing = true;
		handle.Dispose(); // (closed once a read under way has ended)
	}

	void Listen() {
		// (A read takes one report whole: each kind's length on that connection.)
		var report = new byte[!bluetooth ? 64 : dualShock4 ? 547 : 78];
		try {
			int read;
			while (!closing && ReadFile(handle, report, report.Length, out read, IntPtr.Zero)) {
				var now = Parse(report, bluetooth, dualShock4);
				if (now >= 0) held = now;
			}
		} catch (ObjectDisposedException) {
		}
		gone = true;
	}

	// What is held by a report, or -1 for one that does not say.
	internal static int Parse(byte[] report, bool bluetooth, bool dualShock4) {
		int sticks, buttons;
		if (report[0] == 0x01) {
			sticks = 1;
			// (The DualSense's full report has the triggers and a counter before the buttons, its short one over Bluetooth not.)
			buttons = dualShock4 || bluetooth ? 5 : 8;
		} else if (report[0] == 0x31 && bluetooth && !dualShock4) {
			sticks = 2;
			buttons = 9;
		} else if (report[0] == 0x11 && bluetooth && dualShock4) {
			sticks = 3;
			buttons = 7;
		} else return -1;
		Func<int, double> stick = at => (report[at] - 127.5) / 127.5;
		var on = Gamepad.Sticks(stick(sticks), stick(sticks + 1), stick(sticks + 3));
		// (The cross counts from up, clockwise by eighths; 8 is none. Between two, up and down win.)
		switch (report[buttons] & 15) {
			case 7: case 0: case 1: on |= Gamepad.Bit("up"); break;
			case 2: on |= Gamepad.Bit("right"); break;
			case 3: case 4: case 5: on |= Gamepad.Bit("down"); break;
			case 6: on |= Gamepad.Bit("left"); break;
		}
		if ((report[buttons] & 0x10) != 0) on |= Gamepad.Bit("reset"); // Square
		if ((report[buttons] & 0x20) != 0) on |= Gamepad.Bit("ok");    // Cross
		if ((report[buttons] & 0x40) != 0) on |= Gamepad.Bit("back");  // Circle
		if ((report[buttons] & 0x80) != 0) on |= Gamepad.Bit("more");  // Triangle
		if ((report[buttons + 1] & 0x01) != 0) on |= Gamepad.Bit("previous"); // L1
		if ((report[buttons + 1] & 0x02) != 0) on |= Gamepad.Bit("next");     // R1
		if ((report[buttons + 1] & 0x20) != 0) on |= Gamepad.Bit("play");     // Options
		return on;
	}

	[StructLayout(LayoutKind.Sequential)]
	struct Device {
		public IntPtr Handle;
		public uint Type;
	}

	[DllImport("user32.dll")]
	static extern uint GetRawInputDeviceList([Out] Device[] devices, ref uint count, uint size);

	[DllImport("user32.dll", CharSet = CharSet.Unicode)]
	static extern uint GetRawInputDeviceInfoW(IntPtr device, uint command, StringBuilder data, ref uint length);

	[DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
	static extern SafeFileHandle CreateFileW(string path, uint access, uint share, IntPtr security, uint creation, uint flags, IntPtr template);

	[DllImport("kernel32.dll", SetLastError = true)]
	static extern bool ReadFile(SafeFileHandle file, byte[] data, int length, out int read, IntPtr overlapped);

	[DllImport("kernel32.dll", SetLastError = true)]
	static extern bool WriteFile(SafeFileHandle file, byte[] data, int length, out int written, IntPtr overlapped);
}
#else
// (No controller is read.)
sealed class Gamepad {
	public volatile bool Active;
	readonly Action<string, string> pressed;

	public Gamepad(Action<string, string> pressed) {
		this.pressed = pressed;
	}

	public void Start() {
	}
}
#endif

}
