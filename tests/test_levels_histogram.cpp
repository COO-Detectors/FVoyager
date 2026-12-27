// The histogram beside the colour bar (HistogramLUTWidget): its value axis
// scales itself to the pixels and the levels, in a real ImageView.
#include "testing.h"

#include "fv/core/Frame.h"
#include "fv/core/ImageDocument.h"
#include "fv/ui/HistogramLUTWidget.h"
#include "fv/ui/ImageView.h"

#include <QApplication>
#include <QElapsedTimer>
#include <QSettings>
#include <QTemporaryDir>

#include <cmath>
#include <memory>
#include <utility>

using namespace fv;

namespace {

void settle(int ms = 30) {
    QElapsedTimer t;
    t.start();
    do QApplication::processEvents(QEventLoop::AllEvents, 5);
    while (t.elapsed() < ms);
}

/// 100 x 100 pixels spread evenly from `low` to `high`, a few of them at `hot`.
Frame image(double low, double high, double hot) {
    dip::Image img({100, 100}, 1, dip::DT_SFLOAT);
    auto* p = static_cast<float*>(img.Origin());
    for (int i = 0; i < 10000; ++i) p[i] = static_cast<float>(low + (high - low) * i / 9999.0);
    for (int i = 0; i < 5; ++i) p[i * 1000 + 500] = static_cast<float>(hot);
    Frame frame;
    Layer layer;
    layer.document = std::make_shared<ImageDocument>(img);
    frame.layers().push_back(layer);
    return frame;
}

struct Fixture {
    ui::ImageView view;
    ui::HistogramLUTWidget* lut = nullptr;
    Fixture() {
        view.resize(900, 600);
        view.show();
        lut = view.findChild<ui::HistogramLUTWidget*>();
        FV_CHECK(lut != nullptr);
    }
    std::pair<double, double> shown() {
        settle();
        const auto r = lut->zoomRange();
        FV_CHECK(r.has_value());
        return r.value_or(std::pair{0.0, 0.0});
    }
};

bool near(std::pair<double, double> r, double low, double high, double tolerance) {
    return std::abs(r.first - low) < tolerance && std::abs(r.second - high) < tolerance;
}

void testHotPixels() {
    Fixture f;
    f.view.setFrame(image(100, 200, 65535), true);
    FV_CHECK(near(f.shown(), 90, 210, 3));   // not up to 65535
}

void testFlipBetweenScales() {
    // Two images on very different scales, as when flipping between targets.
    Fixture f;
    f.view.setFrame(image(100, 200, 100), true);
    FV_CHECK(near(f.shown(), 90, 210, 3));
    f.view.setFrame(image(30000, 40000, 30000), true);
    FV_CHECK(near(f.shown(), 29000, 41000, 300));
    // The first image's levels kept on it (Keep View): still its pixels.
    f.view.setLevels({100, 200});
    FV_CHECK(near(f.shown(), 29000, 41000, 300));
    f.view.setFrame(image(100, 200, 100), true);
    f.view.setLevels({30000, 40000});
    FV_CHECK(near(f.shown(), 90, 210, 3));
}

void testLevelsStayPut() {
    Fixture f;
    f.view.setFrame(image(0, 1000, 0), true);
    const auto before = f.shown();
    f.view.setLevels({300, 600});   // well inside: the axis does not move
    FV_CHECK(f.shown() == before);
    f.view.setLevels({300, 1500});   // out of what was shown: it follows
    FV_CHECK(f.shown().second > 1500);
    f.view.setLevels({500, 510});   // a sliver: around them
    FV_CHECK(near(f.shown(), 475, 535, 1));
}

void testTurnedOff() {
    Fixture f;
    f.view.setFrame(image(100, 200, 65535), true);
    f.lut->setAutoRange(false);
    settle();
    FV_CHECK(!f.lut->zoomRange());   // every value
    Fixture later;   // saved
    FV_CHECK(!later.lut->autoRange());
    f.lut->setAutoRange(true);
    FV_CHECK(near(f.shown(), 90, 210, 3));
}

} // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    QTemporaryDir dir;
    QCoreApplication::setOrganizationName(QStringLiteral("fvoyager-tests"));
    QCoreApplication::setApplicationName(QStringLiteral("levels"));
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.path());
    fv::test::run("hot pixels do not stretch it", testHotPixels);
    fv::test::run("flipping between scales", testFlipBetweenScales);
    fv::test::run("it stays while levels move inside", testLevelsStayPut);
    fv::test::run("every value when turned off", testTurnedOff);
    return fv::test::report();
}
