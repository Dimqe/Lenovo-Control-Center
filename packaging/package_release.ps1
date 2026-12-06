#Requires -Version 5.1
[CmdletBinding()]
param(
    [string]$Version = '1.0.0',
    [string]$BuildDir = (Join-Path $env:LOCALAPPDATA 'LegionControlCenter\build\windows-msvc-release'),
    [string]$QtBinDir = 'C:\Qt\6.12.1\msvc2022_64\bin',
    [switch]$SkipBuild
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$verifyScript = Join-Path $PSScriptRoot 'scripts\verify_lgpl_bundle.ps1'

Write-Host "=== Legion Control Center Release Packager v$Version ==="
Write-Host "Repo root : $repoRoot"
Write-Host "Build dir : $BuildDir"

if (-not $SkipBuild) {
    $vcvars = (Get-ChildItem 'C:\Program Files\Microsoft Visual Studio\*\*\VC\Auxiliary\Build\vcvars64.bat' | Select-Object -First 1).FullName
    if (-not $vcvars) {
        throw 'Visual Studio vcvars64.bat not found.'
    }
    Write-Host "Building windows-msvc-release (legion-ui + legion-helper)..."
    cmd /c "`"$vcvars`" -vcvars_ver=14.44 && cmake --build --preset windows-msvc-release --target legion-ui legion-helper"
    if ($LASTEXITCODE -ne 0) {
        throw "Release build failed with exit code $LASTEXITCODE"
    }
}

$uiExeSrc = Join-Path $BuildDir 'src\app\legion-ui.exe'
$helperExeSrc = Join-Path $BuildDir 'src\helper\legion-helper.exe'
$windeployqt = Join-Path $QtBinDir 'windeployqt.exe'

foreach ($req in @($uiExeSrc, $helperExeSrc, $windeployqt)) {
    if (-not (Test-Path -LiteralPath $req -PathType Leaf)) {
        throw "Required build/tool binary missing: $req"
    }
}

$distRoot = Join-Path $BuildDir 'dist'
$bundleName = "LegionControlCenter-v$Version-win64"
$stageDir = Join-Path $distRoot $bundleName
$zipPath = Join-Path $distRoot "$bundleName.zip"
$shaPath = "$zipPath.sha256"

if (Test-Path -LiteralPath $stageDir) {
    Remove-Item -LiteralPath $stageDir -Recurse -Force
}
if (Test-Path -LiteralPath $zipPath) {
    Remove-Item -LiteralPath $zipPath -Force
}
New-Item -ItemType Directory -Path $stageDir -Force | Out-Null

# 1. Copy core release executables (never LegionSensorBridge by default)
Copy-Item -LiteralPath $uiExeSrc -Destination (Join-Path $stageDir 'legion-ui.exe')
Copy-Item -LiteralPath $helperExeSrc -Destination (Join-Path $stageDir 'legion-helper.exe')

# 2. Copy required vcpkg runtime DLLs (never gtest/gmock/pdb)
$vcpkgBinDir = Join-Path $BuildDir 'vcpkg_installed\x64-windows\bin'
foreach ($dll in @('spdlog.dll', 'fmt.dll', 'sqlite3.dll')) {
    $srcDll = Join-Path $vcpkgBinDir $dll
    if (-not (Test-Path -LiteralPath $srcDll -PathType Leaf)) {
        $srcDll = Join-Path $BuildDir "src\app\$dll"
    }
    if (-not (Test-Path -LiteralPath $srcDll -PathType Leaf)) {
        throw "Required runtime DLL not found: $dll"
    }
    Copy-Item -LiteralPath $srcDll -Destination (Join-Path $stageDir $dll)
}

# 3. Deploy Qt 6.12.1 LTS dynamic runtime DLLs and QML imports via windeployqt
Write-Host "Running windeployqt --release --qmldir..."
& $windeployqt `
    --release `
    --no-translations `
    --no-system-d3d-compiler `
    --no-opengl-sw `
    --qmldir (Join-Path $repoRoot 'src\ui\qml') `
    (Join-Path $stageDir 'legion-ui.exe')
if ($LASTEXITCODE -ne 0) {
    throw "windeployqt failed with exit code $LASTEXITCODE"
}

# Strip any non-runtime installer/debug leftovers (e.g. vc_redist, qmldbg plugins, *.pdb)
Get-ChildItem -LiteralPath $stageDir -Recurse -File | Where-Object {
    $_.Extension -ieq '.pdb' -or
    $_.Name -ieq 'vc_redist.x64.exe'
} | Remove-Item -Force

$qmlToolingDir = Join-Path $stageDir 'qmltooling'
if (Test-Path -LiteralPath $qmlToolingDir) {
    Remove-Item -LiteralPath $qmlToolingDir -Recurse -Force
}

# 4. Copy legal notices, EULA, LICENSE, and release README
Copy-Item -LiteralPath (Join-Path $repoRoot 'packaging\EULA.txt') -Destination (Join-Path $stageDir 'EULA.txt')
Copy-Item -LiteralPath (Join-Path $repoRoot 'packaging\EULA.txt') -Destination (Join-Path $stageDir 'LICENSE')
Copy-Item -LiteralPath (Join-Path $repoRoot 'packaging\THIRD-PARTY-NOTICES.txt') -Destination (Join-Path $stageDir 'THIRD-PARTY-NOTICES.txt')
Copy-Item -LiteralPath (Join-Path $repoRoot 'packaging\README-RELEASE.txt') -Destination (Join-Path $stageDir 'README.md')

# 5. Audit staged bundle BEFORE zipping
Write-Host "Auditing staged release bundle..."
& $verifyScript -BundleDir $stageDir
if ($LASTEXITCODE -ne 0) {
    throw "Staged bundle audit failed."
}

# 6. Create portable zip archive + SHA-256 checksum in build output directory (outside git tree)
Write-Host "Creating archive: $zipPath"
Compress-Archive -Path (Join-Path $stageDir '*') -DestinationPath $zipPath -CompressionLevel Optimal
$hash = (Get-FileHash -LiteralPath $zipPath -Algorithm SHA256).Hash.ToLowerInvariant()
Set-Content -LiteralPath $shaPath -Value "$hash  $bundleName.zip" -Encoding Ascii

# 7. Extract archive into a clean temp folder and run standalone verification + live smoke test
$extractVerifyDir = Join-Path $distRoot "_verify_extract_$bundleName"
if (Test-Path -LiteralPath $extractVerifyDir) {
    Remove-Item -LiteralPath $extractVerifyDir -Recurse -Force
}
Expand-Archive -LiteralPath $zipPath -DestinationPath $extractVerifyDir -Force
try {
    Write-Host "Auditing & smoke-testing extracted ZIP bundle..."
    & $verifyScript -BundleDir $extractVerifyDir
    if ($LASTEXITCODE -ne 0) {
        throw "Extracted ZIP bundle verification failed."
    }
} finally {
    Remove-Item -LiteralPath $extractVerifyDir -Recurse -Force -ErrorAction SilentlyContinue
}

$zipSizeMb = [Math]::Round((Get-Item -LiteralPath $zipPath).Length / 1MB, 2)
Write-Host "=== RELEASE PACKAGE READY ===" -ForegroundColor Green
Write-Host "Archive : $zipPath ($zipSizeMb MB)"
Write-Host "SHA-256 : $hash"
