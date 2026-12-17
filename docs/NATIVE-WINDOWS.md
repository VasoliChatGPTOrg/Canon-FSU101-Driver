# FSU101 Native TWAIN for Windows 11 x64

Download **FSU101-Native-TWAIN-Windows** from the independent USB workflow. Extract the ZIP, close scanning applications and run the MSI. Its filename includes the package version. In your application select **TWAIN → Canon FSU101 Native**. The MSI installs x86 and x64 TWAIN sources and a native x64 acquisition worker. The worker talks to USB device 1083:162e through the Windows imaging class driver. All installed code is built from project source.

## Open cover and document options

Open **Image settings → Options…** in the scanner dialog. Enable **Open cover · ambient reference** for a book or a document that prevents the lid closing. A wider or longer paper setting switches to A4. Keep the page still through two passes. **Preview glass** takes a fresh compensated preview when this setting is on.

For a thin two-sided document, try **Suppress bleed-through and paper background**. **Erase dark borders** whitens dark outer bands. **Auto-trim borders** changes the output frame. **Erase punch holes**, halftone reduction, edge emphasis and the red/green/blue ink options can be judged on the preview. The crop rectangle follows the physical glass. Straightening text lines and rotation apply to the finished scan after the selected area has been acquired.

**Detect color or grayscale** reports the actual output type per page. **Send color and black-and-white copies** produces two transfers from one exposure if the application accepts two images. Turning on either selects RGB acquisition. The two output policies are mutually exclusive. Threshold also controls the second copy. **Orient page using Windows text recognition** uses the local Windows OCR language resources and keeps placement on missing or ambiguous text. **Read barcodes** supplies metadata to applications that read TWAIN extended image information. **Save scan settings…** and **Load scan settings…** preserve named configurations in a file.

To check open-cover operation physically, use a printed page with text near one edge. Compare an ordinary scan with the lid closed to an open-cover compensated scan of the same unmoved page. The compensated acquisition log includes `ambient reference (lamp off)`, `page acquisition` and `Page complete`. [Full capability inventory and Canon sources](DEVICE-CAPABILITIES.md)

## Scan settings

| Setting | Implementation |
|---|---|
| Optical resolution | 300, 600 and 1200 dpi. The 150/200 dpi settings resample the 300 dpi capture. The 400 dpi setting resamples 600 dpi. |
| Pixel type | 8-bit gray, 24-bit RGB, fixed-threshold, error-diffused or adaptive black and white |
| Area | A4, Letter, Legal, smaller presets, maximum bed and custom frame, with optional automatic border crop |
| Tone and trigger | Gamma, brightness, contrast, threshold, preview, software trigger or physical START. STOP cancels acquisition. |

### Preview and crop

![The native scan dialog showing a crop on an illustrated botanical sample, millimeter rulers and live tone controls](native-scan-dialog.png)

The preview rulers show millimeters from the top-left corner of the glass. For grayscale and black-and-white at 150, 200 or 300 dpi, the panel aligns the color overview to the monochrome sensor using [measurements from one unit](GEOMETRY.md). This affects only the preview. The selected frame and delivered pixels stay unchanged. Color filters that require RGB retain the color alignment. The screenshot uses an illustrated sample page.

Open the scanner's own interface and select **Preview glass**. The scanner reads the full 216.4 × 355.6 mm area in neutral color at 150 dpi, or the A4 area with ambient compensation. Choose **Legal** for 215.9 × 355.6 mm or **Maximum** for the full width. Letter and A4 scans keep their shorter travel. Drag on the preview to select a rectangle, drag inside to move it, or drag an edge or corner to resize. Shift-drag starts a fresh rectangle inside the current selection. Escape cancels a drag. For exact placement, enter the left and top offsets, width and height in millimeters. Selecting a paper size restores that frame at the glass origin.

Each new preview starts fitted to the window. **Pan** hides the selection handles and lets you drag the enlarged preview with the left button. **Image… → Go to top left** reveals the first row and column without changing zoom. Choose **Crop** to show the handles again.

**Image…** or a right-click on the picture opens copy and save commands for the selection or the entire image. The clipboard uses a Windows bitmap. Files are lossless BMPs. The preview exports the simulated tones at 150 dpi. The finished page exports the delivered pixels at scan resolution. **Crop** on a finished page selects an independent region for export only. It starts with the whole page selected and leaves the next scan area and the page sent to the application unchanged. Hold Shift and drag to replace a selection. Zoom, rulers and handles never appear in exported images.

Use the mouse wheel over the glass, or **−** and **+**, to zoom from 100% (the fitted bed) to 800%. Wheel zoom follows the pointer. Hold Space and drag with the left mouse button, or drag with the middle button, to pan. **Fit** brings the whole bed back into view. The driver keeps all the pixels from the 150 dpi overview. Zoom, pan and tone changes reuse that capture and preserve the scan coordinates.

Move a slider or type a value to see the tone change on the captured page. Brightness and contrast run from −100 to +100, gamma from 0.50 to 3.00, and threshold from 0 to 255 in the three black-and-white modes. Each adjustment starts from the same neutral image. The reduced preview estimates the result at screen scale. Fine lettering and dithering can look different at final resolution. **Scan** or the physical **START** acquires the selected frame at the chosen dpi and sends it to the application. **Auto-trim borders** can further tighten that frame during the final scan.

### See the scanned page

When the application accepts a scan, **Scanned page** replaces the glass preview in the same dialog. It shows the delivered crop, rotation, colors and resolution. Use the wheel to zoom, **1:1** for original pixels, drag to pan, or **Fit** for the whole page. To adjust the next scan, select **Scan area** to return to the cached glass and crop, or **Preview glass** to acquire a fresh overview. **Last scan** brings the delivered image back while the dialog is open. Applications that close or hide the source display the transferred page in their own interface.

### Quality presets

| Preset | Resolution and mode | Brightness | Contrast | Gamma | Threshold |
|---|---|---:|---:|---:|---:|
| Printed text / OCR | 300 dpi grayscale | 0 | 0 | 1.10 | — |
| Small type | 600 dpi grayscale | 0 | 0 | 1.10 | — |
| Faint print | 400 dpi grayscale | −8 | +12 | 0.95 | — |
| Book / uneven background | 300 dpi adaptive black and white | 0 | 0 | 1.00 | 134 |
| Color photograph | 600 dpi RGB | 0 | 0 | 1.10 | — |

Changing a preset keeps the crop and trigger choice. Adjusting an image setting selects **Custom** when the values differ from all presets. The tone values are editable starting points chosen for this driver. ABBYY recommends 300 dpi for typical text, higher resolution for small type and lower brightness for thin or broken strokes. Tesseract documents adaptive thresholding for uneven illumination. The brightness and contrast ranges also match SANE's Genesys backend. [ABBYY scanning recommendations](https://help.abbyy.com/en-us/finereader/16/user_guide/scangeneral) · [Tesseract image quality](https://tesseract-ocr.github.io/tessdoc/ImproveQuality.html) · [SANE Genesys options](https://www.sane-project.org/man/sane-genesys.5.html)

The worker aligns the three CCD channels, calculates dark/white calibration from the device and applies flat-field and gamma correction. It reuses calibration for up to two minutes at the same settings. Subsequent RGB passes at 300 optical dpi reacquire the position reference while reusing gain and flat-field values. The lamp is switched off after reading each page. After 120 seconds without a request the worker checks lamp and motor status, disables motor drive and CCD exposure, drops the calibration and releases the USB interface. Closing the session or a failed acquisition also triggers optical shutdown. A subsequent scan reopens the device. The scanner's USB power and front panel are controlled by its firmware.

## Physical START and STOP

When a TWAIN application opens the source's scan window, press and release START to acquire a page with the displayed settings. Holding START requests one page. If the application keeps the window open for more pages, release START and press again. STOP cancels a pending trigger or an acquisition at the next USB checkpoint. Software Scan and Preview remain available. A hidden source window follows the acquiring application's request. Closing or disabling the source releases its USB handle. Idle button samples do not extend the optical standby timer.

In FineReader PDF 16 OCR Editor, open **Tools → Options → General**, select **Canon FSU101 Native** and choose the scanner's own interface. Click **Scan** in the OCR Editor to open **Canon FSU101**. When it shows **Ready**, press the physical START button. The **Wait for scanner START** checkbox makes an on-screen Scan request wait for a press. A physical press in the ready window works with the checkbox clear. FineReader's built-in interface completed the tested single-page session with `ShowUI=0` and closed the source immediately after accepting the page. [FineReader scanning interface settings](https://help.abbyy.com/en-us/finereader/16/user_guide/options_window)

Outside a TWAIN session, Windows can dispatch a scanner button to the application assigned in the scanner's **Properties → Events** if its installed WIA/STI provider reports the corresponding event. The WIA provider on the tested machine listed device connection and disconnection. On a USB/TWAIN-only installation the button stays idle when the scanner has no client.

To list the current device's Windows action events, run the installed read-only report in PowerShell.

```powershell
& "$env:WINDIR\twain_64\FSU101Native\Check-FSU101-Windows-events.ps1"
```

[Windows image acquisition event reporting](https://learn.microsoft.com/en-us/windows-hardware/drivers/image/event-reporting)

## Diagnose an empty page list

Close NAPS2, release the transport lock, place a sheet under the closed lid and paste this entire line into Windows PowerShell. Do not type the PowerShell prompt.

```powershell
& "$env:WINDIR\twain_64\FSU101Native\fsu101-scan.exe" --test-scan
```

The test reports the installed worker version and scans twice at 300 dpi. It prints stages, byte counts, elapsed time and Windows errors and discards the pixels. A full diagnostic page contains 8,417,550 bytes including the final controller row. Use `--version` to identify the installed worker without opening the scanner.

The native source supports the Windows 32-bit TWAIN 1.x manager and 32-bit and 64-bit TWAIN 2.x managers. When an application opens the source, the TWAIN log records the application name, architecture, protocol and manager entry point. It also records capability failures and whether the application enabled the source, requested a page and accepted its transfer. If an application reports that it cannot open the source, check the timestamp and the `Open source` line. The USB log identifies the worker version, whether it was started by TWAIN or the standalone test, and any error opening the device. Read both before running a separate test, which replaces the USB log.

```powershell
Get-Content "$env:LOCALAPPDATA\FSU101-last-scan.log"
Get-Content "$env:LOCALAPPDATA\FSU101-last-twain.log"
```

For button testing, run the installed worker with `--buttons`. It displays button changes for 30 seconds with the motor stopped. Uninstall **FSU101 Native TWAIN** from Windows Installed apps.

## Validation

Two physical 300 dpi grayscale pages were saved by the Linux reference driver. The Windows USB link on the same scanner reported home, successfully read controller RAM and activated the lamp and motor. The initial native MSI stopped in controller initialization with error 21 and zero bytes. The scanner then reported 44h, with the head off home, lamp on, motor off and an empty FIFO. The next Windows test recovered home, detected the optical mark at (191, 198), reached position 549 for target 548 and confirmed optical shutdown. It stopped on a stationary motor phase read of 15h. Controlled runs with 15h, 25h and 33h produced identical image data and hardware commands in the Linux reference. The native path now uses the sensor and FIFO signals for readiness.

On the physical FSU101, FineReader's 32-bit ScanManager used TWAIN_32.dll with driver 0.3.11. It accepted a 300 dpi grayscale Letter image of 2550 × 3300 pixels (8,415,000 bytes). The button probe recorded five START presses (0x54), each followed by release (0x5C). The owner confirmed that START also triggers a scan in the native dialog. Physical STOP, RGB, 1200 dpi, optical standby and restart after idle still require hardware validation.

The optical fixture covers acquisition, calibration reuse, canceled or interrupted motion, an initially unparked head, a missing cover signal, image orientation, high-resolution readout and standby with a stuck motor. CI builds the MSI on Windows, opens both source architectures with the official DSM and exercises headless acquisition with NAPS2 against a test-only transport. The installer includes the production USB worker. [Physical geometry measurements](GEOMETRY.md)


### Compare glass coordinates with a ruler

Extract **FSU101-Windows-scan-test** from the same workflow run. Close scanning applications. Place a tape measure along the long axis and optionally another across the glass, markings against the glass. Keep them stationary. Run **Test-FSU101-Geometry.cmd** from the extracted directory to use its own worker without installing it. The script requests the full length, including the region beyond A4. It writes a timestamped ZIP beside the script with a geometry report, available scanner logs and the scanned images. Review those images before sharing. It does not upload files. The full gray and inset gray scans should align after adding 59 pixels on each axis to the inset coordinates.


### Compare the Scan button with physical START

Run **Test-FSU101-Buttons.cmd** from the extracted Windows scan-test artifact. In the application where the issue occurs, open the Canon TWAIN dialog, set the crop and take one preview. Clear **Wait for scanner START**. The first pass starts with the dialog's **Scan** button and the second with the scanner's **START** button. Keep the settings and sheet fixed. After each scan choose **Image… → Copy entire image** in the Canon dialog and return to the script. If the host closes the dialog after accepting a page, use a host or scan mode that keeps it open for multiple pages. The test packages the two BMPs, TWAIN request geometry and diagnostic logs in a local ZIP.


For an automatic test outside other scanning applications, run **Test-FSU101-AutoButtons.cmd**. It opens the installed 64-bit TWAIN dialog, takes a preview, captures a page through the dialog's Scan command and prompts you to press the physical START button for the second page. It then takes a third scan through the dialog's Scan command to compare two consecutive passes with already active optics. It saves all three native BMP transfers and the logs in a ZIP without using the clipboard. The default crop is 40 mm left, 110 mm top, 80 mm wide and 60 mm high, at 300 dpi in grayscale. Use the optional PowerShell arguments `-LeftMm`, `-TopMm`, `-WidthMm`, `-HeightMm`, `-Dpi` and `-Mode` to match the affected scan. Use the manual test above if the issue only occurs in a particular host application.
