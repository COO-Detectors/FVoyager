#pragma once
// Histogram plugin: detailed value histograms of the whole image, the
// visible area, each ROI and each layer, of what the view shows or of chosen
// targets, with bin, range, log, cumulative and density control, CSV export,
// model fits of one (FitDialog) or all of them (FitTable), and the plotted
// data available to Python (viewer.histogram()).


#include "fv/core/Analysis.h"
#include "fv/core/Fit.h"
#include "fv/core/Series.h"
#include "fv/core/remote/RemoteApi.h"
#include "fv/ui/CanvasView.h"
#include "fv/ui/PlotRange.h"
#include "fv/ui/plugin/LatestTask.h"
#include "fv/ui/plugin/Plugin.h"
#include "fv/ui/plugin/PluginHost.h"
#include "fv/ui/plugin/PluginSettings.h"

#include <QByteArray>
#include <QColor>
#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QWidget>

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QSpinBox;
class QTimer;
class QToolButton;
class QTreeWidgetItem;
class QwtPlotMarker;

namespace fv::ui {
class CurveList;
class PluginHost;
class SeriesPlot;
class TargetPicker;
}

namespace fv::plugins::histogram {

class FitDialog;
class FitTable;

enum class RangeMode { Data, Levels, Manual };

struct Settings {
    /// The main histogram: "image", "view", "roi:<name>" or "layer:<name>", or
    /// the key of one kept to a target (Kept).
    QString source = QStringLiteral("image");
    fv::BinRule binRule = fv::BinRule::FreedmanDiaconis;
    int bins = 64;                               ///< for BinRule::Count
    double binWidth = 1.0;                       ///< for BinRule::Width
    double entropyM = fv::kDefaultEntropyM;      ///< for BinRule::Entropy (fv::BinChoice::entropyM)
    RangeMode range = RangeMode::Data;
    double low = 0.0;                            ///< for RangeMode::Manual
    double high = 1.0;
    bool log = true;                             ///< logarithmic count axis
    bool cumulative = false;
    bool density = false;                        ///< plotted per pixel counted and unit of value
    bool sameBins = false;                       ///< those plotted share their edges (fv::commonBins)
    bool perLayer = false;                       ///< one of each visible layer is listed
};

/// What is plotted.
struct Result {
    QString key;      ///< of the list's entry: `source`, or that of a kept one
    QString source;
    QString target;
    std::size_t plane = 0;
    double low = 0.0;
    double high = 0.0;
    fv::ValueHistogram histogram;
    bool widened = false;   ///< integer/width bins merged to stay within kMaxHistogramBins
    bool shared = false;    ///< with the edges of others (Settings::sameBins)
    QString error;   ///< why it is empty, e.g. "no ROI named ..."
};

/// A histogram kept to a target, whatever the view shows.
struct Kept {
    QString source;   ///< "image", "view", "roi:<name>" or "layer:<name>"
    QString owner;    ///< the target whose ROI it is; empty: no ROI
    QString target;   ///< whose pixels are counted, at the same coordinates
    std::optional<fv::Region> area;   ///< the ROI as last seen, should it or its target go
    QString key() const;
};

/// How a histogram is fitted (the Fit dialog): the model, statistic and
/// options last used are kept in the plugin's settings.
struct FitSettings {
    std::string model = "gauss";
    fv::FitStatistic statistic = fv::FitStatistic::Poisson;
    bool integrate = false;   ///< integrate the model over each bin
    bool autoRefit = true;    ///< refit a shown fit when the histogram changes; the same for every fit
    std::optional<fv::ui::PlotRange> range;   ///< none: every bin
    /// What the user set for each parameter, by model then parameter name.
    std::map<std::string, std::map<std::string, fv::FitParameterSpec>> parameters;

    /// The specs of the model in use.
    const std::map<std::string, fv::FitParameterSpec>& specs() const;
    QJsonObject toJson() const;
    static FitSettings fromJson(const QJsonObject& json, FitSettings defaults);
};

/// One of the fits of the histogram shown, e.g. of one of its peaks. They are
/// kept with each file (all but the results), and are the same whichever
/// histogram is selected.
struct Fit {
    int key = -1;
    QString name = {};     ///< no two alike
    QColor color = {};
    FitSettings settings = {};
    bool shown = false;   ///< fitted and drawn; then it has a result or an error
    bool stale = false;   ///< the histogram changed since (and it was not refitted)
    bool integrated = false;   ///< the result's settings.integrate; the box can change since
    std::optional<fv::FitResult> result = {};
    QString error = {};
};

/// One fit of one histogram, of those fitted together (Panel::fitAll).
struct ListedFit {
    QString key;      ///< of the list's entry
    int fitKey = -1;
    QString name;     ///< of the fit
    QString source;
    QString area;     ///< what is counted, for the user
    QString target;
    std::uint64_t total = 0;
    std::optional<fv::FitResult> fit;
    QString error;    ///< why there is none
    std::uint64_t revision = 0;   ///< of the histogram fitted
};

class Panel : public QWidget {
    Q_OBJECT

public:
    Panel(fv::ui::PluginHost& host, fv::ui::PluginSettings store, fv::ui::PluginMemory memory,
          QWidget* parent = nullptr);
    /// The histograms plotted, and the open fit windows' results.
    std::vector<fv::ui::PluginHost::ExportItem> exports();
    /// Opens the export dialog above `parent` with those of `keys` ticked.
    void openExport(QWidget* parent, const QStringList& keys);

    const Settings& settings() const { return settings_; }
    /// Applies settings given as JSON (remote API), fit settings included,
    /// and fits or clears the fit if asked; throws RemoteError.
    /// `run` false: `fits` are listed, not fitted.
    void applyJson(const QJsonObject& params, bool run = true);
    /// The histogram for the current settings, recomputed if out of date.
    const Result& result();
    /// The counts of one listed histogram, computed if out of date.
    fv::Series series(const QString& source);
    fv::Series series() { return series(settings_.source); }
    QJsonObject resultJson();   ///< with "fit" or "fit_error" while a fit is shown
    /// The histogram shown, as it is (not recomputed): for the Fit dialog.
    const Result& shownResult() const { return result_; }
    bool logAxis() const { return settings_.log; }
    /// How the panel's plot draws it, for the Fit dialog to do the same.
    struct Look {
        QColor color;
        double width = 0.0;
        friend bool operator==(const Look&, const Look&) = default;
    };
    const Look& shownLook() const { return look_; }

    // Fitting (the Fit dialog drives these).
    /// At least one. The functions after chooseFit() are about the chosen one.
    const std::vector<Fit>& namedFits() const { return named_; }
    const Fit& chosenFit() const;
    void chooseFit(int key);
    /// Another, with the settings of the chosen one, which it then is.
    void addFit();
    void removeFit(int key);   ///< the last one stays
    void renameFit(int key, const QString& name);   ///< made unlike the others
    void setFitColor(int key, const QColor& color);
    void setFitShown(int key, bool on);   ///< fits it, or takes its result away
    const FitSettings& fitSettings() const { return chosenFit().settings; }
    /// Stores them (settings and file memory) and redraws the range.
    void setFitSettings(const FitSettings& fit);
    /// Fits the histogram shown, and those shown that are out of date; the
    /// result (or the error) is shown on the plot and below it.
    void runFit();
    void clearFit() { setFitShown(chosenFit().key, false); }
    void clearFits();   ///< of every one
    const std::optional<fv::FitResult>& fitResult() const { return chosenFit().result; }
    const QString& fitError() const { return chosenFit().error; }
    bool fitShown() const { return chosenFit().shown; }
    bool fitStale() const { return chosenFit().stale; }
    /// Start values guessed from the histogram shown, in the fit range.
    /// Throws std::invalid_argument.
    std::vector<double> guessFit() const;
    /// The display levels, low ≤ high: a fit range to start from.
    fv::ui::PlotRange displayLevels() const;
    void openFitDialog();

    /// Fits every histogram plotted (the main one if none is) with each named
    /// fit: the start values are guessed from each. `wait` computes those
    /// out of date first.
    void fitAll(bool wait = false);
    const std::vector<ListedFit>& fits() const { return fits_; }
    /// Histograms or settings changed since (and they were not fitted again).
    bool fitsStale() const { return fitsStale_; }
    void openFitTable();
    /// Makes a listed one the main one, as a click in the list does.
    void select(const QString& key);
    /// Settings, then every fit as JSON, with their covariances; for Python.
    fv::remote::PluginResult fitAllRemote(const QJsonObject& params);

public slots:
    /// Pick Range on every plot showing the fit range.
    void setPicking(bool picking);

signals:
    void histogramChanged();
    void lookChanged();   ///< shownLook()
    void fitSettingsChanged();
    void fitChanged();
    void pickingChanged(bool picking);
    void fitsChanged();

public slots:
    /// Whether it can be seen: not closed, nor behind another tab. While it
    /// can, Grey Others greys the ROIs on the image too.
    void setOnScreen(bool on);

protected:
    void showEvent(QShowEvent* event) override;

private:
    void setSettings(const Settings& settings);   ///< updates the controls, recomputes
    void readControls();
    void syncControls();
    void refreshSources();   ///< the list: the image, the view and the ROIs
    QString sourceName(const QString& source) const;   ///< for the user, with the target of a kept one
    QString areaName(const QString& source) const;     ///< without
    const Kept* kept(const QString& key) const;        ///< null: it follows the view
    bool closed(const QString& key) const;             ///< kept to a target that is
    /// The source a list entry is of, and the target whose ROI that is.
    std::pair<QString, QString> sourceOf(const QString& key) const;
    std::vector<QString> keptTo(const QString& source, const QString& owner) const;
    void setKeptTo(const std::vector<QString>& targets);   ///< those selected
    void targetsChanged();
    void renameTarget(const QString& from, const QString& to);
    bool listed(const QString& source) const;
    void listPicked();
    void itemChanged(QTreeWidgetItem* item, int column);
    void setPlotted(const QString& source, bool on);
    std::vector<QString> picked() const;   ///< those selected in the list
    void chooseColor();
    void greyRois();   ///< on the image, those not selected
    void deleteSelected();   ///< takes those of ROIs, layers and targets off the list
    bool removable(const QString& source) const;
    void setPerLayer(bool on);
    void showListMenu(const QPoint& pos);
    void requestFft();       ///< of the main one
    /// Marks these out of date (all of them: empty `source`), and has those
    /// needed recomputed.
    void invalidate(int delayMs = 0, const QString& source = {});
    void invalidate(int delayMs, const std::function<bool(const QString& key)>& which);
    bool stale(const QString& source) const;
    /// Stale, or its bins are not those it should have (sameBins).
    bool due(const QString& source) const;
    /// The bins shared by those plotted; none: each has its own.
    std::optional<fv::CommonBins> sharedBins() const;
    bool sharesBins(const QString& source) const;
    /// Those to keep up to date: the main one, and while visible those plotted.
    std::vector<QString> needed() const;
    /// Recomputes what is needed and out of date.
    void recompute();
    /// Computes these; for a server's target in the background (shown when
    /// they arrive) unless `wait`.
    void compute(std::vector<QString> sources, bool wait);
    struct Done;
    void apply(std::vector<Done> results);
    /// Offers every histogram made as a data series ("histogram:<source>").
    void publishSeries();
    void mainChanged();   ///< another histogram, or another result, is the main one
    std::vector<const Result*> plottedResults() const;
    void updatePlot();
    void updateLevelMarkers();
    /// The histograms plotted as a table, and what is known of each.
    std::shared_ptr<fv::MemoryTable> table() const;
    fv::Metadata tableNotes() const;
    void copy();
    void recallFit();      ///< from the file's memory, if it has some
    void rememberFits();   ///< in it
    /// Another list, from the file's memory or Python; never empty. A result
    /// stays with the name it had.
    void setNamedFits(std::vector<Fit> fits);
    Fit* namedFit(int key);
    void fit(Fit& f);      ///< the histogram shown
    QString freeName(const QString& wanted, int except = -1) const;
    /// Settings of a fit as Python gives them, checked. `rangeKey`: their name
    /// for the range.
    void readFitJson(const QJsonObject& p, const char* rangeKey, FitSettings& f) const;
    void updateFitPlot();  ///< the fitted curve and the line below the plot
    /// A fit of `h`, or why there is none. `ownStarts`: start values set by the
    /// user are left out, for they are another histogram's.
    std::vector<double> guessFit(const Result& r, const FitSettings& settings) const;
    std::pair<std::optional<fv::FitResult>, QString> fitOf(const Result& r, const FitSettings& settings,
                                                           bool ownStarts) const;
    std::vector<QString> fittedKeys() const;   ///< by Fit All: those plotted, or the main one
    void updateFits();     ///< the table's, where something changed

    fv::ui::PluginHost& host_;
    fv::ui::PluginSettings store_;
    fv::ui::PluginMemory memory_;
    std::vector<Fit> named_;
    int chosen_ = -1;    ///< its key
    int nextFit_ = 0;
    std::vector<QwtPlotMarker*> fitLabels_;   ///< on the plot, which owns them
    QPointer<FitDialog> fitDialog_;
    std::vector<ListedFit> fits_;
    bool fitsStale_ = false;
    QPointer<FitTable> fitTable_;
    Settings settings_;
    Result result_;   ///< the main one's (settings_.source)
    struct Computed {
        Result result;
        bool stale = true;
        std::optional<fv::Binning> own;       ///< the bins it has or would have alone; none: no values
        std::optional<fv::CommonBins> bins;   ///< the shared ones it was counted with
        bool ownDue = false;                  ///< moved since `own` was found
        std::uint64_t revision = 0;
    };
    std::uint64_t revision_ = 0;
    std::map<QString, Computed> results_;   ///< by source, once made
    std::set<QString> computing_;           ///< on the worker thread
    std::set<QString> plotted_{QStringLiteral("image")};
    std::set<QString> deleted_;             ///< ROIs and layers left off the list
    std::set<QString> layersSeen_;          ///< listed before: those new are plotted
    std::vector<Kept> kept_;
    std::map<QString, QByteArray> stamps_;  ///< of the targets they are kept to, when last counted
    Look look_;
    std::map<QString, QColor> colors_;   ///< by source; an ROI's is the ROI's own
    bool onScreen_ = false;
    QPointer<fv::ui::CanvasView> greyedOn_;   ///< the canvas with ROIs greyed
    std::map<QString, fv::Region> rois_;   ///< by source, as last told of
    std::set<QString> offered_;             ///< to other plugins
    QTimer* timer_ = nullptr;
    QTimer* settle_ = nullptr;   ///< runs while an ROI is moved: shared bins stay as they were
    fv::ui::LatestTask* task_ = nullptr;   ///< server targets: computed off the GUI thread

    fv::ui::CurveList* list_ = nullptr;
    QToolButton* delete_ = nullptr;
    QComboBox* binRule_ = nullptr;
    QSpinBox* bins_ = nullptr;
    QLineEdit* binWidth_ = nullptr;
    QDoubleSpinBox* entropyM_ = nullptr;
    QComboBox* range_ = nullptr;
    QLineEdit* low_ = nullptr;
    QLineEdit* high_ = nullptr;
    QCheckBox* log_ = nullptr;
    QCheckBox* cumulative_ = nullptr;
    QCheckBox* density_ = nullptr;
    QCheckBox* sameBins_ = nullptr;
    QCheckBox* perLayer_ = nullptr;
    fv::ui::TargetPicker* targets_ = nullptr;
    QLabel* info_ = nullptr;
    QLabel* fitInfo_ = nullptr;
    fv::ui::SeriesPlot* plot_ = nullptr;
    fv::ui::RangeOverlay* rangeOverlay_ = nullptr;
    QwtPlotMarker* lowMarker_ = nullptr;
    QwtPlotMarker* highMarker_ = nullptr;
};

class Plugin : public QObject, public fv::ui::Plugin {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID FV_PLUGIN_IID FILE "histogram.json")
    Q_INTERFACES(fv::ui::Plugin)

public:
    void initialize(fv::ui::PluginHost& host) override;

private:
    Panel* panel_ = nullptr;
};

} // namespace fv::plugins::histogram
