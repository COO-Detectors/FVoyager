# Regions, trimming and ROIs

**Regions** are areas outlined on the image: sections named in the header,
regions from a ds9 file or Python, and the parts of a CCD. **ROIs** are regions
you draw to measure what is inside.

## ROIs

```{figure} ../images/rois.png
:alt: Three ROIs on an image and the ROIs panel with their statistics

Three ROIs, with their statistics in the ROIs panel below the image.
```

### Drawing

Press **R** (Region ▸ Draw ROI, or the toolbar button) and drag, or Shift+left-drag
at any time. Region ▸ ROI Shape, or the arrow beside the toolbar button, chooses
the shape:

- a **rectangle** is dragged corner to corner, and its edges snap to whole
  pixels;
- a **circle** is dragged from its centre outwards;
- an **ellipse** is dragged by its bounding box.

A circle's or ellipse's centre and radii snap to half pixels. A pixel counts when
its centre is inside.

**To change one,** click it to select it. Drag inside to move it, or drag a handle
to resize it: a rectangle's edges and corners, a circle's rim, or the ends of an
ellipse's axes. The handles of an ellipse's first axis also turn it. Esc cancels a
drag; Delete removes the ROI.

Each new ROI gets a colour of its own, which its [histogram](plugins/histogram.md)
has too. After six the colours repeat.

### The ROIs panel

The panel (View ▸ Panels ▸ ROIs, Ctrl+Shift+R) lists each ROI's position, size and
statistics, for the visible layers on the current plane. NaN, infinite and BLANK
pixels are skipped.

| Column | Meaning |
|---|---|
| N | Pixels counted |
| Mean, Median, Min, Max, Sum | As usual |
| Std | The population standard deviation |
| σ MAD | The median absolute deviation × 1.4826: an estimate of the noise that hot pixels and cosmic rays barely move |
| Skew, Kurt | The population skewness and the excess kurtosis, both 0 for Gaussian noise. A positive kurtosis means heavy tails, such as hot pixels |
| Centroid | The centre of the light, *x, y* in pixels |
| σ a × b | How far it spreads along its longest axis and across it, as standard deviations in pixels. For a Gaussian spot, the FWHM is 2.355 times that |
| Angle | The longest axis, in degrees from *x* towards *y* |
| Ellipticity | 1 − b/a: 0 for a round spot |

The last four measure **a star or a spot**: draw the ROI around it, with some
background at the edge. The ROI's outermost pixels give the background and its noise,
and the pixels more than 3σ above that are measured. So the faint outskirts are left
out, and a faint spot comes out a little small. *—* means that nothing stands out, or,
for the angle, that the spot is round.

They follow as you drag an ROI. For ROIs over 4 million pixels, and for images on a
server, they are updated when you let go.

Double-click a name to change its colour. Right-click a row for the rest:

- **Rename, recolour, restyle** (line style, width, fill and opacity), **delete**.
- ***Copy Row* and *Copy All Rows*** put the statistics on the clipboard as
  tab-separated text. ***Export…*** [saves them](exporting-data.md) to a file.
- ***Set Levels from ROI*** sets the [levels](levels.md#levels) from its pixels, by
  the *Auto* method. This happens once: moving the ROI later leaves the levels.
  With levels per layer, only the layers it covers change.
- ***Copy to All Images*** (or *Copy All ROIs to All Images*) puts it on every
  other target at the same place. ROIs of the same name are replaced, after asking
  if they were somewhere else. These are copies: moving one leaves the others.

### What ROIs belong to

ROIs belong to the target they were drawn on. They stay when it shows another HDU,
and go when it is closed, as when another file replaces it.

A few tools need a rectangle: *Show Only*, *Trim Off* and the Overscan panel. For a
circle or ellipse, *Set Levels from ROI* and the FFT use its bounding box.

From Python, `roi.set_style(line_style="dotted", fill=True, opacity=0.3)` sets the
style; see the [Python guide](../python/guide.md).

## Regions

The **Regions** panel (View ▸ Panels ▸ Regions, Ctrl+R) lists the regions of the
image shown. Tick one to outline it on the image.

- **Header sections** are any `*SEC` keywords. DATASEC, BIASSEC and TRIMSEC are
  shown at first. DETSEC, CCDSEC and AMPSEC refer to other coordinates, so they
  start hidden and are drawn dashed; other `*SEC` keywords start hidden too.
- **Sections that cannot be read,** such as numpy-style `[2:4105:1,51:1074:1]`, are
  greyed out. Hover over one for the reason.
- **CCD regions:** when the file's [instrument profile](profiles.md) knows how the
  CCD was read out, its image area, prescans and overscans are listed too (see
  [CCD Regions](plugins/ccd-regions.md)).

**Right-click a row** for:

- *Show all* and *Hide all*.
- *Colour…* (or double-click), *Line Style*, *Line Width* and *Fill* with an
  *Opacity*. *Default Style* undoes them.
- *Convert “…” to ROI*, to measure it. In a mosaic a row holds one section for each
  layer, and each becomes an ROI (`DATASEC_1`, `DATASEC_2`, …). Dashed sections are
  converted where they are drawn.
- *Show Only “…”* and *Trim Off “…”*: see [Trimming](#trimming).

What is ticked, and the styles, are kept by name when you switch HDUs.

## Layer outlines

In a mosaic, tick the Regions panel's **Layers** row to outline every layer, with
its name in the middle, and see which file and HDU each part of the image comes
from.

- **The label** is the layer's name, as in the Layers panel, or a shorter one: from
  an [instrument profile's `[labels]`](profiles.md#labels-short-names-for-the-layers),
  such as `5E` for output E of detector 5, or from Python
  (`show(..., labels={...})`).
- The outlines go round the pixels shown, so they follow trimming, turns and hidden
  layers. A label is left out when its layer is too small on screen.
- Like any row it can be given a colour, line style and fill, and *Export Regions…*
  saves it. It cannot trim the image.

## Trimming

Trimming hides part of the image, such as the overscan. Right-click a row of the
Regions panel:

- ***Show Only “…”*** shows just that region, for example DATASEC.
- ***Trim Off “…”*** cuts it off the edge of the image, for example BIASSEC. A region
  in the middle cannot be cut off.
- ***Undo Trimming*** undoes everything. Choosing an item again undoes that one.

Steps add up: trim off BIASSEC, then a prescan. *Show Only* starts afresh. Trimmed
rows are marked in the panel. In a mosaic, every layer is trimmed by its own
section. ROIs work too; an image showing only an ROI follows it as you move it.
Regions in other coordinates (dashed) cannot be used, except DETSEC in a mosaic
placed by it.

**Trimming only hides pixels.** The cursor, statistics, FFT and histogram of the
whole image leave them out, but the data still hold them, and the Overscan panel
still uses them. It is kept while you switch HDUs, mosaics and targets, for example
to the overscan-corrected image.

## Region files (ds9)

**Region ▸ Import Regions…** adds the regions of a ds9 region file (`.reg`)
to the image shown, and **Region ▸ Export Regions…** saves the regions
shown in the Regions panel (header sections, ROIs and added regions; not
the ones you have hidden), and the [cut lines](plugins/cut-lines.md) on it, as one. **Region ▸ Remove Added Regions** takes
off what was imported, and regions added from Python.

- **Shapes:** circle, ellipse, box (turned or not), polygon, point (ds9's
  point types and sizes), line (with arrowheads), vector and text.
  Annuli, pandas, rulers, compasses, segments and composite
  regions are skipped, and the lines skipped are listed when the import
  is done.
- **Cut lines** are written as ds9's `projection`, with their name, colour and width,
  and a file's projections become cut lines. ds9 measures a projection's width to one
  side of its line, where FVoyager's is centred, so the line is shifted by half the
  width in the file: ds9 then averages the same pixels. The mean or median, *Every
  layer* and which targets a line is measured on are not in the file.
- **As an ROI:** a rectangle, circle or ellipse can be made an ROI with
  *Convert “…” to ROI*. A box turned by a multiple of 90°, as many files have,
  counts as a rectangle.
- **Properties:** `text` becomes the region's label (a region without
  one is named after its `tag`, or its shape, with no label); `color`,
  `width`, `dash`, `fill`, `font` (text size), `textangle`, `point`,
  `line` and `vector` are kept. ds9 has one dash pattern, so dotted
  outlines come back dashed.
- **Pixel coordinates:** `image` is the image's own pixels counted from 1, as
  in ds9; in a mosaic it is the mosaic's pixels counted from 1.
  `physical` goes through the header's `LTM`/`LTV` keywords when there
  are any, else it is `image`.
- **Sky coordinates** (`fk5`, `icrs`, `fk4`, `galactic`, `ecliptic`, `wcs`) go
  through the header's WCS, in sexagesimal or degrees, with sizes in `"`, `'` or
  degrees. This works only when the file's sky system is the header's own (`fk5`
  and `icrs` count as one): FVoyager does not convert between sky systems.
- **Exporting** asks whether to write image pixels or, if the header has
  a sky WCS, its sky system, in degrees with sizes in arcseconds.
