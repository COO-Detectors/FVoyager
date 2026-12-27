# CCD Regions

A CCD image often holds more than light-sensitive pixels: prescans before the image area,
and overscans after it. This panel (Tools ▸ CCD Regions) says where they are when the
header does not, or is wrong.

It adds the *image area*, *serial prescan*, *serial overscan*, *parallel prescan* and
*parallel overscan* to the Regions panel, where they work like header sections (*Show
Only*, *Trim Off*). The [Overscan panel](overscan.md) uses the *serial overscan* and
*image area* when the header has no BIASSEC or DATASEC, or the file's profile ignores
them.

## From an instrument profile

When the file's [instrument profile](../profiles.md) says how it was read out, there is
nothing to do: the regions are listed with *profile* as their source. The panel shows the
profile's values, greyed out. For a layer placed by the profile, only the binning still
comes from the panel.

Untick *Use the instrument profile's readout* to set them by hand, or to have none.

## By hand

Tick *Enable CCD regions* and give:

- the serial and parallel **Prescan**, and the **Image area** (light-sensitive columns ×
  rows), in physical pixels;
- the **Binning** along the image's x and y, by which those are divided;
- the way the **Serial register** runs: along x, or along y for files that store the
  detector transposed;
- the **Readout corner**, where the amplifier is.

Whatever is left of each layer is overscan. The regions have *ccd* as their source. To
hide them but keep them for other panels, untick them in the Regions panel.

**The corner** is given in the image's own pixels, with FITS pixel 1,1 at the bottom left.
In a mosaic, each layer has its own in the table. The table gives it as it appears on the
canvas, so a layer that is flipped or turned shows it moved, and a corner chosen there
means the corner as shown.

## What is remembered

The settings are remembered with each file, and for a split Archon frame, for its taps. A
file without any gets the last ones used. If *Remember how files were shown* is off in the
[settings](../settings.md#files), only the last ones are kept.

From Python: `viewer.ccd_regions(serial_prescan=50, columns=2048, rows=4096,
corner="bottom-right")`.
