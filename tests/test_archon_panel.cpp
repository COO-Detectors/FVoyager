// The Archon panel: a frame split into its taps, each as it was read.

#include "testing.h"

#include "Archon.h"
#include "panel_fixture.h"

#include <QJsonArray>

using namespace fv;
using Fixture = fv::test::PanelFixture<plugins::archon::Plugin, plugins::archon::Panel>;

namespace {

/// Two taps of 3 × 2 in split mode: AD1R in rows 0-1, AD2L in rows 2-3.
const char* const kConfig = "TAPLINES=2\nTAPLINE0=\"AD1R,1,100\"\nTAPLINE1=\"AD2L,2,50\"\nPIXELCOUNT=3\nLINECOUNT=2\n"
                            "FRAMEMODE=2\nSAMPLEMODE=1\n";

QJsonObject call(Fixture& f, const std::string& method, const QJsonObject& params = {}) {
    const auto r = f.host->callRemote("archon", method, QJsonDocument(params).toJson().toStdString());
    fv::test::settle();
    return QJsonDocument::fromJson(QByteArray::fromStdString(r.json)).object();
}

/// HDR words: pixel (x, y) is 10 y + x and a half.
std::shared_ptr<ImageDocument> frame() {
    dip::Image img({3, 4}, 1, dip::DT_UINT32);
    auto* p = static_cast<std::uint32_t*>(img.Origin());
    for (std::uint32_t y = 0; y < 4; ++y)
        for (std::uint32_t x = 0; x < 3; ++x) *p++ = ((10 * y + x) << 16) | 0x8000u;
    return std::make_shared<ImageDocument>(img);
}

void testSplit() {
    Fixture f("archon", frame());
    FV_CHECK_THROWS(call(f, "split"), remote::RemoteError);   // no configuration
    call(f, "set", {{"config", kConfig}, {"regions", true}});
    FV_CHECK(f.pluginRegions["archon"].size() == 2 && f.pluginRegions["archon"][1].description == "[1:3,3:4]");
    const QJsonObject state = call(f, "split");
    FV_CHECK(f.shown == "archon" && state["taps"].toArray().size() == 2);
    const std::vector<Layer>& layers = f.view->frame().layers();
    FV_CHECK(layers.size() == 2 && layers[0].name == "AD1R" && layers[1].name == "AD2L");
    const auto value = [&](std::size_t layer, std::size_t i) {
        return static_cast<const float*>(layers[layer].document->image().Origin())[i];
    };
    FV_CHECK(value(0, 0) == 2.5f && value(0, 3) == 12.5f);     // from the right, rows up
    FV_CHECK(value(1, 0) == 30.5f && value(1, 3) == 20.5f);    // from the left, the last row first
    FV_CHECK((layers[0].toFrame == Affine2D{-1.0, 0.0, 0.0, 1.0, 2.0, 0.0}));
    FV_CHECK((layers[1].toFrame == Affine2D{1.0, 0.0, 0.0, -1.0, 0.0, 3.0}));
    FV_CHECK(layers[0].scan && *layers[0].scan == ScanOrder{});
    for (const auto& [key, want] : {std::pair{"ARCHTAP", "AD2L"}, {"TAPINDEX", "1"}, {"TAPGAIN", "2"}, {"TAPOFFS", "50"},
                                    {"TAPBLOCK", "[1:3,3:4]"}, {"TAPFLIPX", "F"}, {"TAPFLIPY", "T"}, {"ARCHHDR", "T"}}) {
        const MetadataRecord* r = layers[1].metadata().find(key);
        FV_CHECK(r && r->value == want);
    }
    FV_CHECK(f.pluginRegions["archon"].size() == 2 && f.pluginRegions["archon"][1].layer == 1);

    // As the Archon GUI shows it: FITS row 1 at the top. The split follows.
    call(f, "set", {{"archon_orientation", true}});
    FV_CHECK((f.view->frame().layers()[0].toFrame == Affine2D{-1.0, 0.0, 0.0, -1.0, 2.0, 3.0}));
    FV_CHECK((f.view->frame().layers()[1].toFrame == Affine2D{1.0, 0.0, 0.0, 1.0, 0.0, 0.0}));
    call(f, "set", {{"archon_orientation", false}, {"readout_order", true}, {"hdr", false}});
    FV_CHECK((f.view->frame().layers()[1].toFrame == Affine2D{1.0, 0.0, 0.0, 1.0, 0.0, 2.0}));
    FV_CHECK(f.view->frame().layers()[1].document->image().DataType() == dip::DT_UINT32);
}

/// Options changed while another image is shown leave that image alone.
void testOptionsElsewhere() {
    Fixture f("archon", frame());
    call(f, "set", {{"config", kConfig}, {"readout_order", false}, {"archon_orientation", false}, {"hdr", true}});
    call(f, "split");
    f.shown.clear();
    f.view->setDocument(frame());
    f.host->notifyFileChanged();
    fv::test::settle();
    call(f, "set", {{"readout_order", true}});
    FV_CHECK(f.shown.isEmpty() && f.view->frame().layers().size() == 1);
}

void testSplitAgain() {
    Fixture f("archon", frame());
    f.entry = "hdu:0";
    call(f, "set", {{"config", kConfig}, {"readout_order", false}, {"hdr", true}});
    call(f, "split");
    f.shown.clear();
    f.targets.clear();
    f.view->setDocument(frame());
    f.host->notifyFileChanged();
    f.host->notifyShownEntryChanged();
    fv::test::settle();
    FV_CHECK(f.shown == "archon" && f.view->frame().layers().size() == 2);
    FV_CHECK(call(f, "get")["status"].toString().startsWith("Split again"));
}

} // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    const fv::test::IsolatedSettings settings;
    fv::test::run("splitting a frame", testSplit);
    fv::test::run("options changed elsewhere", testOptionsElsewhere);
    fv::test::run("splitting again", testSplitAgain);
    return fv::test::report();
}
