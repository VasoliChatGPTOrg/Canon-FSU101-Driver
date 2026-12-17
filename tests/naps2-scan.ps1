param([string]$Worker, [string]$Fixture)
$ErrorActionPreference = 'Stop'
$zip = Join-Path $env:RUNNER_TEMP naps2.zip
Invoke-WebRequest https://github.com/cyanfish/naps2/releases/download/v8.6.1/naps2-8.6.1-win-x64.zip -OutFile $zip
if ((Get-FileHash $zip).Hash -ne '62edd2b2a833dc097a0c8395de37757702ed19be2ade95921749a804a68927ae') { throw 'NAPS2 checksum mismatch' }
$dir = Join-Path $env:RUNNER_TEMP naps2
Expand-Archive $zip $dir
$naps = (Get-ChildItem $dir -Filter NAPS2.Console.exe -Recurse -File -ErrorAction Stop).FullName
$devices = & $naps --listdevices --driver twain
$devices | Write-Host
if ($LASTEXITCODE -or "$devices" -notmatch 'Canon FSU101 Native') { throw 'NAPS2 did not enumerate the installed source' }
$original = Join-Path $env:RUNNER_TEMP production-worker.exe
Copy-Item $Worker $original
try {
    Copy-Item $Fixture $Worker -Force
    & ./payload/dsm-i686.exe "$env:WINDIR/twain_32.dll" --legacy-page
    if ($LASTEXITCODE) {
        Get-Content "$env:LOCALAPPDATA/FSU101-last-twain.log" -ErrorAction SilentlyContinue
        throw "Legacy Windows TWAIN source test failed ($LASTEXITCODE)"
    }
    foreach ($entry in @(@('i686','twain_32'), @('x86_64','twain_64'))) {
        & "./payload/panel-$($entry[0]).exe" "$env:SystemRoot/$($entry[1])/FSU101Native/FSU101Native.ds"
        if ($LASTEXITCODE) { throw "Scan panel interaction failed on $($entry[0])" }
        $requests = @(Select-String -Path "$env:LOCALAPPDATA/FSU101-last-twain.log" -SimpleMatch 'Scan requested (dpi, pixel mode)')
        if ($requests.Count -ne 3 -or $requests[0].Line -notlike '*: 150, 1' -or
            $requests[1].Line -notlike '*: 300, 0' -or $requests[2].Line -notlike '*: 150, 1') {
            throw "Expected a color overview, grayscale scan and new color overview on $($entry[0]). Got: $requests"
        }
        & "./payload/smoke-$($entry[0]).exe" "$env:SystemRoot/$($entry[1])/FSU101Native/FSU101Native.ds" --button-page
        if ($LASTEXITCODE) { throw "TWAIN front-panel transfer failed on $($entry[0])" }
        & "./payload/smoke-$($entry[0]).exe" "$env:SystemRoot/$($entry[1])/FSU101Native/FSU101Native.ds" --document-options
        if ($LASTEXITCODE) { throw "TWAIN document options failed on $($entry[0])" }
    }
    $comparison = New-Item -ItemType Directory (Join-Path $dir button-comparison)
    & ./payload/fsu101-button-compare.exe "$env:SystemRoot/twain_64/FSU101Native/FSU101Native.ds" $comparison.FullName '40.0' '110.0' '80.0' '60.0' 300 Gray
    if ($LASTEXITCODE) { throw "Interactive button comparison failed ($LASTEXITCODE)" }
    $hash = (Get-FileHash "$comparison/01-click.bmp").Hash
    foreach ($name in @('02-start.bmp', '03-click-warm.bmp')) {
        if ((Get-FileHash "$comparison/$name").Hash -ne $hash) {
            throw "The simulated button comparison delivered different pixels in $name"
        }
    }
    $trace = Get-Content "$env:LOCALAPPDATA/FSU101-last-twain.log" -Raw
    foreach ($trigger in @('0, 0', '1, 0')) {
        if (!$trace.Contains("Scan trigger (physical START, preview): $trigger")) { throw "Missing button path $trigger" }
    }
    $output = Join-Path $dir acquired.png
    & $naps --noprofile --driver twain --device 'Canon FSU101 Native' --dpi 300 --bitdepth gray --pagesize letter -o $output
    if ($LASTEXITCODE -or !(Test-Path $output)) { throw 'NAPS2 did not save a page from the optical fixture' }
    Add-Type -AssemblyName System.Drawing
    $page = [System.Drawing.Bitmap]::new($output)
    try {
        if ($page.Width -ne 2550 -or $page.Height -ne 3300 -or $page.GetPixel(0,100).R -lt 180 -or $page.GetPixel(2549,100).R -gt 64) {
            throw "Unexpected NAPS2 page geometry or pixels: $($page.Width) x $($page.Height)"
        }
        Write-Host "NAPS2 saved the expected $($page.Width) x $($page.Height) grayscale image from the test transport."
    } finally { $page.Dispose() }
} finally { Copy-Item $original $Worker -Force }
