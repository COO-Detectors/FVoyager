# Adding a file format

A format plugin teaches FVoyager to open another kind of file. Once it does,
everything works with those files as with FITS: the HDU list, mosaics, ROIs,
the file dialogs, Python, and `fvoyager-server`, which loads the same plugins.

It is a shared library with one `QObject` class that implements
`fv::io::FormatPlugin`. It links `fv::core` only, as servers have no windows. A
format that wants a panel of its own needs an
[ordinary plugin](plugins.md) beside it. `examples/format`, which reads
`.pgm` pictures, is a small one to start from.

## The class and its metadata

```cpp
#include <fv/core/io/FormatPlugin.h>
#include <QObject>

class MyFormat : public QObject, public fv::io::FormatPlugin {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID FV_FORMAT_PLUGIN_IID FILE "myformat.json")
    Q_INTERFACES(fv::io::FormatPlugin)
public:
    fv::io::Match match(const fv::io::Probe& probe) const override;
    std::unique_ptr<fv::io::DataSource> open(const std::string& path) const override;
};
```

`myformat.json` describes it. FVoyager reads this at start-up, and loads the
library only when a file comes that it may be for:

```json
{ "id": "myformat", "name": "My format", "version": "1.0", "apiVersion": 1,
  "description": "What it reads",
  "fileTypes": [{ "title": "My files", "extensions": [".my", ".my.gz"] }] }
```

The file types are what the Open dialog offers, and the extensions are left out of
the names shown for files. `name` must differ from every other format's.

A format can also read a whole folder as one file, as a Zarr array is. Say so with a
file type of its own, with extensions if the folders' names have an ending:

```json
{ "title": "My folders", "extensions": [".myrun"], "folder": true }
```

## Which files it gets

`match()` is given the file's path and its first 4 kB, and answers:

- `Match::ByContent` if what is in the file says that it is this format, such
  as a signature at its start. Prefer this one.
- `Match::ByName` if only the name says so.
- `Match::No` otherwise.

A format that knows the content goes before one that goes by the name. The
built-in formats go first: a plugin cannot take a FITS, HDF5 or NumPy file, a
saved mosaic, or an Archon frame whose size fits its name. FITS is also the last
resort, for files that no format takes.

Folders are only shown to formats with a file type for folders. `probe.isFolder` is
then true and `probe.start` empty, so look for a file that is always there. Be quick
about it: a server asks about every folder it lists.

## Reading the file

`open()` returns an `fv::io::DataSource`, your class for an open file:

- `hdus()` lists what is in it, as `DataSourceEntry`s: images with their size
  (`axes`, x first) and pixel type, and tables. The index of each is its place in
  the list.
- `readHeader(i)` gives the header of one, as key, value and comment.
- `readImage(i)` reads one in its own pixel type. Row 0 is shown at the
  bottom, so a format that starts at the top has to be turned over.
- `canReadRegion(i)` and `readRegion(…)`, if you write them, let FVoyager read
  images too large for the memory in parts. Without them an image is
  read whole.
- `openTable(i)` opens a table, for an entry with `tableRows`.

One thread at a time uses an open file, unless `concurrentReads()` returns true.
Then `readHeader()`, `readImage()`, `readRegion()` and `openTable()` may be called
from several threads at once, and the parts of a large image are read side by
side. That pays off where each part takes a while to fetch or unpack, but
whatever your class keeps between calls then needs a lock. Different files are
always read at the same time, and `match()` and `open()` may be called from several
threads at once.

A file that changed on disk is opened again by itself, going by its size and time.
For a folder, FVoyager only sees what is added to or removed from its top level.
Return the files that matter from `otherFiles()`, such as the one with the
header, but not thousands: each is looked at whenever the folder is read. Opening the
folder again always reads it afresh.

Throw `fv::Failure` for a file that cannot be read, with a message that says
why: the user gets to see it. Any other exception from `open()` or from the
open file counts as a bug.

## Building

```cmake
cmake_minimum_required(VERSION 3.25)
project(MyFormat LANGUAGES CXX)

find_package(FVoyager REQUIRED)

fv_add_format_plugin(myformat SOURCES MyFormat.h MyFormat.cpp myformat.json)
```

Installing the SDK, building, and `FV_PLUGIN_FOR_USER` are as for
[other plugins](plugins.md#building). To try the example:

```bash
cmake -S examples/format -B build/format -DCMAKE_PREFIX_PATH=$HOME/fvoyager
```

```bash
cmake --build build/format
```

```bash
FV_PLUGIN_PATH=$PWD/build/format/plugins ~/fvoyager/bin/fvoyager picture.pgm
```

Format plugins are looked for in the folder `formats` of each
[plugin folder](plugins.md#where-plugins-are-found). `fvoyager --list-plugins`,
`fvoyager-server --list-plugins` and Help ▸ Plugins… list them, and say
why one cannot be used. So does opening one of its files.

A format plugin has to be rebuilt when the headers of `fv::core` or the DIPlib
version change, but not for changes to the viewer's own parts.

The portable `fvoyager-server` is a single static program and loads no plugins.
