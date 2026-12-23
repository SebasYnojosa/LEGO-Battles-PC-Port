param(
    [Parameter(Mandatory=$true)][string]$OutFile,
    [Parameter(Mandatory=$true)][string[]]$Queries,
    [string]$GhidraDir = "C:\ghidra_12.2_PUBLIC",
    [string]$ProjectDir = "ghidra_proj",
    [string]$ProjectName = "lego_battles"
)

$ErrorActionPreference = "Stop"

$env:Path = [Environment]::GetEnvironmentVariable("Path", "Machine") + ";" + [Environment]::GetEnvironmentVariable("Path", "User")
$jdk25 = Get-ChildItem "C:\Program Files\Eclipse Adoptium\jdk-25*" -Directory -ErrorAction SilentlyContinue | Sort-Object Name -Descending | Select-Object -First 1
if ($jdk25) {
    $env:JAVA_HOME = $jdk25.FullName
    $env:Path = (Join-Path $jdk25.FullName "bin") + ";" + $env:Path
}

$headless = Join-Path $GhidraDir "support\analyzeHeadless.bat"
$fullProjDir = (Resolve-Path $ProjectDir).Path
$fullOut = Join-Path (Get-Location).Path $OutFile
$scriptDir = (Resolve-Path "tools\ghidra_scripts").Path

$scriptArgs = @($fullOut) + $Queries
& $headless $fullProjDir $ProjectName `
    -process arm9_decomp.bin `
    -noanalysis `
    -readOnly `
    -scriptPath $scriptDir `
    -postScript DecompileRefs.java @scriptArgs

if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
