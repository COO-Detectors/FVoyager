#include "FitDialog.h"

#include "Plot.h"

#include "fv/core/ImageMath.h"
#include "fv/ui/CurveList.h"
#include "fv/ui/ExpressionEdit.h"
#include "fv/ui/FitWidgets.h"
#include "fv/ui/PlotNavigator.h"
#include "fv/ui/PlotRange.h"
#include "fv/ui/plugin/LatestTask.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSplitter>
#include <QTextStream>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <exception>
#include <functional>
#include <limits>
#include <memory>

namespace fv::plugins::plot {

using fv::ui::CurveList;
using fv::ui::CurveStyle;
using fv::ui::FitParameterTable;
using fv::ui::PlotCurve;

namespace {

const QColor kStartColour(170, 170, 170);
const char* const kFormulasKey = "formulas";

// What an entry of the model list is.
constexpr int kKindRole = Qt::UserRole + 1;
enum Kind { ReadyMade, Saved, Typed };

QString str(const std::string& s) { return QString::fromStdString(s); }
QString full(double v) { return QString::number(v, 'g', 17); }

double nan() { return std::numeric_limits<double>::quiet_NaN(); }

QString chiSquareText(const fv::CurveFitResult& r) {
    return r.errorsKnown && r.ndf > 0 ? QString::number(r.chiSquare / r.ndf, 'g', 4) : QStringLiteral("—");
}

/// For a CSV field or a tab-separated one.
QString field(QString text, QChar separator) {
    if (separator == '\t') return text.replace('\t', ' ');
    if (!text.contains(separator) && !text.contains('"')) return text;
    return '"' + text.replace(QStringLiteral("\""), QStringLiteral("\"\"")) + '"';
}

/// The extent of a curve's finite positions; nothing if it has none.
std::optional<fv::ui::PlotRange> extent(const fv::Series& s) {
    double low = std::numeric_limits<double>::infinity(), high = -low;
    for (std::size_t i = 0; i < s.size(); ++i)
        if (const double x = s.at(i); std::isfinite(x)) low = std::min(low, x), high = std::max(high, x);
    if (!(low <= high)) return std::nullopt;
    return fv::ui::PlotRange{low, high};
}

} // namespace

QString modelName(const std::string& model) {
    for (const fv::CurveModel& m : fv::curveModels())
        if (m.id == model) return str(m.name);
    return str(model).simplified();
}

QString fitName(const Fit& fit) {
    if (!fit.result) return modelName(fit.settings.model);
    const fv::CurveModel& m = fit.result->model;
    return modelName(m.id.empty() ? m.formula : m.id);
}

QString fitSummary(const Fit& fit) {
    if (!fit.result) return {};
    const fv::CurveFitResult& r = *fit.result;
    QStringList parts;
    for (std::size_t i = 0; i < r.values.size(); ++i) {
        const QString label = str(r.model.parameters[i].label);
        const QString value = QString::number(r.values[i], 'g', 6);
        parts << (r.fixed[i] ? FitDialog::tr("%1 = %2 (fixed)").arg(label, value)
                  : !std::isfinite(r.errors[i]) ? FitDialog::tr("%1 = %2 (error unknown)").arg(label, value)
                             : QStringLiteral("%1 = %2").arg(label, fv::ui::fitValueText(r.values[i], r.errors[i])));
    }
    QString text = fitName(fit) + QStringLiteral(": ") + parts.join(QStringLiteral(", "));
    if (r.errorsKnown && r.ndf > 0) text += QStringLiteral("; χ²/ndf = ") + chiSquareText(r);
    else if (std::isfinite(r.scatter)) text += FitDialog::tr("; scatter %1").arg(QString::number(r.scatter, 'g', 4));
    if (!r.converged) text += FitDialog::tr(" — did not converge");
    else if (!r.message.empty()) text += QStringLiteral(" — ") + str(r.message);
    return text;
}

FitDialog::FitDialog(Panel& panel, fv::ui::PluginSettings store, QWidget* parent)
    : QDialog(parent), panel_(panel), store_(std::move(store)) {
    setWindowTitle(tr("Fit Curve"));
    setModal(false);
    resize(1080, 680);
    const QVariantMap saved = store_.value(kFormulasKey).toMap();
    for (auto it = saved.begin(); it != saved.end(); ++it) saved_[it.key()] = it.value().toString();

    const auto button = [](const QString& text, const QString& tip) {
        auto* b = new QToolButton;
        b->setText(text);
        b->setToolTip(tip);
        return b;
    };

    curves_ = new QComboBox;
    curves_->setToolTip(tr("The curve to fit: any shown in the Plot panel"));
    curves_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);

    list_ = new CurveList({tr("Fit"), tr("χ²/ndf"), tr("Points"), tr("Scatter")});
    list_->setSelectionMode(QAbstractItemView::SingleSelection);
    list_->setRootIsDecorated(false);
    list_->setMaximumHeight(110);
    list_->header()->setStretchLastSection(false);
    list_->header()->setSectionResizeMode(QHeaderView::ResizeToContents);
    list_->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    list_->setToolTip(tr("The fits of this curve, to compare. Tick one to draw it; click it to change it.\n"
                         "χ²/ndf is near 1 for a good fit to points whose errors are right. Scatter is the points'\n"
                         "standard deviation about the curve."));
    auto* add = button(tr("Add"), tr("Another fit of this curve, starting with the settings of this one"));
    remove_ = button(tr("Remove"), tr("Remove the chosen fit (Delete)"));
    color_ = button(tr("Colour…"), tr("The colour of the chosen fit"));

    model_ = new QComboBox;
    model_->setToolTip(tr("A ready-made function, or a formula of your own"));
    save_ = button(tr("Save…"), tr("Keep this formula under a name, in the list of functions"));
    forget_ = button(tr("Forget"), tr("Take this saved formula off the list"));
    formula_ = new fv::ui::ExpressionEdit;
    formula_->setPlaceholderText(tr("e.g. a + b*x + c*exp(-x/tau)"));
    formula_->setToolTip(tr("The function, in x. Every other name in it is a parameter to fit.\n"
                            "It is written as in Image Math: ** for powers, sqrt(), exp(), log(), where()…\n"
                            "Enter fits."));
    formula_->setNames({{QStringLiteral("x"), tr("the position along the curve")}});
    robust_ = new QCheckBox(tr("Resist outliers"));
    robust_->setToolTip(tr("Points far from the curve count for less"));
    autoRefit_ = new QCheckBox(tr("Auto refit"));
    autoRefit_->setToolTip(tr("Fit again whenever the points or these settings change"));

    low_ = new QLineEdit;
    high_ = new QLineEdit;
    for (QLineEdit* e : {low_, high_}) {
        fv::ui::takeNumbersOnly(e);
        e->setPlaceholderText(tr("all"));
        e->setToolTip(tr("Only points with x in this range are fitted; empty: every point"));
    }
    pick_ = button(tr("Pick"), tr("Click either side of the points to fit, on the plot. Escape or a right click cancels.\n"
                                  "The range's edges can be dragged afterwards."));
    pick_->setCheckable(true);
    auto* all = button(tr("All"), tr("Fit every point"));
    includeAll_ = button(tr("Include All"), tr("Take the points left out in again.\n"
                                               "Ctrl+click a point on the plot to leave it out"));
    logX_ = new QCheckBox(tr("Log x"));
    logY_ = new QCheckBox(tr("Log y"));

    plot_ = new fv::ui::SeriesPlot;
    plot_->setPointTracking(true);
    plot_->setMinimumHeight(200);
    plot_->canvas()->installEventFilter(this);   // after the plot's navigator: Ctrl+click reaches it first
    overlay_ = new fv::ui::RangeOverlay(plot_);
    residuals_ = new fv::ui::ResidualPlot(plot_);

    table_ = new FitParameterTable;
    table_->valueToFix = [this](std::size_t row) {   // the result, else the guess
        const Fit* f = current();
        if (f && f->result && !f->stale && row < f->result->values.size()) return f->result->values[row];
        return row < guess_.size() ? guess_[row] : nan();
    };
    guessButton_ = button(tr("Guess"), tr("Fill the start values (except fixed ones) from the points"));
    use_ = button(tr("Use Results"), tr("Copy the fit's results into the start values, to refine the fit from them"));
    reset_ = button(tr("Reset"), tr("Clear the start values, bounds and fixed parameters"));
    results_ = new QPlainTextEdit;
    results_->setReadOnly(true);
    results_->setMaximumHeight(110);
    status_ = new QLabel;
    status_->setTextFormat(Qt::PlainText);
    status_->setWordWrap(true);
    run_ = new QPushButton(tr("Fit"));
    run_->setDefault(true);
    copy_ = new QPushButton(tr("Copy"));
    copy_->setToolTip(tr("Copy the results of all these fits as tab-separated text"));
    export_ = new QPushButton(tr("Export…"));
    export_->setToolTip(tr("Save the results of all these fits, or each point's model and residual for the chosen one"));
    auto* close = new QPushButton(tr("Close"));

    const auto row = [](std::initializer_list<QWidget*> widgets) {
        auto* r = new QHBoxLayout;
        for (QWidget* w : widgets) {
            if (w) r->addWidget(w);
            else r->addStretch(1);
        }
        return r;
    };
    auto* plots = new QSplitter(Qt::Vertical);   // drag the divider to resize the residuals
    plots->addWidget(plot_);
    plots->addWidget(residuals_);
    plots->setChildrenCollapsible(false);
    plots->setStretchFactor(0, 3);
    plots->setStretchFactor(1, 1);
    plots->setSizes({430, 150});
    auto* left = new QWidget;
    auto* leftLayout = new QVBoxLayout(left);
    leftLayout->setContentsMargins(0, 0, 0, 0);
    leftLayout->addWidget(plots, 1);
    leftLayout->addLayout(row({logX_, logY_, nullptr, includeAll_}));

    auto* side = new QWidget;
    auto* s = new QVBoxLayout(side);
    s->setContentsMargins(0, 0, 0, 0);
    auto* curve = new QHBoxLayout;   // not a form: in some styles its fields do not grow
    curve->addWidget(new QLabel(tr("Curve")));
    curve->addWidget(curves_, 1);
    s->addLayout(curve);
    s->addWidget(list_);
    s->addLayout(row({add, remove_, color_, nullptr, robust_, autoRefit_}));
    auto* function = new QHBoxLayout;
    function->addWidget(new QLabel(tr("Function")));
    function->addWidget(model_, 1);
    function->addWidget(save_);
    function->addWidget(forget_);
    s->addLayout(function);
    s->addWidget(formula_);
    s->addLayout(row({new QLabel(tr("Range")), low_, new QLabel(QStringLiteral("–")), high_, pick_, all}));
    s->addLayout(row({new QLabel(tr("Parameters")), nullptr, guessButton_, use_, reset_}));
    s->addWidget(table_, 1);
    s->addWidget(results_);
    s->addWidget(status_);
    s->addLayout(row({run_, nullptr, copy_, export_, close}));

    auto* halves = new QSplitter;
    halves->addWidget(left);
    halves->addWidget(side);
    halves->setChildrenCollapsible(false);
    halves->setStretchFactor(0, 3);
    halves->setStretchFactor(1, 2);
    halves->setSizes({620, 440});
    auto* layout = new QVBoxLayout(this);
    layout->addWidget(halves);

    starter_ = new fv::ui::LatestTask(this);

    connect(curves_, &QComboBox::activated, this, [this] { showCurve(curves_->currentData().toInt()); });
    connect(&panel_, &Panel::curveSelected, this, [this](int key) {
        if (const Entry* e = panel_.entry(key); isVisible() && e && e->shown() && key != curve_) showCurve(key);
    });
    connect(&panel_, &Panel::fitSelected, this, [this](int key, int fit) {
        if (const Entry* e = panel_.entry(key); isVisible() && e && e->shown()) showCurve(key, fit);
    });
    connect(&panel_, &Panel::curvesChanged, this, &FitDialog::sync);
    connect(&panel_, &Panel::fitsChanged, this, &FitDialog::sync);
    connect(list_, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* item) {
        // Later, as it rebuilds the list.
        if (item && !syncing_)
            QMetaObject::invokeMethod(this, [this, key = item->data(0, Qt::UserRole).toInt()] { chooseFit(key); }, Qt::QueuedConnection);
    });
    connect(list_, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem* item) {
        if (syncing_) return;
        const int curve = curve_, fit = item->data(0, Qt::UserRole).toInt();
        const bool on = item->checkState(0) == Qt::Checked;
        QMetaObject::invokeMethod(this, [this, curve, fit, on] { panel_.setFitVisible(curve, fit, on); }, Qt::QueuedConnection);
    });
    connect(add, &QToolButton::clicked, this, [this] { chooseFit(panel_.addFit(curve_, fit_)); });
    const auto remove = [this] { panel_.removeFit(curve_, fit_); };
    connect(remove_, &QToolButton::clicked, this, remove);
    connect(list_, &CurveList::deleteRequested, this, remove);
    connect(color_, &QToolButton::clicked, this, [this] {
        const Fit* f = current();
        if (!f) return;
        const int curve = curve_, fit = fit_;   // others may be chosen meanwhile
        if (const auto color = CurveList::askColor(this, f->color, tr("Fit Colour"))) panel_.setFitColor(curve, fit, *color);
    });
    connect(model_, &QComboBox::activated, this, &FitDialog::modelChosen);
    connect(formula_, &QPlainTextEdit::textChanged, this, &FitDialog::formulaEdited);
    connect(formula_, &fv::ui::ExpressionEdit::runRequested, run_, &QPushButton::click);
    connect(save_, &QToolButton::clicked, this, &FitDialog::saveFormula);
    connect(forget_, &QToolButton::clicked, this, &FitDialog::forgetFormula);
    connect(robust_, &QCheckBox::toggled, this, [this](bool on) {
        if (!syncing_) edit([on](FitSettings& settings) { settings.robust = on; });
    });
    connect(autoRefit_, &QCheckBox::toggled, this, [this](bool on) {
        if (!syncing_) panel_.setAutoRefit(on);
    });
    for (QLineEdit* e : {low_, high_}) connect(e, &QLineEdit::editingFinished, this, &FitDialog::readRange);
    connect(all, &QToolButton::clicked, this, [this] {
        low_->clear();
        high_->clear();
        readRange();
    });
    connect(pick_, &QToolButton::toggled, overlay_, &fv::ui::RangeOverlay::setPicking);
    connect(overlay_, &fv::ui::RangeOverlay::pickCancelled, pick_, [this] { pick_->setChecked(false); });
    connect(overlay_, &fv::ui::RangeOverlay::rangeChosen, this, [this](double low, double high) {
        pick_->setChecked(false);
        edit([low, high](FitSettings& settings) { settings.range = fv::ui::PlotRange{low, high}; });
    });
    connect(includeAll_, &QToolButton::clicked, this, [this] { panel_.includeAll(curve_); });
    for (QCheckBox* box : {logX_, logY_}) connect(box, &QCheckBox::toggled, this, &FitDialog::updatePlots);
    connect(plot_, &fv::ui::SeriesPlot::pointHovered, this, [this](int curve, qsizetype point) {
        hovered_ = curve == 0 ? point : -1;
    });
    connect(table_, &FitParameterTable::edited, this, [this] {
        edit([this](FitSettings& settings) {
            // Those of names the formula had before stay, for when they come back.
            auto& specs = settings.parameters[settings.parametersKey()];
            for (const fv::CurveParameter& p : fv::curveModel(settings.model).parameters) specs.erase(p.name);
            specs.merge(table_->specs());
        });
    });
    connect(guessButton_, &QToolButton::clicked, this, [this] {
        table_->setStarts(guess_, /*fixedToo=*/false);
        emit table_->edited();
    });
    connect(use_, &QToolButton::clicked, this, [this] {
        const Fit* f = current();
        if (!f || !f->result) return;
        table_->setStarts(f->result->values, /*fixedToo=*/true);
        emit table_->edited();
    });
    connect(reset_, &QToolButton::clicked, this, [this] {
        edit([](FitSettings& settings) { settings.parameters.erase(settings.parametersKey()); });
    });
    connect(run_, &QPushButton::clicked, this, [this] {
        if (formulaError_.isEmpty()) panel_.runFit(curve_, fit_);
    });
    connect(copy_, &QPushButton::clicked, this, [this] { QApplication::clipboard()->setText(text('\t')); });
    connect(export_, &QPushButton::clicked, this,
            [this] { panel_.openExport(this, {QStringLiteral("fits")}); });
    connect(close, &QPushButton::clicked, this, &QDialog::close);
}

const Entry* FitDialog::entry() const { return panel_.entry(curve_); }
const Fit* FitDialog::current() const { return panel_.fit(curve_, fit_); }

void FitDialog::showCurve(int key, int fit) {
    const Entry* e = panel_.entry(key);
    if (!e) return;
    const bool other = key != curve_;
    curve_ = key;
    if (e->fits.empty()) panel_.addFit(key);
    if (other || !current()) {
        fit_ = -1;
        formulaError_.clear();
        plot_->navigator()->reset();   // the view of another curve
    }
    if (fit != fit_ && panel_.fit(key, fit)) {
        fit_ = fit;
        formulaError_.clear();
    }
    sync();
}

void FitDialog::chooseFit(int key) {
    if (key == fit_ || key < 0) return;
    fit_ = key;
    formulaError_.clear();
    sync();
}

void FitDialog::change(FitSettings settings) {
    panel_.setFitSettings(curve_, fit_, std::move(settings));
    sync();   // also if nothing changed: what was typed may have been refused
}

void FitDialog::edit(const std::function<void(FitSettings&)>& changes) {
    const Fit* f = current();
    if (!f) return;
    FitSettings settings = f->settings;
    changes(settings);
    change(std::move(settings));
}

// --- what is shown -------------------------------------------------------------------

void FitDialog::sync() {
    if (syncing_) return;
    syncing_ = true;
    if (const Entry* e = entry(); !e || !e->shown()) {   // gone, or unticked: another one
        const auto& entries = panel_.entries();
        const auto next = std::find_if(entries.begin(), entries.end(), [](const Entry& o) { return o.shown(); });
        if (const int key = next == entries.end() ? -1 : next->key; key != curve_) {
            curve_ = key;
            fit_ = -1;
            formulaError_.clear();
        }
    }
    if (const Entry* e = entry(); !current()) {
        fit_ = e && !e->fits.empty() ? e->fits.back().key : -1;
        formulaError_.clear();
    }
    syncCurves();
    syncFits();
    syncFunction();
    {
        const Fit* f = current();
        robust_->setChecked(f && f->settings.robust);
        autoRefit_->setChecked(panel_.autoRefit());
        const auto range = f ? f->settings.range : std::nullopt;
        if (!low_->hasFocus() || !low_->isModified()) low_->setText(range ? fv::ui::fitNumberText(range->first) : QString());
        if (!high_->hasFocus() || !high_->isModified()) high_->setText(range ? fv::ui::fitNumberText(range->second) : QString());
    }
    syncing_ = false;
    updateStart();
    showResults();
    updatePlots();
}

void FitDialog::syncCurves() {
    const QSignalBlocker blocker(curves_);
    curves_->clear();
    for (const Entry& e : panel_.entries())
        if (e.shown()) curves_->addItem(CurveList::swatch(e.curve.color), e.title(), e.key);
    curves_->setCurrentIndex(curves_->findData(curve_));
}

void FitDialog::syncFits() {
    const QSignalBlocker blocker(list_);
    const Entry* e = entry();
    list_->clear();
    if (!e) return;
    for (const Fit& f : e->fits) {
        auto* item = new QTreeWidgetItem(list_);
        item->setData(0, Qt::UserRole, f.key);
        item->setText(0, modelName(f.settings.model));
        item->setToolTip(0, item->text(0));
        item->setIcon(0, CurveList::swatch(f.color));
        item->setCheckState(0, f.visible ? Qt::Checked : Qt::Unchecked);
        if (f.result) {
            item->setText(1, chiSquareText(*f.result));
            item->setText(2, QString::number(f.result->points));
            item->setText(3, std::isfinite(f.result->scatter) ? QString::number(f.result->scatter, 'g', 4) : QStringLiteral("—"));
        } else {
            item->setText(1, f.error.isEmpty() ? tr("not fitted") : tr("failed"));
        }
        if (f.key == fit_) list_->setCurrentItem(item);
    }
}

void FitDialog::syncFunction() {
    const Fit* f = current();
    const std::string model = f ? f->settings.model : std::string();
    const bool ready = f && !f->settings.parametersKey().empty();
    {
        const QSignalBlocker blocker(model_);
        model_->clear();
        const auto item = [this](const QString& name, const QString& value, Kind kind, const QString& tip) {
            model_->addItem(name, value);
            model_->setItemData(model_->count() - 1, kind, kKindRole);
            model_->setItemData(model_->count() - 1, tip, Qt::ToolTipRole);
        };
        int chosen = -1;
        for (const fv::CurveModel& m : fv::curveModels()) {
            if (m.id == model) chosen = model_->count();
            item(str(m.name), str(m.id), ReadyMade, str(m.description) + QStringLiteral(": ") + str(m.formula));
        }
        model_->insertSeparator(model_->count());
        for (const auto& [name, formula] : saved_) {
            if (chosen < 0 && formula.toStdString() == model) chosen = model_->count();
            item(name, formula, Saved, formula);
        }
        if (chosen < 0) chosen = model_->count();
        item(tr("Formula"), {}, Typed, tr("A formula of your own, typed below"));
        model_->setCurrentIndex(f ? chosen : -1);
    }
    const bool isSaved = model_->currentData(kKindRole).toInt() == Saved;
    if (!f) {
        const QSignalBlocker blocker(formula_);
        formula_->setExpression({});
    } else if (formulaError_.isEmpty()) {   // else it is still being typed
        const QString formula = ready ? str(fv::curveModel(model).formula) : str(model);
        if (formula_->expression() != formula) {
            const QSignalBlocker blocker(formula_);
            formula_->setExpression(formula);
        }
    }
    std::vector<FitParameterTable::Parameter> parameters;
    if (f)
        for (const fv::CurveParameter& p : fv::curveModel(model).parameters)
            parameters.push_back({p.name, p.label, p.description, p.lower, p.upper});
    table_->setParameters(std::move(parameters));
    table_->setSpecs(f ? f->settings.specs() : FitParameterTable::Specs{});
    for (QWidget* w : std::initializer_list<QWidget*>{remove_, color_, model_, formula_, robust_, low_, high_, pick_, table_, reset_})
        w->setEnabled(f != nullptr);
    save_->setEnabled(f && formulaError_.isEmpty() && !ready && !isSaved);
    forget_->setEnabled(f && isSaved);
}

void FitDialog::showResults() {
    const Fit* f = current();
    const Entry* e = entry();
    // The result may be of another function than the one now chosen.
    const bool same = f && f->result &&
                      (f->result->model.id.empty() ? f->result->model.formula : f->result->model.id) == f->settings.model;
    if (same) table_->setResults(f->result->values, f->result->errors, f->result->fixed);
    else table_->setResults({}, {}, {});
    use_->setEnabled(same);
    guessButton_->setEnabled(!guess_.empty());
    const bool any = e && std::any_of(e->fits.begin(), e->fits.end(), [](const Fit& o) { return o.result.has_value(); });
    copy_->setEnabled(any);
    export_->setEnabled(any);
    run_->setEnabled(f && formulaError_.isEmpty());
    includeAll_->setEnabled(e && !e->follows() && !e->curve.series.excluded.empty());

    QStringList lines;
    if (f && f->result) {
        const fv::CurveFitResult& r = *f->result;
        lines << tr("%1, from %2 to %3; points: %4")
                     .arg(modelName(r.model.id.empty() ? r.model.formula : r.model.id), QString::number(r.low, 'g', 6),
                          QString::number(r.high, 'g', 6), QString::number(r.points));
        if (r.errorsKnown)
            lines << tr("χ²/ndf = %1 / %2 = %3").arg(QString::number(r.chiSquare, 'g', 6)).arg(r.ndf).arg(chiSquareText(r));
        else lines << tr("The points have no errors: those of the parameters come from the scatter");
        if (std::isfinite(r.scatter)) lines << tr("Scatter about the curve: %1").arg(QString::number(r.scatter, 'g', 5));
        for (const auto& d : r.derived) lines << QStringLiteral("%1 = %2").arg(str(d.name), fv::ui::fitValueText(d.value, d.error));
        if (!r.converged) lines << tr("Did not converge: %1").arg(str(r.message));
        else if (!r.message.empty()) lines << tr("Note: %1").arg(str(r.message));
    }
    if (const QString text = lines.join('\n'); results_->toPlainText() != text) results_->setPlainText(text);

    QString status;
    if (!e) status = tr("Nothing to fit: tick a curve in the Plot panel.");
    else if (!f) status = tr("Add a fit of this curve.");
    else if (!formulaError_.isEmpty()) status = formulaError_;
    else if (f->wanted && panel_.fitting()) status = tr("Fitting…");
    else if (!f->error.isEmpty() && !f->stale) status = tr("Not fitted: %1").arg(f->error);
    else if (!startError_.isEmpty()) status = startError_;
    else if (!f->result) status = tr("The dashed line is where the fit starts. Fit when it is near enough.");
    else if (f->stale) status = tr("The points or the settings have changed since the fit: Fit again, or tick Auto refit.");
    else if (!f->result->converged || !f->result->message.empty())
        status = tr("If the curve is far from the points, type start values that bring the dashed line near them, and Fit again.");
    status_->setText(status);
}

void FitDialog::updateStart() {
    const Entry* e = entry();
    const Fit* f = current();
    if (!e || !f || e->curve.series.size() == 0) {
        starter_->cancel();
        startLine_ = {};
        guess_.clear();
        startError_.clear();
        return;
    }
    fv::Series series = e->curve.series;   // its numbers are shared, not copied
    series.details.clear();
    struct Out {
        fv::Series line;
        std::vector<double> guess;
        QString error;
    };
    const int curve = curve_, fit = fit_;
    starter_->run([this, series = std::move(series), settings = f->settings, curve, fit]() -> std::function<void()> {
        auto out = std::make_shared<Out>();
        try {
            const fv::CurveModel model = fv::curveModel(settings.model);
            fv::CurveFitOptions options;
            options.maxIterations = 0;
            if (settings.range) std::tie(options.low, options.high) = *settings.range;
            options.robust = settings.robust;
            const auto given = settings.specs();
            for (const auto& [name, spec] : given) {
                fv::FitParameterSpec only = spec;
                if (!spec.fixed) only.value.reset();
                options.parameters[name] = only;
            }
            try {
                out->guess = fv::fitCurve(series, model, options).values;
            } catch (const std::exception&) {   // perhaps not with those given
            }
            options.parameters = given;
            const fv::CurveFitResult start = fv::fitCurve(series, model, options);
            out->line = modelLine(model, start.values, start.low, start.high);
        } catch (const std::exception& error) {
            out->error = QString::fromStdString(error.what());
        }
        return [this, out, curve, fit] {
            if (curve != curve_ || fit != fit_) return;
            startLine_ = std::move(out->line);
            guess_ = std::move(out->guess);
            startError_ = out->error;
            showResults();
            updatePlots();
        };
    });
}

void FitDialog::updatePlots() {
    const Entry* e = entry();
    const Fit* f = current();
    std::vector<PlotCurve> curves, residuals;
    bool errors = false;
    if (e) {
        curves.push_back(e->curve);
        curves.back().visible = true;
        const auto line = [&](const fv::Series& series, const QColor& color, bool start) {
            PlotCurve c{series, color, CurveStyle::Line};
            c.width = start ? 1.0 : 1.5;
            c.pen = start ? Qt::DashLine : Qt::SolidLine;
            c.smooth = true;
            c.scalesAxes = false;
            c.alone = true;
            curves.push_back(std::move(c));
        };
        if (f && startLine_.size() > 0) line(startLine_, kStartColour, true);
        const auto add = [&](const Fit& fit) {
            if (!fit.visible || !fit.result) return;
            line(fit.line, fit.color, false);
            const fv::Series& s = e->curve.series;
            std::vector<double> x;
            for (const std::size_t i : fit.residuals.point) x.push_back(i < s.size() ? s.at(i) : nan());   // new points, not yet fitted
            PlotCurve r;
            r.series.position = fv::Series::Points{std::move(x)};
            r.series.values = fit.residuals.residual;
            r.color = fit.color;
            r.style = CurveStyle::Points;
            r.scalesAxes = &fit == f;
            errors = errors || fit.result->errorsKnown;
            residuals.push_back(std::move(r));
        };
        for (const Fit& other : e->fits)   // the chosen one over the others
            if (other.key != fit_) add(other);
        if (f) add(*f);
        if (residuals.size() == 1 && residuals.front().series.size() < 200) residuals.front().style = CurveStyle::Sticks;
    }
    plot_->setLogarithmic(logX_->isChecked(), logY_->isChecked());
    overlay_->setRange(f ? f->settings.range : std::nullopt);
    plot_->setCurves(std::move(curves));
    residuals_->setToolTip(errors ? tr("Each point less the curve, in units of its error: a good fit scatters about 0,\n"
                                       "mostly within the dotted lines at ±2. The wheel or a right-drag zooms,\n"
                                       "a left-drag scrolls, a double-click resets.")
                                  : tr("Each point less the curve. The wheel or a right-drag zooms, a left-drag scrolls,\n"
                                       "a double-click resets."));
    residuals_->setAxisTitle(QwtAxis::YLeft, errors ? tr("residual / σ") : tr("residual"));
    residuals_->setResiduals(std::move(residuals), errors ? 3.0 : 0.0, errors);
}

// --- what is changed -----------------------------------------------------------------

void FitDialog::modelChosen() {
    const Fit* f = current();
    if (!f) return;
    FitSettings settings = f->settings;
    formulaError_.clear();
    formula_->clearError();
    if (model_->currentData(kKindRole).toInt() == Typed) {
        settings.model = fv::curveModel(settings.model).formula;   // to change from there
        change(std::move(settings));
        formula_->setFocus();
        return;
    }
    settings.model = model_->currentData().toString().toStdString();
    change(std::move(settings));
}

void FitDialog::formulaEdited() {
    const Fit* f = current();
    if (!f || syncing_) return;
    const QString typed = formula_->expression();
    const std::string text = typed.toStdString();
    formula_->clearError();
    formulaError_.clear();
    try {
        const fv::CurveModel model = fv::curveModel(text);
        // A word that is a ready-made model's id is not meant as one here.
        if (!model.id.empty() || model.parameters.empty())
            formulaError_ = tr("The formula has nothing to fit: every name in it but x is a parameter, as in a + b*x");
    } catch (const fv::math::MathError& error) {
        formulaError_ = typed.trimmed().isEmpty() ? tr("Type a formula, such as a + b*x") : QString::fromUtf8(error.what());
        formula_->setError(fv::ui::ExpressionEdit::charIndex(typed, error.begin()),
                           fv::ui::ExpressionEdit::charIndex(typed, error.end()), formulaError_);
    } catch (const std::exception& error) {
        formulaError_ = QString::fromUtf8(error.what());
    }
    if (!formulaError_.isEmpty()) {   // the last good one stays until this one is
        run_->setEnabled(false);
        save_->setEnabled(false);
        showResults();
        return;
    }
    FitSettings settings = f->settings;
    settings.model = text;
    change(std::move(settings));
}

void FitDialog::readRange() {
    const Fit* f = current();
    const Entry* e = entry();
    if (!f || !e || syncing_) return;
    const auto low = fv::ui::parseFitNumber(low_->text()), high = fv::ui::parseFitNumber(high_->text());
    low_->setModified(false);
    high_->setModified(false);
    FitSettings settings = f->settings;
    settings.range.reset();
    if (low || high) {   // one alone: from there to the end
        const auto across = extent(e->curve.series);
        if (!across) return;
        const double a = low.value_or(across->first), b = high.value_or(across->second);
        if (a != b) settings.range = fv::ui::PlotRange{std::min(a, b), std::max(a, b)};
    }
    change(std::move(settings));
}

void FitDialog::saveFormula() {
    const Fit* f = current();
    if (!f) return;
    const QString formula = str(f->settings.model);
    const QString name = QInputDialog::getText(this, tr("Save Formula"), tr("Name for %1:").arg(formula.simplified())).trimmed();
    if (name.isEmpty()) return;
    saved_[name] = formula;   // one of that name is replaced
    storeFormulas();
    sync();
}

void FitDialog::forgetFormula() {
    if (model_->currentData(kKindRole).toInt() != Saved) return;
    saved_.erase(model_->currentText());
    storeFormulas();
    sync();   // the formula itself stays, as one typed in
}

void FitDialog::storeFormulas() {
    QVariantMap all;
    for (const auto& [key, value] : saved_) all[key] = value;
    store_.setValue(kFormulasKey, all);
}

bool FitDialog::eventFilter(QObject* watched, QEvent* event) {
    if (watched == plot_->canvas() && event->type() == QEvent::MouseButtonPress) {
        auto* e = static_cast<QMouseEvent*>(event);
        if (e->button() == Qt::LeftButton && e->modifiers() == Qt::ControlModifier) {
            const Entry* c = entry();
            if (!c || hovered_ < 0) return true;
            if (c->follows()) {
                status_->setText(tr("This curve follows its panel, so points cannot be left out. Use Keep Copy in the Plot panel, and fit that."));
                return true;
            }
            const auto point = static_cast<std::size_t>(hovered_);
            const std::vector<bool>& out = c->curve.series.excluded;
            panel_.setExcluded(curve_, point, out.empty() || !out[point]);
            return true;
        }
    }
    return QDialog::eventFilter(watched, event);
}

// --- results as text -----------------------------------------------------------------

QString FitDialog::text(QChar separator) const {
    const Entry* e = entry();
    QString out;
    if (!e) return out;
    QTextStream s(&out);
    const auto write = [&](QStringList fields) {
        for (QString& f : fields) f = field(f, separator);
        s << fields.join(separator) << '\n';
    };
    write({"fit", "parameter", "value", "error", "fixed", "start"});
    int number = 0;
    for (const Fit& f : e->fits) {
        ++number;
        if (!f.result) continue;
        const fv::CurveFitResult& r = *f.result;
        const QString n = QString::number(number);
        const auto fact = [&](const char* name, const QString& value) { write({n, QString::fromLatin1(name), value, {}, {}, {}}); };
        fact("function", str(r.model.formula).simplified());
        for (std::size_t i = 0; i < r.values.size(); ++i)
            write({n, str(r.model.parameters[i].name), full(r.values[i]), full(r.errors[i]),
                   r.fixed[i] ? QStringLiteral("yes") : QStringLiteral("no"), full(r.start[i])});
        for (const auto& d : r.derived) write({n, str(d.name), full(d.value), full(d.error), {}, {}});
        if (r.errorsKnown) fact("chi2", full(r.chiSquare));
        fact("ndf", QString::number(r.ndf));
        fact("scatter", full(r.scatter));
        fact("low", full(r.low));
        fact("high", full(r.high));
        fact("converged", r.converged ? QStringLiteral("yes") : QStringLiteral("no"));
    }
    return out;
}

std::vector<fv::ui::PluginHost::ExportItem> FitDialog::exports() {
    const Entry* e = entry();
    if (!e || std::none_of(e->fits.begin(), e->fits.end(), [](const Fit& f) { return f.result.has_value(); })) return {};
    fv::Metadata of;
    of.append({"CURVE", e->title().toStdString(), "", true});
    std::vector<fv::ui::PluginHost::ExportItem> out;
    out.push_back({QStringLiteral("fits"), tr("Fit results"), [this] { return resultsTable(); }, of, {}, false, QStringLiteral("fit")});
    if (const Fit* f = current(); f && f->result && !f->stale) {
        of.append({"FUNCTION", str(f->result->model.formula).simplified().toStdString(), "", true});
        out.push_back({QStringLiteral("points"), tr("Fitted points"), [this] { return pointsTable(); }, of, {}, true,
                       QStringLiteral("fit-points")});
    }
    return out;
}

std::shared_ptr<fv::MemoryTable> FitDialog::resultsTable() const {
    const Entry* e = entry();
    if (!e) return nullptr;
    std::vector<std::int64_t> number;
    std::vector<std::string> function, parameter, fixed;
    std::vector<std::optional<double>> value, error, start;
    std::int64_t n = 0;
    for (const Fit& f : e->fits) {
        ++n;
        if (!f.result) continue;
        const fv::CurveFitResult& r = *f.result;
        const auto add = [&](const std::string& name, double v, std::optional<double> err = {}, const char* held = "",
                             std::optional<double> from = {}) {
            number.push_back(n);
            function.push_back(str(r.model.formula).simplified().toStdString());
            parameter.push_back(name);
            value.emplace_back(v);
            error.push_back(err);
            fixed.emplace_back(held);
            start.push_back(from);
        };
        for (std::size_t i = 0; i < r.values.size(); ++i)
            add(r.model.parameters[i].name, r.values[i], r.errors[i], r.fixed[i] ? "yes" : "no", r.start[i]);
        for (const auto& d : r.derived) add(d.name, d.value, d.error);
        if (r.errorsKnown) add("chi2", r.chiSquare);
        add("ndf", static_cast<double>(r.ndf));
        add("scatter", r.scatter);
        add("low", r.low);
        add("high", r.high);
        add("converged", r.converged ? 1.0 : 0.0);
    }
    auto out = std::make_shared<fv::MemoryTable>("fits");
    out->addColumn("fit", std::move(number));
    out->addColumn("function", std::move(function));
    out->addColumn("parameter", std::move(parameter));
    out->addNumbers("value", value);
    out->addNumbers("error", error);
    out->addColumn("fixed", std::move(fixed));
    out->addNumbers("start", start);
    return out;
}

std::shared_ptr<fv::MemoryTable> FitDialog::pointsTable() const {
    const Entry* e = entry();
    const Fit* f = current();
    if (!e || !f || !f->result || f->stale) return nullptr;
    const fv::Series& series = e->curve.series;
    std::vector<std::int64_t> point;
    std::vector<double> x, y, xError, yError;
    for (const std::size_t i : f->residuals.point) {
        point.push_back(static_cast<std::int64_t>(i) + 1);
        x.push_back(series.at(i));
        y.push_back(series.values[i]);
        if (!series.xError.empty()) xError.push_back(series.xError[i]);
        if (!series.error.empty()) yError.push_back(series.error[i]);
    }
    auto out = std::make_shared<fv::MemoryTable>("points");
    out->addColumn("point", std::move(point));
    out->addColumn("x", std::move(x), series.x.unit);
    out->addColumn("y", std::move(y), series.y.unit);
    if (!series.xError.empty()) out->addColumn("x error", std::move(xError), series.x.unit);
    if (!series.error.empty()) out->addColumn("y error", std::move(yError), series.y.unit);
    out->addColumn("model", f->residuals.model, series.y.unit);
    if (f->result->errorsKnown) out->addColumn("residual / error", f->residuals.residual);
    else out->addColumn("residual", f->residuals.residual, series.y.unit);
    return out;
}

} // namespace fv::plugins::plot
