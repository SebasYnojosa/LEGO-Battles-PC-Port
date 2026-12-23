param(
    [string]$GhidraDir = "C:\ghidra_12.2_PUBLIC",
    [string]$ProjectDir = "ghidra_proj",
    [string]$ProjectName = "lego_battles",
    [string]$RttiTsv = "extracted\rtti_vtables.tsv"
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
$fullProjDir = (Resolve-Path $ProjectDir).Path
$fullTsv = (Resolve-Path $RttiTsv).Path
$scriptDir = (Resolve-Path "tools\ghidra_scripts").Path

Write-Host "Applying RTTI classes & vtables from $fullTsv into Ghidra project $ProjectName..."
& $headless $fullProjDir $ProjectName `
    -process arm9_decomp.bin `
    -noanalysis `
    -scriptPath $scriptDir `
    -postScript ApplyRttiVtables.java $fullTsv

if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
Write-Host "Done! You can now open $fullProjDir\$ProjectName.gpr in Ghidra."
