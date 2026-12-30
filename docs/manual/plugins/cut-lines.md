# Cut lines

A cut line plots the pixel values along a line drawn on the image. Press **L**
(Tools ▸ Draw Cut Line) and drag to draw one; hold **Ctrl** to keep it horizontal or
vertical. Its ends snap to pixel centres.

```{figure} ../../images/cut-lines.png
:alt: A cut line repeated on four amplifiers, and their profiles

One line drawn on an amplifier and repeated on the three others with *Every layer*,
each with a colour of its own.
```

The **Cut Lines** panel (View ▸ Panels ▸ Cut Lines, **Ctrl+Shift+L**) opens with the
first line and plots all of them. Hover over the plot to mark the matching point on
every line. A curve has a gap where the image has no data.

- **Move a line:** click it to select it, then drag an end, or the line to shift it.
  Ctrl constrains these too. Delete removes it; *Delete All* removes every line.
- **Width** averages an odd number of pixels across the line, shown as a dashed band,
  by their *Mean* or *Median*.
- **The list** has a checkbox to show each line on the *Image* and one for the *Plot*.
  Double-click a name to change its colour on both. Shift+click or Ctrl+click selects
  several lines, to change or delete them together (see
  [Selecting curves](index.md#selecting-curves)).
- **Copy** puts the profiles plotted on the clipboard as text; **Export…**
  [saves them](../exporting-data.md).

Lines are [remembered](../keep-view-and-memory.md#memory) with the file they are drawn
on, and come back when you open it again. A line kept to targets is remembered with
the one shown when you last changed it, and comes back following the view.

**Region ▸ Export Regions…** writes them too, as ds9's *projection* regions, and
importing such a file draws them again: see [Region files](../regions-and-rois.md#region-files-ds9).

## Distance or image axis

*Plot against* sets what the profiles are plotted against, for every line:

- **Distance** (at first): from the line's start, so a line drawn from right
  to left is plotted the other way round from one drawn left to right. An
  arrowhead on the image shows which way each line runs. (A line too short on
  screen has none.)
- **Image axis:** x or y as the axes beside the image show it, whichever
  the line runs along most: pixels, or the image's own coordinates, such
  as an autocorrelation's lag, negative to positive, or a spatial
  frequency. *View ▸ Axes ▸ Pixels* gives pixels for every image, and an
  image whose axes stay in pixels, as with sky coordinates, is plotted in
  pixels. A line kept to several targets uses each one's own axes.

Against the image axis it makes no difference which way a line was drawn, so there
are no arrowheads. Some things to know:

- A slanted line covers less of x or y than its length, so features on it look
  narrower than against *Distance*, by up to 30 % at 45°.
- Lines along x and lines along y share the axis, and its title names both.
- Copies made with *Every layer* are each at their own place in the mosaic; use *Distance* to
  lay them over one another.

*Copy*, *Export…* and the mark on the image follow this choice. The Plot and
FFT panels and Python always use the distance.

## Which image a line is measured on

A line follows the view at first: it stays when another image is shown and is
measured on that one. To keep a line on an image, or to compare several, such
as an image before and after overscan correction, select the line and tick the
targets in *On: …* above the plot. It then has one curve for each, whatever
the view shows. The list's *Measured On* column names the target of every
curve; it is in italics for a line that follows the view.

- **The same pixels:** the line is at the same pixel coordinates in every
  target. Nothing is matched up, so if one image is turned or its pixels are
  numbered differently, the line lies on another part of it.
- **On the image,** a line is drawn only in views that show a target it is
  measured on. With several views, one that follows the view is drawn in the
  current view and in others showing the same target.
- **Moving the line** measures it again on all its targets, and new pixels in
  a target change its curve, even if no view shows it.
- **A closed target** leaves its last curve, marked *(closed)*. Untick it in
  *On: …* to take the curve off.
- Tick *What the view shows* to have the line follow the view again. With
  *Every layer*, the line is repeated on the layers of each target.

## The same line on every amplifier

Tick *Every layer* to repeat the selected line on every other visible layer
of a mosaic, for example on each amplifier. Moving, widening or hiding the
line does the same to its copies. The box is greyed out when the image has
only one visible layer, such as one HDU shown by itself; **Ctrl+M** shows
all of a file's HDUs as a mosaic, and [Split Image](split.md) splits an
image that holds several outputs. Draw the line within one amplifier: it
belongs to the one under its middle, and its curve stops at that one's edge.

- **Colour:** the copies have the line's colour. Tick *Colour by layer* to
  give each layer a colour of its own.
- **The same place** is counted from the first pixel each layer read out,
  so a copy is mirrored where the readout is, and prescans and overscans line
  up in the plot against *Distance*. The readout order comes from the
  [instrument profile](../profiles.md), Split Image or the Archon plugin. A layer
  without one is counted from its pixel (0, 0), as if stored in the order it
  was read.
- **Each line reads only its own layer.** Where it runs off that, its curve
  has a gap, also if another layer lies there.
- **In the list,** a line opens to show its copies by layer. Untick *Plot* to
  leave one out; pick one to have its curve stand out and see its position;
  pick the line to have it stand out with all its copies.
  *Delete* on copies alone only unticks them. The
  layer the line was drawn on is named below the plot.
- **On the image,** drag the line you drew; clicking a copy selects it.
  Hovering the plot marks the point on all those plotted.
- Right-click ▸ *Make Separate Lines* turns the copies into ordinary lines,
  to move each by itself. They get different colours.
