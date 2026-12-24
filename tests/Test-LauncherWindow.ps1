# The Windows launcher's window (LauncherWindowTests.cs), built into a KytyLauncher.exe of its own and run from a folder of
# its own: every page at every size, in each language, on several PCs, drawn without being shown; and the settings file
# left as it was. -Keys: every control reached by the directions alone (a window opens off the screen and takes the focus).
param([switch]$Keys, [string]$Game = '')
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
& cmd /c "`"$root\launcher-windows\build.cmd`" /p:LauncherTests=true /p:OutputPath=..\_Build\launcher-window-tests\ /p:IntermediateOutputPath=..\_Build\launcher-window-tests-obj\"
if ($LASTEXITCODE -ne 0) { throw 'The test launcher did not build.' }
$out = Join-Path $root '_Build\launcher-window-tests'
Set-Content "$out\run-windows.ps1" '' # (what the launcher takes for its own folder)
# (A game's folder, -Game, brings its art and name; without one the pages are the first run's.)
@{ game = $Game; fps120 = $true } | ConvertTo-Json | Set-Content "$out\launcher-settings.json" -Encoding UTF8
New-Item -ItemType Directory -Force "$out\_PipelineCache\static" | Out-Null
Set-Content "$out\_PipelineCache\static\PPSA01341_01.007.000.bin" ''
function Start-Test([string]$name, [string]$arguments) {
	$kind, $rest = $arguments -split ' ', 2
	$process = Start-Process "$out\KytyLauncher.exe" -ArgumentList "--test $kind `"$out\$name.txt`" $rest" -WorkingDirectory $out -PassThru
	$null = $process.Handle # (its exit code is kept)
	return @{ Name = $name; Process = $process }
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
	$report = @(Get-Content "$out\$($test.Name).txt" -Encoding UTF8)
	"$($test.Name): $($report[-1])"
	if ($test.Process.ExitCode -ne 0) { $failed++; $report | Select-Object -First 20 }
}
if ($failed -ne 0) { throw "Launcher window tests: $failed failed." }
'Launcher window tests passed.'
