# Settings and files

File ▸ Settings… (Ctrl+,) has three tabs. Settings are saved between runs,
in a file you can also edit by hand (below). A setting greyed out in the
dialog is set for this run by an environment variable, `--config` or the
command line; its tooltip says which.

## Display

- *Live panning* (on by default) redraws the image while you drag; turn it
  off if panning very large zoomed-out images feels sluggish, and the view is
  moved as a snapshot and redrawn on release instead.
- *Background* is what shows around the image and through NaN / blank pixels:
  a chosen *Colour* (black by default) or the *Colour map's low end* (so
  reversed grey gives a white canvas). It applies to plugin panels such as FFT
  too.
- *Colour the stretched histogram with the colour map* (on by default) fills
  the histogram beside each colour bar with the colours it maps to.
- *Start with the panels folded* (on by default) gives the image the whole
  window at first.
- *Image Pyramid*: *Use the resolution pyramid* (on by default) draws
  zoomed-out images from averaged smaller copies; off, every pixel is drawn and
  counted, which is exact but slow for large images. *Pyramid memory* and
  *Coloured tiles* limit the memory for it.

## Files

- *Dropped files* says what dropping files on the window does: *Open,
  replacing the file shown* (the default; several files become one mosaic) or
  *Add to targets* (each becomes its own target, see [Several files at
  once](opening-data.md#several-files-at-once-targets)); holding Ctrl while
  dropping does the other one.
- *Keep open* (16 files) and *Memory for open files* (1024 MB) say how many
  files stay open after they are read, so that switching HDUs or opening a file
  again does not read it again: this matters for gzipped FITS files, which are
  decompressed whole when opened and held in memory while open (other files
  hold almost nothing). Beyond either limit the least recently used file is
  closed.
- *Read in parts above* (20 % of memory) is the size from which an image is
  read in parts from disk as it is looked at instead of whole, and *Read whole
  at most* (50 %) the largest image that is ever read whole, for Python's
  `data()`, Image Math and plugins that need every pixel (see [Opening
  data](opening-data.md#images-too-large-for-memory)); the line below them gives both in bytes for this
  computer. With *Read in parts above* at 0, images are always read whole.
- *Remember how files were shown* is described under
  [Memory](keep-view-and-memory.md#memory).

## General

- *Accept connections from Python* (on by default) lets scripts and notebooks
  on this computer show images and read data back (see the [Python
  guide](../python/guide.md)).
- *Exchange images with other programs* (off by default) connects to ds9, TOPCAT
  and others through a SAMP hub (see [Other programs](other-programs.md)).
- *Send crash reports* (released packages only) is described under [Crash
  reports](crash-reports.md).

## Configuration file, variables and options

Every setting of the dialog is a key of a [TOML](https://toml.io) file,
`fvoyager.toml`, and can also be given by an environment variable or on
the command line. Later sources win:

1. the defaults;
2. system-wide files, for every user of the computer;
3. your own file, which File ▸ Settings writes;
4. a file given with `--config FILE` (or `$FVOYAGER_CONFIG`);
5. environment variables, `FVOYAGER_` and the key in capitals with dots
   as underscores: `FVOYAGER_PYRAMID_MEMORY_MB=2048`;
6. the command line: `--set pyramid.memory_mb=2048`, or the options
   that have a key, such as `--name`.

| System | System-wide files | Your file |
|---|---|---|
| Linux | `/etc/fvoyager/fvoyager.toml`, then `fvoyager/fvoyager.toml` in each folder of `$XDG_CONFIG_DIRS` (by default `/etc/xdg`) | `~/.config/fvoyager/fvoyager.toml` (`$XDG_CONFIG_HOME`) |
| Windows | `%PROGRAMDATA%\FVoyager\fvoyager.toml` | `%APPDATA%\FVoyager\fvoyager.toml` |
| macOS | `/Library/Application Support/FVoyager/fvoyager.toml` | `~/Library/Application Support/FVoyager/fvoyager.toml` |

An example:

```toml
[canvas]
live_panning = false
background = "colormap"       # or "color", with background_color = "#202020"

[files]
dropped = "targets"           # or "open"
open = 32
memory_mb = 4096

[pyramid]
memory_mb = 2048

[remote]
name = "lab"
```

| Key | Default | Setting |
|---|---|---|
| `canvas.live_panning` | `true` | Live panning |
| `canvas.background` | `"color"` | Background: `"color"` or `"colormap"` (the colour map's low end) |
| `canvas.background_color` | `"#000000"` | The background colour |
| `canvas.colored_histogram` | `true` | Colour the stretched histogram with the colour map |
| `panels.start_folded` | `true` | Start with the panels folded |
| `files.dropped` | `"open"` | Dropped files: `"open"` or `"targets"` |
| `files.open` | `16` | Keep open (files) |
| `files.memory_mb` | `1024` | Memory for open files |
| `files.read_in_parts` | `20` | Read in parts above (% of memory; 0: never). From a Tiled server, also above 64 MB |
| `files.whole_read_limit` | `50` | Read whole at most (% of memory) |
| `files.remember_views` | `true` | Remember how files were shown |
| `pyramid.enabled` | `true` | Use the resolution pyramid |
| `pyramid.memory_mb` | `512` | Pyramid memory |
| `pyramid.colored_tiles_mb` | `256` | Coloured tiles |
| `remote.enabled` | `true` | Accept connections from Python |
| `samp.enabled` | `false` | Exchange images with other programs |
| `reports.send` | `"ask"` | Send crash reports: `"yes"`, `"no"`, or `"ask"` when the viewer next starts |
| `remote.name` | `""` | The viewer's name for `fv.connect("NAME")` (`--name`) |
| `shortcuts.changed` | `[]` | Changed [keyboard shortcuts](#keyboard-shortcuts), e.g. `["view.fit=Ctrl+F"]` |

`fvoyager --help` lists the keys with their variables and the files
read; `fvoyager --print-config` prints the values in effect and where
each came from (its output is itself a valid `fvoyager.toml`).

In a file or a variable, a key that is not known, or a value of the wrong type or
out of range, is skipped with a warning when the viewer starts. On the command line
it is an error, and the viewer does not start.

Saving from the dialog keeps the file's other
keys but not its comments, and leaves out values that are the same as
the system-wide ones, so that later system-wide changes reach you.

(keyboard-shortcuts)=
## Keyboard shortcuts

File ▸ *Keyboard Shortcuts…* lists the menu entries, plugins' included, with
their shortcuts. Search by name or by keys, pick an entry and press the new
keys; *No Shortcut* takes its keys away and *Default* gives it the original
ones back. Changed entries are bold. Keys that another entry has go to the
new one, and the dialog says which entry lost them. Changes apply when you
press OK and are kept for the next time.

- Delete, Esc, Enter, Tab, Space and the arrow keys without Ctrl or Alt
  belong to the image and the panels, and cannot be used.
- Keys held while drawing (Ctrl for a straight cut line, say) cannot be
  changed.
- The *Profile* menu, which depends on the file, and the blink intervals are
  not listed.

In `fvoyager.toml` only the changes are kept, as `NAME=KEYS`; with nothing
after the `=` the entry has no shortcut. The dialog shows an entry's name
when you point at it.

```toml
[shortcuts]
changed = ["view.fit=Ctrl+F", "panel.histogram="]
```

## Where things are kept

On Linux, under `~/.local/share/FVoyager/FVoyager/` (other systems use
their usual application-data folder):

| Folder | What | Open it with |
|---|---|---|
| `colormaps/` | Your own colour maps | Gradient menu ▸ *My Colour Maps* ▸ *Open Colour Map Folder* |
| `profiles/` | Your own instrument profiles | Image ▸ Profile ▸ *Open Profile Folder* |
| `plugins/` | [Your own plugins](plugins/index.md) | (create it yourself; Help ▸ *Plugins…* gives its full path) |
| `views/` | How each file was shown, and plugins' memory of it | (*Forget All* in Settings empties it) |

The settings are in `fvoyager.toml` (above). The window layout, plugins'
settings and other state the viewer keeps for itself are kept with the
other settings of the system (on Linux, under `~/.config/FVoyager/`).

Environment variables:

| Variable | Use |
|---|---|
| `FVOYAGER_*` | Settings, as above (`fvoyager --help` lists them) |
| `FVOYAGER_SERVER_*` | Settings of [`fvoyager-server`](opening-data.md#server-settings) |
| `FVOYAGER_CONFIG` | A configuration file read after yours |
| `FVOYAGER_RUNTIME_DIR` | Where viewers and servers say how to connect to them, for Python and *Find Servers* |
| `FV_PLUGIN_PATH` | More folders to load plugins from |
| `FV_PROFILE_PATH` | More folders of instrument profiles |
| `FV_SPNAV_SOCKET` | spacenavd's socket, if not `/var/run/spnav.sock` |
| `HDF5_PLUGIN_PATH` | HDF5 filter plugins (Blosc, LZ4, bitshuffle) |
