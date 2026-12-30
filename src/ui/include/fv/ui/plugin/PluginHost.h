#pragma once
// What the application offers plugins (docs/DESIGN.md §7): the frame on
// screen and its plane, view and ROIs with change signals, and places to add
// docks, actions, canvas tools and remote-API methods.

#include "fv/core/Frame.h"
#include "fv/core/Metadata.h"
#include "fv/core/Region.h"
#include "fv/core/World.h"
#include "fv/core/Series.h"
#include "fv/core/Table.h"
#include "fv/core/remote/RemoteApi.h"
#include "fv/ui/export.h"
#include "fv/ui/plugin/PluginSettings.h"

#include <QByteArray>
#include <QColor>
#include <QJsonObject>
#include <QMetaObject>
#include <QObject>
#include <QPointer>
#include <QPointF>
#include <QRectF>
#include <QString>
#include <QStringList>

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

class QAction;
class QDockWidget;
class QWidget;

namespace fv::io {
class DataSource;
}

namespace fv::ui {

class CanvasTool;
class CanvasView;
class ImageView;
class Plugin;

/// Where a plugin's panel is listed in View ▸ Panels.
enum class PanelGroup {
    Image,      ///< about the image shown: HDU list, layers, header
    Regions,    ///< regions, ROIs, cut lines, CCD regions
    Data,       ///< targets, servers, Image Math, tables
    Analysis,   ///< histogram, FFT, overscan
    Devices,    ///< instruments and input devices
};

class FV_UI_EXPORT PluginHost : public QObject {
    Q_OBJECT

public:
    /// A target as its view shows it, or as one would.
    struct TargetView {
        fv::Frame frame;                ///< turned and trimmed, hidden layers hidden
        std::size_t plane = 0;
        std::vector<fv::Region> rois;   ///< the target's own
        std::uint64_t revision = 0;     ///< of its pixels
        fv::WorldSettings world;        ///< for fv::resolveWorld on `frame`
    };
    /// A remote method: JSON parameters in, PluginResult out. Throw
    /// remote::RemoteError for bad parameters.
    using RemoteMethod = std::function<remote::PluginResult(const QJsonObject& params)>;

    /// What the application provides (MainWindow); unset functions are no-ops.
    struct Backend {
        /// Place it and list it in View ▸ Panels, in its group.
        std::function<void(QDockWidget*, Qt::DockWidgetArea, PanelGroup)> addDock;
        std::function<void(QAction*)> addToolAction;                      ///< Tools menu + toolbar
        std::function<std::vector<fv::Region>()> rois;                    ///< ROIs of what is shown
        std::function<void(const QString& name, const QColor& color)> setRoiColor;
        /// The views other than the current one, and the targets they show:
        /// they draw the plugin tools' overlays as they change.
        std::function<std::vector<std::pair<ImageView*, QString>>()> otherViews;
        std::function<QString()> shownTarget;             ///< the target shown; empty: none
        std::function<std::vector<QString>()> targets;    ///< those with an image
        std::function<std::optional<TargetView>(const QString& name)> target;
        /// Regions plugins add to what is shown (listed with the header's).
        std::function<void(const QString& owner, std::vector<fv::Region>)> setPluginRegions;
        std::function<std::vector<fv::Region>()> pluginRegions;
        std::function<QString()> displayName;                             ///< e.g. "ccd.fits[2]", target name
        // Remote targets (fv.frame(name) in Python); unset: not available.
        std::function<void(remote::ShowCommand)> showTarget;
        std::function<void(const remote::DisplayCommand&)> setTargetDisplay;
        std::function<void(const QString&)> displayTarget;   ///< show it in the window
        std::function<void(const QString&)> closeTarget;
        std::function<bool(const QString&)> hasTarget;
        // The file shown (a file target's) and the entry picked in its HDU list; unset: none.
        std::function<io::DataSource*()> file;
        std::function<int()> selectedEntry;
        // Memory of what was shown (PluginMemory); unset: never available.
        /// The key of the local file's entry on screen ("hdu:2", "mosaic");
        /// empty when none is shown or memory is off.
        std::function<QString()> memoryEntry;
        /// A plugin's memory of the file shown: {"file": {...}, "entries":
        /// {"<entry key>": {...}}}, empty if none.
        std::function<QJsonObject(const QString& pluginId)> pluginMemory;
        std::function<void(const QString& pluginId, const QJsonObject&)> setPluginMemory;
        /// The file shown changed since its memory was written.
        std::function<bool()> memoryFileChanged;
        /// Before a plugin shows `target`: it is made from the entry shown
        /// (ofShown), or from nothing of the file.
        std::function<void(const QString& target, bool ofShown)> setTargetMemory;
        /// openExport()'s dialog.
        std::function<void(QWidget* parent, const QString& id, const QStringList& keys)> openExport;
    };

    PluginHost(ImageView* view, Backend backend, QObject* parent = nullptr);
    /// The window's current view changed (several views, docs/DESIGN.md §5):
    /// what is shown, the canvas and its signals are now `view`'s, and the
    /// canvas tools move to it. currentViewChanged(), dataChanged() and
    /// roisChanged() follow.
    void setImageView(ImageView* view);
    /// Puts snapshots of the plugin tools' overlays on `view`'s canvas
    /// (replacing earlier ones), for the target it shows.
    void snapshotTools(ImageView* view, const QString& target);
    /// Takes them off again, e.g. when the view shows something else.
    void clearSnapshots(ImageView* view);

    // --- what is shown --------------------------------------------------
    ImageView* imageView() const { return view_; }
    CanvasView* canvas() const;
    const fv::Frame& frame() const;
    std::size_t plane() const;
    /// The visible area of the canvas in frame coordinates.
    QRectF viewRect() const;
    std::vector<fv::Region> rois() const;
    /// Recolours an ROI of what is shown, as the ROIs panel does;
    /// roisChanged() follows.
    void setRoiColor(const QString& name, const QColor& color);
    /// Regions plugins added (setPluginRegions), all owners.
    std::vector<fv::Region> pluginRegions() const;
    QString displayName() const;
    /// Parent for dialogs.
    QWidget* window() const;

    // --- the file shown -----------------------------------------------------
    /// The file (FITS, HDF5, ...) of the target shown, when it was opened
    /// from one; null otherwise. Valid until fileChanged(); its entries'
    /// isTable() and openTable() give tables (readers that outlive the file).
    io::DataSource* file() const;
    /// The entry of file() last picked in the HDU list or shown, -1 if none.
    int selectedEntry() const;

    // --- kept between runs (docs/DESIGN.md §5) --------------------------------
    /// The plugin's preferences: `host.settings(*this)` from the plugin.
    /// Throws std::logic_error for a plugin the host was not told of.
    PluginSettings settings(const Plugin& plugin) const;
    /// The plugin's memory of the file shown: `host.memory(*this)`.
    PluginMemory memory(const Plugin& plugin);
    /// The id (from its metadata) of a loaded plugin; empty if unknown.
    QString pluginId(const Plugin& plugin) const;

    // --- adding things (call from Plugin::initialize) --------------------
    /// Wraps `content` in a dock (objectName: for saving the layout); hidden
    /// until the user shows it from View ▸ Panels, unless `show`. Listed
    /// there under `group` (Analysis when not given).
    QDockWidget* addDock(QWidget* content, const QString& title, const QString& objectName,
                         Qt::DockWidgetArea area = Qt::BottomDockWidgetArea, bool show = false);
    QDockWidget* addDock(QWidget* content, const QString& title, const QString& objectName, PanelGroup group,
                         Qt::DockWidgetArea area = Qt::BottomDockWidgetArea, bool show = false);
    void addToolAction(QAction* action);
    void addCanvasTool(CanvasTool* tool);
    /// Python: viewer.call_plugin(plugin, method, **params).
    void addRemoteMethod(const QString& plugin, const QString& method, RemoteMethod function);

    // --- regions ------------------------------------------------------------
    /// Replaces the regions `owner` (the plugin's id) adds to what is shown:
    /// listed in the Regions dock with the header's sections, drawn, and
    /// usable for trims. They belong to the window, not to an image: update
    /// or clear them when dataChanged(). roisChanged() follows.
    void setPluginRegions(const QString& owner, std::vector<fv::Region> regions);

    // --- targets: images shown in the main window and reachable from Python ---
    /// What a plugin's target remembers with (PluginMemory while it is shown).
    enum class TargetMemory {
        None,     ///< nothing: it is not made from a file's entry
        OfShown,  ///< made from the file entry shown now (or from the image a
                  ///< target made so was made from): its memory goes with that
                  ///< entry's, under "<entry>/<target>" (Archon's split)
    };
    /// Creates or updates a target. With display false (the usual for
    /// plugin results) the window keeps showing what it shows. Throws
    /// remote::RemoteError for bad data.
    void showTarget(remote::ShowCommand command, TargetMemory memory = TargetMemory::None);
    void setTargetDisplay(const remote::DisplayCommand& command);
    void displayTarget(const QString& name);
    void closeTarget(const QString& name);
    bool hasTarget(const QString& name) const;
    /// The name of the target shown in the current view; empty: none.
    QString shownTarget() const;
    /// Every target with an image, in the Targets panel's order.
    std::vector<QString> targets() const;
    /// A target's image and ROIs, in the pixel coordinates it is shown in,
    /// whether a view shows it or not; nullopt if it is not open.
    std::optional<TargetView> target(const QString& name) const;
    /// Changes with what target() gives, but for its ROIs; empty: not open.
    QByteArray targetStamp(const QString& name) const;

    // --- data series shared between plugins ---------------------------------
    using SeriesSource = std::function<fv::Series()>;
    /// A series offered, without its data.
    struct SeriesInfo {
        QString id;
        QString title;
        QString section;
        bool made = true;   ///< see setSeriesMade()
    };
    /// Offers a series under `id` (e.g. "cutline:cut1"); `fetch` returns it
    /// up to date when asked. Lists group series by `section`, a heading for
    /// the user ("Cut lines"). Re-adding an id replaces it.
    /// `made`: see setSeriesMade().
    void addSeries(const QString& id, const QString& title, const QString& section, SeriesSource fetch, bool made = true);
    /// Whether `id` exists already, or `fetch` would have to make it first
    /// (a histogram nobody has asked for yet). The Plot panel lists only
    /// those made; FFT offers all.
    void setSeriesMade(const QString& id, bool made);
    void removeSeries(const QString& id);
    /// The data of `id` changed (consumers fetch it again).
    void notifySeriesChanged(const QString& id) { emit seriesChanged(id); }
    /// The series offered, in the order added.
    std::vector<SeriesInfo> seriesList() const;
    /// The series `id`, up to date; nullopt if there is none. Throws
    /// std::invalid_argument if its parts do not fit together (Series::check).
    std::optional<fv::Series> series(const QString& id) const;
    /// Asks a plugin that shows series (e.g. FFT) to show `id`; false if
    /// none is loaded.
    bool requestSeries(const QString& id);
    /// Adds a curve to the Plot panel, under the heading `section`; it is
    /// kept as it is now. False if the Plot plugin is not loaded. Throws
    /// std::invalid_argument if the series' parts do not fit together.
    bool plotSeries(const fv::Series& series, const QString& section);

    // --- tables ---------------------------------------------------------------
    /// A table offered, without its data.
    struct TableInfo {
        QString id;
        QString title;     ///< the table's own (TableReader::title())
        QString section;
    };
    /// Offers a table under `id` (e.g. "cosmics:events"): in the Table panel,
    /// where it can be plotted and exported, and to Python
    /// (viewer.table(source=id)). `section` is a heading for the user, e.g.
    /// the plugin's name. A fv::MemoryTable will do for most; one too large
    /// for that can be a fv::TableReader of the plugin's own, which is called
    /// on the user interface's thread. Do not change a table once offered:
    /// offer a new one under the same id, which replaces it. Throws
    /// std::invalid_argument without an id or a table.
    void addTable(const QString& id, const QString& section, std::shared_ptr<fv::TableReader> table);
    void removeTable(const QString& id);
    /// The tables offered, in the order added.
    std::vector<TableInfo> tables() const;
    /// The table `id`; null if there is none.
    std::shared_ptr<fv::TableReader> table(const QString& id) const;
    /// Opens the Table panel with the table `id`; false if there is no such
    /// table, or the Table plugin is not loaded.
    bool showTable(const QString& id);

    // --- data to export ---------------------------------------------------------
    /// A table a panel can save: File > Export > Data... lists it, and the
    /// panel's Export... button opens the same dialog. The application asks
    /// for the format and the columns and writes the file (io::writeTables).
    struct ExportItem {
        QString key;        ///< among its source's, e.g. "results"
        QString name;       ///< for the user, and the table's name in a FITS or HDF5 file
        std::function<std::shared_ptr<fv::TableReader>()> table;   ///< made when it is looked at; may throw
        fv::Metadata notes;                 ///< what is known of the whole table, e.g. the image it is from
        std::vector<std::size_t> columns;   ///< ticked at first; empty: all
        bool unitsInNames = false;          ///< in CSV: "distance [px]" (io::TableEntry)
        QString fileName;                   ///< to suggest, without an ending
    };
    /// What there is to export now; called whenever the dialog opens.
    using ExportSource = std::function<std::vector<ExportItem>()>;
    /// A source's items, under its heading.
    struct ExportGroup {
        QString id;
        QString section;
        std::vector<ExportItem> items;
    };
    /// Offers what `source` returns, under the heading `section` (usually the
    /// panel's title). Re-adding an id replaces it.
    void addExports(const QString& id, const QString& section, ExportSource source);
    void removeExports(const QString& id);
    /// Everything there is to export now, sources without any left out.
    std::vector<ExportGroup> exports() const;
    /// Opens the dialog above `parent` with items of the source `id` ticked:
    /// those with `keys`, else its first.
    void openExport(QWidget* parent, const QString& id, const QStringList& keys = {});

    // --- for the application ---------------------------------------------
    /// Runs a remote method; plugin "" + "list" lists them. Throws
    /// remote::RemoteError (NotFound, BadRequest).
    remote::PluginResult callRemote(const std::string& plugin, const std::string& method,
                                    const std::string& paramsJson);
    /// Called by the application when the ROIs of what is shown changed.
    void notifyRoisChanged() { emit roisChanged(); }
    /// Called by the application when targets were opened, closed, or changed
    /// (their pixels, turns, trims or ROIs).
    void notifyTargetsChanged() { emit targetsChanged(); }
    void notifyTargetRenamed(const QString& from, const QString& to) { emit targetRenamed(from, to); }
    /// Called by the application when a file was opened or closed.
    void notifyFileChanged() { emit fileChanged(); }
    /// Called by the application when the user picked an entry of the file.
    void notifyEntrySelected(int entry) { emit entrySelected(entry); }
    /// PluginManager, before initialize(): `plugin` has id `id`.
    void registerPlugin(const Plugin& plugin, const QString& id) { ids_[&plugin] = id; }
    /// Called by the application when the entry on screen (PluginMemory's
    /// Entry scope) changed: another HDU, the mosaic, a target, nothing.
    void notifyShownEntryChanged() { emit shownEntryChanged(); }
    /// Plugins loaded (id, name), for "list".
    void setPluginList(std::vector<std::pair<QString, QString>> plugins) { pluginList_ = std::move(plugins); }

signals:
    /// Another of the window's views became current (setImageView): what is
    /// shown, the canvas and the view rectangle are now that view's.
    void currentViewChanged();
    /// A click (no drag) on the current view's canvas, in frame coordinates.
    void canvasClicked(QPointF frame);
    /// The pixels on screen changed: new frame or data, plane, layer visibility.
    void dataChanged();
    /// Levels, stretch or colour map may have changed (the image was redrawn).
    void displayChanged();
    void viewChanged();
    /// The current view's axes show other coordinates (ImageView::world(),
    /// worldAxes()).
    void axesChanged();
    /// ROIs or other regions (header sections, plugin regions) changed.
    void roisChanged();
    /// Targets were opened, closed or changed, also ones not on screen:
    /// targetStamp() tells which.
    void targetsChanged();
    void targetRenamed(const QString& from, const QString& to);
    void cursorMoved(QPointF frame);
    void cursorLeft();
    /// Another file was opened, or the file was closed (file() may be null).
    void fileChanged();
    /// The user picked entry `entry` of file() in the HDU list (an image, a
    /// table, ...), or opening a file without images selected its first table.
    void entrySelected(int entry);
    void seriesListChanged();
    void seriesChanged(const QString& id);
    /// requestSeries(): connected to by plugins that show series.
    void seriesRequested(const QString& id);
    /// plotSeries(): connected to by the Plot plugin.
    void plotRequested(const fv::Series& series, const QString& section);
    /// Tables were added, removed or given another title.
    void tableListChanged();
    /// Another table was offered under `id`.
    void tableChanged(const QString& id);
    /// showTable(): connected to by the Table plugin.
    void tableRequested(const QString& id);
    /// What PluginMemory's Entry scope refers to changed, or whether memory
    /// is available: plugins with per-file memory read it again.
    void shownEntryChanged();

private:
    friend class PluginMemory;
    std::map<const Plugin*, QString> ids_;
    ImageView* view_;
    void connectView();
    void snapshotOthers();   ///< on every view but the current one
    std::vector<QMetaObject::Connection> viewConnections_;
    std::vector<QPointer<CanvasTool>> tools_;   // added by plugins; on the current canvas
    Backend backend_;
    std::map<std::pair<std::string, std::string>, RemoteMethod> methods_;
    std::vector<std::pair<QString, QString>> pluginList_;
    struct SeriesEntry {
        SeriesInfo info;
        SeriesSource fetch;
    };
    std::vector<SeriesEntry> series_;
    struct TableEntry {
        TableInfo info;
        std::shared_ptr<fv::TableReader> table;
    };
    std::vector<TableEntry> tables_;
    struct ExportEntry {
        QString id;
        QString section;
        ExportSource source;
    };
    std::vector<ExportEntry> exports_;
};

} // namespace fv::ui
