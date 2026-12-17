# Windows PowerShell 5.1. Run while using the native Canon FSU101 TWAIN dialog.
$ErrorActionPreference = 'Stop'
if (-not ('Fsu101ButtonTestClipboard' -as [type])) {
    Add-Type -TypeDefinition @'
using System;
using System.IO;
using System.Runtime.InteropServices;

public static class Fsu101ButtonTestClipboard {
    [DllImport("user32.dll")] public static extern uint GetClipboardSequenceNumber();
    [DllImport("user32.dll")] static extern bool OpenClipboard(IntPtr owner);
    [DllImport("user32.dll")] static extern bool CloseClipboard();
    [DllImport("user32.dll")] static extern IntPtr GetClipboardData(uint format);
    [DllImport("kernel32.dll")] static extern UIntPtr GlobalSize(IntPtr memory);
    [DllImport("kernel32.dll")] static extern IntPtr GlobalLock(IntPtr memory);
    [DllImport("kernel32.dll")] static extern bool GlobalUnlock(IntPtr memory);

    public static string SaveBitmap(string path, uint previous) {
        if (!OpenClipboard(IntPtr.Zero)) throw new IOException("Clipboard is busy. Try again.");
        try {
            if (GetClipboardSequenceNumber() == previous) throw new IOException("Copy the new scanned page first.");
            IntPtr handle = GetClipboardData(8); // CF_DIB
            if (handle == IntPtr.Zero) throw new IOException("Copy the image through the scanner's Image menu.");
            ulong available = GlobalSize(handle).ToUInt64();
            IntPtr data = GlobalLock(handle);
            if (data == IntPtr.Zero) throw new IOException("Could not read the clipboard bitmap.");
            try {
                if (available < 40 || Marshal.ReadInt32(data) != 40 || Marshal.ReadInt32(data, 16) != 0)
                    throw new IOException("Unexpected bitmap format. Use Copy entire image in the Canon dialog.");
                int width = Marshal.ReadInt32(data, 4);
                int height = Marshal.ReadInt32(data, 8);
                int depth = Marshal.ReadInt16(data, 14);
                if (width <= 0 || height <= 0 || (depth != 1 && depth != 8 && depth != 24))
                    throw new IOException("Unexpected scan dimensions or pixel format.");
                int palette = depth <= 8 ? 1 << depth : 0;
                long stride = (width * (long)depth + 31) / 32 * 4;
                long bytes = 40 + 4L * palette + stride * height;
                if (bytes > (long)available || bytes > 512L * 1024 * 1024 + 1064)
                    throw new IOException("Incomplete scan bitmap.");
                byte[] dib = new byte[(int)bytes];
                Marshal.Copy(data, dib, 0, dib.Length);
                using (var output = new BinaryWriter(File.Create(path))) {
                    output.Write((ushort)0x4d42);
                    output.Write(14 + dib.Length);
                    output.Write(0);
                    output.Write(14 + 40 + 4 * palette);
                    output.Write(dib);
                }
                return width + " x " + height;
            } finally { GlobalUnlock(handle); }
        } finally { CloseClipboard(); }
    }
}
'@
}
$logPath = Join-Path $env:LOCALAPPDATA 'FSU101-last-twain.log'
$directory = Join-Path $PSScriptRoot ('FSU101-buttons-' + (Get-Date -Format 'yyyyMMdd-HHmmss-fff'))
New-Item -ItemType Directory -Path $directory | Out-Null

function Read-TwainLog {
    if (Test-Path -LiteralPath $logPath) { return Get-Content -LiteralPath $logPath -Raw }
    return ''
}

function Save-ButtonPass([string]$name, [string]$instruction, [string]$expectedTrigger) {
    $priorLog = Read-TwainLog
    $requestPattern = '(?m)^.*Scan requested \(dpi, pixel mode\):.*$'
    $earlierRequests = [regex]::Matches([string]$priorLog, $requestPattern)
    $previousRequest = if ($earlierRequests.Count) { $earlierRequests[$earlierRequests.Count - 1].Value }
    $sequence = [Fsu101ButtonTestClipboard]::GetClipboardSequenceNumber()
    Write-Host ''
    Write-Host $instruction
    Write-Host 'After the page appears, choose Image ... > Copy entire image in the Canon dialog.'
    for (;;) {
        $answer = Read-Host 'Return here and press Enter to save the result, or type Q to quit'
        if ($answer -eq 'Q') { throw 'Test ended before both pages were saved.' }
        try {
            $log = Read-TwainLog
            if (!$log -or $log -eq $priorLog) { throw 'No fresh TWAIN scan was recorded.' }
            $scans = [regex]::Matches($log, $requestPattern)
            if (!$scans.Count) { throw 'Could not find the scan request in the TWAIN log.' }
            $scan = $scans[$scans.Count - 1]
            if ($scan.Value -eq $previousRequest) { throw 'No new scan request was recorded.' }
            $last = $log.Substring($scan.Index)
            if ($last -notmatch 'Application accepted page \(width, height\): (\d+), (\d+)') {
                throw 'Wait until the scanned page appears.'
            }
            $expectedSize = "$($Matches[1]) x $($Matches[2])"
            $geometry = foreach ($label in @('Scan requested', 'Scan options', 'Scan origin', 'Scan extent')) {
                $match = [regex]::Match($last, '(?m)' + [regex]::Escape($label) + '[^\r\n]*')
                if (!$match.Success) { throw "Missing $label in the TWAIN log. Use the current native driver." }
                $match.Value
            }
            $trigger = [regex]::Match($last, 'Scan trigger \(physical START, preview\): ([01]), 0')
            $triggerText = if (!$trigger.Success) { 'reported by operator' }
                elseif ($trigger.Groups[1].Value -eq '1') { 'physical START' }
                else { 'dialog Scan' }
            if ($trigger.Success -and $triggerText -ne $expectedTrigger) {
                throw "Last scan used $triggerText. Repeat with $expectedTrigger."
            }
            $bmp = Join-Path $directory "$name.bmp"
            $size = [Fsu101ButtonTestClipboard]::SaveBitmap($bmp, $sequence)
            if ($size -ne $expectedSize) { throw "Copied image is $size. Expected $expectedSize. Copy entire image from Scanned page." }
            $log | Set-Content -LiteralPath (Join-Path $directory "$name-twain.log") -Encoding UTF8
            $workerLog = Join-Path $env:LOCALAPPDATA 'FSU101-last-scan.log'
            if (Test-Path -LiteralPath $workerLog) { Copy-Item -LiteralPath $workerLog -Destination (Join-Path $directory "$name-worker.log") }
            Write-Host "$name saved ($size, $triggerText)."
            return [PSCustomObject]@{ Size=$size; Geometry=@($geometry); Trigger=$triggerText }
        } catch { Write-Host $_.Exception.Message -ForegroundColor Yellow }
    }
}

Write-Host 'Open the Canon FSU101 TWAIN dialog in the application where you see the shift.'
Write-Host 'Choose the crop, make one preview, and clear Wait for scanner START.'
Write-Host 'Keep the paper and all scan settings fixed for both passes.'
try {
    $click = Save-ButtonPass '01-click' 'Pass 1: click Scan in the Canon dialog.' 'dialog Scan'
    $button = Save-ButtonPass '02-start' 'Pass 2: press and release physical START on the scanner.' 'physical START'
    $result = if (($click.Geometry -join "`n") -eq ($button.Geometry -join "`n") -and $click.Size -eq $button.Size) {
        'Both passes used the same frame, DPI, mode and options.'
    } else { 'The logged settings or delivered dimensions differ. See the two TWAIN logs.' }
    $result | Set-Content -LiteralPath (Join-Path $directory 'comparison.txt') -Encoding UTF8
    Write-Host $result
} finally {
    if (Test-Path -LiteralPath $logPath) {
        Copy-Item -LiteralPath $logPath -Destination (Join-Path $directory 'last-twain.log')
    }
    if (Get-ChildItem -LiteralPath $directory -File) {
        Compress-Archive -LiteralPath $directory -DestinationPath "$directory.zip"
        Write-Host "Results: $directory.zip"
    }
}
