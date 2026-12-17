# Windows PowerShell 5.1. Run with the scanner dialog and other scan applications closed.
# Lay a tape measure along the long axis with its zero at the scan origin,
# scale against the glass. A second tape across the glass helps measure X.
# Keep both still for all four passes. -Standalone uses the matching sibling EXE.
param(
    [switch]$Standalone, [switch]$Crop, [switch]$ShortTravel, [switch]$HomeOriginProbe, [switch]$FullHomeOriginProbe, [switch]$HomeAlignmentTrial,
    [ValidateSet(150,200,300,400,600,1200)][int]$Dpi = 300,
    [double]$LeftMm = 1.27, [double]$TopMm = 2.54,
    [double]$WidthMm = 76.2, [double]$HeightMm = 76.2
)
if ($ShortTravel) { $Crop = $true }
if ($FullHomeOriginProbe) { $HomeOriginProbe = $true }
$ErrorActionPreference = 'Stop'
$worker = Join-Path $env:WINDIR 'twain_64/FSU101Native/fsu101-scan.exe'
if ($Standalone) { $worker = Join-Path $PSScriptRoot 'fsu101-scan.exe' }
if (!(Test-Path -LiteralPath $worker -PathType Leaf)) { throw "Missing native worker at $worker" }
$version = & $worker --version
if ($LASTEXITCODE -ne 0 -or $version -notmatch '^FSU101 Native TWAIN 0\.3\.(\d+)$' -or [int]$Matches[1] -lt 19) {
    throw 'Full-length tests require FSU101 Native 0.3.19 or later in the 0.3 series.'
}

$hasStandardTravelSwitch = [int]$Matches[1] -ge 31
if ($HomeAlignmentTrial -and (!$Standalone -or $Crop -or $HomeOriginProbe)) {
    throw 'The Home alignment trial requires -Standalone and a matching test package.'
}
if ($HomeOriginProbe -and (!$Standalone -or $version -ne 'FSU101 Native TWAIN 0.3.32' -or $Crop)) {
    throw 'The Home probe requires -Standalone and the original 0.3.32 scan-test EXE, without other diagnostic modes.'
}

if (!('Fsu101Geometry' -as [type])) {
Add-Type -TypeDefinition @'
using System;
using System.Diagnostics;
using System.IO;
using System.Globalization;

public static class Fsu101Geometry {
    const int Magic = 0x32555346;
    static byte[] ReadBlock(Stream stream, int size, Stopwatch clock) {
        byte[] data = new byte[size];
        int pos = 0;
        while (pos < size) {
            var read = stream.ReadAsync(data, pos, size - pos);
            int left = 190000 - (int)clock.ElapsedMilliseconds;
            if (left <= 0 || !read.Wait(left)) throw new TimeoutException("Scanner response timed out.");
            if (read.Result == 0) throw new EndOfStreamException("Short scanner response.");
            pos += read.Result;
        }
        return data;
    }

    static void SaveBmp(string path, byte[] pixels, int width, int height, int channels, int dpi) {
        int stride = (width * channels + 3) & ~3;
        int offset = channels == 1 ? 1078 : 54;
        using (var file = new BinaryWriter(File.Create(path))) {
            file.Write((short)0x4d42); file.Write(offset + height * stride);
            file.Write(0); file.Write(offset); file.Write(40);
            file.Write(width); file.Write(-height); file.Write((short)1); file.Write((short)(channels * 8));
            file.Write(0); file.Write(stride * height);
            int ppm = (int)Math.Round(dpi / 0.0254);
            file.Write(ppm); file.Write(ppm); file.Write(0); file.Write(0);
            if (channels == 1) for (int i = 0; i < 256; ++i) file.Write(i * 0x010101);
            var row = new byte[stride];
            for (int y = 0; y < height; ++y) {
                int start = y * width * channels;
                if (channels == 1) Buffer.BlockCopy(pixels, start, row, 0, width);
                else for (int j = 0; j < width * 3; j += 3) {
                    row[j] = pixels[start + j + 2];
                    row[j + 1] = pixels[start + j + 1];
                    row[j + 2] = pixels[start + j];
                }
                file.Write(row);
            }
        }
    }

    // Match the preview panel mapping in 1/1200-inch units. Crop the same
    // preview twice because the mono and RGB 300 dpi paths have different origins.
    public static void SavePreviewSelection(string path, string output, int x, int y,
                                            int width, int height, bool mono) {
        byte[] bmp = File.ReadAllBytes(path);
        int imageWidth = BitConverter.ToInt32(bmp, 18);
        int imageHeight = -BitConverter.ToInt32(bmp, 22);
        int sourceStride = (imageWidth * 3 + 3) & ~3;
        int offset = BitConverter.ToInt32(bmp, 10);
        int left = mono ? -11 : 0;
        int top = mono ? 5 : 0;
        int spanY = imageHeight * 8 - (mono ? (imageHeight * 8 + 650) / 1300 : 0);
        int x0 = Sample(x - left, imageWidth * 8, imageWidth);
        int x1 = Sample(x + width - left, imageWidth * 8, imageWidth);
        int y0 = Sample(y - top, spanY, imageHeight);
        int y1 = Sample(y + height - top, spanY, imageHeight);
        int w = x1 - x0, h = y1 - y0;
        byte[] crop = new byte[checked(w * h * 3)];
        for (int row = 0; row < h; ++row) {
            int start = offset + (y0 + row) * sourceStride + x0 * 3;
            for (int col = 0; col < w * 3; col += 3) {
                int dst = row * w * 3 + col;
                crop[dst] = bmp[start + col + 2];
                crop[dst + 1] = bmp[start + col + 1];
                crop[dst + 2] = bmp[start + col];
            }
        }
        SaveBmp(output, crop, w, h, 3, 150);
    }

    static int Sample(int position, int extent, int pixels) {
        int rounded = (int)Math.Round((double)position * pixels / extent, MidpointRounding.AwayFromZero);
        return Math.Max(0, Math.Min(pixels, rounded));
    }

    public static string Scan(string exe, string path, int dpi, bool color, bool preview,
                              int x, int y, int width, int height, string workerCommand) {
        return Capture(exe, new[] { path }, dpi, color, preview, x, y, width, height, workerCommand)[0];
    }

    public static string[] ProbeHome(string exe, string first, string second, bool fullLength) {
        return Capture(exe, new[] { first, second }, 300, false, false, 0, 0, 10200, fullLength ? 16800 : 1200, "--worker");
    }

    public static string[] TrialHome(string exe, string first, string second) {
        return Capture(exe, new[] { first, second }, 300, false, false, 1890, 5197, 3780, 2835,
                       "--worker-home-alignment-trial");
    }

    static string[] Capture(string exe, string[] paths, int dpi, bool color, bool preview,
                            int x, int y, int width, int height, string workerCommand) {
        int mode = color ? 1 : 0, channels = color ? 3 : 1;
        int[] fields = { Magic, 1, dpi, mode, x, y, width, height,
                         preview ? 100 : 110, 128, 0, 0, preview ? 4 : 0 };
        byte[] request = new byte[52];
        Buffer.BlockCopy(fields, 0, request, 0, request.Length);
        var start = new ProcessStartInfo(exe, workerCommand) {
            UseShellExecute = false, CreateNoWindow = true,
            RedirectStandardInput = true, RedirectStandardOutput = true
        };
        int inputDpi = dpi == 400 ? 600 : dpi;
        int expectedWidth = (x + width) * inputDpi / 1200 - x * inputDpi / 1200;
        int expectedHeight = (y + height) * inputDpi / 1200 - y * inputDpi / 1200;
        if (dpi == 400) {
            expectedWidth = expectedWidth * 2 / 3;
            expectedHeight = expectedHeight * 2 / 3;
        }
        string[] reports = new string[paths.Length];
        using (var process = Process.Start(start)) {
            try {
                var input = process.StandardInput.BaseStream;
                var output = process.StandardOutput.BaseStream;
                for (int i = 0; i < paths.Length; ++i) {
                    var clock = Stopwatch.StartNew();
                    input.Write(request, 0, request.Length);
                    input.Flush();
                    var header = ReadBlock(output, 16, clock);
                    int status = BitConverter.ToInt32(header, 4);
                    if (BitConverter.ToInt32(header, 0) != Magic || status != 0)
                        throw new IOException("Scanner response status " + status);
                    int w = BitConverter.ToInt32(header, 8), h = BitConverter.ToInt32(header, 12);
                    if (w != expectedWidth || h != expectedHeight) throw new IOException("Invalid page size.");
                    byte[] data = ReadBlock(output, checked(w * h * channels), clock);
                    SaveBmp(paths[i], data, w, h, channels, dpi);
                    reports[i] = String.Format(CultureInfo.InvariantCulture,
                        "{0} x {1} px, {2} dpi, {3} ms. Requested rectangle in 1/1200 inch: x={4}, y={5}, width={6}, height={7}",
                        w, h, dpi, clock.ElapsedMilliseconds, x, y, width, height);
                }
            } finally {
                process.StandardInput.BaseStream.Close();
                if (!process.WaitForExit(15000)) {
                    process.Kill();
                    throw new TimeoutException("Worker failed to stop after pipe closure.");
                }
            }
        }
        return reports;
    }
}
'@
}

if ($Crop) {
    function ConvertTo-GlassUnits([double]$value) {
        if ([double]::IsNaN($value) -or $value -lt 0 -or $value -gt 356) {
            throw 'Crop coordinates must be between 0 and 356 mm.'
        }
        return [int][Math]::Round($value * 1200 / 25.4)
    }
    $box = @{
        X = ConvertTo-GlassUnits $LeftMm
        Y = ConvertTo-GlassUnits $TopMm
        W = ConvertTo-GlassUnits $WidthMm
        H = ConvertTo-GlassUnits $HeightMm
    }
    if ($box.W -lt 16 -or $box.H -lt 16 -or $box.X + $box.W -gt 10223 -or $box.Y + $box.H -gt 16800) {
        throw 'The selected crop must fit on the 216.4 x 355.6 mm bed.'
    }
    if ($ShortTravel -and ($Dpi -ne 300 -or $box.X + $box.W -gt 10200 -or $box.Y + $box.H -gt 11760)) {
        throw 'Short travel requires 300 dpi, a right edge within 215.9 mm and a bottom edge within 248.92 mm.'
    }
}
$prefix = if ($HomeAlignmentTrial) { 'FSU101-home-alignment' }
    elseif ($FullHomeOriginProbe) { 'FSU101-home-full' }
    elseif ($HomeOriginProbe) { 'FSU101-home-origin' }
    else { 'FSU101-geometry' }
$dir = Join-Path $PSScriptRoot ($prefix + '-' + (Get-Date -Format 'yyyyMMdd-HHmmss-fff'))
New-Item -ItemType Directory -Path $dir | Out-Null
$report = Join-Path $dir 'geometry.txt'
$log = Join-Path $env:LOCALAPPDATA 'FSU101-last-scan.log'
$version | Set-Content -LiteralPath $report -Encoding UTF8
if ($HomeOriginProbe -or $HomeAlignmentTrial) {
    $started = [DateTime]::UtcNow
    try {
        if ($HomeAlignmentTrial) {
            Write-Host 'Scanning the same crop twice. Keep the ruler and paper still.'
            $results = [Fsu101Geometry]::TrialHome($worker, (Join-Path $dir '01-reference-crop.bmp'),
                (Join-Path $dir '02-home-crop.bmp'))
        } else {
            if ($FullHomeOriginProbe) {
                Write-Host 'Scanning the full 355.6 mm length twice. Keep the ruler still.'
            } else {
                Write-Host 'Scanning two leading strips. Keep the object on the glass still.'
            }
            $results = [Fsu101Geometry]::ProbeHome($worker, (Join-Path $dir '01-reference-start.bmp'),
                (Join-Path $dir '02-home-start.bmp'), $FullHomeOriginProbe.IsPresent)
        }
        $results | Add-Content -LiteralPath $report -Encoding UTF8
        $results | Write-Host
    } finally {
        if ((Test-Path -LiteralPath $log) -and (Get-Item -LiteralPath $log).LastWriteTimeUtc -ge $started.AddSeconds(-1)) {
            Copy-Item -LiteralPath $log -Destination (Join-Path $dir 'worker.log')
        }
        Compress-Archive -LiteralPath $dir -DestinationPath "$dir.zip"
        Write-Host "Results: $dir.zip"
    }
    return
}
$fullPreview = @{ Name='01-preview'; Dpi=150; Color=$true; Preview=$true; X=0; Y=0; W=10223; H=16800 }
if ($Crop) {
    $tests = @(
        $fullPreview
        ($box + @{ Name='02-crop-rgb'; Dpi=$Dpi; Color=$true; Preview=$false })
        ($box + @{ Name='03-crop-gray'; Dpi=$Dpi; Color=$false; Preview=$false })
    )
    if ($ShortTravel) {
        $tests += ($box + @{ Name='04-crop-gray-short'; Dpi=300; Color=$false; Preview=$false; Short=$true })
    }
} else {
    $tests = @(
        $fullPreview
        @{ Name='02-full-rgb'; Dpi=300; Color=$true; Preview=$false; X=0; Y=0; W=10223; H=16800 }
        @{ Name='03-full-gray'; Dpi=300; Color=$false; Preview=$false; X=0; Y=0; W=10223; H=16800 }
        @{ Name='04-crop-gray'; Dpi=300; Color=$false; Preview=$false; X=236; Y=236; W=9728; H=16328 }
    )
}
try {
    foreach ($test in $tests) {
        $name = $test.Name
        Write-Host "Scanning $name. Keep the tape still."
        Add-Content -LiteralPath $report -Value $name -Encoding UTF8
        $started = [DateTime]::UtcNow
        try {
            $workerCommand = '--worker'
            if ($test.Short) { $workerCommand = '--worker-short-crop-trial' }
            elseif ($hasStandardTravelSwitch) { $workerCommand = '--worker-standard-travel' }
            $result = [Fsu101Geometry]::Scan($worker, (Join-Path $dir "$name.bmp"),
                $test.Dpi, $test.Color, $test.Preview, $test.X, $test.Y, $test.W, $test.H, $workerCommand)
            Add-Content -LiteralPath $report -Value $result -Encoding UTF8
            Write-Host $result
            if ($Crop -and $test.Preview) {
                $path = Join-Path $dir "$name.bmp"
                [Fsu101Geometry]::SavePreviewSelection($path, (Join-Path $dir 'preview-selection-rgb.bmp'),
                    $box.X, $box.Y, $box.W, $box.H, $false)
                [Fsu101Geometry]::SavePreviewSelection($path, (Join-Path $dir 'preview-selection-gray-alignment.bmp'),
                    $box.X, $box.Y, $box.W, $box.H, ($Dpi -le 300))
            }
        } catch {
            Add-Content -LiteralPath $report -Value $_.Exception.Message -Encoding UTF8
            throw
        } finally {
            if ((Test-Path -LiteralPath $log) -and (Get-Item -LiteralPath $log).LastWriteTimeUtc -ge $started.AddSeconds(-1)) {
                Copy-Item -LiteralPath $log -Destination (Join-Path $dir "$name.log")
            }
        }
    }
} finally {
    Compress-Archive -LiteralPath $dir -DestinationPath "$dir.zip"
    Write-Host "Results (includes the scanned images): $dir.zip"
}
