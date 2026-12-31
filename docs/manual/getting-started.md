# Getting started

## Installing

The packages are on the [releases page](https://github.com/COO-Detectors/FVoyager/releases).

- **Windows:** run the installer (`FVoyager-…-windows-x86_64.exe`), or unpack
  the `.zip` anywhere and start `bin\fvoyager.exe`. The files are not signed,
  so SmartScreen may stop them: choose *More info*, then *Run anyway*.
- **macOS** (Apple silicon, macOS 14 or later): open the `.dmg` and drag
  FVoyager to Applications. The app is not notarized by Apple, so macOS
  refuses to open it the first time. Try once, then go to System Settings ▸
  Privacy & Security, scroll down to the message about FVoyager and press
  *Open Anyway*. Or, in a terminal:

  ```bash
  xattr -dr com.apple.quarantine /Applications/FVoyager.app
  ```

  The programs for the command line are inside the app:
  `/Applications/FVoyager.app/Contents/MacOS/fvoyager` and
  `fvoyager-server` beside it. For Python to start the viewer, set
  `FVOYAGER` to the first path.
- **Linux:** `flatpak install --user FVoyager-…-linux-x86_64.flatpak`, or build it: see
  [Building FVoyager](../BUILDING.md).

## Starting

Start the viewer with a file, or open one from File ▸ Open or by dropping it
on the window:

```bash
fvoyager image.fits
fvoyager --name lab2 image.fits    # a name for Python: fv.connect("lab2")
fvoyager --no-remote image.fits    # a viewer Python cannot connect to
fvoyager --list-plugins            # which plugins load (and why not)
```

`fvoyager --version` prints the version and the libraries it was built
with; `fvoyager --self-test` checks them without opening a window. (On
Windows the terminal's prompt comes back before the output, as `fvoyager` is
a GUI program.)

## A first look

```{figure} ../images/window.png
:alt: The FVoyager window with an image of a galaxy

The main window. Panels are docked at the left (here the list of targets, the
images that are open), the image is in the middle, and the levels, stretch and
colour map are at the right. All pictures in this manual show made-up data.
```

- **Pan and zoom:** left-drag pans, the wheel zooms about the cursor and
  double-click fits the image. See [The canvas and panels](canvas.md).
- **Levels:** drag the yellow lines on the histogram right of the image, or
  press *Auto*. See [Levels and stretch](levels.md).
- **Colour map:** right-click the gradient bar for presets. See
  [Colour maps](colour-maps.md).
- **Several HDUs:** the **HDUs** panel lists them; Ctrl+PgDn and Ctrl+PgUp
  step through them, and Ctrl+M shows them all as one mosaic. See
  [Opening data](opening-data.md).
- **Measure:** press **R** and drag for an ROI with statistics, **L** for a
  cut line, **H** for a histogram. See [Regions, trimming and
  ROIs](regions-and-rois.md) and [Plugins](plugins/index.md).
- **From Python:** `import fvoyager as fv; fv.connect().show(array, "name")`.
  See [Using FVoyager from Python](../python/guide.md).

## Coming from ds9

Much of what ds9 does is here under similar names:

- **Right-drag contrast and bias:** off by default; choose *Right drag:
  Contrast/bias* in the status bar. The numbers are ds9's. See
  [Contrast and bias](levels.md#contrast-and-bias).
- **ZScale** is one of the *Auto* levels methods, with ds9's contrast
  setting. See [Levels and stretch](levels.md#levels).
- **Region files:** Region ▸ *Import Regions…* and *Export Regions…* read
  and write ds9's `.reg` files. See [Region files](regions-and-rois.md#region-files-ds9).
- **Colour maps:** ds9's `.sao` colour map files load from the gradient
  bar's menu. See [Colour maps](colour-maps.md).
- **Mosaics:** Ctrl+M shows a file's HDUs together, placed by DETSEC or an
  [instrument profile](profiles.md), and the Regions panel's *Layers* row
  outlines and labels each one. See [Mosaics](opening-data.md#mosaics).

To build FVoyager yourself, see [Building FVoyager](../BUILDING.md).
