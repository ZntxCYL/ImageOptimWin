[CmdletBinding()]
param()
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
Push-Location $root
try {
    cmake -S native/windows -B dist/native-build -A x64 -DNATIVE_TEST_PUBLIC_KEY=
    if ($LASTEXITCODE) { throw 'Native CMake configure failed' }
    cmake --build dist/native-build --config Release --parallel
    if ($LASTEXITCODE) { throw 'Native compilation failed' }
    New-Item -ItemType Directory -Force dist/native-preview | Out-Null
    Copy-Item dist/native-build/Release/ImageOptim.Win.exe dist/native-preview -Force
    Copy-Item dist/native-build/Release/ImageOptim.Updater.exe dist/native-preview -Force
    & "$PSScriptRoot/bundle-engines.ps1"
    Copy-Item dist/native-build/dependency-licenses/* dist/native-preview/tools/licenses -Force
    Copy-Item native/README.md,LICENSE,src/ImageOptim.Win/update-config.json dist/native-preview -Force
    python native/tests/package.py dist/native-preview dist/ImageOptimWin-native-win-x64.zip ((Get-Content native/VERSION -Raw).Trim())
    if ($LASTEXITCODE) { throw 'Native ZIP packaging failed' }
    Write-Host 'dist/ImageOptimWin-native-win-x64.zip'
} finally { Pop-Location }
