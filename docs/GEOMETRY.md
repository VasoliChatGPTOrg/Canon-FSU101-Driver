# Coverage and registration

At maximum size the FSU101 reads 216.4 × 355.6 mm nominally. A physical two-axis ruler test on one unit produced 1277 × 2100 pixels at 150 dpi and 2555 × 4200 pixels at 300 dpi. Both tests showed the 350 mm mark and 210 mm horizontal mark. The geometry tool ships with the Windows scan-test artifact.

The 150 dpi overview is acquired using the 300 dpi RGB sensor path and reduced to 150 dpi. At optical 300 dpi the mono sensor path has a slightly different origin. Measurements of ruler ticks gave about 2.7 pixels of horizontal displacement at 300 dpi and a vertical difference that changed sign down the page. The preview maps RGB pixels to mono coordinates with an offset of −11 and +5 in 1/1200-inch units and a vertical scale adjustment of about 1/1300. The alignment was measured on one scanner.

## Comparing the preview with a finished page

A second ruler capture, using driver 0.3.24 with the rulers stationary, compared the RGB preview with a full 300 dpi RGB scan. After reducing the RGB scan to preview resolution, 28 matching image patches showed less than 0.4 pixel vertical displacement at 300 dpi (about 0.03 mm). The monochrome scan mapped the horizontal ruler roughly 2.5 pixels left, about 0.21 mm. Vertically its relative offset varied from about +2 to −2 pixels over the length of the bed. Following the requested 59-pixel inset in both directions aligned the full and cropped monochrome scans. These measurements apply to this scanner and these resolutions.

The glass preview displays the full bed with a selection frame. The finished-page view fits the delivered rectangle to the window and centers it. Its scale and position on screen can therefore change even with accurate acquisition. Auto-trim can change the delivered rectangle, and deskew or rotation can change the positions of features within it. For an acquisition comparison, use **Maximum**, switch off geometry-changing adjustments and compare **Save entire image** BMP files at the same scale. The TWAIN diagnostic log records the requested origin and dimensions in 1/1200-inch units.

## Physical travel for a cropped scan

Acquisition chooses a physical scan extent based on the lower edge of the requested frame. With standard travel it reads at least a Letter-length scan (279.4 mm), then chooses A4 (about 297 mm) or Legal (355.6 mm) when the lower edge exceeds the shorter extent. A 30 mm-high crop near the top can therefore still move through about 279 mm before the return. Cropping the width also leaves the sensor readout width at the supported full or Letter width. Both Windows and SANE use this acquisition plan. Cropping determines the delivered image rectangle.

Changing these lengths requires evidence that the controller decelerates and returns safely on a shorter readout. Scan profiles already have length-dependent behavior for 300 dpi grayscale at Legal size. A smaller output bitmap or an early read cutoff cannot establish the physical stop distance. The current profiles continue to use their established scan lengths.

## Running the crop test

Download and extract **FSU101-Windows-scan-test** from a Windows workflow run. Close applications that use the scanner. Put a ruler or a page with printed text within the first 80 mm from the top and left and leave it in place. Run `Test-FSU101-Crop.cmd` in PowerShell. The script takes a full-bed preview, saves a preview selection for the RGB and monochrome alignments, and scans the matching 76.2 × 76.2 mm rectangle at 300 dpi in both modes. It writes a ZIP with the images, timings and logs. Compare a preview selection and the corresponding scan at the same physical scale because they use 150 dpi and 300 dpi.

To repeat the crop you used in the dialog, pass the same position, dimensions and scan resolution. For example:

```powershell
.\Test-FSU101-Crop.cmd -LeftMm 10 -TopMm 20 -WidthMm 80 -HeightMm 60 -Dpi 600
```

To include the experimental shorter acquisition, run `Test-FSU101-Crop.cmd -ShortTravel` from the same directory. It repeats the grayscale crop using the same calibrated start position and the existing 300 dpi monochrome motion profile. It changes the controller's scan-line count to about 105 mm for this crop. The scanner still starts at the page origin and the worker checks that it returns to the home sensor before delivering the image. The scan log reports the programmed line count, acquisition time and return-home stage. Actual carriage travel must be observed on the physical unit. The test explicitly selects standard travel for its baseline in driver versions that also support automatic short travel.

A home sensor only confirms that the carriage is parked. A cold start runs a short out-and-back lock check, reads the optical reference mark and samples the white calibration strip. Color at 300 optical dpi may also repeat a strip traverse on a warm scan to recover the page-origin counter. The log lists these steps separately from page acquisition.


## Physical check of the 105 mm pass

A hardware test with driver 0.3.30 scanned the same 76.2 × 76.2 mm rectangle twice in grayscale at 300 dpi. The ordinary pass read 3,301 rows and took 7.04 s. The 1,242-row pass took 5.43 s including calibration and returned home. Both images were 900 × 900 pixels. Comparing 84 image patches gave less than 0.03 pixel of displacement at the median, with small tonal differences from separate calibration passes.

Windows TWAIN automatically uses the verified 1,242-row pass for closed-lid 300 dpi grayscale crops whose lower edge is within about 100 mm from the top and whose right edge fits inside the Letter-width sensor window. SANE and other Windows modes retain the standard lengths. Preview still reads the full glass so the user can choose any crop. Longer intermediate passes remain available only in the diagnostic.

At this test rectangle, the matching preview selection and RGB scan differed by about one 300 dpi pixel horizontally and less vertically. The registered mono preview differed by less than one pixel. A visible jump in a particular application or at a different resolution still requires a comparison using that application's crop and settings.


## Consecutive 300 dpi grayscale scans

In a physical TWAIN test the first 300 dpi grayscale crop took 7.06 s after the color preview. The next crop took 3.63 s and used the same frame, mode, flags and transfer mechanism. Its image features were 46.6 rows lower (3.95 mm) while the X displacement was near zero. The first scan performed optical calibration and traversed the white strip. The second used the cached shading and went directly from the home switch to page acquisition.

Repeated passes at 300 optical dpi now reacquire the optical reference and use the same white-strip approach as the first page. When the CCD start column agrees, they reuse cached gains and shading data. A changed start column requires new shading calibration. Simulator tests cover the extra pass, cached shading and a missing reference before page acquisition. A physical retest with 0.3.36 delivered three matching crops at the same settings. The click, physical START and repeat click matched within 0.1 pixel at 300 dpi. The warm passes retained calibration but repeated the out-and-back lock check. In the measured test this check took about 0.86 s.

For closed-lid 300 optical dpi monochrome scans within a live calibration session, the driver can reuse the verified parked position. It requires power, an idle motor and the Home sensor before skipping the additional lock travel. The optical mark and white-strip approach still run. A cold start, off-home carriage, invalid calibration or other mode uses the full positioning check. The reduced sequence is covered by simulator tests and still needs a physical timing and alignment check.

## Experimental alignment from the Home pass

The two full-length physical scans used the same 4,200 output rows at 300 dpi. In the second scan the factory band was visible and the document was about 48.6 rows lower, which consumes about 4.1 mm of coverage at the far end. Full-length scans retain the existing optical reference.

The standalone Windows test supports `-Standalone -HomeAlignmentTrial`. It first acquires a reference crop and then attempts one warm pass at the same settings from Home. It looks for the measured dark band and bright shoulders, then drops the leading rows before rendering the crop. It uses a measured 41-row distance from the band edge to the reference origin. The trial restricts acquisition to 300 dpi grayscale, the 2550-column sensor path, a closed lid, default gamma, and at least 64 rows of reserve after the crop. It uses only existing motion profiles. If the band shape is absent, it completes the return home and rescans using the normal optical reference. Hardware errors propagate. The two BMPs and worker log are in an `FSU101-home-alignment-*.zip` file.


A physical run of the crop trial produced two 945 × 709 images at 300 dpi. The first pass took 7.09 s. The warm pass took 3.57 s and discarded 47 leading rows using the band. Across 21 image patches, the median residual shift after correction was about 0.26 pixel vertically and 0.03 pixel horizontally.

The Windows TWAIN worker uses Home alignment on repeated requests for the 1,242-row short profile and the tested Letter profile. The factory band was detected on a physical warm scan with the same 1,242-row motion profile. The crop requires the same conditions and 64-row reserve as the diagnostic. If the marker is missing, TWAIN completes the requested crop with the optical reference and uses the reference pass for the rest of that worker session. A4 and Legal motion profiles retain reference positioning in normal operation, as do other resolutions and color modes.
