# Orientation and world coordinates

## Orientation

Image ▸ Orientation turns a single image: *Flip Horizontally*, *Flip
Vertically* or *Rotate 90° Left/Right*. In a mosaic, select layers in the
Layers panel (several with Ctrl or Shift) and right-click for the same choices.
*Reset Orientation* undoes them.

- A layer turns about the lower-left corner of its box, and its header sections
  turn with it. The cursor readout still gives the layer's own pixels.
- The turns are kept for each layer of each HDU, mosaic or target, and are
  [remembered with the file](keep-view-and-memory.md#memory). New pixels in a
  target keep them, and Keep View carries them to other HDUs.

## World coordinates

If the FITS header has a WCS, the cursor readout adds world coordinates: RA and
Dec in sexagesimal, other axes with their units (`FOCX 0.135 mm`). Hover over
the readout to see where they came from.

- **Axes:** when the world coordinates run along the image's axes, such as a
  focal plane in mm, the axes are labelled in world units. View ▸ Axes ▸
  *Pixels* keeps them in pixels.
- **Mosaics** use their layers' WCS only when every layer has one and they agree
  to half a pixel. A mosaic placed by an [instrument profile](profiles.md) has
  the profile's focal-plane coordinates.
- **A bad or inconsistent WCS** is named in the status bar.

A FVoyager built without wcslib reads no WCS from headers.

### Choosing or setting them

Image ▸ *World Coordinates…* offers two choices:

- **Automatic:** the instrument profile's map if there is one, else the header's
  WCS. If the header holds several descriptions, choose one; untick *Use the
  header WCS* to ignore them.
- **Set by hand:** a unit, axis names, the size of a pixel and a reference point,
  for example "frame pixel (0, 0) is at (-61.4, 30.2) mm". *Start from
  Automatic* fills these in for you to change.

A preview shows where each layer lands, with a dot on its first pixel, and
*Apply* tries it on the image. From Python, use `set_world()` (see the
[Python guide](../python/guide.md)).
