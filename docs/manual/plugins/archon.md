# Archon

The Archon GUI saves a frame as one image of all the CCD's outputs, with nothing in the
header saying where they are. This panel (Tools ▸ Archon Taps) splits it into one layer for
each tap. For other images that hold several outputs, use [Split Image](split.md).

## Splitting a frame

1. *Open .acf…* of the configuration the frame was taken with, or *Paste…* its [CONFIG]
   lines. The panel lists the taps and the size of frame they make.
2. Show the frame by itself.
3. Press *Split Image*.

The target **archon** then has a layer for each tap, named after it (`AM37L`), with the
tap's details in its header (`ARCHTAP`, `TAPGAIN`, `TAPOFFS`, `TAPBLOCK`, …). Each layer
holds its pixels in readout order, with pixel (0, 0) read first. The layers are placed
where the taps were, so the detectors look as recorded.

A frame whose size does not match the configuration is refused.

**Prescans and overscans:** in [CCD Regions](ccd-regions.md), readout corner *Bottom left*
finds those of every tap. The [Overscan panel](overscan.md) then corrects each one.

## Options

The first three change the split at once while it is shown. With another image shown, they
count from the next split.

- **Flip taps to readout order** shows each tap the way it was read, in the same places.
- **Archon GUI orientation** turns the result upside down, to match the Archon GUI. That
  draws FITS row 1 at the top; ds9, ginga and FVoyager draw it at the bottom. Only the
  placement changes, not the pixels or headers.
- **Rescale HDR** (on at first) divides HDR frames (`SAMPLEMODE` = 1) by 65536, into
  16-bit units as float32. Their 32-bit words are a 16-bit value and a 16-bit fraction.
- **Show taps as regions** outlines every tap. On a frame that is not split, Regions ▸
  *Show Only* then views a single tap.
- **Split again** (on at first) splits a frame that was split before, with the same
  configuration and options, the first time it is shown after the file is opened. The
  panel says so; going back to the raw frame shows it unsplit. This needs *Remember how
  files were shown* in the [settings](../settings.md#files).

## How the configuration is read

Only [CONFIG] is read, as in the Archon GUI; the [MODE_*] sections are camerad's.

- Each `TAPLINEn` gives a channel, which way its lines are read, a gain and an offset.
- A tap is `PIXELCOUNT` × `LINECOUNT` pixels, side by side in tap order.
- With `FRAMEMODE` 2, the first half of the taps is a row starting at FITS row 1, filled
  upwards. The second half is the row above it, filled from the last row down. (The
  Archon's "top" is the start of its buffer, which is FITS row 1.)

From Python: `viewer.archon(acf="deimos.acf", regions=True)` and
`viewer.archon_split()`.
