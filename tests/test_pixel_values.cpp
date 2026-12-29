// The pixels' values written on the image (CanvasView::setPixelValues): their
// text, when they and the lines between pixels appear, and which pixel gets
// which. Drawn through renderExport(), whose zoom is exact. Offscreen.

#include "testing.h"

#include "fv/core/ImageDocument.h"
#include "fv/core/ImagePlane.h"
#include "fv/core/Pyramid.h"
#include "fv/ui/CanvasView.h"
#include "fv/ui/PixelValuesItem.h"

#include <QApplication>
#include <QByteArray>
#include <QFont>
#include <QImage>
#include <QPainter>

#include <cmath>
#include <cstdlib>
#include <functional>
#include <limits>
#include <memory>
#include <vector>

using namespace fv;
using ui::CanvasLayer;
using ui::CanvasView;
using ui::pixelValueText;

namespace {

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

/// A layer whose pixels are all one grey (levels far from the values), so
/// that what is drawn on them is all that differs.
CanvasLayer layer(std::size_t w, std::size_t h, const std::function<double(std::size_t, std::size_t)>& value,
                  bool dark = true, QTransform toFrame = {}) {
    dip::Image img({w, h}, 1, dip::DT_DFLOAT);
    for (std::size_t y = 0; y < h; ++y)
        for (std::size_t x = 0; x < w; ++x) img.At(x, y) = value(x, y);
    auto document = std::make_shared<ImageDocument>(img);
    CanvasLayer l;
    l.source = std::make_shared<const Pyramid>(planeView(*document), document);
    l.settings.levels = dark ? Levels{1e20, 2e20} : Levels{-2e20, -1e20};
    l.settings.invalidColor = dark ? 0xff000000u : 0xffffffffu;
    l.toFrame = toFrame;
    return l;
}

/// `area` of the frame at `cell` file pixels per frame unit.
QImage render(const CanvasView& canvas, QRectF area, double cell, bool overlays = true) {
    QImage image((area.size() * cell).toSize(), QImage::Format_ARGB32);
    image.fill(Qt::red);
    QPainter painter(&image);
    CanvasView::ExportOptions options;
    options.area = area;
    options.overlays = overlays;
    options.scaleOverlays = false;
    FV_CHECK(canvas.renderExport(painter, QRectF(QPointF(0, 0), image.size()), options, [](int, int) { return true; }));
    return image;
}

QRectF pixels(double x0, double y0, double w, double h) { return {x0 - 0.5, y0 - 0.5, w, h}; }

/// Frame pixel (column, row) of a picture of `rows` rows, without its edges.
QImage inside(const QImage& image, int column, int row, int rows, int cell) {
    return image.copy(column * cell + 2, (rows - 1 - row) * cell + 2, cell - 4, cell - 4);
}

/// The number of pixels clearly unlike the background.
int ink(const QImage& image, QRgb background) {
    int n = 0;
    for (int y = 0; y < image.height(); ++y)
        for (int x = 0; x < image.width(); ++x) n += std::abs(qGreen(image.pixel(x, y)) - qGreen(background)) > 128;
    return n;
}

constexpr QRgb kBlack = 0xff000000, kWhite = 0xffffffff;

} // namespace

int main(int argc, char** argv) {
#ifdef Q_OS_WIN
    // Offscreen, Qt has no fonts on Windows unless told where they are, and draws
    // every character as the same box.
    if (!qEnvironmentVariableIsSet("QT_QPA_FONTDIR"))
        qputenv("QT_QPA_FONTDIR", qgetenv("SystemRoot") + "/Fonts");
    QApplication app(argc, argv);
    QApplication::setFont(QFont(QStringLiteral("Arial"), 9));
#else
    QApplication app(argc, argv);
#endif

    fv::test::run("text", [] {
        const double inf = std::numeric_limits<double>::infinity();
        FV_CHECK(pixelValueText(0.0, 3) == "0" && pixelValueText(-0.0, 3) == "0");
        FV_CHECK(pixelValueText(65535.0, 3) == "65535" && pixelValueText(-4294967296.0, 3) == "-4294967296");   // in full
        FV_CHECK(pixelValueText(1.5, 3) == "1.50" && pixelValueText(-0.012345, 3) == "-0.0123");
        FV_CHECK(pixelValueText(1234.567, 7) == "1234.567" && pixelValueText(1234.567, 5) == "1234.6");
        FV_CHECK(pixelValueText(12345.6, 3) == "12346");   // never "12300"
        FV_CHECK(pixelValueText(1.234e-5, 3) == "1.23e-5" && pixelValueText(12345678.5, 3) == "1.23e7");
        FV_CHECK(pixelValueText(3e20, 3) == "3.00e20");
        FV_CHECK(pixelValueText(std::nullopt, 3) == "–" && pixelValueText(kNaN, 3) == "–" && pixelValueText(inf, 3) == "–");
    });

    fv::test::run("when they appear", [] {
        CanvasView canvas;
        canvas.resize(400, 400);
        canvas.setLayers({layer(4, 4, [](auto, auto) { return 65535.0; })}, true);
        const QRectF all = pixels(0, 0, 4, 4);
        const auto cellInk = [&](double cell) { return ink(inside(render(canvas, all, cell), 1, 1, 4, int(cell)), kBlack); };
        FV_CHECK(!canvas.pixelValues() && cellInk(60) == 0);
        const QImage plain = render(canvas, all, 60), small = render(canvas, all, 19);
        FV_CHECK(ink(plain, kBlack) == 0);

        canvas.setPixelValues(true);
        FV_CHECK(canvas.pixelValues() && cellInk(60) > 20);
        FV_CHECK(render(canvas, all, 19) == small);   // too small for either
        const QImage lines = render(canvas, all, 21);   // room for lines, not for "65535"
        FV_CHECK(cellInk(21) == 0 && lines != render(canvas, all, 21, false));
        for (const int column : {1, 2, 3}) {   // between the pixels
            const auto lit = [&](int x) { return qGreen(lines.pixel(x, 50)) > 30; };
            FV_CHECK(lit(column * 21 - 1) || lit(column * 21));
            FV_CHECK(!lit(column * 21 + 10));
        }
        FV_CHECK(render(canvas, all, 60, false) == plain);   // an export without overlays
        canvas.setPixelValues(false);
        FV_CHECK(render(canvas, all, 60) == plain);

        // A number that does not fit is not cut: none is drawn, in any pixel.
        canvas.setPixelValues(true);
        canvas.setLayers({layer(4, 4, [](auto x, auto y) { return x == 3 && y == 3 ? 123456789012.0 : 7.0; })}, true);
        FV_CHECK(cellInk(40) == 0 && cellInk(120) > 5);
        FV_CHECK(ink(inside(render(canvas, pixels(0, 0, 2, 2), 40), 1, 1, 2, 40), kBlack) > 5);   // it is out of view
    });

    fv::test::run("each pixel has its own", [] {
        CanvasView canvas;
        canvas.resize(400, 400);
        canvas.setPixelValues(true);
        const auto value = [](std::size_t x, std::size_t y) { return x == 2 && y == 0 ? kNaN : double(x + 10 * y); };
        // One picture of each value, from an image of nothing else.
        const auto number = [&](double v) {
            canvas.setLayers({layer(1, 1, [v](auto, auto) { return v; })}, true);
            return inside(render(canvas, pixels(0, 0, 1, 1), 50), 0, 0, 1, 50);
        };
        const QImage one = number(1), two = number(2), ten = number(10), twelve = number(12), none = number(kNaN);
        FV_CHECK(one != two && ten != twelve && one != none && ink(none, kBlack) > 3);

        canvas.setLayers({layer(3, 2, value)}, true);
        QImage image = render(canvas, pixels(0, 0, 3, 2), 50);
        FV_CHECK(inside(image, 1, 0, 2, 50) == one && inside(image, 2, 0, 2, 50) == none);
        FV_CHECK(inside(image, 0, 1, 2, 50) == ten && inside(image, 2, 1, 2, 50) == twelve);

        // Turned: x to the left, y down; the numbers go along, and stay upright.
        canvas.setLayers({layer(3, 2, value, true, QTransform(-1, 0, 0, -1, 2, 1))}, true);
        image = render(canvas, pixels(0, 0, 3, 2), 50);
        FV_CHECK(inside(image, 1, 1, 2, 50) == one && inside(image, 0, 0, 2, 50) == twelve);
        canvas.setLayers({layer(3, 2, value, true, QTransform(0, 1, -1, 0, 1, 0))}, true);   // (x, y) to (1 - y, x)
        image = render(canvas, pixels(0, 0, 2, 3), 50);
        FV_CHECK(inside(image, 1, 1, 3, 50) == one && inside(image, 0, 2, 3, 50) == twelve);

        // On a light pixel in black, in the same places.
        canvas.setLayers({layer(3, 2, value, false)}, true);
        image = render(canvas, pixels(0, 0, 3, 2), 50);
        FV_CHECK(ink(inside(image, 0, 1, 2, 50), kWhite) > 5 && ink(inside(image, 0, 1, 2, 50), kBlack) > 1500);

        // Across the edge of a tile.
        constexpr double T = double(TileSource::kTileSize);
        canvas.setLayers({layer(TileSource::kTileSize + 2, 1, [](auto x, auto) { return x == TileSource::kTileSize ? 2.0 : 1.0; })},
                         true);
        image = render(canvas, pixels(T - 1, 0, 3, 1), 50);
        FV_CHECK(inside(image, 0, 0, 1, 50) == one && inside(image, 1, 0, 1, 50) == two && inside(image, 2, 0, 1, 50) == one);
    });

    fv::test::run("layers over one another", [] {
        CanvasView canvas;
        canvas.resize(400, 400);
        canvas.setPixelValues(true);
        const auto low = [] { return layer(2, 1, [](auto, auto) { return 8.0; }); };
        const auto top = [] { return layer(1, 1, [](auto, auto) { return 1.0; }); };   // over the first pixel
        const QRectF both = pixels(0, 0, 2, 1);
        canvas.setLayers({top()}, true);
        const QImage one = inside(render(canvas, both, 50), 0, 0, 1, 50);
        canvas.setLayers({low()}, true);
        const QImage eight = inside(render(canvas, both, 50), 1, 0, 1, 50);
        canvas.setLayers({low(), top()}, true);
        QImage image = render(canvas, both, 50);
        FV_CHECK(one != eight && inside(image, 0, 0, 1, 50) == one && inside(image, 1, 0, 1, 50) == eight);
        CanvasLayer hidden = top();
        hidden.visible = false;
        canvas.setLayers({low(), hidden}, true);
        FV_CHECK(inside(render(canvas, both, 50), 0, 0, 1, 50) == eight);
        CanvasLayer cut = low();   // only its second pixel shown
        cut.clip = QRectF(0.5, -0.5, 1, 1);
        canvas.setLayers({cut}, true);
        image = render(canvas, both, 50);
        FV_CHECK(ink(inside(image, 0, 0, 1, 50), kBlack) == 0 && inside(image, 1, 0, 1, 50) == eight);
    });

    return fv::test::report();
}
