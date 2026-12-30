using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Security.Cryptography.X509Certificates;
using System.Text.RegularExpressions;
using Microsoft.Win32;

namespace KytyLauncher {

// What the launcher knows about this PC and the emulator's folder, found once at start.
sealed class LauncherContext {
	public readonly string Root;          // the folder of run-windows.ps1 (the package, or the source tree)
	public readonly string EmulatorExe;   // kyty_emulator.exe (in the package, or _Build\windows of the source tree)
	public readonly string PrecompileTool;
	public readonly Settings Settings;
	public readonly long EfficiencyMask;  // the efficiency cores of a hybrid CPU as an affinity mask, or 0
	public readonly List<GpuInfo> Gpus;
	public readonly bool RtxGpu;          // DLSS (the upscaler and frame generation) needs an NVIDIA RTX graphics card
	public readonly bool AmdGpu;          // an AMD Radeon graphics card (AMD Anti-Lag)
	public readonly ulong RamBytes;
	public readonly int PerformanceCpus;  // the logical CPUs on the performance cores (mode 4's check), or 0
	public readonly int DisplayHeight;    // the primary display's height in pixels (Game output: Automatic), or 0
	public FsrFiles Fsr { get; private set; } // AMD's signed FSR runtime next to the emulator
	public bool FsrAvailable { get { return Fsr.FrameGeneration; } } // (FSR frame generation)
	// FSR 4 is offered beside FSR 3: with an AMD card, or one that is not known, so that a card's unfamiliar name hides it
	// from nobody. (On an NVIDIA RTX PC the row holds DLSS and FSR 3.)
	public readonly bool OffersFsr4;
	public string Streamline { get; private set; } // NVIDIA's signed Streamline runtime folder, or null
	public bool FrameGenAvailable { get { return Streamline != null && RtxGpu; } }
	// Whether the emulator leaves the largest level out of large textures by itself: a card of 12 GB or less (vma.cpp's
	// reduce_texture_levels), the one chosen on the Graphics page, else the largest. (Unknown memory counts as more.)
	public bool SmallCard { get { return Card != null && Card.Memory != 0 && Card.Memory <= 12UL << 30; } }
	public GpuInfo Card { get { return Gpus.FirstOrDefault(g => g.Name == Settings.Str("gpu")) ?? Gpus.FirstOrDefault(); } }
	// The release, from the file version (AssemblyInfo.cs: its date, 2026.12.21.0 for v20261221).
	public static string Version {
		get {
			var version = (AssemblyFileVersionAttribute)Attribute.GetCustomAttribute(Assembly.GetExecutingAssembly(), typeof(AssemblyFileVersionAttribute));
			var parts = version == null ? new string[0] : version.Version.Split('.');
			return parts.Length < 3 ? "" : "v" + parts[0] + parts[1].PadLeft(2, '0') + parts[2].PadLeft(2, '0');
		}
	}
	// (Tests, --simulate: another PC than this one, by words: "rtx", "gtx", "amd", "streamline", "fsr3" (AMD's older DLL),
	// "fsr4", "fsrpart" (some of AMD's files), "ecores", "lowram", "fewcores"; "" this PC. With --dry-run and --screenshot only.)
	public static string Simulate = "";

	// (Tests, tests/LauncherMode4Tests.cs: these settings, memory and performance cores, nothing else found.)
	internal LauncherContext(string root, Settings settings, ulong ramBytes, int performanceCpus) {
		Root = root;
		EmulatorExe = Path.Combine(root, "kyty_emulator.exe");
		Settings = settings;
		Gpus = new List<GpuInfo>();
		RamBytes = ramBytes;
		PerformanceCpus = performanceCpus;
		Fsr = FsrFiles.None;
		OffersFsr4 = true;
	}

	public LauncherContext() {
		Root = FindRoot();
		EmulatorExe = File.Exists(Path.Combine(Root, "kyty_emulator.exe")) ? Path.Combine(Root, "kyty_emulator.exe")
			: Path.Combine(Root, "_Build", "windows", "kyty_emulator.exe");
		PrecompileTool = new[] { Path.Combine(Root, "kyty_shader_precompile.exe"), Path.Combine(Root, "_Build", "windows", "kyty_shader_precompile.exe") }
			.FirstOrDefault(File.Exists);
		Settings = new Settings(Path.Combine(Root, "launcher-settings.json"));
		var saved = Settings.Str("ui_language");
		Strings.Language = Strings.Named(saved);
		EfficiencyMask = Native.EfficiencyMask();
		Gpus = GpuInfo.All();
		RtxGpu = Gpus.Any(g => g.Name.IndexOf("NVIDIA", StringComparison.OrdinalIgnoreCase) >= 0 && HasWord(g.Name, "RTX"));
		AmdGpu = Gpus.Any(g => g.Name.IndexOf("AMD", StringComparison.OrdinalIgnoreCase) >= 0 || g.Name.IndexOf("Radeon", StringComparison.OrdinalIgnoreCase) >= 0);
		RamBytes = Native.TotalRam();
		PerformanceCpus = Native.PerformanceLogicalCpus();
		DisplayHeight = Native.DisplayHeight();
		Streamline = ResolveStreamline();
		Fsr = FsrFiles.In(EmulatorFolder);
		if (Simulate.Length != 0) {
			var words = Simulate.Split(',');
			Func<string, bool> has = word => words.Contains(word);
			RtxGpu = has("rtx");
			AmdGpu = has("amd");
			Gpus = new List<GpuInfo> { new GpuInfo { Name = has("rtx") ? "NVIDIA GeForce RTX 4070" : has("gtx") ? "NVIDIA GeForce GTX 1080 Ti" : "AMD Radeon RX 9070 XT",
				Memory = (ulong)(has("rtx") ? 12 : has("gtx") ? 11 : 16) << 30 } };
			if (has("twogpus")) Gpus.Add(new GpuInfo { Name = "AMD Radeon(TM) Graphics", Memory = 1UL << 29 });
			Streamline = has("streamline") ? "C:\\streamline" : null;
			Fsr = new FsrFiles { Runtime = has("fsr4"), FrameGeneration = has("fsr4") || has("fsr3"), Some = has("fsr4") || has("fsrpart") };
			EfficiencyMask = has("ecores") ? 0xFF0000 : 0;
			RamBytes = (ulong)(has("lowram") ? 16 : 32) << 30;
			PerformanceCpus = has("fewcores") ? 8 : 16;
		}
		OffersFsr4 = !RtxGpu && (AmdGpu || !Gpus.Any(g => HasMaker(g.Name)));
	}

	// (NVIDIA's and Intel's cards: AMD's FSR 4 does not run on them.)
	static bool HasMaker(string name) {
		return new[] { "NVIDIA", "GeForce", "Intel" }.Any(maker => name.IndexOf(maker, StringComparison.OrdinalIgnoreCase) >= 0);
	}

	// The launcher sits next to run-windows.ps1 in a package; in the source tree it is built to _Build\launcher.
	static string FindRoot() {
		var start = Path.GetDirectoryName(Assembly.GetExecutingAssembly().Location) ?? ".";
		for (var dir = new DirectoryInfo(start); dir != null; dir = dir.Parent) {
			if (File.Exists(Path.Combine(dir.FullName, "run-windows.ps1"))) return dir.FullName;
		}
		return start;
	}

	static bool HasWord(string text, string word) {
		var at = 0;
		while ((at = text.IndexOf(word, at, StringComparison.Ordinal)) >= 0) {
			var before = at == 0 || !char.IsLetterOrDigit(text[at - 1]);
			var after = at + word.Length >= text.Length || !char.IsLetterOrDigit(text[at + word.Length]);
			if (before && after) return true;
			at += word.Length;
		}
		return false;
	}

	// NVIDIA's Streamline runtime (no release ships it): the folder chosen in the launcher, else KYTY_STREAMLINE_DIR, else
	// a "streamline" folder next to the emulator, else the SDK beside a local build (_Build\deps\streamline\sdk). Only
	// NVIDIA's own sl.interposer.dll counts (run-windows -StreamlineDir).
	string ResolveStreamline() {
		var chosen = Settings.Str("streamline");
		if (chosen.Length != 0) return FindStreamline(chosen);
		var environment = Environment.GetEnvironmentVariable("KYTY_STREAMLINE_DIR");
		if (!string.IsNullOrEmpty(environment)) return FindStreamline(environment);
		var exeDir = Path.GetDirectoryName(EmulatorExe) ?? Root;
		var candidates = new List<string> { Path.Combine(exeDir, "streamline") };
		var parent = Path.GetDirectoryName(exeDir);
		if (parent != null) candidates.Add(Path.Combine(parent, "deps", "streamline", "sdk"));
		foreach (var dir in candidates) {
			var found = FindStreamline(dir);
			if (found != null) return found;
		}
		return null;
	}

	// The runtime's folder in `dir` (the folder itself or its bin\x64) when its sl.interposer.dll is signed by NVIDIA.
	public static string FindStreamline(string dir, string maker = "NVIDIA Corporation") {
		dir = (dir ?? "").Replace("\"", "").Trim();
		if (dir.Length == 0 || dir.IndexOfAny(Path.GetInvalidPathChars()) >= 0) return null;
		foreach (var folder in new[] { dir, Path.Combine(dir, "bin", "x64") }) {
			var file = Path.Combine(folder, "sl.interposer.dll");
			if (File.Exists(file)) return Signature.SignedBy(file, maker) ? folder : null;
		}
		return null;
	}

	string EmulatorFolder { get { return Path.GetDirectoryName(EmulatorExe) ?? Root; } }

	// AMD's FSR files from the folder chosen (the unpacked SDK) put next to the emulator: the one place where it and every
	// earlier launcher look for them. Nothing about it is saved. Null when done, else what to tell the player.
	public string UseFsrFolder(string dir) {
		var files = FsrFiles.Find(dir);
		if (files == null) return Strings.T("dialog.fsrBad");
		var problem = FsrFiles.Copy(files, EmulatorFolder);
		Fsr = FsrFiles.In(EmulatorFolder);
		return problem;
	}

	public string UseStreamlineFolder(string dir) {
		var found = FindStreamline(dir);
		if (found == null) return Strings.T("dialog.streamlineBad");
		Settings.Set("streamline", dir);
		Streamline = found;
		return null;
	}

	public string LogsFolder() {
		return Directory.Exists(Path.Combine(Root, "_Build")) ? Path.Combine(Root, "_Build", "run-logs") : Path.Combine(Root, "logs");
	}

	public string Readme() {
		return new[] { Path.Combine(Root, "README.md"), Path.Combine(Root, "docs", "PORTABLE-README.md") }.FirstOrDefault(File.Exists);
	}
}

// AMD's signed FSR DLLs in a folder, by the emulator's own rule (frame-gen.cpp FsrLoadRuntime): FSR SDK 2's loader, and none
// of its effects beside it signed by another. Runtime: with its upscaler, which the emulator then takes for upscaling (FSR 4
// on the Radeon cards AMD lists); OptiScaler's setup keeps that DLL in a folder of its own (docs/OPTISCALER.md).
// FrameGeneration: with its frame generation DLL (FSR 4 on RX 9000 cards, FSR 3.1 on others), or FidelityFX SDK 1.1.4's
// amd_fidelityfx_vk.dll (FSR 3.1).
sealed class FsrFiles {
	// (The loader last: the emulator goes by it, so it comes once the effects it loads are there.)
	static readonly string[] Sdk2 = { "amd_fidelityfx_upscaler_vk.dll", "amd_fidelityfx_framegeneration_vk.dll", "amd_fidelityfx_loader_vk.dll" };
	static readonly string[] Sdk1 = { "amd_fidelityfx_vk.dll" };

	public bool Runtime, FrameGeneration;
	public bool Some;       // one of FSR SDK 2's three files at least
	public bool OptiScaler; // (then AMD's upscaler must not be put beside the others)
	public bool Complete { get { return Runtime && FrameGeneration; } }

	public static FsrFiles None { get { return new FsrFiles(); } }

	public static FsrFiles In(string folder) {
		Func<string, bool> amd = name => Signed(Path.Combine(folder, name));
		Func<string, bool> there = name => File.Exists(Path.Combine(folder, name));
		var optiScaler = there("OptiScaler.ini") || Directory.Exists(Path.Combine(folder, "OptiScaler"));
		var some = Sdk2.Where(there).ToList();
		var loads = there("amd_fidelityfx_loader_vk.dll") && some.All(amd);
		return new FsrFiles {
			Runtime = loads && (there("amd_fidelityfx_upscaler_vk.dll") || optiScaler),
			FrameGeneration = loads && there("amd_fidelityfx_framegeneration_vk.dll") || amd("amd_fidelityfx_vk.dll"),
			Some = some.Count != 0, OptiScaler = optiScaler,
		};
	}

	static bool Signed(string file) {
		return Signature.SignedBy(file, "Advanced Micro Devices");
	}

	// AMD's signed files in `dir` itself or inside the unpacked SDK (also one folder further in, as Windows unpacks a zip):
	// all three of FSR SDK 2, else the one of FidelityFX SDK 1.1.4. Null: neither.
	public static string[] Find(string dir) {
		var folders = new List<string> { dir, Path.Combine(dir, "signedbin"), Path.Combine(dir, "FidelityFX", "signedbin"), Path.Combine(dir, "Kits", "FidelityFX", "signedbin") };
		try {
			folders.AddRange(Directory.GetDirectories(dir).Take(64).Select(inner => Path.Combine(inner, "Kits", "FidelityFX", "signedbin")));
		} catch (Exception) {
		}
		foreach (var names in new[] { Sdk2, Sdk1 }) {
			foreach (var folder in folders) {
				var files = names.Select(name => Path.Combine(folder, name)).ToArray();
				if (files.All(File.Exists) && files.All(Signed)) return files;
			}
		}
		return null;
	}

	// `files` into `folder`, all or none; a file already there is never replaced. Null when done, else what to tell the
	// player: a file of one of these names that is not AMD's (the emulator would load none of them), or Windows' reason.
	public static string Copy(string[] files, string folder) {
		var missing = new List<string>();
		foreach (var file in files) {
			var name = Path.GetFileName(file);
			var target = Path.Combine(folder, name);
			if (!File.Exists(target)) missing.Add(file);
			else if (!Signed(target)) return Strings.F("dialog.fsrOther", name);
		}
		var copied = new List<string>();
		try {
			foreach (var file in missing) {
				// (Under another name until it is whole.)
				var target = Path.Combine(folder, Path.GetFileName(file));
				var part = target + ".part";
				copied.Add(part);
				if (File.Exists(part)) File.SetAttributes(part, FileAttributes.Normal);
				File.Copy(file, part, true);
				File.SetAttributes(part, FileAttributes.Normal);
				File.Move(part, target);
				copied[copied.Count - 1] = target;
			}
			return null;
		} catch (Exception error) {
			foreach (var file in copied) {
				try {
					File.Delete(file);
				} catch (Exception) {
				}
			}
			return Strings.F("dialog.fsrCopy", error.Message);
		}
	}
}

sealed class GpuInfo {
	public string Driver = ""; // its driver's version, and AMD's name for it
	public string Name;
	public ulong Memory; // bytes of its own video memory, 0 when unknown

	[DllImport("cfgmgr32.dll", CharSet = CharSet.Unicode)]
	static extern int CM_Get_Device_ID_List_SizeW(out uint length, string filter, uint flags);

	[DllImport("cfgmgr32.dll", CharSet = CharSet.Unicode)]
	static extern int CM_Get_Device_ID_ListW(string filter, [Out] char[] list, uint length, uint flags);

	// The display adapters in the PC now, by their number under the class key; null when Windows does not say. (The class key
	// keeps cards that were taken out: a GeForce RTX replaced by a Radeon would still count.)
	static HashSet<string> Present() {
		const string Class = "{4d36e968-e325-11ce-bfc1-08002be10318}";
		const uint OfClassAndPresent = 0x200 | 0x100;
		try {
			uint length;
			if (CM_Get_Device_ID_List_SizeW(out length, Class, OfClassAndPresent) != 0 || length < 2) return null;
			var list = new char[length];
			if (CM_Get_Device_ID_ListW(Class, list, length, OfClassAndPresent) != 0) return null;
			var numbers = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
			foreach (var id in new string(list).Split(new[] { '\0' }, StringSplitOptions.RemoveEmptyEntries))
				using (var device = Registry.LocalMachine.OpenSubKey(@"SYSTEM\CurrentControlSet\Enum\" + id)) {
					var driver = device == null ? null : device.GetValue("Driver") as string; // ("{class}\0001")
					if (driver != null) numbers.Add(driver.Substring(driver.LastIndexOf('\\') + 1));
				}
			return numbers.Count == 0 ? null : numbers;
		} catch (Exception) {
			return null;
		}
	}

	// "RTX 4070 Ti SUPER", "RX 9070 XT": a card's name without its maker's.
	public static string ShortName(string name) {
		return Regex.Replace(name, @"^(NVIDIA GeForce|NVIDIA|AMD Radeon|AMD|Intel\(R\)|Intel)\s+(?=\S)", "");
	}

	// The display adapters Windows lists (their driver's description and dedicated memory), largest memory first.
	public static List<GpuInfo> All() {
		var list = new List<GpuInfo>();
		const string ClassKey = @"SYSTEM\CurrentControlSet\Control\Class\{4d36e968-e325-11ce-bfc1-08002be10318}";
		try {
			using (var display = Registry.LocalMachine.OpenSubKey(ClassKey)) {
				if (display == null) return list;
				var present = Present();
				foreach (var name in display.GetSubKeyNames()) {
					if (present != null && !present.Contains(name)) continue;
					try {
						using (var adapter = display.OpenSubKey(name)) {
							var desc = adapter == null ? null : adapter.GetValue("DriverDesc") as string;
							if (string.IsNullOrEmpty(desc)) continue;
							ulong memory = 0;
							var q = adapter.GetValue("HardwareInformation.qwMemorySize");
							if (q is long) memory = (ulong)(long)q;
							else if (q is byte[] && ((byte[])q).Length >= 8) memory = BitConverter.ToUInt64((byte[])q, 0);
							if (memory == 0) {
								var d = adapter.GetValue("HardwareInformation.MemorySize");
								if (d is int) memory = (uint)(int)d;
								else if (d is byte[] && ((byte[])d).Length >= 4) memory = BitConverter.ToUInt32((byte[])d, 0);
							}
							if (list.Any(g => g.Name == desc)) continue;
							var driver = adapter.GetValue("DriverVersion") as string ?? "";
							var named = adapter.GetValue("RadeonSoftwareVersion") as string;
							list.Add(new GpuInfo { Name = desc, Memory = memory, Driver = string.IsNullOrEmpty(named) ? driver : named + " (" + driver + ")" });
						}
					} catch (Exception) {
						// (Keys without access, such as "Properties".)
					}
				}
			}
		} catch (Exception) {
		}
		return list.OrderByDescending(g => g.Memory).ToList();
	}
}

static class Signature {
	// Whether `file` has a valid Authenticode signature whose signer is organization `organization` (O=...).
	public static bool SignedBy(string file, string organization) {
		if (!File.Exists(file)) return false;
		try {
			var signer = X509Certificate.CreateFromSignedFile(file);
			if (signer.Subject.IndexOf("O=" + organization, StringComparison.OrdinalIgnoreCase) < 0) return false;
		} catch (Exception) {
			return false;
		}
		return Verify(file);
	}

	[StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
	struct FileInfo {
		public uint cbStruct;
		public string pcwszFilePath;
		public IntPtr hFile;
		public IntPtr pgKnownSubject;
	}

	[StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
	struct TrustData {
		public uint cbStruct;
		public IntPtr pPolicyCallbackData;
		public IntPtr pSIPClientData;
		public uint dwUIChoice;
		public uint fdwRevocationChecks;
		public uint dwUnionChoice;
		public IntPtr pFile;
		public uint dwStateAction;
		public IntPtr hWVTStateData;
		public IntPtr pwszURLReference;
		public uint dwProvFlags;
		public uint dwUIContext;
		public IntPtr pSignatureSettings;
	}

	[DllImport("wintrust.dll", CharSet = CharSet.Unicode)]
	static extern int WinVerifyTrust(IntPtr hwnd, ref Guid action, ref TrustData data);

	// WinVerifyTrust (what Get-AuthenticodeSignature's "Valid" means), offline: no revocation lookup.
	static bool Verify(string file) {
		var action = new Guid("00AAC56B-CD44-11d0-8CC2-00C04FC295EE"); // WINTRUST_ACTION_GENERIC_VERIFY_V2
		var info = new FileInfo { cbStruct = (uint)Marshal.SizeOf(typeof(FileInfo)), pcwszFilePath = file };
		var infoPointer = Marshal.AllocHGlobal(Marshal.SizeOf(typeof(FileInfo)));
		try {
			Marshal.StructureToPtr(info, infoPointer, false);
			var data = new TrustData {
				cbStruct = (uint)Marshal.SizeOf(typeof(TrustData)),
				dwUIChoice = 2,             // WTD_UI_NONE
				fdwRevocationChecks = 0,    // WTD_REVOKE_NONE
				dwUnionChoice = 1,          // WTD_CHOICE_FILE
				pFile = infoPointer,
				dwStateAction = 1,          // WTD_STATEACTION_VERIFY
				dwProvFlags = 0x10 | 0x1000 // WTD_REVOCATION_CHECK_NONE | WTD_CACHE_ONLY_URL_RETRIEVAL
			};
			var result = WinVerifyTrust(IntPtr.Zero, ref action, ref data);
			data.dwStateAction = 2; // WTD_STATEACTION_CLOSE
			WinVerifyTrust(IntPtr.Zero, ref action, ref data);
			return result == 0;
		} catch (Exception) {
			return false;
		} finally {
			Marshal.DestroyStructure(infoPointer, typeof(FileInfo));
			Marshal.FreeHGlobal(infoPointer);
		}
	}
}

static class Native {
	[DllImport("dwmapi.dll")]
	static extern int DwmSetWindowAttribute(IntPtr window, int attribute, ref int value, int size);

	// A dark title bar over the dark window (Windows 10 version 2004 on; nothing on an older one).
	public static void DarkTitle(IntPtr window) {
		var on = 1;
		try {
			DwmSetWindowAttribute(window, 20, ref on, sizeof(int)); // DWMWA_USE_IMMERSIVE_DARK_MODE
		} catch (Exception) {
		}
	}

	public static string ProcessorName() {
		try {
			using (var key = Registry.LocalMachine.OpenSubKey(@"HARDWARE\DESCRIPTION\System\CentralProcessor\0"))
				return ((key == null ? null : key.GetValue("ProcessorNameString") as string) ?? "?").Trim();
		} catch (Exception) {
			return "?";
		}
	}

	[StructLayout(LayoutKind.Sequential)]
	struct MemoryStatus {
		public uint dwLength;
		public uint dwMemoryLoad;
		public ulong ullTotalPhys, ullAvailPhys, ullTotalPageFile, ullAvailPageFile, ullTotalVirtual, ullAvailVirtual, ullAvailExtendedVirtual;
	}

	[DllImport("kernel32.dll", SetLastError = true)]
	static extern bool GlobalMemoryStatusEx(ref MemoryStatus status);

	public static ulong TotalRam() {
		var status = new MemoryStatus { dwLength = (uint)Marshal.SizeOf(typeof(MemoryStatus)) };
		return GlobalMemoryStatusEx(ref status) ? status.ullTotalPhys : 0;
	}

	// DEVMODEW, up to the display frequency (dmSize says how much of it is here).
	[StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
	struct DevMode {
		[MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)] public string dmDeviceName;
		public ushort dmSpecVersion, dmDriverVersion, dmSize, dmDriverExtra;
		public uint dmFields;
		public int dmPositionX, dmPositionY;
		public uint dmDisplayOrientation, dmDisplayFixedOutput;
		public short dmColor, dmDuplex, dmYResolution, dmTTOption, dmCollate;
		[MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)] public string dmFormName;
		public ushort dmLogPixels;
		public uint dmBitsPerPel, dmPelsWidth, dmPelsHeight, dmDisplayFlags, dmDisplayFrequency;
	}

	[DllImport("user32.dll", CharSet = CharSet.Unicode)]
	static extern bool EnumDisplaySettingsW(string deviceName, int modeNumber, ref DevMode mode);

	// The primary display's height in pixels, its current mode's (not scaled by Windows' display scaling), or 0
	// (launcher.ps1's Get-DisplayHeight).
	public static int DisplayHeight() {
		var mode = new DevMode { dmSize = (ushort)Marshal.SizeOf(typeof(DevMode)) };
		return EnumDisplaySettingsW(null, -1, ref mode) ? (int)mode.dmPelsHeight : 0;
	}

	[DllImport("user32.dll")]
	static extern IntPtr GetForegroundWindow();

	[DllImport("user32.dll")]
	static extern bool IsWindow(IntPtr window);

	[DllImport("user32.dll")]
	static extern bool SetForegroundWindow(IntPtr window);

	[DllImport("user32.dll")]
	static extern bool IsWindowVisible(IntPtr window);

	[DllImport("user32.dll")]
	static extern bool BringWindowToTop(IntPtr window);

	[DllImport("user32.dll")]
	static extern uint GetWindowThreadProcessId(IntPtr window, out uint process);

	[DllImport("user32.dll")]
	static extern bool AttachThreadInput(uint attach, uint to, bool on);

	[DllImport("kernel32.dll")]
	static extern uint GetCurrentThreadId();

	[DllImport("user32.dll")]
	static extern IntPtr GetWindow(IntPtr window, uint command);

	[DllImport("user32.dll")]
	static extern bool GetWindowRect(IntPtr window, out Rect rect);

	delegate bool EnumWindowsProc(IntPtr window, IntPtr parameter);

	[DllImport("user32.dll")]
	static extern bool EnumWindows(EnumWindowsProc callback, IntPtr parameter);

	[StructLayout(LayoutKind.Sequential)]
	struct Rect {
		public int Left, Top, Right, Bottom;
	}

	[StructLayout(LayoutKind.Sequential)]
	struct ProcessBasicInformation {
		public IntPtr ExitStatus, PebBaseAddress, AffinityMask, BasePriority, UniqueProcessId, InheritedFromUniqueProcessId;
	}

	[DllImport("ntdll.dll")]
	static extern int NtQueryInformationProcess(IntPtr process, int informationClass, ref ProcessBasicInformation information,
		int length, out int returned);

	[StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
	struct ProcessEntry {
		public uint Size, Usage, ProcessId;
		public IntPtr DefaultHeapId;
		public uint ModuleId, Threads, ParentProcessId;
		public int PriorityClassBase;
		public uint Flags;
		[MarshalAs(UnmanagedType.ByValTStr, SizeConst = 260)]
		public string ExeFile;
	}

	[DllImport("kernel32.dll")]
	static extern IntPtr CreateToolhelp32Snapshot(uint flags, uint process);

	[DllImport("kernel32.dll", CharSet = CharSet.Unicode)]
	static extern bool Process32FirstW(IntPtr snapshot, ref ProcessEntry entry);

	[DllImport("kernel32.dll", CharSet = CharSet.Unicode)]
	static extern bool Process32NextW(IntPtr snapshot, ref ProcessEntry entry);

	[DllImport("kernel32.dll")]
	static extern bool CloseHandle(IntPtr handle);

	// The window that has the focus now, as the emulator reads it from KYTY_RETURN_FOCUS (a number).
	public static string ForegroundWindow() {
		return GetForegroundWindow().ToInt64().ToString(System.Globalization.CultureInfo.InvariantCulture);
	}

	// The process that started this one (Steam, when it starts the game), as the emulator reads it from
	// KYTY_RETURN_FOCUS_PID: its largest window takes the focus back where the one in front at the start is gone.
	public static string ParentProcess() {
		var information = new ProcessBasicInformation();
		int returned;
		var parent = NtQueryInformationProcess(System.Diagnostics.Process.GetCurrentProcess().Handle, 0, ref information,
			Marshal.SizeOf(information), out returned) == 0 ? information.InheritedFromUniqueProcessId.ToInt64() : 0;
		return parent.ToString(System.Globalization.CultureInfo.InvariantCulture);
	}

	// The largest visible top-level window of a process or of one it started (Steam's windows, Big Picture's full screen
	// one among them, belong to the steamwebhelper.exe it starts), or zero.
	static IntPtr LargestWindowOf(uint process) {
		var processes = new HashSet<uint> { process };
		var snapshot = CreateToolhelp32Snapshot(2 /* TH32CS_SNAPPROCESS */, 0);
		if (snapshot != new IntPtr(-1)) {
			var entry = new ProcessEntry { Size = (uint)Marshal.SizeOf(typeof(ProcessEntry)) };
			for (var more = Process32FirstW(snapshot, ref entry); more; more = Process32NextW(snapshot, ref entry))
				if (entry.ParentProcessId == process) processes.Add(entry.ProcessId);
			CloseHandle(snapshot);
		}
		var best = IntPtr.Zero;
		long area = 0;
		EnumWindows((window, parameter) => {
			uint owner;
			Rect rect;
			if (GetWindowThreadProcessId(window, out owner) != 0 && processes.Contains(owner) && IsWindowVisible(window) &&
			    GetWindow(window, 4 /* GW_OWNER */) == IntPtr.Zero && GetWindowRect(window, out rect)) {
				long size = (long)(rect.Right - rect.Left) * (rect.Bottom - rect.Top);
				if (size > area) {
					area = size;
					best = window;
				}
			}
			return true;
		}, IntPtr.Zero);
		return best;
	}

	// The focus to the window ForegroundWindow named, else to the largest of the process ParentProcess named. Windows
	// refuses it to a process without the focus: then with the input of the foreground window's thread attached.
	public static void Focus(string window, string parent) {
		long handle, process;
		var target = long.TryParse(window, System.Globalization.NumberStyles.Integer, System.Globalization.CultureInfo.InvariantCulture, out handle)
			? new IntPtr(handle) : IntPtr.Zero;
		if (target == IntPtr.Zero || !IsWindow(target) || !IsWindowVisible(target))
			target = long.TryParse(parent, System.Globalization.NumberStyles.Integer, System.Globalization.CultureInfo.InvariantCulture, out process) && process > 0
				? LargestWindowOf((uint)process) : IntPtr.Zero;
		if (target == IntPtr.Zero || GetForegroundWindow() == target) return;
		TakeForeground(target);
	}

	// `window` in front with the focus (Focus's way).
	public static void TakeForeground(IntPtr window) {
		if (SetForegroundWindow(window) && GetForegroundWindow() == window) return;
		uint ignored;
		var foreground = GetWindowThreadProcessId(GetForegroundWindow(), out ignored);
		var self = GetCurrentThreadId();
		if (foreground == 0 || foreground == self || !AttachThreadInput(self, foreground, true)) return;
		BringWindowToTop(window);
		SetForegroundWindow(window);
		AttachThreadInput(self, foreground, false);
	}

	[DllImport("user32.dll", CharSet = CharSet.Unicode)]
	static extern int GetClassNameW(IntPtr window, System.Text.StringBuilder name, int length);

	// The window in front, for the log: "window 0x..., '<class>' of <program>.exe", or "no window".
	public static string ForegroundDescription() {
		var window = GetForegroundWindow();
		if (window == IntPtr.Zero) return "no window";
		var name = new System.Text.StringBuilder(256);
		GetClassNameW(window, name, name.Capacity);
		uint process;
		GetWindowThreadProcessId(window, out process);
		string program = "?";
		try {
			using (var owner = System.Diagnostics.Process.GetProcessById((int)process)) program = owner.ProcessName + ".exe";
		} catch (Exception) {
		}
		return string.Format(System.Globalization.CultureInfo.InvariantCulture, "window 0x{0:X}, '{1}' of {2}", window.ToInt64(), name, program);
	}

	// The program name of a process (ParentProcess's number), lower case without ".exe", or "".
	public static string ProcessName(string id) {
		int process;
		if (!int.TryParse(id, System.Globalization.NumberStyles.Integer, System.Globalization.CultureInfo.InvariantCulture, out process) || process <= 0)
			return "";
		try {
			using (var owner = System.Diagnostics.Process.GetProcessById(process)) return owner.ProcessName.ToLowerInvariant();
		} catch (Exception) {
			return "";
		}
	}

	[StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
	struct StartupInfo {
		public int cb;
		public string lpReserved, lpDesktop, lpTitle;
		public int dwX, dwY, dwXSize, dwYSize, dwXCountChars, dwYCountChars, dwFillAttribute, dwFlags;
		public short wShowWindow, cbReserved2;
		public IntPtr lpReserved2, hStdInput, hStdOutput, hStdError;
	}

	[StructLayout(LayoutKind.Sequential)]
	struct ProcessInformation {
		public IntPtr hProcess, hThread;
		public int dwProcessId, dwThreadId;
	}

	[DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
	static extern bool CreateProcessW(string application, System.Text.StringBuilder commandLine, IntPtr processAttributes,
		IntPtr threadAttributes, bool inheritHandles, uint flags, IntPtr environment, string directory, ref StartupInfo startup,
		out ProcessInformation information);

	[DllImport("kernel32.dll")]
	static extern bool IsProcessInJob(IntPtr process, IntPtr job, out bool result);

	// `exe arguments` started outside the job this process is in: Steam counts a game as running while a process of its
	// job lasts (issue #217). Broken away from the job where it allows that. How it started, or why not (for the log).
	public static string StartOutsideJob(string exe, string arguments) {
		const uint CreateBreakawayFromJob = 0x01000000;
		var line = "\"" + exe + "\" " + arguments;
		bool inJob;
		if (!IsProcessInJob(System.Diagnostics.Process.GetCurrentProcess().Handle, IntPtr.Zero, out inJob)) inJob = true;
		var startup = new StartupInfo { cb = Marshal.SizeOf(typeof(StartupInfo)) };
		ProcessInformation information;
		if (CreateProcessW(null, new System.Text.StringBuilder(line), IntPtr.Zero, IntPtr.Zero, false, inJob ? CreateBreakawayFromJob : 0,
		                   IntPtr.Zero, null, ref startup, out information)) {
			CloseHandle(information.hThread);
			CloseHandle(information.hProcess);
			return inJob ? "broken away from the game's job" : "started (the launcher was in no job)";
		}
		return "could not be started (" + (inJob ? "the job refused a break-away: " : "") + "error " +
		       Marshal.GetLastWin32Error() + ")";
	}

	[DllImport("kernel32.dll", SetLastError = true)]
	static extern bool GetSystemCpuSetInformation(IntPtr information, uint length, out uint returned, IntPtr process, uint flags);

	// The efficiency cores (the lowest efficiency class of a hybrid CPU, processor group 0) as an affinity mask, or 0 on a
	// CPU of one kind of core (launcher.ps1's Get-EfficiencyMask).
	public static long EfficiencyMask() {
		try {
			uint length;
			GetSystemCpuSetInformation(IntPtr.Zero, 0, out length, IntPtr.Zero, 0);
			if (length == 0) return 0;
			var buffer = Marshal.AllocHGlobal((int)length);
			var sets = new List<KeyValuePair<int, int>>(); // (logical processor, efficiency class)
			try {
				if (!GetSystemCpuSetInformation(buffer, length, out length, IntPtr.Zero, 0)) return 0;
				for (int offset = 0; offset < length; offset += Marshal.ReadInt32(buffer, offset)) {
					if (Marshal.ReadInt32(buffer, offset + 4) != 0 || Marshal.ReadInt16(buffer, offset + 12) != 0) continue;
					sets.Add(new KeyValuePair<int, int>(Marshal.ReadByte(buffer, offset + 14), Marshal.ReadByte(buffer, offset + 18)));
					if (Marshal.ReadInt32(buffer, offset) <= 0) break;
				}
			} finally {
				Marshal.FreeHGlobal(buffer);
			}
			if (sets.Select(s => s.Value).Distinct().Count() < 2) return 0;
			var slowest = sets.Min(s => s.Value);
			long mask = 0;
			foreach (var set in sets.Where(s => s.Value == slowest && s.Key < 63)) mask |= 1L << set.Key;
			return mask;
		} catch (Exception) {
			return 0;
		}
	}

	// The logical CPUs on the performance cores (the highest efficiency class; every core on a CPU of one kind) that this
	// process may run on, in processor group 0, as the emulator counts them for mode 4 (local-platform.cpp's
	// PerformanceLogicalCpus), or 0 when not known.
	public static int PerformanceLogicalCpus() {
		try {
			long affinity;
			try {
				affinity = (long)System.Diagnostics.Process.GetCurrentProcess().ProcessorAffinity;
			} catch (Exception) {
				affinity = -1;
			}
			uint length;
			GetSystemCpuSetInformation(IntPtr.Zero, 0, out length, IntPtr.Zero, 0);
			if (length == 0) return 0;
			var buffer = Marshal.AllocHGlobal((int)length);
			var classes = new List<int>(); // (the efficiency class of each)
			try {
				if (!GetSystemCpuSetInformation(buffer, length, out length, IntPtr.Zero, 0)) return 0;
				for (int offset = 0; offset < length; offset += Marshal.ReadInt32(buffer, offset)) {
					int index = Marshal.ReadByte(buffer, offset + 14);
					if (Marshal.ReadInt32(buffer, offset + 4) == 0 && Marshal.ReadInt16(buffer, offset + 12) == 0 && index < 64 &&
					    ((affinity >> index) & 1) != 0)
						classes.Add(Marshal.ReadByte(buffer, offset + 18));
					if (Marshal.ReadInt32(buffer, offset) <= 0) break;
				}
			} finally {
				Marshal.FreeHGlobal(buffer);
			}
			if (classes.Count == 0) return 0;
			var fastest = classes.Max();
			return classes.Count(c => c == fastest);
		} catch (Exception) {
			return 0;
		}
	}
}

}
