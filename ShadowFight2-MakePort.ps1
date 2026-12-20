# Shadow Fight 2 R36S port maker: from your own Shadow Fight 2 1.9.38 APK to a folder you copy onto the SD card.
# Keep this file beside the rest of the repository. Needs Windows 10 (2004+) or 11 with WSL (Ubuntu).
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Windows.Forms
$scriptDir = $PSScriptRoot
# wsl.exe and the build tools speak UTF-8; without this Windows PowerShell garbles quotes and symbols.
[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)
$OutputEncoding = [Text.UTF8Encoding]::new($false)

# Print one line of build output, coloured by what it is.
function Write-BuildLine($line) {
    if     ($line -match '^\[\d/\d\] ')           { Write-Host $line -ForegroundColor Cyan }
    elseif ($line -match '^ERROR|^\s+\| ')         { Write-Host $line -ForegroundColor Red }
    elseif ($line -match '^Done\.|built shadowfight2') { Write-Host $line -ForegroundColor Green }
    else                                            { Write-Host $line }
}

function Stop-Here($msg) { Write-Host $msg -ForegroundColor Red; exit 1 }
function Wsl-Path($winPath) { (& wsl.exe -d $script:distro -e wslpath -a $winPath | Out-String).Trim() }

# --- WSL + Ubuntu -------------------------------------------------------------
if (-not (Get-Command wsl.exe -ErrorAction SilentlyContinue)) { Stop-Here 'WSL is not available. Update Windows 10 to 2004+ or use Windows 11.' }
$list = (& wsl.exe -l -q 2>$null | Out-String) -replace "`0", ''
$distro = ($list -split "`r?`n" | Where-Object { $_ -match '^\s*Ubuntu' } | Select-Object -First 1)
if (-not $distro) {
    Write-Host 'Installing Ubuntu for WSL (one time). Windows may ask you to restart; if so, restart and run this again.' -ForegroundColor Cyan
    & wsl.exe --install -d Ubuntu
    Stop-Here 'Ubuntu was just installed. Open it once from the Start menu to finish setup, then run this file again.'
}
$distro = $distro.Trim()
Write-Host "Using WSL distro: $distro" -ForegroundColor Green

# --- choices --------------------------------------------------------------------
$dlg = New-Object System.Windows.Forms.OpenFileDialog
$dlg.Title = 'Select your own Shadow Fight 2 APK (version 1.9.38)'
$dlg.Filter = 'Android packages (*.apk)|*.apk'
$dlg.InitialDirectory = [Environment]::GetFolderPath('MyDocuments')
if ($dlg.ShowDialog() -ne 'OK') { Stop-Here 'No APK chosen.' }

$fb = New-Object System.Windows.Forms.FolderBrowserDialog
$fb.Description = 'Choose where to save the finished build. A "Shadow Fight 2 Port" folder is created inside.'
$fb.ShowNewFolderButton = $true
$fb.SelectedPath = [Environment]::GetFolderPath('Desktop')
if ($fb.ShowDialog() -ne 'OK') { Stop-Here 'No output folder chosen.' }
$dest = Join-Path $fb.SelectedPath 'Shadow Fight 2 Port'
if (Test-Path -LiteralPath $dest) {
    $r = [System.Windows.Forms.MessageBox]::Show("$dest already exists. Replace it after the new build finishes?", 'Shadow Fight 2 port', 'YesNo')
    if ($r -ne 'Yes') { Stop-Here 'Existing output kept. Run again and choose another location.' }
}

# --- Linux packages, installed as root (no sudo password needed this way) -------
Write-Host 'Preparing Ubuntu (installing build tools as root)...' -ForegroundColor Cyan
$apt = 'export DEBIAN_FRONTEND=noninteractive; apt-get update -qq && apt-get install -y -qq --no-install-recommends build-essential cmake make pkg-config curl ca-certificates unzip zip python3 gcc-arm-linux-gnueabihf libc6-dev-armhf-cross libdrm-dev libgbm-dev libasound2-dev < /dev/null 2>&1'
$aptOut = & wsl.exe -d $distro -u root -e bash -lc $apt 2>&1 | ForEach-Object { "$_" }
if ($LASTEXITCODE -ne 0) {
    $aptOut | Select-Object -Last 20 | ForEach-Object { Write-Host ('    | ' + $_) -ForegroundColor Red }
    Stop-Here 'Installing the Linux packages failed (last lines above). Check your internet connection and run this again.'
}

# --- build (in WSL's own disk: /mnt/c is slow) ---------------------------------
$wslRepo = Wsl-Path $scriptDir
$wslApk = Wsl-Path $dlg.FileName
$cmd = "set -e; rm -rf ~/sf2/src; mkdir -p ~/sf2; cp -r '$wslRepo' ~/sf2/src; cd ~/sf2/src; chmod +x tools/r36s/make-port.sh; SF_APK='$wslApk' bash tools/r36s/make-port.sh < /dev/null 2>&1"
Write-Host 'Working. Leave this window open; the first run downloads about 300 MB and compiles SDL2.' -ForegroundColor Cyan
Write-Host ''
# The log is plain UTF-8 text with no colour codes (Tee-Object would write UTF-16, which most editors and
# anything you paste it into show as garbage).
$log = Join-Path ([IO.Path]::GetTempPath()) 'ShadowFight2-MakePort.log'
$logWriter = New-Object IO.StreamWriter($log, $false, (New-Object Text.UTF8Encoding($false)))
try {
    & wsl.exe -d $distro -e bash -lc $cmd 2>&1 | ForEach-Object {
        $line = ("$_" -replace "`r", '' -replace ([char]27 + '\[[0-9;]*[A-Za-z]'), '')
        $logWriter.WriteLine($line)
        Write-BuildLine $line
    }
    $buildExit = $LASTEXITCODE
} finally { $logWriter.Dispose() }
if ($buildExit -ne 0) {
    Copy-Item $log (Join-Path ([Environment]::GetFolderPath('Desktop')) 'ShadowFight2-MakePort-error.log') -Force
    Stop-Here 'The build stopped with an error. The log is on your Desktop (ShadowFight2-MakePort-error.log). Run this again to continue.'
}

# --- copy the result out ----------------------------------------------------------
if (Test-Path -LiteralPath $dest) { Remove-Item -LiteralPath $dest -Recurse -Force }
New-Item -ItemType Directory -Path $dest | Out-Null
$wslDest = Wsl-Path $dest
& wsl.exe -d $distro -e bash -lc "cp -r ~/sf2/ShadowFight2_port_ready/. '$wslDest/'"
if ($LASTEXITCODE -ne 0) { Stop-Here "Could not copy the finished build to $dest" }
Copy-Item $log (Join-Path $dest 'build-log.txt') -Force

# The PortMaster launcher MUST sit beside the shadowfight2 folder. Copy it from this repo directly (Windows side,
# LF line endings) instead of trusting the Linux copy, then check it and show what is in the folder.
$launcherSrc = Join-Path $scriptDir 'portmaster\Shadow Fight 2.sh'
$launcherDst = Join-Path $dest 'Shadow Fight 2.sh'
if (-not (Test-Path -LiteralPath $launcherSrc)) { Stop-Here "The launcher is missing from this repository: $launcherSrc (unzip the whole zip, do not move files out of it)" }
$text = [IO.File]::ReadAllText($launcherSrc) -replace "`r`n", "`n"
[IO.File]::WriteAllText($launcherDst, $text, (New-Object System.Text.UTF8Encoding($false)))
if (-not (Test-Path -LiteralPath $launcherDst)) { Stop-Here "Could not write the launcher to $launcherDst" }
if (-not (Test-Path -LiteralPath (Join-Path $dest 'shadowfight2\shadowfight2.armhf'))) { Stop-Here 'The game binary is missing from the output (shadowfight2\shadowfight2.armhf). Check the log.' }
Write-Host ''
Write-Host 'Done. Your port folder:' -ForegroundColor Green
Write-Host "  $dest" -ForegroundColor Green
Get-ChildItem -LiteralPath $dest | ForEach-Object { Write-Host ('    ' + $_.Name) }
Write-Host ''
Write-Host 'Copy the contents of that folder into the "ports" folder on your SD card. START HERE.txt has the details.'
Start-Process explorer.exe $dest
