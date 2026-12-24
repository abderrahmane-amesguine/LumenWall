$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$build = Join-Path $root 'build'

Write-Host 'Configuring LumenWall (x64, Release)...'
cmake -S $root -B $build -A x64 -DCMAKE_BUILD_TYPE=Release
if ($LASTEXITCODE -ne 0) { throw "CMake configure failed with exit code $LASTEXITCODE" }

Write-Host 'Building LumenWall...'
cmake --build $build --config Release --parallel
if ($LASTEXITCODE -ne 0) { throw "CMake build failed with exit code $LASTEXITCODE" }

$exe = Join-Path $build 'Release\LumenWall.exe'
if (-not (Test-Path $exe)) {
    throw "Build completed but executable was not found at: $exe"
}
Write-Host "Build succeeded: $exe"
