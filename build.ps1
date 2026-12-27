param(
    [switch]$UIAccess,
    [switch]$NoUIAccess,
    [switch]$Clean,
    [string]$BuildDir = "build"
)

$ErrorActionPreference = "Stop"

$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
if (-not (Test-Path $vswhere)) {
    throw "vswhere.exe not found at $vswhere"
}

$vsPath = & $vswhere -all -products * -latest -property installationPath
if (-not $vsPath) {
    throw "No Visual Studio installation found."
}

$vcvars = Join-Path $vsPath "VC\Auxiliary\Build\vcvars64.bat"
if (-not (Test-Path $vcvars)) {
    throw "vcvars64.bat not found at $vcvars"
}

if ($Clean -and (Test-Path $BuildDir)) {
    Remove-Item -Recurse -Force $BuildDir
}

$extra = ""
if ($NoUIAccess) {
    $extra = "-DWACOVE_UIACCESS=OFF"
} else {
    $extra = "-DWACOVE_UIACCESS=ON"
}

$needConfigure = $Clean -or -not (Test-Path (Join-Path $BuildDir "build.ninja"))
if ($needConfigure) {
    $cmd = "chcp 65001 >nul && call `"$vcvars`" >nul && cmake -S . -B `"$BuildDir`" -G Ninja -DCMAKE_BUILD_TYPE=Release $extra && cmake --build `"$BuildDir`""
} else {
    $cmd = "chcp 65001 >nul && call `"$vcvars`" >nul && cmake --build `"$BuildDir`""
}
Write-Host "Building Wacove ($extra, dir=$BuildDir, incremental=$(-not $needConfigure))..."
cmd.exe /c $cmd 2>&1 | Where-Object { $_ -notmatch '^\s*(注意:\s*包含文件:|Note:\s*including file:)' }
if ($LASTEXITCODE -ne 0) {
    throw "Build failed with exit code $LASTEXITCODE"
}

Write-Host "Build succeeded: $BuildDir\Wacove.exe"
