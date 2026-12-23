param(
    [string]$GhidraDir = "C:\ghidra_12.2_PUBLIC",
    [string]$ProjectDir = "ghidra_proj",
    [string]$ProjectName = "lego_battles",
    [string]$Arm9Bin = "extracted\bin\arm9_decomp.bin"
)

$ErrorActionPreference = "Stop"

# Refresh PATH and prefer JDK 25+ if installed alongside older JDKs
$env:Path = [Environment]::GetEnvironmentVariable("Path", "Machine") + ";" + [Environment]::GetEnvironmentVariable("Path", "User")
$jdk25 = Get-ChildItem "C:\Program Files\Eclipse Adoptium\jdk-25*" -Directory -ErrorAction SilentlyContinue | Sort-Object Name -Descending | Select-Object -First 1
if ($jdk25) {
    $env:JAVA_HOME = $jdk25.FullName
    $env:Path = (Join-Path $jdk25.FullName "bin") + ";" + $env:Path
}

$headless = Join-Path $GhidraDir "support\analyzeHeadless.bat"
if (-not (Test-Path $headless)) {
    throw "Ghidra analyzeHeadless.bat not found at $headless"
}

$fullProjDir = Join-Path (Get-Location).Path $ProjectDir
$fullArm9 = (Resolve-Path $Arm9Bin).Path
$scriptDir = (Resolve-Path "tools\ghidra_scripts").Path

New-Item -ItemType Directory -Force -Path $fullProjDir | Out-Null

Write-Host "Importing $fullArm9 into Ghidra project $ProjectName (ARM:LE:32:v5t @ 0x02000000)..."
& $headless $fullProjDir $ProjectName `
    -import $fullArm9 `
    -overwrite `
    -loader BinaryLoader `
    -loader-baseAddr 0x02000000 `
    -loader-blockName ARM9_RAM `
    -processor ARM:LE:32:v5t `
    -scriptPath $scriptDir `
    -preScript InitNdsArm9.java

if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
Write-Host "Ghidra import & initial auto-analysis complete!"
