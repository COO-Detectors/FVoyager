#pragma once
// Finds format plugins and adds them to the formats that can be opened
// (docs/notes/format-plugins-design.md).

#include "fv/core/export.h"
#include "fv/core/io/DataFormat.h"

#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace fv::io {

struct FV_CORE_EXPORT FormatPluginInfo {
    std::filesystem::path path;
    std::string id;
    std::string name;
    std::string version;
    std::string description;
    std::vector<FileType> fileTypes;
    bool loaded = false;
    std::string error;   ///< why it is not used
};

/// Reads what the plugins say of themselves at once, and loads a library
/// when its format is first asked about a file. A plugin that cannot be
/// used still takes the files with its extensions that nothing else reads,
/// and refuses them saying why. The portable (static) server finds none.
class FV_CORE_EXPORT FormatPlugins {
public:
    /// The one that adds to FormatRegistry::shared().
    static FormatPlugins& shared();

    explicit FormatPlugins(FormatRegistry& registry);
    ~FormatPlugins();
    FormatPlugins(const FormatPlugins&) = delete;
    FormatPlugins& operator=(const FormatPlugins&) = delete;

    /// Adds the plugins in the folder "formats" of each of `folders`
    /// (pluginFolders()). The first usable one with a given id wins.
    void add(const std::vector<std::filesystem::path>& folders);

    /// The plugins found. Loads those not loaded yet, to say whether they can be.
    std::vector<FormatPluginInfo> list() const;

private:
    class Format;
    struct Found {
        FormatPluginInfo info;            // for one that is not in the registry
        std::shared_ptr<Format> format;   // for one that is
    };
    FormatRegistry& registry_;
    mutable std::mutex mutex_;
    std::vector<Found> found_;   // guarded by `mutex_`
};

} // namespace fv::io
