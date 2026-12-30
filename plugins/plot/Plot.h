#pragma once
// Plot plugin: curves of 1-D data over one another. It lists what the other
// panels plot (PluginHost::seriesList: cut lines, the histogram, …), shown
// when ticked and then kept up to date, and the curves sent to it
// (PluginHost::plotSeries: table columns), which stay as they are, as do
// copies of the others. Functions can be fitted to any of them (FitDialog.h).

#include "fv/core/CurveFit.h"
#include "fv/core/Series.h"
#include "fv/ui/PlotRange.h"
#include "fv/ui/SeriesPlot.h"
#include "fv/ui/plugin/Plugin.h"
#include "fv/ui/plugin/PluginHost.h"
#include "fv/ui/plugin/PluginSettings.h"

#include <QObject>
#include <QPointer>
#include <QString>
#include <QWidget>

#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

class QCheckBox;
class QComboBox;
class QLabel;
class QTimer;
class QToolButton;
class QTreeWidgetItem;

namespace fv::ui {
class CurveList;
class LatestTask;
class PluginHost;
}

namespace fv::plugins::plot {

class FitDialog;

/// What to fit to a curve.
struct FitSettings {
    std::string model = "line";   ///< a ready-made model's id, or a formula
    std::optional<fv::ui::PlotRange> range;   ///< none: every point
    bool robust = false;
    /// What is said of the parameters, by model; every typed formula shares
    /// one, so that it can be edited without losing them.
    std::map<std::string, std::map<std::string, fv::FitParameterSpec>> parameters;

    /// The key into `parameters` for the model.
    std::string parametersKey() const;
    std::map<std::string, fv::FitParameterSpec> specs() const;   ///< the model's own
    friend bool operator==(const FitSettings&, const FitSettings&) = default;
};

/// A model fitted, or to be fitted, to a curve.
struct Fit {
    int key = 0;
    FitSettings settings;
    QColor color;
    bool visible = true;
    bool wanted = false;      ///< waits to be fitted, or is being
    bool stale = false;       ///< the points or the settings have changed since the result
    int serial = 0;           ///< grows with every such change
    QString error;            ///< why it could not be fitted; there is no result then
    std::optional<fv::CurveFitResult> result;
    fv::CurveResiduals residuals;
    fv::Series line;          ///< the result, to draw
};

/// A curve of the panel's list.
struct Entry {
    int key = 0;         ///< its own, for as long as it is listed
    QString section;
    QString id;          ///< the series it follows; empty: a curve of its own
    QString offered;     ///< the title it is offered under
    QString name;        ///< given by the user; empty: the series' title
    QString problem;     ///< why there is nothing to plot
    bool made = true;    ///< what it follows exists (PluginHost::setSeriesMade)
    bool stale = true;   ///< what it follows has changed since it was read
    fv::ui::PlotCurve curve;
    std::vector<Fit> fits;

    bool follows() const { return !id.isEmpty(); }
    QString title() const;
    /// It is ticked and has something to plot.
    bool shown() const { return curve.visible && curve.series.size() > 0; }
};

/// A line through a model's values from `low` to `high`, to draw on linear
/// and logarithmic axes.
fv::Series modelLine(const fv::CurveModel& model, const std::vector<double>& values, double low, double high);

class Panel : public QWidget {
    Q_OBJECT

public:
    Panel(fv::ui::PluginHost& host, fv::ui::PluginSettings store, QWidget* parent = nullptr);
    /// The curves shown, and the fits of the Fit window, for the export dialog.
    std::vector<fv::ui::PluginHost::ExportItem> exports();
    /// Opens the dialog above `parent` with those of `keys` ticked.
    void openExport(QWidget* parent, const QStringList& keys);

    /// Adds a curve under the heading `section`, shows everything and selects it.
    void add(const fv::Series& series, const QString& section);
    /// Its curves are the list's entries, in order, those not ticked hidden;
    /// then the fits shown.
    fv::ui::SeriesPlot* plot() const { return plot_; }

    // --- Fits. A curve and a fit of it are named by their keys; those that
    // are gone are ignored.
    const std::vector<Entry>& entries() const { return entries_; }
    const Entry* entry(int key) const;
    const Fit* fit(int key, int fit) const;
    /// Another fit of the curve, set up as `like` is if there is one; returns its key.
    int addFit(int key, int like = -1);
    void removeFit(int key, int fit);
    void setFitSettings(int key, int fit, FitSettings settings);
    void setFitVisible(int key, int fit, bool visible);
    void setFitColor(int key, int fit, const QColor& color);
    /// Fits in the background; fitsChanged() when it is done.
    void runFit(int key, int fit);
    bool fitting() const;
    /// Fit again when the points or the settings change, what was fitted once.
    bool autoRefit() const { return autoRefit_; }
    void setAutoRefit(bool on);
    /// Leaves a point out of the fits; only of a curve that follows no other.
    void setExcluded(int key, std::size_t point, bool excluded);
    void includeAll(int key);
    /// Opens the Fit window for the selected curve or fit, else the first curve shown.
    void openFits();

signals:
    /// Curves came, went, or have other data or names.
    void curvesChanged();
    /// A fit was added, removed, set up otherwise, or is done.
    void fitsChanged();
    /// One curve, or one fit, was selected in the list.
    void curveSelected(int key);
    void fitSelected(int key, int fit);

protected:
    void showEvent(QShowEvent* event) override;

private:
    using FitKeys = std::set<std::pair<int, int>>;   // a curve's key and its fit's

    Entry* find(int key);
    Fit* find(int key, int fit);
    void pointsChanged(Entry& entry);
    void startFits();
    void showFits();
    void refreshOffered();
    void sourceChanged(const QString& id);
    void readStale();
    void read(Entry& entry);
    void insert(Entry entry);
    void keepCopy();
    void removeSelected();
    void rebuildList(const std::set<int>& selectedKeys, const FitKeys& selectedFits = {});
    void syncList();
    void syncFitItems(const FitKeys& selected);
    void updatePlot();
    void itemChanged(QTreeWidgetItem* item);
    void styleChosen();
    void chooseColor();
    void updateControls();
    void showPoint(int curve, qsizetype point);
    void copy();
    QColor freshColor() const;
    std::vector<std::size_t> selected() const;   ///< the curves: indices of entries_
    std::set<int> selectedKeys() const;
    FitKeys selectedFits() const;

    fv::ui::PluginHost& host_;
    fv::ui::SeriesPlot* plot_ = nullptr;
    fv::ui::CurveList* list_ = nullptr;
    QTreeWidgetItem* fitSection_ = nullptr;   // of the list, the last; null: no fits
    QTimer* timer_ = nullptr;
    fv::ui::PluginSettings store_;
    fv::ui::LatestTask* fitter_ = nullptr;
    QPointer<FitDialog> dialog_;
    QToolButton* keep_ = nullptr;
    QToolButton* fit_ = nullptr;
    QComboBox* style_ = nullptr;
    QCheckBox* logX_ = nullptr;
    QCheckBox* logY_ = nullptr;
    QToolButton* color_ = nullptr;
    QToolButton* remove_ = nullptr;
    QToolButton* copy_ = nullptr;
    QToolButton* export_ = nullptr;
    QLabel* fits_ = nullptr;   // the results
    QLabel* info_ = nullptr;
    std::vector<Entry> entries_;    // by section; in one, what is followed first
    std::set<QString> collapsed_;   // sections
    QString reading_;               // the id being read
    int nextKey_ = 0;
    int nextFit_ = 0;
    bool autoRefit_ = false;
};

class Plugin : public QObject, public fv::ui::Plugin {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID FV_PLUGIN_IID FILE "plot.json")
    Q_INTERFACES(fv::ui::Plugin)

public:
    void initialize(fv::ui::PluginHost& host) override;

private:
    Panel* panel_ = nullptr;
};

} // namespace fv::plugins::plot
