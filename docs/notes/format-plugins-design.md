# File formats and data sources as plugins: the design

*Agreed 2026-12-30; steps 0 to 2 below are written. It adds to
DESIGN.md §12, "Data sources as plugins", whose earlier decisions it keeps, except
that the portable server does without Zarr.*

## What it is for

- A lab adds a reader for its own file format without changing FVoyager.
- Zarr and Tiled are built on the same interface, so it is tried on both a folder of
  chunks and a web service before anyone else depends on it.
- `fvoyager-server` gets the same formats as the viewer.

## The idea: one interface, the one there is

Every format is already read through one class, `io::DataSource`: entries, headers,
images, tables, and parts of an image. **Anything that can be opened becomes one of
these**, whether it is a file, a folder or an address. Saved mosaics already work this
way: a `.fvmosaic` holds no pixels, but got the HDU list, reading in parts, Python and
the server almost for free.

It was called `ImageFile`, but it reads tables too, and a Zarr folder or a Tiled address
is no file. So it was renamed before plugins are written against it:

| Before | Now |
|---|---|
| `io::ImageFile`, `ImageFile.h` | `io::DataSource`, `DataSource.h` |
| `io::ImageFileEntry` | `io::DataSourceEntry` |
| `io::openImageFile()` | `io::openDataSource()` |

`FitsFile`, `Hdf5File`, `NpyFile`, `ArchonRawFile` and `MosaicFile` keep their names, as
each is a file. So does `FileCache`, until services need it to hold more than files. The
rename changed no behaviour, and neither the Python API nor the protocol.

Who picks the reader is `io::FormatRegistry` (`DataFormat.h`), which `openDataSource()`
asks. Each plugin adds one:

```cpp
class DataFormat {                       // fvcore, no GUI
    virtual std::string name() const = 0;
    virtual std::vector<FileType> fileTypes() const = 0;   // titles and extensions
    virtual Match match(const Probe&) const = 0;   // No, ByName or ByContent
    virtual std::unique_ptr<DataSource> open(const std::string& pathOrAddress) const = 0;
};
class FormatPlugin {                     // its own plugin kind, in formats/
    virtual Match match(const Probe&) const = 0;
    virtual std::unique_ptr<DataSource> open(const std::string& pathOrAddress) const = 0;
};
```

`Probe` holds the path or address, whether it is a folder, and the first 4 kB, read
once for all formats. The plugin's JSON file gives its name and file types, so a
plugin only writes the two calls, file dialogs can offer its files, and its library is
loaded only when first needed. Address schemes (`tiled://`) join them with step 4.

**Picking a reader:** a format that knows the content beats one that goes by the
name. A plugin never replaces a built-in reader: what FITS, HDF5, NumPy, Archon or a
saved mosaic recognises by its content, FVoyager reads itself. FITS stays the last
resort, for files that no format knows.

**Loading:** format plugins link `fvcore` only, so the full `fvoyager-server` loads
them too. They are found where other plugins are, including the user's folder, and
must match the viewer in the same way. A plugin that cannot be loaded is named when a
file it would read is opened.

## What does not change

- FITS, HDF5, NumPy and Archon stay built in, in every package. They go through the
  registry like any other format.
- The portable server loads no plugins and reads local files only.
- Files on a server have to be under its `--root` folders, whatever the format.
  Servers refuse addresses at first.

## Zarr without a server

A Zarr array is a folder of small metadata files and chunks, and a reader only ever asks
for a file, or a range of one, by name. So it does not matter where the folder is. The
Zarr plugin reads through a small "give me these bytes" interface, with three ways
behind it:

| Address | Bytes come from |
|---|---|
| a folder | the disk |
| `https://…` | an HTTP server or public S3 bucket |
| `ssh://host/path` | SFTP, which nearly every SSH server has: nothing to install there |

SSH would run the system's own `ssh` (`ssh -s host sftp`), as connecting to a server
does now, so the user's keys, host names and jump hosts work, and speak the few read-only SFTP
requests itself. That avoids an SSH library. *Not tried yet.*

What this does not replace is `fvoyager-server` beside the data:

- **Every chunk costs round trips** (open, read, close), so chunks have to be asked for
  many at a time, which step 3 provides.
- **The whole image crosses the network** for statistics, histograms, or a zoomed-out
  view of an array without overviews. A server sends only the result.
- **Listing a store** without consolidated metadata needs many small requests.

So SSH suits looking at parts of a store, and a full `fvoyager-server`, which loads the
plugin, suits working on all of a large one.

## Reading Zarr with z5

[z5](https://github.com/constantinpape/z5) does the reading: a header-only library
(MIT) that needs `nlohmann_json`, c-blosc, zstd and zlib. The Conan recipe is
`conan_dep_recipes/z5`. The plugin keeps it behind its own `DataSource`, so it can be
replaced.

*Tried 2026-12-30* on arrays written by Python's `zarr` 3.5: v2 and v3, integer and
floating-point types, Blosc, gzip, Zstandard and none, sharded, cubes, empty chunks.
All values were right. For an 8192 × 8192 16-bit image in 1024 × 1024 chunks,
Zstandard, a 512 × 512 tile took 9 ms and the whole image 63 ms on 4 threads (file
already in memory). What it lacks:

- **Shards are read whole**, however little is asked for, and one thread reads each. Large
  shards are slow, and over SSH hardly usable. To solve before reading over a network,
  best in z5 itself.
- **Zarr v2 with big-endian numbers, Fortran order or filters** is refused, with a clear
  message. Big-endian may matter for arrays made from FITS files.
- **Chunks that are cut off** gave wrong pixels or a crash. The recipe patches that.

Reading over HTTP or SSH through z5's storage interface is *not tried yet*.

## What it costs

- **One reader at a time.** `FileCache` lets one thread read a file at a time. That
  suits CFITSIO, but over a network it would load tiles one after another. So a source
  can say that several threads may read it, `DataSource::concurrentReads()` *(written,
  2026-12-31)*. None of FVoyager's own does yet: Tiled could, with a lock on the blocks
  it holds, and so could a saved mosaic, with one on the image it keeps.
- **Folders** *(written, 2026-12-31)* open in the viewer, from Python and on the server
  if a format with a file type for folders takes them; no other format is shown them. A
  server walks through the folder each time it is asked for, to refuse links that
  lead out of what it serves, which may be slow for one of very many files.
- **Zoomed-out views.** They read every n-th pixel, which a chunked store answers by
  sending whole chunks. A format with overviews (OME-Zarr) needs a call to offer
  them.
- **Changed on disk** is told by size and time. An address has neither, and a folder's
  time shows only changes at its top level, so opening one again always reads it afresh;
  a format can name files to watch in `otherFiles()`.
- **Not stable yet.** `DataSource` becomes an interface others implement. In 0.x it may
  still change, and plugins are rebuilt when it does, as others are.

## Steps

| Step | Size | Gives |
|---|---|---|
| 0. The rename (done) | Small | Names that fit; no visible change |
| 1. The registry, with today's formats behind it (done) | Small | No visible change to speak of |
| 2. Format plugins: loading in viewer and server, SDK, an example, manual (done) | Medium | Labs can add formats |
| 3. Folders, and reading by several threads (done); overviews | Medium | Needed by 4 and 5 |
| 4. Zarr, from disk, over HTTP and over SSH | Large | The first real format plugin |
| 5. Tiled: `tiled://` addresses and API keys (done); connecting and browsing in the window | Large | The first service |

Writing FITS and HDF5 can go ahead separately. A format would later register a writer
beside its reader; `DataSource` stays read-only.

## Decided

- **One interface for files and services** (2026-12-30). A second one would fit services
  more closely, but everything that takes a file today would need to learn about it.
- **It is named `DataSource`** (2026-12-30). `DataFile` would be wrong again with the
  first service.
- **A plugin may not replace a built-in reader** (2026-12-30), so that installing one
  never changes how FITS files are read. This differs from other plugins, where a user's
  copy wins over the bundled one.
- **Zarr is a plugin in a package of its own** (2026-12-31), built with the SDK and not
  tied to a release of the viewer, so z5 burdens nobody who does not ask for it. This
  replaces the plan of 2026-12-30 for a bundled plugin behind a CMake option. The
  portable server cannot read Zarr, which is little loss, as Zarr can be read over SSH
  without any server.
- **It uses z5** (2026-12-30), from our own Conan recipe, rather than a reader of our own.

2026-12-31, on Tiled:

- **Built into the viewer,** as a format of its own (`src/app/Tiled*`), not a plugin.
  It needs no library that is not there already, and the window asks for its keys.
- **Tiled's own interface, not its Zarr one.** The Zarr addresses leave out the metadata
  and send whole chunks only; slices of any shape come as quickly.
- **`tiled://` says what it is.** Nothing guesses from an `https://` address. The dialog
  to come takes one, as whoever uses it knows that it is Tiled's.
- **Plain files over HTTP and from S3** come after 0.1, through a library, to be chosen
  for Zarr's needs as well.
