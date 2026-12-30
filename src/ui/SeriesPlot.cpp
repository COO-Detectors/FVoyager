#include "fv/ui/SeriesPlot.h"

#include "fv/core/io/TableWriter.h"
#include "fv/ui/PlotNavigator.h"

#include <QAction>
#include <QEvent>
#include <QLocale>
#include <QMouseEvent>
#include <QPainter>
#include <QPen>
#include <QPolygonF>
#include <QRegularExpression>
#include <QSettings>
#include <QStringList>
#include <qwt_clipper.h>
#include <qwt_graphic.h>
#include <qwt_legend.h>
#include <qwt_plot_canvas.h>
#include <qwt_plot_grid.h>
#include <qwt_plot_item.h>
#include <qwt_scale_engine.h>
#include <qwt_scale_map.h>
#include <qwt_text.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <set>
#include <type_traits>
#include <variant>

namespace fv::ui {

namespace {

constexpr std::size_t kMaxErrorBars = 20'000;   // of one curve; more would only fill the plot
constexpr double kHoverPixels = 15.0;
constexpr double kSelectedWidth = 2.0;
const QColor kGrey(105, 105, 105);   // of the curves not selected: apart from the grid, well below the colours
const char* const kGreyKey = "plots/greyOthers";

QList<SeriesPlot*>& plots() {
    static QList<SeriesPlot*> list;
    return list;
}

bool& greyOthersNow() {
    static bool on = QSettings().value(kGreyKey, false).toBool();
    return on;
}

CurveStyle effectiveStyle(const PlotCurve& c) {
    if (c.style != CurveStyle::Auto) return c.style;
    if (std::holds_alternative<Series::Points>(c.series.position)) return CurveStyle::Points;
    if (std::holds_alternative<Series::Bins>(c.series.position)) return CurveStyle::Steps;
    return CurveStyle::Line;
}

bool isExcluded(const Series& s, std::size_t i) { return !s.excluded.empty() && s.excluded[i]; }

/// An error's size; 0 when there is none to draw.
double errorAt(const SeriesValues& errors, std::size_t i) {
    if (errors.empty()) return 0.0;
    const double e = errors[i];
    return std::isfinite(e) && e > 0.0 ? e : 0.0;
}

/// The two ends of the level drawn for value i in the Steps style.
std::pair<double, double> levelEnds(const Series& s, std::size_t i) {
    if (const auto* bins = std::get_if<Series::Bins>(&s.position)) return {bins->edges[i], bins->edges[i + 1]};
    const double x = s.at(i);
    const double before = i > 0 ? s.at(i - 1) : (s.size() > 1 ? 2.0 * x - s.at(1) : x - 1.0);
    const double after = i + 1 < s.size() ? s.at(i + 1) : 2.0 * x - before;
    return {0.5 * (x + before), 0.5 * (x + after)};
}

/// Joins points into lines, keeping per column of pixels the first, lowest,
/// highest and last.
class Polyline {
public:
    Polyline(QPainter* painter, const QRectF& clip) : painter_(painter), clip_(clip) {}

    void add(const QPointF& p) {
        const double column = std::floor(p.x());
        if (count_ > 0 && column == column_) {
            if (p.y() < low_.y()) low_ = p;
            if (p.y() > high_.y()) high_ = p;
            last_ = p;
            ++count_;
            return;
        }
        endColumn();
        column_ = column;
        first_ = low_ = high_ = last_ = p;
        count_ = 1;
    }
    /// Ends the line: the next point starts another.
    void finish() {
        endColumn();
        if (line_.size() == 1) painter_->drawPoint(line_.first());
        else if (!line_.isEmpty()) painter_->drawPolyline(QwtClipper::clippedPolygonF(clip_, line_, false));
        line_.clear();
    }

private:
    void endColumn() {
        if (count_ > 0) line_ << first_;
        if (count_ > 2) line_ << low_ << high_;
        if (count_ > 1) line_ << last_;
        count_ = 0;
    }

    QPainter* painter_;
    QRectF clip_;
    QPolygonF line_;
    QPointF first_, low_, high_, last_;
    double column_ = 0.0;
    std::size_t count_ = 0;
};

} // namespace

/// Draws one curve; it reads the plot's, which outlives it.
class SeriesPlot::CurveItem : public QwtPlotItem {
public:
    CurveItem(const SeriesPlot& plot, std::size_t index) : plot_(plot), index_(index) {
        setTitle(QwtText(QString::fromStdString(curve().series.title), QwtText::PlainText));
        setItemAttribute(QwtPlotItem::AutoScale, curve().scalesAxes);
        setItemAttribute(QwtPlotItem::Legend, true);   // for a plot with a legend
        setZOrder();
        measure();
    }

    /// Later ones over earlier ones, those that stand out over the rest.
    void setZOrder() {
        const double layer = curve().alone ? 40.0 : standsOut() ? 30.0 : 20.0;
        setZ(layer + static_cast<double>(index_) * 1e-3);
    }

    /// Bounds and what cannot be drawn, for the axes as they are.
    void measure() {
        const Series& s = curve().series;
        const CurveStyle style = effectiveStyle(curve());
        const bool steps = style == CurveStyle::Steps;
        bool empty = false;   // a bin has nothing in it
        double x1 = std::numeric_limits<double>::infinity(), y1 = x1, x2 = -x1, y2 = -x1;
        const auto takeX = [&](double v) {
            if (!std::isfinite(v) || (plot_.logX_ && v <= 0.0)) return;
            x1 = std::min(x1, v);
            x2 = std::max(x2, v);
        };
        const auto takeY = [&](double v) {
            if (!std::isfinite(v) || (plot_.logY_ && v <= 0.0)) return;
            y1 = std::min(y1, v);
            y2 = std::max(y2, v);
        };
        const bool bars = showsErrors();
        notDrawn_ = 0;
        for (std::size_t i = 0; i < s.size(); ++i) {
            const double x = s.at(i), y = s.values[i];
            if (!std::isfinite(x) || !std::isfinite(y)) continue;
            if (!drawable(x, y)) {
                ++notDrawn_;
                empty = empty || y <= 0.0;
                continue;
            }
            takeX(x);
            takeY(y);
            if (steps) {
                const auto [a, b] = levelEnds(s, i);
                takeX(a);
                takeX(b);
            }
            if (bars) {
                const double ex = errorAt(s.xError, i), ey = errorAt(s.error, i);
                takeX(x - ex);
                takeX(x + ex);
                takeY(y - ey);
                takeY(y + ey);
            }
        }
        if (y1 <= y2) {
            if ((steps || style == CurveStyle::Sticks) && !plot_.logY_) takeY(0.0);
            // Keeps the lowest level apart from the empty bins, at the bottom.
            if (steps && plot_.logY_ && empty) takeY(0.5 * y1);
        }
        bounds_ = x1 <= x2 && y1 <= y2 ? QRectF(QPointF(x1, y1), QPointF(x2, y2)) : QRectF(1.0, 1.0, -2.0, -2.0);
    }

    std::size_t notDrawn() const { return notDrawn_; }
    bool hasErrors() const { return !curve().series.error.empty() || !curve().series.xError.empty(); }
    bool showsErrors() const { return hasErrors() && curve().series.size() <= kMaxErrorBars; }
    bool drawable(double x, double y) const {
        return std::isfinite(x) && std::isfinite(y) && (!plot_.logX_ || x > 0.0) && (!plot_.logY_ || y > 0.0);
    }

    QRectF boundingRect() const override { return bounds_; }
    QwtGraphic legendIcon(int, const QSizeF& size) const override { return defaultIcon(curve().color, size); }

    void draw(QPainter* painter, const QwtScaleMap& xm, const QwtScaleMap& ym, const QRectF& canvas) const override {
        const Series& s = curve().series;
        if (s.size() == 0) return;
        // Equally spaced points: only those in view, with one more each side.
        std::size_t first = 0, last = s.size();
        if (const auto* at = std::get_if<Series::Steps>(&s.position)) {
            const double lo = std::min(xm.s1(), xm.s2()), hi = std::max(xm.s1(), xm.s2());
            const double n = static_cast<double>(s.size());
            first = static_cast<std::size_t>(std::clamp(std::floor((lo - at->start) / at->step) - 1.0, 0.0, n));
            last = static_cast<std::size_t>(std::clamp(std::ceil((hi - at->start) / at->step) + 2.0, 0.0, n));
        }
        const CurveStyle style = effectiveStyle(curve());
        painter->setRenderHint(QPainter::Antialiasing, curve().smooth);
        painter->setBrush(Qt::NoBrush);
        painter->setPen(QPen(color(), width(), curve().pen));
        const QRectF clip = canvas.adjusted(-20, -20, 20, 20);
        if (style == CurveStyle::Steps) drawSteps(painter, xm, ym, clip, first, last);
        else if (style == CurveStyle::Sticks) drawSticks(painter, xm, ym, clip, first, last);
        else if (style == CurveStyle::Line || style == CurveStyle::LineAndPoints)
            drawLine(painter, xm, ym, clip, first, last);
        if (showsErrors()) drawErrors(painter, xm, ym, clip, first, last);
        drawPoints(painter, xm, ym, canvas, first, last, style != CurveStyle::Line && style != CurveStyle::Steps,
                   style == CurveStyle::Crosses);
    }

private:
    const PlotCurve& curve() const { return plot_.curves_[index_]; }
    bool standsOut() const { return plot_.standOut_ && curve().selected; }
    double width() const { return plot_.drawnWidth(index_); }
    QColor color() const {
        return plot_.standOut_ && !curve().selected && !curve().alone && SeriesPlot::greyOthers() ? kGrey : curve().color;
    }

    void drawLine(QPainter* painter, const QwtScaleMap& xm, const QwtScaleMap& ym, const QRectF& clip,
                  std::size_t first, std::size_t last) const {
        const Series& s = curve().series;
        Polyline line(painter, clip);
        for (std::size_t i = first; i < last; ++i) {
            if (isExcluded(s, i)) continue;
            const double x = s.at(i), y = s.values[i];
            if (drawable(x, y)) line.add({xm.transform(x), ym.transform(y)});
            else line.finish();
        }
        line.finish();
    }

    void drawSteps(QPainter* painter, const QwtScaleMap& xm, const QwtScaleMap& ym, const QRectF& clip,
                   std::size_t first, std::size_t last) const {
        const Series& s = curve().series;
        const double floor = plot_.logY_ ? clip.bottom() : ym.transform(0.0);
        Polyline line(painter, clip);
        bool open = false;
        double end = 0.0;   // of the level before
        const auto close = [&] {
            if (open) line.add({end, floor});
            line.finish();
            open = false;
        };
        for (std::size_t i = first; i < last; ++i) {
            const auto [a, b] = levelEnds(s, i);
            const double y = s.values[i];
            // An empty bin on a logarithmic axis is a level at the bottom.
            const bool below = plot_.logY_ && y <= 0.0;
            if (isExcluded(s, i) || !std::isfinite(y) || (plot_.logX_ && b <= 0.0)) {
                close();
                continue;
            }
            const double left = plot_.logX_ && a <= 0.0 ? clip.left() : xm.transform(a);
            const double level = below ? floor : ym.transform(y);
            end = xm.transform(b);
            if (!open) line.add({left, floor});
            open = true;
            line.add({left, level});
            line.add({end, level});
        }
        close();
    }

    void drawSticks(QPainter* painter, const QwtScaleMap& xm, const QwtScaleMap& ym, const QRectF& clip,
                    std::size_t first, std::size_t last) const {
        const Series& s = curve().series;
        const double floor = plot_.logY_ ? clip.bottom() : std::clamp(ym.transform(0.0), clip.top(), clip.bottom());
        for (std::size_t i = first; i < last; ++i) {
            const double x = s.at(i), y = s.values[i];
            if (!drawable(x, y) || isExcluded(s, i)) continue;
            const double px = xm.transform(x);
            if (px >= clip.left() && px <= clip.right())
                painter->drawLine(QPointF(px, floor), QPointF(px, std::clamp(ym.transform(y), clip.top(), clip.bottom())));
        }
    }

    void drawErrors(QPainter* painter, const QwtScaleMap& xm, const QwtScaleMap& ym, const QRectF& clip,
                    std::size_t first, std::size_t last) const {
        const Series& s = curve().series;
        QColor faint = color();
        faint.setAlpha(90);
        for (std::size_t i = first; i < last; ++i) {
            const double x = s.at(i), y = s.values[i];
            if (!drawable(x, y)) continue;
            painter->setPen(QPen(isExcluded(s, i) ? faint : color(), 0));
            const QPointF p(xm.transform(x), ym.transform(y));
            if (const double e = errorAt(s.error, i); e > 0.0 && p.x() >= clip.left() && p.x() <= clip.right()) {
                const double top = std::clamp(ym.transform(y + e), clip.top(), clip.bottom());
                const double bottom =
                    plot_.logY_ && y - e <= 0.0 ? clip.bottom() : std::clamp(ym.transform(y - e), clip.top(), clip.bottom());
                painter->drawLine(QPointF(p.x(), top), QPointF(p.x(), bottom));
                painter->drawLine(QPointF(p.x() - 2, top), QPointF(p.x() + 2, top));
                painter->drawLine(QPointF(p.x() - 2, bottom), QPointF(p.x() + 2, bottom));
            }
            if (const double e = errorAt(s.xError, i); e > 0.0 && p.y() >= clip.top() && p.y() <= clip.bottom()) {
                const double right = std::clamp(xm.transform(x + e), clip.left(), clip.right());
                const double left =
                    plot_.logX_ && x - e <= 0.0 ? clip.left() : std::clamp(xm.transform(x - e), clip.left(), clip.right());
                painter->drawLine(QPointF(left, p.y()), QPointF(right, p.y()));
                painter->drawLine(QPointF(left, p.y() - 2), QPointF(left, p.y() + 2));
                painter->drawLine(QPointF(right, p.y() - 2), QPointF(right, p.y() + 2));
            }
        }
    }

    /// The points (`all`), or only the excluded ones; one for each pixel.
    /// Excluded ones are always crosses, but fainter.
    void drawPoints(QPainter* painter, const QwtScaleMap& xm, const QwtScaleMap& ym, const QRectF& canvas,
                    std::size_t first, std::size_t last, bool all, bool crosses) const {
        const Series& s = curve().series;
        if (!all && s.excluded.empty()) return;
        const int width = std::max(1, static_cast<int>(std::ceil(canvas.width())) + 1);
        const int height = std::max(1, static_cast<int>(std::ceil(canvas.height())) + 1);
        std::vector<bool> taken(static_cast<std::size_t>(width) * static_cast<std::size_t>(height));
        const double r = 0.5 * (last - first > 5000 ? std::min(2.0, curve().pointSize) : curve().pointSize);
        QColor faint = color();
        faint.setAlpha(110);
        for (std::size_t i = first; i < last; ++i) {
            const bool out = isExcluded(s, i);
            if (!all && !out) continue;
            const double x = s.at(i), y = s.values[i];
            if (!drawable(x, y)) continue;
            const QPointF p(xm.transform(x), ym.transform(y));
            if (!canvas.contains(p)) continue;
            const auto pixel = static_cast<std::size_t>(p.y() - canvas.top()) * static_cast<std::size_t>(width) +
                               static_cast<std::size_t>(p.x() - canvas.left());
            if (taken[pixel]) continue;
            taken[pixel] = true;
            if (out || crosses) {
                painter->setPen(QPen(out ? faint : color(), 0));
                painter->drawLine(p + QPointF(-3, -3), p + QPointF(3, 3));
                painter->drawLine(p + QPointF(-3, 3), p + QPointF(3, -3));
            } else {
                painter->fillRect(QRectF(p.x() - r, p.y() - r, 2 * r, 2 * r), color());
            }
        }
    }

    const SeriesPlot& plot_;
    std::size_t index_;
    QRectF bounds_;
    std::size_t notDrawn_ = 0;
};

/// A ring over the canvas: moving it does not draw the curves again.
class SeriesPlot::Ring : public QWidget {
public:
    explicit Ring(QWidget* canvas) : QWidget(canvas) {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        resize(13, 13);
        hide();
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(QPen(Qt::white, 1.5));
        painter.drawEllipse(QRectF(rect()).adjusted(1.5, 1.5, -1.5, -1.5));
    }
};

SeriesPlot::SeriesPlot(QWidget* parent, bool navigation) : QwtPlot(parent), canvas_(canvas()) {
    setCanvasBackground(Qt::black);
    auto* grid = new QwtPlotGrid;
    grid->setPen(QColor(80, 80, 80), 0.0, Qt::DotLine);
    grid->attach(this);
    ring_ = new Ring(canvas_);
    if (navigation) {
        navigator_ = new PlotNavigator(this);
        connect(navigator_, &PlotNavigator::rangeChanged, this, &SeriesPlot::clearHover);
    }
    canvas_->installEventFilter(this);
    setMinimumHeight(120);
    plots().append(this);
}

SeriesPlot::~SeriesPlot() {
    plots().removeAll(this);
    // The items read curves_, which goes before the plot does.
    for (CurveItem* item : items_) delete item;
}

void SeriesPlot::setLegendShown(bool on) {
    insertLegend(on ? new QwtLegend : nullptr, QwtPlot::TopLegend);
}

void SeriesPlot::setPointTracking(bool on) {
    tracking_ = on;
    if (on) canvas_->setMouseTracking(true);
    else clearHover();
}

void SeriesPlot::setCurves(std::vector<PlotCurve> curves) {
    clearHover();
    for (CurveItem* item : items_) delete item;
    items_.clear();
    curves_ = std::move(curves);
    updateStanding();
    for (std::size_t i = 0; i < curves_.size(); ++i) {
        items_.push_back(new CurveItem(*this, i));
        items_.back()->setVisible(curves_[i].visible);
        items_.back()->attach(this);
    }
    updateTitles();
    replot();
}

void SeriesPlot::updateStanding() {
    bool selected = false, others = false;
    for (const PlotCurve& c : curves_)
        if (c.visible && !c.alone && c.series.size() > 0) (c.selected ? selected : others) = true;
    standOut_ = selected && others;
}

void SeriesPlot::setSelected(const std::vector<std::size_t>& curves) {
    for (PlotCurve& c : curves_) c.selected = false;
    for (std::size_t i : curves)
        if (i < curves_.size()) curves_[i].selected = true;
    updateStanding();
    for (CurveItem* item : items_) item->setZOrder();
    replot();
}

double SeriesPlot::drawnWidth(std::size_t curve) const {
    if (curve >= curves_.size()) return 0.0;
    const PlotCurve& c = curves_[curve];
    return standOut_ && c.selected ? std::max(c.width, kSelectedWidth) : c.width;
}

bool SeriesPlot::greyOthers() { return greyOthersNow(); }

void SeriesPlot::setGreyOthers(bool on) {
    if (on == greyOthersNow()) return;
    greyOthersNow() = on;
    QSettings().setValue(kGreyKey, on);
    for (SeriesPlot* plot : plots()) {
        if (plot->greyAction_) plot->greyAction_->setChecked(on);
        if (plot->standOut_) plot->replot();
        emit plot->greyOthersChanged(on);
    }
}

QAction* SeriesPlot::greyOthersAction() {
    if (greyAction_) return greyAction_;
    greyAction_ = new QAction(tr("Grey Others"), this);
    greyAction_->setToolTip(tr("Draw every curve but those selected in the list in grey"));
    greyAction_->setCheckable(true);
    greyAction_->setChecked(greyOthers());
    connect(greyAction_, &QAction::toggled, this, &SeriesPlot::setGreyOthers);
    if (navigator_) navigator_->addMenuActions({greyAction_});
    return greyAction_;
}

void SeriesPlot::setLogarithmic(bool x, bool y) {
    if (x == logX_ && y == logY_) return;
    logX_ = x;
    logY_ = y;
    const auto engine = [](bool log) -> QwtScaleEngine* {
        return log ? static_cast<QwtScaleEngine*>(new QwtLogScaleEngine) : new QwtLinearScaleEngine;
    };
    setAxisScaleEngine(QwtAxis::XBottom, engine(x));
    setAxisScaleEngine(QwtAxis::YLeft, engine(y));
    for (CurveItem* item : items_) item->measure();
    if (navigator_) navigator_->reset();   // a range for one kind of axis may not suit the other
    else replot();
}

QString SeriesPlot::note() const {
    std::size_t points = 0;
    bool bars = false;
    for (const CurveItem* item : items_) {
        if (!item->isVisible()) continue;
        points += item->notDrawn();
        bars = bars || (item->hasErrors() && !item->showsErrors());
    }
    QStringList out;
    if (points > 0) out << tr("%Ln point(s) at or below zero not shown", nullptr, static_cast<int>(points));
    if (bars) out << tr("error bars not shown for curves of more than %L1 points").arg(kMaxErrorBars);
    return out.join(QStringLiteral("; "));
}

void SeriesPlot::updateTitles() {
    if (!titlesFromCurves_) return;
    const auto title = [this](Quantity Series::*axis) {
        QStringList names;
        for (const PlotCurve& c : curves_)
            if (const QString n = QString::fromStdString((c.series.*axis).label()); c.visible && !n.isEmpty() && !names.contains(n))
                names << n;
        return names.join(QStringLiteral(", "));
    };
    // Plain text: a column's name may hold what looks like markup.
    const auto show = [this](QwtAxisId axis, const QString& text) {
        QwtText t = axisTitle(axis);   // keeps its font
        t.setText(text, QwtText::PlainText);
        setAxisTitle(axis, t);
    };
    show(QwtAxis::XBottom, title(&Series::x));
    show(QwtAxis::YLeft, title(&Series::y));
}

std::shared_ptr<fv::MemoryTable> SeriesPlot::table(const std::string& title) const {
    std::vector<const PlotCurve*> shown;
    for (const PlotCurve& c : curves_)
        if (c.visible && !c.alone) shown.push_back(&c);
    if (shown.empty()) return nullptr;
    // The columns any of them needs.
    bool bins = false, xErrors = false, errors = false, excluded = false;
    std::vector<const Series::Detail*> details;   // the first of each
    std::size_t rows = 0;
    for (const PlotCurve* c : shown) {
        rows += c->series.size();
        bins = bins || std::holds_alternative<Series::Bins>(c->series.position);
        xErrors = xErrors || !c->series.xError.empty();
        errors = errors || !c->series.error.empty();
        excluded = excluded || !c->series.excluded.empty();
        for (const Series::Detail& d : c->series.details)
            if (std::none_of(details.begin(), details.end(), [&](const Series::Detail* e) {
                    return e->what == d.what && e->values.index() == d.values.index();
                }))
                details.push_back(&d);
    }

    auto out = std::make_shared<fv::MemoryTable>(title);
    // A column of `value(curve, point)`: nullopt where a curve has none.
    const auto add = [&](const Quantity& what, auto type, const auto& value) {
        using T = decltype(type);
        std::vector<T> values;
        std::vector<bool> missing;
        values.reserve(rows);
        bool any = false;
        for (const PlotCurve* c : shown)
            for (std::size_t i = 0; i < c->series.size(); ++i) {
                const std::optional<T> v = value(c->series, i);
                values.push_back(v.value_or(T{}));
                missing.push_back(!v);
                any = any || !v;
            }
        fv::TableColumn column;
        column.name = what.name;
        for (int n = 2; out->findColumn(column.name); ++n) column.name = what.name + "_" + std::to_string(n);
        column.unit = what.unit;
        column.type = std::is_same_v<T, double>         ? fv::ColumnType::Float
                      : std::is_same_v<T, std::string> ? fv::ColumnType::String
                                                       : fv::ColumnType::Int;
        if (column.type == fv::ColumnType::Int) column.typeName = "uint8";
        out->addColumn(std::move(column), std::move(values), any ? std::move(missing) : std::vector<bool>{});
    };
    using Number = std::optional<double>;
    // An axis title's unit is in brackets, as Quantity::label() writes it.
    const auto axis = [this](QwtAxisId id, const char* otherwise) {
        static const QRegularExpression unit(QStringLiteral("^([^\\[\\]]+) \\[([^\\[\\]]+)\\]$"));
        const QString text = axisTitle(id).text();
        const QRegularExpressionMatch m = unit.match(text);
        if (m.hasMatch()) return Quantity{m.captured(1).toStdString(), m.captured(2).toStdString()};
        return Quantity{text.isEmpty() ? std::string(otherwise) : text.toStdString(), {}};
    };
    const auto of = [](const SeriesValues& v, std::size_t i) { return v.empty() ? Number() : Number(v[i]); };

    if (shown.size() > 1) add({"curve", {}}, std::string(), [](const Series& s, std::size_t) { return std::optional(s.title); });
    if (bins)
        for (const std::size_t end : {std::size_t{0}, std::size_t{1}})
            add({end ? "high" : "low", {}}, double(), [end](const Series& s, std::size_t i) {
                const auto* b = std::get_if<Series::Bins>(&s.position);
                return b ? Number(b->edges[i + end]) : Number();
            });
    add(axis(QwtAxis::XBottom, "x"), double(), [](const Series& s, std::size_t i) { return Number(s.at(i)); });
    add(axis(QwtAxis::YLeft, "y"), double(), [](const Series& s, std::size_t i) { return Number(s.values[i]); });
    if (xErrors) add({"x error", {}}, double(), [&](const Series& s, std::size_t i) { return of(s.xError, i); });
    if (errors) add({"y error", {}}, double(), [&](const Series& s, std::size_t i) { return of(s.error, i); });
    if (excluded)
        add({"excluded", {}}, std::int64_t(),
            [](const Series& s, std::size_t i) { return std::optional<std::int64_t>(isExcluded(s, i) ? 1 : 0); });
    for (const Series::Detail* d : details)
        std::visit(
            [&](const auto& kind) {
                using T = typename std::decay_t<decltype(kind)>::value_type;
                add(d->what, T{}, [&](const Series& s, std::size_t i) {
                    for (const Series::Detail& e : s.details)
                        if (const auto* v = std::get_if<std::vector<T>>(&e.values); v && e.what == d->what) return std::optional<T>((*v)[i]);
                    return std::optional<T>();
                });
            },
            d->values);
    return out;
}

QString SeriesPlot::text(QChar separator) const {
    const std::shared_ptr<fv::MemoryTable> t = table();
    if (!t) return {};
    return QString::fromStdString(
        fv::io::tableText({"", t, {}, {}, true}, *fv::io::findTableFormat(separator == ',' ? "csv" : "tsv")));
}

void SeriesPlot::clearHover() {
    if (!ring_->isVisibleTo(canvas_)) return;
    ring_->hide();
    emit pointHovered(-1, -1);
}

void SeriesPlot::hover(QPointF pos) {
    const QwtScaleMap xm = canvasMap(QwtAxis::XBottom);
    const QwtScaleMap ym = canvasMap(QwtAxis::YLeft);
    const double x = xm.invTransform(pos.x());
    int curve = -1;
    std::size_t point = 0;
    double best = std::numeric_limits<double>::infinity();
    const auto consider = [&](std::size_t c, std::size_t i, bool across) {
        const Series& s = curves_[c].series;
        if (!items_[c]->drawable(s.at(i), s.values[i])) return;
        const double dx = xm.transform(s.at(i)) - pos.x(), dy = ym.transform(s.values[i]) - pos.y();
        // Along a curve the mouse's x picks the point; among scattered
        // points it is the nearest, if it is near.
        const double distance = across ? std::abs(dy) : std::hypot(dx, dy);
        if (distance >= best || (!across && distance > kHoverPixels)) return;
        best = distance;
        curve = static_cast<int>(c);
        point = i;
    };
    for (std::size_t c = 0; c < curves_.size(); ++c) {
        const Series& s = curves_[c].series;
        if (!curves_[c].visible || curves_[c].alone || s.size() == 0) continue;
        if (const auto* at = std::get_if<Series::Steps>(&s.position)) {
            const double i = std::round((x - at->start) / at->step);
            if (i >= 0.0 && i < static_cast<double>(s.size())) consider(c, static_cast<std::size_t>(i), true);
        } else if (const auto* bins = std::get_if<Series::Bins>(&s.position)) {
            const std::vector<double>& e = bins->edges.vector();
            const auto above = std::upper_bound(e.begin(), e.end(), x);
            if (above != e.begin() && above != e.end()) consider(c, static_cast<std::size_t>(above - e.begin()) - 1, true);
        } else {
            for (std::size_t i = 0; i < s.size(); ++i) consider(c, i, false);
        }
    }
    if (curve < 0) {
        clearHover();
        return;
    }
    const Series& s = curves_[static_cast<std::size_t>(curve)].series;
    const QPointF at(xm.transform(s.at(point)), ym.transform(s.values[point]));
    ring_->move((at - QPointF(ring_->width(), ring_->height()) / 2.0).toPoint());
    ring_->show();
    emit pointHovered(curve, static_cast<qsizetype>(point));
}

bool SeriesPlot::eventFilter(QObject* watched, QEvent* event) {
    if (watched == canvas_ && tracking_) {
        if (event->type() == QEvent::MouseMove && static_cast<QMouseEvent*>(event)->buttons() == Qt::NoButton)
            hover(static_cast<QMouseEvent*>(event)->position());
        else if (event->type() == QEvent::Leave) clearHover();
    }
    return QwtPlot::eventFilter(watched, event);
}

} // namespace fv::ui
