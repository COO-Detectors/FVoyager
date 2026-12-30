#pragma once
// Where plugins are looked for, by the viewer and by fvoyager-server.

#include "fv/core/export.h"

#include <filesystem>
#include <vector>

namespace fv {

/// The user's own plugins, for an FVoyager they cannot write to: beside
/// their profiles and colour maps, "FVoyager/FVoyager/plugins" in
/// QStandardPaths' data folder. It need not exist.
FV_CORE_EXPORT std::filesystem::path pluginUserFolder();

/// The folders that exist, in order: those in $FV_PLUGIN_PATH (':' or ';'
/// separated), the user's own, then those beside a program in
/// `programFolder` (build tree and install layouts). File formats are in
/// the folder "formats" of each (io::FormatPlugins).
FV_CORE_EXPORT std::vector<std::filesystem::path> pluginFolders(const std::filesystem::path& programFolder);

} // namespace fv
