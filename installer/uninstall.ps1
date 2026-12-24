param(
    [Parameter(Mandatory = $false)]
    [string]$InstallDir = $PSScriptRoot,

    [Parameter(Mandatory = $false)]
    [switch]$RemoveUserData
)

$ErrorActionPreference = 'Stop'

Get-Process -Name 'LumenWall' -ErrorAction SilentlyContinue | ForEach-Object {
    try {
        $_.CloseMainWindow() | Out-Null
        if (-not $_.WaitForExit(2000)) {
            $_.Kill()
            $_.WaitForExit(3000) | Out-Null
        }
    } catch {}
}

Remove-ItemProperty -Path 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Run' -Name 'LumenWall' -ErrorAction SilentlyContinue
Remove-Item -Path 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\LumenWall' -Recurse -Force -ErrorAction SilentlyContinue

$startMenuDir = Join-Path $env:APPDATA 'Microsoft\Windows\Start Menu\Programs\LumenWall'
Remove-Item -Path $startMenuDir -Recurse -Force -ErrorAction SilentlyContinue

$desktopShortcut = Join-Path ([Environment]::GetFolderPath('Desktop')) 'LumenWall.lnk'
Remove-Item -Path $desktopShortcut -Force -ErrorAction SilentlyContinue

if ($RemoveUserData) {
    $dataDir = Join-Path $env:LOCALAPPDATA 'LumenWall'
    Remove-Item -Path $dataDir -Recurse -Force -ErrorAction SilentlyContinue
}

if (Test-Path $InstallDir) {
    $escaped = $InstallDir.Replace('"', '""')
    Start-Process -FilePath 'cmd.exe' -WindowStyle Hidden -ArgumentList "/c ping -n 2 127.0.0.1 >nul & rmdir /s /q `"$escaped`"" | Out-Null
}

Write-Host 'LumenWall uninstalled.'
