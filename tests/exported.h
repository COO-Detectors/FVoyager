#pragma once
// What a panel offers to export (PluginHost::addExports), for the panels' tests.

#include "fv/core/io/TableWriter.h"
#include "fv/ui/plugin/PluginHost.h"

#include <QString>
#include <QStringList>

namespace fv::test {

/// What the panel `id` offers to export as `key`, as CSV lines without the
/// notes; empty if it does not.
inline QStringList exported(const ui::PluginHost& host, const QString& id, const QString& key) {
    for (const auto& g : host.exports())
        for (const auto& item : g.items)
            if (g.id == id && item.key == key)
                return QString::fromStdString(io::tableText({"", item.table(), item.columns, item.notes, item.unitsInNames},
                                                            *io::findTableFormat("csv"), {.notesInText = false, .progress = {}}))
                    .split('\n', Qt::SkipEmptyParts);
    return {};
}

} // namespace fv::test
