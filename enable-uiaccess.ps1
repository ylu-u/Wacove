<#
.SYNOPSIS
    One-click build, sign, install to C:\Program Files\YLand\YLand.exe (Kernel Band 2 / uiAccess=true), and launch.

.DESCRIPTION
    Can be run from either a standard user PowerShell or an Administrator PowerShell:
      1. Builds YLand with -DYLAND_UIACCESS=ON into an isolated build-uiaccess\ directory.
      2. Auto-elevates (if needed) ONLY for stopping any running Band 2 instance, ensuring the
         local code-signing certificate is trusted in LocalMachine\Root & TrustedPublisher,
         signing YLand.exe with signtool.exe, and copying it to C:\Program Files\YLand\YLand.exe.
      3. Launches C:\Program Files\YLand\YLand.exe under the normal desktop user token so
         Windows AppInfo grants Medium+TokenUIAccess (Kernel Band 2 / ZBID_UIACCESS).
#>

param(
    [switch]$NoLaunch,
    [switch]$ElevatedInstallOnly,
    [string]$SourceExe = "",
    [string]$LogFile = ""
)

$ErrorActionPreference = "Stop"

function Test-IsAdministrator {
    $principal = New-Object Security.Principal.WindowsPrincipal([Security.Principal.WindowsIdentity]::GetCurrent())
    return $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
}

function Write-DeployLog {
    param([string]$Message)
    if ($LogFile) {
        [System.IO.File]::AppendAllText($LogFile, ($Message + [Environment]::NewLine), [System.Text.Encoding]::UTF8)
    } else {
        Write-Host $Message
    }
}

function Invoke-ElevatedDeploy {
    param([string]$ExeToSign)

    if (-not (Test-IsAdministrator)) {
        throw "Elevated deploy step requires Administrator privileges."
    }
    if (-not (Test-Path $ExeToSign)) {
        throw "Built executable not found at $ExeToSign"
    }

    Write-DeployLog "  - Stopping any running Wacove/YLand instance..."
    Stop-Process -Name Wacove -Force -ErrorAction SilentlyContinue
    Stop-Process -Name YLand -Force -ErrorAction SilentlyContinue
    Start-Sleep -Milliseconds 350

    Write-DeployLog "  - Locating or creating code-signing certificate 'CN=Wacove Local'..."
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
        Write-DeployLog "  - Created new self-signed cert Thumbprint=$($cert.Thumbprint)"
    } else {
        Write-DeployLog "  - Reusing existing cert Thumbprint=$($cert.Thumbprint)"
    }

    $inRoot = Test-Path ("Cert:\LocalMachine\Root\" + $cert.Thumbprint)
    $inPub = Test-Path ("Cert:\LocalMachine\TrustedPublisher\" + $cert.Thumbprint)
    if (-not $inRoot -or -not $inPub) {
        $cerTemp = Join-Path $env:TEMP ("YLandLocal_" + [Guid]::NewGuid().ToString("N") + ".cer")
        Export-Certificate -Cert $cert -FilePath $cerTemp -Force | Out-Null
        try {
            if (-not $inRoot) {
                Import-Certificate -FilePath $cerTemp -CertStoreLocation "Cert:\LocalMachine\Root" | Out-Null
                Write-DeployLog "  - Imported certificate into LocalMachine\Root"
            }
            if (-not $inPub) {
                Import-Certificate -FilePath $cerTemp -CertStoreLocation "Cert:\LocalMachine\TrustedPublisher" | Out-Null
                Write-DeployLog "  - Imported certificate into LocalMachine\TrustedPublisher"
            }
        } finally {
            Remove-Item $cerTemp -Force -ErrorAction SilentlyContinue
        }
    } else {
        Write-DeployLog "  - Certificate already trusted in Root and TrustedPublisher"
    }

    $kitsBin = "${env:ProgramFiles(x86)}\Windows Kits\10\bin"
    $signtool = Get-ChildItem -Path $kitsBin -Recurse -Filter "signtool.exe" -ErrorAction SilentlyContinue |
        Where-Object { $_.FullName -match '\\x64\\signtool\.exe$' } |
        Sort-Object FullName -Descending |
        Select-Object -First 1

    if (-not $signtool) {
        throw "signtool.exe (x64) not found under $kitsBin"
    }

    Write-DeployLog "  - Signing $ExeToSign (SHA256 + RFC3161 timestamp)..."
    $signOut = & $signtool.FullName sign /fd SHA256 /sm /sha1 $cert.Thumbprint /tr "http://timestamp.digicert.com" /td SHA256 $ExeToSign 2>&1
    if ($LASTEXITCODE -ne 0) {
        Write-DeployLog "  - Timestamp server unreachable; signing offline (SHA256)..."
        $signOut = & $signtool.FullName sign /fd SHA256 /sm /sha1 $cert.Thumbprint $ExeToSign 2>&1
    }
    if ($LASTEXITCODE -ne 0) {
        throw ("signtool failed (exit=$LASTEXITCODE): " + ($signOut -join " "))
    }

    $sigSrc = Get-AuthenticodeSignature -FilePath $ExeToSign
    if ($sigSrc.Status -ne "Valid") {
        throw "Signature verification failed on source binary: $($sigSrc.Status) - $($sigSrc.StatusMessage)"
    }

    $installDir = Join-Path $env:ProgramFiles "Wacove"
    New-Item -ItemType Directory -Path $installDir -Force | Out-Null
    $destExe = Join-Path $installDir "Wacove.exe"
    Write-DeployLog "  - Installing signed binary to $destExe ..."
    Copy-Item -Path $ExeToSign -Destination $destExe -Force

    $sigDest = Get-AuthenticodeSignature -FilePath $destExe
    if ($sigDest.Status -ne "Valid") {
        throw "Signature verification failed on installed binary: $($sigDest.Status) - $($sigDest.StatusMessage)"
    }
    Write-DeployLog "  - Authenticode signature verified: $($sigDest.Status)"
}

if ($ElevatedInstallOnly) {
    try {
        Invoke-ElevatedDeploy -ExeToSign $SourceExe
        exit 0
    } catch {
        Write-DeployLog ("ERROR: " + $_.Exception.Message)
        exit 1
    }
}

$repoRoot = Split-Path -Parent $PSScriptRoot
$destExe = Join-Path (Join-Path $env:ProgramFiles "Wacove") "Wacove.exe"
$isAdmin = Test-IsAdministrator

Push-Location $repoRoot
try {
    Write-Host "[1/3] Building Wacove v1.1.2 with -Clean -UIAccess in build-uiaccess\..."
    & powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $repoRoot "build.ps1") -Clean -UIAccess -BuildDir "build-uiaccess"
    if ($LASTEXITCODE -ne 0) {
        throw "UIAccess build failed with exit code $LASTEXITCODE."
    }

    $exePath = Join-Path $repoRoot "build-uiaccess\Wacove.exe"
    if (-not (Test-Path $exePath)) {
        throw "Built executable not found at $exePath"
    }

    Write-Host "[2/3] Signing and installing to $destExe ..."
    if ($isAdmin) {
        Invoke-ElevatedDeploy -ExeToSign $exePath
    } else {
        $tempLog = Join-Path $env:TEMP ("yland_uiaccess_deploy_" + [Guid]::NewGuid().ToString("N") + ".log")
        $argStr = "-NoProfile -ExecutionPolicy Bypass -File `"$PSCommandPath`" -ElevatedInstallOnly -SourceExe `"$exePath`" -LogFile `"$tempLog`""
        try {
            $proc = Start-Process -FilePath "powershell.exe" -Verb RunAs -WindowStyle Hidden -Wait -PassThru -ArgumentList $argStr
            if (Test-Path $tempLog) {
                Get-Content -Path $tempLog -Encoding UTF8 | ForEach-Object { Write-Host $_ }
            }
            if ($proc.ExitCode -ne 0) {
                throw "Elevated deploy step failed with exit code $($proc.ExitCode)."
            }
        } finally {
            Remove-Item $tempLog -Force -ErrorAction SilentlyContinue
        }
    }

    # Sync HKCU auto-start entry to the installed Band 2 path if auto-start is currently enabled
    $runPath = "HKCU:\Software\Microsoft\Windows\CurrentVersion\Run"
    $existingRun = Get-ItemProperty -Path $runPath -Name "Wacove" -ErrorAction SilentlyContinue
    if ($existingRun -and $existingRun.Wacove) {
        $desiredVal = "`"$destExe`""
        if ($existingRun.Wacove -ne $desiredVal) {
            Set-ItemProperty -Path $runPath -Name "Wacove" -Value $desiredVal
            Write-Host "  - Updated HKCU auto-start path to $desiredVal"
        }
    }

    if (-not $NoLaunch) {
        Write-Host "[3/3] Launching Wacove v1.1.2 (Band 2 / UIAccess) from $destExe ..."
        # Always delegate via desktop Explorer so Wacove detaches cleanly and runs as Medium+UIAccess
        Start-Process -FilePath "explorer.exe" -ArgumentList "`"$destExe`""
        Start-Sleep -Milliseconds 800
    } else {
        Write-Host "[3/3] Launch skipped (-NoLaunch)."
    }

    Write-Host ""
    Write-Host "Done! Wacove v1.1.2 (Band 2 / UIAccess) installed at: $destExe"
} finally {
    Pop-Location
}
