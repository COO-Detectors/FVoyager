# Instrument profiles

A profile describes one instrument's files, so that FVoyager can show them properly
without being told each time. It can:

- **place a mosaic:** say where each detector and output sits in the focal plane,
  with coordinates in mm;
- **correct the pixel values** as a file is loaded, with an
  [expression](#values-correct-the-pixel-values) such as `x / 65536`;
- say which [header sections are wrong](#sections-header-sections-to-ignore), give
  layers [short names](#labels-short-names-for-the-layers), and tell which
  [files belong to one exposure](#group-which-files-belong-together);
- give [defaults](#defaults-how-files-start-out): trims, turns and hidden layers used
  the first time an HDU or mosaic is shown. What you change is remembered with the
  file and wins from then on.

## Choosing a profile

The profile that best matches a file's headers and name is used by itself. The Layers
panel names it (*Layout: …*). If it does not fit the file, the DETSEC or grid layout
is used and the status bar says so.

**Image ▸ Profile** lists the profiles that match the file shown, then *Other
Profiles*, *Automatic* and *None*. A choice is remembered with the file. The menu also
has:

- ***Trim to Image Area*** (on at first) shows each output's image area where it sits
  on the focal plane. Untick it to see the outputs whole, with prescans and overscans.
  They are then spread apart so that none overlaps, so there are no mm coordinates.
  This is remembered with the file.
- ***Apply Expression*** (only if the profile has one). Untick it to read the file
  again and see the values as stored. This is not remembered: the next time the file
  is opened, the expression is used again.

While an expression is in use, the status bar shows it at the right ("values:
x / 65536"), and the image's header has a HISTORY card that names it.

The image area, prescans and overscans of each output are listed in the Regions
panel, where the [Overscan panel](plugins/overscan.md) can use them.

## Where profiles are

Profiles are TOML files. FVoyager comes with one, `deimos-dtu` (DEIMOS DTU science
CCDs). Your own go in `~/.local/share/FVoyager/FVoyager/profiles` on Linux (Image ▸
Profile ▸ *Open Profile Folder* opens it anywhere), and `$FV_PROFILE_PATH` can name
more folders.

- Yours replace shipped ones with the same `id`.
- They are read again when you save them, and the mosaic shown is laid out again.
  Image ▸ Profile ▸ *Reload Profiles* does so by hand.
- Those that could not be read are listed under Image ▸ Profile ▸ *Profile Problems*.

## Files on a server

A file opened through a [server](opening-data.md#servers) is shown by
your viewer's profiles too: it sends them along when it opens the file,
so nothing needs installing on the server, and a profile you edit works
everywhere. The status bar names the profile, and the *CCD Regions* and *Overscan* panels
and *Every layer* in Cut Lines work as for a file on your own disk.

Image ▸ Profile works as well, with a few differences:

- Each choice makes the server read the file again. The file is shared:
  **anyone else looking at it on that server sees the change too**.
- A choice lasts while the file is open on the server; it is not
  remembered after that.
- The profiles are in *Other Profiles*, without a list of those that match,
  and *Save Current Settings as Profile…* needs a file on your own disk.

The server can have profiles of its own, for Python scripts that open
files on it directly; see [Servers](opening-data.md#servers).

## Saving the current settings as a profile

Image ▸ Profile ▸ *Save Current Settings as Profile…* writes a profile to
your profile folder from what is shown, and chooses it for the open
file. You give it a name (the id, its file name, follows) and say which
files it is for: the same files as the profile in use, a header keyword
that names the instrument (`INSTRUME`, `INSTR` or `DETECTOR`, if the
file has one), a file-name glob made from the shown file's name, or none
(chosen by hand only). Then tick what it keeps:

- everything else in the profile in use, if it has a layout: that, its detector
  types, header sections, value expression, labels, grouping and world
  coordinates;
- the trims, layer turns and flips, and hidden layers shown, as
  `[defaults]`;
- world coordinates set by hand on a mosaic (Image ▸ World Coordinates…),
  as `[world]`'s `scale` and `offset`.

A preview shows the TOML it will write. Without a profile's layout to
copy, the file ends with a comment listing each image HDU's EXTNAME and
size, as a start on a `[layout]` of your own. Saving over an existing
file asks first.

## Writing a profile

A profile is a TOML file, one per instrument or mode, in your profile
folder (Image ▸ Profile ▸ *Open Profile Folder*). The shipped
`profiles/deimos-dtu.toml` is a complete example. Every section but the
first lines is optional.

Wherever a profile matches text, it uses **globs**: `*` matches any run
of characters, `?` one character, and case is ignored. There are no
regular expressions.

```toml
version = 1                      # required
id = "deimos-dtu"                # default: the file's name; yours replace shipped ones with the same id
name = "DEIMOS DTU (science CCD)"
description = "One science CCD per file"
```

### `[match]`: which files it is for

Every condition given must hold. If several profiles match, the one with the most
specific conditions is used: each `header` keyword and `file` count most, then
`hdus`, then `size`. The status bar says when others match equally well; choose one
in Image ▸ Profile. Without `[match]` a profile is only chosen by hand.

```toml
[match]
header = { INSTR = "DEIMOS_DTU", FPTYPE = "SCI" }   # glob, number or true/false; any header may hold it
file = "DTU_DT-*.fits"           # glob on the file name
hdus = [2, 16]                   # number of image HDUs, or [lowest, highest]
size = [1094, 4124]              # every image HDU's width and height
```

### `[detector_types.<name>]`: a detector design

Written once and used by each detector of that design. Types can also live in their own files,
`detectors/<name>.toml` in a profile folder, and be shared by profiles.

```toml
[detector_types.deimos-sci]
size = [2048, 4104]              # imaging pixels (no prescan or overscan)
pitch_um = 15

[detector_types.deimos-sci.outputs]   # one HDU per output; leave out for one HDU per detector
F = { corner = "bottom-left",  columns = [0, 1023],    serial_prescan = 50 }
E = { corner = "bottom-right", columns = [1024, 2047], serial_prescan = 50 }
```

An output's `corner` is where its amplifier is, in the detector's own
frame; `columns` and `rows` (default: all) are the imaging pixels it
reads; `serial_prescan` and `parallel_prescan` (default 0) come before
them in its HDU. Whatever is left of the HDU is overscan.

`fast_axis` is the axis of the HDU along which successive pixels were
read: `"x"` (the default) or `"y"`. On a CCD that is the direction of the
serial register; on a CMOS detector, along the selected row. The serial
prescan is counted along it and the parallel prescan along the other. Give
it for the detector type, for all its outputs, or for one output.

### `[layout]`: which HDU is which, and where each detector goes

```toml
[layout]
detector = "{DTU_POS}"           # names the detector, from a header keyword
output = "{EXTNAME:AMP*}"        # names the output: the part of EXTNAME that * matches
exclude = ["ARCHON_RAW"]         # EXTNAME globs of HDUs that are not detector outputs
columns_reversed = "TAPLR"       # the HDU stores its lines backwards (prescan last)
rows_reversed = { keyword = "TOP_UP", is = false }   # ... or its rows backwards
pitch_um = 15                    # one frame pixel (default: the types' pitch)

[layout.detectors]               # lower-left corner in mm, and quarter turns anticlockwise
1 = { type = "deimos-sci", x_mm = -63.82, y_mm = 0.24, turns = 2 }
5 = { type = "deimos-sci", x_mm = 33.11, y_mm = -61.8, turns = 0 }
```

- **Templates** (`detector`, `output`, `key`) are text with
  placeholders: `{KEYWORD}` is a header keyword's value (the HDU's own
  header first, then the file's primary header), and `{KEYWORD:GLOB}` is
  the part of it the glob's `*` matches. `key = "{EXTNAME:CCD*_AMP*}"`
  names both the detector and the output at once, from two parts. A
  detector is found by its name in `[layout.detectors]`, or by number
  (`05` is `5`).
- **`columns_reversed` / `rows_reversed`** say an HDU is stored against
  readout order: `true`, `false`, a header keyword holding T or F, or
  `{ keyword, is, default }` (reversed when the keyword equals `is`;
  `default` when it is missing). They can also be given per output.
- **`exclude`** keeps HDUs that are not images of the detector out of the
  mosaic, so they don't affect the view, the levels or the histogram.
  They stay in the HDU list; click one there to see it on its own. (If
  every image in a file is excluded, they are all shown.)
- If any HDU (not excluded) can't be named, or doesn't hold its output's
  pixels, the profile doesn't apply and the DETSEC or grid layout is
  used instead; the status bar says so.

### `[split]`: several outputs in one image

Some files keep all of a detector's outputs in one image: the amplifiers of
a CCD, or the channels of an infrared detector. `[split]` opens such an
image with a layer for each, as the
[Split Image panel](plugins/split.md) would, so histograms, fits, cut lines and
Overscan work per output from the start. The outputs must divide the image evenly.

```toml
[split]
columns = 32                     # outputs across
rows = 1                         # and up; each is 1 if left out
x_order = "alternate"            # the side each is read from: forward (left), backward (right),
y_order = "forward"              #   alternate or alternate_backward; forward in y is from the bottom
fast_axis = "x"                  # or "y": the way the lines run
names = "out{n}"                 # {n} counts along the rows from the bottom left; or {column}, {row}
images = ["SCI*"]                # EXTNAME globs of the images to split; default: every image
```

- Without `x_order` and `y_order` the outputs are split, but the corner
  each is read from is not known.
- The layers are named as `names` says, after the image's own name when
  the file has several ("SCI1 out3"). They are drawn where they were in the image.
- Each layer has a header of its own, with the output's name in `OUTNAME`,
  which `[layout]` and `[labels]` can use. A `[layout]` places the outputs and
  hides their prescans and overscans. The outputs are in readout order, so they need no
  `columns_reversed` or `rows_reversed`:

  ```toml
  [layout]
  detector = "{INSTRUME}"
  output = "{OUTNAME}"           # out1, out2, ... in [detector_types.<name>]
  ```

- Images that `[layout]` leaves out with `exclude` are not split.
- An image that does not divide evenly, or is too large to hold in memory,
  is shown whole, and the status bar says so.
- To see the image whole, choose *None* in Image ▸ Profile.
- A large file is shown once it is read and split, not image by image.

### `[world]`: coordinates

A profile that places detectors gives focal-plane coordinates in mm.

```toml
[world]
names = ["x", "y"]               # axis names
unit = "mm"                      # or "um"
use_header = false               # ignore the header's WCS
```

Or, with or without a layout, a map of your own for mosaics: world =
`scale` × frame pixel + `offset`, per axis, in any `unit`. It is what
*Save Current Settings as Profile* writes for coordinates set by hand.

```toml
[world]
scale = [0.015, 0.015]           # world units per pixel, x and y
offset = [-61.6, 0]
unit = "mm"
```

### `[sections]`: header sections to ignore

Some files have wrong values in the header keywords that describe parts
of the image, such as BIASSEC (the overscan) or DETSEC (the place on the
detector). List them and the viewer leaves them alone in matching files:

```toml
[sections]
ignore = ["DETSEC", "BIASSEC"]
```

They are not listed in the Regions panel or used for trimming, an ignored
DETSEC does not place a mosaic, and the Overscan panel does not detect
its overscan from them. The Header panel still shows the keywords, and
you can still pick one yourself in the Overscan panel.

### `[values]`: correct the pixel values

An expression that every image of a matching file goes through as it is
loaded. `x`, which it has to use, is the value in the file. For example, an Archon
controller's HDR frames hold 32-bit words, 65536 times the 16-bit value,
fraction included:

```toml
[values]
expression = "x / 65536"
```

- The image itself is changed, to float32, before anything else uses it:
  what the cursor, histograms, trims, Overscan, Image Math and Python see
  are the corrected values. The file is not changed.
- The syntax is [Image Math's](image-math.md), but only pixel by pixel:
  numbers, operators and functions such as `sqrt(x)`, `x >> 16` or
  `where(x > 0, x, nan)`; not `mean(x)`, header values or other images.
- It is for every image of the file except those `[layout]` leaves out
  with `exclude`: they are not images of the detector, and stay as
  stored. If some of an instrument's files need no correction, write a
  second profile without the expression, and tell the two apart in
  `[match]`, such as by `BITPIX`.
- The Archon panel can still split a frame corrected this way: it only
  rescales 32-bit integers, so nothing is divided twice, but it does say
  that the frame is not 32-bit.
- If the expression cannot be used, the image is shown as stored and the
  status bar says so in bold; hover over it for the reason.
- Levels remembered for a file from before its expression was added,
  changed or switched off are not used, as they were for other values.
- Images too large to hold in memory are corrected as they are read. They
  are read as float32, so in 32-bit integers the lowest bits are rounded
  before the expression sees them, which can change `x >> 16` by 1.
- Plugins that read the file themselves, such as the Table panel, get
  what is stored.

### `[labels]`: short names for the layers

Layer names are the EXTNAME, after the part of the file name that tells
the files apart when several are shown ("5 AMPE"), which crowds the
canvas when 16 of them are drawn at once. `[labels]` gives each layer a short
label from its headers, drawn in the middle of its outline when the Regions panel's **Layers** row is ticked
(see [Layer outlines](regions-and-rois.md#layer-outlines)). It is a
template, as in `[layout]`: the layer's own header first, then its file's
primary header. A layer whose headers lack a keyword keeps its name.

```toml
[labels]
layer = "{DTU_POS}{EXTNAME:AMP*}"   # DTU_POS = 5, EXTNAME = AMPE: "5E"
```

The labels are used whether or not the profile's `[layout]` placed the
mosaic, so a profile with only `[match]` and `[labels]` is enough.

### `[defaults]`: how files start out

Trims, turns and hidden layers used the first time each HDU or mosaic of
a matching file is shown; what you change afterwards is remembered with
the file instead. Layers are named as in the Layers panel (`5 AMPE`, or
the EXTNAME for one file), with globs; where several patterns match a
layer, the longest wins.

```toml
[defaults]
trims = [{ only = "DATASEC" }, { without = "BIASSEC" }]   # in order, as Show Only / Trim Off
turns = { "*AMPE" = "flip_h", "5 AMPE" = ["left", "flip_v"] }   # flip_h, flip_v, left, right
hidden = ["ARCHON_RAW"]
```

### `[group]`: which files belong together

This is for File ▸ *Open Whole Exposure*. The shown file's folder is searched
for the other files of its exposure: files whose names match `files` (a glob;
default: any FITS file) and whose primary headers agree with the shown file's
on every keyword in `same`. Only the matching files' primary headers are read.
For a file on a [server](opening-data.md#servers), the server does the
searching, by your profiles.

```toml
[group]
files = "DTU_DT-SCI_*.fits"
same = ["SEQNUM"]
```
