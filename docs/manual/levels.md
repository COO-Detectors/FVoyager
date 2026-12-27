# Levels and stretch

The levels are the two values between which the colour map runs; the stretch
is how it is spread between them. Both are set at the right of the image.

```{figure} ../images/levels.png
:alt: The levels histogram, the colour bar and the stretched histogram
:width: 32%

From left to right: the histogram of the pixel values with the levels (yellow
lines), the colour map with its colour stops, and the
[stretched histogram](#stretched-histogram). The stretch and the level buttons
are below.
```

## Levels

**By hand:** drag a yellow line to set the low or high level, or the yellow band
between them to move both.

**Min/Max** uses the range of the data.

**Auto** uses the method chosen from its arrow:

| Method | Levels | Good for |
|---|---|---|
| *Percentiles* | 0.5–99.5 % of the pixels by default; 0.1–99.9 to 5–95 %, or *Custom…* | Most images |
| *ZScale* | As in ds9 and IRAF. *ZScale Contrast…* (0.25) sets its contrast: larger narrows the levels | Sky images with bright stars |
| *σ-clipped* | The median ± 3σ after leaving out outliers. *σ-Clipped Width…* sets the 3 | Bias, dark and flat frames with hot pixels or cosmic rays |

The method is used in every view and whenever levels are set automatically, such
as for a new file or HDU. It is kept between runs, and the button's tooltip
names it.

**Box** (or Tools ▸ *Levels from Box*, **B**) uses only part of the image: drag a
box, and the levels come from the pixels inside, by the *Auto* method. The tool
then turns itself off (Esc cancels). To keep an area for this, right-click an ROI
in the ROIs panel ▸ *Set Levels from ROI*.

**In a mosaic,** all layers share the levels. Tick *Auto levels per layer* in the
Layers panel to give each its own; dragging the yellow lines turns that off
again.

**For an image on a server,** the levels may be set before its full resolution
has arrived. The status bar then says that they came from the overview.

## Stretch and axis

- The box below the histogram chooses the **stretch**: linear, sqrt, log or
  asinh.
- **Log** switches both histograms between logarithmic counts (at first) and
  linear ones. It does not change the image.
- Right-click the value axis ▸ **Scientific notation** for labels like `1.25e4`,
  which keep the axis narrow.

## Window/level drag

With *Right drag: Window/level* in the status bar, right-dragging the
image moves and resizes the levels. Drag left or right to move them
(rightwards raises them, so the image darkens) and up or down to narrow
or widen them (up narrows, for more contrast). Dragging across the
canvas's full width moves them by their own width; its full height
narrows or widens them tenfold. The steps are even in the stretch, so
with a log stretch a drag moves through the faint values as smoothly as
the bright ones. The level markers on the histogram follow the drag
(unless the levels are per layer), and Auto or Box replace the result
as they replace levels set by hand. With per-layer levels, the layer you
press on changes; press outside every layer to change them all.

## Contrast and bias

This is ds9's contrast and bias, for those used to it: the same
right-drag gesture, the same formula and the same numbers (contrast 1
and bias 0.5 change nothing), so values read off ds9's *Colormap
Parameters* dialog give the same colours here, for the same levels and
stretch. It is off by default:
choose *Right drag: Contrast/bias* in the status bar (the choice is kept
between runs).

Right-dragging then changes the colour map's contrast and bias and
leaves the levels alone. Drag left or right to slide the colours along
the values (the bias; rightwards darkens the image, as in ds9) and up or
down to squeeze or widen them (the contrast; up raises it). Contrast
below 1 leaves the colour map's ends unused. Shift makes the drag finer,
Esc puts back the values from before the drag, and a right double-click
resets to 1 and 0.5. Where FVoyager differs from ds9:

- the drag is relative to where you press, so a click without moving
  changes nothing (ds9 sets the values from the pointer's position in the
  window);
- contrast and bias are remembered with each file, like its colour map;
- they can also be set on the histogram (below), and from Python with
  `set_display(color_contrast=…, color_bias=…)` and `set_contrast_bias()`.

### On the histogram

The canvas, its colour bar and the coloured stretched histogram show the
contrast and bias; the gradient bar keeps showing the colour map itself,
for editing. While they aren't 1 and 0.5, the histogram panel also
shows, in cyan (the levels are yellow):

- dashed lines on the data histogram, inside the levels, at the values
  where the colours reach the colour map's ends, with the region between
  them shaded: that is where the colours actually change;
- on the stretched histogram, dashed lines at the same places and
  hatching beyond them, where every pixel gets an end colour; its ▲/▼
  percentages count those pixels too;
- a button beside the stretch selector with the values, e.g.
  `C 1.80  B 0.42`, which resets them to 1 and 0.5 when clicked.

Drag a cyan line to move where the colours reach that end of the map
(the contrast); the other end stays put, and the levels don't change.
Drag inside the shaded region to slide the colours along the values
without changing their spread (the bias), as dragging inside the yellow
band moves the levels. While contrast and bias are 1 and 0.5 the lines
sit on the level edges and are hidden: Shift-drag a level edge to pull
that end of the colours inwards, or Shift-drag inside the band to move
the bias. Shift also grabs a cyan line lying right next to a level
edge, which the edge would otherwise take. Dragging the lines keeps both
ends inside the levels, so it only raises the contrast; use the
right-drag for contrast below 1.

Contrast and bias are part of *Stretch and Colour Map*: a file opened
again comes back with them, and [Keep View](keep-view-and-memory.md)
carries them.

### Contrast/bias or window/level?

With a linear stretch both drags give the same picture; they differ in
what they change:

- Contrast/bias works on the colour table, so a high contrast uses only
  part of it: at contrast 10, about 400 steps span the screen, and fine
  structure in 16- or 32-bit data with wide levels can look banded. The
  window/level drag narrows the levels themselves and doesn't band.
- For values beyond the levels, contrast/bias keeps the colour of the
  levels' ends, while window/level gives them colours of their own.
- Window/level is ordinary levels: the histogram's yellow lines follow
  it, and *Auto* or *Box* replace it. Contrast/bias stays on top of
  whatever the levels are, as in ds9.

## What the levels histogram spans

The value axis scales itself, so that both the pixels and the levels can be
seen: it covers the middle 99 % of the pixels (0.5–99.5 %) and the levels,
with a little room. One hot pixel, or another image's levels, therefore does
not squash the rest into a line.

- Where the levels are much wider than the pixels' values, or lie elsewhere,
  the axis shows the pixels only. *Auto* brings the levels back to them.
- Where the levels are a thin slice of the values, as *ZScale* often gives
  with bright stars, it shows a few widths around the levels.
- Small arrows at the ends tell what lies beyond: `▲ max 65535` for pixels,
  `▲ level 40000` for a level.

It is worked out anew for each image, HDU and target, and when the levels
are moved out of it, but stays put while you drag them within it. Right-click
the histogram and untick *Automatic range* to have the axis span every value;
the choice is kept between runs.

## Zooming the levels histogram

Right-drag on it to zoom the value axis
about the pointer (drag up to zoom in, down to zoom out) for finer level
placement; when you let go it is recomputed with finer bins over the zoomed
range. While zoomed, left-drag outside the level band to pan.
Right-click (without dragging) → *Reset zoom* returns to the automatic
range; so does going to another image.

## Stretched histogram

Right of the gradient bar is a histogram of the
pixel values *after* the levels and stretch, on the same axis as the bar,
so each bin sits beside the colour those pixels get. Changing the stretch
or levels updates it. The *Stretched histogram* checkbox under the stretch
selector shows or hides it.

- **▲/▼** give the percentage of pixels above the high level and below the low
  one.
- **Each bin** is filled with the colour those pixels get. File ▸ Settings ▸
  Display turns that off for a plain fill.
- **Large images** are counted from a sample of about 4 million pixels, and from
  fewer while you drag the levels. To count every pixel, untick File ▸ Settings ▸
  Display ▸ *Use the resolution pyramid*.
