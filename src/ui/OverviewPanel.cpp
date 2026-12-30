#include "fv/ui/OverviewPanel.h"

#include "fv/ui/CanvasView.h"
#include "fv/ui/ImageView.h"
#include "fv/ui/plugin/CanvasTool.h"

#include <QMouseEvent>
#include <QPainter>
#include <QPen>
#include <QTimer>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <qwt_scale_map.h>

#include <algorithm>
#include <cmath>

namespace fv::ui {

namespace {
constexpr double kWheelStep = 0.85;   // as on the canvas
constexpr double kMinOutline = 6.0;   // on screen, so a small area can still be seen
} // namespace

/// The area the followed view shows.
class OverviewPanel::Outline : public CanvasTool {
public:
    explicit Outline(const OverviewPanel* panel) : panel_(panel) {}
    void draw(QPainter* painter, const QwtScaleMap& xMap, const QwtScaleMap& yMap) const override {
        if (!panel_->view_ || panel_->view_->frame().empty()) return;
        const QRectF shown = panel_->view_->canvas()->viewRect();
        QRectF r = QRectF(QPointF(xMap.transform(shown.left()), yMap.transform(shown.top())),
                          QPointF(xMap.transform(shown.right()), yMap.transform(shown.bottom())))
                       .normalized();
        const double w = std::max(kMinOutline, r.width()), h = std::max(kMinOutline, r.height());
        r = QRectF(r.center() - QPointF(w, h) / 2.0, QSizeF(w, h));
        painter->setBrush(Qt::NoBrush);
        painter->setPen(QPen(QColor(0, 0, 0, 160), 3));   // a halo, so it shows on any colour
        painter->drawRect(r);
        painter->setPen(QPen(QColor(0, 220, 255), 1));
        painter->drawRect(r);
    }

private:
    const OverviewPanel* panel_;
};

OverviewPanel::OverviewPanel(QWidget* parent)
    : QWidget(parent), canvas_(new CanvasView(this)), outline_(new Outline(this)) {
    canvas_->setAxisVisible(QwtAxis::XBottom, false);
    canvas_->setAxisVisible(QwtAxis::YLeft, false);
    canvas_->setMinimumSize(200, 150);   // a dock opens as narrow as it may be
    canvas_->addOverlay(outline_);
    canvas_->canvas()->setFocusPolicy(Qt::NoFocus);
    canvas_->canvas()->setCursor(Qt::ArrowCursor);
    // After the canvas's own, so this one sees the events first.
    canvas_->canvas()->installEventFilter(this);
    setToolTip(tr("The whole image, with the visible area outlined: drag it to pan, click elsewhere to go there, "
                  "wheel to zoom, double-click to fit"));
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(canvas_);
}

void OverviewPanel::setView(ImageView* view) {
    if (view == view_) return;
    if (view_) {
        disconnect(view_, nullptr, this, nullptr);
        disconnect(view_->canvas(), nullptr, this, nullptr);
    }
    view_ = view;
    dragging_ = false;
    if (view_) {
        connect(view_, &ImageView::displayChanged, this, &OverviewPanel::refresh);
        connect(view_, &ImageView::dataChanged, this, &OverviewPanel::refresh);   // emptied, too
        connect(view_->canvas(), &CanvasView::viewChanged, this, [this] {
            if (isVisible()) canvas_->updateOverlay();
        });
        connect(view_, &QObject::destroyed, this, [this] {
            view_.clear();   // not null yet: a widget says so early in its destructor
            refresh();
        });
    }
    refresh();
}

void OverviewPanel::refresh() {
    if (!isVisible()) return;   // showEvent() catches up
    if (!view_) {
        canvas_->clearImage();
        return;
    }
    canvas_->setCanvasBackground(view_->canvas()->canvasBackground());
    canvas_->setLayers(view_->canvas()->layers(), /*resetView=*/true);
}

void OverviewPanel::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    refresh();
}

void OverviewPanel::moveViewTo(QPointF centre) {
    QRectF r = view_->canvas()->viewRect();
    r.moveCenter(centre);
    view_->canvas()->setViewRect(r);
}

bool OverviewPanel::eventFilter(QObject* watched, QEvent* event) {
    if (watched != canvas_->canvas()) return QWidget::eventFilter(watched, event);
    const bool usable = view_ && !view_->frame().empty();
    switch (event->type()) {
    case QEvent::Resize:
        // It always shows everything: once the canvas has had the event, as
        // it keeps its own scale then.
        QTimer::singleShot(0, canvas_, &CanvasView::zoomToFit);
        return false;
    case QEvent::MouseButtonPress: {
        const auto* mouse = static_cast<QMouseEvent*>(event);
        if (!usable || mouse->button() != Qt::LeftButton) return true;
        const QPointF at = outline_->toFrame(mouse->position());
        if (!view_->canvas()->viewRect().contains(at)) moveViewTo(at);
        grab_ = at - view_->canvas()->viewRect().center();
        dragging_ = true;
        return true;
    }
    case QEvent::MouseMove:
        if (dragging_ && usable) moveViewTo(outline_->toFrame(static_cast<QMouseEvent*>(event)->position()) - grab_);
        return true;
    case QEvent::MouseButtonRelease:
        if (static_cast<QMouseEvent*>(event)->button() == Qt::LeftButton) dragging_ = false;
        return true;
    case QEvent::MouseButtonDblClick:
        if (usable && static_cast<QMouseEvent*>(event)->button() == Qt::LeftButton) view_->canvas()->zoomToFit();
        return true;
    case QEvent::Wheel: {
        const double notches = static_cast<QWheelEvent*>(event)->angleDelta().y() / 120.0;
        if (usable && notches != 0.0) {
            QRectF r = view_->canvas()->viewRect();
            const QPointF centre = r.center();
            r.setSize(r.size() * std::pow(kWheelStep, notches));
            r.moveCenter(centre);
            view_->canvas()->setViewRect(r);
        }
        return true;
    }
    default: return QWidget::eventFilter(watched, event);
    }
}

} // namespace fv::ui
