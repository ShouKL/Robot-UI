param(
    [Parameter(Mandatory = $true)]
    [string]$MavlinkRepo,

    [string]$Dialect = "common",
    [string]$OutputDir = "",
    [string]$Python = "python"
)

$ErrorActionPreference = "Stop"

$repo = (Resolve-Path $MavlinkRepo).Path
$mavgen = Join-Path $repo "pymavlink\tools\mavgen.py"
if (-not (Test-Path $mavgen))
{
    throw "pymavlink not found at $mavgen. Initialize the MAVLink pymavlink submodule first (git submodule update --init --recursive)."
}

$xml = Join-Path $repo "message_definitions\v1.0\$Dialect.xml"
if (-not (Test-Path $xml))
{
    throw "Dialect XML not found: $xml"
}

if ([string]::IsNullOrWhiteSpace($OutputDir))
{
    $OutputDir = Join-Path $PSScriptRoot "..\deps\mavlink_c"
}
$OutputDir = [System.IO.Path]::GetFullPath($OutputDir)
New-Item -ItemType Directory -Force -Path $OutputDir | Out-Null

$oldPythonPath = $env:PYTHONPATH
try
{
    # mavlink/mavlink contains the pymavlink package at its root.
    $env:PYTHONPATH = $repo
    Write-Host "Generating MAVLink C headers..."
    Write-Host "  dialect: $xml"
    Write-Host "  output:  $OutputDir"
    & $Python -m pymavlink.tools.mavgen `
        --lang=C `
        --wire-protocol=2.0 `
        --output $OutputDir `
        $xml
    if ($LASTEXITCODE -ne 0)
    {
        throw "mavgen failed with exit code $LASTEXITCODE"
    }
}
finally
{
    $env:PYTHONPATH = $oldPythonPath
}

Write-Host "Done. Headers for '$Dialect' are under $OutputDir\$Dialect."
