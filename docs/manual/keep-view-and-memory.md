# Keep View and memory

How the window carries settings between images while you page through them, and how
a file comes back as you left it.

## Keep View

View ▸ Keep View (Ctrl+K, or the toolbar button) carries the window's settings
along as you page HDUs, step mosaic layers or switch targets, for A/B
comparisons, instead of showing each as you last left it.

View ▸ *Keep View Parts* picks what is carried:

- *View (Centre and Zoom)*, only between images of the same size;
- *Plane*;
- *Levels*;
- *Stretch and Colour Map*, with its contrast and bias;
- *Layers Shown*, *Trims* and *Orientation*, by layer and region name;
- *World Coordinates*.

A part that does not fit the next image is left out, and the status bar says what
was kept. Keep View and its parts are saved between runs.

**Image ▸ Swap with Previous** (Ctrl+B) jumps back to the previous HDU or target;
press it again to flip between the two.

### Each target's own look

Each target has a look of its own: what Keep View carries to it is
only laid over that. Turn Keep View off and the target shown gets its own
look back at once, the others when you go to them. Something you change
yourself while Keep View is on becomes that target's own. A target that had
no look of its own yet, because it is shown for the first time, takes the
one carried to it.

**To compare two targets on very different scales,** turn Keep View off, set
up each one's levels and colours, and flip between them with Ctrl+B.

**To see both with the same colours,** turn it on. Tick just *Levels* and
*Stretch and Colour Map* under *Keep View Parts* if the zoom and the rest should
stay each target's own.

## Memory

A file opened again comes back as you left it. Each HDU, and the mosaic, keeps its
zoom and pan, plane, levels, stretch and colour map (with contrast and bias), layers
shown, trims, flips, world coordinates, [ROIs](regions-and-rois.md) and
[cut lines](plugins/cut-lines.md).

- **ROIs and cut lines** belong to the HDU, or the mosaic, on which you last changed
  them. They come back when it is first shown, unless others are drawn already: those
  stay as you go from one image to the next.
- **If the file has changed** since (another size or modification time), its trims,
  flips, world coordinates, ROIs and cut lines still apply, but the view and levels start afresh. The
  status bar says so.
- **Files are recognised by their path,** so a copy or a moved file starts afresh.
- **Not remembered:** added regions, targets from Python, and files on a server. To
  pass ROIs and cut lines on, save them as a
  [region file](regions-and-rois.md#region-files-ds9).
- Up to 1000 files are kept, each for a year after it was last shown.

File ▸ Settings ▸ Files ▸ *Remember how files were shown* turns this off. Beside it
you can see how many files are remembered, and *Forget All*.
