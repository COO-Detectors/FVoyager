# Plugins

The analysis tools are plugins: libraries loaded at start-up, each adding a panel,
menu items, canvas tools and methods for Python. These ship with FVoyager.

| Panel | For |
|---|---|
| [Cut Lines](cut-lines.md) (L) | Pixel values along a line |
| [Histogram](histogram.md) (H) | How often each value occurs, and fits to it |
| [FFT](fft.md) (F) | Fourier transform, noise power and autocorrelation |
| [Overscan](overscan.md) (O) | Measuring and subtracting the bias |
| [CCD Regions](ccd-regions.md) | Where the prescans and overscans are |
| [Split Image](split.md) | Splitting an image into the detector's outputs |
| [Archon Taps](archon.md) | Splitting Archon frames into their outputs |
| [Table](table.md) (T) | FITS and HDF5 tables |
| [Plot](plot.md) (P) | Curves from the other panels and from tables, together, and fits of functions to them |
| [SpaceNavigator](spacenav.md) | Panning and zooming with a 6-DoF mouse |

Help ▸ Plugins… lists the plugins found, their versions and
any loading errors.

Plugins of your own go in `~/.local/share/FVoyager/FVoyager/plugins` on Linux
(*Help ▸ Plugins…* names the folder on other systems), which works with an
FVoyager that is shared or that you cannot write to. Folders named in
`FV_PLUGIN_PATH` are searched as well. If two plugins have the same id, one in
`FV_PLUGIN_PATH` comes before yours, and yours before the bundled one. A plugin
has to be rebuilt when FVoyager is updated; until then it is left out, and
the list says why.

A plugin can also add a file format. Those go in the folder `formats` inside any
of the folders above, and `fvoyager-server` reads them from there too (not
the portable one). Such a plugin is loaded when a file needs it; if it cannot
be used, opening one of its files says why. See
[Adding a file format](../../developer/format-plugins.md).

A plugin runs with all your rights, so install only those you trust.

## Zooming the plots

Plots in the plugin panels (cut lines, histogram, FFT, overscan, plot): the
wheel zooms about the mouse, as on the image; hold Ctrl to zoom only the x
axis, Shift only the y axis. Right-drag zooms
about the point you pressed (drag right / up to zoom in on the x / y
axis, left / down to zoom out), left-drag scrolls; double-click, or
right-click without dragging ▸ *Reset Zoom*, shows everything again. A
zoomed plot keeps its range as the data update. Prefer drawing a box?
Right-click ▸ *Rubber-Band Zoom*: then left-drag a box to zoom into it (a
thin box zooms one axis), right-drag scrolls, and right-click ▸ *Zoom
Back* undoes a box. The choice applies to all these plots and is saved.

(selecting-curves)=
## Selecting curves

Beside the plot, the Cut Lines, Histogram and Plot panels list their curves.
Click one to select it; Shift+click and Ctrl+click select several, to change
their colour or delete them together (Delete). A selected curve is drawn
thicker and above the others. To make it plainer still, press *Grey Others*
(also in the plot's right-click menu): every curve that is not selected is
then grey. The choice applies to all three panels and is saved.

*Grey Others* works on the image too: while the Histogram panel can be seen,
the ROIs not selected in its list are drawn in grey, and while the Cut Lines
panel can be seen, the lines not selected are. A panel floating in a window of
its own counts; one that is closed or behind another tab does not. The ROIs
and lines keep their colours for when it is switched off.

```{toctree}
:maxdepth: 1

cut-lines
histogram
fft
overscan
ccd-regions
split
archon
table
plot
spacenav
```
