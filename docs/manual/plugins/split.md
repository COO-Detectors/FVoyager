# Split Image

Some detectors have several outputs, and some files keep them all in one image: the
amplifiers of a CCD, or the 32 channels of an infrared detector such as an H2RG. This
panel (Tools ▸ Split Image) makes a layer of each output, so that everything that works by
layer works by output: a [histogram](histogram.md) and a fit for each, a
[cut line](cut-lines.md) across them all, a bias of its own in
[Overscan](overscan.md).

For frames from an Archon controller, use [Archon Taps](archon.md), which reads where the
outputs are from the controller's configuration.

If all of an instrument's files need splitting, an
[instrument profile](../profiles.md#split-several-outputs-in-one-image) can do it as they are opened, without this panel.

## Splitting an image

1. Show the image. In a mosaic, every visible image is split the same way.
2. Set how many outputs there are across and up. While the panel can be seen, they are
   outlined on the image. The image has to divide evenly.
3. Say which way they are read, if you know (below).
4. Press *Split Image*.

The target **split** then has a layer for each output. While you look at it, it follows
any change you make in the panel. Each layer keeps the image's header, without the
sections and size of the whole image. Sky and other world coordinates are kept, adjusted to
the output's pixels; the few kinds that cannot be adjusted, such as some distortions, are
left out. The keywords
`OUTNAME`, `OUTBLOCK`, `OUTFLIPX`, `OUTFLIPY` and `OUTSRC` say where it came from.

- **Data cubes** are split with all their planes.
- **Images on a server** cannot be split yet.

## Which way they are read

Many detectors read neighbouring outputs in opposite directions. *Read in x* and *Read in
y* say which side of its block each output starts from; *Alternating* mirrors every other
one. *Lines run* is the fast direction, along which the pixels of a line are read.

Each layer holds its pixels from the first one read, at its pixel (0, 0). That lets a cut
line on every layer compare the same place in each output. For
[CCD Regions](ccd-regions.md), the readout corner is then *Bottom left* for all of them.

If either is *Not known*, the outputs are split all the same, but the pixel read first is
not recorded.

For an H2RG read through 32 outputs, stored with its channels upright, that is 32 across ×
1 up, *Alternating* in x and *From the bottom* in y. Which side comes first depends on how
the file was written.

## Options

- **Names** of the layers: `{n}` is the output's number, counted along the rows from the
  bottom left; `{column}` and `{row}` are where it is. In a mosaic, each image's name comes
  first.
- **Flip to readout order** shows each output the way it was read, in the same place.
  Otherwise they are shown where they were, so the detector looks as recorded.
- **Show outputs as regions** outlines the outputs on the result too, and lists them in the
  Regions panel.
- **Split again** (on at first) splits an image that was split before, with the same
  options, the first time it is shown after its file is opened. Going back to the image
  shows it unsplit. This needs *Remember how files were shown* in the
  [settings](../settings.md#files).

From Python: `viewer.split_image(columns=32, x_order="alternate", y_order="forward")`.
