param(
    [Parameter(Mandatory = $false)]
    [string]$Version,

    [Parameter(Mandatory = $false)]
    [switch]$SkipBuild
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$dist = Join-Path $root 'dist'

if (-not $Version) {
    $cmakeContent = Get-Content (Join-Path $root 'CMakeLists.txt') -Raw
    if ($cmakeContent -match 'project\s*\(\s*LumenWall\s+VERSION\s+([0-9]+\.[0-9]+\.[0-9]+)') {
        $Version = $Matches[1]
    } else {
        throw 'Could not determine version from CMakeLists.txt. Pass -Version explicitly.'
    }
}
$Version = $Version.TrimStart('v', 'V')

if (-not $SkipBuild) {
    & (Join-Path $PSScriptRoot 'build.ps1')
}

$exe = Join-Path $root 'build\Release\LumenWall.exe'
if (-not (Test-Path $exe)) {
    throw "LumenWall.exe was not found at: $exe"
}

New-Item -ItemType Directory -Force -Path $dist | Out-Null

function Write-Sha256File([string]$FilePath) {
    $hash = (Get-FileHash -Algorithm SHA256 -Path $FilePath).Hash.ToLowerInvariant()
    $name = Split-Path -Leaf $FilePath
    "$hash  $name" | Set-Content -Path "$FilePath.sha256" -Encoding ASCII
}

# Stage portable zip (including PowerShell install/uninstall helpers).
$stage = Join-Path ([System.IO.Path]::GetTempPath()) ("LumenWall-v$Version-stage")
Remove-Item -Path $stage -Recurse -Force -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force -Path $stage | Out-Null

Copy-Item $exe $stage
Copy-Item (Join-Path $root 'LICENSE') $stage
Copy-Item (Join-Path $root 'README.md') $stage
Copy-Item (Join-Path $root 'installer\install.ps1') $stage
Copy-Item (Join-Path $root 'installer\uninstall.ps1') $stage

$zipPath = Join-Path $dist "LumenWall-v$Version-win64.zip"
Compress-Archive -Path "$stage\*" -DestinationPath $zipPath -Force
Remove-Item -Path $stage -Recurse -Force -ErrorAction SilentlyContinue
Write-Sha256File $zipPath

$distExe = Join-Path $dist 'LumenWall.exe'
Copy-Item $exe $distExe -Force
Write-Sha256File $distExe

$isccCandidates = @(
    (Get-Command iscc -ErrorAction SilentlyContinue | Select-Object -ExpandProperty Source -ErrorAction SilentlyContinue),
    "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe",
    "$env:ProgramFiles\Inno Setup 6\ISCC.exe",
    "$env:LOCALAPPDATA\Programs\Inno Setup 6\ISCC.exe"
) | Where-Object { $_ -and (Test-Path $_) }

$iscc = $isccCandidates | Select-Object -First 1
if ($iscc) {
    Write-Host "Compiling Inno Setup installer with: $iscc"
    $iss = Join-Path $root 'installer\LumenWall.iss'
    & $iscc "/DAppVersion=$Version" "/DRepoRoot=$root" "/DOutputDir=$dist" $iss
    if ($LASTEXITCODE -ne 0) {
        throw "ISCC.exe failed with exit code $LASTEXITCODE"
    }
    $setupExe = Join-Path $dist "LumenWall-Setup-v$Version-win64.exe"
    if (Test-Path $setupExe) {
        Write-Sha256File $setupExe
    }
} else {
    Write-Warning 'Inno Setup (ISCC.exe) was not found locally. Portable ZIP + install.ps1 were created; GitHub Actions builds the Setup EXE automatically.'
}

Write-Host "Release artifacts written to: $dist"
Get-ChildItem $dist | Select-Object Name, Length
