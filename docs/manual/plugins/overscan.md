# Overscan

Press **O** (Tools ▸ Overscan). The panel measures the bias in the overscan and subtracts
it from every layer of the image shown.

```{figure} ../../images/overscan.png
:alt: The Overscan panel with a polynomial fitted to the overscan

The overscan level of each row, and the polynomial subtracted.
```

*Show Corrected* shows the result, the target `overscan.corrected`. It is placed like the
original, with BIASSUB and BIASLVL added to its headers. A layer without an overscan is
passed on as it is; the panel says how many were corrected.

**Where the overscan is:**

- **Detected** (at first), for each layer: the header's BIASSEC, else the
  [CCD Regions](ccd-regions.md) panel's *serial overscan*, else another section that looks
  like an overscan. Keywords the file's [instrument profile](../profiles.md) ignores are
  passed over.
- **By name:** a header section or CCD region.
- **An ROI** drawn over it: a rectangle that is not turned.

**What is subtracted:**

| Method | |
|---|---|
| *One value* | One level for the whole layer |
| *Per row/column* | Each row's (or column's) own level |
| *Polynomial* | A Chebyshev fit of the chosen *Degree* to those levels, leaving out rows more than *Clip* robust σ off it |

Each level is the *Median* or *Mean* of the overscan's pixels. *Auto* works per row when
the overscan is taller than wide, else per column.

**Skip** ignores that many overscan columns (or rows) next to the data, where trails from
imperfect charge transfer spill over. The side is taken from DATASEC, else the CCD
Regions panel's *image area*, else the centre of the image, so it is right for amplifiers
read out the other way too.

**The plot** shows the level of each row, the rows rejected and the model subtracted. In a
mosaic, choose the layer above it. The [Plot](plot.md) and [FFT](fft.md) panels can use the
measured profile. With *Auto update* off, press *Update* after a change.
