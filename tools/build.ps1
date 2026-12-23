param(
    [switch]$ConfigureOnly,
    [switch]$BuildOnly,
    [string]$BuildType = "Release"
)

$ErrorActionPreference = "Stop"

# Refresh PATH from registry so newly installed tools (cmake, ninja, git) are available
$env:Path = [Environment]::GetEnvironmentVariable("Path", "Machine") + ";" + [Environment]::GetEnvironmentVariable("Path", "User")

$vcvars = "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
if (-not (Test-Path $vcvars)) {
    throw "vcvars64.bat not found at $vcvars"
}

if (-not $BuildOnly) {
    Write-Host "Configuring CMake ($BuildType)..."
    cmd /c "`"$vcvars`" >nul && cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=$BuildType -DCMAKE_MSVC_DEBUG_INFORMATION_FORMAT=Embedded"
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
}

if (-not $ConfigureOnly) {
    Write-Host "Building lego-battles-pc-windows..."
    cmd /c "`"$vcvars`" >nul && cmake --build build"
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
}
