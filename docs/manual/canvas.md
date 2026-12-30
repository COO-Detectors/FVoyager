# The canvas and panels

Panning and zooming the image, the dock panels around it, cubes and the header.

## Canvas

| To | Do this |
|---|---|
| Pan | Left-drag |
| Zoom about the cursor | Turn the wheel |
| Fit the image to the window | Double-click, or Ctrl+0 |
| Zoom to a box | **Z** (or the *Box zoom* button in the status bar), then drag a box; a click zooms in 2× |

Box zoom turns itself off once used, so dragging pans again; Esc cancels it.

**The status bar** shows the pixel under the cursor, as 0-based indices and as
1-based FITS coordinates, with its value. Over an image from a
[server](opening-data.md#servers), the value may at first be the mean of a block of
pixels, shown as `≈1234.5 (mean of 4×4 pixels; zoom in for the pixel's own)`,
or what another [downsampling](#downsampling) method makes of the block.

**The right mouse button** does what *Right drag* in the status bar says. The choice
is kept between runs:

- *Nothing* (at first).
- *Zoom*: drag right or up to zoom in, left or down to zoom out, about the
  point where you pressed.
- *Contrast/bias*: ds9's contrast and bias. Drag left or right to move the colours
  along the values, up or down to squeeze or widen them; the levels stay. See
  [Contrast and bias](levels.md#contrast-and-bias).
- *Window/level*: the same gesture changes the levels instead. See
  [Window/level drag](levels.md#windowlevel-drag).

In the last two, the status bar shows the values while you drag, Shift makes the
drag finer, Esc puts the colours back, and a right double-click resets them
(contrast 1 and bias 0.5, or auto levels).

## Pixel values

View ▸ *Pixel Values* writes each pixel's value on it once you have zoomed in far
enough, like ds9's pixel table but on the image itself. Thin lines between the
pixels appear first, then the numbers, as soon as every one in view fits its pixel.

- **The values** are the image's own, as in the status bar, whatever the levels and
  colours. Whole numbers are written in full. Others are rounded, to more digits the
  further you zoom in. *–* marks a pixel without a value (NaN or blank).
- If the lines are there but no numbers, one of them is too long: zoom in further.
- Exported images have them too, as part of the *Overlays*.

The choice applies to all views and is kept between runs. From Python:
`viewer.show_pixel_values()`, and `viewer.show_pixel_values(False)` to turn it off.

## Downsampling

Zoomed out, one screen pixel stands for many image pixels. View ▸
*Downsampling* chooses what it shows:

- **Mean** (the default): their mean. Faithful to the overall look, but it
  smooths noise and dims single bright pixels.
- **Median**: hides hot pixels and cosmic rays. It is taken in steps, the
  median of 2×2 pixels, then of 2×2 of those, and so on, so it is close to
  the median of the whole block but not exactly that.
- **Maximum**: the brightest pixel, so stars, hot pixels and cosmic rays
  stay visible however far you zoom out. Noise looks brighter than it is.
- **Every nth Pixel**: one of the pixels, unchanged. The quickest, and it
  shows the noise at its full strength, but it skips the pixels between,
  and fine regular patterns can show up as false coarse ones.

The choice applies to all views and is kept between runs. It changes only
the zoomed-out picture (and exports of it): levels, histograms, statistics
and the pixels seen at 1:1 or closer stay the same. For very large files
[read in parts](opening-data.md), the coarsest views (each pixel standing
for 32×32 or more) always show every nth pixel. It has no effect when the
resolution pyramid is turned off in the [settings](settings.md).

## Exporting the image

File ▸ Export ▸ *Image…* (Ctrl+Shift+E) saves the image as the canvas shows
it, with its levels, colour map and orientation:

- **Area:** the *Visible area*, or the *Whole image* (every visible
  layer).
- **Zoom** sets the size in file pixels per image pixel; *Size* shows the
  result and can be typed instead. The visible area starts at its screen
  size, the whole image at 1:1. At most 16,384 pixels per side
  and 200 megapixels in all.
- The image is drawn again at that size, from the pyramid level that suits
  it, rather than copied from the screen, so a large or zoomed-out export
  is as sharp as the data allow. Tiles not yet ready are waited for, with a
  progress dialog (Cancel stops); for a server's image they are fetched
  first.
- **Overlays:** regions, ROIs, cut lines, CCD regions and other plugins'
  drawings, as shown. *Scale overlays with the image* draws them as on a
  magnified screen, so lines keep their weight on a large export;
  unticked they keep their screen sizes.
- **Colour bar:** the colour map to the right of the image, with ticks in
  data values placed by the levels and stretch shown. It grows with the
  export like the overlays, and widens the file by its own width.
- **Axes:** ticks, labels and titles below and to the left of the image,
  as the canvas shows them: in world units when the canvas axes are (an
  axis-aligned world map, Image ▸ World Coordinates), otherwise in pixels.
  They grow with the export like the colour bar, and the file grows by
  the room they need; *Size* still gives the image's own size.
- **Scale bar:** a white bar of a round length, about a fifth of the
  image's width, in its lower left corner: in arcseconds, arcminutes or
  degrees with a celestial WCS (measured across the middle of the
  exported area), in the unit of a world map that has one (e.g. mm from
  an instrument profile), otherwise in pixels.
- **Formats:** by the file's extension: PNG, JPEG, TIFF and WebP (where
  Qt can write them), or PDF, which holds the image as pixels at 300 dpi
  with the overlays as vector lines.

File ▸ Export ▸ *Copy Image* (Ctrl+Shift+C) copies the visible area, as shown, to
the clipboard.

From Python, `viewer.export_image(...)` does the same (see the Python
guide).

To save the pixel values rather than a picture, see
[Saving images](opening-data.md#saving-images).

## Menus

- **File:** opening files (Open, Open Mosaic, Open as Targets, Add Files
  as Layers, Open Whole Exposure), Connect to Server, *Export* (the image
  as a picture or to the clipboard, or its [pixel values](opening-data.md#saving-images), and [the panels' data](exporting-data.md)), Settings,
  [Keyboard Shortcuts](settings.md#keyboard-shortcuts).
- **View:** Zoom to Fit, *Axes*, [Pixel Values](#pixel-values), Keep View and its parts, *Panels* (every
  panel, grouped: image, regions, data, analysis, devices; and folding
  the dock areas), *Diagnostics*.
- **Image:** what is shown: the mosaic and the HDUs, Swap with Previous,
  *Orientation*, World Coordinates, *Profile*, Duplicate Target.
- **Region:** drawing ROIs and their shape; importing and exporting ds9
  region files.
- **Tools:** Box Zoom, Levels from Box, Image Math, and the plugins'
  tools.
- **Window:** [several views](views.md): New View, Close View, Next and
  Previous View, Detach View, *Arrange*, *Blink*, *Lock*.
- **Help:** *Plugins…* (those loaded, and why one was not) and *About*.

## Panels

Panels are docked around the image: some at the left, tabbed along the edge, and
others below it (Header, ROIs, Image Math and most plugins). Open one from
View ▸ Panels or with its shortcut. The window's size and which panels are open, and
where, are kept between runs.

**Folding.** At first the panels start folded to their tabs, so that even a small
screen shows the image. Panels that open with a file (HDUs, Layers, Regions,
Targets) appear as tabs.

- Click a tab to unfold its area. Click the current tab to fold it again.
- View ▸ Panels folds the left, bottom or right area, or all of them: *Collapse All
  Panels* (Ctrl+Shift+F), which also unfolds them again.
- A panel without tabs folds to its title bar; click that to unfold it.
- To have the panels open as you left them, untick File ▸ Settings ▸ Display ▸
  *Start with the panels folded*.

**Shortcuts** (Ctrl+E, Ctrl+R, Ctrl+T…) and the entries of View ▸ Panels bring a panel
to the front if it is behind another tab or folded, and close it if it is already in
front.

**Moving.** Drag a panel by its title bar to another side, or out into a window of its
own. *Reset Panel Layout* puts every panel back in its starting place, folded if they
start so, and keeps the open ones open.

## Overview

View ▸ Panels ▸ Overview shows the whole image small, in the levels, colours and
orientation of the current view, with the area you are looking at outlined.

- **Drag the outline** to pan. Click outside it to go there.
- **The wheel** zooms the image about the centre of the view.
- **Double-click** to fit the whole image.

It works for images on a server too, from their zoomed-out tiles. The panel starts at
the left, under the others; drag it anywhere, or out into a window of its own.

## Cubes

For an image with several planes, a slider appears under the canvas. The levels stay
when you change plane.

## Header

View ▸ Panels ▸ Header (Ctrl+H) shows the header of the HDU or layer shown: FITS
cards, or the attributes of an HDF5 dataset. It opens by itself for an entry that has
no image.
