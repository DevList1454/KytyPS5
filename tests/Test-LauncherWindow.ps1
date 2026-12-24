# The Windows launcher's window (LauncherWindowTests.cs), built into a KytyLauncher.exe of its own and run from a folder of
# its own: every page at every size, in each language, on several PCs, drawn without being shown; and the settings file
# left as it was. -Keys: every control reached by the directions alone (a window opens off the screen and takes the focus).
param([switch]$Keys, [string]$Game = '')
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
# (Rebuilt whole: a source put back with its old date would otherwise be left out of the program tested.)
& cmd /c "`"$root\launcher-windows\build.cmd`" /t:Rebuild /p:LauncherTests=true /p:OutputPath=..\_Build\launcher-window-tests\ /p:IntermediateOutputPath=..\_Build\launcher-window-tests-obj\"
if ($LASTEXITCODE -ne 0) { throw 'The test launcher did not build.' }
$out = Join-Path $root '_Build\launcher-window-tests'
# (Each test in a folder of its own, with a settings file of its own. A game's folder, -Game, brings its art and name;
# without one it is a game of the tests' own.)
function New-Folder([string]$name) {
	$folder = "$out\$name"
	New-Item -ItemType Directory -Force "$folder\_PipelineCache\static" | Out-Null
	Copy-Item "$out\KytyLauncher.exe" $folder -Force
	Set-Content "$folder\run-windows.ps1" '' # (what the launcher takes for its own folder)
	@{ game = $Game; fps120 = $true } | ConvertTo-Json | Set-Content "$folder\launcher-settings.json" -Encoding UTF8
	Set-Content "$folder\_PipelineCache\static\PPSA01341_01.007.000.bin" ''
	if (Test-Path "$folder\report.txt") { [IO.File]::Delete("$folder\report.txt") } # (an earlier run's)
	return $folder
}
function Start-Test([string]$name, [string]$arguments) {
	$kind, $rest = $arguments -split ' ', 2
	$folder = New-Folder $name
	$process = Start-Process "$folder\KytyLauncher.exe" -ArgumentList "--test $kind `"$folder\report.txt`" $rest" -WorkingDirectory $folder -PassThru
	$null = $process.Handle # (its exit code is kept)
	return @{ Name = $name; Process = $process; Report = "$folder\report.txt" }
}
$tests = @()
if ($Keys) {
	foreach ($pc in 'amd,fsr4,ecores', 'rtx,streamline,fsr4,twogpus', 'amd,nogame') {
		$test = Start-Test "keys-$($pc -replace ',', '-')" "keys $pc"
		$test.Process.WaitForExit()
		$tests += $test
	}
} else {
	$tests += Start-Test 'file' 'file'
	$tests += Start-Test 'ways' 'ways'
	foreach ($language in 'en', 'zh', 'ru') { foreach ($pcs in 'amd amd,fsr4,twogpus gtx,untitled amd,nogame', 'rtx rtx,streamline,fsr4,twogpus amd,badgame,fsrpart amd,lowram,fewcores,ecores') {
		$tests += Start-Test "layout-$language-$($pcs.Length)" "layout $language $pcs" } }
}
$failed = 0
foreach ($test in $tests) {
	$test.Process.WaitForExit()
	$report = @(if (Test-Path $test.Report) { Get-Content $test.Report -Encoding UTF8 } else { 'no report' })
	"$($test.Name): $($report[-1])"
	# (Something looked at, nothing found, and the program says so too.)
	if ($test.Process.ExitCode -ne 0 -or $report[-1] -notmatch '^[1-9]\d* views, 0 problems$') { $failed++; $report | Select-Object -First 20 }
}
if (!$Keys) {
	# --play, as Steam starts it: the game with the saved settings and no window, no question and no wait for a key.
	$folder = New-Folder 'play'
	$game = "$folder\game"
	New-Item -ItemType Directory -Force "$game\sce_sys" | Out-Null
	Set-Content "$game\eboot.bin" ''
	Set-Content "$game\sce_sys\param.json" '{"titleId": "PPSA01341", "contentVersion": "01.007.000"}'
	@{ game = $game; fps120 = $true; reserve_core = $true } | ConvertTo-Json | Set-Content "$folder\launcher-settings.json" -Encoding UTF8
	$env:KYTY_LAUNCHER_NOTES = "$folder\notes.txt" # (the start is noted there in place of being made)
	if (Test-Path $env:KYTY_LAUNCHER_NOTES) { [IO.File]::Delete($env:KYTY_LAUNCHER_NOTES) }
	try {
		$process = Start-Process "$folder\KytyLauncher.exe" -ArgumentList '--play' -WorkingDirectory $folder -PassThru
		$null = $process.Handle
		if (!$process.WaitForExit(20000)) { $process.Kill(); throw '--play does not end with the game.' }
	} finally { $env:KYTY_LAUNCHER_NOTES = $null }
	$notes = @(Get-Content "$folder\notes.txt" -ErrorAction SilentlyContinue)
	$right = $notes.Count -eq 1 -and $notes[0].StartsWith('start /v:on /s /c ') -and $notes[0].Contains("-Game `"$game`"") -and $notes[0].Contains(' -Fps120 ') -and $notes[0] -notmatch '-Prompt|pause|-ReserveCore'
	"play: $(if ($right) { 'as it should be' } else { $notes -join ' + ' })"
	if (!$right -or $process.ExitCode -ne 0) { $failed++ }
}
if ($failed -ne 0) { throw "Launcher window tests: $failed failed." }
'Launcher window tests passed.'
