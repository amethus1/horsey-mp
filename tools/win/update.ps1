# Horsey MP for Windows: brings this folder up to the newest Windows build on GitHub
# (the "windows-latest" release, which GitHub Actions makes on every push to main),
# then returns. "Play Horsey MP.bat" runs it before each start.
#
# Never in the way of playing: with no network, GitHub not answering, the game
# running from this folder, or anything else unexpected, it says so and leaves the
# folder as it was. The run folder (your copies of the save, mp.cfg, logs) and a
# relay\default.txt of your own are never touched.
#
#   HMP_NO_UPDATE=1   skips the check
param(
  [string]$Repo = 'amethus1/horsey-mp',
  [string]$Tag = 'windows-latest'
)
$ErrorActionPreference = 'Stop'
$here = $PSScriptRoot

if ($env:HMP_NO_UPDATE) { exit 0 }
# A folder built from a checkout (build/windows/HorseyMP): that is the developer's.
if (Test-Path (Join-Path $here '..\..\..\build-windows.sh')) {
  Write-Host 'Horsey MP: a development build, not updating it.'
  exit 0
}

$verFile = Join-Path $here 'version.txt'
$have = ''
if (Test-Path $verFile) { $have = (Get-Content $verFile -TotalCount 1).Trim() }

try {
  [Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
  $headers = @{ 'User-Agent' = 'HorseyMP-updater'; Accept = 'application/vnd.github+json' }
  $rel = Invoke-RestMethod -Uri "https://api.github.com/repos/$Repo/releases/tags/$Tag" -Headers $headers -TimeoutSec 15
} catch {
  Write-Host "Horsey MP: could not check for updates ($($_.Exception.Message)). Starting this version."
  exit 0
}

$want = "$($rel.target_commitish)".Trim()
$asset = $rel.assets | Where-Object { $_.name -eq 'HorseyMP-windows.zip' } | Select-Object -First 1
if (-not $want -or -not $asset) {
  Write-Host 'Horsey MP: the update on GitHub is not complete. Starting this version.'
  exit 0
}
if ($want -eq $have) {
  Write-Host "Horsey MP is up to date ($($have.Substring(0, [Math]::Min(7, $have.Length))))."
  exit 0
}

# A game started from this folder holds hmp.dll open: then leave it all as it is.
$dll = Join-Path $here 'hmp.dll'
if (Test-Path $dll) {
  try {
    ([IO.File]::Open($dll, 'Open', 'ReadWrite', 'None')).Close()
  } catch {
    Write-Host 'Horsey MP: an update is ready, but the game is running. Quit it and start again to update.'
    exit 0
  }
}

Write-Host "Horsey MP: updating to $($want.Substring(0, 7))..."
$tmp = Join-Path ([IO.Path]::GetTempPath()) ("HorseyMP-update-" + [Guid]::NewGuid().ToString('N'))
try {
  New-Item -ItemType Directory -Path $tmp | Out-Null
  $zip = Join-Path $tmp 'HorseyMP-windows.zip'
  Invoke-WebRequest -Uri $asset.browser_download_url -OutFile $zip -UseBasicParsing -Headers @{ 'User-Agent' = 'HorseyMP-updater' } -TimeoutSec 120
  Expand-Archive -Path $zip -DestinationPath (Join-Path $tmp 'x')
  $src = Join-Path $tmp 'x\HorseyMP'
  if (-not (Test-Path (Join-Path $src 'hmp.dll')) -or -not (Test-Path (Join-Path $src 'hmp_launch.exe'))) {
    throw 'the download does not look like Horsey MP'
  }
  $src = (Get-Item -LiteralPath $src).FullName
  $changed = 0
  Get-ChildItem -LiteralPath $src -Recurse -File | ForEach-Object {
    $part = $_.FullName.Substring($src.Length + 1)
    if ($part -like 'run\*') { return }                       # the player's own
    $dst = Join-Path $here $part
    if ($part -eq 'relay\default.txt' -and (Test-Path $dst)) { return } # set by the player
    if ((Test-Path $dst) -and (Get-FileHash $dst).Hash -eq (Get-FileHash $_.FullName).Hash) { return }
    New-Item -ItemType Directory -Force -Path (Split-Path $dst) | Out-Null
    Copy-Item -Force -Path $_.FullName -Destination $dst
    $changed++
  }
  [IO.File]::WriteAllText($verFile, "$want`r`n")
  Write-Host "Horsey MP: updated ($changed files)."
} catch {
  Write-Host "Horsey MP: the update failed ($($_.Exception.Message)). Starting this version."
} finally {
  Remove-Item -Recurse -Force -Path $tmp -ErrorAction SilentlyContinue
}
exit 0
