# Windows PowerShell 5.1. Run with the scanner dialog and other scan applications closed.
# Lay a tape measure along the long axis with its zero at the scan origin,
# scale against the glass. A second tape across the glass helps measure X.
# Keep both still for all four passes. -Standalone uses the matching sibling EXE.
param([switch]$Standalone)
$ErrorActionPreference = 'Stop'
$worker = Join-Path $env:WINDIR 'twain_64/FSU101Native/fsu101-scan.exe'
if ($Standalone) { $worker = Join-Path $PSScriptRoot 'fsu101-scan.exe' }
if (!(Test-Path -LiteralPath $worker -PathType Leaf)) { throw "Missing native worker at $worker" }
$version = & $worker --version
if ($LASTEXITCODE -ne 0 -or $version -notmatch '^FSU101 Native TWAIN 0\.3\.(\d+)$' -or [int]$Matches[1] -lt 19) {
    throw 'Full-length tests require FSU101 Native 0.3.19 or later in the 0.3 series.'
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

    public static string Scan(string exe, string path, int dpi, bool color, bool preview, int inset) {
        int mode = color ? 1 : 0, channels = color ? 3 : 1;
        int width = inset == 0 ? 10223 : 10200 - 2 * inset;
        int height = 16800 - 2 * inset;
        int[] fields = { Magic, 1, dpi, mode, inset, inset, width, height,
                         preview ? 100 : 110, 128, 0, 0, preview ? 4 : 0 };
        var start = new ProcessStartInfo(exe, "--worker") {
            UseShellExecute = false, CreateNoWindow = true,
            RedirectStandardInput = true, RedirectStandardOutput = true
        };
        var clock = Stopwatch.StartNew();
        byte[] data;
        int w, h;
        using (var process = Process.Start(start)) {
            try {
                var input = process.StandardInput.BaseStream;
                byte[] request = new byte[52];
                Buffer.BlockCopy(fields, 0, request, 0, request.Length);
                input.Write(request, 0, request.Length); input.Flush();
                var output = process.StandardOutput.BaseStream;
                var header = ReadBlock(output, 16, clock);
                int status = BitConverter.ToInt32(header, 4);
                if (BitConverter.ToInt32(header, 0) != Magic || status != 0)
                    throw new IOException("Scanner response status " + status);
                w = BitConverter.ToInt32(header, 8); h = BitConverter.ToInt32(header, 12);
                if (w != width * dpi / 1200 || h != height * dpi / 1200) throw new IOException("Invalid page size.");
                data = ReadBlock(output, checked(w * h * channels), clock);
            } finally {
                process.StandardInput.BaseStream.Close();
                if (!process.WaitForExit(15000)) {
                    process.Kill();
                    throw new TimeoutException("Worker failed to stop after pipe closure.");
                }
            }
        }
        SaveBmp(path, data, w, h, channels, dpi);
        return String.Format(CultureInfo.InvariantCulture,
            "{0} x {1} px, {2} dpi, {3} ms. Requested rectangle in 1/1200 inch: x={4}, y={4}, width={5}, height={6}",
            w, h, dpi, clock.ElapsedMilliseconds, inset, width, height);
    }
}
'@
}

$dir = Join-Path $PSScriptRoot ("FSU101-geometry-" + (Get-Date -Format 'yyyyMMdd-HHmmss-fff'))
New-Item -ItemType Directory -Path $dir | Out-Null
$report = Join-Path $dir 'geometry.txt'
$log = Join-Path $env:LOCALAPPDATA 'FSU101-last-scan.log'
$version | Set-Content -LiteralPath $report -Encoding UTF8
$tests = @(
    @{ Name='01-preview'; Dpi=150; Color=$true; Preview=$true; Inset=0 }
    @{ Name='02-full-rgb'; Dpi=300; Color=$true; Preview=$false; Inset=0 }
    @{ Name='03-full-gray'; Dpi=300; Color=$false; Preview=$false; Inset=0 }
    @{ Name='04-crop-gray'; Dpi=300; Color=$false; Preview=$false; Inset=236 }
)
try {
    foreach ($test in $tests) {
        $name = $test.Name
        Write-Host "Scanning $name. Keep the tape still."
        Add-Content -LiteralPath $report -Value $name -Encoding UTF8
        $started = [DateTime]::UtcNow
        try {
            $result = [Fsu101Geometry]::Scan($worker, (Join-Path $dir "$name.bmp"),
                $test.Dpi, $test.Color, $test.Preview, $test.Inset)
            Add-Content -LiteralPath $report -Value $result -Encoding UTF8
            Write-Host $result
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
