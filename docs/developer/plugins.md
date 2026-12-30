# Writing a plugin

A plugin is a shared library (a CMake `MODULE`) with one `QObject` class
that implements `fv::ui::Plugin`. FVoyager loads every plugin it finds at
start-up; in `initialize()` the plugin adds what it offers through the
`fv::ui::PluginHost` it is given: docks, menu and toolbar actions, canvas
tools, regions, targets, data series and methods for the Python API. The
bundled plugins in `plugins/` are complete examples, and `examples/plugin` is
a small one to start from.

To open another kind of file, write a [format plugin](format-plugins.md) instead: a
smaller interface, which `fvoyager-server` loads as well.

## The class and its metadata

```cpp
#include <fv/ui/plugin/Plugin.h>
#include <fv/ui/plugin/PluginHost.h>
#include <QObject>

class MyPlugin : public QObject, public fv::ui::Plugin {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID FV_PLUGIN_IID FILE "myplugin.json")
    Q_INTERFACES(fv::ui::Plugin)
public:
    void initialize(fv::ui::PluginHost& host) override;
};
```

`myplugin.json` describes it; the viewer reads it before loading the code:

```json
{ "id": "myplugin", "name": "My plugin", "version": "1.0",
  "apiVersion": 1, "description": "What it does" }
```

A plugin with the wrong IID, another `apiVersion` than
`fv::ui::kPluginApiVersion`, or a missing or duplicate `id` is refused, and
so is one [built for another FVoyager](#built-for-this-fvoyager).
Help ▸ Plugins… and `fvoyager --list-plugins` show why.

## Building

A plugin is built against an installed FVoyager, which it finds as a CMake
package:

```cmake
cmake_minimum_required(VERSION 3.25)
project(MyPlugin LANGUAGES CXX)

find_package(FVoyager REQUIRED)

fv_add_plugin(myplugin SOURCES MyPlugin.h MyPlugin.cpp myplugin.json)
```

`fv_add_plugin()` builds the library, links it to `fv::ui` (which brings
`fv::core`, Qt, Qwt and DIPlib) and installs it where the viewer looks. Other
libraries go after `LIBRARIES`. The target is `fvplugin_myplugin`, for
anything else you want to set on it. Plugins in FVoyager's own tree are built
by the same call.

### Installing the SDK

The headers and the CMake package are a component of their own,
`Development`, which a plain install leaves out. From a
[build of FVoyager](../BUILDING.md), with a folder of your choice:

```bash
cmake --install build/linux-release --prefix ~/fvoyager
```

```bash
cmake --install build/linux-release --prefix ~/fvoyager --component Development
```

The packages (Flatpak, Windows, macOS) do not contain it, and plugins built with
another FVoyager do not load in them. On macOS, configure FVoyager with
`-DFV_MACOS_BUNDLE=OFF`: the application bundle has no place for the SDK.

### Trying the example

```bash
cmake -S examples/plugin -B build/example -DCMAKE_PREFIX_PATH=$HOME/fvoyager
```

```bash
cmake --build build/example
```

```bash
FV_PLUGIN_PATH=$PWD/build/example/plugins ~/fvoyager/bin/fvoyager --list-plugins
```

Built plugins are in `plugins/` of the build folder (`plugins/Release` with
Visual Studio). `cmake --install build/example --prefix ~/fvoyager` puts the
plugin with the bundled ones, and the viewer then finds it by itself. For an
FVoyager you cannot write to, configure the plugin with
`-DFV_PLUGIN_FOR_USER=ON`: it is then installed in
[your own folder](../manual/plugins/index.md), whatever the prefix.

Plugins must be built with the same Qt, Qwt, DIPlib and compiler as the viewer.
`find_package(FVoyager)` stops if it finds another version of DIPlib or Qwt,
and warns about another compiler; Qt refuses a plugin built with a newer Qt.

### Built for this FVoyager

`fv_add_plugin()` also stamps the plugin with what it is built against: the
FVoyager version, and a hash of the public headers (`src/core/include`,
`src/ui/include`) and the DIPlib and Qwt versions, called the *interface*. The
viewer reads the stamp before it loads the plugin's code, and refuses a plugin
whose interface is not its own, or that has no stamp:

```
built for FVoyager 1.2.0 (interface 0123456789ab), this is 1.3.0 (interface ba9876543210); rebuild the plugin
```

Only the interface has to be the same. The version changes with every commit
and is there for the message. After editing a public header, even a comment
in it, build the plugins as well as the viewer: a plain `cmake --build` does.

For a plugin library you declare yourself with `add_library(… MODULE …)` and
`AUTOMOC`, call `fv_stamp_plugin(<target>)`.

## Compatibility

The aim, from version 1.0 on: a plugin's source written for one version
compiles with every later version of the same major version. Things are added
to the plugin API, but not removed or changed. Until 1.0 anything may change.

- **What counts** as the plugin API is listed in `tools/plugin_surface.h`: the
  plugin SDK, the widgets in the [plugin API reference](plugin-api.md), and the
  core types in the [core API reference](core-api.md). Other headers are installed too, and may
  change at any time (`CanvasView.h` and `ImageView.h` among them), as may the
  parts of `PluginHost` that only the viewer calls.
- **A built plugin** still has to be rebuilt for each FVoyager version, even
  when its source needs no change; the viewer refuses it when the
  [interface](#built-for-this-fvoyager) differs. Keeping built plugins working
  within a major version is a later goal.
- **CI reports** changes to either, but does not enforce anything yet (see
  *API changes* in [Building](../BUILDING.md)).

## Where plugins are found

`$FV_PLUGIN_PATH` (`:`-separated; `;` on Windows) first, then the user's own
folder (`~/.local/share/FVoyager/FVoyager/plugins` on Linux), then relative to
the executable: `../lib/fvoyager/plugins` (and `../lib64/…`) for the build
tree and installs, or `plugins` on Windows. The first plugin with a given
id wins.

## What the host offers

- **What is shown:** `frame()`, `plane()`, `viewRect()`, `rois()`, the open
  `file()` and `selectedEntry()`, with signals such as `dataChanged`,
  `displayChanged`, `viewChanged`, `roisChanged`, `cursorMoved` and
  `fileChanged`.
- **Adding things:** `addDock`, `addToolAction` (Tools menu and toolbar; give the
  action an `objectName`, such as "myplugin.draw", so that users can change its
  shortcut and keep it across versions),
  `addCanvasTool` (mouse and key handling and an overlay, see
  `fv::ui::CanvasTool`), `addRemoteMethod` (reached from Python with
  `viewer.call_plugin(id, method, ...)`), and `setPluginRegions` for
  regions in the Regions panel.
- **Targets:** `showTarget`, `setTargetDisplay`, `displayTarget` and
  `closeTarget` put a plugin's results in the same target store Python
  uses, so they get the viewer's levels, colour maps and ROIs.
- **Data series:** `addSeries` publishes 1-D data other plugins can read
  (the FFT panel transforms the cut lines' and histogram's series, the Plot
  panel lists them all). Call `notifySeriesChanged` when the data changes,
  also while your panel is hidden.
- **Tables:** `addTable(id, section, table)` offers rows and named columns, such
  as a list of events. It can be picked in the Table panel, which plots its
  columns and exports it, and read from Python with
  `viewer.table(source=id)`. Fill an `fv::MemoryTable`:

  ```cpp
  auto table = std::make_shared<fv::MemoryTable>("Events");
  table->addColumn("x", x);                    // std::vector<double>
  table->addColumn("charge", charge, "e-");
  host.addTable("myplugin:events", "My plugin", table);
  host.showTable("myplugin:events");           // open the Table panel with it
  ```

  When the data changes, offer a new table under the same id rather than
  changing the old one. For more rows than fit in memory, derive your own
  class from `fv::TableReader`, which reads some rows of a column at a time.
- **Data to export:** `addExports(id, section, source)` puts your tables in File ▸
  Export ▸ *Data…*, which lets the user choose columns and format and writes the
  file. `source` returns what there is now, and each table is only made when the
  user looks at it. Your panel's own *Export…* button opens the same dialog:

  ```cpp
  host.addExports("myplugin", tr("My plugin"), [this] {
      std::vector<fv::ui::PluginHost::ExportItem> items;
      if (events_) items.push_back({.key = "events", .name = tr("Events"), .table = [this] { return events_; }});
      return items;
  });
  connect(button, &QPushButton::clicked, this, [this] { host_->openExport(this, "myplugin", {"events"}); });
  ```

  A table offered with `addTable` can already be exported from the Table panel.
- **Settings and memory:** `settings(plugin)` for settings kept between
  runs, and `memory(plugin)` for what is remembered per file.
- **Work off the GUI thread:** `fv::ui::LatestTask` runs a job in the
  background and drops requests that a newer one replaces.

## Errors

A method called from Python (`addRemoteMethod`) reports what went wrong by
throwing. Throw `fv::InvalidInput` for what was asked and cannot be done
("no ROI named x") and `fv::Failure` for what went wrong outside the program
(an unreadable file), both from `<fv/core/Error.h>`, or a type of your own
derived from them: the caller gets the message as a `bad_request` error. Any
other exception counts as a bug: the caller gets an `internal` error, and the
viewer may send a crash report. A type decides which it is by overriding
`reportable()`.

The [plugin API reference](plugin-api.md) lists every class and call, and
[the design notes](../DESIGN.md) (§7) say why it is shaped this way.
