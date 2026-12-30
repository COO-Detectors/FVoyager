// The overview panel: the whole image of the view it follows, the visible
// area outlined, and the view moved and zoomed from it. Offscreen.

#include "testing.h"

#include "fv/core/ImageDocument.h"
#include "fv/ui/CanvasView.h"
#include "fv/ui/ImageView.h"
#include "fv/ui/OverviewPanel.h"

#include <QApplication>
#include <QElapsedTimer>
#include <QImage>
#include <QMouseEvent>
#include <QThread>
#include <QWheelEvent>

#include <cmath>
#include <functional>
#include <memory>

using namespace fv;
using ui::CanvasView;
using ui::ImageView;
using ui::OverviewPanel;

namespace {

constexpr int kW = 800, kH = 400;

/// Dark, with a bright quarter at the low x, low y corner.
std::shared_ptr<ImageDocument> image(int w = kW, int h = kH) {
    dip::Image img({dip::uint(w), dip::uint(h)}, 1, dip::DT_SFLOAT);
    img.Fill(0);
    img.At(dip::Range(0, w / 2 - 1), dip::Range(0, h / 2 - 1)).Fill(100);
    return std::make_shared<ImageDocument>(img);
}

bool waitFor(const std::function<bool()>& done) {
    QElapsedTimer t;
    t.start();
    while (!done()) {
        if (t.elapsed() > 5000) return false;
        QApplication::processEvents();
        QThread::msleep(2);
    }
    return true;
}

void settle() {
    for (int i = 0; i < 5; ++i) QApplication::processEvents();
}

struct Fixture {
    ImageView view;
    OverviewPanel panel;
    Fixture() {
        view.resize(900, 600);
        view.show();
        view.setDocument(image());
        view.setLevels({0, 100});
        panel.resize(240, 200);
        panel.setView(&view);
        panel.show();
        settle();
    }
    CanvasView& main() { return *view.canvas(); }
    QWidget* small() { return panel.canvas()->canvas(); }
    /// Where a frame position is on the small canvas.
    QPointF at(double x, double y) {
        return {panel.canvas()->transform(QwtAxis::XBottom, x), panel.canvas()->transform(QwtAxis::YLeft, y)};
    }
    void mouse(QEvent::Type type, QPointF pos, Qt::MouseButton button, Qt::MouseButtons buttons) {
        QMouseEvent e(type, pos, small()->mapToGlobal(pos), button, buttons, Qt::NoModifier);
        QApplication::sendEvent(small(), &e);
    }
    void press(QPointF p) { mouse(QEvent::MouseButtonPress, p, Qt::LeftButton, Qt::LeftButton); }
    void move(QPointF p) { mouse(QEvent::MouseMove, p, Qt::NoButton, Qt::LeftButton); }
    void release(QPointF p) { mouse(QEvent::MouseButtonRelease, p, Qt::LeftButton, Qt::NoButton); }
    void wheel(int notches) {
        const QPointF p = at(10, 10);
        QWheelEvent e(p, small()->mapToGlobal(p), {}, {0, 120 * notches}, Qt::NoButton, Qt::NoModifier,
                      Qt::NoScrollPhase, false);
        QApplication::sendEvent(small(), &e);
    }
    QColor colour(double x, double y) { return small()->grab().toImage().pixelColor(at(x, y).toPoint()); }
    void zoomTo(QPointF centre, double width) {
        QRectF r = main().viewRect();
        r.setSize(r.size() * (width / r.width()));
        r.moveCenter(centre);
        main().setViewRect(r);
        settle();
    }
};

bool near(QPointF a, QPointF b, double by = 1e-6) { return std::hypot(a.x() - b.x(), a.y() - b.y()) <= by; }

} // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);

    fv::test::run("shows the whole image, as the view does", [] {
        Fixture f;
        f.zoomTo({600, 300}, 100);
        const QRectF all = f.panel.canvas()->viewRect();
        FV_CHECK(all.left() <= 0 && all.right() >= kW - 1 && all.top() <= 0 && all.bottom() >= kH - 1);
        FV_CHECK(waitFor([&] { return f.colour(200, 100).lightness() > 200; }));
        FV_CHECK(f.colour(200, 300).lightness() < 50 && f.colour(700, 100).lightness() < 50);
        // Levels, orientation and another size of the panel.
        f.view.setLevels({0, 1000});
        FV_CHECK(waitFor([&] { return f.colour(200, 100).lightness() < 80; }));
        f.view.setLevels({0, 100});
        f.view.orientLayers({0}, Orientation::FlipHorizontal);
        FV_CHECK(waitFor([&] { return f.colour(600, 100).lightness() > 200 && f.colour(200, 100).lightness() < 50; }));
        for (const QSize size : {QSize(300, 500), QSize(900, 500), QSize(400, 300), QSize(700, 600)}) {
            f.panel.resize(size);
            settle();
            const QRectF r = f.panel.canvas()->viewRect();
            FV_CHECK(r.left() <= 0 && r.right() >= kW - 1 && r.top() <= 0 && r.bottom() >= kH - 1);
            FV_CHECK(r.width() < 1.1 * kW || r.height() < 1.1 * kH);   // and no smaller than need be
        }
    });

    fv::test::run("outlines the visible area", [] {
        Fixture f;
        f.zoomTo({600, 300}, 200);
        const QRectF seen = f.main().viewRect();
        const auto outlined = [&](double x, double y) {   // cyan within 2 pixels
            const QImage image = f.small()->grab().toImage();
            const QPoint p = f.at(x, y).toPoint();
            for (int dy = -2; dy <= 2; ++dy)
                for (int dx = -2; dx <= 2; ++dx) {
                    const QColor c = image.pixelColor(p + QPoint(dx, dy));
                    if (c.blue() > 200 && c.green() > 180 && c.red() < 60) return true;
                }
            return false;
        };
        FV_CHECK(outlined(seen.left(), 300) && outlined(seen.right(), 300));
        FV_CHECK(outlined(600, seen.top()) && outlined(600, seen.bottom()));
        FV_CHECK(!outlined(600, 300) && !outlined(300, 300));
        f.zoomTo({300, 300}, 200);   // it follows
        FV_CHECK(outlined(f.main().viewRect().left(), 300) && !outlined(seen.right(), 300));
    });

    fv::test::run("moves and zooms the view", [] {
        Fixture f;
        f.zoomTo({600, 300}, 200);
        const QSizeF size = f.main().viewRect().size();
        const auto centre = [&] { return f.main().viewRect().center(); };
        const double px = 1.0 / std::abs(f.at(1, 0).x() - f.at(0, 0).x());   // of the overview, in the frame
        const double py = 1.0 / std::abs(f.at(0, 1).y() - f.at(0, 0).y());
        // Inside the outline: dragged from where it was taken.
        const QPointF from = f.at(620, 310), to = from + QPointF(-40, 20);
        f.press(from);
        FV_CHECK(near(centre(), {600, 300}));
        f.move(to);
        FV_CHECK(near(centre(), {600 - 40 * px, 300 - 20 * py}, 1e-3));
        f.release(to);
        const QPointF left = centre();
        f.move(from);   // no longer held
        FV_CHECK(near(centre(), left));
        // Outside it: there at once.
        f.press(f.at(100, 350));
        FV_CHECK(near(centre(), {100, 350}, 1e-3));
        f.release(f.at(100, 350));
        FV_CHECK(std::abs(f.main().viewRect().width() - size.width()) < 1e-6);
        // The wheel keeps the centre; a double-click fits; the overview stays whole.
        const QRectF all = f.panel.canvas()->viewRect();
        f.wheel(1);
        FV_CHECK(near(centre(), {100, 350}, 1e-3) && f.main().viewRect().width() < size.width() * 0.9);
        f.wheel(-2);
        FV_CHECK(f.main().viewRect().width() > size.width() * 1.1);
        f.mouse(QEvent::MouseButtonDblClick, f.at(100, 350), Qt::LeftButton, Qt::LeftButton);
        FV_CHECK(f.main().viewRect().width() > 0.95 * kW && near(centre(), {(kW - 1) / 2.0, (kH - 1) / 2.0}, 1e-3));
        FV_CHECK(f.panel.canvas()->viewRect() == all);
    });

    fv::test::run("another view, none, and hidden", [] {
        Fixture f;
        {
            ImageView other;
            other.resize(300, 300);
            other.show();
            other.setDocument(image(50, 50));
            f.panel.setView(&other);
            settle();
            FV_CHECK(f.panel.canvas()->viewRect().width() < 200);
            f.view.setLevels({0, 50});   // the first view no longer counts
            settle();
            FV_CHECK(f.panel.canvas()->viewRect().width() < 200);
        }
        settle();
        FV_CHECK(f.panel.view() == nullptr && f.panel.canvas()->layers().empty());
        f.press({20, 20});   // nothing to move
        f.release({20, 20});
        f.panel.hide();
        f.panel.setView(&f.view);
        FV_CHECK(f.panel.canvas()->layers().empty());   // no work while hidden
        f.panel.show();
        settle();
        FV_CHECK(f.panel.canvas()->layers().size() == 1);
        f.view.setFrame(Frame{});
        settle();
        FV_CHECK(f.panel.canvas()->layers().empty());
    });

    return fv::test::report();
}
