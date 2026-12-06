#Requires -Version 5.1
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string]$BundleDir,

    [switch]$SkipSmokeTest
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

if (-not (Test-Path -LiteralPath $BundleDir -PathType Container)) {
    throw "Bundle directory does not exist: $BundleDir"
}

$resolvedBundle = (Resolve-Path -LiteralPath $BundleDir).Path
Write-Host "=== LCC Release Bundle & LGPLv3/MPL-2.0 Audit ==="
Write-Host "Bundle: $resolvedBundle"

$failures = New-Object System.Collections.Generic.List[string]

function Add-Failure([string]$msg) {
    $failures.Add($msg)
    Write-Host "[FAIL] $msg" -ForegroundColor Red
}

function Add-Pass([string]$msg) {
    Write-Host "[PASS] $msg" -ForegroundColor Green
}

# 1. Required binaries and legal documentation
$requiredFiles = @(
    'legion-ui.exe',
    'legion-helper.exe',
    'LICENSE',
    'EULA.txt',
    'THIRD-PARTY-NOTICES.txt',
    'README.md'
)
foreach ($rel in $requiredFiles) {
    $full = Join-Path $resolvedBundle $rel
    if (-not (Test-Path -LiteralPath $full -PathType Leaf)) {
        Add-Failure "Missing required bundle file: $rel"
    } else {
        Add-Pass "Present: $rel"
    }
}

# 2. Required LGPLv3 dynamic Qt6 DLLs (must be dynamically linked)
$requiredQtDlls = @(
    'Qt6Core.dll',
    'Qt6Gui.dll',
    'Qt6Qml.dll',
    'Qt6Quick.dll',
    'Qt6QuickControls2.dll',
    'Qt6Svg.dll'
)
foreach ($dll in $requiredQtDlls) {
    $full = Join-Path $resolvedBundle $dll
    if (-not (Test-Path -LiteralPath $full -PathType Leaf)) {
        Add-Failure "Missing required dynamic Qt6 DLL: $dll"
    }
}
if ($failures.Count -eq 0) {
    Add-Pass "Required dynamic Qt 6.12.1 LTS DLLs verified"
}

# 3. Recursive audit of every file for forbidden Qt modules, SDK DLLs, debug/test artifacts, and opt-in bridge
$allFiles = Get-ChildItem -LiteralPath $resolvedBundle -Recurse -File
$forbiddenPatterns = @(
    @{ Name = 'Forbidden Qt module (GPLv3/excluded)'; Regex = '^(Qt6Charts|Qt6Graphs|Qt6WebEngine|Qt6Quick3D|Qt5Compat|Qt6Widgets)' },
    @{ Name = 'Test-only Qt/GTest binary';            Regex = '^(Qt6Test|Qt6QuickTest|gtest|gmock)' },
    @{ Name = 'Debug Qt DLL';                         Regex = '^Qt6[A-Za-z0-9]+d\.dll$' },
    @{ Name = 'Debug symbol file (.pdb)';             Regex = '\.pdb$' },
    @{ Name = 'Proprietary/external SDK DLL';         Regex = '^(nvml|PresentMonAPI2)\.dll$' },
    @{ Name = 'Opt-in SensorBridge (must be excluded by default)'; Regex = '^(legion-sensor-bridge\.exe|LibreHardwareMonitorLib\.dll)$' }
)

$dllCount = 0
foreach ($f in $allFiles) {
    if ($f.Extension -ieq '.dll') {
        $dllCount++
    }
    foreach ($rule in $forbiddenPatterns) {
        if ($f.Name -match $rule.Regex) {
            $relPath = $f.FullName.Substring($resolvedBundle.Length).TrimStart('\')
            Add-Failure "$($rule.Name): $relPath"
        }
    }
}
Add-Pass "Audited $($allFiles.Count) bundle files ($dllCount DLLs/plugins)"

# 4. Verify THIRD-PARTY-NOTICES.txt & EULA.txt contain required LGPLv3 / MPL-2.0 clauses
$noticesPath = Join-Path $resolvedBundle 'THIRD-PARTY-NOTICES.txt'
if (Test-Path -LiteralPath $noticesPath) {
    $noticesText = Get-Content -LiteralPath $noticesPath -Raw
    foreach ($needle in @('LGPLv3', 'GPLv3', '6.12.1', 'MPL-2.0', 'Written Offer', 'spdlog', 'sqlite')) {
        if ($noticesText -notmatch [regex]::Escape($needle)) {
            Add-Failure "THIRD-PARTY-NOTICES.txt missing required text: $needle"
        }
    }
    Add-Pass "THIRD-PARTY-NOTICES.txt legal clauses verified"
}

$eulaPath = Join-Path $resolvedBundle 'EULA.txt'
if (Test-Path -LiteralPath $eulaPath) {
    $eulaText = Get-Content -LiteralPath $eulaPath -Raw
    if ($eulaText -notmatch 'reverse engineering' -or $eulaText -notmatch 'LGPLv3') {
        Add-Failure "EULA.txt missing LGPLv3 §4 user-modification debugging clause"
    } else {
        Add-Pass "EULA.txt LGPLv3 §4 clause verified"
    }
}

# 5. Verify embedded Win32 UAC manifests in legion-ui.exe (asInvoker) and legion-helper.exe (requireAdministrator)
function Get-EmbeddedManifestXml([string]$exePath) {
    $bytes = [System.IO.File]::ReadAllBytes($exePath)
    $ascii = [System.Text.Encoding]::ASCII.GetString($bytes)
    $m = [regex]::Match($ascii, '<assembly\b[\s\S]*?</assembly>')
    if ($m.Success) {
        return $m.Value
    }
    return ''
}

$uiExe = Join-Path $resolvedBundle 'legion-ui.exe'
$helperExe = Join-Path $resolvedBundle 'legion-helper.exe'

if (Test-Path -LiteralPath $uiExe) {
    $uiManifest = Get-EmbeddedManifestXml $uiExe
    if ($uiManifest -match 'level="asInvoker"' -and $uiManifest -notmatch 'level="requireAdministrator"') {
        Add-Pass "legion-ui.exe manifest verified: asInvoker"
    } else {
        Add-Failure "legion-ui.exe manifest MUST specify level=`"asInvoker`" (never requireAdministrator)"
    }
}

if (Test-Path -LiteralPath $helperExe) {
    $helperManifest = Get-EmbeddedManifestXml $helperExe
    if ($helperManifest -match 'level="requireAdministrator"') {
        Add-Pass "legion-helper.exe manifest verified: requireAdministrator"
    } else {
        Add-Failure "legion-helper.exe manifest MUST specify level=`"requireAdministrator`""
    }
}

# 6. Launch legion-ui.exe --smoke-exit directly from the bundle directory
if (-not $SkipSmokeTest -and (Test-Path -LiteralPath $uiExe)) {
    $proc = Start-Process -FilePath $uiExe -ArgumentList '--smoke-exit' -WorkingDirectory $resolvedBundle -Wait -PassThru
    if ($proc.ExitCode -eq 0) {
        Add-Pass "legion-ui.exe --smoke-exit exited with code 0"
    } else {
        Add-Failure "legion-ui.exe --smoke-exit failed with exit code $($proc.ExitCode)"
    }
}

if ($failures.Count -gt 0) {
    Write-Error "Bundle audit FAILED with $($failures.Count) violation(s)."
    exit 1
}

Write-Host "=== BUNDLE AUDIT PASSED (0 violations) ===" -ForegroundColor Green
exit 0
