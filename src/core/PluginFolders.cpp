#include "fv/core/PluginFolders.h"

#include "fv/core/QtPath.h"

#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>
#include <QStringList>

#ifndef FV_PLUGIN_RELATIVE_DIRS
#define FV_PLUGIN_RELATIVE_DIRS "plugins"
#endif

namespace fv {

std::filesystem::path pluginUserFolder() {
    return toPath(QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) +
                  QStringLiteral("/FVoyager/FVoyager/plugins"));
}

std::vector<std::filesystem::path> pluginFolders(const std::filesystem::path& programFolder) {
    QStringList candidates = qEnvironmentVariable("FV_PLUGIN_PATH").split(QDir::listSeparator(), Qt::SkipEmptyParts);
    // Before the bundled plugins, so that one's own copy of one can stand in.
    candidates << toQString(pluginUserFolder());
    // Relative to the program: set at build time (cmake/FVPlugins.cmake).
    if (!programFolder.empty()) {
        const QDir program(toQString(programFolder));
        for (const QString& relative : QString::fromUtf8(FV_PLUGIN_RELATIVE_DIRS).split(u'|', Qt::SkipEmptyParts))
            candidates << QDir::cleanPath(program.filePath(relative));
    }
    QStringList found;
    for (const QString& dir : candidates)
        if (const QString real = QDir(dir).canonicalPath(); QFileInfo(dir).isDir() && !found.contains(real)) found << real;
    std::vector<std::filesystem::path> out;
    for (const QString& dir : found) out.push_back(toPath(dir));
    return out;
}

} // namespace fv
