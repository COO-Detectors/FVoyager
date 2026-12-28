// The Split Image panel: splitting what is shown, the result following the
// options, outlines, and splitting again.

#include "testing.h"

#include "Split.h"
#include "panel_fixture.h"

#include <QComboBox>
#include <QJsonArray>
#include <QLabel>
#include <QPushButton>
#include <QSpinBox>

using namespace fv;
using Fixture = fv::test::PanelFixture<plugins::split::Plugin, plugins::split::Panel>;

namespace {

std::shared_ptr<ImageDocument> ramp(int width = 8, int height = 4) {
    return fv::test::makeImage(width, height, [](int x, int y) { return 100 * y + x; });
}

float pixel(const Layer& l, std::size_t x, std::size_t y) {
    return static_cast<const float*>(l.document->image().Origin())[y * l.width() + x];
}

template <typename W>
W* find(const Fixture& f, const char* name) {
    return f.panel->template findChild<W*>(QLatin1String(name));
}

QJsonObject split(Fixture& f, const QJsonObject& options) {
    const auto r = f.host->callRemote("split", "split", QJsonDocument(options).toJson().toStdString());
    fv::test::settle();
    return QJsonDocument::fromJson(QByteArray::fromStdString(r.json)).object();
}

void testSplit() {
    QSettings().clear();
    Fixture f("split", ramp());
    find<QSpinBox>(f, "columns")->setValue(4);
    find<QComboBox>(f, "xOrder")->setCurrentIndex(3);   // alternating, first from the left
    find<QComboBox>(f, "yOrder")->setCurrentIndex(1);
    find<QPushButton>(f, "split")->click();
    fv::test::settle();
    FV_CHECK(f.shown == "split");
    const auto& layers = f.view->frame().layers();
    FV_CHECK(layers.size() == 4 && layers[1].name == "out2" && layers[1].width() == 2 && layers[1].height() == 4);
    FV_CHECK(layers[1].scan && *layers[1].scan == ScanOrder{});
    FV_CHECK(pixel(layers[1], 0, 0) == 3.0f && pixel(layers[1], 1, 2) == 202.0f);   // read from the right
    FV_CHECK(layers[1].toFrame.a == -1.0 && layers[1].toFrame.tx == 3.0);           // shown where it was
    const MetadataRecord* block = layers[1].metadata().find("OUTBLOCK");
    FV_CHECK(block && block->value == "[3:4,1:4]");

    // The result shown follows the options, from the image it was made from.
    find<QSpinBox>(f, "rows")->setValue(2);
    fv::test::settle();
    FV_CHECK(f.view->frame().layers().size() == 8);
    // ... and stays when the grid does not fit.
    find<QSpinBox>(f, "columns")->setValue(3);
    fv::test::settle();
    FV_CHECK(f.view->frame().layers().size() == 8 && !find<QPushButton>(f, "split")->isEnabled());
    FV_CHECK(find<QLabel>(f, "info")->text().contains("do not divide"));
}

void testMosaicAndRemote() {
    QSettings().clear();
    Fixture f("split", ramp());
    Layer a, b;
    a.name = "one";
    a.document = ramp();
    b.name = "two";
    b.document = ramp();
    b.toFrame = Affine2D{-1.0, 0.0, 0.0, 1.0, 20.0, 0.0};   // mirrored, beside it
    Frame frame;
    frame.layers() = {a, b};
    f.view->setFrame(frame);
    const QJsonObject state = split(f, {{"columns", 2}, {"names", "amp{n}"}, {"regions", true}});
    const auto& layers = f.view->frame().layers();
    FV_CHECK(layers.size() == 4 && layers[0].name == "one amp1" && layers[3].name == "two amp2");
    FV_CHECK(!layers[0].scan);                                      // no direction given
    FV_CHECK(layers[3].toFrame.a == -1.0 && layers[3].toFrame.tx == 16.0);
    FV_CHECK(state["outputs"].toArray().size() == 2 && state["regions"].toBool());
    const std::vector<Region> regions = f.pluginRegions["split"];
    FV_CHECK(regions.size() == 4 && regions[3].layer == 3 && regions[3].description == "[5:8,1:4]");

    FV_CHECK_THROWS(split(f, {{"columns", 0}}), remote::RemoteError);
    FV_CHECK_THROWS(split(f, {{"colums", 2}}), remote::RemoteError);
    FV_CHECK_THROWS(split(f, {{"x_order", "sideways"}}), remote::RemoteError);
    FV_CHECK_THROWS(split(f, {{"rows", 3}}), remote::RemoteError);   // 4 rows
    FV_CHECK(find<QSpinBox>(f, "rows")->value() == 1 && f.view->frame().layers().size() == 4);   // nothing changed
}

/// An image not split yet shows where it would be, while the panel is seen.
void testPreview() {
    QSettings().clear();
    Fixture f("split", ramp());
    FV_CHECK(f.pluginRegions["split"].empty());
    f.dock->show();
    fv::test::settle();
    FV_CHECK(f.pluginRegions["split"].size() == 2);
    find<QSpinBox>(f, "columns")->setValue(8);
    FV_CHECK(f.pluginRegions["split"].size() == 8);
    find<QPushButton>(f, "split")->click();
    fv::test::settle();
    FV_CHECK(f.pluginRegions["split"].empty());   // split: its layers show it
}

void testSplitAgain() {
    QSettings().clear();
    Fixture f("split", ramp());
    f.entry = "hdu:1";
    split(f, {{"columns", 4}});
    FV_CHECK(f.memory["split"]["file"].toObject()["splits"].toObject()["hdu:1"].toObject()["columns"].toInt() == 4);
    // Another file, another grid; then the first opened again.
    f.shown.clear();
    f.targets.clear();
    f.view->setDocument(ramp());
    f.host->callRemote("split", "get", "{}");
    find<QSpinBox>(f, "columns")->setValue(2);
    f.host->notifyFileChanged();
    f.host->notifyShownEntryChanged();
    fv::test::settle();
    FV_CHECK(f.shown == "split" && f.view->frame().layers().size() == 4);
    // Going back to the image shows it as it is.
    f.shown.clear();
    f.view->setDocument(ramp());
    f.host->notifyShownEntryChanged();
    fv::test::settle();
    FV_CHECK(f.shown.isEmpty() && f.view->frame().layers().size() == 1);
}

} // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    const fv::test::IsolatedSettings settings;
    fv::test::run("splitting an image", testSplit);
    fv::test::run("mosaics and Python", testMosaicAndRemote);
    fv::test::run("outlines before splitting", testPreview);
    fv::test::run("splitting again", testSplitAgain);
    return fv::test::report();
}
