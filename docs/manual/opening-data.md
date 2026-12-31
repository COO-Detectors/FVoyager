# Opening data

What FVoyager opens and how: single files, the HDUs or datasets inside them,
mosaics of many HDUs and files, and data that lives on another computer.

## Files

Use File ▸ Open, drag a file onto the window, or name it on the command line.
The first HDU with an image is shown; if there are several, the **HDUs** panel
lists them.

| Files | Notes |
|---|---|
| FITS | Also gzipped and tile-compressed. See [HDUs](#hdus) |
| HDF5, MATLAB `-v7.3` | See [HDF5 and MATLAB](#hdf5-and-matlab) |
| NumPy `.npy` | Look as they do with `fv.show(a)`: the last axis is x, row 0 is at the bottom, further axes are planes. Bool, integer, float32, float64 and complex arrays work; float16, float128 and structured arrays do not |
| Archon GUI `.raw` | Named `name_WxH_N.raw`, as the size is only in the name. Opened as uint16, or uint32 for HDR frames, the same way up as the GUI's FITS files, so the [Archon panel](plugins/archon.md) splits them the same way |
| `.fvmosaic` | A [saved mosaic](#saved-mosaics) of images in other files |
| `tiled://…` | An array or folder on a [Tiled server](#tiled-servers) |
| Others | With a [plugin](plugins/index.md) that reads them. Some of those read a [whole folder](#folders-that-are-one-file) as one file |

### From the command line

```bash
fvoyager flat.fits                 # its default image
fvoyager 'flat.fits[2]'            # one entry, as ds9 and ginga take it: by index,
fvoyager 'flat.fits[AMPE]'         # by EXTNAME,
fvoyager 'run.h5[/entry/data]'     # or by HDF5 path
fvoyager a.fits b.fits             # one target each, the last shown
fvoyager --mosaic *.fits           # all of them as one mosaic
```

- **Quote names with brackets,** as the shell would otherwise read them as a
  pattern. A file whose name really ends in brackets still opens as itself.
  The same `[entry]` works in Python's `open_file()` and `fv.open()`.
- **If a viewer is already running,** the files open there, each as its own
  target, and the command returns at once. Double-clicking files in a file
  manager therefore fills one window. `--name NAME` picks which running viewer
  gets them.
- **To start another viewer instead,** use `--new-window`. `--mosaic` and
  `--no-remote` always start one, and so does any command when the running
  viewer does not [accept connections from Python](settings.md#general).
- **Problems:** a file that does not exist is reported in the terminal; one
  that cannot be read is reported in the viewer's window.

`fvoyager --help` lists the options, and the
[settings](settings.md#configuration-file-variables-and-options) that
`--set KEY=VALUE` and `FVOYAGER_*` variables change.

### Folders that are one file

Some formats, such as Zarr, keep one array in a folder of many small files. With a
[plugin](../developer/format-plugins.md) that reads such a format:

- File ▸ *Open Folder…* appears in the menu.
- You can also drop the folder on the window, name it on the command line, or give it
  to Python's `open_file()`.
- In the **Servers** panel, such a folder is listed like a file: double-click it to
  open it, or expand it for the images inside.

If something inside the folder changes, open it again to see it. A server refuses a
folder with links to files outside the folders it serves.

### Opening a file again

A file that is already open is not opened twice: its target shows what you
asked for instead. With `flat.fits` open, `fvoyager 'flat.fits[AMPE]'`
switches the `flat` target to AMPE. With several entries of one file in one
command, the last one named is shown.

To see two entries of one file at once, right-click the other one in the HDUs
panel ▸ *Show in New View*, or use Image ▸ *Duplicate Target* (Ctrl+Shift+T)
and pick the other entry in the copy. *Open as Targets…*, and dropping files
with *Add to targets*, can also add a second target (`flat (2)`) when the
first one shows another entry.

### While a file loads

Files are read in the background. The status bar says *Loading …*, a ring
turns over the image if it takes more than a moment, and the window stays
usable: you can zoom, pan and click through the ring.

- **A large mosaic** (32 MB of pixels or more) appears with its outlines as
  soon as its headers are read, and fills in layer by layer. The ring then
  counts them ("14 of 60"). The automatic levels follow until every layer is
  there.
- **The last request wins:** press Ctrl+PgDn several times quickly and the
  viewer goes straight to the last HDU. Of several files dropped one after
  another to replace the one shown, the last one stays.
- **A few things still make the window wait:** a file opened from Python with
  `open_file()`, *Show in New View* in the HDUs panel, asking from Python for
  the pixels of a mosaic that is still loading, and the search for an
  exposure's other files (*Open Whole Exposure*).

### Images too large for memory

An image that would take more than 20 % of the computer's memory is not read
whole. It is read in parts from disk as you look at it, and the status bar
says so. Zoomed out, you first see a quick sample, then properly averaged
tiles; zoomed in, only the tiles on screen are read.

| | With an image read in parts |
|---|---|
| Histograms, ROI statistics and cut-outs, cut lines, FFT, Python's `tiles()` and `pyramid_level()` | Work, reading only what they need |
| Python's `data()`, Image Math | Read the image whole, up to 50 % of the memory; beyond that they are refused, saying how big the image is |
| Overscan | Leaves these layers out of its correction |

This works for plain and tile-compressed FITS and for HDF5 datasets, also in
mosaics. Gzipped FITS, MAT-files, `.npy` and Archon frames are always read
whole. Both limits can be changed in the [settings](settings.md#files).

## HDF5 and MATLAB

An HDF5 file is listed in the **HDUs** panel as a tree: the file itself (`/`),
its groups, and the datasets in each. The tooltip gives the full path
(`/entry/data`).

- **Numeric datasets** are images, oriented as `.npy` files are. The Header
  panel lists the type, shape, chunking and compression, then the attributes.
  A numeric `_FillValue` attribute marks pixels without data.
- **Compound datasets and lists of strings** are tables, shown in the
  [Table panel](plugins/table.md).
- **The file, groups and other datasets** have no image. Click one to see its
  attributes in the Header panel. In the **Servers** panel, double-clicking
  one also empties the image view, which then says that it has no image; pick
  a dataset in the HDUs panel to see an image again.
- **Compression filters** outside the HDF5 library (Blosc, LZ4, bitshuffle)
  need the filter plugin and `HDF5_PLUGIN_PATH`.

**MATLAB** MAT-files saved with `-v7.3` are HDF5 inside and open the same way.
Variables look as `imagesc(A)` shows them: columns along x, row 1 at the top.
`logical` arrays are masks. A struct is a group in the tree, with its fields
under it (`/s/field`). `char`, `cell` and sparse variables are listed without
an image. Older MAT-files (v5, v7) are not HDF5 and are refused, with a hint
to save them again with `-v7.3`.

## HDUs

The **HDUs** panel (View ▸ Panels ▸ HDU List, Ctrl+E) opens for files with
several HDUs. It lists each one's EXTNAME, kind, size and pixel type.

- **Show one:** click its row, or use the arrow keys. Ctrl+PgDn and Ctrl+PgUp
  step through those with an image.
- **Without pixels** (tables, empty extensions, HDF5 groups), an HDU shows its
  header and leaves the image as it is.
- **Beside the one shown:** right-click ▸ *Show in New View* shows it in a
  [new view](views.md), as its own target. This does not work for files on a
  server.

Each HDU comes back as you last left it (zoom and pan, levels, colour map,
flips, trims). One not shown before keeps the zoom and pan of an HDU of the
same size, with its own levels. To carry the current settings along instead,
use [Keep View](keep-view-and-memory.md#keep-view). Settings are remembered
under the HDU's name (EXTNAME or HDF5 path) if only one has it, so they
survive a file whose HDUs are renumbered.

## Mosaics

A mosaic shows many HDUs on one canvas, each as a **layer**.

```{figure} ../images/mosaic.png
:alt: Four amplifiers shown as one mosaic, with the Layers panel

Four amplifiers of a CCD as one mosaic. The Layers panel lists them; their
outlines and names come from the *Layers* row of the Regions panel.
```

**To make one:**

- Image ▸ *Show All HDUs as Mosaic* (**Ctrl+M**) shows all image HDUs of the
  file shown; Ctrl+M again goes back to one HDU.
- File ▸ *Open Mosaic…* (Ctrl+Shift+O) takes one or more files. Dropping
  several files on the window does the same.
- File ▸ *Add Files as Layers…* adds files to the one shown.
- File ▸ *Open Whole Exposure* adds the other files of the same exposure,
  found in the file's folder by its
  [profile's `[group]`](profiles.md#group-which-files-belong-together).

**Placement** comes from the file's [instrument profile](profiles.md) if one
matches. Otherwise the DETSEC keywords are used, showing each HDU's DATASEC
and flipping it as needed; files without them are laid out as a grid. The
Layers panel names the layout used.

**The Layers panel** (Ctrl+L) has a checkbox for each layer.

- Select a layer, or click it on the image, to see its header. Double-click it
  to open that HDU by itself. (In a mosaic that is not a file's, such as a
  split Archon frame, double-clicking shows the layer alone.)
- Right-click ▸ *Show Only This Layer* (*Show Only Selected Layers* for
  several) hides the others; *Show All Layers* brings them back. With one
  layer shown, Ctrl+PgDn and Ctrl+PgUp step through the layers.
- A hidden layer's header sections, CCD regions and Archon taps are hidden too.
- Levels are shared by all layers unless *Auto levels per layer* is ticked.

The status bar names the layer under the cursor. To see all their names on the
image, tick the Regions panel's *Layers* row (see
[Layer outlines](regions-and-rois.md#layer-outlines)). Layers from several
files are named by what tells the files apart ("5 AMPE"). Symlinks, such as
those into a git-annex store, keep their own names and folder.

### Saved mosaics

File ▸ *Save Mosaic Layout…* keeps a mosaic for later: a small `.fvmosaic`
file that says which files the layers come from and where each goes. Open it as
any other file, drop it on the window, or name it on the command line.

- **What it keeps:** the layers' placement with your turns and trims, which are
  hidden, their names and labels, world coordinates in a focal plane, and a
  profile's expression for the values. No profile is applied when it is opened,
  so it looks the same if the profile changes later.
- **What it doesn't:** the pixels, which stay in their files, and levels, colour
  map and ROIs. A trim saved in it can't be undone after opening it.
- **Changing it:** open it, turn, trim or hide layers, and save it under the same
  name.
- **Moving it:** files in its folder or below are named relative to it, so move
  or copy them together. Other files are named by their full path. If a file is
  missing, opening it says which.
- **Which images:** those of files opened on this computer, one or several. Images
  sent from Python, results and images on a server can't be saved this way.
- **Adding files** to an open one with *Add Files as Layers…* places all of them
  again, by DETSEC or as a grid.
- **On a server,** it can be opened if all its files are in the folders served.

From Python: `viewer.save_mosaic("/data/run.fvmosaic")`, then
`viewer.open_file("/data/run.fvmosaic")`.

You can also write one by hand, or from a script. Only `file` is needed for each
layer:

```json
{ "format": "fvoyager-mosaic", "version": 1,
  "layers": [
    { "file": "ccd1.fits", "entry": "AMPA", "to_frame": [1, 0, 0, 0, 1, 0] },
    { "file": "ccd1.fits", "entry": "AMPB", "to_frame": [-1, 0, 4095, 0, 1, 0],
      "shown": "[51:2098,1:4096]" }
  ] }
```

| Key | Meaning |
|---|---|
| `file` | The file, relative to the `.fvmosaic` file's folder or a full path |
| `entry`, `hdu` | The image in it, by name or by number from 0. Neither: its default image |
| `to_frame` | `[a, b, tx, c, d, ty]`: pixel (x, y), counted from 0, goes to (a x + b y + tx, c x + d y + ty). Left out: not moved |
| `shown` | The pixels shown, as a FITS section (from 1). Left out: all |
| `name`, `label` | The layer's name, and a short label for its outline |
| `visible` | `false` hides it at first |
| `values` | An expression for its values, such as `"x / 65536"` |

Saved files can also have `output`, `scan`, `ccd` and `ignored_sections` for a
layer, and `layout`, `world` and `use_header_world` for the whole, which carry
over what a profile said. A key FVoyager doesn't know is an error.

## Several files at once: targets

Every image you have open is a **target**, listed in the **Targets** panel
(Ctrl+T). Click one to show it. A file's target has the file's name without
extensions (`flat_001`). Images sent from Python and
[Image Math](image-math.md) results are targets too, so two flats and two
biases, say, can sit side by side while you open other files.

### Adding targets

- **File ▸ Open…** and **Open Mosaic…** replace the file shown in the current
  view, which is closed unless another view shows it. Tick *Open as a new
  target, keeping what is open* in the dialog to add the file instead. The box
  keeps its last state. (To show it, the dialog is Qt's own, not the
  desktop's.)
- **Dropping files** replaces the file shown too, unless the
  [settings](settings.md#files) say *Add to targets*. Hold Ctrl while dropping
  to do the other one.
- **File ▸ Open as Targets…** opens one or more files, each as its own target.
- **Image ▸ Duplicate Target** (Ctrl+Shift+T) adds a copy under a new name,
  leaving the original as it was. The copy keeps the file, so its HDU list and
  Ctrl+M still work.
- **Layers panel ▸ right-click ▸ Add Layer to Targets** makes one layer of a
  mosaic its own target (`flat_001[AMPE]`), and each of several layers one of
  its own. It keeps its place in the mosaic's coordinates, so ROIs still fit.

### Working with targets

- **What a file's target shows:** the HDUs panel lists its entries, Ctrl+M
  switches between the mosaic and one HDU, and *Open Whole Exposure* and *Add
  Files as Layers…* add files to its mosaic.
- **What it keeps:** each entry has its own zoom, levels, colour map, flips and
  trims, [remembered with the file](keep-view-and-memory.md#memory) between
  runs. ROIs and added regions belong to the target: they stay when it
  switches to another entry, and are not kept between runs.
- **Rename…** (right-click) gives a short name such as `flat1`, which is how
  Python (`v.frame("flat1")`) and Image Math (`flat1 - flat2`) know it. The
  tooltip says which file it came from.
- **Close Target** (right-click) frees one. Targets are not opened again in the
  next run.
- **Without an image:** a file with only tables, or an entry without an image
  opened by name (`run.h5[/entry]`), gives a target with an empty canvas, its
  header and its tables. A table in a file on a server shows only its header
  for now.

From Python, `v.open_file("/data/flat1.fits", name="flat1")` does the same as
*Open as Targets…* (see the [Python guide](../python/guide.md)).

## Servers

To look at data on another computer without copying it, run `fvoyager-server`
there and connect your viewer to it. Only the parts of the image you look at
are sent, at the resolution shown.

### Connecting

File ▸ *Connect to Server…* takes a *Host* as `ssh` knows it: `user@host`, or a
name from `~/.ssh/config`, jump hosts included. The login has to work without a
password prompt, with a key or an agent. Leave *Host* empty for this computer.
*Find Servers* lists the servers and viewers running there, and *Connect* opens
the **Servers** panel (View ▸ Panels ▸ Servers).

- **The panel** lists the server's targets and the files under its folders.
  Double-click a target to show it, or a file to open it there. A file with
  several images opens as a mosaic; expand it in the list to open one HDU.
- **Whole exposures:** File ▸ *Open Whole Exposure* works on the server's files
  too. It takes only files under the server's folders, and the HDUs panel lists
  the entries of the file you opened first. *Add Files as Layers…* is only for
  files on your own disk.
- **Shared with others:** the targets are the server's, so scripts and other
  viewers see them too. ROIs, trims, flips and world coordinates are kept in
  step both ways, so an ROI you draw can be used in a notebook connected to the
  server. If two people draw different ROIs with the same name, the server's keeps
  the name and yours gets a new one. Cut lines and added regions stay in your viewer.
- **If the connection drops** (sleep, a network change), the panel shows
  *(reconnecting…)* and the viewer reconnects by itself, also to a server that
  was started again with the same name.
- **Instrument profiles:** files you open are shown by *your* viewer's
  profiles; see [Files on a server](profiles.md#files-on-a-server).
- Several servers can be connected at once.

### Running a server

```bash
fvoyager-server --name lab --root /data    # e.g. in tmux, or with nohup
```

`--root` names a folder whose files may be opened. It can be given more than
once; without it, it is your home folder.

Images larger than 20 % of the computer's memory are
[read in parts](#images-too-large-for-memory) there too, as viewers look at them: a quick
sample shows first and the exact picture follows. A slow read does not hold
up others who use the same server. Smaller images are read whole.

Where FVoyager is not installed, such as a cluster node, copy the **portable
server** there, unpack it and run it from wherever it is. The program is one
file, with the licences of what it is built from beside it, for Linux x86_64
from Ubuntu 22.04, Debian 12 and RHEL 8 on. `fvoyager-server --self-test`
checks that it works on that computer.

Scripts on the server's computer use `fv.connect()` as with a local viewer.

### Server settings

Each option is also a key of `server.toml`, found where the viewer's
`fvoyager.toml` is, and an environment variable `FVOYAGER_SERVER_…`. Which one
wins is as for the
[viewer's settings](settings.md#configuration-file-variables-and-options).

```toml
# ~/.config/fvoyager/server.toml (or /etc/fvoyager/server.toml for everyone)
name = "lab"
roots = ["/data", "/scratch/night1"]
profiles = ["/data/profiles"]    # see below
[files]
open = 32                        # how many files to keep open (--open-files)
memory_mb = 8192                 # and the memory for them (--open-files-memory)
read_in_parts = 20               # read larger images in parts (% of memory; 0: never)
whole_read_limit = 50            # the largest that may still be read whole (% of memory)
```

For one run, `FVOYAGER_SERVER_ROOTS=/data:/scratch` (`;` on Windows) or
`fvoyager-server --set files.memory_mb=8192` do the same.
`fvoyager-server --help` lists the keys; `--print-config` shows the values in
effect and where each came from.

- **Profiles:** the server's own are used only for scripts that open files on
  it directly. They are those installed with it (the portable one has none) and
  those in `~/.local/share/FVoyager/FVoyager/profiles` there, or only the
  folders in `profiles`.
- **Crash reports:** the server sends none unless you turn that on; see
  [Crash reports](crash-reports.md#fvoyager-server).

## Tiled servers

FVoyager opens arrays from a [Tiled](https://blueskyproject.io/tiled) server.

**Connecting:** File ▸ *Connect to Tiled Server…* takes the server's web address,
such as `https://tiled.example.org` or `http://localhost:8000`, and lists its
folders in the **Tiled** panel (View ▸ Panels ▸ Tiled). An address copied from
Tiled's own web page goes straight to that folder or image. Servers you have
connected to are offered again.

**Browsing:**

- Double-click an image to open it, in place of the file shown. Right-click ▸
  *Open as New Target* keeps that one too.
- Double-click a folder to list it. If it is a FITS file, it opens instead, with
  all its images; the arrow beside it lists them.
- Long folders are listed 100 entries at a time: double-click *More…* for the next.
- What FVoyager cannot show, such as a table, is greyed out.
- Right-click ▸ *Copy Address* gives the address to use as below.

**By address,** from the command line or Python:

```bash
fvoyager tiled://lab.example/run42/detector
fvoyager tiled://localhost:8000/run42/detector
```

```python
fv.open("tiled://lab.example/run42/detector")
```

| Address | Connection |
|---|---|
| `tiled://host/…` | Encrypted (HTTPS); not encrypted for a server on your own computer |
| `tiled+http://host:8000/…` | Not encrypted, for a server without HTTPS on another computer |

**Finding the address:** use *Copy Address* in the Tiled panel, or open the array
in Tiled's own web page, copy the address, and put `tiled://` in place of
`https://`. The `/ui/browse/` in it may stay. Characters such as spaces have to
be written as the browser has them (`%20`).

**What opens:**

- **An array** of numbers with two or more dimensions is shown as an image.
  Further dimensions are planes, and so are the colours of a colour picture.
  Its metadata is in the Header panel, a value inside another as
  `sample.name`.
- **A FITS file,** if the server passes on its headers, opens with all its images
  as a mosaic, placed by `DETSEC` and the like. Its HDUs are in the HDUs panel;
  trimming and instrument profiles work as from disk. Keyword comments are
  missing, as Tiled does not send them.
- **Any other folder** shows its first image, and the HDUs panel lists the
  rest, including what is in the folders inside it. Of a very large folder it
  lists the first 1000 entries, and looks into 30 folders at most.

Images above 64 MB are read in parts, as you look at them. Opening an address
again fetches it anew.

**API keys:** if the server needs one, FVoyager's window asks for it. It is
sent to that server only. With *Remember it on this computer* it is kept in
`tiled-keys.json` in your settings folder, which only you can read but is not
encrypted. *Connect to Tiled Server…* also takes the address with a key that
`tiled serve` prints, and forgets the key when you close FVoyager. In a
`tiled://` address a key is refused, as those are shown and remembered.

**Not possible yet:** searching a server (its web page can), tables, signing
in with a facility's login, frames as they are taken, and opening addresses
through `fvoyager-server`.

## Saving images

File ▸ Export ▸ *Image Data…* saves the pixel values of the visible images,
with their headers, as FITS (`.fits`) or HDF5 (`.h5`): a mosaic's trimmed
outputs, an Image Math result, or an image sent from Python. The file name's
ending chooses the format.

- **Which images:** every layer that is not hidden. One image goes into the
  FITS primary HDU; several become extensions named after their layers, and
  open again as the same mosaic if their headers place them. In HDF5 each is
  a dataset, with its header as attributes.
- **Which pixels:** those shown. When some are trimmed off (overscan), a box in
  the dialog lets you save them too. A trimmed image's header loses its
  section keywords (`DATASEC`, `BIASSEC`, …), and its world coordinates move
  with the pixels. `DETSEC` stays if the image was cut to its `DATASEC`.
- **Values:** as FVoyager reads them, in their own number type. An instrument
  profile's correction is included and noted in the header's `HISTORY`. The
  levels, stretch and colours are not part of the data; for a picture, use
  [Export ▸ *Image…*](canvas.md#exporting-the-image).
- **Orientation:** as in the original file. Turns, flips and places on the
  canvas are not saved; [Save Mosaic Layout](#saved-mosaics) keeps those.

FITS cannot hold complex images; save them as HDF5. Characters that are not
plain ASCII become `?` in a FITS header. A file open in FVoyager is never
written over, and if saving fails, a file that was there stays as it was.

Tables, curves and statistics are saved with
[Export ▸ *Data…*](exporting-data.md) instead.

Not possible yet: images on a server, compressed files, and images
too large to read whole (see the memory limits in
[Settings](settings.md)).

From Python: `viewer.save_data("/data/trimmed.fits")`, with `trim=False` for all
pixels.
