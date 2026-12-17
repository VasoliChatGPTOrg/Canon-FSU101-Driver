# Coverage and registration

At maximum size the FSU101 reads 216.4 × 355.6 mm nominally. A physical two-axis ruler test on one unit produced 1277 × 2100 pixels at 150 dpi and 2555 × 4200 pixels at 300 dpi. Both tests showed the 350 mm mark and 210 mm horizontal mark. The geometry tool ships with the Windows scan-test artifact.

The 150 dpi overview is acquired using the 300 dpi RGB sensor path and reduced to 150 dpi. At optical 300 dpi the mono sensor path has a slightly different origin. Measurements of ruler ticks gave about 2.7 pixels of horizontal displacement at 300 dpi and a vertical difference that changed sign down the page. The preview maps RGB pixels to mono coordinates with an offset of −11 and +5 in 1/1200-inch units and a vertical scale adjustment of about 1/1300. The alignment was measured on one scanner.

## Comparing the preview with a finished page

A second ruler capture, using driver 0.3.24 with the rulers stationary, compared the RGB preview with a full 300 dpi RGB scan. After reducing the RGB scan to preview resolution, 28 matching image patches showed less than 0.4 pixel vertical displacement at 300 dpi (about 0.03 mm). The monochrome scan mapped the horizontal ruler roughly 2.5 pixels left, about 0.21 mm. Vertically its relative offset varied from about +2 to −2 pixels over the length of the bed. Following the requested 59-pixel inset in both directions aligned the full and cropped monochrome scans. These measurements apply to this scanner and these resolutions.

The glass preview displays the full bed with a selection frame. The finished-page view fits the delivered rectangle to the window and centers it. Its scale and position on screen can therefore change even with accurate acquisition. Auto-trim can change the delivered rectangle, and deskew or rotation can change the positions of features within it. For an acquisition comparison, use **Maximum**, switch off geometry-changing adjustments and compare **Save entire image** BMP files at the same scale. The TWAIN diagnostic log records the requested origin and dimensions in 1/1200-inch units.
