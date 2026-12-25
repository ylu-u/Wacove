<#
.SYNOPSIS
    One-click release builder: builds Wacove (Band 2 / uiAccess=true) & WacoveDropHelper (Medium IL),
    signs with SHA256 + RFC3161 timestamp, exports public .cer, compiles standalone Inno Setup installer,
    and signs the final setup executable.

.DESCRIPTION
    Output: dist\Wacove-Setup-<version>.exe
    Can be run from either a standard user PowerShell or an Administrator PowerShell (auto-elevates only
    for certificate store / signing steps when needed).
#>

param(
    [switch]$SkipClean,
    [switch]$ElevatedSignOnly,
    [string]$TargetExe = "",
    [string]$ExportCerPath = "",
    [string]$LogFile = ""
)

$ErrorActionPreference = "Stop"

function Test-IsAdministrator {
    $principal = New-Object Security.Principal.WindowsPrincipal([Security.Principal.WindowsIdentity]::GetCurrent())
    return $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
}

function Write-StepLog {
    param([string]$Message)
    if ($LogFile) {
        [System.IO.File]::AppendAllText($LogFile, ($Message + [Environment]::NewLine), [System.Text.Encoding]::UTF8)
    } else {
        Write-Host $Message
    }
}

function Find-SignTool {
    $kitsBin = "${env:ProgramFiles(x86)}\Windows Kits\10\bin"
    $signtool = Get-ChildItem -Path $kitsBin -Recurse -Filter "signtool.exe" -ErrorAction SilentlyContinue |
        Where-Object { $_.FullName -match '\\x64\\signtool\.exe$' } |
        Sort-Object FullName -Descending |
        Select-Object -First 1
    if (-not $signtool) {
        throw "signtool.exe (x64) not found under $kitsBin"
    }
    return $signtool.FullName
}

function Find-ISCC {
    $candidates = @(
        "${env:ProgramFiles}\Inno Setup 7\ISCC.exe",
        "${env:ProgramFiles(x86)}\Inno Setup 7\ISCC.exe",
        "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe",
        "${env:ProgramFiles}\Inno Setup 6\ISCC.exe",
        "${env:LOCALAPPDATA}\Programs\Inno Setup 7\ISCC.exe",
        "${env:LOCALAPPDATA}\Programs\Inno Setup 6\ISCC.exe"
    )
    foreach ($c in $candidates) {
        if (Test-Path $c) { return $c }
    }
    $cmd = Get-Command ISCC.exe -ErrorAction SilentlyContinue
    if ($cmd) { return $cmd.Source }

    $regRoots = @(
        "HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\*",
        "HKLM:\SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall\*",
        "HKCU:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\*"
    )
    $item = Get-ItemProperty $regRoots -ErrorAction SilentlyContinue |
        Where-Object { $_.DisplayName -match 'Inno Setup' -and $_.InstallLocation } |
        Sort-Object DisplayVersion -Descending |
        Select-Object -First 1
    if ($item) {
        $p = Join-Path $item.InstallLocation "ISCC.exe"
        if (Test-Path $p) { return $p }
    }
    throw "Inno Setup compiler (ISCC.exe) not found. Please install Inno Setup 6 or 7."
}

function Invoke-ElevatedSign {
    param(
        [string]$ExePath,
        [string]$CerOutPath
    )

    if (-not (Test-IsAdministrator)) {
        throw "Signing with LocalMachine code-signing certificate requires Administrator privileges."
    }
    if (-not (Test-Path $ExePath)) {
        throw "File to sign not found: $ExePath"
    }

    $cert = Get-ChildItem Cert:\LocalMachine\My |
        Where-Object {
            $_.Subject -eq "CN=Wacove Local" -and
            $_.HasPrivateKey -and
            $_.NotAfter -gt (Get-Date).AddDays(7)
        } |
        Sort-Object NotAfter -Descending |
        Select-Object -First 1

    if (-not $cert) {
        $cert = New-SelfSignedCertificate `
            -Type CodeSigningCert `
            -Subject "CN=Wacove Local" `
            -KeyUsage DigitalSignature `
            -KeyAlgorithm RSA `
            -KeyLength 2048 `
            -HashAlgorithm SHA256 `
            -CertStoreLocation "Cert:\LocalMachine\My" `
            -NotAfter (Get-Date).AddYears(10)
        Write-StepLog "  - Created new code-signing cert Thumbprint=$($cert.Thumbprint)"
    } else {
        Write-StepLog "  - Using code-signing cert Thumbprint=$($cert.Thumbprint) (expires $($cert.NotAfter.ToString('yyyy-MM-dd')))"
    }

    if ($CerOutPath) {
        $cerDir = Split-Path -Parent $CerOutPath
        if ($cerDir) { New-Item -ItemType Directory -Path $cerDir -Force | Out-Null }
        # Export PUBLIC certificate ONLY (DER X.509 .cer; never contains private key)
        Export-Certificate -Cert $cert -FilePath $CerOutPath -Type CERT -Force | Out-Null
        Write-StepLog "  - Exported public certificate to $CerOutPath"
    }

    # Ensure build machine trusts the local code-signing certificate so Authenticode verification returns Valid
    $inRoot = Test-Path ("Cert:\LocalMachine\Root\" + $cert.Thumbprint)
    $inPub = Test-Path ("Cert:\LocalMachine\TrustedPublisher\" + $cert.Thumbprint)
    if (-not $inRoot -or -not $inPub) {
        $cerTrust = if ($CerOutPath -and (Test-Path $CerOutPath)) { $CerOutPath } else { Join-Path $env:TEMP ("WacoveLocal_" + [Guid]::NewGuid().ToString("N") + ".cer") }
        $cleanupTemp = -not ($CerOutPath -and (Test-Path $CerOutPath))
        if ($cleanupTemp) { Export-Certificate -Cert $cert -FilePath $cerTrust -Type CERT -Force | Out-Null }
        try {
            if (-not $inRoot) {
                Import-Certificate -FilePath $cerTrust -CertStoreLocation "Cert:\LocalMachine\Root" | Out-Null
                Write-StepLog "  - Imported certificate into LocalMachine\Root"
            }
            if (-not $inPub) {
                Import-Certificate -FilePath $cerTrust -CertStoreLocation "Cert:\LocalMachine\TrustedPublisher" | Out-Null
                Write-StepLog "  - Imported certificate into LocalMachine\TrustedPublisher"
            }
        } finally {
            if ($cleanupTemp) { Remove-Item $cerTrust -Force -ErrorAction SilentlyContinue }
        }
    }

    $signtool = Find-SignTool
    Write-StepLog "  - Signing $ExePath (SHA256 + RFC3161 timestamp)..."
    $signOut = & $signtool sign /fd SHA256 /sm /sha1 $cert.Thumbprint /tr "http://timestamp.digicert.com" /td SHA256 $ExePath 2>&1
    if ($LASTEXITCODE -ne 0) {
        Write-StepLog "  - Timestamp server unreachable; signing offline (SHA256)..."
        $signOut = & $signtool sign /fd SHA256 /sm /sha1 $cert.Thumbprint $ExePath 2>&1
    }
    if ($LASTEXITCODE -ne 0) {
        throw ("signtool failed (exit=$LASTEXITCODE): " + ($signOut -join " "))
    }

    $sig = Get-AuthenticodeSignature -FilePath $ExePath
    Write-StepLog "  - Signature status: $($sig.Status) (TimeStamper: $(if ($sig.TimeStamperCertificate) { $sig.TimeStamperCertificate.Subject } else { 'none' }))"
    if ($sig.Status -ne "Valid") {
        throw "Authenticode signature verification failed on $($ExePath): $($sig.Status) - $($sig.StatusMessage)"
    }
}

function Invoke-SignHelper {
    param(
        [string]$ExePath,
        [string]$CerOutPath = ""
    )

    if (Test-IsAdministrator) {
        Invoke-ElevatedSign -ExePath $ExePath -CerOutPath $CerOutPath
        return
    }

    $tempLog = Join-Path $env:TEMP ("wacove_sign_" + [Guid]::NewGuid().ToString("N") + ".log")
    $argStr = "-NoProfile -ExecutionPolicy Bypass -File `"$PSCommandPath`" -ElevatedSignOnly -TargetExe `"$ExePath`" -LogFile `"$tempLog`""
    if ($CerOutPath) {
        $argStr += " -ExportCerPath `"$CerOutPath`""
    }
    try {
        $proc = Start-Process -FilePath "powershell.exe" -Verb RunAs -WindowStyle Hidden -Wait -PassThru -ArgumentList $argStr
        if (Test-Path $tempLog) {
            Get-Content -Path $tempLog -Encoding UTF8 | ForEach-Object { Write-Host $_ }
        }
        if ($proc.ExitCode -ne 0) {
            throw "Elevated sign step failed with exit code $($proc.ExitCode)."
        }
    } finally {
        Remove-Item $tempLog -Force -ErrorAction SilentlyContinue
    }
}

if ($ElevatedSignOnly) {
    try {
        Invoke-ElevatedSign -ExePath $TargetExe -CerOutPath $ExportCerPath
        exit 0
    } catch {
        Write-StepLog ("ERROR: " + $_.Exception.Message)
        exit 1
    }
}

$repoRoot = Split-Path -Parent $PSScriptRoot
$cmakeFile = Join-Path $repoRoot "CMakeLists.txt"
$cmakeText = Get-Content -Path $cmakeFile -Raw -Encoding UTF8
$version = "1.2.0"
if ($cmakeText -match 'project\(\s*Wacove\s+VERSION\s+([0-9]+\.[0-9]+\.[0-9]+)') {
    $version = $Matches[1]
}

$iscc = Find-ISCC
$stageDir = Join-Path $repoRoot "build-installer-stage"
$distDir = Join-Path $repoRoot "dist"
$issPath = Join-Path $repoRoot "installer\Wacove.iss"

Push-Location $repoRoot
try {
    Write-Host "=== Building Wacove v$version Standalone Installer (Band 2 / UIAccess) ==="
    Write-Host "  Inno Setup: $iscc"

    Write-Host ""
    Write-Host "[1/4] Building Release UIAccess binary in build-uiaccess\..."
    $buildArgs = @("-NoProfile", "-ExecutionPolicy", "Bypass", "-File", (Join-Path $repoRoot "build.ps1"), "-UIAccess", "-BuildDir", "build-uiaccess")
    if (-not $SkipClean) { $buildArgs += "-Clean" }
    & powershell.exe @buildArgs
    if ($LASTEXITCODE -ne 0) {
        throw "UIAccess build failed with exit code $LASTEXITCODE."
    }

    $builtExe = Join-Path $repoRoot "build-uiaccess\Wacove.exe"
    if (-not (Test-Path $builtExe)) {
        throw "Built binary not found: $builtExe"
    }

    Write-Host ""
    Write-Host "[2/4] Staging and signing Wacove.exe + exporting public certificate..."
    if (Test-Path $stageDir) { Remove-Item -Path $stageDir -Recurse -Force }
    New-Item -ItemType Directory -Path $stageDir -Force | Out-Null
    New-Item -ItemType Directory -Path $distDir -Force | Out-Null

    $stagedExe = Join-Path $stageDir "Wacove.exe"
    $stagedHelper = Join-Path $stageDir "WacoveDropHelper.exe"
    $stagedCer = Join-Path $stageDir "WacoveLocal.cer"
    $builtHelper = Join-Path $repoRoot "build-uiaccess\WacoveDropHelper.exe"
    Copy-Item -Path $builtExe -Destination $stagedExe -Force
    Invoke-SignHelper -ExePath $stagedExe -CerOutPath $stagedCer
    if (Test-Path $builtHelper) {
        Copy-Item -Path $builtHelper -Destination $stagedHelper -Force
        Invoke-SignHelper -ExePath $stagedHelper
    }

    Write-Host ""
    Write-Host "[3/4] Compiling Inno Setup installer..."
    Get-ChildItem -Path $distDir -Filter "Wacove-Setup-*.exe" -ErrorAction SilentlyContinue | Remove-Item -Force
    & $iscc "/DMyAppVersion=$version" "/DStageDir=$stageDir" "/DOutDir=$distDir" $issPath
    if ($LASTEXITCODE -ne 0) {
        throw "ISCC failed with exit code $LASTEXITCODE."
    }

    $setupExe = Join-Path $distDir "Wacove-Setup-$version.exe"
    if (-not (Test-Path $setupExe)) {
        throw "Expected installer not found: $setupExe"
    }

    Write-Host ""
    Write-Host "[4/4] Signing installer $setupExe ..."
    Invoke-SignHelper -ExePath $setupExe

    $sizeKB = [Math]::Round((Get-Item $setupExe).Length / 1KB, 1)
    $appSizeKB = [Math]::Round((Get-Item $stagedExe).Length / 1KB, 1)

    Write-Host ""
    Write-Host "================================================================="
    Write-Host "SUCCESS! Standalone Band 2 Installer Ready:"
    Write-Host "  Installer : $setupExe ($sizeKB KB)"
    Write-Host "  App Binary: Wacove.exe ($appSizeKB KB, static /MT, zero DLL deps)"
    Write-Host "  Install To: C:\Program Files\Wacove\Wacove.exe (Kernel Band 2)"
    Write-Host "================================================================="
} finally {
    if (Test-Path $stageDir) {
        Remove-Item -Path $stageDir -Recurse -Force -ErrorAction SilentlyContinue
    }
    Pop-Location
}
