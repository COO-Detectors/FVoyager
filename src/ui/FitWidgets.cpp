#include "fv/ui/FitWidgets.h"

#include "fv/ui/PlotNavigator.h"

#include <QDoubleValidator>
#include <QHeaderView>
#include <QLineEdit>
#include <QLocale>
#include <QMouseEvent>
#include <QSignalBlocker>
#include <QWheelEvent>
#include <qwt_plot_marker.h>
#include <qwt_scale_div.h>
#include <qwt_scale_draw.h>
#include <qwt_scale_widget.h>

#include <algorithm>
#include <cmath>
#include <limits>

namespace fv::ui {

namespace {

QTableWidgetItem* readOnly(const QString& text) {
    auto* item = new QTableWidgetItem(text);
    item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
    return item;
}

QString boundText(const std::optional<double>& bound) { return bound ? fitNumberText(*bound) : QString(); }

/// Gives two plots' left axes the same width, so their canvases line up.
void alignLeftAxes(QwtPlot* a, QwtPlot* b) {
    double extent = 0.0;
    for (QwtPlot* p : {a, b}) {
        p->updateAxes();
        QwtScaleWidget* w = p->axisWidget(QwtAxis::YLeft);
        w->scaleDraw()->setMinimumExtent(0.0);
        extent = std::max(extent, w->scaleDraw()->extent(w->font()));
    }
    for (QwtPlot* p : {a, b}) p->axisWidget(QwtAxis::YLeft)->scaleDraw()->setMinimumExtent(extent);
}

} // namespace

void takeNumbersOnly(QLineEdit* edit, double least) {
    auto* validator = new QDoubleValidator(edit);
    validator->setLocale(QLocale::c());
    validator->setBottom(least);
    edit->setValidator(validator);
}

QString fitValueText(double value, double error) {
    if (!std::isfinite(value)) return QStringLiteral("—");
    if (!(std::isfinite(error) && error > 0.0)) return QString::number(value, 'g', 6);
    const int decimals = 1 - static_cast<int>(std::floor(std::log10(error)));   // two significant figures
    const double magnitude = std::abs(value);
    if (decimals > 9 || (magnitude != 0.0 && (magnitude < 1e-3 || magnitude >= 1e8)))
        return QString::number(value, 'g', 6) + QStringLiteral(" ± ") + QString::number(error, 'g', 2);
    if (decimals >= 0)
        return QString::number(value, 'f', decimals) + QStringLiteral(" ± ") + QString::number(error, 'f', decimals);
    const double scale = std::pow(10.0, -decimals);   // e.g. 41230 ± 310 -> 41200 ± 300
    return QString::number(std::round(value / scale) * scale, 'f', 0) + QStringLiteral(" ± ") +
           QString::number(std::round(error / scale) * scale, 'f', 0);
}

std::optional<double> parseFitNumber(const QString& text) {
    bool ok = false;
    const double v = QLocale::c().toDouble(text.trimmed(), &ok);
    if (!ok || !std::isfinite(v)) return std::nullopt;
    return v;
}

QString fitNumberText(double value) { return std::isfinite(value) ? QString::number(value, 'g', 8) : QString(); }

// --- FitParameterTable ---------------------------------------------------------------

FitParameterTable::FitParameterTable(QWidget* parent) : QTableWidget(0, Columns, parent) {
    setHorizontalHeaderLabels(
        {tr("Parameter"), tr("Start"), tr("Fixed"), tr("Lower"), tr("Upper"), tr("Result"), tr("Error")});
    horizontalHeaderItem(Start)->setToolTip(tr("Where the fit starts; empty: guessed from the data"));
    horizontalHeaderItem(Fixed)->setToolTip(tr("Hold the parameter at its start value"));
    horizontalHeaderItem(Lower)->setToolTip(tr("Bounds; empty: the model's own (e.g. σ > 0)"));
    horizontalHeaderItem(Upper)->setToolTip(horizontalHeaderItem(Lower)->toolTip());
    verticalHeader()->setVisible(false);
    horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    horizontalHeader()->setSectionResizeMode(Fixed, QHeaderView::ResizeToContents);
    setSizeAdjustPolicy(QAbstractScrollArea::AdjustToContents);
    connect(this, &QTableWidget::itemChanged, this, &FitParameterTable::changed);
}

void FitParameterTable::setParameters(std::vector<Parameter> parameters) {
    if (parameters == parameters_) return;
    parameters_ = std::move(parameters);
    const QSignalBlocker blocker(this);
    setRowCount(static_cast<int>(parameters_.size()));
    for (int row = 0; row < rowCount(); ++row) {
        const Parameter& p = parameters_[static_cast<std::size_t>(row)];
        auto* name = readOnly(QString::fromStdString(p.label));
        QString tip = QString::fromStdString(p.name);
        if (!p.description.empty()) tip += QStringLiteral(": ") + QString::fromStdString(p.description);
        if (p.lower || p.upper)
            tip += tr("\nModel bounds: %1 to %2")
                       .arg(p.lower ? fitNumberText(*p.lower) : QStringLiteral("−∞"),
                            p.upper ? fitNumberText(*p.upper) : QStringLiteral("∞"));
        name->setToolTip(tip);
        setItem(row, Name, name);
        setItem(row, Start, new QTableWidgetItem);
        auto* fixed = new QTableWidgetItem;
        fixed->setFlags(Qt::ItemIsEnabled | Qt::ItemIsUserCheckable);
        fixed->setCheckState(Qt::Unchecked);
        setItem(row, Fixed, fixed);
        for (const auto& [column, bound] : {std::pair{Lower, p.lower}, std::pair{Upper, p.upper}}) {
            auto* item = new QTableWidgetItem;
            item->setToolTip(bound ? tr("empty: %1 (the model's bound)").arg(fitNumberText(*bound)) : tr("empty: none"));
            setItem(row, column, item);
        }
        setItem(row, Value, readOnly({}));
        setItem(row, Error, readOnly({}));
    }
}

void FitParameterTable::setSpecs(const Specs& specs) {
    const QSignalBlocker blocker(this);
    for (int row = 0; row < rowCount(); ++row) {
        const auto it = specs.find(parameters_[static_cast<std::size_t>(row)].name);
        const fv::FitParameterSpec spec = it == specs.end() ? fv::FitParameterSpec{} : it->second;
        item(row, Start)->setText(boundText(spec.value));
        item(row, Fixed)->setCheckState(spec.fixed ? Qt::Checked : Qt::Unchecked);
        item(row, Lower)->setText(boundText(spec.lower));
        item(row, Upper)->setText(boundText(spec.upper));
    }
}

FitParameterTable::Specs FitParameterTable::specs() const {
    Specs specs;
    for (int row = 0; row < rowCount(); ++row) {
        fv::FitParameterSpec spec;
        spec.value = parseFitNumber(item(row, Start)->text());
        spec.fixed = item(row, Fixed)->checkState() == Qt::Checked && spec.value;
        spec.lower = parseFitNumber(item(row, Lower)->text());
        spec.upper = parseFitNumber(item(row, Upper)->text());
        if (!(spec == fv::FitParameterSpec{})) specs[parameters_[static_cast<std::size_t>(row)].name] = spec;
    }
    return specs;
}

void FitParameterTable::setStarts(const std::vector<double>& values, bool fixedToo) {
    const QSignalBlocker blocker(this);
    for (int row = 0; row < rowCount() && static_cast<std::size_t>(row) < values.size(); ++row)
        if (fixedToo || item(row, Fixed)->checkState() != Qt::Checked)
            item(row, Start)->setText(fitNumberText(values[static_cast<std::size_t>(row)]));
}

void FitParameterTable::setResults(const std::vector<double>& values, const std::vector<double>& errors,
                                   const std::vector<bool>& fixed) {
    const QSignalBlocker blocker(this);
    for (int row = 0; row < rowCount(); ++row) {
        const auto i = static_cast<std::size_t>(row);
        const bool has = i < values.size();
        item(row, Value)->setText(has ? QString::number(values[i], 'g', 7) : QString());
        QString error;
        if (has) error = fixed[i] ? tr("fixed") : std::isfinite(errors[i]) ? QString::number(errors[i], 'g', 3) : tr("unknown");
        item(row, Error)->setText(error);
    }
}

void FitParameterTable::changed(QTableWidgetItem* item) {
    const int row = item->row();
    if (item->column() == Fixed && item->checkState() == Qt::Checked && !parseFitNumber(this->item(row, Start)->text())) {
        const double v = valueToFix ? valueToFix(static_cast<std::size_t>(row)) : std::numeric_limits<double>::quiet_NaN();
        const QSignalBlocker blocker(this);
        if (std::isfinite(v)) this->item(row, Start)->setText(fitNumberText(v));
        else item->setCheckState(Qt::Unchecked);
    }
    emit edited();
}

// --- ResidualPlot --------------------------------------------------------------------

ResidualPlot::ResidualPlot(SeriesPlot* above, QWidget* parent)
    : SeriesPlot(parent, /*navigation=*/false), above_(above), canvas_(canvas()) {
    setTitlesFromCurves(false);
    detachItems(QwtPlotItem::Rtti_PlotGrid);   // its own lines are below
    enableAxis(QwtAxis::XBottom, false);       // the same x as the plot above
    setAxisTitle(QwtAxis::YLeft, tr("residual"));
    setMinimumHeight(70);
    canvas_->installEventFilter(this);
    canvas_->setContextMenuPolicy(Qt::PreventContextMenu);
    for (double y : {0.0, -2.0, 2.0}) {
        auto* line = new QwtPlotMarker;
        line->setLineStyle(QwtPlotMarker::HLine);
        line->setLinePen(QColor(120, 120, 120), 1.0, y == 0.0 ? Qt::SolidLine : Qt::DotLine);
        line->setYValue(y);
        line->attach(this);
        if (y != 0.0) lines_.push_back(line);
    }
    connect(above_->navigator(), &PlotNavigator::rangeChanged, this, &ResidualPlot::follow);
}

void ResidualPlot::setResiduals(std::vector<PlotCurve> curves, double least, bool lines) {
    // A poor fit shown beside the chosen one must not flatten its residuals.
    const bool chosen = std::any_of(curves.begin(), curves.end(), [](const PlotCurve& c) { return c.scalesAxes; });
    double largest = 0.0;
    for (const PlotCurve& c : curves)
        for (std::size_t i = 0; i < c.series.size(); ++i)
            if ((c.scalesAxes || !chosen) && std::isfinite(c.series.values[i])) largest = std::max(largest, std::abs(c.series.values[i]));
    limit_ = std::max(least, 1.1 * largest);
    if (!(limit_ > 0.0)) limit_ = 1.0;
    for (QwtPlotItem* line : lines_) line->setVisible(lines);
    if (!zoomed_) setAutomatic();
    setLogarithmic(above_->logX(), false);
    setCurves(std::move(curves));
    follow();
}

void ResidualPlot::follow() {
    const QwtScaleDiv& x = above_->axisScaleDiv(QwtAxis::XBottom);
    setAxisScale(QwtAxis::XBottom, x.lowerBound(), x.upperBound());
    alignLeftAxes(above_, this);
    above_->replot();
    above_->updateLayout();   // canvasMap() needs where its axis is now
    updateLayout();
    replot();
}

QwtScaleMap ResidualPlot::canvasMap(QwtAxisId axis) const {
    return above_ && axis == QwtAxis::XBottom ? above_->canvasMap(axis) : SeriesPlot::canvasMap(axis);
}

void ResidualPlot::setAutomatic() {
    zoomed_ = false;
    setAxisScale(QwtAxis::YLeft, -limit_, limit_);
}

void ResidualPlot::setRange(double low, double high) {
    if (!(high > low) || !std::isfinite(low) || !std::isfinite(high)) return;
    zoomed_ = true;
    setAxisScale(QwtAxis::YLeft, low, high);
    replot();
}

bool ResidualPlot::eventFilter(QObject* watched, QEvent* event) {
    if (watched != canvas_) return SeriesPlot::eventFilter(watched, event);
    switch (event->type()) {
    case QEvent::MouseButtonPress: {
        auto* e = static_cast<QMouseEvent*>(event);
        if (e->button() != Qt::LeftButton && e->button() != Qt::RightButton) return false;
        button_ = e->button();
        press_ = e->position().y();
        const QwtScaleDiv& y = axisScaleDiv(QwtAxis::YLeft);
        low_ = y.lowerBound();
        high_ = y.upperBound();
        map_ = canvasMap(QwtAxis::YLeft);
        return true;
    }
    case QEvent::MouseMove: {
        if (button_ == Qt::NoButton) return false;
        const double now = static_cast<QMouseEvent*>(event)->position().y();
        if (button_ == Qt::LeftButton) {   // scroll: the value pressed follows the pointer
            const double shift = map_.invTransform(press_) - map_.invTransform(now);
            setRange(low_ + shift, high_ + shift);
        } else {   // zoom about the value pressed: up zooms in
            const double factor = std::exp((press_ - now) / 100.0);
            const double anchor = map_.invTransform(press_);
            setRange(anchor - (anchor - low_) / factor, anchor + (high_ - anchor) / factor);
        }
        return true;
    }
    case QEvent::MouseButtonRelease:
        if (button_ == Qt::NoButton) return false;
        button_ = Qt::NoButton;
        return true;
    case QEvent::MouseButtonDblClick:
        button_ = Qt::NoButton;
        setAutomatic();
        replot();
        return true;
    case QEvent::Wheel: {
        auto* e = static_cast<QWheelEvent*>(event);
        const double steps = e->angleDelta().y() / 120.0;
        if (steps == 0.0) return true;
        const QwtScaleMap map = canvasMap(QwtAxis::YLeft);
        const QwtScaleDiv& y = axisScaleDiv(QwtAxis::YLeft);
        const double anchor = map.invTransform(e->position().y());
        const double factor = std::pow(1.25, steps);
        setRange(anchor - (anchor - y.lowerBound()) / factor, anchor + (y.upperBound() - anchor) / factor);
        return true;
    }
    default:
        return SeriesPlot::eventFilter(watched, event);
    }
}

} // namespace fv::ui
