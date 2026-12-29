param(
    [Parameter(Mandatory = $false)]
    [string]$InstallDir = (Join-Path $env:LOCALAPPDATA "Programs\LumenWall"),

    [Parameter(Mandatory = $false)]
    [switch]$DesktopShortcut,

    [Parameter(Mandatory = $false)]
    [switch]$Startup,

    [Parameter(Mandatory = $false)]
    [switch]$Launch
)

$ErrorActionPreference = 'Stop'
$scriptDir = $PSScriptRoot
$repoRoot = Split-Path -Parent $scriptDir

$exeSource = @(
    (Join-Path $scriptDir 'LumenWall.exe'),
    (Join-Path $repoRoot 'target\release\LumenWall.exe'),
    (Join-Path $repoRoot 'build\Release\LumenWall.exe')
) | Where-Object { Test-Path $_ } | Select-Object -First 1

if (-not $exeSource) {
    throw 'LumenWall.exe was not found next to install.ps1, in target\release\LumenWall.exe, or in build\Release\LumenWall.exe.'
}

$licenseSource = @(
    (Join-Path $scriptDir 'LICENSE'),
    (Join-Path $repoRoot 'LICENSE')
) | Where-Object { Test-Path $_ } | Select-Object -First 1

$readmeSource = @(
    (Join-Path $scriptDir 'README.md'),
    (Join-Path $repoRoot 'README.md')
) | Where-Object { Test-Path $_ } | Select-Object -First 1

$uninstallSource = Join-Path $scriptDir 'uninstall.ps1'

# Stop any running LumenWall instance from the target directory before copying.
Get-Process -Name 'LumenWall' -ErrorAction SilentlyContinue | ForEach-Object {
    try {
        $_.CloseMainWindow() | Out-Null
        if (-not $_.WaitForExit(2000)) {
            $_.Kill()
            $_.WaitForExit(3000) | Out-Null
        }
    } catch {}
}

New-Item -ItemType Directory -Force -Path $InstallDir | Out-Null
$targetExe = Join-Path $InstallDir 'LumenWall.exe'
Copy-Item -Path $exeSource -Destination $targetExe -Force
if ($licenseSource) { Copy-Item -Path $licenseSource -Destination (Join-Path $InstallDir 'LICENSE') -Force }
if ($readmeSource) { Copy-Item -Path $readmeSource -Destination (Join-Path $InstallDir 'README.md') -Force }
if (Test-Path $uninstallSource) {
    Copy-Item -Path $uninstallSource -Destination (Join-Path $InstallDir 'uninstall.ps1') -Force
}

$shell = New-Object -ComObject WScript.Shell
$startMenuDir = Join-Path $env:APPDATA 'Microsoft\Windows\Start Menu\Programs\LumenWall'
New-Item -ItemType Directory -Force -Path $startMenuDir | Out-Null

$mainShortcut = $shell.CreateShortcut((Join-Path $startMenuDir 'LumenWall.lnk'))
$mainShortcut.TargetPath = $targetExe
$mainShortcut.WorkingDirectory = $InstallDir
$mainShortcut.IconLocation = "$targetExe,0"
$mainShortcut.Description = 'LumenWall - Lightweight GPU-Accelerated Desktop Wallpapers'
$mainShortcut.Save()

if (Test-Path (Join-Path $InstallDir 'uninstall.ps1')) {
    $uninstallShortcut = $shell.CreateShortcut((Join-Path $startMenuDir 'Uninstall LumenWall.lnk'))
    $uninstallShortcut.TargetPath = 'powershell.exe'
    $uninstallShortcut.Arguments = "-NoProfile -ExecutionPolicy Bypass -File `"$InstallDir\uninstall.ps1`""
    $uninstallShortcut.WorkingDirectory = $InstallDir
    $uninstallShortcut.IconLocation = "$targetExe,0"
    $uninstallShortcut.Save()
}

if ($DesktopShortcut) {
    $desktopPath = [Environment]::GetFolderPath('Desktop')
    $desktopShortcut = $shell.CreateShortcut((Join-Path $desktopPath 'LumenWall.lnk'))
    $desktopShortcut.TargetPath = $targetExe
    $desktopShortcut.WorkingDirectory = $InstallDir
    $desktopShortcut.IconLocation = "$targetExe,0"
    $desktopShortcut.Save()
}

if ($Startup) {
    $runKey = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Run'
    New-Item -Path $runKey -Force | Out-Null
    Set-ItemProperty -Path $runKey -Name 'LumenWall' -Value "`"$targetExe`""
}

$versionInfo = (Get-Item $targetExe).VersionInfo.ProductVersion
if (-not $versionInfo) { $versionInfo = '0.4.0' }
$uninstallKey = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\LumenWall'
New-Item -Path $uninstallKey -Force | Out-Null
Set-ItemProperty -Path $uninstallKey -Name 'DisplayName' -Value 'LumenWall'
Set-ItemProperty -Path $uninstallKey -Name 'DisplayVersion' -Value $versionInfo
Set-ItemProperty -Path $uninstallKey -Name 'Publisher' -Value 'Amesguine Abderrahmane'
Set-ItemProperty -Path $uninstallKey -Name 'DisplayIcon' -Value "$targetExe,0"
Set-ItemProperty -Path $uninstallKey -Name 'InstallLocation' -Value $InstallDir
Set-ItemProperty -Path $uninstallKey -Name 'URLInfoAbout' -Value 'https://github.com/abderrahmane-amesguine/LumenWall'
Set-ItemProperty -Path $uninstallKey -Name 'NoModify' -Value 1 -Type DWord
Set-ItemProperty -Path $uninstallKey -Name 'NoRepair' -Value 1 -Type DWord
if (Test-Path (Join-Path $InstallDir 'uninstall.ps1')) {
    Set-ItemProperty -Path $uninstallKey -Name 'UninstallString' -Value "powershell.exe -NoProfile -ExecutionPolicy Bypass -File `"$InstallDir\uninstall.ps1`""
}

Write-Host "LumenWall installed to: $InstallDir"
if ($Launch) {
    Start-Process -FilePath $targetExe
}
