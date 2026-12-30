#include "FitDialog.h"

#include "Histogram.h"

#include "fv/ui/CurveList.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QPainter>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSplitter>
#include <QTextStream>
#include <QToolButton>
#include <QVBoxLayout>
#include <qwt_plot_marker.h>
#include <qwt_text.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <utility>

namespace fv::plugins::histogram {

using fv::ui::fitNumberText;
using fv::ui::parseFitNumber;

namespace {

constexpr int kCurveSamples = 400;
const QColor kStartColour(170, 170, 170);

} // namespace

void copyTable(const fv::io::TableEntry& table) {
    QApplication::clipboard()->setText(QString::fromStdString(
        fv::io::tableText(table, *fv::io::findTableFormat("tsv"), {.notesInText = true, .progress = {}})));
}

QString fitStatisticLabel(fv::FitStatistic statistic) {
    return statistic == fv::FitStatistic::Poisson ? QStringLiteral("D/ndf") : QStringLiteral("χ²/ndf");
}

QString fitSummary(const fv::FitResult& result) {
    const fv::FitModelInfo* info = fv::findFitModel(result.model);
    QStringList parts;
    for (std::size_t i = 0; info && i < result.values.size() && i < info->parameters.size(); ++i) {
        const fv::FitParameterInfo& p = info->parameters[i];
        if (p.unit == fv::FitUnit::Counts) continue;   // areas: in the dialog
        const QString label = QString::fromStdString(p.label);
        if (result.fixed[i])
            parts << QStringLiteral("%1 = %2 (fixed)").arg(label, QString::number(result.values[i], 'g', 6));
        else
            parts << QStringLiteral("%1 = %2").arg(label, fv::ui::fitValueText(result.values[i], result.errors[i]));
    }
    QString text = info ? QString::fromStdString(info->name) + QStringLiteral(": ") : QString();
    text += parts.join(QStringLiteral(", "));
    const double perNdf = result.ndf > 0 ? result.statisticValue / result.ndf : result.statisticValue;
    text += QStringLiteral("; %1 = %2").arg(fitStatisticLabel(result.statistic), QString::number(perNdf, 'f', 3));
    if (!result.converged) text += QObject::tr(" — did not converge");
    return text;
}

fv::Series fitSeries(const fv::FitResult& result, const std::vector<double>& values, double low, double high,
                     double binWidth) {
    fv::Series s;
    s.title = QObject::tr("Fit (%1)").arg(QString::fromStdString(result.model)).toStdString();
    if (!(high > low) || !(binWidth > 0.0)) return s;
    const double step = (high - low) / kCurveSamples;
    std::vector<double> y;
    y.reserve(kCurveSamples + 1);
    for (int i = 0; i <= kCurveSamples; ++i) y.push_back(fv::fitDensity(result.model, values, low + step * i) * binWidth);
    s.position = fv::Series::Steps{low, step};
    s.values = std::move(y);
    return s;
}

fv::ui::PlotCurve fitCurve(fv::Series series, const QColor& colour, Qt::PenStyle pen) {
    fv::ui::PlotCurve c{std::move(series), colour, fv::ui::CurveStyle::Line};
    c.width = pen == Qt::SolidLine ? 1.5 : 1.0;
    c.pen = pen;
    c.smooth = true;
    c.scalesAxes = false;   // its tails would stretch a log axis
    return c;
}

namespace {

/// A name above a peak, or below its top if the plot ends there.
class NameMarker : public QwtPlotMarker {
protected:
    void drawLabel(QPainter* painter, const QRectF& canvas, const QPointF& at) const override {
        const double height = label().textSize(painter->font()).height() + spacing();
        const bool fits = at.y() - height >= canvas.top();
        QwtPlotMarker::drawLabel(painter, canvas, {at.x(), fits ? at.y() : at.y() + height + spacing()});
    }
};

} // namespace

FitLabel fitLabel(const fv::ui::PlotCurve& curve, const QString& name) {
    FitLabel label{name, curve.color};
    double highest = -std::numeric_limits<double>::infinity();
    for (std::size_t i = 0; i < curve.series.size(); ++i)
        if (const double y = curve.series.values[i]; std::isfinite(y) && y > highest) {
            highest = y;
            label.x = curve.series.at(i);
            label.y = y;
        }
    return label;
}

void setFitLabels(QwtPlot& plot, std::vector<QwtPlotMarker*>& shown, const std::vector<FitLabel>& labels) {
    for (QwtPlotMarker* marker : shown) {
        marker->detach();
        delete marker;
    }
    shown.clear();
    for (const FitLabel& label : labels) {
        QwtText text(label.name, QwtText::PlainText);
        text.setColor(label.color);
        auto* marker = new NameMarker;
        marker->setLabel(text);
        marker->setLabelAlignment(Qt::AlignTop | Qt::AlignHCenter);
        marker->setSpacing(4);
        marker->setValue(label.x, label.y);
        marker->setZ(100.0);   // above the curves
        marker->attach(&plot);
        shown.push_back(marker);
    }
}

double fitExpected(const std::string& model, const std::vector<double>& values, double a, double b,
                   bool integrate) {
    const double w = b - a;
    if (!integrate) return fv::fitDensity(model, values, 0.5 * (a + b)) * w;
    return (fv::fitDensity(model, values, a) + 4.0 * fv::fitDensity(model, values, 0.5 * (a + b)) +
            fv::fitDensity(model, values, b)) *
           (w / 6.0);
}

FitDialog::FitDialog(Panel& panel, QWidget* parent) : QDialog(parent), panel_(panel) {
    setWindowTitle(tr("Fit Histogram"));
    setModal(false);
    resize(1080, 700);

    list_ = new fv::ui::CurveList({tr("Fit"), tr("Model"), tr("Centre"), tr("Stat./ndf")});
    list_->setSelectionMode(QAbstractItemView::SingleSelection);
    list_->setRootIsDecorated(false);
    list_->setMaximumHeight(130);
    list_->setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed);
    list_->header()->setStretchLastSection(false);
    list_->header()->setSectionResizeMode(QHeaderView::ResizeToContents);
    list_->header()->setSectionResizeMode(1, QHeaderView::Stretch);
    list_->setToolTip(tr("The fits of the histogram, e.g. one for each peak. Tick one to fit and draw it, click it to\n"
                         "change it, double-click its name to rename it."));
    auto* addButton = new QToolButton;
    addButton->setText(tr("Add"));
    addButton->setToolTip(tr("Another fit, e.g. of another peak, starting with the settings of this one"));
    remove_ = new QToolButton;
    remove_->setText(tr("Remove"));
    remove_->setToolTip(tr("Remove the chosen fit (Delete)"));
    auto* colorButton = new QToolButton;
    colorButton->setText(tr("Colour…"));
    colorButton->setToolTip(tr("The colour of the chosen fit"));

    model_ = new QComboBox;
    for (const fv::FitModelInfo& m : fv::fitModels()) {
        model_->addItem(QString::fromStdString(m.name), QString::fromStdString(m.id));
        model_->setItemData(model_->count() - 1, QString::fromStdString(m.description), Qt::ToolTipRole);
    }
    model_->setToolTip(tr("The model fitted to the bins"));
    statistic_ = new QComboBox;
    statistic_->addItem(tr("Poisson likelihood"), static_cast<int>(fv::FitStatistic::Poisson));
    statistic_->setItemData(0, tr("Right for any counts, including the few in a peak's tails (the default)"),
                            Qt::ToolTipRole);
    statistic_->addItem(tr("Least squares (χ²)"), static_cast<int>(fv::FitStatistic::LeastSquares));
    statistic_->setItemData(1, tr("χ² with σ = √n: the usual choice when every bin has many counts"),
                            Qt::ToolTipRole);
    integrate_ = new QCheckBox(tr("Integrate bins"));
    integrate_->setToolTip(tr("Integrate the model over each bin rather than taking its value at the centre:\n"
                              "matters when bins are wide compared with the peak"));
    autoRefit_ = new QCheckBox(tr("Auto refit"));
    autoRefit_->setToolTip(tr("Fit again whenever the histogram or these settings change (e.g. as an ROI moves)"));
    log_ = new QCheckBox(tr("Log"));
    log_->setToolTip(tr("Logarithmic count axis"));
    log_->setChecked(panel_.logAxis());

    low_ = new QLineEdit;
    high_ = new QLineEdit;
    for (QLineEdit* e : {low_, high_}) {
        fv::ui::takeNumbersOnly(e);
        e->setMaximumWidth(110);
        e->setPlaceholderText(tr("all"));
    }
    low_->setToolTip(tr("The fit uses the bins whose centres lie in the range; empty: every bin"));
    high_->setToolTip(low_->toolTip());
    pick_ = new QToolButton;
    pick_->setText(tr("Pick Range"));
    pick_->setCheckable(true);
    pick_->setToolTip(tr("Click either side of the peak, on this plot or the panel's. Escape or a right click "
                         "cancels.\nThe range's edges can be dragged afterwards."));
    auto* levels = new QToolButton;
    levels->setText(tr("Levels"));
    levels->setToolTip(tr("Use the display levels as the range"));
    auto* all = new QToolButton;
    all->setText(tr("All"));
    all->setToolTip(tr("Fit every bin"));

    plot_ = new fv::ui::SeriesPlot;
    plot_->setTitlesFromCurves(false);
    plot_->setAxisTitle(QwtAxis::XBottom, tr("value"));
    plot_->setAxisTitle(QwtAxis::YLeft, tr("count"));
    plot_->setMinimumHeight(200);
    overlay_ = new fv::ui::RangeOverlay(plot_);   // after the plot's navigator

    residualPlot_ = new fv::ui::ResidualPlot(plot_);
    residualPlot_->setToolTip(tr("Residuals: (n − m)/√m, each bin's count n against the model's m in units of its\n"
                                 "Poisson error. A good fit scatters about 0, mostly within the dotted lines at ±2.\n"
                                 "Right-drag up/down or the wheel zooms vertically, left-drag scrolls, a double-click\n"
                                 "resets. Horizontally it follows the plot above."));

    table_ = new fv::ui::FitParameterTable;
    table_->valueToFix = [this](std::size_t row) {   // the result, else the guess
        const auto& r = panel_.fitResult();
        if (r && r->model == panel_.fitSettings().model && row < r->values.size()) return r->values[row];
        try {
            return panel_.guessFit().at(row);
        } catch (const std::exception&) {
            return std::numeric_limits<double>::quiet_NaN();
        }
    };
    auto* guessButton = new QToolButton;
    guessButton->setText(tr("Guess"));
    guessButton->setToolTip(tr("Fill the start values (except fixed ones) from the data in the range"));
    auto* useButton = new QToolButton;
    useButton->setText(tr("Use Results"));
    useButton->setToolTip(tr("Copy the fit's results into the start values, to refine the fit from them"));
    auto* resetButton = new QToolButton;
    resetButton->setText(tr("Reset"));
    resetButton->setToolTip(tr("Clear the start values, bounds and fixed parameters of this model"));

    results_ = new QPlainTextEdit;
    results_->setReadOnly(true);
    results_->setMaximumHeight(110);
    status_ = new QLabel;
    status_->setWordWrap(true);

    auto* fitButton = new QPushButton(tr("Fit"));
    fitButton->setDefault(true);
    auto* clearButton = new QPushButton(tr("Clear Fits"));
    clearButton->setToolTip(tr("Take every fit off the plots; the settings stay"));
    auto* copyButton = new QPushButton(tr("Copy"));
    copyButton->setToolTip(tr("Copy the results of the fits shown as tab-separated text"));
    auto* exportButton = new QPushButton(tr("Export…"));
    exportButton->setToolTip(tr("Save the results of the fits shown, with each bin's count, model and residual, as CSV"));
    auto* closeButton = new QPushButton(tr("Close"));

    auto* options = new QHBoxLayout;
    options->addWidget(new QLabel(tr("Model")));
    options->addWidget(model_, 1);
    options->addWidget(statistic_);
    auto* range = new QHBoxLayout;
    range->addWidget(new QLabel(tr("Range")));
    range->addWidget(low_);
    range->addWidget(new QLabel(QStringLiteral("–")));
    range->addWidget(high_);
    range->addWidget(pick_);
    range->addWidget(levels);
    range->addWidget(all);
    auto* parameterButtons = new QHBoxLayout;
    parameterButtons->addWidget(new QLabel(tr("Parameters")));
    parameterButtons->addStretch(1);
    parameterButtons->addWidget(guessButton);
    parameterButtons->addWidget(useButton);
    parameterButtons->addWidget(resetButton);
    auto* buttons = new QHBoxLayout;
    buttons->addWidget(fitButton);
    buttons->addWidget(clearButton);
    buttons->addStretch(1);
    buttons->addWidget(copyButton);
    buttons->addWidget(exportButton);
    buttons->addWidget(closeButton);
    auto* fitButtons = new QHBoxLayout;
    fitButtons->addWidget(addButton);
    fitButtons->addWidget(remove_);
    fitButtons->addWidget(colorButton);
    fitButtons->addStretch(1);
    fitButtons->addWidget(integrate_);
    fitButtons->addWidget(autoRefit_);
    auto* left = new QWidget;
    auto* leftLayout = new QVBoxLayout(left);
    leftLayout->setContentsMargins(0, 0, 0, 0);
    auto* side = new QWidget;
    auto* layout = new QVBoxLayout(side);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(list_);
    layout->addLayout(fitButtons);
    layout->addLayout(options);
    layout->addLayout(range);
    auto* plots = new QSplitter(Qt::Vertical);   // drag the divider to resize the residuals
    plots->addWidget(plot_);
    plots->addWidget(residualPlot_);
    plots->setChildrenCollapsible(false);
    plots->setStretchFactor(0, 3);
    plots->setStretchFactor(1, 1);
    plots->setSizes({430, 150});
    leftLayout->addWidget(plots, 1);
    leftLayout->addWidget(log_);
    layout->addLayout(parameterButtons);
    layout->addWidget(table_, 1);
    layout->addWidget(results_);
    layout->addWidget(status_);
    layout->addLayout(buttons);
    auto* halves = new QSplitter;
    halves->addWidget(left);
    halves->addWidget(side);
    halves->setChildrenCollapsible(false);
    halves->setStretchFactor(0, 3);
    halves->setStretchFactor(1, 2);
    halves->setSizes({620, 440});
    auto* whole = new QVBoxLayout(this);
    whole->addWidget(halves);

    connect(list_, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* item) {
        // Later, as it fills the list again.
        if (item && !syncing_)
            QMetaObject::invokeMethod(this, [this, key = item->data(0, Qt::UserRole).toInt()] { panel_.chooseFit(key); },
                                      Qt::QueuedConnection);
    });
    connect(list_, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem* item) {
        if (syncing_) return;
        const int key = item->data(0, Qt::UserRole).toInt();
        const bool on = item->checkState(0) == Qt::Checked;
        const QString name = item->text(0);
        QMetaObject::invokeMethod(this, [this, key, on, name] {
            for (const Fit& f : panel_.namedFits()) {
                if (f.key != key) continue;
                if (f.name != name) panel_.renameFit(key, name);
                else if (f.shown != on) panel_.setFitShown(key, on);
                return;
            }
        }, Qt::QueuedConnection);
    });
    connect(addButton, &QToolButton::clicked, &panel_, &Panel::addFit);
    const auto remove = [this] { panel_.removeFit(panel_.chosenFit().key); };
    connect(remove_, &QToolButton::clicked, this, remove);
    connect(list_, &fv::ui::CurveList::deleteRequested, this, remove);
    connect(colorButton, &QToolButton::clicked, this, [this] {
        const int key = panel_.chosenFit().key;   // another may be chosen meanwhile
        if (const auto color = fv::ui::CurveList::askColor(this, panel_.chosenFit().color, tr("Fit Colour")))
            panel_.setFitColor(key, *color);
    });

    syncControls();
    updatePlot();
    updateResults();

    connect(model_, &QComboBox::activated, this, &FitDialog::readControls);
    connect(statistic_, &QComboBox::activated, this, &FitDialog::readControls);
    connect(integrate_, &QCheckBox::toggled, this, &FitDialog::readControls);
    connect(autoRefit_, &QCheckBox::toggled, this, &FitDialog::readControls);
    connect(low_, &QLineEdit::editingFinished, this, &FitDialog::readControls);
    connect(high_, &QLineEdit::editingFinished, this, &FitDialog::readControls);
    connect(table_, &fv::ui::FitParameterTable::edited, this, &FitDialog::readControls);
    connect(log_, &QCheckBox::toggled, this, &FitDialog::updatePlot);
    connect(pick_, &QToolButton::toggled, &panel_, &Panel::setPicking);
    connect(levels, &QToolButton::clicked, this, &FitDialog::rangeFromLevels);
    connect(all, &QToolButton::clicked, this, [this] {
        FitSettings f = panel_.fitSettings();
        f.range.reset();
        panel_.setFitSettings(f);
    });
    connect(guessButton, &QToolButton::clicked, this, &FitDialog::guess);
    connect(useButton, &QToolButton::clicked, this, &FitDialog::useResults);
    connect(resetButton, &QToolButton::clicked, this, &FitDialog::clearParameters);
    connect(fitButton, &QPushButton::clicked, &panel_, &Panel::runFit);
    connect(clearButton, &QPushButton::clicked, &panel_, &Panel::clearFits);
    connect(copyButton, &QPushButton::clicked, this, &FitDialog::copy);
    connect(exportButton, &QPushButton::clicked, this, &FitDialog::openExport);
    connect(closeButton, &QPushButton::clicked, this, &QDialog::close);

    connect(overlay_, &fv::ui::RangeOverlay::rangeChosen, this, [this](double lo, double hi) {
        panel_.setPicking(false);
        FitSettings f = panel_.fitSettings();
        f.range = fv::ui::PlotRange{lo, hi};
        panel_.setFitSettings(f);
    });
    connect(overlay_, &fv::ui::RangeOverlay::pickCancelled, &panel_, [this] { panel_.setPicking(false); });
    connect(&panel_, &Panel::pickingChanged, overlay_, &fv::ui::RangeOverlay::setPicking);
    connect(&panel_, &Panel::pickingChanged, this, [this](bool picking) {
        const QSignalBlocker blocker(pick_);
        pick_->setChecked(picking);
    });
    connect(&panel_, &Panel::fitSettingsChanged, this, [this] {
        syncControls();
        updatePlot();
    });
    connect(&panel_, &Panel::histogramChanged, this, &FitDialog::updatePlot);
    connect(&panel_, &Panel::lookChanged, this, &FitDialog::updatePlot);
    connect(&panel_, &Panel::fitChanged, this, [this] {
        updateResults();
        updatePlot();
    });
}

void FitDialog::syncControls() {
    syncing_ = true;
    const FitSettings& f = panel_.fitSettings();
    {
        const QSignalBlocker b1(model_), b2(statistic_), b3(integrate_), b4(autoRefit_), b5(low_), b6(high_);
        model_->setCurrentIndex(model_->findData(QString::fromStdString(f.model)));
        statistic_->setCurrentIndex(statistic_->findData(static_cast<int>(f.statistic)));
        integrate_->setChecked(f.integrate);
        autoRefit_->setChecked(f.autoRefit);
        low_->setText(f.range ? fitNumberText(f.range->first) : QString());
        high_->setText(f.range ? fitNumberText(f.range->second) : QString());
    }
    const fv::FitModelInfo* info = fv::findFitModel(f.model);
    std::vector<fv::ui::FitParameterTable::Parameter> parameters;
    if (info)
        for (const fv::FitParameterInfo& p : info->parameters)
            parameters.push_back({p.name, p.label, p.description, p.lower, p.upper});
    table_->setParameters(std::move(parameters));
    table_->setSpecs(f.specs());
    syncing_ = false;
    updateResults();
}

void FitDialog::readControls() {
    if (syncing_) return;
    FitSettings f = panel_.fitSettings();
    const std::string model = model_->currentData().toString().toStdString();
    const bool modelChanged = model != f.model;
    f.model = model;
    f.statistic = static_cast<fv::FitStatistic>(statistic_->currentData().toInt());
    f.integrate = integrate_->isChecked();
    f.autoRefit = autoRefit_->isChecked();
    const std::optional<double> lo = parseFitNumber(low_->text()), hi = parseFitNumber(high_->text());
    if (lo && hi && *lo < *hi) f.range = fv::ui::PlotRange{*lo, *hi};
    else if (low_->text().trimmed().isEmpty() && high_->text().trimmed().isEmpty()) f.range.reset();
    if (!modelChanged) {   // the table shows the old model's parameters until it is refilled
        const auto specs = table_->specs();
        if (specs.empty()) f.parameters.erase(model);
        else f.parameters[model] = specs;
    }
    panel_.setFitSettings(f);   // syncs the controls back (e.g. a swapped or rejected range)
}

void FitDialog::guess() {
    std::vector<double> values;
    try {
        values = panel_.guessFit();
    } catch (const std::exception& e) {
        status_->setText(tr("Cannot guess: %1").arg(QString::fromStdString(e.what())));
        return;
    }
    table_->setStarts(values, /*fixedToo=*/false);
    readControls();
}

void FitDialog::useResults() {
    const auto& r = panel_.fitResult();
    if (!r || r->model != panel_.fitSettings().model) {
        status_->setText(tr("No result of this model to use"));
        return;
    }
    table_->setStarts(r->values, /*fixedToo=*/true);
    readControls();
}

void FitDialog::clearParameters() {
    FitSettings f = panel_.fitSettings();
    f.parameters.erase(f.model);
    panel_.setFitSettings(f);
}

void FitDialog::rangeFromLevels() {
    const fv::ui::PlotRange levels = panel_.displayLevels();
    if (!(levels.second > levels.first)) return;
    FitSettings f = panel_.fitSettings();
    f.range = levels;
    panel_.setFitSettings(f);
}

void FitDialog::syncFits() {
    const bool outer = std::exchange(syncing_, true);
    list_->clear();
    for (const Fit& f : panel_.namedFits()) {
        auto* item = new QTreeWidgetItem(list_);
        item->setFlags(item->flags() | Qt::ItemIsEditable);
        item->setData(0, Qt::UserRole, f.key);
        item->setText(0, f.name);
        item->setIcon(0, fv::ui::CurveList::swatch(f.color));
        item->setCheckState(0, f.shown ? Qt::Checked : Qt::Unchecked);
        const fv::FitModelInfo* info = fv::findFitModel(f.settings.model);
        item->setText(1, info ? QString::fromStdString(info->name) : QString());
        if (f.result) {
            for (std::size_t i = 0; i < f.result->names.size(); ++i)
                if (f.result->names[i] == "mu") item->setText(2, fv::ui::fitValueText(f.result->values[i], f.result->errors[i]));
            item->setText(3, f.result->ndf > 0 ? QString::number(f.result->statisticValue / f.result->ndf, 'f', 3)
                                               : QStringLiteral("—"));
            if (!f.result->converged) item->setText(3, tr("did not converge"));
        } else if (f.shown) {
            item->setText(3, tr("failed"));
            item->setToolTip(3, f.error);
        }
        if (f.key == panel_.chosenFit().key) list_->setCurrentItem(item);
    }
    remove_->setEnabled(panel_.namedFits().size() > 1);
    syncing_ = outer;
}

void FitDialog::updateResults() {
    syncFits();
    const auto& r = panel_.fitResult();
    const bool same = r && r->model == panel_.fitSettings().model;
    if (same) table_->setResults(r->values, r->errors, r->fixed);
    else table_->setResults({}, {}, {});

    if (!panel_.fitError().isEmpty()) {
        results_->clear();
        status_->setText(tr("<span style='color:#e05050'>%1</span>").arg(panel_.fitError().toHtmlEscaped()));
        return;
    }
    if (!r) {
        results_->clear();
        status_->setText(panel_.fitShown() ? QString() : tr("Choose a model and a range, then Fit."));
        return;
    }
    QStringList lines;
    const fv::FitModelInfo* info = fv::findFitModel(r->model);
    lines << tr("%1, %2; %3 bins in [%4, %5]")
                 .arg(info ? QString::fromStdString(info->name) : QString::fromStdString(r->model),
                      r->statistic == fv::FitStatistic::Poisson ? tr("Poisson likelihood") : tr("least squares"))
                 .arg(r->bins)
                 .arg(r->low, 0, 'g', 6)
                 .arg(r->high, 0, 'g', 6);
    const double perNdf = r->ndf > 0 ? r->statisticValue / r->ndf : std::numeric_limits<double>::quiet_NaN();
    lines << tr("%1 = %2 / %3 = %4")
                 .arg(fitStatisticLabel(r->statistic), QString::number(r->statisticValue, 'g', 6))
                 .arg(r->ndf)
                 .arg(perNdf, 0, 'f', 3);
    lines << (r->converged ? tr("Converged in %1 iterations").arg(r->iterations)
                           : tr("Did not converge after %1 iterations: %2")
                                 .arg(r->iterations)
                                 .arg(QString::fromStdString(r->message)));
    for (const auto& [name, value] : r->derived)
        lines << QStringLiteral("%1 = %2").arg(QString::fromStdString(name), QString::number(value, 'g', 6));
    results_->setPlainText(lines.join('\n'));
    QString status;
    if (panel_.fitStale()) status = tr("The histogram changed since the fit: Fit again (or tick Auto refit).");
    else if (!same) status = tr("The result is of another model: Fit again.");
    status_->setText(status);
}

void FitDialog::updatePlot() {
    const Result& result = panel_.shownResult();
    const fv::ValueHistogram& h = result.histogram;
    const FitSettings& f = panel_.fitSettings();
    const bool usable = !h.counts.empty() && !h.cumulative;
    std::vector<fv::ui::PlotCurve> curves;

    // The bins around the range: half its width more on each side.
    double shownLow = 0.0, shownHigh = 0.0;
    if (usable) {
        shownLow = h.edges.front();
        shownHigh = h.edges.back();
        // Of every fit shown, so that all of them can be seen.
        std::optional<fv::ui::PlotRange> around = f.range;
        for (const Fit& other : panel_.namedFits()) {
            if (!around || !other.shown || !other.result) continue;
            if (!other.settings.range) around.reset();
            else around = fv::ui::PlotRange{std::min(around->first, other.settings.range->first),
                                            std::max(around->second, other.settings.range->second)};
        }
        if (around) {
            const double margin = 0.5 * (f.range->second - f.range->first);
            shownLow = std::max(shownLow, around->first - margin);
            shownHigh = std::min(shownHigh, around->second + margin);
        }
        std::vector<double> edges, counts;
        for (std::size_t i = 0; i < h.counts.size(); ++i) {
            if (h.edges[i + 1] < shownLow || h.edges[i] > shownHigh) continue;
            if (edges.empty()) edges.push_back(h.edges[i]);
            edges.push_back(h.edges[i + 1]);
            counts.push_back(h.counts[i]);
        }
        if (!counts.empty()) {
            fv::Series s;
            s.position = fv::Series::Bins{std::move(edges)};
            s.values = std::move(counts);
            curves.push_back({std::move(s), panel_.shownLook().color, fv::ui::CurveStyle::Steps});
            curves.back().width = panel_.shownLook().width;
        }
    }
    const double width = usable ? (h.edges.back() - h.edges.front()) / static_cast<double>(h.counts.size()) : 0.0;
    const double fitLow = f.range ? f.range->first : (usable ? h.edges.front() : 0.0);
    const double fitHigh = f.range ? f.range->second : (usable ? h.edges.back() : 0.0);

    // Where the fit starts from: the values given, the rest guessed.
    if (usable) {
        try {
            std::vector<double> values = panel_.guessFit();
            const fv::FitModelInfo* info = fv::findFitModel(f.model);
            const auto& specs = f.specs();
            for (std::size_t i = 0; info && i < values.size(); ++i) {
                const auto it = specs.find(info->parameters[i].name);
                if (it != specs.end() && it->second.value) values[i] = *it->second.value;
            }
            fv::FitResult model;
            model.model = f.model;
            curves.push_back(fitCurve(fitSeries(model, values, fitLow, fitHigh, width), kStartColour, Qt::DashLine));
        } catch (const std::exception&) {
        }
    }

    // The fits and their residuals, the chosen one over the others.
    std::vector<const Fit*> fits;
    for (const Fit& other : panel_.namedFits())
        if (&other != &panel_.chosenFit()) fits.push_back(&other);
    fits.push_back(&panel_.chosenFit());
    std::vector<fv::ui::PlotCurve> residuals;
    std::vector<FitLabel> labels;
    for (const Fit* fit : fits) {
        if (!usable || !fit->result) continue;
        const fv::FitResult& r = *fit->result;
        curves.push_back(fitCurve(fitSeries(r, r.values, r.low, r.high, width), fit->color));
        labels.push_back(fitLabel(curves.back(), fit->name));
        std::vector<double> centres, values;
        for (std::size_t i = 0; i < h.counts.size(); ++i) {
            const double centre = 0.5 * (h.edges[i] + h.edges[i + 1]);
            if (centre < r.low || centre > r.high) continue;
            const double m = fitExpected(r.model, r.values, h.edges[i], h.edges[i + 1], fit->integrated);
            if (!(m > 0.0) || !std::isfinite(m)) continue;
            centres.push_back(centre);
            values.push_back((h.counts[i] - m) / std::sqrt(m));
        }
        fv::ui::PlotCurve sticks{{}, fit->color, fv::ui::CurveStyle::Sticks};
        sticks.series.position = fv::Series::Points{std::move(centres)};
        sticks.series.values = std::move(values);
        sticks.scalesAxes = fit == fits.back();
        residuals.push_back(std::move(sticks));
    }
    if (panel_.namedFits().size() < 2) labels.clear();
    setFitLabels(*plot_, labels_, labels);

    plot_->setLogarithmic(false, log_->isChecked());
    overlay_->setRange(f.range);
    plot_->setCurves(std::move(curves));
    residualPlot_->setResiduals(std::move(residuals), 3.0, true);   // at least ±3, so the scale does not jump with each fit

    if (!usable && panel_.fitError().isEmpty())
        status_->setText(h.cumulative ? tr("A cumulative histogram cannot be fitted: untick Cumulative in the panel.")
                                      : tr("No histogram to fit."));
}

fv::Metadata FitDialog::notes() const {
    fv::Metadata out;
    const Result& result = panel_.shownResult();
    const auto add = [&](const QString& line) { out.append({"COMMENT", "", line.toStdString()}); };
    const auto number = [](double v) { return QString::number(v, 'g', QLocale::FloatingPointShortest); };
    add(QStringLiteral("source %1, target %2, plane %3").arg(result.source, result.target).arg(result.plane));
    for (const Fit& f : panel_.namedFits()) {
        if (!f.result) continue;
        const fv::FitResult& r = *f.result;
        add(QStringLiteral("fit %1: model %2, statistic %3, range %4 to %5, bins %6, ndf %7, statistic value %8, iterations %9, converged ")
                .arg(f.name, QString::fromStdString(r.model), fv::fitStatisticName(r.statistic), number(r.low), number(r.high))
                .arg(r.bins)
                .arg(r.ndf)
                .arg(number(r.statisticValue))
                .arg(r.iterations) +
            (r.converged ? QStringLiteral("yes") : QStringLiteral("no")));
    }
    return out;
}

std::shared_ptr<fv::MemoryTable> FitDialog::resultsTable() const {
    std::vector<std::string> fit, parameter, fixed;
    std::vector<double> value;
    std::vector<std::optional<double>> error, start;
    for (const Fit& f : panel_.namedFits()) {
        if (!f.result) continue;
        const fv::FitResult& r = *f.result;
        const auto add = [&](const std::string& name, double v) {
            fit.push_back(f.name.toStdString());
            parameter.push_back(name);
            value.push_back(v);
        };
        for (std::size_t i = 0; i < r.names.size(); ++i) {
            add(r.names[i], r.values[i]);
            error.emplace_back(r.errors[i]);
            fixed.emplace_back(r.fixed[i] ? "yes" : "no");
            start.emplace_back(r.start[i]);
        }
        for (const auto& [name, v] : r.derived) {
            add(name, v);
            error.emplace_back();
            fixed.emplace_back();
            start.emplace_back();
        }
    }
    if (fit.empty()) return nullptr;
    auto out = std::make_shared<fv::MemoryTable>("fit");
    out->addColumn("fit", std::move(fit));
    out->addColumn("parameter", std::move(parameter));
    out->addColumn("value", std::move(value));
    out->addNumbers("error", error);
    out->addColumn("fixed", std::move(fixed));
    out->addNumbers("start", start);
    return out;
}

std::shared_ptr<fv::MemoryTable> FitDialog::binsTable() const {
    const fv::ValueHistogram& h = panel_.shownResult().histogram;
    std::vector<std::string> fit;
    std::vector<double> low, high, count, model;
    std::vector<std::optional<double>> residual;
    for (const Fit& f : panel_.namedFits()) {
        if (!f.result || h.cumulative) continue;
        const fv::FitResult& r = *f.result;
        for (std::size_t i = 0; i < h.counts.size(); ++i) {
            const double centre = 0.5 * (h.edges[i] + h.edges[i + 1]);
            if (centre < r.low || centre > r.high) continue;
            const double m = fitExpected(r.model, r.values, h.edges[i], h.edges[i + 1], f.integrated);
            fit.push_back(f.name.toStdString());
            low.push_back(h.edges[i]);
            high.push_back(h.edges[i + 1]);
            count.push_back(h.counts[i]);
            model.push_back(m);
            residual.push_back(m > 0.0 ? std::optional((h.counts[i] - m) / std::sqrt(m)) : std::nullopt);
        }
    }
    auto out = std::make_shared<fv::MemoryTable>("fitted bins");
    out->addColumn("fit", std::move(fit));
    out->addColumn("low", std::move(low));
    out->addColumn("high", std::move(high));
    out->addColumn("count", std::move(count));
    out->addColumn("model", std::move(model));
    out->addNumbers("residual", residual);
    return out;
}

std::vector<fv::ui::PluginHost::ExportItem> FitDialog::exports() {
    if (!resultsTable()) return {};
    return {{QStringLiteral("fit"), tr("Fit results"), [this] { return resultsTable(); }, notes(), {}, false,
             QStringLiteral("histogram-fit")},
            {QStringLiteral("bins"), tr("Fitted bins"), [this] { return binsTable(); }, notes(), {}, false,
             QStringLiteral("histogram-fit-bins")}};
}

void FitDialog::copy() {
    if (const auto table = resultsTable()) copyTable({"", table, {}, notes(), false});
    else status_->setText(tr("Nothing to copy: Fit first"));
}

void FitDialog::openExport() {
    if (resultsTable()) panel_.openExport(this, {QStringLiteral("fit")});
    else status_->setText(tr("Nothing to export: Fit first"));
}

} // namespace fv::plugins::histogram
