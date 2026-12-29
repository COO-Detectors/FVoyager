#include "Histogram.h"

#include "FitDialog.h"
#include "FitTable.h"

#include "fv/core/Error.h"
#include "fv/core/FrameServer.h"
#include "fv/ui/CurveList.h"
#include "fv/ui/ImageView.h"
#include "fv/ui/PlotNavigator.h"
#include "fv/ui/SeriesPlot.h"
#include "fv/ui/TargetPicker.h"
#include "fv/ui/plugin/PluginHost.h"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDockWidget>
#include <QDoubleSpinBox>
#include <QDoubleValidator>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QSplitter>
#include <QTextStream>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <qwt_plot_marker.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <tuple>

namespace fv::plugins::histogram {

namespace {

using fv::remote::RemoteError;

constexpr int kViewDelayMs = 150;   // panning emits many view changes
constexpr int kSettleMs = 250;      // an ROI is let go

const char* rangeName(RangeMode r) {
    switch (r) {
    case RangeMode::Levels: return "levels";
    case RangeMode::Manual: return "manual";
    default: return "data";
    }
}

constexpr int kSourceRole = Qt::UserRole;   // of a list item
constexpr int kPlotColumn = 1;
constexpr int kTargetColumn = 2;
constexpr QChar kSeparator(0x1f);   // of a kept histogram's key: in no name

QString roiName(const QString& source) { return source.startsWith("roi:") ? source.mid(4) : QString(); }
QString layerName(const QString& source) { return source.startsWith("layer:") ? source.mid(6) : QString(); }

/// The source of each layer, by its name; of those that share one, also by
/// their place.
std::vector<QString> layerSources(const fv::Frame& frame) {
    std::map<std::string, int> uses;
    for (const fv::Layer& l : frame.layers()) ++uses[l.name];
    std::vector<QString> out;
    for (std::size_t i = 0; i < frame.layers().size(); ++i) {
        const fv::Layer& l = frame.layers()[i];
        QString name = QString::fromStdString(fv::turnKey(l, i));
        if (!l.name.empty() && uses[l.name] > 1) name += QStringLiteral(" #%1").arg(i);
        out.push_back(QStringLiteral("layer:") + name);
    }
    return out;
}

/// Those worth listing one by one: visible, and not the only one.
std::vector<QString> listedLayers(const fv::Frame& frame) {
    std::vector<QString> out = layerSources(frame);
    for (std::size_t i = out.size(); i-- > 0;)
        if (!frame.layers()[i].visible || !frame.layers()[i].hasPixels()) out.erase(out.begin() + static_cast<std::ptrdiff_t>(i));
    if (out.size() < 2) out.clear();
    return out;
}

bool oneBinFilled(const fv::ValueHistogram& h) {
    int filled = 0;
    double before = h.cumulative ? static_cast<double>(h.below) : 0.0;
    for (double n : h.counts) {
        filled += n > before ? 1 : 0;
        if (h.cumulative) before = n;
    }
    return filled < 2;
}

bool sameSpec(const std::optional<fv::CommonBins>& a, const std::optional<fv::CommonBins>& b) {
    if (!a || !b) return !a && !b;
    return a->spec.low == b->spec.low && a->spec.high == b->spec.high && a->spec.bins.rule == b->spec.bins.rule &&
           a->spec.bins.count == b->spec.bins.count && a->spec.bins.width == b->spec.bins.width;
}

/// Adds a 1-D array to a reply; empty ones are left out (images cannot be
/// empty; the Python client fills them in).
void addArray(fv::remote::PluginResult& result, const std::string& name, const std::vector<double>& values) {
    if (values.empty()) return;
    dip::Image image({values.size()}, 1, dip::DT_DFLOAT);
    std::copy(values.begin(), values.end(), static_cast<double*>(image.Origin()));
    result.arrays.push_back({name, image, {}, {}, {}});
}

double number(const QJsonValue& v, const char* key) {
    if (!v.isDouble() || !std::isfinite(v.toDouble()))
        throw RemoteError(RemoteError::Code::BadRequest, std::string("histogram: '") + key + "' must be a number");
    return v.toDouble();
}

/// Fills r's histogram (or error) from the frame: on a worker thread for a
/// server's target.
void computeHistogram(Result& r, const fv::Frame& frame, const std::optional<fv::Region>& area,
                      const fv::HistogramSpec& spec) {
    try {   // a target on a server: computed there, and that can fail
        fv::FrameHistogram h = fv::frameHistogram(frame, r.plane, area, spec);
        r.low = h.low;
        r.high = h.high;
        r.widened = h.widened;
        r.histogram = std::move(h.histogram);
        if (r.histogram.total == 0) r.error = Panel::tr("no valid pixels");
    } catch (const std::exception& e) {
        r.error = QString::fromStdString(e.what());
    }
}

/// What turns a count into a density: the fraction of all pixels counted, also
/// those outside the range (so the range does not change it), per unit of
/// value; of a cumulative count, into the fraction.
double densityScale(const fv::ValueHistogram& h) {
    if (h.counts.empty() || h.total == 0) return 1.0;
    const double width = (h.edges.back() - h.edges.front()) / static_cast<double>(h.counts.size());
    return 1.0 / (static_cast<double>(h.total) * (h.cumulative ? 1.0 : width));
}

/// Its counts, or densities.
fv::Series countSeries(const Result& r, bool density) {
    const fv::ValueHistogram& h = r.histogram;
    fv::Series s;
    s.title = (r.target.isEmpty() ? Panel::tr("Histogram (%1)").arg(r.source)
                                  : Panel::tr("Histogram (%1, %2)").arg(r.source, r.target))
                  .toStdString();
    s.x = {Panel::tr("value").toStdString(), {}};
    if (density) s.y = {(h.cumulative ? Panel::tr("cumulative fraction") : Panel::tr("density")).toStdString(), {}};
    else s.y = {(h.cumulative ? Panel::tr("cumulative count") : Panel::tr("count")).toStdString(), {}};
    if (!h.counts.empty()) s.position = fv::Series::Bins{h.edges};
    std::vector<double> values = h.counts;
    if (density)
        for (double& v : values) v *= densityScale(h);
    s.values = std::move(values);
    return s;
}

/// "fit: no bins in the fit range" -> "no bins in the fit range".
QString fitMessage(const std::exception& e) {
    QString text = QString::fromStdString(e.what());
    if (text.startsWith(QStringLiteral("fit: "))) text = text.mid(5);
    return text;
}

const char* unitName(fv::FitUnit unit) {
    switch (unit) {
    case fv::FitUnit::Counts: return "counts";
    case fv::FitUnit::Data: return "data";
    case fv::FitUnit::PerData: return "per_data";
    case fv::FitUnit::PerData2: return "per_data2";
    default: return "none";
    }
}

RemoteError bad(const std::string& text) { return RemoteError(RemoteError::Code::BadRequest, "histogram: " + text); }

std::string fitModelId(const QJsonValue& v) {
    const std::string id = v.toString().toStdString();
    if (fv::findFitModel(id)) return id;
    std::string ids;
    for (const fv::FitModelInfo& m : fv::fitModels()) ids += (ids.empty() ? "" : ", ") + m.id;
    throw bad("no fit model \"" + id + "\" (models: " + ids + ")");
}

/// Every model and its parameters, for viewer.fit_models().
QJsonObject modelsJson() {
    QJsonArray models;
    for (const fv::FitModelInfo& m : fv::fitModels()) {
        QJsonArray params;
        for (const fv::FitParameterInfo& p : m.parameters) {
            QJsonObject o{{"name", QString::fromStdString(p.name)},
                          {"label", QString::fromStdString(p.label)},
                          {"unit", unitName(p.unit)},
                          {"description", QString::fromStdString(p.description)}};
            if (p.lower) o["lower"] = *p.lower;
            if (p.upper) o["upper"] = *p.upper;
            params.append(o);
        }
        models.append(QJsonObject{{"id", QString::fromStdString(m.id)},
                                  {"name", QString::fromStdString(m.name)},
                                  {"description", QString::fromStdString(m.description)},
                                  {"parameters", params}});
    }
    return QJsonObject{{"models", models}};
}

/// JSON has no NaN: unknown values go as null.
QJsonValue finiteOrNull(double v) { return std::isfinite(v) ? QJsonValue(v) : QJsonValue(); }

QJsonObject fitJson(const fv::FitResult& r) {
    QJsonObject values, errors, fixed, start, derived;
    QJsonArray names;
    for (std::size_t i = 0; i < r.names.size(); ++i) {
        const QString name = QString::fromStdString(r.names[i]);
        names.append(name);
        values[name] = finiteOrNull(r.values[i]);
        errors[name] = finiteOrNull(r.errors[i]);
        fixed[name] = static_cast<bool>(r.fixed[i]);
        start[name] = finiteOrNull(r.start[i]);
    }
    for (const auto& [name, value] : r.derived) derived[QString::fromStdString(name)] = finiteOrNull(value);
    return QJsonObject{{"model", QString::fromStdString(r.model)},
                       {"names", names},
                       {"values", values},
                       {"errors", errors},
                       {"fixed", fixed},
                       {"start", start},
                       {"derived", derived},
                       {"statistic", fv::fitStatisticName(r.statistic)},
                       {"statistic_value", finiteOrNull(r.statisticValue)},
                       {"ndf", r.ndf},
                       {"bins", static_cast<qint64>(r.bins)},
                       {"low", r.low},
                       {"high", r.high},
                       {"iterations", r.iterations},
                       {"converged", r.converged},
                       {"message", QString::fromStdString(r.message)}};
}

std::optional<double> numberOrNone(const QJsonValue& v) {
    if (v.isDouble() && std::isfinite(v.toDouble())) return v.toDouble();
    return std::nullopt;
}

} // namespace

QString Kept::key() const { return source + kSeparator + owner + kSeparator + target; }

const std::map<std::string, fv::FitParameterSpec>& FitSettings::specs() const {
    static const std::map<std::string, fv::FitParameterSpec> none;
    const auto it = parameters.find(model);
    return it == parameters.end() ? none : it->second;
}

QJsonObject FitSettings::toJson() const {
    QJsonObject json{{"model", QString::fromStdString(model)},
                     {"statistic", fv::fitStatisticName(statistic)},
                     {"integrate", integrate},
                     {"auto_refit", autoRefit}};
    if (range) json["range"] = QJsonArray{range->first, range->second};
    QJsonObject models;
    for (const auto& [id, specs] : parameters) {
        QJsonObject params;
        for (const auto& [name, spec] : specs) {
            if (spec == fv::FitParameterSpec{}) continue;
            QJsonObject p{{"fixed", spec.fixed}};
            if (spec.value) p["value"] = *spec.value;
            if (spec.lower) p["lower"] = *spec.lower;
            if (spec.upper) p["upper"] = *spec.upper;
            params[QString::fromStdString(name)] = p;
        }
        if (!params.isEmpty()) models[QString::fromStdString(id)] = params;
    }
    if (!models.isEmpty()) json["parameters"] = models;
    return json;
}

FitSettings FitSettings::fromJson(const QJsonObject& json, FitSettings f) {
    if (const std::string id = json.value("model").toString().toStdString(); fv::findFitModel(id)) f.model = id;
    if (auto s = fv::fitStatisticFromName(json.value("statistic").toString().toStdString())) f.statistic = *s;
    if (json.value("integrate").isBool()) f.integrate = json.value("integrate").toBool();
    if (json.value("auto_refit").isBool()) f.autoRefit = json.value("auto_refit").toBool();
    f.range.reset();
    if (const QJsonArray r = json.value("range").toArray(); r.size() == 2) {
        const std::optional<double> lo = numberOrNone(r[0]), hi = numberOrNone(r[1]);
        if (lo && hi && *lo < *hi) f.range = fv::ui::PlotRange{*lo, *hi};
    }
    f.parameters.clear();
    const QJsonObject models = json.value("parameters").toObject();
    for (auto m = models.begin(); m != models.end(); ++m) {
        const fv::FitModelInfo* info = fv::findFitModel(m.key().toStdString());
        if (!info) continue;
        const QJsonObject params = m.value().toObject();
        for (const fv::FitParameterInfo& p : info->parameters) {
            const QJsonObject o = params.value(QString::fromStdString(p.name)).toObject();
            if (o.isEmpty()) continue;
            fv::FitParameterSpec spec;
            spec.value = numberOrNone(o.value("value"));
            spec.fixed = o.value("fixed").toBool() && spec.value;
            spec.lower = numberOrNone(o.value("lower"));
            spec.upper = numberOrNone(o.value("upper"));
            f.parameters[info->id][p.name] = spec;
        }
    }
    return f;
}

Panel::Panel(fv::ui::PluginHost& host, fv::ui::PluginSettings store, fv::ui::PluginMemory memory, QWidget* parent)
    : QWidget(parent), host_(host), store_(std::move(store)), memory_(std::move(memory)) {
    // The last fit choices; the range and parameters come with each file.
    Fit first{nextFit_++, tr("Fit %1").arg(1), kFitColour};
    if (const std::string id = store_.value("fit/model").toString().toStdString(); fv::findFitModel(id))
        first.settings.model = id;
    if (auto s = fv::fitStatisticFromName(store_.value("fit/statistic").toString().toStdString()))
        first.settings.statistic = *s;
    first.settings.integrate = store_.value("fit/integrate", false).toBool();
    first.settings.autoRefit = store_.value("fit/autoRefit", true).toBool();
    chosen_ = first.key;
    named_.push_back(std::move(first));

    task_ = new fv::ui::LatestTask(this);
    timer_ = new QTimer(this);
    timer_->setSingleShot(true);
    connect(timer_, &QTimer::timeout, this, [this] {
        if (isVisible()) recompute();
    });
    settle_ = new QTimer(this);
    settle_->setSingleShot(true);
    settle_->setInterval(kSettleMs);
    connect(settle_, &QTimer::timeout, this, [this] {
        if (isVisible()) recompute();
    });

    list_ = new fv::ui::CurveList({tr("Histogram"), tr("Plot"), tr("Measured On")});
    list_->headerItem()->setToolTip(kPlotColumn, tr("Plot it"));
    list_->headerItem()->setToolTip(kTargetColumn, tr("The target whose pixels are counted; in italics: whatever the view shows"));
    list_->setRootIsDecorated(false);
    list_->setContextMenuPolicy(Qt::CustomContextMenu);
    list_->setToolTip(tr("What is counted: tick to plot it; double-click a name (or right-click) to change its colour. "
                         "The one selected is described below the plot and fitted; Shift and Ctrl select several"));
    binRule_ = new QComboBox;
    struct RuleItem {
        fv::BinRule rule;
        QString text;
        QString tip;
    };
    const RuleItem rules[] = {
        {fv::BinRule::FreedmanDiaconis, tr("Auto (Freedman–Diaconis)"),
         tr("Bin width 2·IQR/n^⅓: robust to outliers; a good default")},
        {fv::BinRule::Scott, tr("Auto (Scott)"), tr("Bin width 3.49·σ/n^⅓: best for roughly Gaussian data")},
        {fv::BinRule::Doane, tr("Auto (Doane)"), tr("Sturges corrected for skewness: suits skewed data (e.g. a bright tail)")},
        {fv::BinRule::Entropy, tr("Auto (Entropy)"),
         tr("Bin width e^h/n^(1/M) from the data's entropy h (Watts & Crow 2022); M = 2 keeps fine "
            "structure without Poisson noise. Whole-step bins for integer data")},
        {fv::BinRule::Sturges, tr("Auto (Sturges)"), tr("log₂n + 1 bins: few bins, for small samples")},
        {fv::BinRule::Rice, tr("Auto (Rice)"), tr("2·n^⅓ bins")},
        {fv::BinRule::SquareRoot, tr("Auto (√N)"), tr("√n bins")},
        {fv::BinRule::Integer, tr("One per integer"),
         tr("A bin per integer value, centred on it: for inspecting individual pixel values")},
        {fv::BinRule::Count, tr("Fixed count"), tr("A given number of bins")},
        {fv::BinRule::Width, tr("Fixed width"), tr("Bins of a given width, starting at the low end of the range")},
    };
    for (const RuleItem& item : rules) {
        binRule_->addItem(item.text, static_cast<int>(item.rule));
        binRule_->setItemData(binRule_->count() - 1, item.tip, Qt::ToolTipRole);
    }
    binRule_->setToolTip(tr("How the bins are chosen (n: values in the range). Integer and width bins are "
                            "merged into whole multiples if they would exceed %L1 bins.")
                             .arg(fv::kMaxHistogramBins));
    bins_ = new QSpinBox;
    bins_->setRange(1, static_cast<int>(fv::kMaxHistogramBins));
    bins_->setSuffix(tr(" bins"));
    binWidth_ = new QLineEdit;
    {
        auto* validator = new QDoubleValidator(binWidth_);
        validator->setLocale(QLocale::c());
        validator->setBottom(0.0);
        binWidth_->setValidator(validator);
        binWidth_->setMaximumWidth(90);
        binWidth_->setToolTip(tr("Bin width"));
    }
    entropyM_ = new QDoubleSpinBox;
    entropyM_->setRange(1.0, 10.0);
    entropyM_->setDecimals(2);
    entropyM_->setSingleStep(0.1);
    entropyM_->setPrefix(tr("M = "));
    entropyM_->setToolTip(tr("The histogram holds (1/M)·log n of entropy, so larger M gives wider bins.\n"
                             "Below 2 the bins over-resolve and Poisson noise shows; 2 to 3 is well binned;\n"
                             "above 3 shape is lost (3 matches Scott's rule). Default 2."));
    range_ = new QComboBox;
    range_->addItems({tr("Data range"), tr("Display levels"), tr("Manual")});
    range_->setToolTip(tr("Value range binned; values outside it are counted as below/above"));
    low_ = new QLineEdit;
    high_ = new QLineEdit;
    for (QLineEdit* e : {low_, high_}) {
        auto* validator = new QDoubleValidator(e);
        validator->setLocale(QLocale::c());
        e->setValidator(validator);
        e->setMaximumWidth(110);
    }
    log_ = new QCheckBox(tr("Log"));
    log_->setToolTip(tr("Logarithmic count axis"));
    cumulative_ = new QCheckBox(tr("Cumulative"));
    density_ = new QCheckBox(tr("Density"));
    density_->setToolTip(tr("Divide each histogram by its number of pixels and its bin width, to compare areas of "
                            "different sizes"));
    sameBins_ = new QCheckBox(tr("Same Bins"));
    sameBins_->setToolTip(tr("Count all the histograms plotted in the same bins, the narrowest any of them needs, to compare "
                             "their counts bin by bin"));
    perLayer_ = new QCheckBox(tr("Per Layer"));
    targets_ = new fv::ui::TargetPicker;
    targets_->setToolTip(tr("What the selected area is counted on: whatever the view shows, or the targets ticked, at the "
                            "same pixel coordinates in each"));
    auto* exportButton = new QToolButton;
    exportButton->setText(tr("Export…"));
    exportButton->setToolTip(tr("Save the histograms plotted as CSV (bin edges and counts)"));
    auto* copyButton = new QToolButton;
    copyButton->setText(tr("Copy"));
    copyButton->setToolTip(tr("Copy the histograms plotted as tab-separated text"));
    delete_ = new QToolButton;
    delete_->setText(tr("Delete"));
    delete_->setToolTip(tr("Take the selected histograms of ROIs, layers or chosen targets off the list (Delete); the ROIs stay. "
                           "Right-click the list to have them back"));
    auto* fitButton = new QToolButton;
    fitButton->setText(tr("Fit…"));
    fitButton->setToolTip(tr("Fit a model (Gaussian, Poisson, …) to the selected histogram, e.g. to measure read noise"));
    auto* fitAllButton = new QToolButton;
    fitAllButton->setText(tr("Fit All"));
    fitAllButton->setToolTip(tr("Fit every histogram plotted, with the model and range chosen in Fit…, and list the results in a "
                                "table: with Per Layer, e.g. the read noise of every amplifier"));
    info_ = new QLabel;
    info_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    fitInfo_ = new QLabel;
    fitInfo_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    fitInfo_->setWordWrap(true);
    fitInfo_->setVisible(false);

    plot_ = new fv::ui::SeriesPlot;
    lowMarker_ = new QwtPlotMarker;
    highMarker_ = new QwtPlotMarker;
    for (QwtPlotMarker* m : {lowMarker_, highMarker_}) {
        m->setLineStyle(QwtPlotMarker::VLine);
        m->setLinePen(QColor(255, 191, 0), 1.0, Qt::DashLine);
        m->attach(plot_);
    }
    auto* fft = new QAction(tr("FFT of Histogram"), this);
    connect(fft, &QAction::triggered, this, &Panel::requestFft);
    plot_->navigator()->addMenuActions({fft});
    auto* grey = new QToolButton;
    grey->setDefaultAction(plot_->greyOthersAction());
    connect(plot_, &fv::ui::SeriesPlot::greyOthersChanged, this, &Panel::greyRois);
    rangeOverlay_ = new fv::ui::RangeOverlay(plot_);   // after the navigator: picks and edge drags come first
    connect(rangeOverlay_, &fv::ui::RangeOverlay::rangeChosen, this, [this](double lo, double hi) {
        setPicking(false);
        FitSettings f = fitSettings();
        f.range = fv::ui::PlotRange{lo, hi};
        setFitSettings(f);
    });
    connect(rangeOverlay_, &fv::ui::RangeOverlay::pickCancelled, this, [this] { setPicking(false); });
    connect(this, &Panel::pickingChanged, rangeOverlay_, &fv::ui::RangeOverlay::setPicking);

    auto* controls = new QHBoxLayout;
    controls->addWidget(binRule_);
    controls->addWidget(bins_);
    controls->addWidget(binWidth_);
    controls->addWidget(entropyM_);
    controls->addWidget(range_);
    controls->addWidget(low_);
    controls->addWidget(new QLabel(QStringLiteral("–")));
    controls->addWidget(high_);
    controls->addWidget(log_);
    controls->addWidget(cumulative_);
    controls->addWidget(density_);
    controls->addWidget(sameBins_);
    controls->addWidget(grey);
    controls->addStretch(1);
    controls->addWidget(fitButton);
    controls->addWidget(fitAllButton);
    controls->addWidget(exportButton);
    controls->addWidget(copyButton);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->addLayout(controls);
    auto* left = new QWidget;   // what is listed, above the list
    auto* leftLayout = new QVBoxLayout(left);
    leftLayout->setContentsMargins(0, 0, 0, 0);
    auto* listControls = new QHBoxLayout;
    listControls->addWidget(perLayer_);
    listControls->addWidget(targets_);
    listControls->addStretch(1);
    listControls->addWidget(delete_);
    leftLayout->addLayout(listControls);
    leftLayout->addWidget(list_, 1);
    auto* splitter = new QSplitter;
    splitter->addWidget(left);
    splitter->addWidget(plot_);
    splitter->setStretchFactor(1, 1);
    splitter->setSizes({300, 600});
    layout->addWidget(splitter, 1);
    layout->addWidget(info_);
    layout->addWidget(fitInfo_);

    syncControls();   // with the list

    connect(list_, &fv::ui::CurveList::picked, this, &Panel::listPicked);
    connect(list_, &fv::ui::CurveList::deleteRequested, this, &Panel::deleteSelected);
    connect(list_, &QTreeWidget::itemChanged, this, &Panel::itemChanged);
    connect(list_, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem*, int column) {
        if (column == 0) chooseColor();
    });
    connect(list_, &QWidget::customContextMenuRequested, this, &Panel::showListMenu);
    connect(delete_, &QToolButton::clicked, this, &Panel::deleteSelected);
    connect(targets_, &fv::ui::TargetPicker::pickedChanged, this, &Panel::setKeptTo);
    connect(&host_, &fv::ui::PluginHost::targetsChanged, this, &Panel::targetsChanged);
    connect(&host_, &fv::ui::PluginHost::targetRenamed, this, &Panel::renameTarget);
    connect(binRule_, &QComboBox::activated, this, &Panel::readControls);
    connect(bins_, &QSpinBox::editingFinished, this, &Panel::readControls);
    connect(binWidth_, &QLineEdit::editingFinished, this, &Panel::readControls);
    // Arrows and typing apply at once, so M can be stepped while watching the plot.
    connect(entropyM_, &QDoubleSpinBox::valueChanged, this, &Panel::readControls);
    connect(range_, &QComboBox::activated, this, &Panel::readControls);
    connect(low_, &QLineEdit::editingFinished, this, &Panel::readControls);
    connect(high_, &QLineEdit::editingFinished, this, &Panel::readControls);
    connect(log_, &QCheckBox::toggled, this, &Panel::readControls);
    connect(cumulative_, &QCheckBox::toggled, this, &Panel::readControls);
    connect(density_, &QCheckBox::toggled, this, &Panel::readControls);
    connect(sameBins_, &QCheckBox::toggled, this, &Panel::readControls);
    connect(perLayer_, &QCheckBox::toggled, this, &Panel::readControls);
    connect(fitAllButton, &QToolButton::clicked, this, &Panel::openFitTable);
    connect(exportButton, &QToolButton::clicked, this, &Panel::exportCsv);
    connect(copyButton, &QToolButton::clicked, this, &Panel::copy);
    connect(fitButton, &QToolButton::clicked, this, &Panel::openFitDialog);
    connect(&host_, &fv::ui::PluginHost::shownEntryChanged, this, &Panel::recallFit);

    connect(&host_, &fv::ui::PluginHost::dataChanged, this, [this] {
        invalidate(0, [this](const QString& key) { return !kept(key); });
        targetsChanged();
    });
    connect(&host_, &fv::ui::PluginHost::displayChanged, this, [this] {
        updateLevelMarkers();
        if (settings_.range == RangeMode::Levels) invalidate();
    });
    connect(&host_, &fv::ui::PluginHost::viewChanged, this, [this] {
        invalidate(kViewDelayMs, QStringLiteral("view"));
    });
    connect(&host_, &fv::ui::PluginHost::roisChanged, this, [this] {
        std::map<QString, fv::Region> rois;
        for (fv::Region& roi : host_.rois())
            rois[QStringLiteral("roi:") + QString::fromStdString(roi.name)] = std::move(roi);
        const auto same = [](const fv::Region& a, const fv::Region& b) {   // but for its look
            return a.shape == b.shape && a.xMin == b.xMin && a.xMax == b.xMax && a.yMin == b.yMin && a.yMax == b.yMax &&
                   a.rx == b.rx && a.ry == b.ry && a.angle == b.angle;
        };
        std::set<QString> moved;   // or new, or gone
        for (const auto& [source, roi] : rois) {
            const auto before = rois_.find(source);
            if (before == rois_.end() || !same(before->second, roi)) moved.insert(source);
        }
        for (const auto& [source, roi] : rois_)
            if (rois.count(source) == 0) moved.insert(source);
        rois_ = std::move(rois);
        if (settings_.sameBins && !moved.empty()) settle_->start();
        for (const QString& source : moved) invalidate(0, source);
        refreshSources();
        publishSeries();
        updateFitPlot();   // without those gone
    });
}

void Panel::setOnScreen(bool on) {
    onScreen_ = on;
    if (on) greyRois();
    else if (greyedOn_) greyedOn_->setGreyRois({});   // the canvas may have gone first, with the window
}

void Panel::greyRois() {
    std::set<std::string> grey;
    if (onScreen_ && fv::ui::SeriesPlot::greyOthers()) {
        std::set<QString> selected;
        for (const QString& key : picked())
            if (const auto [source, owner] = sourceOf(key); owner == host_.shownTarget()) selected.insert(roiName(source));
        bool any = false;   // with none of them selected, none stands out
        for (const fv::Region& roi : host_.rois()) {
            if (selected.count(QString::fromStdString(roi.name)) > 0) any = true;
            else grey.insert(roi.name);
        }
        if (!any) grey.clear();
    }
    if (greyedOn_ && greyedOn_ != host_.canvas()) greyedOn_->setGreyRois({});   // another view is current now
    greyedOn_ = host_.canvas();
    greyedOn_->setGreyRois(std::move(grey));
}

void Panel::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    timer_->start(0);   // what changed meanwhile
}

// --- the list ------------------------------------------------------------------------

const Kept* Panel::kept(const QString& key) const {
    for (const Kept& k : kept_)
        if (k.key() == key) return &k;
    return nullptr;
}

bool Panel::closed(const QString& key) const {
    const Kept* k = kept(key);
    return k && !host_.hasTarget(k->target);
}

std::pair<QString, QString> Panel::sourceOf(const QString& key) const {
    if (const Kept* k = kept(key)) return {k->source, k->owner};
    return {key, roiName(key).isEmpty() ? QString() : host_.shownTarget()};
}

std::vector<QString> Panel::keptTo(const QString& source, const QString& owner) const {
    std::vector<QString> out;
    for (const Kept& k : kept_)
        if (k.source == source && k.owner == owner) out.push_back(k.target);
    return out;
}

void Panel::setKeptTo(const std::vector<QString>& targets) {
    std::set<std::pair<QString, QString>> areas;
    for (const QString& key : picked()) areas.insert(sourceOf(key));
    const auto main = sourceOf(settings_.source);
    for (const auto& area : areas) {
        const auto& [source, owner] = area;
        const std::vector<QString> before = keptTo(source, owner);
        const bool follows = owner.isEmpty() || owner == host_.shownTarget();   // it is listed as well
        std::erase_if(kept_, [&](const Kept& k) {
            if (k.source != source || k.owner != owner || std::find(targets.begin(), targets.end(), k.target) != targets.end())
                return false;
            plotted_.erase(k.key());
            colors_.erase(k.key());
            return true;
        });
        for (const QString& target : targets) {
            if (std::find(before.begin(), before.end(), target) != before.end()) continue;
            Kept k{source, owner, target, std::nullopt};
            for (const fv::Region& roi : host_.rois())
                if (follows && QString::fromStdString(roi.name) == roiName(source)) k.area = roi;
            // The one kept to them stands in for the one that follows the view.
            if (before.empty() && target == targets.front() && follows) colors_[k.key()] = colors_[source];
            plotted_.insert(k.key());
            stamps_[target] = host_.targetStamp(target);
            kept_.push_back(std::move(k));
        }
        if (before.empty()) plotted_.erase(source);
        if (targets.empty() && follows) plotted_.insert(source);
    }
    Settings s = settings_;
    if (areas.count(main) > 0) {
        if (!targets.empty()) {
            if (!kept(s.source)) s.source = Kept{main.first, main.second, targets.front(), std::nullopt}.key();
        } else s.source = main.second.isEmpty() || main.second == host_.shownTarget() ? main.first : QStringLiteral("image");
    }
    list_->clearSelection();
    if (s.source != settings_.source) setSettings(s);
    refreshSources();
    publishSeries();
    if (isVisible()) timer_->start(0);
    updatePlot();
}

void Panel::targetsChanged() {
    std::set<QString> changed;
    for (const Kept& k : kept_)
        if (const QByteArray now = host_.targetStamp(k.target); now != stamps_[k.target]) changed.insert(k.target);
    for (const QString& target : changed) stamps_[target] = host_.targetStamp(target);
    if (!changed.empty())
        invalidate(0, [&](const QString& key) {
            const Kept* k = kept(key);
            return k && changed.count(k->target) > 0;
        });
    refreshSources();   // what is open, and closed
}

void Panel::renameTarget(const QString& from, const QString& to) {
    // Closed ones that had the name go.
    std::erase_if(kept_, [&](const Kept& k) { return k.target == to || k.owner == to; });
    for (Kept& k : kept_) {
        if (k.target != from && k.owner != from) continue;
        const QString before = k.key();
        if (k.target == from) k.target = to;
        if (k.owner == from) k.owner = to;
        const QString now = k.key();
        if (settings_.source == before) settings_.source = result_.key = now;
        if (plotted_.erase(before) > 0) plotted_.insert(now);
        if (auto node = colors_.extract(before)) {
            node.key() = now;
            colors_.insert(std::move(node));
        }
        if (auto node = results_.extract(before)) {
            node.key() = now;
            node.mapped().result.key = now;
            node.mapped().result.target = k.target;
            if (computing_.erase(before) > 0) node.mapped().stale = true;
            results_.insert(std::move(node));
        }
    }
    if (!kept(settings_.source) && settings_.source.contains(kSeparator)) settings_.source = QStringLiteral("image");
    refreshSources();
    publishSeries();
    targetsChanged();
    updatePlot();
}

QString Panel::sourceName(const QString& source) const {
    const Kept* k = kept(source);
    return k ? tr("%1, %2").arg(areaName(source), fv::ui::TargetPicker::label(k->target, closed(source))) : areaName(source);
}

QString Panel::areaName(const QString& key) const {
    const auto [source, owner] = sourceOf(key);
    if (source == "image") return tr("Whole image");
    if (source == "view") return tr("Visible area");
    if (const QString layer = layerName(source); !layer.isEmpty()) {
        bool there = kept(key) != nullptr;
        if (!there)
            for (const QString& s : layerSources(host_.frame())) there = there || s == source;
        return (there ? tr("Layer %1") : tr("Layer %1 (gone)")).arg(layer);
    }
    if (kept(key)) return tr("ROI %1").arg(roiName(source));
    const std::vector<fv::Region> rois = host_.rois();
    const bool there = std::any_of(rois.begin(), rois.end(), [&](const fv::Region& region) {
        return QString::fromStdString(region.name) == roiName(key);
    });
    return (there ? tr("ROI %1") : tr("ROI %1 (gone)")).arg(roiName(source));
}

bool Panel::listed(const QString& source) const {
    for (int i = 0; i < list_->topLevelItemCount(); ++i)
        if (list_->topLevelItem(i)->data(0, kSourceRole).toString() == source) return true;
    return false;
}

void Panel::refreshSources() {
    std::vector<QString> sources{QStringLiteral("image"), QStringLiteral("view")};
    std::set<QString> rois;
    for (const fv::Region& roi : host_.rois()) {
        const QString source = QStringLiteral("roi:") + QString::fromStdString(roi.name);
        rois.insert(source);
        const fv::Rgba c = roi.style.color;
        colors_[source] = QColor(c.r, c.g, c.b);
        if (deleted_.count(source) == 0) sources.push_back(source);
    }
    std::erase_if(deleted_, [&](const QString& source) {   // a new one of the name is listed
        return layerName(source).isEmpty() && rois.count(source) == 0;
    });
    const std::vector<QString> layers = listedLayers(host_.frame());
    if (settings_.perLayer)
        for (const QString& source : layers) {
            if (deleted_.count(source) > 0) continue;
            if (layersSeen_.insert(source).second) plotted_.insert(source);
            sources.push_back(source);
        }
    {
        const QSignalBlocker blocker(perLayer_);
        perLayer_->setChecked(settings_.perLayer);
        perLayer_->setEnabled(!layers.empty() || settings_.perLayer);
        perLayer_->setToolTip(layers.empty() ? tr("There is only one visible layer. If the file has several HDUs, open them "
                                                  "together as a mosaic")
                                             : tr("List and plot a histogram of each visible layer, e.g. of every amplifier"));
    }
    // A removed ROI: it stays while it is the main one, so the choice is visible.
    if (std::find(sources.begin(), sources.end(), settings_.source) == sources.end() && !kept(settings_.source))
        sources.push_back(settings_.source);
    // Those kept to targets, each below the one of the same area that follows
    // the view; the ROIs' of a target not shown at the end.
    for (auto k = kept_.rbegin(); k != kept_.rend(); ++k) {
        const bool here = k->owner.isEmpty() || k->owner == host_.shownTarget();
        const auto at = here ? std::find(sources.begin(), sources.end(), k->source) : sources.end();
        if (at == sources.end()) continue;
        sources.insert(at + 1, k->key());
        if (here && k->owner == k->target && rois.count(k->source) > 0) colors_[k->key()] = colors_[k->source];
    }
    for (const Kept& k : kept_)
        if (std::find(sources.begin(), sources.end(), k.key()) == sources.end()) sources.push_back(k.key());
    for (const QString& source : sources) {
        if (colors_.count(source) > 0) continue;
        std::vector<QColor> used;
        for (const auto& [other, color] : colors_) used.push_back(color);
        // The first two are colours no ROI is given (fv::roiColors).
        colors_[source] = source == "image"  ? kCountColour
                          : source == "view" ? QColor(Qt::white)
                                             : fv::ui::CurveList::freshColor(used);
    }

    // In place: this also runs inside the list's own signals.
    const QSignalBlocker blocker(list_);
    std::set<QString> selected;
    for (const QString& source : picked()) selected.insert(source);
    if (selected.count(settings_.source) == 0) selected = {settings_.source};
    const int n = static_cast<int>(sources.size());
    while (list_->topLevelItemCount() > n) delete list_->takeTopLevelItem(list_->topLevelItemCount() - 1);
    while (list_->topLevelItemCount() < n) {
        auto* item = new QTreeWidgetItem(list_);
        item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
    }
    for (int i = 0; i < n; ++i) {
        const QString& source = sources[static_cast<std::size_t>(i)];
        QTreeWidgetItem* item = list_->topLevelItem(i);
        item->setData(0, kSourceRole, source);
        item->setText(0, areaName(source));
        const Kept* k = kept(source);
        item->setToolTip(0, k && !k->owner.isEmpty() && k->owner != k->target ? tr("The ROI of %1").arg(k->owner) : QString());
        item->setText(kTargetColumn, k ? fv::ui::TargetPicker::label(k->target, closed(source))
                                       : host_.shownTarget().isEmpty() ? host_.displayName() : host_.shownTarget());
        item->setToolTip(kTargetColumn, item->text(kTargetColumn));
        item->setIcon(0, fv::ui::CurveList::swatch(colors_[source]));
        item->setCheckState(kPlotColumn, plotted_.count(source) > 0 ? Qt::Checked : Qt::Unchecked);
        QFont font = list_->font();
        font.setItalic(!k && !removable(source));   // these two are always there
        item->setFont(0, font);
        font.setItalic(!k);
        item->setFont(kTargetColumn, font);
        if (source == settings_.source) list_->setCurrentItem(item, 0, QItemSelectionModel::NoUpdate);
        item->setSelected(selected.count(source) > 0);
    }
    const std::vector<QString> now = picked();
    delete_->setEnabled(std::any_of(now.begin(), now.end(), [this](const QString& source) { return removable(source); }));
    const auto [area, owner] = sourceOf(settings_.source);
    targets_->setTargets(host_.targets(), keptTo(area, owner));
    // Others share the bins now: count again.
    if (settings_.sameBins && isVisible() && !timer_->isActive() && computing_.empty())
        for (const QString& source : needed())
            if (due(source)) {
                timer_->start(0);
                break;
            }
}

bool Panel::removable(const QString& source) const {
    return kept(source) || !roiName(source).isEmpty() || !layerName(source).isEmpty();
}

std::vector<QString> Panel::picked() const {
    std::vector<QString> out;
    for (int i = 0; i < list_->topLevelItemCount(); ++i)
        if (list_->topLevelItem(i)->isSelected()) out.push_back(list_->topLevelItem(i)->data(0, kSourceRole).toString());
    return out;
}

void Panel::listPicked() {
    const QTreeWidgetItem* main = list_->mainItem();
    const QString source = main ? main->data(0, kSourceRole).toString() : settings_.source;
    if (source != settings_.source) {
        Settings s = settings_;
        s.source = source;
        setSettings(s);
        return;
    }
    refreshSources();   // one is always selected
    updateFitPlot();
}

void Panel::itemChanged(QTreeWidgetItem* item, int column) {
    if (column == kPlotColumn) setPlotted(item->data(0, kSourceRole).toString(), item->checkState(kPlotColumn) == Qt::Checked);
}

void Panel::setPlotted(const QString& source, bool on) {
    if (on) plotted_.insert(source);
    else plotted_.erase(source);
    refreshSources();
    if (on && stale(source) && isVisible()) timer_->start(0);
    updatePlot();
}

void Panel::chooseColor() {
    const std::vector<QString> sources = picked();
    if (sources.empty()) return;
    const auto color = fv::ui::CurveList::askColor(this, colors_[settings_.source],
                                                   sources.size() == 1 ? tr("Colour of %1").arg(sourceName(sources[0]))
                                                                       : tr("Colour of the Histograms"));
    if (!color) return;
    for (const QString& source : sources) {
        colors_[source] = *color;
        const Kept* k = kept(source);
        if (const QString roi = roiName(sourceOf(source).first);
            !roi.isEmpty() && (!k || (k->owner == k->target && k->owner == host_.shownTarget())))
            host_.setRoiColor(roi, *color);
    }
    refreshSources();
    updateFitPlot();
}

void Panel::deleteSelected() {
    bool any = false;
    const std::vector<QString> gone = picked();
    for (const QString& source : gone) {
        if (!removable(source)) continue;   // the image and the view stay
        if (kept(source)) std::erase_if(kept_, [&](const Kept& k) { return k.key() == source; });
        else deleted_.insert(source);
        plotted_.erase(source);
        any = true;
    }
    if (!any) return;
    Settings s = settings_;
    if (deleted_.count(s.source) > 0 || (s.source.contains(kSeparator) && !kept(s.source))) s.source = QStringLiteral("image");
    if (s.source != settings_.source) setSettings(s);
    refreshSources();
    publishSeries();
    updatePlot();
}

void Panel::requestFft() {
    if (!host_.requestSeries(QStringLiteral("histogram")))
        QMessageBox::information(this, tr("FFT"), tr("The FFT plugin is not loaded."));
}

void Panel::showListMenu(const QPoint& pos) {
    QMenu menu(this);
    menu.addAction(tr("Colour…"), this, &Panel::chooseColor);
    menu.addAction(tr("Delete"), this, &Panel::deleteSelected)->setEnabled(delete_->isEnabled());
    menu.addAction(tr("FFT of %1").arg(sourceName(settings_.source)), this, &Panel::requestFft);
    menu.addSeparator();
    const auto plotAll = [this](bool on) {
        plotted_.clear();
        for (int i = 0; on && i < list_->topLevelItemCount(); ++i)
            plotted_.insert(list_->topLevelItem(i)->data(0, kSourceRole).toString());
        refreshSources();
        if (isVisible()) timer_->start(0);
        updatePlot();
    };
    menu.addAction(tr("Plot All"), this, [plotAll] { plotAll(true); });
    menu.addAction(tr("Plot None"), this, [plotAll] { plotAll(false); });
    menu.addAction(tr("List Deleted"), this, [this] {
        deleted_.clear();
        refreshSources();
    })->setEnabled(!deleted_.empty());
    menu.exec(list_->viewport()->mapToGlobal(pos));
}

// --- the settings --------------------------------------------------------------------

void Panel::syncControls() {
    const QSignalBlocker b2(bins_), b3(range_), b4(low_), b5(high_), b6(log_), b7(cumulative_), b11(density_), b12(sameBins_),
        b8(binRule_), b9(binWidth_), b10(entropyM_);
    refreshSources();
    binRule_->setCurrentIndex(binRule_->findData(static_cast<int>(settings_.binRule)));
    bins_->setValue(settings_.bins);
    bins_->setVisible(settings_.binRule == fv::BinRule::Count);
    binWidth_->setText(QString::number(settings_.binWidth, 'g', 8));
    binWidth_->setVisible(settings_.binRule == fv::BinRule::Width);
    entropyM_->setValue(settings_.entropyM);
    entropyM_->setVisible(settings_.binRule == fv::BinRule::Entropy);
    range_->setCurrentIndex(static_cast<int>(settings_.range));
    const bool manual = settings_.range == RangeMode::Manual;
    low_->setEnabled(manual);
    high_->setEnabled(manual);
    // Shows the range used, so switching to Manual starts from it.
    const double lo = manual || result_.histogram.edges.empty() ? settings_.low : result_.low;
    const double hi = manual || result_.histogram.edges.empty() ? settings_.high : result_.high;
    low_->setText(QString::number(lo, 'g', 8));
    high_->setText(QString::number(hi, 'g', 8));
    log_->setChecked(settings_.log);
    cumulative_->setChecked(settings_.cumulative);
    density_->setChecked(settings_.density);
    sameBins_->setChecked(settings_.sameBins);
}

void Panel::readControls() {
    Settings s = settings_;
    const auto rule = static_cast<fv::BinRule>(binRule_->currentData().toInt());
    if (rule == fv::BinRule::Count && settings_.binRule != fv::BinRule::Count && !result_.histogram.counts.empty())
        s.bins = static_cast<int>(result_.histogram.counts.size());   // start from the bins shown
    else
        s.bins = bins_->value();
    bool okWidth = false;
    const double width = QLocale::c().toDouble(binWidth_->text(), &okWidth);
    if (rule == fv::BinRule::Width && settings_.binRule != fv::BinRule::Width && !result_.histogram.counts.empty())
        s.binWidth = (result_.histogram.edges.back() - result_.histogram.edges.front()) /
                     static_cast<double>(result_.histogram.counts.size());
    else if (okWidth && width > 0.0)
        s.binWidth = width;
    s.entropyM = entropyM_->value();
    s.binRule = rule;
    s.range = static_cast<RangeMode>(range_->currentIndex());
    if (s.range == RangeMode::Manual) {
        bool okLow = false, okHigh = false;
        const double lo = QLocale::c().toDouble(low_->text(), &okLow);
        const double hi = QLocale::c().toDouble(high_->text(), &okHigh);
        if (okLow) s.low = lo;
        if (okHigh) s.high = hi;
        if (settings_.range != RangeMode::Manual && !result_.histogram.edges.empty()) {
            s.low = result_.low;   // start from the range shown
            s.high = result_.high;
        }
    }
    s.log = log_->isChecked();
    s.cumulative = cumulative_->isChecked();
    s.density = density_->isChecked();
    s.sameBins = sameBins_->isChecked();
    if (const bool on = perLayer_->isChecked(); on != settings_.perLayer) {
        setPerLayer(on);
        return;
    }
    setSettings(s);
}

void Panel::setPerLayer(bool on) {
    Settings s = settings_;
    s.perLayer = on;
    if (!on) {
        const auto layer = [this](const QString& key) { return !kept(key) && !layerName(key).isEmpty(); };
        std::erase_if(plotted_, layer);
        std::erase_if(deleted_, layer);
        layersSeen_.clear();
        if (layer(s.source)) s.source = QStringLiteral("image");
    }
    setSettings(s);
    refreshSources();
    publishSeries();
    if (isVisible()) timer_->start(0);
    updatePlot();
}

void Panel::setSettings(const Settings& settings) {
    const bool scale = settings.density != settings_.density;
    const bool display = scale || settings.log != settings_.log;
    const bool main = settings.source != settings_.source;
    const bool compute = settings.binRule != settings_.binRule ||
                         (settings.binRule == fv::BinRule::Count && settings.bins != settings_.bins) ||
                         (settings.binRule == fv::BinRule::Width && settings.binWidth != settings_.binWidth) ||
                         (settings.binRule == fv::BinRule::Entropy && settings.entropyM != settings_.entropyM) ||
                         settings.range != settings_.range || settings.cumulative != settings_.cumulative ||
                         (settings.range == RangeMode::Manual &&
                          (settings.low != settings_.low || settings.high != settings_.high));
    const bool rebin = settings.sameBins != settings_.sameBins;
    settings_ = settings;
    if (compute || display) plot_->navigator()->reset();   // new range or axis type: show it all
    if (compute) invalidate();
    if (main) mainChanged();
    else syncControls();
    if (display && !compute && !main) updatePlot();
    if (rebin && isVisible()) timer_->start(0);
    if (scale) {   // the series are what is plotted
        for (const QString& source : std::set<QString>(offered_)) host_.notifySeriesChanged(QStringLiteral("histogram:") + source);
        host_.notifySeriesChanged(QStringLiteral("histogram"));
    }
}

// --- computing -----------------------------------------------------------------------

bool Panel::stale(const QString& source) const {
    const auto it = results_.find(source);
    return it == results_.end() || it->second.stale;
}

bool Panel::sharesBins(const QString& source) const {
    return settings_.sameBins && plotted_.count(source) > 0 && listed(source) && !closed(source);
}

std::optional<fv::CommonBins> Panel::sharedBins() const {
    std::vector<fv::Binning> own;
    for (const auto& [source, computed] : results_)
        if (computed.own && sharesBins(source)) own.push_back(*computed.own);
    if (own.size() < 2) return std::nullopt;
    fv::BinChoice choice;
    choice.rule = settings_.binRule;
    choice.count = static_cast<std::size_t>(std::max(settings_.bins, 1));
    return fv::commonBins(own, choice);
}

bool Panel::due(const QString& source) const {
    if (stale(source) || computing_.count(source) > 0) return true;
    const Computed& c = results_.at(source);
    if (settle_->isActive() || !c.own || closed(source)) return false;
    if (sharesBins(source) &&   // another's change can move the edges
        std::any_of(plotted_.begin(), plotted_.end(), [this](const QString& s) { return sharesBins(s) && stale(s); }))
        return true;
    return c.ownDue || !sameSpec(c.bins, sharesBins(source) ? sharedBins() : std::nullopt);
}

std::vector<QString> Panel::needed() const {
    std::vector<QString> out{settings_.source};
    if (!isVisible()) return out;
    for (const QString& source : plotted_)
        if (source != settings_.source && listed(source)) out.push_back(source);
    return out;
}

void Panel::invalidate(int delayMs, const QString& source) {
    if (source.isEmpty()) {
        invalidate(delayMs, [](const QString&) { return true; });
        return;
    }
    invalidate(delayMs, [&](const QString& key) {   // also when kept to targets
        const auto [area, owner] = sourceOf(key);
        return area == source && (owner.isEmpty() || owner == host_.shownTarget());
    });
}

void Panel::invalidate(int delayMs, const std::function<bool(const QString&)>& which) {
    bool any = which(settings_.source) || std::any_of(computing_.begin(), computing_.end(), which);
    for (auto& [name, computed] : results_)
        if (which(name)) computed.stale = any = true;
    if (!any) return;
    if (host_.frame().empty())
        for (const QString& name : std::set<QString>(offered_))
            if (!kept(name)) host_.setSeriesMade(QStringLiteral("histogram:") + name, false);
    if (isVisible()) timer_->start(delayMs);
    // A consumer (FFT, Plot) recomputes one when it asks. While this panel is
    // open those it plots come by themselves.
    const std::vector<QString> coming = isVisible() ? needed() : std::vector<QString>{};
    const auto tell = [&](const QString& name) {
        if (std::find(coming.begin(), coming.end(), name) == coming.end())
            host_.notifySeriesChanged(QStringLiteral("histogram:") + name);
    };
    for (const QString& name : std::set<QString>(offered_))
        if (which(name)) tell(name);
    if (!isVisible() && which(settings_.source))
        host_.notifySeriesChanged(QStringLiteral("histogram"));
}

void Panel::recompute() {
    timer_->stop();
    std::vector<QString> sources;
    for (const QString& source : needed())
        if (due(source)) sources.push_back(source);
    if (sources.empty()) return;
    // A newer request replaces the running one: with what that was for.
    for (const QString& source : computing_)
        if (std::find(sources.begin(), sources.end(), source) == sources.end()) sources.push_back(source);
    compute(std::move(sources), false);
}

struct Panel::Done {
    Result result;
    std::optional<fv::Binning> own;
    std::optional<fv::CommonBins> bins;
    bool ownDue = false;
};

void Panel::compute(std::vector<QString> sources, bool wait) {
    struct Job {
        Done done;
        fv::Frame frame;
        std::optional<fv::Region> area;
        bool fresh = true;     // else only its bins may change
        bool shares = false;
    };
    // While an ROI is moved it is counted in the bins as they were.
    if (wait) settle_->stop();
    const std::optional<fv::CommonBins> held = settle_->isActive() ? sharedBins() : std::nullopt;
    // Those that share bins need each other's.
    if (!held && std::any_of(sources.begin(), sources.end(), [this](const QString& s) { return sharesBins(s); }))
        for (const QString& source : plotted_)
            if (sharesBins(source) && std::find(sources.begin(), sources.end(), source) == sources.end()) sources.push_back(source);
    std::vector<Job> jobs;
    for (const QString& key : sources) {
        Computed& last = results_[key];
        Job job;
        job.shares = sharesBins(key);
        job.fresh = !job.shares || last.stale || last.ownDue || computing_.count(key) > 0;
        job.done.own = last.own;
        job.done.bins = last.bins;
        last.stale = false;
        const QString source = sourceOf(key).first;
        Result& r = job.done.result;
        r.key = key;
        r.source = source;
        Kept* keptTo = nullptr;
        for (Kept& k : kept_)
            if (k.key() == key) keptTo = &k;
        if (keptTo) {
            r.target = keptTo->target;
            if (auto view = host_.target(keptTo->target)) {
                job.frame = std::move(view->frame);
                r.plane = view->plane;
            } else if (!last.result.histogram.counts.empty()) {
                continue;   // closed: the last one stays
            } else {
                r.error = tr("%1 is closed").arg(keptTo->target);
            }
        } else {
            r.target = host_.displayName();
            r.plane = host_.plane();
            job.frame = host_.frame();
        }
        if (source == "view") {
            const QRectF v = host_.viewRect();
            job.area = fv::Region{};
            job.area->xMin = v.left();
            job.area->xMax = v.right();
            job.area->yMin = v.top();
            job.area->yMax = v.bottom();
        } else if (const QString roi = roiName(source); !roi.isEmpty()) {
            std::vector<fv::Region> rois;
            if (!keptTo || keptTo->owner == host_.shownTarget()) rois = host_.rois();
            else if (auto owner = host_.target(keptTo->owner)) rois = std::move(owner->rois);
            if (keptTo) job.area = keptTo->area;   // should it be gone
            for (const fv::Region& region : rois)
                if (QString::fromStdString(region.name) == roi) job.area = region;
            if (keptTo) keptTo->area = job.area;
            if (!job.area) r.error = tr("no ROI named \"%1\"").arg(roi);
        } else if (const QString layer = layerName(source); !layer.isEmpty() && r.error.isEmpty()) {
            const std::vector<QString> names = layerSources(job.frame);   // that one alone
            const auto at = std::find(names.begin(), names.end(), source);
            if (at == names.end()) r.error = tr("no layer named \"%1\"").arg(layer);
            else if (!job.frame.layers()[static_cast<std::size_t>(at - names.begin())].visible)
                r.error = tr("the layer \"%1\" is hidden").arg(layer);
            else
                for (std::size_t i = 0; i < names.size(); ++i)
                    if (names.begin() + static_cast<std::ptrdiff_t>(i) != at) job.frame.layers()[i].visible = false;
        }
        if (job.frame.empty() && r.error.isEmpty()) r.error = tr("no image");
        jobs.push_back(std::move(job));
    }
    fv::HistogramSpec spec;
    if (settings_.range == RangeMode::Levels) {
        spec.low = host_.imageView()->displaySettings().levels.low;
        spec.high = host_.imageView()->displaySettings().levels.high;
    } else if (settings_.range == RangeMode::Manual) {
        spec.low = settings_.low;
        spec.high = settings_.high;
    }
    spec.bins.rule = settings_.binRule;
    spec.bins.count = static_cast<std::size_t>(std::max(settings_.bins, 1));
    spec.bins.width = settings_.binWidth;
    spec.bins.entropyM = settings_.entropyM;
    spec.cumulative = settings_.cumulative;

    const bool remote =
        std::any_of(jobs.begin(), jobs.end(), [](const Job& job) { return fv::frameServer(job.frame) != nullptr; });
    auto count = [spec, held, jobs = std::move(jobs)]() mutable {
        const auto countIn = [&](Job& job, const std::optional<fv::CommonBins>& bins) {
            Result& r = job.done.result;
            if (!r.error.isEmpty()) return;
            fv::HistogramSpec s = bins ? bins->spec : spec;
            s.cumulative = spec.cumulative;
            computeHistogram(r, job.frame, job.area, s);
            r.widened = r.widened || (bins && bins->widened);
            r.shared = bins.has_value();
            job.done.bins = bins;
        };
        // First each by itself, for its range and the width it needs.
        std::vector<fv::Binning> own;
        for (Job& job : jobs) {
            if (job.fresh && !(held && job.shares)) {
                countIn(job, std::nullopt);
                const Result& r = job.done.result;
                job.done.own.reset();
                if (r.error.isEmpty()) job.done.own = fv::Binning{r.low, r.high, r.histogram.counts.size(), r.widened};
                // One value only: the width says nothing about it.
                if (job.done.own && spec.bins.rule != fv::BinRule::Integer && spec.bins.rule != fv::BinRule::Width &&
                    oneBinFilled(r.histogram))
                    job.done.own->bins = 0;
            }
            if (job.shares && job.done.own) own.push_back(*job.done.own);
        }
        // Then again, where the shared bins are not those it was counted in.
        std::optional<fv::CommonBins> shared = held;
        if (!held && own.size() > 1) shared = fv::commonBins(own, spec.bins);
        std::vector<Done> out;
        for (Job& job : jobs) {
            if (held && job.shares) {
                countIn(job, held);
                job.done.ownDue = true;
            } else if (job.shares && job.done.own && !sameSpec(job.done.bins, shared)) {
                countIn(job, shared);
            } else if (!job.fresh) {
                continue;
            }
            out.push_back(std::move(job.done));
        }
        return out;
    };
    if (!wait && remote) {
        computing_ = {sources.begin(), sources.end()};
        if (computing_.count(settings_.source) > 0) info_->setText(tr("Computing on the server…"));
        task_->run([this, count]() mutable -> std::function<void()> {
            return [this, out = count()]() mutable {
                computing_.clear();
                apply(std::move(out));
            };
        });
        return;
    }
    task_->cancel();
    // What that was computing besides is still to do.
    for (const QString& source : computing_)
        if (std::find(sources.begin(), sources.end(), source) == sources.end()) {
            results_[source].stale = true;
            if (isVisible()) timer_->start(0);
        }
    computing_.clear();
    apply(count());
}

void Panel::apply(std::vector<Done> results) {
    bool main = false;
    std::vector<QString> sources;
    for (Done& d : results) {
        const QString key = d.result.key;
        sources.push_back(key);
        main = main || key == settings_.source;
        Computed& c = results_[key];
        c.result = std::move(d.result);
        c.own = d.own;
        c.bins = d.bins;
        c.ownDue = d.ownDue;
        c.revision = ++revision_;
    }
    publishSeries();
    for (const QString& source : sources) host_.notifySeriesChanged(QStringLiteral("histogram:") + source);
    updateFits();
    if (main) mainChanged();
    else updatePlot();
}

void Panel::mainChanged() {
    if (stale(settings_.source) || computing_.count(settings_.source) > 0) {   // shown when it is computed
        if (isVisible() && computing_.count(settings_.source) == 0) timer_->start(0);
        if (const auto it = results_.find(settings_.source); it == results_.end()) {
            result_ = {};
            result_.key = settings_.source;
            result_.source = sourceOf(settings_.source).first;
        } else {
            result_ = it->second.result;
        }
        syncControls();
        updatePlot();
        return;
    }
    result_ = results_[settings_.source].result;
    syncControls();
    updatePlot();
    host_.notifySeriesChanged(QStringLiteral("histogram"));
    emit histogramChanged();
    bool any = false;
    for (Fit& f : named_) {
        if (!f.shown) continue;
        any = true;
        if (f.settings.autoRefit) fit(f);
        else f.stale = true;
    }
    if (!any) return;
    updateFitPlot();
    emit fitChanged();
}

void Panel::publishSeries() {
    // Those off the list go, but for the main one of a deleted ROI.
    for (const QString& source : std::set<QString>(offered_))
        if (!listed(source)) {
            offered_.erase(source);
            results_.erase(source);
            host_.removeSeries(QStringLiteral("histogram:") + source);
        }
    std::vector<std::pair<QString, bool>> made;
    for (const auto& [source, computed] : results_)
        if (listed(source)) made.emplace_back(source, !computed.result.histogram.counts.empty());
    for (const auto& [source, some] : made) {
        const QString id = QStringLiteral("histogram:") + source;
        if (offered_.insert(source).second)
            host_.addSeries(id, tr("Histogram, %1").arg(sourceName(source)), tr("Histogram"), [this, s = source] { return series(s); },
                            some);
        else
            host_.setSeriesMade(id, some);
    }
}

const Result& Panel::result() {
    settle_->stop();
    if (due(settings_.source)) compute({settings_.source}, true);   // callers (remote API, series) need it now
    return result_;
}

fv::Series Panel::series(const QString& source) {
    if (due(source)) compute({source}, true);
    return countSeries(results_[source].result, settings_.density);
}

std::vector<const Result*> Panel::plottedResults() const {
    std::vector<const Result*> out;
    for (int i = 0; i < list_->topLevelItemCount(); ++i) {   // in the list's order
        const QString source = list_->topLevelItem(i)->data(0, kSourceRole).toString();
        const auto it = results_.find(source);
        if (plotted_.count(source) > 0 && it != results_.end()) out.push_back(&it->second.result);
    }
    return out;
}

std::vector<QString> Panel::fittedKeys() const {
    std::vector<QString> keys;
    for (int i = 0; i < list_->topLevelItemCount(); ++i) {   // in the list's order
        const QString key = list_->topLevelItem(i)->data(0, kSourceRole).toString();
        if (plotted_.count(key) > 0) keys.push_back(key);
    }
    if (keys.empty()) keys.push_back(settings_.source);
    return keys;
}

void Panel::updatePlot() {
    if (fitTable_ && fitTable_->isVisible()) {   // others are plotted now
        std::vector<QString> fitted;
        for (const ListedFit& f : fits_)   // a row for each named fit
            if (fitted.empty() || fitted.back() != f.key) fitted.push_back(f.key);
        if (fitted != fittedKeys()) updateFits();
    }
    const fv::ValueHistogram& h = result_.histogram;
    plot_->setLogarithmic(false, settings_.log);
    updateFitPlot();
    updateLevelMarkers();   // replots; a zoomed view is kept across data updates

    if (!result_.error.isEmpty()) {
        info_->setText(result_.error);
        return;
    }
    if (h.counts.empty()) {
        info_->clear();
        return;
    }
    const double width = (h.edges.back() - h.edges.front()) / double(h.counts.size());
    QString text = tr("%1 values, %2 below and %3 above [%4, %5]; %6 bins of %7")
                       .arg(h.total)
                       .arg(h.below)
                       .arg(h.above)
                       .arg(result_.low, 0, 'g', 6)
                       .arg(result_.high, 0, 'g', 6)
                       .arg(h.counts.size())
                       .arg(width, 0, 'g', 4);
    if (result_.widened)
        text += tr(" (merged: one bin each would need more than %L1)").arg(fv::kMaxHistogramBins) +
                (result_.shared ? tr("; a manual range gives narrower ones") : QString());
    else if (result_.shared)
        text += tr(", the same for all plotted");
    if (plotted_.count(result_.key) == 0) text = tr("%1 (not plotted): %2").arg(sourceName(result_.key), text);
    else if (plotted_.size() > 1 || kept(result_.key)) text = tr("%1: %2").arg(sourceName(result_.key), text);
    info_->setText(text);
}

void Panel::updateLevelMarkers() {
    const fv::Levels levels = host_.imageView()->displaySettings().levels;
    lowMarker_->setXValue(levels.low);
    highMarker_->setXValue(levels.high);
    const bool show = !host_.frame().empty();
    lowMarker_->setVisible(show);
    highMarker_->setVisible(show);
    plot_->replot();
}

// --- the fits ------------------------------------------------------------------------

const Fit& Panel::chosenFit() const {
    for (const Fit& f : named_)
        if (f.key == chosen_) return f;
    return named_.front();
}

Fit* Panel::namedFit(int key) {
    for (Fit& f : named_)
        if (f.key == key) return &f;
    return nullptr;
}

QString Panel::freeName(const QString& wanted, int except) const {
    const auto taken = [&](const QString& name) {
        return std::any_of(named_.begin(), named_.end(), [&](const Fit& f) { return f.key != except && f.name == name; });
    };
    const QString base = wanted.simplified();
    if (!base.isEmpty() && !taken(base)) return base;
    for (int n = base.isEmpty() ? 1 : 2;; ++n) {
        const QString name = base.isEmpty() ? tr("Fit %1").arg(n) : QStringLiteral("%1 %2").arg(base).arg(n);
        if (!taken(name)) return name;
    }
}

void Panel::chooseFit(int key) {
    if (key == chosenFit().key || !namedFit(key)) return;
    chosen_ = key;
    rememberFits();
    emit fitSettingsChanged();
    updateFitPlot();   // its range
}

void Panel::addFit() {
    std::vector<QColor> used{kCountColour};
    for (const Fit& f : named_) used.push_back(f.color);
    const Fit& from = chosenFit();
    Fit f{nextFit_++, freeName({}), fv::ui::CurveList::freshColor(used), from.settings};
    const auto at = std::find_if(named_.begin(), named_.end(), [&](const Fit& o) { return o.key == from.key; });
    chosen_ = f.key;
    named_.insert(at + 1, std::move(f));
    rememberFits();
    emit fitSettingsChanged();
    updateFits();
    updateFitPlot();
}

void Panel::removeFit(int key) {
    const auto at = std::find_if(named_.begin(), named_.end(), [key](const Fit& f) { return f.key == key; });
    if (at == named_.end() || named_.size() < 2) return;
    const std::size_t next = static_cast<std::size_t>(at - named_.begin());
    named_.erase(at);
    if (key == chosen_) chosen_ = named_[std::min(next, named_.size() - 1)].key;
    rememberFits();
    emit fitSettingsChanged();
    updateFits();
    updateFitPlot();
}

void Panel::renameFit(int key, const QString& name) {
    Fit* f = namedFit(key);
    if (!f) return;
    if (!name.simplified().isEmpty()) f->name = freeName(name, key);
    for (ListedFit& l : fits_)
        if (l.fitKey == key) l.name = f->name;
    rememberFits();
    emit fitSettingsChanged();
    emit fitsChanged();
    updateFitPlot();
}

void Panel::setFitColor(int key, const QColor& color) {
    Fit* f = namedFit(key);
    if (!f) return;
    f->color = color;
    rememberFits();
    emit fitSettingsChanged();
    updateFitPlot();
}

void Panel::setFitShown(int key, bool on) {
    Fit* f = namedFit(key);
    if (!f) return;
    if (on) {
        fit(*f);
    } else {
        f->shown = f->stale = false;
        f->result.reset();
        f->error.clear();
    }
    updateFitPlot();
    emit fitChanged();
}

void Panel::clearFits() {
    for (Fit& f : named_) {
        f.shown = f.stale = false;
        f.result.reset();
        f.error.clear();
    }
    updateFitPlot();
    emit fitChanged();
}

void Panel::setFitSettings(const FitSettings& settings) {
    Fit& f = *namedFit(chosenFit().key);
    f.settings = settings;
    for (Fit& other : named_) other.settings.autoRefit = settings.autoRefit;
    store_.setValue(QStringLiteral("fit/model"), QString::fromStdString(settings.model));
    store_.setValue(QStringLiteral("fit/statistic"), QString::fromLatin1(fv::fitStatisticName(settings.statistic)));
    store_.setValue(QStringLiteral("fit/integrate"), settings.integrate);
    store_.setValue(QStringLiteral("fit/autoRefit"), settings.autoRefit);
    rememberFits();
    emit fitSettingsChanged();
    for (ListedFit& l : fits_)
        if (l.fitKey == f.key) l.revision = 0;
    updateFits();
    if (!f.shown || !f.settings.autoRefit) {
        updateFitPlot();
        return;
    }
    fit(f);
    updateFitPlot();
    emit fitChanged();
}

void Panel::rememberFits() {
    if (!memory_.available()) return;
    QJsonArray list;
    for (const Fit& f : named_) {
        QJsonObject o = f.settings.toJson();
        o["name"] = f.name;
        o["color"] = f.color.name();
        list.append(o);
    }
    memory_.setValue(QStringLiteral("fits"), QJsonObject{{"list", list}, {"chosen", chosenFit().name}});
}

void Panel::setNamedFits(std::vector<Fit> fits) {
    const std::vector<Fit> before = std::move(named_);
    named_.clear();
    const bool anyShown = std::any_of(before.begin(), before.end(), [](const Fit& f) { return f.shown; });
    for (Fit& f : fits) {
        f.key = nextFit_++;
        f.name = freeName(f.name);
        const auto old = std::find_if(before.begin(), before.end(), [&](const Fit& o) { return o.name == f.name; });
        f.shown = old != before.end() ? old->shown : anyShown;
        named_.push_back(std::move(f));
    }
    chosen_ = named_.front().key;
}

void Panel::recallFit() {
    if (!memory_.available()) return;
    const QJsonObject saved = memory_.value(QStringLiteral("fits")).toObject();
    std::vector<Fit> fits;
    for (const QJsonValue& v : saved.value("list").toArray()) {
        const QJsonObject o = v.toObject();
        Fit f;
        f.name = o.value("name").toString();
        f.color = QColor(o.value("color").toString());
        if (!f.color.isValid()) f.color = kFitColour;
        f.settings = FitSettings::fromJson(o, fitSettings());
        fits.push_back(std::move(f));
    }
    if (fits.empty()) return;
    setNamedFits(std::move(fits));
    for (const Fit& f : named_)
        if (f.name == saved.value("chosen").toString()) chosen_ = f.key;
    for (Fit& f : named_)
        if (f.shown) fit(f);   // again once the entry's own histogram is made
    emit fitSettingsChanged();
    updateFits();
    updateFitPlot();
    emit fitChanged();
}

std::vector<double> Panel::guessFit() const { return guessFit(result_, fitSettings()); }

std::vector<double> Panel::guessFit(const Result& r, const FitSettings& settings) const {
    const fv::ValueHistogram& h = r.histogram;
    if (h.counts.empty() || h.cumulative) throw fv::InvalidInput("fit: no histogram to fit");
    const double lo = settings.range ? settings.range->first : 0.0;
    const double hi = settings.range ? settings.range->second : 0.0;
    return fv::guessFit(settings.model, h.edges, h.counts, lo, hi);
}

fv::ui::PlotRange Panel::displayLevels() const {
    const fv::Levels levels = host_.imageView()->displaySettings().levels;
    return {std::min(levels.low, levels.high), std::max(levels.low, levels.high)};
}

std::pair<std::optional<fv::FitResult>, QString> Panel::fitOf(const Result& r, const FitSettings& settings,
                                                              bool ownStarts) const {
    const fv::ValueHistogram& h = r.histogram;
    if (h.counts.empty()) return {std::nullopt, r.error.isEmpty() ? tr("no histogram to fit") : r.error};
    if (h.cumulative) return {std::nullopt, tr("a cumulative histogram cannot be fitted: untick Cumulative")};
    try {
        fv::FitOptions options;
        options.model = settings.model;
        options.statistic = settings.statistic;
        options.integrate = settings.integrate;
        if (settings.range) {
            options.low = settings.range->first;
            options.high = settings.range->second;
        }
        options.parameters = settings.specs();
        if (ownStarts)
            for (auto& [name, spec] : options.parameters)
                if (!spec.fixed) spec.value.reset();
        // A parameter fixed without a value is held at its guess.
        std::optional<std::vector<double>> guess;
        const fv::FitModelInfo* info = fv::findFitModel(settings.model);
        for (std::size_t i = 0; info && i < info->parameters.size(); ++i) {
            auto it = options.parameters.find(info->parameters[i].name);
            if (it == options.parameters.end() || !it->second.fixed || it->second.value) continue;
            if (!guess) guess = guessFit(r, settings);
            it->second.value = (*guess)[i];
        }
        return {fv::fitHistogram(h.edges, h.counts, options), QString()};
    } catch (const std::exception& e) {
        return {std::nullopt, fitMessage(e)};
    }
}

void Panel::fit(Fit& f) {
    f.shown = true;
    f.stale = false;
    f.integrated = f.settings.integrate;
    std::tie(f.result, f.error) = fitOf(result_, f.settings, false);
}

void Panel::runFit() {
    for (Fit& f : named_)
        if (f.key == chosenFit().key || (f.shown && f.stale)) fit(f);
    updateFitPlot();
    emit fitChanged();
}

// --- all of them -----------------------------------------------------------------------

void Panel::fitAll(bool wait) {
    const std::vector<QString> keys = fittedKeys();
    if (wait) {
        settle_->stop();
        std::vector<QString> late;
        for (const QString& key : keys)
            if (due(key)) late.push_back(key);
        if (!late.empty()) compute(std::move(late), true);
    }
    std::map<std::pair<QString, int>, ListedFit> before;
    for (ListedFit& f : fits_) before[{f.key, f.fitKey}] = std::move(f);
    fits_.clear();
    fitsStale_ = false;
    for (const QString& key : keys) {
        const auto it = results_.find(key);
        const std::uint64_t revision = it == results_.end() ? 0 : it->second.revision;
        for (const Fit& named : named_) {
            ListedFit f;
            if (const auto old = before.find({key, named.key});
                old != before.end() && revision != 0 && old->second.revision == revision)
                f = std::move(old->second);
            else if (revision != 0) std::tie(f.fit, f.error) = fitOf(it->second.result, named.settings, true);
            else f.error = tr("being computed");
            f.key = key;
            f.fitKey = named.key;
            f.name = named.name;
            f.source = sourceOf(key).first;
            f.area = areaName(key);
            if (revision != 0) {
                f.target = it->second.result.target;
                f.total = it->second.result.histogram.total;
            }
            f.revision = revision;
            fits_.push_back(std::move(f));
        }
    }
    emit fitsChanged();
}

void Panel::updateFits() {
    if (!fitTable_ || !fitTable_->isVisible()) return;
    if (fitSettings().autoRefit) {
        fitAll();
        return;
    }
    fitsStale_ = true;
    emit fitsChanged();
}

void Panel::openFitTable() {
    if (!fitTable_) {
        fitTable_ = new FitTable(*this, this);
        connect(fitTable_, &QDialog::finished, this, &Panel::updateFitPlot);
    }
    for (ListedFit& f : fits_) f.revision = 0;   // asked for: fitted again
    fitTable_->show();
    fitTable_->raise();
    fitTable_->activateWindow();
    fitAll();
    updateFitPlot();
}

void Panel::select(const QString& key) {
    if (key == settings_.source || !listed(key)) return;
    list_->clearSelection();
    Settings s = settings_;
    s.source = key;
    setSettings(s);
}

fv::remote::PluginResult Panel::fitAllRemote(const QJsonObject& params) {
    applyJson(params, /*run=*/false);
    fitAll(true);
    fv::remote::PluginResult result;
    QJsonArray rows;
    for (const ListedFit& f : fits_) {
        QJsonObject row{{"source", f.source},
                        {"name", f.name},
                        {"target", f.target},
                        {"total", static_cast<qint64>(f.total)},
                        {"error", f.error}};
        if (f.fit) {
            row["fit"] = fitJson(*f.fit);
            addArray(result, "fit_covariance:" + std::to_string(rows.size()), f.fit->covariance);
        }
        rows.append(row);
    }
    result.json = QJsonDocument(QJsonObject{{"fits", rows}}).toJson(QJsonDocument::Compact).toStdString();
    return result;
}

void Panel::setPicking(bool picking) {
    emit pickingChanged(picking);
    updateFitPlot();   // the range is shown while picking
}

void Panel::openFitDialog() {
    if (!fitDialog_) {
        fitDialog_ = new FitDialog(*this, this);
        connect(fitDialog_, &QDialog::finished, this, [this] {
            setPicking(false);
            updateFitPlot();
        });
    }
    fitDialog_->show();
    fitDialog_->raise();
    fitDialog_->activateWindow();
    updateFitPlot();
}

void Panel::updateFitPlot() {
    const bool dialogOpen = fitDialog_ && fitDialog_->isVisible();
    const bool plotted = plotted_.count(settings_.source) > 0;   // the one fitted
    const bool anyShown = std::any_of(named_.begin(), named_.end(), [](const Fit& f) { return f.shown; });
    rangeOverlay_->setRange(plotted && (fitShown() || dialogOpen || rangeOverlay_->picking()) ? fitSettings().range
                                                                                             : std::nullopt);
    const std::vector<QString> selected = picked();
    std::vector<fv::ui::PlotCurve> curves;
    std::optional<std::size_t> shown;   // the curve of the one fitted
    for (const Result* r : plottedResults()) {
        if (r->key == settings_.source) shown = curves.size();
        curves.push_back({countSeries(*r, settings_.density), colors_[r->key], fv::ui::CurveStyle::Steps});
        curves.back().selected = std::find(selected.begin(), selected.end(), r->key) != selected.end();
    }
    std::vector<FitLabel> labels;
    const auto draw = [&](const fv::ValueHistogram& h, const fv::FitResult& result, const Fit& named) {
        if (h.cumulative || h.counts.empty()) return;
        const double width = (h.edges.back() - h.edges.front()) / static_cast<double>(h.counts.size());
        curves.push_back(fitCurve(fitSeries(result, result.values, result.low, result.high,
                                            width * (settings_.density ? densityScale(h) : 1.0)),
                                  named.color));
        curves.back().alone = true;
        labels.push_back(fitLabel(curves.back(), named.name));
    };
    for (const Fit& f : named_)
        if (plotted && f.shown && f.result) draw(result_.histogram, *f.result, f);
    if (fitTable_ && fitTable_->isVisible())   // every other fit too
        for (const ListedFit& f : fits_) {
            const auto it = results_.find(f.key);
            const Fit* named = namedFit(f.fitKey);
            if (!f.fit || !named || it == results_.end() || plotted_.count(f.key) == 0 ||
                (named->shown && f.key == settings_.source))
                continue;
            draw(it->second.result.histogram, *f.fit, *named);
        }
    if (named_.size() < 2) labels.clear();
    setFitLabels(*plot_, fitLabels_, labels);
    plot_->setCurves(std::move(curves));
    greyRois();
    if (const Look look{colors_[settings_.source], shown ? plot_->drawnWidth(*shown) : 0.0}; look != look_) {
        look_ = look;
        emit lookChanged();
    }
    fitInfo_->setVisible(anyShown);
    if (!anyShown) return;
    QStringList lines;
    for (const Fit& f : named_) {
        if (!f.shown) continue;
        const QString name = named_.size() > 1 ? f.name : tr("Fit");
        if (!f.error.isEmpty() || !f.result) {
            lines << tr("%1: %2").arg(name, f.error);
            continue;
        }
        QString text = fitSummary(*f.result);
        if (named_.size() > 1) text = tr("%1: %2").arg(name, text);
        if (f.stale) text += tr(" (out of date: the histogram changed)");
        lines << text;
    }
    fitInfo_->setText(lines.join('\n'));
}

QString Panel::csv(QChar separator) const {
    std::vector<const Result*> results = plottedResults();
    if (results.empty()) results.push_back(&result_);
    QString text;
    QTextStream out(&text);
    for (const Result* r : results)
        out << "# source " << r->source << ", target " << r->target << ", plane " << r->plane << ", below "
            << r->histogram.below << ", above " << r->histogram.above << ", total " << r->histogram.total << "\n";
    const bool several = results.size() > 1;
    if (several) out << "source" << separator;
    out << "low" << separator << "high" << separator << (settings_.cumulative ? "cumulative" : "count");
    if (settings_.density) out << separator << (settings_.cumulative ? "fraction" : "density");
    out << "\n";
    for (const Result* r : results) {
        const fv::ValueHistogram& h = r->histogram;
        QString source = kept(r->key) ? r->source + QStringLiteral(" (") + r->target + QLatin1Char(')') : r->source;
        if (separator == ',' && (source.contains(',') || source.contains('"')))
            source = '"' + source.replace('"', QStringLiteral("\"\"")) + '"';
        for (std::size_t i = 0; i < h.counts.size(); ++i) {
            if (several) out << source << separator;
            out << QString::number(h.edges[i], 'g', 17) << separator << QString::number(h.edges[i + 1], 'g', 17)
                << separator << QString::number(h.counts[i], 'g', 17);
            if (settings_.density) out << separator << QString::number(h.counts[i] * densityScale(h), 'g', 17);
            out << "\n";
        }
    }
    return text;
}

void Panel::exportCsv() {
    fv::ui::saveCsv(this, tr("Export Histogram"), QStringLiteral("histogram.csv"), csv(','));
}

void Panel::copy() { QApplication::clipboard()->setText(csv('\t')); }

void Panel::readFitJson(const QJsonObject& p, const char* rangeKey, FitSettings& f) const {
    if (p.contains("model")) f.model = fitModelId(p.value("model"));
    if (p.contains(rangeKey)) {
        const QJsonValue v = p.value(rangeKey);
        if (v.isNull()) {
            f.range.reset();
        } else if (v.isString() && v.toString() == "levels") {
            f.range = displayLevels();
        } else {
            const QJsonArray a = v.toArray();
            const std::optional<double> lo = a.size() == 2 ? numberOrNone(a[0]) : std::nullopt;
            const std::optional<double> hi = a.size() == 2 ? numberOrNone(a[1]) : std::nullopt;
            if (!lo || !hi || !(*lo < *hi)) throw bad(std::string("'") + rangeKey + "' must be (low, high) with low < high, \"levels\" or null");
            f.range = fv::ui::PlotRange{*lo, *hi};
        }
    }
    if (p.contains("statistic")) {
        const auto st = fv::fitStatisticFromName(p.value("statistic").toString().toStdString());
        if (!st) throw bad("'statistic' must be \"poisson\" or \"least_squares\" (\"chi2\")");
        f.statistic = *st;
    }
    if (p.contains("integrate")) {
        if (!p.value("integrate").isBool()) throw bad("'integrate' must be true or false");
        f.integrate = p.value("integrate").toBool();
    }
    if (p.contains("params")) {   // replaces what was set for the model
        const QJsonValue v = p.value("params");
        if (!v.isObject() && !v.isNull()) throw bad("'params' must be a dict of parameter name to settings");
        const fv::FitModelInfo* info = fv::findFitModel(f.model);
        std::map<std::string, fv::FitParameterSpec> specs;
        const QJsonObject params = v.toObject();
        for (auto it = params.begin(); it != params.end(); ++it) {
            const std::string name = it.key().toStdString();
            const bool known = std::any_of(info->parameters.begin(), info->parameters.end(),
                                           [&](const fv::FitParameterInfo& q) { return q.name == name; });
            if (!known) {
                std::string names;
                for (const fv::FitParameterInfo& q : info->parameters) names += (names.empty() ? "" : ", ") + q.name;
                throw bad("the " + info->id + " model has no parameter \"" + name + "\" (it has " + names + ")");
            }
            fv::FitParameterSpec spec;
            if (it.value().isDouble()) {   // a number alone: the start value
                spec.value = numberOrNone(it.value());
            } else if (it.value().isObject()) {
                const QJsonObject o = it.value().toObject();
                for (auto k = o.begin(); k != o.end(); ++k) {
                    const QString& field = k.key();
                    if (field == "fixed") {
                        if (!k.value().isBool()) throw bad("'fixed' of " + name + " must be true or false");
                        spec.fixed = k.value().toBool();
                        continue;
                    }
                    std::optional<double> number;
                    if (!k.value().isNull()) {
                        number = numberOrNone(k.value());
                        if (!number) throw bad("'" + field.toStdString() + "' of " + name + " must be a number");
                    }
                    if (field == "value") spec.value = number;
                    else if (field == "lower" || field == "min") spec.lower = number;
                    else if (field == "upper" || field == "max") spec.upper = number;
                    else throw bad("unknown setting '" + field.toStdString() + "' of " + name +
                                   " (value, fixed, lower/min, upper/max)");
                }
            } else {
                throw bad("the settings of " + name + " must be a number (the start) or a dict");
            }
            if (spec.lower && spec.upper && !(*spec.lower <= *spec.upper))
                throw bad("the bounds of " + name + " are empty");
            specs[name] = spec;
        }
        if (specs.empty()) f.parameters.erase(f.model);
        else f.parameters[f.model] = specs;
    }
}

void Panel::applyJson(const QJsonObject& p, bool run) {
    Settings s = settings_;
    for (auto it = p.begin(); it != p.end(); ++it) {
        const QString& key = it.key();
        const QJsonValue v = it.value();
        if (key == "fit" || key == "fit_range" || key == "params" || key == "statistic" || key == "integrate" ||
            key == "auto_refit" || key == "model" || key == "per_layer" || key == "fits") {
            continue;   // below, once the histogram's settings are applied
        } else if (key == "source") {
            if (!v.isString()) throw RemoteError(RemoteError::Code::BadRequest, "histogram: 'source' must be a string");
            const QString src = v.toString();
            s.source = src == "image" || src == "view" || src.startsWith("roi:") || src.startsWith("layer:") ? src : "roi:" + src;
        } else if (key == "bins") {
            if (v.isString()) {
                const std::optional<fv::BinRule> rule = fv::binRuleFromName(v.toString().toStdString());
                if (!rule || *rule == fv::BinRule::Count || *rule == fv::BinRule::Width)
                    throw RemoteError(RemoteError::Code::BadRequest,
                                      "histogram: 'bins' must be a count or one of auto, fd, scott, doane, "
                                      "entropy, sturges, rice, sqrt, integer (use bin_width= for fixed widths)");
                s.binRule = *rule;
            } else if (const double b = number(v, "bins"); b == 0) {   // 0: automatic, as before
                s.binRule = fv::BinRule::FreedmanDiaconis;
            } else if (b >= 1 && b <= double(fv::kMaxHistogramBins) && b == std::floor(b)) {
                s.binRule = fv::BinRule::Count;
                s.bins = static_cast<int>(b);
            } else {
                throw RemoteError(RemoteError::Code::BadRequest, "histogram: 'bins' must be 1.." +
                                                                     std::to_string(fv::kMaxHistogramBins) + " or a rule name");
            }
        } else if (key == "bin_width") {
            const double w = number(v, "bin_width");
            if (!(w > 0.0)) throw RemoteError(RemoteError::Code::BadRequest, "histogram: 'bin_width' must be > 0");
            s.binRule = fv::BinRule::Width;
            s.binWidth = w;
        } else if (key == "entropy_m") {
            const double m = number(v, "entropy_m");
            if (!(m >= 1.0 && m <= 10.0))
                throw RemoteError(RemoteError::Code::BadRequest, "histogram: 'entropy_m' must be 1..10");
            s.entropyM = m;
        } else if (key == "range") {
            const QString r = v.toString();
            if (r == "data") s.range = RangeMode::Data;
            else if (r == "levels") s.range = RangeMode::Levels;
            else if (r == "manual") s.range = RangeMode::Manual;
            else throw RemoteError(RemoteError::Code::BadRequest, "histogram: 'range' must be data, levels or manual");
        } else if (key == "low") {
            s.low = number(v, "low");
            s.range = RangeMode::Manual;
        } else if (key == "high") {
            s.high = number(v, "high");
            s.range = RangeMode::Manual;
        } else if (key == "log" || key == "cumulative" || key == "density" || key == "same_bins") {
            if (!v.isBool()) throw RemoteError(RemoteError::Code::BadRequest, "histogram: '" + key.toStdString() + "' must be true or false");
            (key == "log" ? s.log : key == "density" ? s.density : key == "same_bins" ? s.sameBins : s.cumulative) = v.toBool();
        } else {
            throw RemoteError(RemoteError::Code::BadRequest, "histogram: unknown setting '" + key.toStdString() + "'");
        }
    }
    // entropy_m alone selects the entropy rule; with bins it only sets M.
    if (p.contains("entropy_m") && !p.contains("bins") && !p.contains("bin_width")) s.binRule = fv::BinRule::Entropy;
    // Only one of low/high given: keep the other from the range shown.
    if (s.range == RangeMode::Manual && settings_.range != RangeMode::Manual && !result_.histogram.edges.empty()) {
        if (!p.contains("low")) s.low = result_.low;
        if (!p.contains("high")) s.high = result_.high;
    }

    // The fit: checked in full before anything changes.
    FitSettings f = fitSettings();
    enum class FitAction { Keep, Run, Clear } action = FitAction::Keep;
    if (p.contains("per_layer") && !p.value("per_layer").isBool()) throw bad("'per_layer' must be true or false");
    if (p.contains("fit")) {
        const QJsonValue v = p.value("fit");
        if (v.isString()) {
            f.model = fitModelId(v);
            action = FitAction::Run;
        } else if (v.isBool()) {
            action = v.toBool() ? FitAction::Run : FitAction::Clear;
        } else if (v.isNull()) {
            action = FitAction::Clear;
        } else {
            throw bad("'fit' must be a model name, true, false or null");
        }
    }
    if (p.contains("auto_refit")) {
        if (!p.value("auto_refit").isBool()) throw bad("'auto_refit' must be true or false");
        f.autoRefit = p.value("auto_refit").toBool();
    }
    std::vector<Fit> named;
    if (p.contains("fits")) {   // replaces the list
        for (const char* key : {"fit", "model", "fit_range", "params", "statistic", "integrate"})
            if (p.contains(key)) throw bad(std::string("'") + key + "' does not go with 'fits': give it for each fit");
        const QJsonValue v = p.value("fits");
        if (!v.isArray() && !v.isNull()) throw bad("'fits' must be a list of fits, each with a name");
        std::vector<QColor> used{kCountColour};
        for (const QJsonValue& entry : v.toArray()) {
            const QJsonObject o = entry.toObject();
            for (const QString& key : o.keys())
                if (!QStringList{"name", "model", "range", "params", "statistic", "integrate"}.contains(key))
                    throw bad("unknown setting '" + key.toStdString() +
                              "' of a fit (model, range, params, statistic, integrate)");
            Fit n;
            n.name = o.value("name").toString().simplified();
            if (n.name.isEmpty()) throw bad("every one of 'fits' needs a name");
            if (std::any_of(named.begin(), named.end(), [&](const Fit& other) { return other.name == n.name; }))
                throw bad("two of 'fits' are named \"" + n.name.toStdString() + "\"");
            n.settings.autoRefit = f.autoRefit;
            readFitJson(o, "range", n.settings);
            n.color = named.empty() ? kFitColour : fv::ui::CurveList::freshColor(used);
            used.push_back(n.color);
            named.push_back(std::move(n));
        }
    } else {
        readFitJson(p, "fit_range", f);
    }

    if (p.contains("source")) {   // asked for: shown as well
        plotted_.insert(s.source);
        deleted_.erase(s.source);
    }
    setSettings(s);
    refreshSources();
    if (const bool on = p.value("per_layer").toBool(settings_.perLayer); on != settings_.perLayer) setPerLayer(on);
    if (p.contains("fits")) {
        const bool any = !named.empty();
        if (!any) named.push_back({-1, {}, kFitColour, f});
        setNamedFits(std::move(named));
        for (Fit& n : named_) n.shown = false;
        f = fitSettings();
        if (any && run) result();   // computed now
        for (Fit& n : named_)
            if (any && run) fit(n);
        setFitSettings(f);
        emit fitChanged();
        return;
    }
    const bool fitChangedHere = p.contains("fit") || p.contains("model") || p.contains("fit_range") || p.contains("params") ||
                                p.contains("statistic") || p.contains("integrate") || p.contains("auto_refit");
    if (action == FitAction::Clear) clearFit();
    if (fitChangedHere) setFitSettings(f);
    if (action == FitAction::Run) {
        result();   // the histogram for these settings, computed now
        runFit();
    }
}

QJsonObject Panel::resultJson() {
    const Result& r = result();
    const fv::ValueHistogram& h = r.histogram;
    QJsonObject json{{"source", r.source},
                       {"target", r.target},
                       {"kept", kept(r.key) != nullptr},
                       {"closed", closed(r.key)},
                       {"plane", static_cast<qint64>(r.plane)},
                       {"bins", static_cast<qint64>(h.counts.size())},
                       {"bin_rule", fv::binRuleName(settings_.binRule)},
                       {"bin_width", h.counts.empty() ? 0.0
                                                      : (h.edges.back() - h.edges.front()) / double(h.counts.size())},
                       {"widened", r.widened},
                       {"entropy_m", settings_.entropyM},
                       {"low", r.low},
                       {"high", r.high},
                       {"range", rangeName(settings_.range)},
                       {"log", settings_.log},
                       {"cumulative", h.cumulative},
                       {"density", settings_.density},
                       {"same_bins", settings_.sameBins},
                       {"per_layer", settings_.perLayer},
                       {"below", static_cast<qint64>(h.below)},
                       {"above", static_cast<qint64>(h.above)},
                       {"total", static_cast<qint64>(h.total)},
                       {"error", r.error}};
    if (fitShown() && fitResult()) json["fit"] = fitJson(*fitResult());
    else if (fitShown()) json["fit_error"] = fitError();
    QJsonArray fits;
    for (const Fit& f : named_) {
        if (!f.shown) continue;
        QJsonObject o{{"name", f.name}, {"error", f.error}};
        if (f.result) o["fit"] = fitJson(*f.result);
        fits.append(o);
    }
    if (!fits.isEmpty()) json["fits"] = fits;
    return json;
}

void Plugin::initialize(fv::ui::PluginHost& host) {
    panel_ = new Panel(host, host.settings(*this), host.memory(*this));
    QDockWidget* dock = host.addDock(panel_, tr("Histogram"), QStringLiteral("histogramDock"));
    connect(dock, &QDockWidget::visibilityChanged, panel_, &Panel::setOnScreen);
    auto* action = dock->toggleViewAction();
    action->setText(tr("&Histogram"));
    action->setShortcut(QKeySequence(Qt::Key_H));
    action->setToolTip(tr("Show the value histogram (H)"));
    host.addToolAction(action);

    // The main histogram for FFT and Python, computed if needed. The panel
    // offers each one it has made by itself as well.
    host.addSeries(QStringLiteral("histogram"), tr("Selected histogram"), tr("Histogram"), [this] { return panel_->series(); },
                   false);

    // Python: viewer.histogram(**settings) -> the plotted data. Settings, if
    // given, change the panel first.
    host.addRemoteMethod("histogram", "get", [this](const QJsonObject& params) {
        panel_->applyJson(params);
        fv::remote::PluginResult result;
        const QJsonObject json = panel_->resultJson();   // computes if needed
        const fv::ValueHistogram& h = panel_->result().histogram;
        result.json = QJsonDocument(json).toJson(QJsonDocument::Compact).toStdString();
        addArray(result, "edges", h.edges);
        addArray(result, "counts", h.counts);
        // Each fit shown: its curve as counts per bin, and its covariance.
        if (!h.counts.empty() && !h.cumulative) {
            const double width = (h.edges.back() - h.edges.front()) / static_cast<double>(h.counts.size());
            const auto add = [&](const fv::FitResult& fit, const std::string& suffix) {
                std::vector<double> x, y;
                const fv::Series curve = fitSeries(fit, fit.values, fit.low, fit.high, width);
                for (std::size_t i = 0; i < curve.size(); ++i) {
                    if (!std::isfinite(curve.values[i])) continue;
                    x.push_back(curve.at(i));
                    y.push_back(curve.values[i]);
                }
                addArray(result, "fit_x" + suffix, x);
                addArray(result, "fit_y" + suffix, y);
                addArray(result, "fit_covariance" + suffix, fit.covariance);
            };
            if (panel_->fitShown() && panel_->fitResult()) add(*panel_->fitResult(), {});
            int index = 0;
            for (const Fit& f : panel_->namedFits()) {
                if (!f.shown) continue;
                if (f.result) add(*f.result, ":" + std::to_string(index));
                ++index;
            }
        }
        return result;
    });

    // Python: viewer.fit_histograms(**settings) -> every histogram plotted, fitted.
    host.addRemoteMethod("histogram", "fit_all",
                         [this](const QJsonObject& params) { return panel_->fitAllRemote(params); });

    // Python: viewer.fit_models() -> the models and their parameters.
    host.addRemoteMethod("histogram", "models", [](const QJsonObject&) {
        fv::remote::PluginResult result;
        result.json = QJsonDocument(modelsJson()).toJson(QJsonDocument::Compact).toStdString();
        return result;
    });
}

} // namespace fv::plugins::histogram
