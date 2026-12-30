#include "CutLine.h"

#include "fv/core/FrameServer.h"
#include "fv/ui/CanvasView.h"
#include "fv/ui/CurveList.h"
#include "fv/ui/ImageView.h"
#include "fv/ui/PlotNavigator.h"
#include "fv/ui/RemoteReply.h"
#include "fv/ui/SeriesPlot.h"
#include "fv/ui/TargetPicker.h"
#include "fv/ui/plugin/PluginSettings.h"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QMenu>
#include <QMessageBox>
#include <QSplitter>
#include <QDockWidget>
#include <QEvent>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPolygonF>
#include <QSettings>
#include <QSpinBox>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <qwt_plot_canvas.h>
#include <qwt_scale_map.h>

#include <algorithm>
#include <cmath>
#include <utility>

namespace fv::plugins::cutline {

namespace {

constexpr double kGrabPixels = 7.0;      // how close to an end a press grabs it
constexpr double kBodyPixels = 5.0;      // ... or to the line itself
constexpr double kMinDragPixels = 3.0;   // shorter draws are clicks
constexpr double kArrowPixels = 11.0;    // length of the arrowhead
constexpr double kHandlePixels = 7.0;    // side of the handles at the ends

const char* const kAlongKey = "cutLines/plotAgainstImageAxis";

/// Whether the line runs along x more than along y.
bool alongX(QPointF p0, QPointF p1) { return std::abs(p1.x() - p0.x()) >= std::abs(p1.y() - p0.y()); }

QPointF snap(QPointF p) { return {std::round(p.x()), std::round(p.y())}; }

/// `p` moved onto the horizontal or vertical through `fixed`, whichever is closer.
QPointF axisAligned(QPointF fixed, QPointF p) {
    return std::abs(p.x() - fixed.x()) >= std::abs(p.y() - fixed.y()) ? QPointF(p.x(), fixed.y())
                                                                      : QPointF(fixed.x(), p.y());
}

double distanceToSegment(QPointF p, QPointF a, QPointF b) {
    const QPointF ab = b - a;
    const double len2 = QPointF::dotProduct(ab, ab);
    const double t = len2 > 0.0 ? std::clamp(QPointF::dotProduct(p - a, ab) / len2, 0.0, 1.0) : 0.0;
    const QPointF d = p - (a + t * ab);
    return std::hypot(d.x(), d.y());
}

double length(const CutLine& l) { return std::hypot(l.p1.x() - l.p0.x(), l.p1.y() - l.p0.y()); }

QString layerName(const fv::Layer& layer, std::size_t index) {
    return layer.name.empty() ? Panel::tr("layer %1").arg(index + 1) : QString::fromStdString(layer.name);
}

/// The layer a line lies on: the one under its middle, else under an end.
std::optional<std::size_t> layerUnder(const fv::Frame& frame, const CutLine& l) {
    for (const QPointF& p : {(l.p0 + l.p1) / 2.0, l.p0, l.p1})
        if (const auto hit = frame.hitTest(p.x(), p.y())) return hit->layer;
    return std::nullopt;
}

QString reduceName(fv::ProfileReduce r) { return r == fv::ProfileReduce::Median ? "median" : "mean"; }

bool contains(const std::vector<QString>& list, const QString& name) {
    return std::find(list.begin(), list.end(), name) != list.end();
}

/// A copy's key: its layer's (empty: where the line is) and target.
QString copyKey(const QString& layer, const QString& target) {
    return target.isEmpty() ? layer : layer + QLatin1Char('@') + target;
}

} // namespace

std::vector<Part> partsOn(const CutLine& l, const QString& target, bool followed) {
    std::vector<Part> parts;
    const bool follows = l.targets.empty();
    if (follows && !followed) return parts;
    for (std::size_t c = 0; c < l.copies.size(); ++c) {
        const Copy& copy = l.copies[c];
        if (follows || copy.target == target) parts.push_back({static_cast<int>(c), copy.p0, copy.p1, copy.color, !copy.layer});
    }
    if (follows || l.targets.front() == target) parts.push_back({-1, l.p0, l.p1, l.color, true});
    return parts;
}

// --- Model -----------------------------------------------------------------

const CutLine* Model::line(int index) const {
    return index >= 0 && index < static_cast<int>(lines_.size()) ? &lines_[static_cast<std::size_t>(index)] : nullptr;
}

int Model::add(CutLine line) {
    const auto taken = [this](const QString& name) {
        return std::any_of(lines_.begin(), lines_.end(), [&](const CutLine& l) { return l.name == name; });
    };
    if (line.name.isEmpty()) {
        while (taken(QStringLiteral("cut%1").arg(nextNumber_))) ++nextNumber_;   // a remembered line's
        line.name = QStringLiteral("cut%1").arg(nextNumber_);
    }
    const QString base = line.name;
    for (int n = 2; taken(line.name); ++n) line.name = QStringLiteral("%1 (%2)").arg(base).arg(n);
    const std::vector<QColor>& colors = fv::ui::CurveList::colors();
    if (!line.color.isValid()) line.color = colors[static_cast<std::size_t>(nextNumber_ - 1) % colors.size()];
    ++nextNumber_;
    lines_.push_back(std::move(line));
    emit changed();
    return static_cast<int>(lines_.size()) - 1;
}

void Model::set(int index, const CutLine& line) {
    if (!this->line(index)) return;
    CutLine& l = lines_[static_cast<std::size_t>(index)];
    l.name = line.name;
    l.p0 = line.p0;
    l.p1 = line.p1;
    l.width = std::max(1, line.width | 1);   // odd
    l.reduce = line.reduce;
    l.color = line.color;
    l.onImage = line.onImage;
    l.inPlot = line.inPlot;
    l.everyLayer = line.everyLayer;
    l.layerColors = line.layerColors;
    l.unplotted = line.unplotted;
    l.targets = line.targets;
    emit changed();
}

void Model::remove(const std::set<int>& indices) {
    std::vector<CutLine> kept;
    std::set<int> selection;
    int main = -1;
    for (int i = 0; i < static_cast<int>(lines_.size()); ++i) {
        if (indices.count(i) > 0) continue;
        const int now = static_cast<int>(kept.size());
        if (i == selected_) main = now;
        if (selection_.count(i) > 0) selection.insert(now);
        kept.push_back(std::move(lines_[static_cast<std::size_t>(i)]));
    }
    const bool any = kept.size() < lines_.size();
    lines_ = std::move(kept);
    if (!any) return;
    selection_ = std::move(selection);
    selected_ = main < 0 && !selection_.empty() ? *selection_.rbegin() : main;
    emit changed();
    emit selectionChanged(selected_);
}

void Model::clear() {
    lines_.clear();
    selected_ = -1;
    selection_.clear();
    emit changed();
    emit selectionChanged(-1);
}

void Model::select(int index) {
    select(std::set<int>{index}, index);
}

void Model::select(std::set<int> indices, int main) {
    std::erase_if(indices, [this](int i) { return !line(i); });
    if (indices.count(main) == 0) main = indices.empty() ? -1 : *indices.rbegin();
    if (main == selected_ && indices == selection_) return;
    selected_ = main;
    selection_ = std::move(indices);
    emit selectionChanged(main);
}

void Model::setProfile(int index, fv::LineProfile profile, QString error) {
    if (!line(index)) return;
    lines_[static_cast<std::size_t>(index)].profile = std::move(profile);
    lines_[static_cast<std::size_t>(index)].error = std::move(error);
}

bool Model::setPlaces(int index, QString target, bool closed, QString layer, std::vector<Copy> copies) {
    if (!line(index)) return false;
    CutLine& l = lines_[static_cast<std::size_t>(index)];
    bool relisted = l.layer != layer || l.target != target || l.closed != closed || l.copies.size() != copies.size();
    if (l.target != target)   // its first target was unticked: the next one's profile is the line's now
        for (Copy& old : l.copies)
            if (!old.layer && old.target == target) {
                l.profile = std::move(old.profile);
                l.axes = old.axes;
                l.error = std::move(old.error);
            }
    for (std::size_t i = 0; i < copies.size(); ++i) {
        relisted = relisted || l.copies[i].key != copies[i].key || l.copies[i].color != copies[i].color ||
                   l.copies[i].closed != copies[i].closed;
        for (Copy& old : l.copies)
            if (old.key == copies[i].key && old.layer == copies[i].layer) {
                copies[i].profile = std::move(old.profile);
                copies[i].axes = old.axes;
                copies[i].error = std::move(old.error);
                break;
            }
    }
    l.target = std::move(target);
    l.closed = closed;
    l.layer = std::move(layer);
    l.copies = std::move(copies);
    return relisted;
}

void Model::setAxes(const QString& target, const ImageAxes& axes) {
    bool moved = false;
    const auto set = [&](ImageAxes& now, const fv::LineProfile& profile) {
        moved = moved || (now != axes && !profile.value.empty());
        now = axes;
    };
    for (CutLine& l : lines_) {
        if (l.targets.empty() ? target.isEmpty() : l.targets.front() == target) set(l.axes, l.profile);
        for (Copy& c : l.copies)
            if (c.target == target) set(c.axes, c.profile);
    }
    if (moved) emit axesChanged();
}

void Model::setLayers(int index, std::size_t visible) {
    if (line(index)) lines_[static_cast<std::size_t>(index)].layers = visible;
}

void Model::setCopyProfile(int index, const QString& key, std::optional<std::size_t> layer, fv::LineProfile profile, QString error) {
    if (!line(index)) return;
    for (Copy& c : lines_[static_cast<std::size_t>(index)].copies)
        if (c.key == key && c.layer == layer) {   // layers may share a name
            c.profile = std::move(profile);
            c.error = std::move(error);
            return;
        }
}

void Model::renameTarget(const QString& from, const QString& to) {
    bool any = false;
    for (CutLine& l : lines_) {
        if (l.target == from) l.target = to;
        if (!contains(l.targets, from)) continue;
        any = true;
        std::erase(l.targets, to);   // a closed one that had the name
        std::replace(l.targets.begin(), l.targets.end(), from, to);
        const QString before = copyKey({}, from), after = copyKey({}, to);
        const auto renamed = [&](QString key) {
            if (key.endsWith(before)) key = key.chopped(before.size()) + after;
            return key;
        };
        std::set<QString> unplotted;
        for (const QString& key : l.unplotted) unplotted.insert(renamed(key));
        l.unplotted = std::move(unplotted);
        for (Copy& c : l.copies)
            if (c.target == from) {
                c.target = to;
                c.key = renamed(c.key);
            }
    }
    if (any) emit changed();
}

void Model::separate(int index) {
    if (!line(index)) return;
    CutLine l = lines_[static_cast<std::size_t>(index)];
    const std::vector<Copy> copies = std::exchange(lines_[static_cast<std::size_t>(index)].copies, {});
    l.everyLayer = false;
    if (l.targets.size() > 1) l.targets.resize(1);
    set(index, l);
    for (const Copy& c : copies) {
        CutLine own;
        if (!c.target.isEmpty()) own.targets = {c.target};
        own.target = c.target;
        own.profile = c.profile;   // a closed target's stays
        own.p0 = c.p0;
        own.p1 = c.p1;
        own.width = l.width;
        own.reduce = l.reduce;
        if (l.layerColors || c.color != l.color) own.color = c.color;   // else the next ones, to tell them apart
        own.onImage = l.onImage;
        own.inPlot = l.inPlot && l.unplotted.count(c.key) == 0;
        add(std::move(own));
    }
}

// --- Tool ------------------------------------------------------------------

Tool::Tool(Model* model, QObject* parent) : CanvasTool(parent), model_(model) {
    connect(model_, &Model::changed, this, &Tool::update);
    connect(model_, &Model::selectionChanged, this, &Tool::update);
    connect(model_, &Model::copiesChanged, this, &Tool::update);
}

void Tool::setTarget(const QString& target) {
    if (target == target_) return;
    target_ = target;
    update();
}

void Tool::setStandOut(std::optional<std::set<Index>> parts) {
    if (parts == standOut_) return;
    standOut_ = std::move(parts);
    update();
}

void Tool::setArrows(bool on) {
    if (on == arrows_) return;
    arrows_ = on;
    update();
}

void Tool::setMarkers(std::vector<Marker> markers) {
    if (markers.empty() && markers_.empty()) return;
    markers_ = std::move(markers);
    update();
}

Tool::Hit Tool::hitTest(QPointF screen) const {
    const auto& lines = model_->lines();
    std::vector<int> order;
    if (model_->selected() >= 0) order.push_back(model_->selected());
    for (int i = static_cast<int>(lines.size()) - 1; i >= 0; --i)
        if (i != model_->selected()) order.push_back(i);
    for (int i : order) {
        const CutLine& l = lines[static_cast<std::size_t>(i)];
        if (!l.onImage || parts(l).empty()) continue;
        const QPointF a = toScreen(l.p0);
        const QPointF b = toScreen(l.p1);
        if (std::hypot(screen.x() - b.x(), screen.y() - b.y()) <= kGrabPixels) return {Handle::End, i};
        if (std::hypot(screen.x() - a.x(), screen.y() - a.y()) <= kGrabPixels) return {Handle::Start, i};
        if (distanceToSegment(screen, a, b) <= kBodyPixels) return {Handle::Body, i};
    }
    return {};
}

bool Tool::mousePress(const fv::ui::CanvasMouseEvent& e) {
    if (e.button != Qt::LeftButton) return false;
    const Hit hit = hitTest(e.screen);
    if (hit.handle != Handle::None) {
        model_->select(hit.index);
        drag_ = Drag{hit.handle, hit.index, *model_->line(hit.index), e.frame, e.screen};
        return true;
    }
    if (!isActive()) return false;
    CutLine line;
    line.p0 = line.p1 = snap(e.frame);
    drag_ = Drag{Handle::New, -1, line, e.frame, e.screen};   // before adding it: isDrawing()
    const int index = model_->add(line);
    drag_->index = index;
    drag_->original = *model_->line(index);
    model_->select(index);
    return true;
}

void Tool::mouseMove(const fv::ui::CanvasMouseEvent& e) {
    if (!drag_) return;
    CutLine l = drag_->original;
    const bool straight = e.modifiers & Qt::ControlModifier;   // Ctrl: horizontal or vertical
    const QPointF p = snap(e.frame);
    switch (drag_->handle) {
    case Handle::New:
    case Handle::End: l.p1 = straight ? axisAligned(l.p0, p) : p; break;
    case Handle::Start: l.p0 = straight ? axisAligned(l.p1, p) : p; break;
    case Handle::Body: {
        QPointF d = snap(e.frame - drag_->pressFrame);
        if (straight) d = axisAligned({0, 0}, d);
        l.p0 += d;
        l.p1 += d;
        break;
    }
    case Handle::None: break;
    }
    model_->set(drag_->index, l);
}

void Tool::mouseRelease(const fv::ui::CanvasMouseEvent& e) {
    if (!drag_) return;
    const Drag drag = *drag_;
    drag_.reset();
    if (drag.handle != Handle::New) return;
    if ((e.screen - drag.pressScreen).manhattanLength() < kMinDragPixels) {
        model_->remove(drag.index);   // a click, not a line
        return;
    }
    if (canvas()) canvas()->setActiveTool(nullptr);   // one line per activation, like ROIs
    emit lineDrawn();
}

void Tool::cancelDrag() {
    if (!drag_) return;
    const Drag drag = *drag_;
    drag_.reset();
    if (drag.handle == Handle::New) model_->remove(drag.index);
    else model_->set(drag.index, drag.original);
}

std::optional<Qt::CursorShape> Tool::hoverCursor(const fv::ui::CanvasMouseEvent& e) {
    switch (hitTest(e.screen).handle) {
    case Handle::Body: return Qt::SizeAllCursor;
    case Handle::Start:
    case Handle::End: return Qt::PointingHandCursor;
    default: return CanvasTool::hoverCursor(e);
    }
}

bool Tool::keyPress(QKeyEvent* event) {
    if (model_->selected() < 0) return false;
    if (event->key() == Qt::Key_Delete || event->key() == Qt::Key_Backspace) {
        model_->remove(std::set<int>(model_->selection()));
        return true;
    }
    return false;
}

void Tool::canvasClicked(QPointF frame) {
    const QPointF screen = toScreen(frame);
    if (hitTest(screen).handle != Handle::None) return;
    const auto& lines = model_->lines();
    for (int i = 0; i < static_cast<int>(lines.size()); ++i) {   // a copy: its line
        const CutLine& l = lines[static_cast<std::size_t>(i)];
        const std::vector<Part> drawn = parts(l);
        if (l.onImage && std::any_of(drawn.begin(), drawn.end(), [&](const Part& part) {
                return distanceToSegment(screen, toScreen(part.p0), toScreen(part.p1)) <= kBodyPixels;
            })) {
            model_->select(i);
            return;
        }
    }
    model_->select(-1);
}

namespace {
// The lines, as the tool and its snapshots draw them; those in `selection`
// thicker, and `main` with handles (-1: none); with `standOut`, all but those
// in grey; with `arrows`, a head where each ends. Of each, the parts that
// `partsOf` gives.
void drawLines(QPainter* painter, const QwtScaleMap& xMap, const QwtScaleMap& yMap, const std::vector<CutLine>& lines,
               const std::function<std::vector<Part>(const CutLine&)>& partsOf, const std::set<int>& selection, int main,
               const std::optional<std::set<Tool::Index>>& standOut, bool arrows) {
    painter->setRenderHint(QPainter::Antialiasing);
    const auto map = [&](QPointF p) { return QPointF(xMap.transform(p.x()), yMap.transform(p.y())); };
    for (int i = 0; i < static_cast<int>(lines.size()); ++i) {
        const CutLine& l = lines[static_cast<std::size_t>(i)];
        if (!l.onImage) continue;
        const std::vector<Part> parts = partsOf(l);
        const bool selected = selection.count(i) > 0;
        const auto drawLine = [&](QPointF p0, QPointF p1, const QColor& color) {
            QPen pen(color, selected ? 2.5 : 1.5);
            pen.setCosmetic(true);
            painter->setPen(pen);
            painter->drawLine(map(p0), map(p1));
            // The head, if it is not most of the line; short of the handle there.
            const QPointF along = map(p1) - map(p0);
            const double pixels = std::hypot(along.x(), along.y());
            if (arrows && pixels > 2.5 * kArrowPixels) {
                const QPointF u = along / pixels, side(-u.y(), u.x());
                const QPointF tip = map(p1) - (i == main ? kHandlePixels / 2.0 : 0.0) * u;
                const QPointF back = tip - kArrowPixels * u;
                painter->setBrush(color);
                painter->drawPolygon(QPolygonF{tip, back + kArrowPixels * 0.4 * side, back - kArrowPixels * 0.4 * side});
                painter->setBrush(Qt::NoBrush);
            }
            // The band averaged over, as dashed sides and ends.
            const double len = std::hypot(p1.x() - p0.x(), p1.y() - p0.y());
            if (l.width <= 1 || len <= 0.0) return;
            const double half = l.width / 2.0;
            const QPointF n(-(p1.y() - p0.y()) / len * half, (p1.x() - p0.x()) / len * half);
            QPen band(color, 1.0, Qt::DashLine);
            band.setCosmetic(true);
            painter->setPen(band);
            const QPointF a1 = map(p0 + n), a2 = map(p0 - n), b1 = map(p1 + n), b2 = map(p1 - n);
            painter->drawLine(a1, b1);
            painter->drawLine(a2, b2);
            painter->drawLine(a1, a2);
            painter->drawLine(b1, b2);
        };
        std::optional<QColor> own;   // where the line itself is, in this view's curve's colour
        for (const Part& part : parts) {
            const QColor color = standOut && standOut->count({i, part.copy}) == 0 ? fv::ui::SeriesPlot::greyOnImage() : part.color;
            drawLine(part.p0, part.p1, color);
            if (part.own) own = color;
        }
        if (!own) continue;
        const QPointF a = map(l.p0);
        const QPointF b = map(l.p1);
        if (i == main) {
            painter->setPen(QPen(Qt::black, 1.0));
            painter->setBrush(*own);
            for (const QPointF& p : {a, b})
                painter->drawRect(QRectF(p.x() - kHandlePixels / 2.0, p.y() - kHandlePixels / 2.0, kHandlePixels, kHandlePixels));
            painter->setBrush(Qt::NoBrush);
        }
        painter->setPen(*own);
        painter->drawText(a + QPointF(6.0, -6.0), l.name);
    }
}

// What a view that is not current shows of the lines: drawn, no input.
class Snapshot : public fv::ui::CanvasTool {
public:
    /// Those that have parts on `target`; `followed`: see partsOn().
    Snapshot(std::vector<CutLine> lines, QString target, bool followed, bool arrows)
        : lines_(std::move(lines)), target_(std::move(target)), followed_(followed), arrows_(arrows) {}
    void draw(QPainter* painter, const QwtScaleMap& xMap, const QwtScaleMap& yMap) const override {
        drawLines(painter, xMap, yMap, lines_, [this](const CutLine& l) { return partsOn(l, target_, followed_); }, {}, -1,
                  std::nullopt, arrows_);
    }

private:
    std::vector<CutLine> lines_;
    QString target_;
    bool followed_;
    bool arrows_;
};
} // namespace

fv::ui::CanvasTool* Tool::snapshot(const QString& target) const {
    // Those that follow the view are measured on what the current one shows.
    const bool followed = target == target_;
    std::vector<CutLine> lines = model_->lines();
    std::erase_if(lines, [&](const CutLine& l) { return partsOn(l, target, followed).empty(); });
    if (lines.empty()) return nullptr;
    return new Snapshot(std::move(lines), target, followed, arrows_);
}

void Tool::draw(QPainter* painter, const QwtScaleMap& xMap, const QwtScaleMap& yMap) const {
    drawLines(painter, xMap, yMap, model_->lines(), [this](const CutLine& l) { return parts(l); }, model_->selection(),
              model_->selected(), standOut_, arrows_);
    const auto map = [&](QPointF p) { return QPointF(xMap.transform(p.x()), yMap.transform(p.y())); };
    for (const Marker& marker : markers_) {
        const QPointF m = map(marker.at);
        painter->setPen(QPen(Qt::black, 3.0));
        painter->drawEllipse(m, 5.0, 5.0);
        painter->setPen(QPen(marker.color, 1.5));
        painter->drawEllipse(m, 5.0, 5.0);
    }
}

namespace {
/// "cut1, amp2, bias.fits": the line, its layer if repeated, and the target.
QString partName(const CutLine& line, const Copy* copy) {
    QStringList parts{line.name};
    if (copy) {
        if (copy->layer) parts << copy->name;
        else if (!copy->under.isEmpty()) parts << copy->under;
    } else if (!line.layer.isEmpty()) {
        parts << line.layer;
    }
    const QString target = copy && !copy->target.isEmpty() ? copy->target : line.target;
    if (!target.isEmpty()) parts << fv::ui::TargetPicker::label(target, copy ? copy->closed : line.closed);
    return parts.join(QStringLiteral(", "));
}
} // namespace

fv::Series profileSeries(const CutLine& line, const Copy* copy, Along along) {
    const fv::LineProfile& profile = copy ? copy->profile : line.profile;
    const std::vector<double>& distance = profile.distance;
    fv::Series s;
    s.title = Panel::tr("Cut line %1").arg(partName(line, copy)).toStdString();
    s.x = {Panel::tr("distance along line").toStdString(), "px"};
    s.y = {Panel::tr("value").toStdString(), {}};
    if (distance.size() > 1)   // lineProfile's samples are equally spaced
        s.position = fv::Series::Steps{0.0, distance.back() / static_cast<double>(distance.size() - 1)};
    std::vector<double> values = profile.value;
    if (along == Along::Image) {
        const QPointF p0 = copy ? copy->p0 : line.p0, p1 = copy ? copy->p1 : line.p1;
        const bool x = alongX(p0, p1);
        const ImageAxis& axis = x ? (copy ? copy->axes : line.axes).x : (copy ? copy->axes : line.axes).y;
        double from = axis.at(x ? p0.x() : p0.y()), to = axis.at(x ? p1.x() : p1.y());
        s.x = axis.quantity;
        if (to < from) {
            std::swap(from, to);
            std::reverse(values.begin(), values.end());
        }
        const double steps = static_cast<double>(std::max<std::size_t>(distance.size(), 2) - 1);
        s.position = fv::Series::Steps{from, to > from ? (to - from) / steps : std::abs(axis.scale)};
    }
    s.values = std::move(values);
    return s;
}

// --- Panel -----------------------------------------------------------------

Panel::Panel(Model* model, Tool* tool, QWidget* parent) : QWidget(parent), model_(model), tool_(tool) {
    list_ = new fv::ui::CurveList({tr("Line"), tr("Image"), tr("Plot"), tr("Measured On")});
    list_->headerItem()->setToolTip(1, tr("Draw the line on the image"));
    list_->headerItem()->setToolTip(2, tr("Plot its profile"));
    list_->headerItem()->setToolTip(3, tr("The target whose pixels are plotted; in italics: whatever the view shows"));
    list_->setRootIsDecorated(false);
    list_->setContextMenuPolicy(Qt::CustomContextMenu);
    list_->setToolTip(tr("Tick to show a line on the image or its profile in the plot; "
                         "double-click a name (or right-click) to change its colour. "
                         "Shift and Ctrl select several lines"));
    width_ = new QSpinBox;
    width_->setRange(1, 999);
    width_->setSingleStep(2);
    width_->setSuffix(tr(" px"));
    width_->setToolTip(tr("Width of the band averaged across the line (odd number of pixels)"));
    reduce_ = new QComboBox;
    reduce_->addItems({tr("Mean"), tr("Median")});
    reduce_->setToolTip(tr("How the pixels across the band are combined"));
    alongBox_ = new QComboBox;
    alongBox_->addItems({tr("Distance"), tr("Image axis")});
    alongBox_->setToolTip(tr("What every profile is plotted against. Distance: from the start of the line, the way its "
                             "arrow points. Image axis: x or y as beside the image, whichever the line runs along most, "
                             "so it does not matter which way it was drawn"));
    everyLayer_ = new QCheckBox(tr("Every layer"));
    layerColors_ = new QCheckBox(tr("Colour by layer"));
    layerColors_->setToolTip(tr("Give each layer's copy of the line a colour of its own, instead of the line's"));
    targets_ = new fv::ui::TargetPicker;
    targets_->setToolTip(tr("What the line is measured on: whatever the view shows, or the targets ticked, at the same "
                            "pixel coordinates in each. It is drawn only in views that show one of them"));
    delete_ = new QToolButton;
    delete_->setText(tr("Delete"));
    delete_->setToolTip(tr("Delete the selected lines (Delete). A copy on another layer is only left out of the plot"));
    clear_ = new QToolButton;
    clear_->setText(tr("Delete All"));
    copy_ = new QToolButton;
    copy_->setText(tr("Copy"));
    copy_->setToolTip(tr("Copy the profiles plotted as tab-separated text"));
    export_ = new QToolButton;
    export_->setText(tr("Export…"));
    export_->setToolTip(tr("Save the profiles plotted as CSV, FITS, HDF5 or NumPy"));
    info_ = new QLabel;
    info_->setTextInteractionFlags(Qt::TextSelectableByMouse);

    plot_ = new fv::ui::SeriesPlot;
    plot_->setTitlesFromCurves(false);   // also without a line
    plot_->setAxisTitle(QwtAxis::YLeft, tr("value"));
    plot_->canvas()->setMouseTracking(true);
    plot_->canvas()->installEventFilter(this);
    auto* fftSelected = new QAction(tr("FFT of Selected Line"), this);
    connect(fftSelected, &QAction::triggered, this, [this] {
        if (const CutLine* l = model_->line(model_->selected())) emit fftRequested(l->name);
    });
    plot_->navigator()->addMenuActions({fftSelected});
    auto* grey = new QToolButton;
    grey->setDefaultAction(plot_->greyOthersAction());
    connect(plot_, &fv::ui::SeriesPlot::greyOthersChanged, this, &Panel::greyLines);

    auto* controls = new QHBoxLayout;
    controls->addWidget(new QLabel(tr("Width:")));
    controls->addWidget(width_);
    controls->addWidget(reduce_);
    controls->addWidget(everyLayer_);
    controls->addWidget(layerColors_);
    controls->addWidget(targets_);
    controls->addWidget(delete_);
    controls->addWidget(clear_);
    controls->addWidget(grey);
    controls->addStretch(1);
    controls->addWidget(new QLabel(tr("Plot against:")));
    controls->addWidget(alongBox_);
    controls->addWidget(copy_);
    controls->addWidget(export_);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->addLayout(controls);
    auto* splitter = new QSplitter;
    splitter->addWidget(list_);
    splitter->addWidget(plot_);
    splitter->setStretchFactor(1, 1);
    splitter->setSizes({320, 600});
    layout->addWidget(splitter, 1);
    layout->addWidget(info_);

    connect(list_, &fv::ui::CurveList::picked, this, &Panel::listPicked);
    connect(list_, &fv::ui::CurveList::deleteRequested, this, &Panel::deleteSelected);
    connect(list_, &QTreeWidget::itemChanged, this, &Panel::listItemChanged);
    connect(list_, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem* item, int column) {
        if (column == 0 && !item->parent()) chooseColor();
    });
    connect(list_, &QWidget::customContextMenuRequested, this, [this](QPoint pos) {
        const int index = model_->selected();   // the right click selected what it is on
        QMenu menu(this);
        QAction* colour = menu.addAction(tr("Colour…"), this, &Panel::chooseColor);
        QAction* remove = menu.addAction(tr("Delete"), this, &Panel::deleteSelected);
        const QString name = index >= 0 ? model_->line(index)->name : QString();
        QAction* fft = menu.addAction(name.isEmpty() ? tr("FFT of Line") : tr("FFT of %1").arg(name), this,
                                      [this, name] { emit fftRequested(name); });
        QAction* separate = menu.addAction(tr("Make Separate Lines"), this, [this, index] { model_->separate(index); });
        separate->setToolTip(tr("Turn its copies on other layers and targets into lines of their own"));
        separate->setEnabled(index >= 0 && !model_->line(index)->copies.empty());
        colour->setEnabled(index >= 0);
        remove->setEnabled(index >= 0);
        fft->setEnabled(index >= 0);
        menu.addSeparator();
        const auto setAll = [this](bool image, bool on) {
            for (int i = 0; i < static_cast<int>(model_->lines().size()); ++i) {
                CutLine l = *model_->line(i);
                (image ? l.onImage : l.inPlot) = on;
                model_->set(i, l);
            }
        };
        const bool any = !model_->lines().empty();
        menu.addAction(tr("Show All on Image"), this, [setAll] { setAll(true, true); })->setEnabled(any);
        menu.addAction(tr("Hide All on Image"), this, [setAll] { setAll(true, false); })->setEnabled(any);
        menu.addAction(tr("Plot All"), this, [setAll] { setAll(false, true); })->setEnabled(any);
        menu.exec(list_->viewport()->mapToGlobal(pos));
    });
    connect(width_, &QSpinBox::valueChanged, this, [this](int w) {
        if (w % 2 == 0) {   // odd widths only: the band is centred on a pixel
            width_->setValue(w + 1);
            return;
        }
        editSelected([w](CutLine& l) { l.width = w; });
    });
    connect(reduce_, &QComboBox::currentIndexChanged, this, [this](int r) {
        editSelected([r](CutLine& l) { l.reduce = r == 1 ? fv::ProfileReduce::Median : fv::ProfileReduce::Mean; });
    });
    connect(alongBox_, &QComboBox::currentIndexChanged, this, [this](int i) { setAlong(i == 1 ? Along::Image : Along::Distance); });
    connect(everyLayer_, &QCheckBox::toggled, this, [this](bool on) {
        editSelected([on](CutLine& l) { l.everyLayer = on; });
    });
    connect(layerColors_, &QCheckBox::toggled, this, [this](bool on) {
        editSelected([on](CutLine& l) { l.layerColors = on; });
    });
    connect(targets_, &fv::ui::TargetPicker::pickedChanged, this, [this](const std::vector<QString>& targets) {
        editSelected([&](CutLine& l) { l.targets = targets; });
    });
    connect(delete_, &QToolButton::clicked, this, &Panel::deleteSelected);
    connect(clear_, &QToolButton::clicked, model_, &Model::clear);
    connect(copy_, &QToolButton::clicked, this, [this] { QApplication::clipboard()->setText(plot_->text('\t')); });
    connect(export_, &QToolButton::clicked, this, &Panel::exportRequested);
    connect(model_, &Model::changed, this, &Panel::rebuild);
    connect(model_, &Model::selectionChanged, this, &Panel::showSelected);
    connect(model_, &Model::copiesChanged, this, [this](bool relisted) {
        if (relisted) rebuild();
    });
    connect(model_, &Model::profilesChanged, this, &Panel::updatePlot);
    connect(model_, &Model::axesChanged, this, [this] {
        if (along_ != Along::Image) return;
        updatePlot();
        plot_->navigator()->reset();   // a zoom was to positions on the old ones
    });
    alongBox_->setCurrentIndex(QSettings().value(kAlongKey, false).toBool() ? 1 : 0);
    rebuild();
}

std::vector<fv::ui::PluginHost::ExportItem> Panel::exports() {
    if (!export_->isEnabled()) return {};
    return {{QStringLiteral("profiles"), tr("Profiles"), [this] { return plot_->table("profiles"); }, {}, {}, true,
             QStringLiteral("cutlines")}};
}

void Panel::rebuild() {
    {
        // In place: this also runs inside the list's own itemChanged signal.
        const QSignalBlocker blocker(list_);
        const auto& lines = model_->lines();
        const int n = static_cast<int>(lines.size());
        while (list_->topLevelItemCount() > n) delete list_->takeTopLevelItem(list_->topLevelItemCount() - 1);
        while (list_->topLevelItemCount() < n) {
            auto* item = new QTreeWidgetItem(list_);
            item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
        }
        for (int i = 0; i < n; ++i) {
            const CutLine& l = lines[static_cast<std::size_t>(i)];
            QTreeWidgetItem* item = list_->topLevelItem(i);
            item->setIcon(0, fv::ui::CurveList::swatch(l.color));
            item->setText(0, l.name);
            item->setCheckState(1, l.onImage ? Qt::Checked : Qt::Unchecked);
            item->setCheckState(2, l.inPlot ? Qt::Checked : Qt::Unchecked);
            QFont font = list_->font();
            font.setItalic(l.targets.empty());
            item->setFont(3, font);
            item->setText(3, fv::ui::TargetPicker::label(l.target, l.closed));
            item->setToolTip(3, item->text(3));
            const int copies = static_cast<int>(l.copies.size());
            const bool opened = item->childCount() == 0 && copies > 0;
            while (item->childCount() > copies) delete item->takeChild(item->childCount() - 1);
            while (item->childCount() < copies) {
                auto* child = new QTreeWidgetItem(item);
                child->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
            }
            for (int c = 0; c < copies; ++c) {
                const Copy& copy = l.copies[static_cast<std::size_t>(c)];
                QTreeWidgetItem* child = item->child(c);
                child->setIcon(0, fv::ui::CurveList::swatch(copy.color));
                child->setText(0, copy.name);
                child->setText(3, fv::ui::TargetPicker::label(copy.target, copy.closed));
                child->setToolTip(3, child->text(3));
                child->setData(0, Qt::UserRole, copy.key);
                child->setCheckState(2, l.unplotted.count(copy.key) > 0 ? Qt::Unchecked : Qt::Checked);
            }
            if (opened) item->setExpanded(true);
            item->setToolTip(0, l.layer.isEmpty() ? QString() : tr("Drawn on %1").arg(l.layer));
        }
        list_->setRootIsDecorated(std::any_of(lines.begin(), lines.end(), [](const CutLine& l) { return !l.copies.empty(); }));
    }
    showSelected();
}

int Panel::lineOf(const QTreeWidgetItem* item) const {
    if (!item) return -1;
    if (item->parent()) item = item->parent();
    return list_->indexOfTopLevelItem(const_cast<QTreeWidgetItem*>(item));
}

std::set<int> Panel::pickedLines() const {
    std::set<int> lines;
    for (const QTreeWidgetItem* item : list_->selectedItems()) lines.insert(lineOf(item));
    return lines;
}

void Panel::listPicked() {
    const std::set<int> lines = pickedLines();
    const int main = lineOf(list_->mainItem());
    if (lines == model_->selection() && main == model_->selected()) updatePlot();   // another copy of the same line
    else model_->select(lines, main);
}

void Panel::showSelected() {
    const int sel = model_->selected();
    const CutLine* l = model_->line(sel);
    {
        const QSignalBlocker b1(list_), b2(width_), b3(reduce_), b4(everyLayer_), b5(layerColors_);
        if (pickedLines() != model_->selection()) {   // otherwise a line's copies stay picked
            list_->setCurrentItem(sel >= 0 ? list_->topLevelItem(sel) : nullptr, 0, QItemSelectionModel::Clear);
            for (int i : model_->selection())
                if (QTreeWidgetItem* item = list_->topLevelItem(i)) item->setSelected(true);
        }
        everyLayer_->setChecked(l && l->everyLayer);
        layerColors_->setChecked(l && l->layerColors);
        if (l) {
            width_->setValue(l->width);
            reduce_->setCurrentIndex(l->reduce == fv::ProfileReduce::Median ? 1 : 0);
        }
    }
    width_->setEnabled(l);
    reduce_->setEnabled(l);
    targets_->setEnabled(l);
    targets_->setTargets(openTargets_, l ? l->targets : std::vector<QString>{});
    layerColors_->setEnabled(l && l->everyLayer);
    delete_->setEnabled(l);
    clear_->setEnabled(!model_->lines().empty());
    updatePlot();
}

void Panel::listItemChanged(QTreeWidgetItem* item, int column) {
    const int index = lineOf(item);
    const CutLine* l = model_->line(index);
    if (!l || column == 0) return;
    CutLine edited = *l;
    if (item->parent()) {   // a copy: only its curve can be left out
        const QString key = item->data(0, Qt::UserRole).toString();
        if (item->checkState(2) == Qt::Checked) edited.unplotted.erase(key);
        else edited.unplotted.insert(key);
        model_->set(index, edited);
        return;
    }
    (column == 1 ? edited.onImage : edited.inPlot) = item->checkState(column) == Qt::Checked;
    model_->set(index, edited);
}

void Panel::chooseColor() {
    const CutLine* l = model_->line(model_->selected());
    if (!l) return;
    const std::set<int> lines = model_->selection();
    const auto color = fv::ui::CurveList::askColor(this, l->color,
                                                   lines.size() == 1 ? tr("Colour of %1").arg(l->name) : tr("Colour of the Lines"));
    // The dialog ran an event loop: the lines may be others now.
    if (color && lines == model_->selection()) editSelected([&](CutLine& line) { line.color = *color; });
}

void Panel::editSelected(const std::function<void(CutLine&)>& change) {
    for (int i : std::set<int>(model_->selection())) {
        CutLine edited = *model_->line(i);
        change(edited);
        model_->set(i, edited);
    }
}

void Panel::deleteSelected() {
    std::set<int> lines;
    for (const QTreeWidgetItem* item : list_->selectedItems())
        if (!item->parent()) lines.insert(lineOf(item));
    std::vector<std::pair<int, QString>> copies;
    for (const QTreeWidgetItem* item : list_->selectedItems())
        if (item->parent() && lines.count(lineOf(item)) == 0)
            copies.emplace_back(lineOf(item), item->data(0, Qt::UserRole).toString());
    for (const auto& [index, key] : copies) {
        CutLine edited = *model_->line(index);
        edited.unplotted.insert(key);
        model_->set(index, edited);
    }
    if (!lines.empty()) model_->remove(lines);
}

bool Panel::standsOut(int line, int copy) const {
    const QTreeWidgetItem* row = list_->topLevelItem(line);
    if (!row) return false;
    const QTreeWidgetItem* child = copy < 0 ? nullptr : row->child(copy);
    return row->isSelected() || (child && child->isSelected());
}

void Panel::setOnScreen(bool on) {
    onScreen_ = on;
    greyLines();
}

void Panel::setTargets(std::vector<QString> open) {
    openTargets_ = std::move(open);
    const CutLine* l = model_->line(model_->selected());
    targets_->setTargets(openTargets_, l ? l->targets : std::vector<QString>{});
}

void Panel::greyLines() {
    std::set<Tool::Index> parts;
    const auto& lines = model_->lines();
    for (int i = 0; onScreen_ && fv::ui::SeriesPlot::greyOthers() && i < static_cast<int>(lines.size()); ++i)
        for (int c = -1; c < static_cast<int>(lines[static_cast<std::size_t>(i)].copies.size()); ++c)
            if (standsOut(i, c)) parts.emplace(i, c);
    tool_->setStandOut(parts.empty() ? std::nullopt : std::optional(std::move(parts)));   // none selected: none greyed
}

void Panel::updateEveryLayer() {
    const CutLine* l = model_->line(model_->selected());
    const bool alone = l && l->layers == 1;
    everyLayer_->setEnabled(l && (!alone || l->everyLayer));   // ticked, it can still be unticked
    everyLayer_->setToolTip(alone ? tr("There is only one visible layer, so no other to repeat the line on. If the file has "
                                       "more images, Image ▸ Show All HDUs as Mosaic (Ctrl+M) shows them together")
                                  : tr("Repeat the line on every other visible layer (amplifier or detector), at the same "
                                       "place counted from the first pixel read"));
}

void Panel::setAlong(Along along) {
    if (along == along_) return;
    along_ = along;
    QSettings().setValue(kAlongKey, along == Along::Image);
    tool_->setArrows(along == Along::Distance);   // otherwise the way it runs says nothing
    tool_->setMarkers({});
    updatePlot();
    plot_->navigator()->reset();   // a zoom was to positions of the other kind
}

void Panel::updatePlot() {
    const auto& lines = model_->lines();
    std::vector<fv::ui::PlotCurve> curves;
    bool plotted = false;
    QStringList axes;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        const CutLine& l = lines[i];
        const auto add = [&](const fv::Series& series, const QColor& color, bool shown, int copy) {
            curves.push_back({series, color, fv::ui::CurveStyle::Line, shown, 1.0});
            curves.back().smooth = true;
            curves.back().selected = standsOut(static_cast<int>(i), copy);
            plotted = plotted || (shown && series.size() > 0);
            const QString axis = QString::fromStdString(series.x.label());
            if (shown && !axes.contains(axis)) axes << axis;
        };
        add(profileSeries(l, nullptr, along_), l.color, l.inPlot, -1);
        for (std::size_t c = 0; c < l.copies.size(); ++c)
            add(profileSeries(l, &l.copies[c], along_), l.copies[c].color, l.inPlot && l.unplotted.count(l.copies[c].key) == 0,
                static_cast<int>(c));
    }
    if (axes.isEmpty()) axes << (along_ == Along::Image ? tr("x or y [px]") : tr("distance along line [px]"));
    plot_->setAxisTitle(QwtAxis::XBottom, axes.join(QStringLiteral(", ")));
    plot_->setCurves(std::move(curves));
    greyLines();
    updateEveryLayer();
    copy_->setEnabled(plotted);
    export_->setEnabled(plotted);

    const CutLine* l = model_->line(model_->selected());
    if (!l) {
        info_->setText(lines.empty() ? tr("Tools ▸ Draw Cut Line (L), then drag on the image; hold Ctrl for a "
                                          "horizontal or vertical line.")
                                     : tr("Click a line to select it."));
        return;
    }
    if (!l->error.isEmpty()) {
        info_->setText(tr("%1: %2").arg(l->name, l->error));
        return;
    }
    const QTreeWidgetItem* main = list_->mainItem();
    const QString picked = main && main->parent() ? main->data(0, Qt::UserRole).toString() : QString();
    const Copy* copy = nullptr;   // the one picked in the list
    for (const Copy& c : l->copies) {
        if (c.key == picked) copy = &c;
        if (!c.error.isEmpty()) {
            info_->setText(tr("%1: %2").arg(partName(*l, &c), c.error));
            return;
        }
    }
    const fv::LineProfile& profile = copy ? copy->profile : l->profile;
    const QPointF p0 = copy ? copy->p0 : l->p0, p1 = copy ? copy->p1 : l->p1;
    std::size_t valid = 0;
    for (std::uint32_t c : profile.count) valid += c > 0 ? 1 : 0;
    QString text = tr("%1: (%2, %3) → (%4, %5), length %6 px, %7 samples (%8 with data), width %9 px (%10)")
                       .arg(partName(*l, copy), QString::number(p0.x()), QString::number(p0.y()),
                            QString::number(p1.x()), QString::number(p1.y()),
                            QString::number(std::hypot(p1.x() - p0.x(), p1.y() - p0.y()), 'f', 1),
                            QString::number(profile.value.size()), QString::number(valid), QString::number(l->width),
                            reduceName(l->reduce));
    if (copy ? copy->closed : l->closed) text += tr("; its target is closed: this is its last profile");
    const auto repeated = std::count_if(l->copies.begin(), l->copies.end(), [&](const Copy& c) {
        return c.layer && (l->targets.empty() || c.target == l->target);
    });
    if (l->everyLayer && !copy && !l->closed) {   // why nothing came of it, before the rest
        if (repeated > 0) text += tr("; drawn on %1 and repeated on %2 more").arg(l->layer).arg(repeated);
        else if (l->layers == 1) text = tr("Not repeated: there is no other layer (Ctrl+M shows all HDUs as a mosaic). ") + text;
        else if (l->layer.isEmpty()) text = tr("Not repeated: the line is not on a layer. ") + text;
    }
    info_->setText(text);
}

bool Panel::eventFilter(QObject* watched, QEvent* event) {
    if (watched == plot_->canvas()) {
        if (event->type() == QEvent::MouseMove && static_cast<QMouseEvent*>(event)->buttons() == Qt::NoButton) {
            // Mark the point under the plot cursor on every line plotted that reaches it.
            const double at = plot_->invTransform(QwtAxis::XBottom, static_cast<QMouseEvent*>(event)->position().x());
            const auto along = [&](const CutLine& l, const Part& part, double len) {   // 0 at its start, 1 at its end
                if (along_ == Along::Distance) return std::max(0.0, at) / len;
                const bool x = alongX(part.p0, part.p1);
                const ImageAxes& axes = part.copy < 0 ? l.axes : l.copies[static_cast<std::size_t>(part.copy)].axes;
                const ImageAxis& axis = x ? axes.x : axes.y;
                const double from = axis.at(x ? part.p0.x() : part.p0.y()), to = axis.at(x ? part.p1.x() : part.p1.y());
                return (at - from) / (to - from);
            };
            std::vector<Tool::Marker> markers;
            const auto& lines = model_->lines();
            for (std::size_t i = 0; i < lines.size(); ++i) {
                const CutLine& l = lines[i];
                const double len = length(l);
                if (!l.inPlot || !l.onImage || len <= 0.0) continue;
                for (const Part& part : tool_->parts(l)) {
                    if (part.copy >= 0 && l.unplotted.count(l.copies[static_cast<std::size_t>(part.copy)].key) > 0) continue;
                    const double t = along(l, part, len);
                    if (t < 0.0 || t > 1.0) continue;
                    const bool grey = tool_->standOut() && tool_->standOut()->count({static_cast<int>(i), part.copy}) == 0;
                    markers.push_back(
                        {part.p0 + t * (part.p1 - part.p0), grey ? fv::ui::SeriesPlot::greyOnImage() : part.color});
                }
            }
            tool_->setMarkers(std::move(markers));
        } else if (event->type() == QEvent::Leave) {
            tool_->setMarkers({});
        }
    }
    return QWidget::eventFilter(watched, event);
}

// --- Plugin ----------------------------------------------------------------

namespace {

const QString kLinesKey = QStringLiteral("lines");

/// A line's geometry and settings, by the names of the Python API.
QJsonObject lineToJson(const CutLine& l) {
    QJsonObject o{{"name", l.name},
                  {"x0", l.p0.x()},
                  {"y0", l.p0.y()},
                  {"x1", l.p1.x()},
                  {"y1", l.p1.y()},
                  {"width", l.width},
                  {"reduce", reduceName(l.reduce)},
                  {"color", l.color.name()},
                  {"on_image", l.onImage},
                  {"in_plot", l.inPlot},
                  {"every_layer", l.everyLayer},
                  {"color_by_layer", l.layerColors}};
    if (!l.unplotted.empty()) o["unplotted"] = QJsonArray::fromStringList({l.unplotted.begin(), l.unplotted.end()});
    return o;
}

/// nullopt without two ends; other parts that are missing are as for a new line.
std::optional<CutLine> lineFromJson(const QJsonObject& o) {
    for (const char* key : {"x0", "y0", "x1", "y1"})
        if (!o.value(QLatin1String(key)).isDouble()) return std::nullopt;
    CutLine l;
    l.name = o.value("name").toString();
    l.p0 = snap({o.value("x0").toDouble(), o.value("y0").toDouble()});
    l.p1 = snap({o.value("x1").toDouble(), o.value("y1").toDouble()});
    // The nearest odd number.
    l.width = 2 * static_cast<int>(std::lround((std::clamp(o.value("width").toDouble(1.0), 1.0, 9999.0) - 1.0) / 2.0)) + 1;
    if (o.value("reduce").toString() == reduceName(fv::ProfileReduce::Median)) l.reduce = fv::ProfileReduce::Median;
    l.color = QColor(o.value("color").toString());   // invalid: one is chosen
    l.onImage = o.value("on_image").toBool(true);
    l.inPlot = o.value("in_plot").toBool(true);
    l.everyLayer = o.value("every_layer").toBool(false);
    l.layerColors = o.value("color_by_layer").toBool(false);
    for (const QJsonValue& key : o.value("unplotted").toArray()) l.unplotted.insert(key.toString());
    return l;
}

} // namespace

void Plugin::remember() {
    const fv::ui::PluginMemory memory = host_->memory(*this);
    if (recalling_ || !memory.available()) return;
    QJsonArray lines;
    for (const CutLine& l : model_.lines())
        if (l.targets.empty() || contains(l.targets, host_->shownTarget())) lines.append(lineToJson(l));
    if (lines == memory.value(kLinesKey).toArray()) return;
    if (lines.isEmpty()) memory.remove(kLinesKey);
    else memory.setValue(kLinesKey, lines);
}

void Plugin::recall() {
    const fv::ui::PluginMemory memory = host_->memory(*this);
    if (!memory.available() || !recalled_[host_->shownTarget()].insert(memory.entry()).second) return;
    if (!model_.lines().empty()) return;   // those drawn stay
    recalling_ = true;
    for (const QJsonValue& v : memory.value(kLinesKey).toArray())
        if (auto l = lineFromJson(v.toObject())) model_.add(std::move(*l));
    recalling_ = false;
}

void Plugin::initialize(fv::ui::PluginHost& host) {
    host_ = &host;
    model_.setParent(this);
    task_ = new fv::ui::LatestTask(this);
    tool_ = new Tool(&model_, this);
    host.addCanvasTool(tool_);
    connect(&host, &fv::ui::PluginHost::canvasClicked, tool_, &Tool::canvasClicked);

    action_ = new QAction(tr("Draw Cut &Line"), this);
    action_->setCheckable(true);
    action_->setObjectName(QStringLiteral("cutline.draw"));
    action_->setShortcut(QKeySequence(Qt::Key_L));
    action_->setToolTip(tr("Draw a cut line (L): drag on the image; hold Ctrl for horizontal or vertical"));
    connect(action_, &QAction::toggled, this, [this](bool on) {
        fv::ui::CanvasView* canvas = host_->canvas();
        if (on) canvas->setActiveTool(tool_);
        else if (canvas->activeTool() == tool_) canvas->setActiveTool(nullptr);
    });
    connect(tool_, &fv::ui::CanvasTool::activeChanged, action_, &QAction::setChecked);
    host.addToolAction(action_);

    auto* panel = new Panel(&model_, tool_);
    connect(panel, &Panel::fftRequested, this, [this](const QString& name) {
        if (!host_->requestSeries(QStringLiteral("cutline:") + name))
            QMessageBox::information(host_->window(), tr("FFT"), tr("The FFT plugin is not loaded."));
    });
    host_->addExports(QStringLiteral("cutline"), tr("Cut lines"), [panel] { return panel->exports(); });
    connect(panel, &Panel::exportRequested, this, [this, panel] { host_->openExport(panel, QStringLiteral("cutline")); });
    QDockWidget* dock = host.addDock(panel, tr("Cut Lines"), QStringLiteral("cutLineDock"), ui::PanelGroup::Regions);
    connect(dock, &QDockWidget::visibilityChanged, panel, &Panel::setOnScreen);
    // The panel's own shortcut, beside L for drawing (as Ctrl+R / Ctrl+Shift+R
    // pair Regions and ROIs; Ctrl+L is Layers).
    dock->toggleViewAction()->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_L));
    // Show the plot when a line is added; one being drawn, once it is
    // finished: the panel takes room from the image, which would move under
    // the mouse.
    connect(&model_, &Model::changed, this, [this, dock, count = std::size_t{0}]() mutable {
        if (model_.lines().size() > count && !recalling_ && !tool_->isDrawing() && !dock->isVisible()) dock->show();
        count = model_.lines().size();
    });
    connect(tool_, &Tool::lineDrawn, dock, [dock] {
        if (!dock->isVisible()) dock->show();
    });

    connect(&model_, &Model::changed, this, &Plugin::scheduleProfiles);
    connect(&model_, &Model::changed, this, &Plugin::remember);
    connect(&host, &fv::ui::PluginHost::shownEntryChanged, this, &Plugin::recall);
    const auto shown = [this] {
        tool_->setTarget(host_->shownTarget());
        scheduleProfiles();
    };
    connect(&host, &fv::ui::PluginHost::dataChanged, this, shown);
    connect(&host, &fv::ui::PluginHost::currentViewChanged, this, shown);
    connect(&host, &fv::ui::PluginHost::axesChanged, this, &Plugin::refreshAxes);
    connect(&host, &fv::ui::PluginHost::targetsChanged, this, [this, panel] {
        const std::vector<QString> open = host_->targets();
        std::erase_if(recalled_, [&](const auto& t) { return !contains(open, t.first); });   // closed: opened again, it is new
        panel->setTargets(open);
        targetsChanged();
    });
    connect(&host, &fv::ui::PluginHost::targetRenamed, this, [this](const QString& from, const QString& to) {
        if (auto node = recalled_.extract(from)) {
            node.key() = to;
            recalled_.insert(std::move(node));
        }
        model_.renameTarget(from, to);
        targetsChanged();
    });
    panel->setTargets(host.targets());
    tool_->setTarget(host.shownTarget());

    // The lines' settings alone, and more of them, for region files:
    // "here" says whether a line is measured on what is shown.
    host.addRemoteMethod("cutline", "lines", [this](const QJsonObject&) {
        QJsonArray lines;
        for (const CutLine& l : model_.lines()) {
            QJsonObject o = lineToJson(l);
            o["here"] = l.targets.empty() || contains(l.targets, host_->shownTarget());
            lines.append(o);
        }
        fv::remote::PluginResult result;
        result.json = fv::ui::jsonText(QJsonObject{{"lines", lines}});
        return result;
    });
    host.addRemoteMethod("cutline", "add", [this](const QJsonObject& params) {
        std::vector<CutLine> lines;
        for (const QJsonValue& v : params.value("lines").toArray()) {
            std::optional<CutLine> l = lineFromJson(v.toObject());
            if (!l)
                throw fv::remote::RemoteError(fv::remote::RemoteError::Code::BadRequest,
                                              "cutline: a line needs numbers x0, y0, x1 and y1");
            lines.push_back(std::move(*l));
        }
        QJsonArray names;
        for (CutLine& l : lines) {
            const auto& have = model_.lines();   // the same one again: a file read twice
            if (std::any_of(have.begin(), have.end(), [&](const CutLine& h) {
                    return h.name == l.name && h.p0 == l.p0 && h.p1 == l.p1 && h.width == l.width;
                }))
                continue;
            names.append(model_.line(model_.add(std::move(l)))->name);
        }
        fv::remote::PluginResult result;
        result.json = fv::ui::jsonText(QJsonObject{{"added", names}});
        return result;
    });

    // Python: viewer.call_plugin("cutline", "get") -> lines and their profiles.
    host.addRemoteMethod("cutline", "get", [this](const QJsonObject&) {
        ensureProfiles();
        fv::remote::PluginResult result;
        QJsonArray lines;
        for (const CutLine& l : model_.lines()) {
            QJsonArray copies;
            for (const Copy& c : l.copies) {
                const std::string n = QStringLiteral("%1.copy%2").arg(l.name, QString::number(copies.size())).toStdString();
                fv::ui::addArray(result, n + ".distance", c.profile.distance);
                fv::ui::addArray(result, n + ".value", c.profile.value);
                fv::ui::addArray(result, n + ".x", c.profile.x);
                fv::ui::addArray(result, n + ".y", c.profile.y);
                copies.append(QJsonObject{{"layer", c.layer ? c.name : c.under},
                                          {"target", c.target.isEmpty() ? l.target : c.target},
                                          {"closed", c.closed},
                                          {"x0", c.p0.x()},
                                          {"y0", c.p0.y()},
                                          {"x1", c.p1.x()},
                                          {"y1", c.p1.y()},
                                          {"in_plot", l.inPlot && l.unplotted.count(c.key) == 0}});
            }
            lines.append(QJsonObject{{"name", l.name},
                                     {"x0", l.p0.x()},
                                     {"y0", l.p0.y()},
                                     {"x1", l.p1.x()},
                                     {"y1", l.p1.y()},
                                     {"width", l.width},
                                     {"reduce", reduceName(l.reduce)},
                                     {"color", l.color.name()},
                                     {"on_image", l.onImage},
                                     {"in_plot", l.inPlot},
                                     {"every_layer", l.everyLayer},
                                     {"color_by_layer", l.layerColors},
                                     {"layer", l.layer},
                                     {"target", l.target},
                                     {"closed", l.closed},
                                     {"targets", QJsonArray::fromStringList({l.targets.begin(), l.targets.end()})},
                                     {"copies", copies}});
            const std::string n = l.name.toStdString();
            fv::ui::addArray(result, n + ".distance", l.profile.distance);
            fv::ui::addArray(result, n + ".value", l.profile.value);
            fv::ui::addArray(result, n + ".x", l.profile.x);
            fv::ui::addArray(result, n + ".y", l.profile.y);
        }
        const fv::ui::PluginHost& h = *host_;
        result.json = fv::ui::jsonText(QJsonObject{{"plane", static_cast<qint64>(h.plane())},
                                                   {"selected", model_.selected()},
                                                   {"lines", lines}});
        return result;
    });
}

void Plugin::scheduleProfiles() {
    if (profilesQueued_) return;
    profilesQueued_ = true;
    QTimer::singleShot(0, this, [this] {
        if (profilesQueued_) computeProfiles();
    });
}

void Plugin::ensureProfiles() {
    if (profilesQueued_ || task_->busy()) computeProfiles(true);
}

void Plugin::targetsChanged() {
    tool_->setTarget(host_->shownTarget());
    std::map<QString, QByteArray> now;
    for (const CutLine& l : model_.lines())
        for (const QString& t : l.targets) now[t] = host_->targetStamp(t);
    refreshAxes();   // set by hand, they change without the pixels
    if (now == stamps_) return;   // those that follow the view hear of it by dataChanged()
    scheduleProfiles();
}

void Plugin::placeCopies() {
    bool any = false, relisted = false;
    const QString shown = host_->shownTarget().isEmpty() ? host_->displayName() : host_->shownTarget();
    for (int i = 0; i < static_cast<int>(model_.lines().size()); ++i) {
        const CutLine l = *model_.line(i);
        any = any || !l.targets.empty() || l.everyLayer || !l.copies.empty() || l.target != shown;
        std::vector<Copy> copies;
        QString onLayer;
        std::size_t visible = 0;
        // Its copies on one target: the first's go with the line itself.
        const auto place = [&](const fv::Frame& frame, const QString& target, bool first, const QColor& color, std::size_t n) {
            const auto& layers = frame.layers();
            visible = std::max(visible, static_cast<std::size_t>(std::count_if(layers.begin(), layers.end(), [](const fv::Layer& x) {
                                   return x.visible && x.hasPixels();
                               })));
            std::optional<std::size_t> drawnOn;
            if (l.everyLayer) drawnOn = layerUnder(frame, l);
            if (drawnOn) (first ? onLayer : copies.back().under) = layerName(layers[*drawnOn], *drawnOn);
            for (std::size_t j = 0; drawnOn && j < layers.size(); ++j) {
                if (j == *drawnOn || !layers[j].visible || !layers[j].hasPixels()) continue;
                const fv::Affine2D to = fv::sameScanPlace(layers[*drawnOn], layers[j]);
                const auto moved = [&](QPointF p) {
                    const auto [x, y] = to.apply(p.x(), p.y());
                    return QPointF(x, y);
                };
                Copy c;
                c.target = target;
                c.layer = j;
                c.key = copyKey(QString::fromStdString(fv::turnKey(layers[j], j)), target);
                c.name = layerName(layers[j], j);
                c.p0 = moved(l.p0);
                c.p1 = moved(l.p1);
                c.color = l.layerColors ? fv::ui::CurveList::companionColor(l.color, n * layers.size() + j) : color;
                copies.push_back(std::move(c));
            }
        };
        if (l.targets.empty()) {
            place(host_->frame(), {}, true, l.color, 0);
            model_.setLayers(i, visible);
            relisted = model_.setPlaces(i, shown, false, onLayer, std::move(copies)) || relisted;
            continue;
        }
        bool closed = false;
        for (std::size_t n = 0; n < l.targets.size(); ++n) {
            const QString& target = l.targets[n];
            const auto view = host_->target(target);
            const QColor color = n == 0 ? l.color : fv::ui::CurveList::companionColor(l.color, n - 1);
            if (n > 0) {   // at the same pixels
                Copy c;
                c.target = target;
                c.key = copyKey({}, target);
                c.name = target;
                c.p0 = l.p0;
                c.p1 = l.p1;
                c.color = color;
                c.closed = !view;
                copies.push_back(std::move(c));
            }
            if (view) {
                place(view->frame, target, n == 0, color, n);
                continue;
            }
            if (n == 0) {
                closed = true;
                onLayer = l.layer;
            }
            for (const Copy& old : l.copies)   // on its layers, as they were
                if (old.target == target && old.layer) {
                    copies.push_back(old);
                    copies.back().closed = true;
                }
        }
        model_.setLayers(i, visible);
        relisted = model_.setPlaces(i, l.targets.front(), closed, onLayer, std::move(copies)) || relisted;
    }
    refreshAxes();
    if (any) emit model_.copiesChanged(relisted);
}

void Plugin::refreshAxes() {
    const bool wanted = host_->imageView()->worldAxes();   // View ▸ Axes
    const auto of = [wanted](const fv::FrameWorld& world) {   // as ImageView labels its canvas
        ImageAxes axes;
        const auto info = world.axes();
        if (!wanted || !world.axisAligned() || info.size() < 2) return axes;
        const fv::Affine2D map = *world.linearMap();
        axes.x = {{info[0].name, info[0].unit}, map.a, map.tx};
        axes.y = {{info[1].name, info[1].unit}, map.d, map.ty};
        return axes;
    };
    std::set<QString> targets;
    for (const CutLine& l : model_.lines()) targets.insert(l.targets.begin(), l.targets.end());
    if (!model_.lines().empty()) model_.setAxes({}, of(host_->imageView()->world()));
    for (const QString& name : targets)   // a closed one keeps its axes with its last profile
        if (const auto view = host_->target(name)) {
            const std::vector<fv::WorldLayer> layers = fv::worldLayers(view->frame);
            model_.setAxes(name, of(fv::resolveWorld(layers, view->world)));
        }
}

void Plugin::computeProfiles(bool wait) {
    profilesQueued_ = false;
    placeCopies();
    struct Source {
        fv::Frame frame;
        std::size_t plane = 0;
    };
    struct Line {
        QString name;
        QString target;   // empty: what the view shows
        QPointF p0, p1;
        int width;
        fv::ProfileReduce reduce;
        std::optional<std::size_t> layer;   // read on this one only
        QString copy;                       // its key; empty: the line itself
        std::optional<std::size_t> copyLayer;
    };
    struct Out {
        Line line;
        fv::LineProfile profile;
        QString error;
    };
    std::map<QString, Source> sources;   // those open
    sources[QString()] = {host_->frame(), host_->plane()};
    stamps_.clear();
    for (const CutLine& l : model_.lines())
        for (const QString& target : l.targets) {
            if (stamps_.count(target) > 0) continue;
            stamps_[target] = host_->targetStamp(target);
            if (auto view = host_->target(target)) sources[target] = {std::move(view->frame), view->plane};
        }
    std::vector<Line> lines;
    for (const CutLine& l : model_.lines()) {
        const auto add = [&](const QString& target, QPointF p0, QPointF p1, std::optional<std::size_t> layer, const QString& copy) {
            const auto source = sources.find(target);
            if (source == sources.end()) return;   // closed: the last profile stays
            // Repeated on every layer, each is one layer's, also where it runs off it.
            const auto own = !layer && l.everyLayer ? layerUnder(source->second.frame, l) : layer;
            lines.push_back({l.name, target, p0, p1, l.width, l.reduce, own, copy, layer});
        };
        add(l.targets.empty() ? QString() : l.targets.front(), l.p0, l.p1, std::nullopt, {});
        for (const Copy& c : l.copies) add(c.target, c.p0, c.p1, c.layer, c.key);
    }
    // Copies only: on a worker thread for a server's target.
    const auto sample = [lines, sources] {
        std::vector<Out> out;
        for (const Line& l : lines) {
            Out o{l, {}, {}};
            const Source& source = sources.at(l.target);
            fv::Frame frame = source.frame;
            if (l.layer)
                for (std::size_t i = 0; i < frame.layers().size(); ++i) frame.layers()[i].visible = i == *l.layer;
            if (!frame.empty()) {
                try {   // a target on a server: sampled there, and that can fail
                    o.profile = fv::lineProfile(frame, source.plane, l.p0.x(), l.p0.y(), l.p1.x(), l.p1.y(), l.width, l.reduce);
                } catch (const std::exception& e) {
                    o.error = QString::fromStdString(e.what());
                }
            }
            out.push_back(std::move(o));
        }
        return out;
    };
    const auto apply = [this](std::vector<Out> out) {
        // Lines may have been added, removed or kept to other targets meanwhile: match by name.
        for (Out& o : out)
            for (int i = 0; i < static_cast<int>(model_.lines().size()); ++i) {
                const CutLine& l = *model_.line(i);
                if (l.name != o.line.name) continue;
                if (!o.line.copy.isEmpty()) model_.setCopyProfile(i, o.line.copy, o.line.copyLayer, std::move(o.profile), std::move(o.error));
                else if (o.line.target == (l.targets.empty() ? QString() : l.targets.front()))
                    model_.setProfile(i, std::move(o.profile), std::move(o.error));
                break;
            }
        emit model_.profilesChanged();
        publishSeries();
    };
    const bool remote = std::any_of(lines.begin(), lines.end(), [&](const Line& l) {
        return fv::frameServer(sources.at(l.target).frame) != nullptr;
    });
    if (!wait && remote) {
        task_->run([sample, apply]() -> std::function<void()> {
            return [apply, out = sample()]() mutable { apply(std::move(out)); };
        });
        return;
    }
    task_->cancel();
    apply(sample());
}

void Plugin::publishSeries() {
    std::vector<QString> ids;
    for (const CutLine& l : model_.lines()) {
        const QString id = QStringLiteral("cutline:") + l.name;
        ids.push_back(id);
        const QString name = l.name;
        host_->addSeries(id, tr("Cut line %1").arg(name), tr("Cut lines"), [this, name] {
            ensureProfiles();
            for (const CutLine& line : model_.lines())
                if (line.name == name) return profileSeries(line);
            return fv::Series{};
        });
        for (const Copy& c : l.copies) {
            const QString copyId = id + ':' + c.key;
            if (std::find(ids.begin(), ids.end(), copyId) != ids.end()) continue;   // layers of one name
            ids.push_back(copyId);
            host_->addSeries(copyId, tr("Cut line %1").arg(partName(l, &c)), tr("Cut lines"), [this, name, key = c.key] {
                ensureProfiles();
                for (const CutLine& line : model_.lines())
                    if (line.name == name)
                        for (const Copy& copy : line.copies)
                            if (copy.key == key) return profileSeries(line, &copy);
                return fv::Series{};
            });
        }
    }
    for (const QString& old : seriesIds_)
        if (std::find(ids.begin(), ids.end(), old) == ids.end()) host_->removeSeries(old);
    seriesIds_ = std::move(ids);
}

} // namespace fv::plugins::cutline
