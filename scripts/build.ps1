$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot

Push-Location $root
try {
    Write-Host 'Building LumenWall (Rust, x64 Release)...'
    $process = Start-Process -FilePath 'cargo' -ArgumentList @('build', '--release', '--locked') -NoNewWindow -Wait -PassThru
    if ($process.ExitCode -ne 0) { throw "Cargo build failed with exit code $($process.ExitCode)" }
} finally {
    Pop-Location
}

$exe = Join-Path $root 'target\release\LumenWall.exe'
if (-not (Test-Path $exe)) {
    throw "Build completed but executable was not found at: $exe"
}
Write-Host "Build succeeded: $exe"
