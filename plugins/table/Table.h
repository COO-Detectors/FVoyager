#pragma once
// Table plugin: shows tables of the file shown (FITS ASCII and binary table
// HDUs, HDF5 compound and string datasets) when they are picked in the HDU
// list, and tables other plugins offer (PluginHost::addTable()), paging through them a block of rows at a time. Columns can be
// filtered by name, cells copied, the table exported as CSV, a numeric
// column sent to the FFT panel, columns plotted, and any table read from Python
// (viewer.table()).

#include "PlotDialog.h"

#include "fv/core/Series.h"
#include "fv/core/Table.h"
#include "fv/ui/plugin/Plugin.h"
#include "fv/ui/plugin/PluginHost.h"

#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QWidget>

#include <memory>
#include <optional>
#include <utility>

class QComboBox;
class QLabel;
class QLineEdit;
class QSpinBox;
class QTableView;
class QToolButton;

namespace fv::remote {
struct PluginResult;
}

namespace fv::ui {
class PluginHost;
}

namespace fv::plugins::table {

class TableModel;

class Panel : public QWidget {
    Q_OBJECT

public:
    explicit Panel(fv::ui::PluginHost& host, QWidget* parent = nullptr);
    /// The table shown and the plugins' others, for the export dialog.
    std::vector<fv::ui::PluginHost::ExportItem> exports();

    /// Shows entry `entry` of the host's file if it is a table; true if shown.
    bool showEntry(int entry);
    /// Shows the table a plugin offers under `id`; true if there is one.
    bool showOffered(const QString& id);
    /// Another file is shown, or none: what is shown of the last one goes.
    void fileChanged();
    void clear();

    /// The column the FFT gets.
    fv::Series series() const;
    /// Columns of the table shown against one another, for the Plot panel;
    /// rows beyond a limit are left out, which the title says. Throws if
    /// they cannot be read.
    fv::Series columnSeries(const PlotColumns& columns) const;

    // Remote API (viewer.table(), viewer.table_info()).
    struct Source {
        std::shared_ptr<fv::TableReader> reader;
        int entry = -1;     ///< in the file shown; -1: a plugin's table
        QString offered;    ///< its id; empty: a table of the file
    };
    QJsonObject infoJson(const Source& source) const;
    /// The table `params` ask for ("entry": index or name in the file;
    /// "source": id of a plugin's table; neither: the table shown). Throws
    /// RemoteError.
    Source resolve(const QJsonObject& params) const;
    /// The tables plugins offer.
    QJsonObject listJson() const;
    fv::remote::PluginResult get(const QJsonObject& params) const;

private:
    /// Shows `reader`, of the file or a plugin as offered_ says.
    void showReader(std::shared_ptr<fv::TableReader> reader);
    void showNothing();
    void pickSource(int index);
    void updateSources();
    void offeredChanged(const QString& id);
    void applyFilter();
    void goToRow();
    void copySelection();
    void fftOfColumn(int modelColumn);
    /// Asks which columns to plot, starting from `y` (a reader column).
    void plotColumns(std::optional<std::size_t> y);
    void showContextMenu(const QPoint& pos, bool header);
    void updateCurrent();
    void setSeriesColumn(std::optional<std::size_t> column);
    void resizeColumns();

    fv::ui::PluginHost& host_;
    TableModel* model_ = nullptr;
    QTableView* view_ = nullptr;
    QComboBox* sources_ = nullptr;   // the file's table and the plugins'; hidden without any of theirs
    QLabel* title_ = nullptr;
    QLineEdit* filter_ = nullptr;
    QSpinBox* goTo_ = nullptr;
    QToolButton* copyButton_ = nullptr;
    QToolButton* exportButton_ = nullptr;
    QToolButton* plotButton_ = nullptr;
    QLabel* info_ = nullptr;
    int entry_ = -1;     // of the file's table: shown, or shown last before a plugin's
    QString offered_;    // id of the plugin's table shown; empty: the file's
    std::optional<std::size_t> seriesColumn_;   // the current cell's; nullopt if it is not numeric
};

class Plugin : public QObject, public fv::ui::Plugin {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID FV_PLUGIN_IID FILE "table.json")
    Q_INTERFACES(fv::ui::Plugin)

public:
    void initialize(fv::ui::PluginHost& host) override;

private:
    Panel* panel_ = nullptr;
};

} // namespace fv::plugins::table
