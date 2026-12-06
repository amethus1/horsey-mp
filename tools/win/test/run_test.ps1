# The Windows loader, end to end, without the game: starts the stand-in game
# (fake_game.c, with a real SDL3.dll beside it) through hmp_launch.exe, lets the mod
# run a few commands, and checks its log. CI runs it on a Windows runner:
#
#   powershell -File tools\win\test\run_test.ps1 -Pkg build\windows\HorseyMP -Game build\windows\test
param(
  [Parameter(Mandatory = $true)][string]$Pkg,  # the HorseyMP folder (build-windows.sh)
  [Parameter(Mandatory = $true)][string]$Game  # folder with Crispr.exe and SDL3.dll
)
$ErrorActionPreference = 'Stop'
$Pkg = (Resolve-Path $Pkg).Path
$Game = (Resolve-Path $Game).Path
$run = Join-Path $Pkg 'run\citest'
if (Test-Path $run) { Remove-Item -Recurse -Force $run }

$env:HORSEY_GAME_EXE = Join-Path $Game 'Crispr.exe'
$env:FOREGROUND = '1'
$env:HMP_BIND = '127.0.0.1'
$env:HMP_NAME = 'Tester'
$env:HMP_SCRIPT = 'wait 30; shot first; mp host 47800; wait 60; mark done; quit'
& (Join-Path $Pkg 'hmp_launch.exe') citest
if ($LASTEXITCODE -ne 0) { throw "hmp_launch.exe failed ($LASTEXITCODE)" }

$logPath = Join-Path $run 'hook.log'
if (-not (Test-Path $logPath)) { throw "no hook.log: the mod did not start" }
$log = Get-Content $logPath -Raw
Write-Output '---- hook.log'
Write-Output $log
Write-Output '----'

$failed = 0
function Check([string]$what, [bool]$ok) {
  if ($ok) { Write-Output "ok    $what" } else { Write-Output "FAIL  $what"; $script:failed++ }
}
$m = [regex]::Match($log, 'import table: (\d+) hooks? in the game')
# the stand-in imports 6 of the hooked functions: CreateRenderer, GetPrefPath,
# PollEvent, RenderClear, RenderPresent, Quit
Check 'the game''s SDL3 imports were hooked (6)' ($m.Success -and [int]$m.Groups[1].Value -eq 6)
Check 'the save folder was redirected to run\citest\save' ($log -match 'GetPrefPath\(CaptainGames, Horse\) -> .*run\\citest\\save\\')
Check 'the game wrote its save there' (Test-Path (Join-Path $run 'save\save1.dat'))
Check 'frames reached the mod' ($log -match 'first frame: renderer')
Check 'a screenshot was taken' ((Test-Path (Join-Path $run 'shots\first.png')) -or (Test-Path (Join-Path $run 'shots\first.bmp')))
Check 'the session was hosted (UDP)' ($log -match 'net: listening on 127\.0\.0\.1:478\d\d')
Check 'the script ran to its end' ((Get-Content (Join-Path $run 'mark') -Raw -ErrorAction SilentlyContinue) -match 'done')
Check 'the quit command ended the game through SDL_Quit' ($log -match 'game exiting after \d+ frames')
Check 'the racing offsets are switched off, not guessed' ($log -match 'race: the race offsets are for the Apple-silicon game' -or $log -notmatch 'race: game build recognised')

if ($failed) { throw "$failed check(s) failed" }
Write-Output 'Windows loader test passed.'
