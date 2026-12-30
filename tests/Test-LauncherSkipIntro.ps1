$ErrorActionPreference = 'Stop'
# The launchers' start-up skip on Windows: KytyLauncher.exe's (LauncherSkipIntroTests.cs: its setting, Play's command
# and its text, no game files needed) and launcher.ps1's (its -DryRun play command from a copy of the script in a
# folder of its own, with a settings file written there: KYTY_SKIP_INTRO=2 only when on, and a KYTY_SKIP_INTRO the game
# gets anyway wins).
$root = Split-Path $PSScriptRoot -Parent
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
$compiler = & $vswhere -latest -products '*' -requires Microsoft.Component.MSBuild -find 'MSBuild/Current/Bin/Roslyn/csc.exe'
if (!$compiler) { throw 'Visual Studio C# compiler not found.' }
$out = Join-Path $root '_Build/launcher-skip-intro-tests'
New-Item -ItemType Directory -Force $out | Out-Null
$exe = Join-Path $out 'LauncherSkipIntroTests.exe'
$sources = @('SkipIntro.cs', 'Weave.cs', 'ReserveCore.cs', 'Mode4.cs', 'Settings.cs', 'Strings.cs', 'Texts.cs', 'Commands.cs', 'Details.cs', 'Platform.cs', 'Game.cs',
	'KeyboardPrompts.cs', 'KeyboardLayout.cs', 'PromptTexture.cs', 'PageMarks.cs') | ForEach-Object { Join-Path $root "launcher-windows/$_" }
$arguments = @('/nologo', '/target:exe', '/r:System.Drawing.dll', '/r:System.Web.Extensions.dll', "/out:$exe") + $sources +
	@((Join-Path $PSScriptRoot 'LauncherSkipIntroTests.cs'))
& $compiler $arguments
if ($LASTEXITCODE -ne 0) { throw 'Test compilation failed.' }
& $exe $root
if ($LASTEXITCODE -ne 0) { throw 'Launcher start-up skip tests failed.' }

$folder = Join-Path ([IO.Path]::GetTempPath()) ("kyty-skip-intro-ps1-" + [Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Force $folder | Out-Null
Copy-Item (Join-Path $root 'launcher.ps1') $folder
$failed = 0
# launcher.ps1 -DryRun's play line with these settings, the -Set pairs of it.
function Get-Sets([bool]$skip, [string]$extra) {
	@{ skip_intro = $skip; extra_args = $extra } | ConvertTo-Json | Set-Content (Join-Path $folder 'launcher-settings.json') -Encoding UTF8
	$lines = & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $folder 'launcher.ps1') -DryRun
	$play = @($lines | Where-Object { $_ -like 'play:*' })[0]
	if ($play -notmatch ' -Set ([^ ]+)') { return @() }
	return @($Matches[1] -split ',(?=[A-Za-z_][A-Za-z0-9_]*=)')
}
function Test-Row([string]$what, $got, $want) {
	if ("$got" -ne "$want") { Write-Host "FAIL (launcher.ps1): $what = $got, not $want"; $script:failed++ }
}
function Get-Skip($sets) { return (@($sets | Where-Object { $_ -like 'KYTY_SKIP_INTRO=*' }) -join ' ') }
try {
	Remove-Item env:KYTY_SKIP_INTRO -ErrorAction SilentlyContinue
	$off = Get-Sets $false ''
	$on = Get-Sets $true ''
	Write-Host "launcher.ps1 Play's -Set, off: $($off -join ',')"
	Write-Host "launcher.ps1 Play's -Set, on:  $($on -join ',')"
	Test-Row 'off' (Get-Skip $off) ''
	Test-Row 'on' (Get-Skip $on) 'KYTY_SKIP_INTRO=2'
	Test-Row 'on adds only it' (@($on | Where-Object { $_ -notin $off }) -join ' ') 'KYTY_SKIP_INTRO=2'
	Test-Row 'the options'' pair, on' (Get-Skip (Get-Sets $true '-Set KYTY_SKIP_INTRO=1')) 'KYTY_SKIP_INTRO=1'
	Test-Row 'the options'' pair, off' (Get-Skip (Get-Sets $false '-Set KYTY_SKIP_INTRO=0')) 'KYTY_SKIP_INTRO=0'
	$env:KYTY_SKIP_INTRO = '1'
	Test-Row 'the environment, on' (Get-Skip (Get-Sets $true '')) ''
	Remove-Item env:KYTY_SKIP_INTRO
} finally {
	Remove-Item env:KYTY_SKIP_INTRO -ErrorAction SilentlyContinue
	Remove-Item -LiteralPath (Join-Path $folder 'launcher-settings.json'), (Join-Path $folder 'launcher.ps1') -ErrorAction SilentlyContinue
	Remove-Item -LiteralPath $folder -ErrorAction SilentlyContinue
}
if ($failed -ne 0) { throw "launcher.ps1's start-up skip: $failed failed." }
Write-Host "launcher.ps1's start-up skip passed."
