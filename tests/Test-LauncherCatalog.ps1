# The Windows launcher's settings (LauncherCatalogTests.cs): what each one shows and writes, no window, no game files.
# -Fsr: AMD's unpacked FSR SDK 2.4; then the launcher's "FSR SDK folder" is tested with AMD's own files too.
param([string]$Fsr = '')
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
$compiler = & $vswhere -latest -products '*' -requires Microsoft.Component.MSBuild -find 'MSBuild/Current/Bin/Roslyn/csc.exe'
if (!$compiler) { throw 'Visual Studio C# compiler not found.' }
$out = Join-Path $root '_Build/launcher-catalog-tests'
New-Item -ItemType Directory -Force $out | Out-Null
$exe = Join-Path $out 'LauncherCatalogTests.exe'
$sources = @('Catalog.cs', 'Gamepad.cs', 'Texts.cs', 'Weave.cs', 'SkipIntro.cs', 'ReserveCore.cs', 'Mode4.cs', 'Settings.cs', 'Strings.cs', 'Commands.cs', 'Platform.cs', 'Game.cs',
	'KeyboardPrompts.cs', 'KeyboardLayout.cs', 'PromptTexture.cs', 'PageMarks.cs', 'AssemblyInfo.cs') | ForEach-Object { Join-Path $root "launcher-windows/$_" }
$arguments = @('/nologo', '/target:exe', '/r:System.Drawing.dll', '/r:System.Web.Extensions.dll', '/r:WPF/PresentationFramework.dll', '/r:WPF/WindowsBase.dll', "/out:$exe") + $sources +
	@((Join-Path $PSScriptRoot 'LauncherCatalogTests.cs'))
& $compiler $arguments
if ($LASTEXITCODE -ne 0) { throw 'Test compilation failed.' }
if ($Fsr) { & $exe $Fsr } else { & $exe }
if ($LASTEXITCODE -ne 0) { throw 'Launcher catalog tests failed.' }
