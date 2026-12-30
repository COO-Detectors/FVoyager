#pragma once
// The results of Fit All: a row for each histogram plotted, kept up to date
// with them while it is open (Auto refit), to sort, copy or export. Opened
// from the Histogram panel, one per panel, not modal.

#include "fv/core/Table.h"
#include "fv/ui/plugin/PluginHost.h"

#include <QDialog>
#include <QString>

#include <memory>

class QLabel;
class QTableWidget;

namespace fv::plugins::histogram {

class Panel;

class FitTable : public QDialog {
    Q_OBJECT

public:
    explicit FitTable(Panel& panel, QWidget* parent = nullptr);

    /// The fits listed, for the export dialog.
    fv::ui::PluginHost::ExportItem exportItem() const;

private:
    void fill();
    std::shared_ptr<fv::MemoryTable> table() const;   ///< with full precision, in the panel's order

    Panel& panel_;
    QTableWidget* table_ = nullptr;
    QLabel* status_ = nullptr;
};

} // namespace fv::plugins::histogram
