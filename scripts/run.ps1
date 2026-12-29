param(
    [Parameter(Mandatory = $false)]
    [string]$WallpaperPath
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$exe = Join-Path $root 'target\release\LumenWall.exe'

if (-not (Test-Path $exe)) {
    throw 'LumenWall.exe was not found. Run .\scripts\build.ps1 first.'
}

if ($WallpaperPath) {
    Start-Process -FilePath $exe -ArgumentList @('"' + $WallpaperPath + '"')
} else {
    Start-Process -FilePath $exe
}
