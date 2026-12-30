#pragma once
// A file format as a plugin (docs/developer/format-plugins.md), for the
// viewer and fvoyager-server. It is a shared library with one QObject class
// that implements fv::io::FormatPlugin and links fv::core only, as servers
// have no windows:
//
//   class MyFormat : public QObject, public fv::io::FormatPlugin {
//       Q_OBJECT
//       Q_PLUGIN_METADATA(IID FV_FORMAT_PLUGIN_IID FILE "myformat.json")
//       Q_INTERFACES(fv::io::FormatPlugin)
//   public:
//       fv::io::Match match(const fv::io::Probe& probe) const override;
//       std::unique_ptr<fv::io::DataSource> open(const std::string& path) const override;
//   };
//
// myformat.json describes it, and is read without loading the library:
//
//   { "id": "myformat", "name": "My format", "version": "1.0", "apiVersion": 1,
//     "description": "What it reads",
//     "fileTypes": [{ "title": "My files", "extensions": [".my", ".my.gz"] }] }
//
// fv_add_format_plugin() (cmake/FVoyagerPlugin.cmake) builds one.

#include "fv/core/export.h"
#include "fv/core/io/DataFormat.h"

#include <QtPlugin>

#include <memory>
#include <string>

namespace fv::io {

/// Bumped when this interface changes incompatibly; plugins built for
/// another version are not loaded.
inline constexpr int kFormatPluginApiVersion = 1;

#define FV_FORMAT_PLUGIN_IID "org.fvoyager.FormatPlugin/1"

/// Both calls may come from any thread, and from several at once. The
/// library is loaded when a file comes that no built-in format recognises.
class FV_CORE_EXPORT FormatPlugin {
public:
    virtual ~FormatPlugin();
    /// Whether a file is this format's. Asked only about files that no
    /// built-in format recognises by their content.
    virtual Match match(const Probe& probe) const = 0;
    /// Opens a file that match() took. Throws fv::Failure (or a type derived
    /// from it) if it cannot be read, saying why.
    virtual std::unique_ptr<DataSource> open(const std::string& path) const = 0;
};

} // namespace fv::io

Q_DECLARE_INTERFACE(fv::io::FormatPlugin, FV_FORMAT_PLUGIN_IID)
