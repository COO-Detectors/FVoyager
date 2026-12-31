# Using FVoyager from Python

The `fvoyager` package shows numpy arrays in a running viewer and reads data, regions
and events back. The [API reference](api.md) lists every class and method.

```bash
pip install ./python          # numpy, pyzmq, protobuf
```

## The quick interface

For getting arrays to and from a console, a handful of functions work on
the package itself, the way matplotlib's `pyplot` works on a current
figure:

```python
import numpy as np
import fvoyager as fv

fv.show(a)                         # into the viewer as target "image"
fv.show(a, start=True)             # the same, starting a viewer if none runs
fv.show(b, "dark")                 # as "dark"; a later fv.show(c) updates "dark"
img = fv.get()                     # what the current view shows, as numpy
dark = fv.get("dark")
name = fv.open("/data/flat1.fits") # a file into the viewer, shown; returns its name
fv.open("/data/flat1.fits[AMPE]")  # one entry, as ds9 takes it ([2], [/entry/data])
fv.header()["EXPTIME"]             # header records, without the pixels; h.get(), "KEY" in h
fv.levels(0, 1000)                 # or fv.levels("zscale"), name=, stretch=, colormap=
fv.rois(); cut = fv.roi().data()   # the ROIs; the pixels of the last one drawn
fv.wait_for_roi().stats()          # waits until you have drawn or moved one
c = fv.cut_line(); c.value         # the selected cut line, and its profile
fv.targets(); fv.close("dark")
```

- The first call connects to the viewer most recently started on this
  machine. A headless `fvoyager-server` has no screen to show anything
  on, so these functions use one only after `fv.connect("NAME")`. With no
  viewer running, `start=True` starts one (the
  `fvoyager` program on `PATH`, or the one `$FVOYAGER` names; or pass
  its path as `start="/path/to/fvoyager"`), waits until it answers and
  leaves it running after Python exits. `fv.start()` does the same
  without showing anything.
- `fv.get()`, `fv.header()` and `fv.roi().data()` return a **{layer name: …}
  dict** for a mosaic (several layers, such as a file opened as all its
  HDUs), not one array; pass `layer=` to `header()` for one layer.
- `fv.connect(...)` returns a full `Viewer` and makes it the current one,
  and `fv.viewer()` hands over the current one, so the two styles mix.
  `fv.use(v)` switches to another viewer.
- **After a restart** of the viewer, these functions connect to it again. One you picked, as
  with `fv.connect("NAME")`, is never exchanged for another: they raise
  `ConnectionError` until it runs again or you call `fv.connect()`.

## The full interface

Everything else goes through a `Viewer`, and the targets it shows:

```python
v = fv.connect()                           # the viewer running on this machine
dark = v.show(np.random.normal(size=(512, 512)), "dark")   # a Target
dark = v.frame("dark")                     # the same one, later
now = v.frame()                            # whatever is on screen, opened files too
v.targets()                                # all of them
```

The sections below go through it by topic. The [API reference](api.md) has every method
with all its arguments.

## Showing images

```python
v.show(a, "dark")                          # new, or new pixels for "dark"
v.show(a, "dark", origin="upper")          # row 0 at the top
v.show({"amp0": a0, "amp1": a1}, "ccd")    # several arrays: a mosaic, in a grid
v.show([a0, a1], "ccd")                    # the same, as layers "0" and "1"
v.show([fv.Layer(a0, "amp0", metadata=[("DETSEC", "[1:1024,1:2048]", "")]),
        fv.Layer(a1, "amp1", metadata=[("DETSEC", "[1025:2048,1:2048]", "")])],
       "ccd")                              # the same, placed by DETSEC
v.show({"ccd5_ampE": a0, "ccd5_ampF": a1}, "fp",
       labels={"ccd5_ampE": "5E", "ccd5_ampF": "5F"})   # short labels in the layer
                                           # outlines; or fv.Layer(..., label="5E")
for frame in camera:                       # live data: newer frames replace
    v.stream(frame, "camera")              # older ones the viewer has not shown
```

- **Arrays** are `(rows, columns)` with row 0 at the **bottom** (the FITS convention,
  like matplotlib's `origin="lower"`). Any integer, float32, float64, complex or bool
  dtype works, in either byte order. Masked pixels of a numpy masked array become NaN, which
  makes an integer image float.
- **Several arrays** in a list or dict are a mosaic; `np.stack()` them for a cube.
  `metadata=` and `origin=` then go for all of them, but a `Layer` has its own.
- **Colour images** are not shown in colour: `np.moveaxis(rgb, -1, 0)` shows each colour as a
  plane.
- **Showing to an existing name** updates it in place, keeping zoom, pan and levels. The
  window shows the target shown last; the **Targets** panel (Ctrl+T) lists them all.

### Levels and colours

```python
dark.set_display(stretch="asinh", colormap="viridis")    # "grey_r": reversed grey
dark.set_display(auto_levels="zscale")       # contrast= sets its contrast
dark.set_display(auto_levels="sigma", sigma=3)           # or "minmax"
dark.set_display(auto_levels="percentile", percent=(1, 99))
dark.set_display(auto_levels="zscale", levels_roi="roi1")   # from that ROI's pixels
dark.set_display(color_contrast=2, color_bias=0.4)       # ds9's contrast and bias
dark.set_contrast_bias()                     # back to 1 and 0.5
v.colormaps()                                # the names colormap= takes
```

### Zoom, pan and planes

```python
now.set_view(center=(512, 300), zoom=4)      # or fit=True
print(now.view())                            # centre, zoom, visible bounds, plane
cube = v.frame("cube")
cube.set_view(plane=10)                      # show plane 10 of a cube
```

Coordinates are 0-based pixels, and `zoom` is screen pixels per image pixel. Values left
out are kept. If the target is not on screen, the view is used when it is next shown.

### Trims, turns and world coordinates

```python
ccd = v.frame("ccd")
ccd.set_trims([("only", "DATASEC")])         # as Show Only; "without" is Trim Off
ccd.orient("flip_h", ["amp1"])               # "flip_v", "left", "right"; all layers if none
ccd.set_world(fv.LinearWorld.at((0, 0), (-61.4, 30.2), 0.015, "mm", ("FX", "FY")))
print(ccd.world().source, ccd.trims(), ccd.orientation())
v.show(data, "raw", trims=[("only", "DATASEC")], world=fv.WorldSettings(alt="B"))
```

These belong to each target and survive `show()` updates. Each call replaces only its own
part and returns the target's `FrameSettings`; `frame_settings()` reads them all back.

- **World coordinates:** `set_world()` takes a `LinearWorld`. `use_header=False` ignores
  the header's WCS, and `alt="B"` picks another of its descriptions.
- **Turns** go by layer name (`"#0"` for a layer without one). `set_turns()` sets them,
  and `reset_orientation()` undoes them.
- **With [Keep View](../manual/keep-view-and-memory.md#keep-view) on,** switching targets
  carries the window's settings along instead. `view().keep_view` and `view().keep_parts`
  tell a script whether that will happen.

## Opening files

```python
t = v.open_file("/data/flat1.fits", name="raw")   # as File ▸ Open as Targets… does
t = v.open_file("/data/flat1.fits", hdu="AMPE")   # one entry: index, EXTNAME or HDF5 path
t = v.open_file("/data/dtu.fits", profile=False)  # as stored, without a profile
t = v.open_file("/data/dtu_1.fits", whole_exposure=True)   # with its exposure's other files
t = v.open_file("tiled://lab.example/run42/ccd")  # from a Tiled server
t = v.open_file("/data/run.fvmosaic")             # a saved mosaic; v.save_mosaic(path) makes one of what is shown
print(t.info())                              # which profile was used, and more
hdus = v.list_hdus("/data/run.h5")           # its entries, in tree order
hdr = v.read_header("/data/run.h5", hdu="/entry/data")
```

- **Paths** are on the viewer's computer. `~` works, but a relative path is taken from the
  viewer's working folder, so pass absolute ones. On a `fvoyager-server`, files have to be
  under its `--root` folders; `v.list_files()` lists those.
- **Folders** open too, if a format plugin reads them as one file (a Zarr array, say).
  In what `v.list_files()` gives, `opens` is true for these.
- **Names:** without `name`, a target is named after the file, without extensions.
  Opening the same file again reads it again.
- **Files opened in the window** are targets too: `v.frame("flat_001")` reads one, and
  `v.targets()` lists it with `source="file:<path>"`.
- **No image:** a file with only tables, or an `hdu` without an image such as an HDF5
  group, gives a target without layers.
- **`profile`** is an [instrument profile's](../manual/profiles.md) id (`"deimos-dtu"`),
  `True` for the best match or `False` for none. Without it, the one chosen for the file
  before is used, else the best match. A viewer remembers the choice with the file; a
  server keeps it while the file is open.
- **`whole_exposure=True`** does what File ▸ *Open Whole Exposure* does: the files in the
  same folder that the profile's [`[group]`](../manual/profiles.md) puts with this one
  open with it as one mosaic, and `info().files` lists them. If there are none, it raises
  an `FVoyagerError` that says why. Opened again without it, a server's target keeps its
  files; a viewer opens the one file. `False` always means the one file.

`list_hdus()` returns an `HduList`. Each entry has `ext_name` (EXTNAME or HDF5 path),
`name` (its last part) and `parent` (the group's index, or `None`). `hdus["/entry"]` finds
one, `hdus.children(entry)` lists what a group holds, and `print(hdus)` shows the tree.
`read_header()` gives `(key, value, comment)` records; without `hdu`, those of entry 0.

## Reading data back

```python
img = v.frame("dark").data()                 # as numpy; {layer: array} for a mosaic
img = cube.data(plane=cube.view().plane)     # just the plane on screen
hdr = v.frame("dark").header()               # header records, without the pixels
```

An image [too large for memory](../manual/opening-data.md#images-too-large-for-memory) is
read in parts. ROI data and statistics, histograms and profiles then read only what they
need. `data()` and `v.math()` read it whole, and raise `FVoyagerError` above the viewer's
*Read whole at most* limit.

These methods of a target need no window. On a `fvoyager-server` they are computed there,
and only the result is sent: `histogram()`, `profile()` (along a line), `area_stats()`,
`raster()`, `psd()`, `autocorrelation()`, `geometry()`, `tiles()` and `pyramid_level()`.

### The picture as shown

```python
plt.imshow(v.export_image())                 # RGBA array of the visible area
v.export_image("ccd.pdf", area="image", colorbar=True, axes=True)
```

`v.show_pixel_values()` turns on [Pixel Values](../manual/canvas.md#pixel-values): zoomed in
far enough, each pixel's value is written on it, also in exports.

`export_image()` draws the image again at any size, as
[File ▸ Export ▸ *Image…*](../manual/canvas.md#exporting-the-image) does. `area` is
"view" or "image"; give `zoom` (file pixels per image pixel), `width` or `height`.
`overlays`, `scale_overlays`, `colorbar`, `axes` and `scale_bar` choose what is drawn. The
file is written on this machine, also over SSH. Without a path, `format` ("png", "jpg",
"tiff", "webp", "pdf") gives the file's bytes.

To save the pixel values instead, with their headers, use
`v.save_data("/data/trimmed.fits")` (or `.h5`), as
[File ▸ Export ▸ *Image Data…*](../manual/opening-data.md#saving-images) does. `trim=False` keeps
the pixels trimmed off. This file is written by the viewer, on its computer.

## ROIs

```python
roi = now.add_roi(100, 149, 200, 239, "star")   # pixels x 100–149, y 200–239
print(roi.pixels, roi.size, roi.bounds)      # (100, 149, 200, 239) (50, 40) edges
print(roi.stats().mean)                      # also count, median, std, mad, mad_std, skew,
                                             # kurtosis, min, max, sum
m = roi.stats().moments                      # of a star or spot: m.x, m.y, m.major, m.minor,
                                             # m.angle, m.ellipticity, m.flux, m.background
cut = roi.data()                             # numpy cut-out ({layer: array} for mosaics)
for r in now.rois():                         # those drawn in the viewer too
    print(r.name, r.pixels)
now.roi("star").move_to(0, 9, 0, 9)          # or .remove(); now.clear_rois()
roi.set_style(color=(255, 170, 0), line_style="dotted", fill=True, opacity=0.3)
ring = now.set_roi(fv.Region.circle("ring", 512, 300, 20.5))   # or Region.ellipse
vals = ring.data()[ring.mask()]              # the pixels inside
```

- **Pixels** are 0-based, from the bottom, and `pixels` is inclusive. `bounds` are pixel
  edges (`x0 - 0.5` … `x1 + 0.5`).
- **An `Roi`** follows the ROI as it is edited in the viewer. `roi.region()` is a copy of its
  geometry and style as they are now.
- **`now.wait_for_roi(timeout=60)`** waits until somebody draws, moves or resizes one, and returns
  it once the mouse button is released. On `v.frame()`, as with `fv.wait_for_roi()`, it can be on
  any target. `TimeoutError` says that nobody did; Ctrl+C stops waiting. Connected to a
  `fvoyager-server`, it waits for an ROI drawn in any viewer that shows the target from there.
- **An existing name** moves that ROI. A new one gets a colour of its own unless you give
  one.
- **Colours,** here and for regions, are a name ("red", "orange", …), `"#ffaa00"`,
  `(r, g, b)` or `(r, g, b, a)`, with values from 0 to 255.
- **Circles and ellipses:** the centre and radii snap to half pixels, and a pixel is inside
  when its centre is. `stats()` counts only those. `data()` is the bounding box's cut-out,
  and `mask()` a bool array of the same rows and columns. Move one with `set_roi`;
  `move_to` is for rectangles.

## Regions

```python
for r in v.frame("ccd").regions():           # header sections and added regions
    print(r.name, r.bounds)
dark.add_regions([                           # ds9's shapes, as annotations
    fv.Region.from_pixels("star", 100, 120, 200, 220),
    fv.Region.vector("hot column", 410, 80, 40, 90),     # an arrow up to (410, 120)
    fv.Region.text("ghost", 600, 700, size=14),
    fv.Region.circle("halo", 520, 300, 25),
    fv.Region.ellipse("trail", 200, 400, 60, 8, angle=30),
    fv.Region.polygon("vignetted", [(0, 0), (80, 0), (0, 80)]),
    fv.Region.point("star", 120, 210, marker="cross"),
    fv.Region.line("cut", 0, 50, 300, 50, arrow_end=True),
    fv.Region.box("tilted", 700, 500, 60, 20, angle=15),
])
v.load_regions("marks.reg")                  # replace=True drops those added before
v.save_regions("out.reg", system="sky")      # or "image": pixels
```

- **Angles** are degrees counter-clockwise from +x. A `vector` runs from a point, for a
  length, towards an angle.
- **Point markers** are "circle", "box", "diamond", "cross", "x", "arrow" and "boxcircle",
  with `size` in screen pixels. A `text`'s size is in points.
- **As an ROI:** `set_roi` takes an unrotated rectangle, a circle or an ellipse, and
  refuses the others.
- **Read back,** `shape`, `cx`, `cy`, `rx`, `ry`, `angle` and `points` give the geometry,
  and `bounds` the bounding box (for a turned box, that of the box before it is turned).
  `region.contains(x, y)` tests points, arrays too.
- **Cut lines** are saved with them, as ds9's projections, and drawn again by `load_regions`.
- **ds9 files** are read and written on Python's machine, for what the window shows; see
  [Region files](../manual/regions-and-rois.md#region-files-ds9) for what is supported.
  `save_regions()` without a path returns the text. What cannot be read or written comes
  as a `fv.RegionFileWarning`.

## Image Math

```python
v.math("flat1 - flat2")                      # a new target, shown
v.math("(A - B) / 2", "half", A="flat1", B="flat2")   # labels for the inputs
v.math("raw - mean(raw, axis=1)")            # each row's mean removed
v.math("flat1 / flat1.EXPTIME")              # a header value
v.math("exp['AMPF'] - exp['AMPE']")          # layers of a mosaic, by name or label
v.math("raw - dark", "clean", recompute=True)   # again whenever an input changes
v.check_math("flat1 - flat3")                # checks it, without computing it
```

The expressions are those of the manual's [Image Math](../manual/image-math.md) page. This
works on a viewer and on a `fvoyager-server`.

- **Inputs** are target names, opened files included; put `` `backquotes` `` round any that
  are not plain words. Use `bindings={...}` for labels that clash with the method's own
  parameters.
- **The result** is float32 (`float64=True` for float64) and named `math (<first input>)`
  unless you name it. A target of that name is replaced, but never one of the inputs. It
  takes the first mosaic input's placement, trims, turns, world coordinates and ROIs, so
  `t.rois()[0].stats()` measures it at once.
- **`recompute=True`** follows the inputs: every `v.show(frame, "raw")` then computes
  `clean` again. It stops when an input is closed.
- **Problems:** layers left out come as a `MathWarning`; errors raise `FVoyagerError`, with
  the place marked under the expression.

## The analysis panels

These use the viewer's panels, and show their result there. They take the panel's settings
as arguments, and what you leave out stays as it is in the panel.

```python
h = v.histogram(source="star", bins=100)     # plt.stairs(h.counts, h.edges) plots it
s = v.fft(source="star", window="hann")      # s.values, s.fx, s.fy, s.magnitude, s.phase
p = v.psd(source="star", method="welch", segment=128)   # p.density, p.fx, p.fy, p.variance
a = v.autocorrelation(source="star")         # a.correlation against a.lag_x, a.lag_y
o = v.overscan(method="polynomial", order=3)
t = v.table(["RA", "DEC"], stop=1000)        # columns of the table shown
```

**If nothing can be computed,** such as with no image or an area that is too large, the
first five do not raise: the arrays are empty and `.error` says why.

### Histogram

`v.histogram()` returns the histogram selected in the
[Histogram panel](../manual/plugins/histogram.md), for the image and plane the window shows,
or for the target it is kept to (`h.target`).

| Setting | Values |
|---|---|
| `source` | "image", "view", an ROI's name or "layer:" and a layer's name |
| `per_layer` | `True` lists and plots a histogram of each visible layer |
| `bins` | A count, or a rule: "auto" (or "fd"), "scott", "doane", "entropy", "sturges", "rice", "sqrt", "integer" |
| `bin_width` | Bins of a fixed width |
| `entropy_m` | M of the entropy rule, 1–10 |
| `range`, `low`, `high` | "data", "levels" or "manual", and the manual range |
| `log`, `cumulative`, `density`, `same_bins` | As in the panel |

`h.counts` are always counts, and `h.densities` the densities. `h.bin_rule`,
`h.bin_width` and `h.widened` tell the bins used; `h.below`, `h.above` and `h.total` count
the pixels outside the range and all of them.

**Fitting:** for example, the read noise in ADU from a bias frame:

```python
v.histogram(fit="gauss", fit_range=(950, 1050)).fit["sigma"]
```

| Setting | Values |
|---|---|
| `fit` | A model from `v.fit_models()`; `True` fits again, `False` or `None` removes the fit |
| `fit_range` | `(low, high)`, "levels" or `None` for every bin |
| `params` | `{name: start value}`, or `{name: {"value", "fixed", "min", "max"}}` |
| `statistic` | "poisson" or "least_squares" |
| `integrate`, `auto_refit` | As in the Fit dialog |

`h.fit` is a `HistogramFit`: `h.fit["sigma"]`, `.errors`, `.fixed`, `.derived` (such as the
FWHM), `.covariance`, `.reduced` (the statistic per degree of freedom), `.converged`, and
the curve `.x`, `.y` in counts per bin. `h.fit_error` says why a fit failed.

**Several peaks:** `fits=` gives a histogram several fits, by name. It takes the place of
`fit`, `fit_range`, `params`, `statistic` and `integrate`:

```python
h = v.histogram(fits={"Ka": {"model": "gauss", "range": (1580, 1660)},
                      "Kb": {"model": "gauss", "range": (1750, 1830)}})
h.fits["Kb"]["mu"] - h.fits["Ka"]["mu"]
```

Each has a "model", "range", "params", "statistic" and "integrate", or is just a model's
name. `h.fits` has the fits made and `h.fit_errors` why others failed, both by name.
They replace the list in the Fit dialog; `fits=None` goes back to a single fit.

**Several histograms at once:** `v.fit_histograms(model)` fits every histogram plotted, as *Fit All*
does. For the read noise of every amplifier of a bias frame:

```python
v.histogram(per_layer=True)
for f in v.fit_histograms("gauss"):
    print(f.name, f.fit["sigma"] if f.fit else f.error)
```

It takes the settings of `v.histogram()` too, and returns a list of `ListedFit`: `.source`,
`.name`, `.target`, `.total` (pixels), `.fit`, `.fit_name` (which of several fits) and `.error`. The whole image is among them if
it is ticked in the panel.

### FFT, power spectral density, autocorrelation

- **`source`** is "image", "view", an ROI's name, "cutline:cut1", "histogram", "table" (the
  Table panel's current column) or "overscan:profile".
- **`fft()`** returns a `Spectrum`: complex `values`, not normalised, with zero frequency at
  index `n // 2`. `fx` and `fy` are in cycles per pixel; 1-D data has `frequency` instead.
  `window` is "none", "hann" or "hamming"; `subtract_mean` and `form` ("polar" or
  "cartesian") are as in the panel.
- **`psd()`** returns a `PowerSpectrum`. Its `density` is two-sided, in data units² per unit
  of frequency, so that its integral, `variance`, is the variance of the data.
- **`autocorrelation()`** returns an `Autocorrelation`: the `covariance` in data units², and
  `correlation`, the same divided by its value at lag 0, against `lag_x` and `lag_y`, or
  `lag` in 1-D.
- **Averaging,** for both: `method` ("periodogram" or "welch"), `average` ("mean" or
  "median"), `segment` (samples along each axis, 256) and `overlap` (0 to 0.95).

The manual's [FFT page](../manual/plugins/fft.md) explains them. `Target.psd(area, ...)` and
`Target.autocorrelation(area, ...)` do the same without the panel.

### Overscan

`v.overscan()` returns an `Overscan` with an `OverscanLayer` for each layer: the corrected
`image`; the profile, `lines`, `measured` and `rejected`; the `model` subtracted (`bias()`
gives it for every pixel); and `level`, `rms` and Chebyshev `coefficients`.

| Setting | Values |
|---|---|
| `region` | "auto", a header keyword, a CCD region such as "serial overscan", or an ROI's name |
| `method` | "constant", "line" or "polynomial" (with `order` and `clip_sigma`) |
| `statistic` | "median" or "mean" |
| `axis` | "auto", "rows" or "columns" |
| `skip` | Overscan columns or rows to ignore next to the data |

`v.show_overscan(...)` also shows the corrected image and the panel.

### Fitting curves to points

`v.fit_curve(x, y, model)` fits a function to any arrays, on a viewer or a server, and
changes nothing there. Counts in a histogram's bins are better fitted with
`v.histogram(fit=...)`.

```python
v.fit_curve(x, y).values                              # a straight line: {"a": ..., "b": ...}
v.fit_curve(x, y, "gauss", yerr=0.1)["sigma"]
f = v.fit_curve(x, y, "a + b*exp(-x/tau)", params={"tau": 5})
plt.plot(x, y, "."); plt.plot(f.x, f.y)
```

**The model** is one of the ready-made ones, or a formula:

| Model | Formula |
|---|---|
| `line`, `quadratic`, `cubic` | `a + b*x`, `+ c*x**2`, `+ d*x**3` |
| `exponential` | `a*exp(-x/tau) + b`; `tau` below 0 is growth |
| `power` | `a*x**n` |
| `gauss` | `a*exp(-0.5*((x - mu)/sigma)**2) + b` |
| `lorentz` | `a/(1 + ((x - x0)/gamma)**2) + b` |
| `edge` | A step blurred by a Gaussian: `a*erf((x - mu)/(sqrt(2)*sigma))/2 + b` |

`v.curve_models()` lists them with their parameters. A formula has the functions and
spelling of [Image Math](../manual/image-math.md), and every name in it but `x` is a
parameter. The parameters it is linear in, such as `a` and `b` above, need no start values.
The others start at 1 unless `params` says otherwise, which may be too far off.

| Setting | Values |
|---|---|
| `yerr`, `xerr` | Each point's standard deviation, or one for all; `xerr` needs `yerr` |
| `range` | `(low, high)` of x; `None` for no limit |
| `params` | `{name: start value}`, or `{name: {"value", "fixed", "min", "max"}}` |
| `robust` | `True` lets points far from the curve count for less |

**The result** is a `CurveFit`: `f["tau"]`, `.errors`, `.covariance`, `.derived` (such as the
FWHM), `.converged`, `.message`, the curve `.x`, `.y`, and `.fitted` at your own x, so
`y - f.fitted` are the residuals.

- **With `yerr`,** the parameters' errors follow from it, and `.reduced` (χ² per degree of
  freedom) should be near 1.
- **Without it,** they come from the points' scatter about the curve (`.scatter`), which
  takes the model to be right. `.chi_square` and `.reduced` are then NaN.
- **An error of NaN** means the points do not determine that parameter; `.message` names it.

### Other panels

- **Tables:** `v.table()`, `v.table_info()` and `v.show_table()`; see
  [Table](../manual/plugins/table.md). `v.tables()` lists the tables plugins offer, which
  these take as `source=`: `v.table(source=v.tables()[0].id)`.
- **CCD layout:** `v.ccd_regions()`; see [CCD Regions](../manual/plugins/ccd-regions.md).
- **Several outputs in one image:** `v.split_image(columns=32, x_order="alternate",
  y_order="forward")`; see [Split Image](../manual/plugins/split.md).
- **Archon frames:** `v.archon()` and `v.archon_split()`; see
  [Archon](../manual/plugins/archon.md).
- **Cut lines:** `v.cut_lines()` returns the lines drawn, and `v.cut_line("cut1")` one of them (the
  selected one without a name). Plot `c.value` against `c.distance`; `c.x`, `c.y`, `c.start`,
  `c.end` and `c.target` say where it is. A line on every layer or on several targets has the other
  profiles in `c.copies`, each with its `layer` and `target`. See
  [Cut lines](../manual/plugins/cut-lines.md).
- **Any other plugin:** `v.plugins()` lists the plugins and the methods `call_plugin()`
  reaches.

## Several views

The window can show [several views](../manual/views.md) at once.

```python
v.new_view("dark")                           # shows a target in a new view, now current
v.show_in("1", "flat")                       # shows one in view "1"
v.show(a, "raw", view="2")                   # view "2" becomes current
v.arrange("tiled", tiling="row")             # or "grid", "column"; v.arrange("tabs")
v.lock(pan="world", levels=True)             # also crosshair, colors, plane, same_target
v.blink(True, interval=0.5)
print(v.views())                             # names, targets, arrangement, locks
```

`set_current_view()`, `rename_view()`, `close_view()` (its target stays) and `detach()` do as
they say. In `lock()`, `pan` is `""`, "pixels" or "world". A `fvoyager-server` has no window,
so these raise `FVoyagerError("unsupported")`.

## Events

```python
s = v.on("updated", lambda e: print(e.target))   # called on a background thread
s.cancel()                                       # no more calls
```

| Event | When |
|---|---|
| "added", "updated", "removed" | A target came, got new pixels, or was closed |
| "displayed" | A target is shown; `view` names the view |
| "settings" | Its trims, turns or world coordinates changed |
| "regions_changed" | Its ROIs or regions changed, by hand or from Python |
| "target_changed" | Anything about a target changed |
| "*" | Every event |

The `kind` of a "regions_changed" event is "regions". Cut lines have no event.

## Several viewers, and other machines

- **Several viewers:** each has a name (`fvoyager`, `fvoyager-2`, … or `--name`), shown in
  its status bar. `fv.list_viewers()` lists them and `fv.connect("fvoyager-2")` picks one.
  Without a name, `fv.connect()` takes the viewer started last, and a `fvoyager-server`
  only when no viewer is running.
- **Another machine:** `fv.connect(ssh="me@desktop")` goes through SSH, with a key-based
  login. Then use `v.open_file()` with an absolute path; `fv.open()` looks for the file on
  Python's machine.
- **Security:** viewers listen only on 127.0.0.1, and every request carries a key from a
  file only you can read, so other users cannot drive your viewer.
- File ▸ Settings ▸ General turns the API off.

## Error reports

The package can tell FVoyager's developers about bugs in it, through
[sentry.io](https://sentry.io). It is off unless you turn it on, and needs the
`reporting` extra, `pip install "fvoyager[reporting]"`:

```python
import fvoyager.reporting

fvoyager.reporting.enable()    # until disable(), or the end of the program
```

or, for every script, the environment variable `FVOYAGER_REPORTS_SEND=yes`
(which does nothing where reports cannot be sent).

Only bugs in this package are reported, once each: not errors in your code, a
missing file, a wrong argument, or an error the viewer answered with
(`FVoyagerError`). A report holds the error's class and message, without what
looks like a file name; the names and line numbers of this package's functions
it passed through; and the versions of fvoyager, Python and the system. It
never holds the values of variables, your source code or the names of your
functions. If your program uses Sentry itself, that is left alone. `enable()`
raises `RuntimeError` in a copy of the package that has nowhere to send reports
(only released ones do); `enable(dsn)` sends them to a Sentry project of your
own. See also [Crash reports](../manual/crash-reports.md).
