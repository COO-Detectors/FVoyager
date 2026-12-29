// Splitting an image into its outputs (fv/core/ImageSplit.h).

#include "testing.h"

#include "fv/core/Error.h"
#include "fv/core/ImageDocument.h"
#include "fv/core/ImageSplit.h"
#include "fv/core/Wcs.h"

#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

using namespace fv;

namespace {

/// width × height × planes, each value value(x, y, plane).
template <typename T, typename F>
dip::Image image(dip::DataType type, dip::uint width, dip::uint height, dip::uint planes, F value) {
    dip::UnsignedArray sizes{width, height};
    if (planes > 1) sizes.push_back(planes);
    dip::Image img(sizes, 1, type);
    auto* p = static_cast<T*>(img.Origin());
    for (dip::uint z = 0; z < planes; ++z)
        for (dip::uint y = 0; y < height; ++y)
            for (dip::uint x = 0; x < width; ++x) *p++ = static_cast<T>(value(x, y, z));
    return img;
}

template <typename T>
std::vector<T> values(const dip::Image& img) {
    const auto* p = static_cast<const T*>(img.Origin());
    return {p, p + img.NumberOfPixels()};
}

void testGrid() {
    SplitGrid g{4, 2};
    g.x = ReadDirection::Alternate;
    g.y = ReadDirection::AlternateBackward;
    const std::vector<SplitOutput> o = splitGrid(g, 40, 10);
    FV_CHECK(o.size() == 8);
    FV_CHECK(o[0].name == "out1" && o[0].x0 == 0 && o[0].y0 == 0 && o[0].width == 10 && o[0].height == 5);
    FV_CHECK(!o[0].flipX && o[0].flipY && o[1].flipX && !o[2].flipX);
    FV_CHECK(o[5].name == "out6" && o[5].x0 == 10 && o[5].y0 == 5 && o[5].flipX && !o[5].flipY);
    FV_CHECK(o[5].section() == "[11:20,6:10]");
    FV_CHECK(g.scan() && *g.scan() == ScanOrder{});
    g.fastAlongY = true;
    FV_CHECK(g.scan() && g.scan()->fastAlongY);
    g.y = ReadDirection::Unknown;   // half known is not a corner
    FV_CHECK(!g.scan());

    g.names = "c{column}r{row}";
    FV_CHECK(splitGrid(g, 40, 10)[6].name == "c3r2");
    g.names = "amp";   // told apart
    FV_CHECK(splitGrid(g, 40, 10)[0].name == "amp" && splitGrid(g, 40, 10)[1].name == "amp#2");
    g.x = ReadDirection::Backward;
    FV_CHECK(splitGrid(g, 40, 10)[0].flipX && splitGrid(g, 40, 10)[1].flipX);

    FV_CHECK_THROWS(splitGrid(g, 42, 10), InvalidInput);
    FV_CHECK_THROWS(splitGrid(g, 40, 11), InvalidInput);
    FV_CHECK_THROWS(splitGrid(SplitGrid{0, 1}, 40, 10), InvalidInput);
    FV_CHECK_THROWS(splitGrid(SplitGrid{8, 1}, 4, 10), InvalidInput);
    for (ReadDirection d : {ReadDirection::Unknown, ReadDirection::Forward, ReadDirection::Backward,
                            ReadDirection::Alternate, ReadDirection::AlternateBackward})
        FV_CHECK(readDirectionFromName(readDirectionName(d)) == d);
    FV_CHECK(!readDirectionFromName("sideways"));
}

void testPlacement() {
    SplitOutput b{"b", 10, 20, 4, 3, true, true};
    // As recorded: the first pixel read (0, 0) is at the block's top right.
    Affine2D p = outputPlacement(b, false);
    FV_CHECK((p == Affine2D{-1.0, 0.0, 0.0, -1.0, 13.0, 22.0}));
    // Readout order: unflipped, same block.
    p = outputPlacement(b, true);
    FV_CHECK((p == Affine2D{1.0, 0.0, 0.0, 1.0, 10.0, 20.0}));
    b.flipX = b.flipY = false;
    FV_CHECK((outputPlacement(b, false) == Affine2D{1.0, 0.0, 0.0, 1.0, 10.0, 20.0}));
}

/// Cut and placed where it was, every pixel is back on its own.
void testCut() {
    const ImageDocument doc(image<std::uint16_t>(dip::DT_UINT16, 6, 4, 1, [](auto x, auto y, auto) { return 10 * y + x; }));
    SplitGrid g{2, 2};
    g.x = g.y = ReadDirection::Alternate;
    const std::vector<SplitOutput> outputs = splitGrid(g, 6, 4);
    FV_CHECK((values<std::uint16_t>(cutOutput(doc, outputs[0])) == std::vector<std::uint16_t>{0, 1, 2, 10, 11, 12}));
    FV_CHECK((values<std::uint16_t>(cutOutput(doc, outputs[3])) == std::vector<std::uint16_t>{35, 34, 33, 25, 24, 23}));
    for (const SplitOutput& o : outputs) {
        const dip::Image cut = cutOutput(doc, o);
        FV_CHECK(cut.DataType() == dip::DT_UINT16 && cut.Size(0) == 3 && cut.Size(1) == 2);
        const auto v = values<std::uint16_t>(cut);
        const Affine2D p = outputPlacement(o, false);
        for (int y = 0; y < 2; ++y)
            for (int x = 0; x < 3; ++x) {
                const double fx = p.a * x + p.tx, fy = p.d * y + p.ty;
                FV_CHECK(v[static_cast<std::size_t>(3 * y + x)] == 10 * fy + fx);
            }
    }
    FV_CHECK_THROWS(cutOutput(doc, SplitOutput{"x", 4, 0, 3, 2}), InvalidInput);
    FV_CHECK_THROWS(cutOutput(doc, SplitOutput{"x", -1, 0, 3, 2}), InvalidInput);
}

void testCube() {
    const ImageDocument doc(
        image<float>(dip::DT_SFLOAT, 4, 2, 3, [](auto x, auto y, auto z) { return 100 * z + 10 * y + x; }));
    const SplitOutput right{"r", 2, 0, 2, 2, true, false};
    const dip::Image all = cutOutput(doc, right);
    FV_CHECK(all.Dimensionality() == 3 && all.Size(2) == 3);
    FV_CHECK((values<float>(all) == std::vector<float>{3, 2, 13, 12, 103, 102, 113, 112, 203, 202, 213, 212}));
    const dip::Image one = cutOutput(doc, right, 1);
    FV_CHECK(one.Dimensionality() == 2 && (values<float>(one) == std::vector<float>{103, 102, 113, 112}));
}

void testValues() {
    // Divided: Archon HDR words, a 16-bit value and a 16-bit fraction.
    const std::uint32_t words[] = {(133u << 16) | 0x8000u, 7u << 16, 0xFFFFFFFFu};
    const ImageDocument hdr(image<std::uint32_t>(dip::DT_UINT32, 3, 1, 1, [&](auto x, auto, auto) { return words[x]; }));
    const dip::Image cut = cutOutput(hdr, SplitOutput{"", 0, 0, 3, 1}, std::nullopt, 65536.0);
    FV_CHECK(cut.DataType() == dip::DT_SFLOAT);
    const auto v = values<float>(cut);
    FV_CHECK(v[0] == 133.5f && v[1] == 7.0f);
    FV_CHECK_NEAR(v[2], 65535.0 + 65535.0 / 65536.0, 0.01);

    // A blank value becomes NaN; 32-bit integers need float64 for that.
    const SplitOutput whole{"", 0, 0, 2, 1};
    ImageDocument small(image<std::int16_t>(dip::DT_SINT16, 2, 1, 1, [](auto x, auto, auto) { return x == 0 ? -999 : 7; }));
    small.setBlankValue(-999.0);
    const dip::Image s = cutOutput(small, whole);
    FV_CHECK(s.DataType() == dip::DT_SFLOAT && std::isnan(values<float>(s)[0]) && values<float>(s)[1] == 7.0f);
    ImageDocument large(image<std::int32_t>(dip::DT_SINT32, 2, 1, 1, [](auto x, auto, auto) { return x == 0 ? -999 : 16777217; }));
    large.setBlankValue(-999.0);
    const dip::Image l = cutOutput(large, whole);
    FV_CHECK(l.DataType() == dip::DT_DFLOAT && std::isnan(values<double>(l)[0]) && values<double>(l)[1] == 16777217.0);
}

void testHeader() {
    Metadata m;
    for (const char* key : {"EXPTIME", "NAXIS1", "CTYPE1", "CRPIX2A", "CD1_1", "PC1_2B", "PV2_1", "LTV1", "WCSAXES", "CDS",
                            "PCOUNT", "PSF", "CDELTA", "GAIN"})
        m.append({key, "1", ""});
    m.append({"DATASEC", "[1:10,1:10]", ""});
    m.append({"BSEC2", "[1:10,1:10]", ""});
    m.append({"TELSEC", "12.5", ""});   // seconds, not a section
    std::string kept;
    const Metadata out = outputHeader(m);
    for (const MetadataRecord& r : out.records()) kept += r.key + " ";
    FV_CHECK(kept == "EXPTIME CDS PCOUNT PSF CDELTA GAIN BSEC2 TELSEC ");
}

using Cards = std::vector<std::pair<const char*, const char*>>;

Metadata cards(const Cards& given) {
    Metadata m;
    for (const auto& [key, value] : given) m.append({key, value, ""});
    return m;
}

Layer wholeLayer(Metadata header) {
    Layer layer;
    layer.name = "whole";
    layer.source = SourceRef{"/data/frame.fits", 1};
    layer.document = std::make_shared<ImageDocument>(
        image<float>(dip::DT_SFLOAT, 40, 20, 1, [](auto x, auto y, auto) { return x + 100 * y; }), std::move(header));
    return layer;
}

/// Every pixel of every output is where it was, in the image and on the sky.
bool sameSky(const Metadata& header, char alt = ' ') {
    const Layer whole = wholeLayer(header);
    const Wcs sky = Wcs::fromHeader(header, alt);
    SplitGrid g{4, 2};
    g.x = ReadDirection::Alternate;
    g.y = ReadDirection::Alternate;
    for (const Layer& piece : splitLayer(whole, g)) {
        const Wcs own = Wcs::fromHeader(piece.metadata(), alt);
        for (const auto& [x, y] : {std::pair{0.0, 0.0}, {9.0, 0.0}, {3.0, 7.0}}) {
            const auto at = piece.toFrame.apply(x, y);
            const auto a = own.pixelToWorld(x, y), b = sky.pixelToWorld(at.first, at.second);
            if (!a || !b || std::abs((*a)[0] - (*b)[0]) > 1e-9 || std::abs((*a)[1] - (*b)[1]) > 1e-9) return false;
        }
    }
    return true;
}

void testWorld() {
    if (!Wcs::available()) fv::test::skip("built without wcslib");
    const Cards tan = {{"CTYPE1", "RA---TAN"}, {"CTYPE2", "DEC--TAN"}, {"CRVAL1", "150.1"}, {"CRVAL2", "2.2"},
                       {"CRPIX1", "17.5"},     {"CRPIX2", "8.0"}};
    const auto with = [&](Cards more) {
        more.insert(more.begin(), tan.begin(), tan.end());
        return cards(more);
    };
    FV_CHECK(sameSky(with({{"CDELT1", "-1.0D-4"}, {"CDELT2", "1.0D-4"}})));
    FV_CHECK(sameSky(with({{"CD1_1", "-1E-4"}, {"CD1_2", "2E-5"}, {"CD2_1", "2E-5"}, {"CD2_2", "1E-4"}})));
    FV_CHECK(sameSky(with({{"CDELT1", "-1E-4"}, {"CDELT2", "1E-4"}, {"PC1_2", "0.1"}, {"PC2_1", "-0.1"}})));
    FV_CHECK(sameSky(with({})));   // everything else by default
    FV_CHECK(sameSky(cards({{"CTYPE1A", "X"}, {"CTYPE2A", "Y"}, {"CRVAL1A", "5"}, {"CDELT1A", "0.015"}}), 'A'));

    // What cannot be carried over is left out, not wrong.
    const SplitOutput plain{"o", 10, 0, 10, 20}, mirrored{"o", 10, 0, 10, 20, true, false};
    const Metadata turned = with({{"CDELT1", "-1E-4"}, {"CDELT2", "1E-4"}, {"CROTA2", "12"}});
    FV_CHECK(!outputWorld(turned, plain).empty() && outputWorld(turned, mirrored).empty());
    const Metadata sip = with({{"CD1_1", "-1E-4"}, {"CD2_2", "1E-4"}, {"A_ORDER", "2"}});
    FV_CHECK(!outputWorld(sip, plain).empty() && outputWorld(sip, mirrored).empty());
    FV_CHECK(outputWorld(with({{"CPDIS1", "LOOKUP"}}), plain).empty());
    FV_CHECK(outputWorld(cards({{"EXPTIME", "30"}}), plain).empty());
}

void testLayers() {
    Layer whole = wholeLayer(cards({{"EXPTIME", "30"}, {"DATASEC", "[1:35,1:20]"}}));
    whole.crop = PixelRect{12, 34, 0, 19};
    whole.toFrame = Affine2D::translation(100, 0);
    SplitGrid g{4, 1};
    g.x = ReadDirection::Alternate;
    g.y = ReadDirection::Forward;
    const std::vector<Layer> out = splitLayer(whole, g, "AMPA");
    FV_CHECK(out.size() == 3);   // nothing of the first is shown
    if (out.size() != 3) return;
    FV_CHECK(out[0].name == "AMPA out2" && out[0].source.output == "out2" && out[0].metadata().value("OUTBLOCK") == "[11:20,1:20]");
    FV_CHECK((out[0].crop == PixelRect{0, 7, 0, 19}));   // mirrored: columns 12..19
    FV_CHECK((out[1].crop == PixelRect{0, 9, 0, 19}) && (out[2].crop == PixelRect{5, 9, 0, 19}));
    FV_CHECK(out[0].toFrame.apply(0, 0) == std::pair(119.0, 0.0));
    FV_CHECK(out[0].metadata().value("OUTFLIPX") == "T" && out[0].metadata().value("EXPTIME") == "30");
    FV_CHECK(!out[0].metadata().find("DATASEC"));

    bool threw = false;
    try {
        splitLayer(Layer{}, g);
    } catch (const InvalidInput&) {
        threw = true;
    }
    FV_CHECK(threw);
}

} // namespace

int main() {
    fv::test::run("even grid", testGrid);
    fv::test::run("placement", testPlacement);
    fv::test::run("cutting", testCut);
    fv::test::run("cubes", testCube);
    fv::test::run("dividing values", testValues);
    fv::test::run("header", testHeader);
    fv::test::run("world coordinates", testWorld);
    fv::test::run("layers", testLayers);
    return fv::test::report();
}
