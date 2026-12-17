param(
    [double]$LeftMm = 40, [double]$TopMm = 110,
    [double]$WidthMm = 80, [double]$HeightMm = 60,
    [ValidateSet(150,200,300,400,600,1200)][int]$Dpi = 300,
    [ValidateSet('Gray','Color')][string]$Mode = 'Gray'
)
$ErrorActionPreference = 'Stop'
$source = Join-Path $env:WINDIR 'twain_64/FSU101Native/FSU101Native.ds'
$worker = Join-Path $PSScriptRoot 'fsu101-button-compare.exe'
if (!(Test-Path -LiteralPath $source -PathType Leaf)) { throw 'Install the x64 FSU101 Native TWAIN MSI first.' }
if (!(Test-Path -LiteralPath $worker -PathType Leaf)) { throw 'Extract the entire FSU101-Windows-scan-test ZIP first.' }
if ($LeftMm -lt 0 -or $TopMm -lt 0 -or $WidthMm -lt 1 -or $HeightMm -lt 1 -or
    $LeftMm + $WidthMm -gt 216.4 -or $TopMm + $HeightMm -gt 355.6) { throw 'The crop must fit on the scanner glass.' }
$invariant = [Globalization.CultureInfo]::InvariantCulture
$frame = @($LeftMm,$TopMm,$WidthMm,$HeightMm | ForEach-Object { $_.ToString('0.0',$invariant) })
$directory = Join-Path $PSScriptRoot ('FSU101-auto-buttons-' + (Get-Date -Format 'yyyyMMdd-HHmmss-fff'))
New-Item -ItemType Directory -Path $directory | Out-Null
try {
    & $worker $source $directory @frame $Dpi $Mode
    if ($LASTEXITCODE -ne 0) { throw "TWAIN button test exited with code $LASTEXITCODE." }
} finally {
    foreach ($name in @('FSU101-last-twain.log','FSU101-last-scan.log')) {
        $path = Join-Path $env:LOCALAPPDATA $name
        if (Test-Path -LiteralPath $path) { Copy-Item -LiteralPath $path -Destination $directory }
    }
    if (Get-ChildItem -LiteralPath $directory -File) {
        Compress-Archive -LiteralPath $directory -DestinationPath "$directory.zip"
        Write-Host "Results: $directory.zip"
    }
}
