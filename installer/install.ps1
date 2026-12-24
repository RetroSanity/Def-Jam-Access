# Def Jam Access installer: puts the mod into your own copy of Def Jam Recompiled (the PC port of
# Def Jam: Fight for NY). Started by "Install Def Jam Access.bat"; "Uninstall Def Jam Access.bat"
# starts it with -Uninstall. Run it again after the PC port updates itself (an update builds the game
# into a new folder, without the mod).
param([switch]$Uninstall, [string]$Folder = '')
$ErrorActionPreference = 'Continue'
$ProgressPreference = 'SilentlyContinue'
[Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12
$Repo = 'RetroSanity/Def-Jam-Access'
$here = Split-Path -Parent $PSScriptRoot
$mod = Join-Path $here 'mod'

function Say([string]$text) { Write-Host $text }
function Stop-Here([string]$why) { Write-Host ''; Write-Host $why; exit 1 }
function Get-Sha([string]$file) { (Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash.ToLower() }

# ---- where Def Jam Recompiled is
function Get-Builds([string]$root) {
    $exes = @()
    $ini = Join-Path $root 'game\installed.ini'
    if (Test-Path -LiteralPath $ini) {
        foreach ($line in (Get-Content -LiteralPath $ini -ErrorAction SilentlyContinue)) {
            if ($line -match '^\s*executable\s*=\s*(.+)$') { $e = $Matches[1].Trim(); if (Test-Path -LiteralPath $e) { $exes += (Get-Item -LiteralPath $e).FullName } }
        }
    }
    $versions = Join-Path $root 'game\versions'
    if (Test-Path -LiteralPath $versions) {
        Get-ChildItem -LiteralPath $versions -Directory -ErrorAction SilentlyContinue | ForEach-Object {
            Get-ChildItem -LiteralPath (Join-Path $_.FullName 'source\build') -Directory -ErrorAction SilentlyContinue | ForEach-Object {
                $e = Join-Path $_.FullName 'defjam_recomp.exe'
                if (Test-Path -LiteralPath $e) { $exes += (Get-Item -LiteralPath $e).FullName }
            }
        }
    }
    # a folder with the game program itself in it
    $direct = Join-Path $root 'defjam_recomp.exe'
    if (Test-Path -LiteralPath $direct) { $exes += (Get-Item -LiteralPath $direct).FullName }
    return @($exes | Sort-Object -Unique)
}

$roots = @()
if ($Folder) { $roots += $Folder }
$roots += (Join-Path $env:LOCALAPPDATA 'Programs\DefJamRecompiled')
$roots += (Join-Path $env:LOCALAPPDATA 'DefJamRecompiled')
# this copy of the installer may itself be in the Def Jam Access folder inside Def Jam Recompiled's folder
$roots += (Split-Path -Parent $here)
$builds = @(); $root = ''
foreach ($r in $roots) { if ($r -and (Test-Path -LiteralPath $r)) { $b = @(Get-Builds $r); if ($b.Count) { $builds = $b; $root = (Get-Item -LiteralPath $r).FullName; break } } }
while (-not $builds.Count) {
    Say 'Def Jam Recompiled was not found in its usual place.'
    Say 'Type or paste the folder where you installed it (the folder that has DefJamRecompiled.exe in it), then press Enter.'
    Say 'Or just press Enter to stop.'
    $answer = (Read-Host 'Folder').Trim().Trim('"')
    if (-not $answer) { Stop-Here 'Nothing was changed.' }
    if (Test-Path -LiteralPath $answer -PathType Leaf) { $answer = Split-Path -Parent $answer }
    if (Test-Path -LiteralPath $answer) { $builds = @(Get-Builds $answer); $root = (Get-Item -LiteralPath $answer).FullName }
    if (-not $builds.Count) { Say 'The game was not found there. It is built the first time you set it up and play it in Def Jam Recompiled.'; Say '' }
}

# ---- the game has to be closed
while (Get-Process -Name 'defjam_recomp' -ErrorAction SilentlyContinue) {
    Say 'Def Jam: Fight for NY is running. Close the game, then press Enter.'
    [void](Read-Host)
}

if ($Uninstall) {
    foreach ($exe in $builds) {
        $dir = Split-Path -Parent $exe
        Remove-Item -LiteralPath (Join-Path $dir 'xinput1_4.dll') -Force -ErrorAction SilentlyContinue
        Remove-Item -LiteralPath (Join-Path $dir 'xinput1_4.dll.old') -Force -ErrorAction SilentlyContinue
        Remove-Item -LiteralPath (Join-Path $dir 'access') -Recurse -Force -ErrorAction SilentlyContinue
    }
    Say "Def Jam Access is taken out of $($builds.Count) copies of the game. Your saves and the game itself are not touched."
    exit 0
}

# ---- the mod's files: the newest version, from GitHub if it can be reached, else the ones beside this installer
$bundled = '0'
$vfile = Join-Path $mod 'access\version.txt'
if (Test-Path -LiteralPath $vfile) { $bundled = (Get-Content -LiteralPath $vfile -TotalCount 1).Trim() }
function Newer([string]$a, [string]$b) {
    $x = @($a.Split('.') | ForEach-Object { [int]("0$_" -replace '\D', '') }); $y = @($b.Split('.') | ForEach-Object { [int]("0$_" -replace '\D', '') })
    for ($i = 0; $i -lt [Math]::Max($x.Count, $y.Count); $i++) { $p = if ($i -lt $x.Count) { $x[$i] } else { 0 }; $q = if ($i -lt $y.Count) { $y[$i] } else { 0 }; if ($p -ne $q) { return $p -gt $q } }
    return $false
}
$tmp = Join-Path ([IO.Path]::GetTempPath()) ('defjamaccess-' + [Guid]::NewGuid().ToString('N'))
$source = $mod
$version = $bundled
Say 'Looking for the newest version of Def Jam Access.'
try {
    $list = (Invoke-WebRequest -UseBasicParsing -Uri "https://github.com/$Repo/releases/latest/download/update.txt" -TimeoutSec 20 -ErrorAction Stop).Content
    if ($list -is [byte[]]) { $list = [Text.Encoding]::UTF8.GetString($list) }
    $lines = @($list -split "`r?`n")
    if ($lines[0] -eq 'DEF JAM ACCESS UPDATE 1') {
        $latest = ''; $tag = ''
        foreach ($l in $lines) { if ($l -like "version`t*") { $latest = $l.Substring(8) } elseif ($l -like "tag`t*") { $tag = $l.Substring(4) } }
        if ($latest -and $tag -and (Newer $latest $bundled)) {
            Say "Downloading version $latest."
            New-Item -ItemType Directory -Force -Path $tmp | Out-Null
            $ok = $true
            foreach ($l in $lines) {
                if ($l -notlike "file`t*") { continue }
                $f = $l.Split("`t"); $sha = $f[1]; $asset = $f[3]; $rel = $f[4]
                $to = Join-Path $tmp $rel
                New-Item -ItemType Directory -Force -Path (Split-Path -Parent $to) | Out-Null
                $have = Join-Path $mod $rel
                if ((Test-Path -LiteralPath $have) -and (Get-Sha $have) -eq $sha) { Copy-Item -LiteralPath $have -Destination $to -Force; continue }
                try { Invoke-WebRequest -UseBasicParsing -Uri "https://github.com/$Repo/releases/download/$tag/$asset" -OutFile $to -TimeoutSec 120 -ErrorAction Stop } catch { $ok = $false; break }
                if ((Get-Sha $to) -ne $sha) { $ok = $false; break }
            }
            if ($ok) { $source = $tmp; $version = $latest }
            else { Say "Version $latest did not download properly, so version $bundled from this folder is used. The mod updates itself when the game starts." }
        }
    }
} catch { Say "GitHub could not be reached, so version $bundled from this folder is used." }

# ---- put it in every copy of the game
$settings = $null
foreach ($exe in $builds) {   # the settings you chose in the mod menu, from the copy that has them
    $s = Join-Path (Split-Path -Parent $exe) 'access\settings.ini'
    if ((Test-Path -LiteralPath $s) -and (-not $settings -or (Get-Item -LiteralPath $s).LastWriteTime -gt (Get-Item -LiteralPath $settings).LastWriteTime)) { $settings = $s }
}
$done = 0
foreach ($exe in $builds) {
    $dir = Split-Path -Parent $exe
    try {
        Copy-Item -LiteralPath (Join-Path $source 'xinput1_4.dll') -Destination (Join-Path $dir 'xinput1_4.dll') -Force -ErrorAction Stop
        $access = Join-Path $dir 'access'
        New-Item -ItemType Directory -Force -Path $access | Out-Null
        Copy-Item -Path (Join-Path $source 'access\*') -Destination $access -Recurse -Force -ErrorAction Stop
        $mine = Join-Path $access 'settings.ini'
        if ($settings -and -not (Test-Path -LiteralPath $mine)) { Copy-Item -LiteralPath $settings -Destination $mine }
        Remove-Item -LiteralPath (Join-Path $access 'update') -Recurse -Force -ErrorAction SilentlyContinue
        $done++
    } catch { Say "Could not write to $dir. $($_.Exception.Message)" }
}

# ---- a copy of this installer in Def Jam Recompiled's folder, to run again after the port updates
if ($root -and (Test-Path -LiteralPath (Join-Path $root 'game'))) {
    $keep = Join-Path $root 'Def Jam Access'
    if ((Get-Item -LiteralPath $here).FullName -ne $keep) {
        try {
            New-Item -ItemType Directory -Force -Path (Join-Path $keep 'installer'), (Join-Path $keep 'mod') | Out-Null
            Copy-Item -LiteralPath (Join-Path $here 'Install Def Jam Access.bat'), (Join-Path $here 'Uninstall Def Jam Access.bat') -Destination $keep -Force -ErrorAction SilentlyContinue
            Copy-Item -LiteralPath (Join-Path $here 'installer\install.ps1') -Destination (Join-Path $keep 'installer') -Force -ErrorAction SilentlyContinue
            Copy-Item -Path (Join-Path $source '*') -Destination (Join-Path $keep 'mod') -Recurse -Force -ErrorAction SilentlyContinue
            $readme = Join-Path $here 'README.txt'
            if (Test-Path -LiteralPath $readme) { Copy-Item -LiteralPath $readme -Destination $keep -Force -ErrorAction SilentlyContinue }
        } catch { }
    }
}
Remove-Item -LiteralPath $tmp -Recurse -Force -ErrorAction SilentlyContinue

Say ''
if (-not $done) { Stop-Here 'Def Jam Access could not be installed.' }
Say "Def Jam Access version $version is installed$(if ($done -gt 1) { " in $done copies of the game" })."
Say 'Start Def Jam: Fight for NY as usual. When the mod is running it says "Def Jam Access loaded."'
Say 'In the game, press Back on the title screen or the main menu for the mod menu.'
if ($root -and (Test-Path -LiteralPath (Join-Path $root 'Def Jam Access'))) { Say "If Def Jam Recompiled updates itself, run Install Def Jam Access.bat again. There is a copy in $(Join-Path $root 'Def Jam Access')." }
exit 0
