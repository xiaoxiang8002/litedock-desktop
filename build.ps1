param(
    [ValidateSet('Release', 'Debug')]
    [string]$Config = 'Release',
    [switch]$Clean,
    [switch]$Run
)

$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot

$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
if (-not (Test-Path $vswhere)) {
    throw 'vswhere.exe not found. Install Visual Studio 2022 Build Tools.'
}
$vsPath = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vsPath) {
    throw 'No Visual Studio installation with the MSVC x64 toolset was found.'
}
$vcvars = Join-Path $vsPath 'VC\Auxiliary\Build\vcvars64.bat'
Write-Host "Using MSVC from: $vsPath" -ForegroundColor Cyan

$envDump = cmd /s /c "`"$vcvars`" >nul 2>&1 && set"
foreach ($line in $envDump) {
    if ($line -match '^([^=]+)=(.*)$') {
        [Environment]::SetEnvironmentVariable($Matches[1], $Matches[2], 'Process')
    }
}
[Environment]::SetEnvironmentVariable('VSLANG', '1033', 'Process')

if (-not (Get-Command cmake -ErrorAction SilentlyContinue)) {
    throw 'cmake not found in the VS environment.'
}

$buildDir = Join-Path $root "build\$Config"
if ($Clean -and (Test-Path $buildDir)) { Remove-Item -Recurse -Force $buildDir }

cmake -S $root -B $buildDir -G Ninja "-DCMAKE_BUILD_TYPE=$Config"
if ($LASTEXITCODE -ne 0) { throw 'CMake configure failed.' }

cmake --build $buildDir
if ($LASTEXITCODE -ne 0) { throw 'Build failed.' }

ctest --test-dir $buildDir --output-on-failure
if ($LASTEXITCODE -ne 0) { throw 'Unit tests failed.' }

$dist = Join-Path $root 'dist'
New-Item -ItemType Directory -Force $dist | Out-Null
$exe = Join-Path $buildDir 'LiteDock.exe'
Copy-Item $exe $dist -Force
$size = [math]::Round((Get-Item (Join-Path $dist 'LiteDock.exe')).Length / 1KB)
Write-Host "Done: $dist\LiteDock.exe ($size KB)" -ForegroundColor Green

if ($Run) {
    Get-Process LiteDock -ErrorAction SilentlyContinue | Stop-Process -Force
    Start-Process (Join-Path $dist 'LiteDock.exe')
}
