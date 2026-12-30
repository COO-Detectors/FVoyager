# File formats and data sources as plugins: a design to decide on

*Proposal, 2026-12-30. Nothing here is written yet, the new names included.
Agreed so far: one interface for files and services, named `DataSource`. Once the
rest is, it moves to DESIGN.md §12, "Data sources as plugins", whose earlier
decisions it keeps.*

## What it is for

- A lab adds a reader for its own file format without changing FVoyager.
- Zarr and Tiled are built on the same interface, so it is tried on both a folder of
  chunks and a web service before anyone else depends on it.
- `fvoyager-server` gets the same formats as the viewer.

## The idea: one interface, the one there is

Every format is already read through one class, `io::ImageFile`: entries, headers,
images, tables, and parts of an image. **Anything that can be opened becomes one of
these**, whether it is a file, a folder or an address. Saved mosaics already work this
way: a `.fvmosaic` holds no pixels, but got the HDU list, reading in parts, Python and
the server almost for free.

The name no longer fits: it reads tables too, and a Zarr folder or a Tiled address is
no file. So it is renamed first, before plugins are written against it:

| Today | Becomes |
|---|---|
| `io::ImageFile`, `ImageFile.h` | `io::DataSource`, `DataSource.h` |
| `io::ImageFileEntry` | `io::DataSourceEntry` |
| `io::openImageFile()` | `io::openDataSource()` |

`FitsFile`, `Hdf5File`, `NpyFile`, `ArchonRawFile` and `MosaicFile` keep their names, as
each is a file. So does `FileCache`, until services need it to hold more than files. The
rename changes no behaviour, and neither the Python API nor the protocol. The
rest of this page uses the new names.

What is missing is who picks the reader. `openDataSource()` has a fixed list; a
registry replaces it, and plugins add to it:

```cpp
class DataFormat {                       // fvcore, no GUI
    virtual Match match(const Probe&) const = 0;   // No, ByName or ByContent
    virtual std::unique_ptr<DataSource> open(const std::string& pathOrAddress) const = 0;
};
class FormatPlugin {                     // its own plugin kind, in formats/
    virtual std::vector<std::shared_ptr<DataFormat>> formats() = 0;
};
```

`Probe` holds the path or address, whether it is a folder, and the first 4 kB, read
once for all formats. The plugin's JSON file lists its name, extensions and address
schemes (`tiled://`), so that file dialogs can offer them and its library is loaded
only when first needed.

**Picking a reader:** a format that knows the content beats one that goes by the
name; on a tie, FVoyager's own beats a plugin's. FITS stays the last resort.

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

## What it costs

- **One reader at a time.** `FileCache` lets one thread read a file at a time. That
  suits CFITSIO, but over a network it would load tiles one after another. A format
  needs a way to say that it can be read by several threads.
- **Zoomed-out views.** They read every n-th pixel, which a chunked store answers by
  sending whole chunks. A format with overviews (OME-Zarr) needs a call to offer
  them.
- **Changed on disk** is told by size and time. Folders and addresses have neither, so
  a format has to say so itself.
- **Not stable yet.** `DataSource` becomes an interface others implement. In 0.x it may
  still change, and plugins are rebuilt when it does, as others are.

## Steps

| Step | Size | Gives |
|---|---|---|
| 0. The rename, as a change of its own | Small | Names that fit; no visible change |
| 1. The registry, with today's formats behind it | Small | No visible change |
| 2. Format plugins: loading in viewer and server, SDK, an example, manual | Medium | Labs can add formats |
| 3. Reading by several threads, and overviews | Medium | Needed by 4 and 5 |
| 4. Zarr, from disk and over HTTP | Large | The first real format plugin |
| 5. Sign-in kept by the application, and Tiled | Large | The first service |

Writing FITS and HDF5 can go ahead separately. A format would later register a writer
beside its reader; `DataSource` stays read-only.

The rename waits for the server's partial reads
([PR 79](https://github.com/weatherhead99/FVoyager/pull/79)), which change some of the
same files, and comes before the registry, so that new code starts with the new names.

## Decided

- **One interface for files and services** (2026-12-30). A second one would fit services
  more closely, but everything that takes a file today would need to learn about it.
- **It is named `DataSource`** (2026-12-30). `DataFile` would be wrong again with the
  first service.

## To decide

1. **May a plugin replace a built-in reader?** *Suggested: not by default*, so that
   installing one never changes how FITS files are read; a setting could allow it.
   This differs from other plugins, where a user's copy wins over the bundled one.
2. **Is Zarr a plugin or built in?** *Suggested: a plugin that every full package
   includes.* Its library then burdens nobody who builds without it. But the portable
   server could not read Zarr, although it is meant to have all local formats. If Zarr
   stores on old cluster hosts matter to you, it has to be built in.
