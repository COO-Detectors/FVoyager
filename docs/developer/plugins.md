# Writing a plugin

A plugin is a shared library (a CMake `MODULE`) with one `QObject` class
that implements `fv::ui::Plugin`. FVoyager loads every plugin it finds at
start-up; in `initialize()` the plugin adds what it offers through the
`fv::ui::PluginHost` it is given: docks, menu and toolbar actions, canvas
tools, regions, targets, data series and methods for the Python API. The
bundled plugins in `plugins/` are complete examples; `plugins/histogram` is
a small one.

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

Inside the FVoyager tree, `cmake/FVPlugins.cmake` provides a helper that
builds the library, links it to `fv::ui` and installs it with the others:

```cmake
fv_add_plugin(myplugin SOURCES MyPlugin.h MyPlugin.cpp myplugin.json)
```

Plugins must be built against the same FVoyager, Qt and compiler as the
viewer.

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
  plugin SDK, `SeriesPlot`, and the core types in the
  [core API reference](core-api.md). Other headers may change at any time, and
  so may the parts of `PluginHost` that only the viewer calls.
- **A built plugin** still has to be rebuilt for each FVoyager version, even
  when its source needs no change; the viewer refuses it when the
  [interface](#built-for-this-fvoyager) differs. Keeping built plugins working
  within a major version is a later goal.
- **CI reports** changes to either, but does not enforce anything yet (see
  *API changes* in [Building](../BUILDING.md)).

## Where plugins are found

`$FV_PLUGIN_PATH` (`:`-separated; `;` on Windows) first, then relative to
the executable: `../lib/fvoyager/plugins` (and `../lib64/…`) for the build
tree and installs, or `plugins` on Windows. The first plugin with a given
id wins.

## What the host offers

- **What is shown:** `frame()`, `plane()`, `viewRect()`, `rois()`, the open
  `file()` and `selectedEntry()`, with signals such as `dataChanged`,
  `displayChanged`, `viewChanged`, `roisChanged`, `cursorMoved` and
  `fileChanged`.
- **Adding things:** `addDock`, `addToolAction` (Tools menu and toolbar),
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
