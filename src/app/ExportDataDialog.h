#pragma once
// File > Export > Data... and the panels' Export... buttons (docs/DESIGN.md
// §12): the tables the panels offer (PluginHost::exports), with the format,
// the tables and their columns to choose, written by io::writeTables().

#include "fv/core/io/TableWriter.h"
#include "fv/ui/plugin/PluginHost.h"

#include <QDialog>
#include <QString>
#include <QStringList>

#include <functional>
#include <memory>
#include <optional>
#include <vector>

class QCheckBox;
class QComboBox;
class QLabel;
class QListWidget;
class QPushButton;
class QTreeWidget;
class QTreeWidgetItem;

namespace fv::app {

class ExportDataDialog : public QDialog {
    Q_OBJECT

public:
    /// `id`, `keys`: ticked at first, as for PluginHost::openExport(); an
    /// empty `id`: nothing is. `directory`: where the save dialog starts.
    ExportDataDialog(std::vector<ui::PluginHost::ExportGroup> groups, const QString& id, const QStringList& keys,
                     QString directory, QWidget* parent = nullptr);

    /// Says why a file must not be written over; empty: it may.
    void setRefusal(std::function<QString(const QString& path)> refusal) { refusal_ = std::move(refusal); }

    /// The folder of the last file written, and that file; empty: none.
    const QString& directory() const { return directory_; }
    const QString& savedPath() const { return saved_; }

    /// Writes what is ticked; false if the user stopped it. Throws what
    /// io::writeTables() does, or fv::InvalidInput if it is refused.
    bool save(const QString& path);

private:
    struct Offered {
        QString id;
        ui::PluginHost::ExportItem item;
        QTreeWidgetItem* row = nullptr;
        std::shared_ptr<fv::TableReader> table;   ///< once looked at
        QString problem;                          ///< why there is none
        std::vector<bool> ticked;                 ///< its columns
    };
    void load(Offered& o);
    Offered* current();
    std::vector<Offered*> chosen();
    const io::TableFormat& format() const;
    void showColumns();
    void tickColumns(bool on);
    void update();                 ///< what is possible now, and why not
    void choosePath();

    std::vector<Offered> offered_;
    QString directory_;
    QString saved_;
    std::function<QString(const QString&)> refusal_;
    bool filling_ = false;

    QTreeWidget* tree_ = nullptr;
    QListWidget* columns_ = nullptr;
    QLabel* about_ = nullptr;      // the table selected: its rows
    QPushButton* all_ = nullptr;
    QPushButton* none_ = nullptr;
    QComboBox* format_ = nullptr;
    QCheckBox* notes_ = nullptr;
    QLabel* problem_ = nullptr;
    QPushButton* save_ = nullptr;
};

} // namespace fv::app
