// Regions in ds9's shapes: names, outlines and bounds, mapping through layer
// transforms, and which shapes can be ROIs or trims.

#include "testing.h"

#include "fv/core/Frame.h"
#include "fv/core/Geometry.h"
#include "fv/core/ImageDocument.h"
#include "fv/core/Region.h"
#include "fv/core/Roi.h"
#include "fv/core/Table.h"
#include "fv/core/remote/RemoteApi.h"
#include "fv/core/remote/TargetStore.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <numbers>
#include <utility>

using namespace fv;

namespace {

void testNames() {
    for (RegionShape s : {RegionShape::Rectangle, RegionShape::Circle, RegionShape::Ellipse, RegionShape::Polygon,
                          RegionShape::Point, RegionShape::Line, RegionShape::Text, RegionShape::Vector})
        FV_CHECK(parseRegionShape(regionShapeName(s)) == s);
    FV_CHECK(parseRegionShape("") == RegionShape::Rectangle);
    FV_CHECK(parseRegionShape("Box") == RegionShape::Rectangle);
    FV_CHECK(!parseRegionShape("annulus"));
    for (PointMarker m : {PointMarker::Circle, PointMarker::Box, PointMarker::Diamond, PointMarker::Cross,
                          PointMarker::X, PointMarker::Arrow, PointMarker::BoxCircle})
        FV_CHECK(parsePointMarker(pointMarkerName(m)) == m);
    FV_CHECK(parsePointMarker("box-circle") == PointMarker::BoxCircle);
    FV_CHECK(!parsePointMarker("star"));
}

void testBounds() {
    const Region c = Region::circle(20, 20, 5);
    FV_CHECK_NEAR(c.xMin, 15, 1e-9);
    FV_CHECK_NEAR(c.xMax, 25, 1e-9);
    FV_CHECK_NEAR(c.yMin, 15, 1e-9);
    FV_CHECK_NEAR(c.yMax, 25, 1e-9);

    const Region e = Region::ellipse(0, 0, 6, 2, 90);   // upright: 2 wide, 6 tall
    FV_CHECK_NEAR(e.xMax, 2, 1e-9);
    FV_CHECK_NEAR(e.yMax, 6, 1e-9);

    const Region b = Region::box(10, 10, 8, 4);
    FV_CHECK(b.isAxisRectangle());
    FV_CHECK_NEAR(b.xMin, 6, 1e-12);
    FV_CHECK_NEAR(b.yMax, 12, 1e-12);
    const Region tilted = Region::box(0, 0, 2, 2, 45);
    FV_CHECK(!tilted.isAxisRectangle());
    const auto corners = tilted.outline();
    FV_CHECK(corners.size() == 4);
    double far = 0.0;
    for (const auto& [x, y] : corners) far = std::max(far, std::abs(x) + std::abs(y));
    FV_CHECK_NEAR(far, std::sqrt(2.0), 1e-9);   // a corner on an axis

    const Region v = Region::vector(1, 1, 3, 0);
    FV_CHECK_NEAR(v.xMin, 1, 1e-12);
    FV_CHECK_NEAR(v.xMax, 4, 1e-12);
    FV_CHECK(v.arrowEnd);

    const Region p = Region::polygon({{1, 1}, {9, 1}, {5, 7}});
    FV_CHECK(p.xMin == 1 && p.xMax == 9 && p.yMin == 1 && p.yMax == 7);
    const Region t = Region::text(5, 6, "ghost");
    FV_CHECK(t.name == "ghost" && t.xMin == 5 && t.yMax == 6);
}

void testTransformed() {
    // A quarter turn about the origin: (x, y) -> (-y, x).
    const Affine2D turn{0.0, -1.0, 1.0, 0.0, 0.0, 0.0};

    const Region e = transformed(Region::ellipse(10, 0, 4, 1, 0), turn);
    FV_CHECK_NEAR(e.cx, 0, 1e-12);
    FV_CHECK_NEAR(e.cy, 10, 1e-12);
    FV_CHECK_NEAR(e.angle, 90, 1e-9);
    FV_CHECK_NEAR(e.rx, 4, 1e-12);
    FV_CHECK_NEAR(e.ry, 1, 1e-12);
    FV_CHECK_NEAR(e.yMax, 14, 1e-9);

    const Region v = transformed(Region::vector(0, 0, 2, 0), turn);
    FV_CHECK_NEAR(v.angle, 90, 1e-9);
    FV_CHECK_NEAR(v.rx, 2, 1e-12);

    const Region l = transformed(Region::line(1, 0, 3, 0), turn);
    FV_CHECK(l.points.size() == 2);
    FV_CHECK_NEAR(l.points[1].first, 0, 1e-12);
    FV_CHECK_NEAR(l.points[1].second, 3, 1e-12);

    // A rotated box turns with the map and keeps its sides.
    const Region b = transformed(Region::box(5, 0, 4, 2, 30), turn);
    FV_CHECK_NEAR(b.angle, 120, 1e-9);
    FV_CHECK_NEAR(b.width(), 4, 1e-9);
    FV_CHECK_NEAR(b.height(), 2, 1e-9);
    FV_CHECK_NEAR((b.xMin + b.xMax) / 2.0, 0, 1e-9);
    FV_CHECK_NEAR((b.yMin + b.yMax) / 2.0, 5, 1e-9);

    // Scaling by 2 doubles a circle's radius.
    const Region c = transformed(Region::circle(1, 1, 3), Affine2D{2.0, 0.0, 0.0, 2.0, 0.0, 0.0});
    FV_CHECK_NEAR(c.rx, 6, 1e-12);
    FV_CHECK_NEAR(c.xMax, 8, 1e-9);

    // An unrotated rectangle still maps as before.
    const Region r = transformed(Region::pixelRect("r", 0, 1, 0, 3), turn);
    FV_CHECK(r.isAxisRectangle());
    FV_CHECK_NEAR(r.xMin, -3.5, 1e-12);
    FV_CHECK_NEAR(r.xMax, 0.5, 1e-12);
}

void testContains() {
    const Region c = Region::circle(0, 0, 1);
    FV_CHECK(c.contains(1, 0) && c.contains(0, -1) && !c.contains(1, 0.1));
    const Region e = Region::ellipse(0, 0, 3, 1, 90);   // upright: 1 wide, 3 tall
    FV_CHECK(e.contains(0, 2.9) && !e.contains(1.5, 0) && e.contains(0.9, 0));
    const Region tilted = Region::box(0, 0, 4, 2, 90);   // 2 wide, 4 tall
    FV_CHECK(tilted.contains(0, 1.9) && !tilted.contains(1.9, 0));
    const Region tri = Region::polygon({{0, 0}, {4, 0}, {0, 4}});
    FV_CHECK(tri.contains(1, 1) && !tri.contains(3, 3));
    FV_CHECK(!Region::point(0, 0).contains(0, 0));
    FV_CHECK(!Region::line(0, 0, 1, 0).contains(0.5, 0));
}

void testSnapping() {
    Region c = snappedToPixels(Region::circle(10.2, 9.9, 2.6));
    FV_CHECK(c.cx == 10 && c.cy == 10 && c.rx == 2.5 && c.ry == 2.5);
    FV_CHECK(c.xMin == 7.5 && c.xMax == 12.5);
    c = snappedToPixels(Region::circle(3, 3, 0.1));   // at least half a pixel
    FV_CHECK(c.rx == 0.5);
    const Region e = snappedToPixels(Region::ellipse(4.3, 4.6, 2.2, 0.9, 30));
    FV_CHECK(e.cx == 4.5 && e.cy == 4.5 && e.rx == 2 && e.ry == 1 && e.angle == 30);
    // A rectangle's centre follows its edges, as after a drag, which leaves it behind.
    Region r = Region::pixelRect("", 1, 3, 0, 1);
    r.xMin = 10.2;
    r.xMax = 14.9;
    r.yMin = 7.6;
    r.yMax = 3.4;
    r = snappedToPixels(r);
    FV_CHECK(r.xMin == 10.5 && r.xMax == 14.5 && r.yMin == 3.5 && r.yMax == 7.5);
    FV_CHECK(r.cx == 12.5 && r.cy == 5.5);
}

void testRoiShapes() {
    remote::TargetStore store;
    dip::Image img({20, 20}, 1, dip::DT_SFLOAT);
    auto* v = static_cast<float*>(img.Origin());
    for (int y = 0; y < 20; ++y)
        for (int x = 0; x < 20; ++x) v[x * img.Stride(0) + y * img.Stride(1)] = static_cast<float>(x + 20 * y);
    store.show({"t", {remote::LayerData{"", img, {}, {}, {}}}, "", false, false});
    // A rotated rectangle and a polygon cannot be ROIs.
    FV_CHECK_THROWS(store.setRoi("t", Region::box(4, 4, 2, 2, 10)), remote::RemoteError);
    FV_CHECK_THROWS(store.setRoi("t", Region::polygon({{1, 1}, {9, 1}, {5, 7}})), remote::RemoteError);
    FV_CHECK(store.setRoi("t", Region::box(4, 4, 2, 2)).isAxisRectangle());
    // A circle: the 21 pixels whose centres are within 2.5 of (10, 10),
    // symmetric about it, so their mean is the centre's value.
    Region c = Region::circle(10, 10, 2.5);
    c.name = "ring";
    const Region stored = store.setRoi("t", c);
    FV_CHECK(stored.shape == RegionShape::Circle && stored.rx == 2.5);
    const RoiStats st = store.roiStats("t", "ring", 0);
    FV_CHECK(st.pixels == 21);
    FV_CHECK_NEAR(st.mean, 10 + 20 * 10, 1e-9);
    // The cut-out is the bounding box.
    const std::vector<remote::LayerData> cut = store.roiData("t", "ring", 0);
    FV_CHECK(cut.size() == 1 && cut[0].image.Size(0) == 5 && cut[0].image.Size(1) == 5);
    FV_CHECK_THROWS(store.setRoi("t", Region::circle(std::nan(""), 1, 1)), remote::RemoteError);
}

/// A frame of one 100 x 100 layer of value(x, y), placed by `toFrame`.
Frame momentsFrame(const std::function<double(int, int)>& value, Affine2D toFrame = {}) {
    dip::Image img({100, 100}, 1, dip::DT_DFLOAT);
    for (int y = 0; y < 100; ++y)
        for (int x = 0; x < 100; ++x) img.At(dip::uint(x), dip::uint(y)) = value(x, y);
    Layer layer;
    layer.document = std::make_shared<ImageDocument>(img);
    layer.toFrame = toFrame;
    Frame frame;
    frame.layers().push_back(layer);
    return frame;
}

void testMoments() {
    // An elliptical Gaussian of widths 6 and 3 at 30 degrees, on 100.
    const double t = std::numbers::pi / 6;
    const auto star = [t](int x, int y) {
        const double dx = x - 52.3, dy = y - 47.7;
        const double u = std::cos(t) * dx + std::sin(t) * dy, v = -std::sin(t) * dx + std::cos(t) * dy;
        return 100 + 1000 * std::exp(-u * u / 72 - v * v / 18);
    };
    const Region box = Region::pixelRect("", 10, 95, 8, 90);
    ImageMoments m = roiStats(momentsFrame(star), box).moments;
    FV_CHECK_NEAR(m.background, 100, 1e-6);
    FV_CHECK_NEAR(m.x, 52.3, 1e-4);
    FV_CHECK_NEAR(m.y, 47.7, 1e-4);
    FV_CHECK_NEAR(m.major(), 6, 1e-3);
    FV_CHECK_NEAR(m.minor(), 3, 1e-3);
    FV_CHECK_NEAR(m.angle(), 30, 1e-2);
    FV_CHECK_NEAR(m.ellipticity(), 0.5, 1e-3);
    FV_CHECK_NEAR(m.flux, 1000 * 2 * std::numbers::pi * 6 * 3, 1);

    // In frame coordinates: the layer flipped in x, binned by 2 and moved.
    m = roiStats(momentsFrame(star, {-2, 0, 0, 2, 500, 30}), Region::circle(395.4, 125.4, 90)).moments;
    FV_CHECK_NEAR(m.x, 500 - 2 * 52.3, 1e-3);
    FV_CHECK_NEAR(m.y, 30 + 2 * 47.7, 1e-3);
    FV_CHECK_NEAR(m.major(), 12, 1e-2);
    FV_CHECK_NEAR(m.minor(), 6, 1e-2);
    FV_CHECK_NEAR(m.angle(), -30, 1e-2);

    // The background is the edge's, though most of the ROI is source.
    m = roiStats(momentsFrame([](int x, int y) { return x >= 11 && x <= 18 && y >= 21 && y <= 28 ? 57.0 : 7.0; }),
                 Region::pixelRect("", 10, 19, 20, 29)).moments;
    FV_CHECK(m.background == 7 && m.noise == 0 && m.count == 64);
    FV_CHECK_NEAR(m.flux, 64 * 50, 1e-9);
    FV_CHECK_NEAR(m.x, 14.5, 1e-9);
    FV_CHECK_NEAR(m.y, 24.5, 1e-9);
    FV_CHECK_NEAR(m.xx, 63.0 / 12, 1e-9);   // of 8 equal pixels
    FV_CHECK(std::isnan(m.angle()) && m.ellipticity() == 0);

    // Noise of +-1 at the edge: 3 x 1.4826 above it is 4.45. NaN is skipped.
    const auto noisy = [](int x, int y) {
        if (x == 50 && y == 50) return std::nan("");
        if (x == 40 && y == 50) return 104.0;
        if (x == 60 && y == 50) return 105.0;
        return (x + y) % 2 ? 99.0 : 101.0;
    };
    m = roiStats(momentsFrame(noisy), Region::pixelRect("", 30, 70, 30, 71)).moments;
    FV_CHECK(m.background == 100);
    FV_CHECK_NEAR(m.noise, RoiStats::kMadToSigma, 1e-12);
    FV_CHECK(m.count == 1 && m.x == 60 && m.y == 50 && m.flux == 5);
    FV_CHECK(m.major() == 0 && m.minor() == 0 && std::isnan(m.angle()) && std::isnan(m.ellipticity()));

    // Upright, at 90 degrees; and nothing at all.
    m = roiStats(momentsFrame([](int x, int y) { return x == 50 && y > 40 && y < 60 ? 9.0 : 0.0; }), box).moments;
    FV_CHECK(m.angle() == 90 && m.minor() == 0 && m.ellipticity() == 1);
    m = roiStats(momentsFrame([](int, int) { return 3.0; }), box).moments;
    FV_CHECK(m.background == 3 && m.count == 0 && std::isnan(m.x) && std::isnan(m.major()) && std::isnan(m.angle()));
}

void testRoiTable() {
    Region a = Region::pixelRect("star", 2, 5, 3, 8);
    Region b = Region::circle(10, 11, 4);
    b.name = "ring";
    RoiStats s;
    s.pixels = 24;
    s.count = 23;
    s.mean = 7.5;
    s.max = 9;
    const auto t = roiTable({a, b}, {s});   // the second not computed yet
    const auto number = [&](const char* name, std::size_t row) {
        const auto c = t->findColumn(name);
        if (!c) throw std::runtime_error(std::string("no column ") + name);
        const ColumnBlock block = t->read(*c, row, 1);
        if (const auto* i = std::get_if<std::vector<std::int64_t>>(&block.values)) return static_cast<double>(i->at(0));
        return std::get<std::vector<double>>(block.values).at(0);
    };
    FV_CHECK(t->rowCount() == 2);
    const ColumnBlock names = t->read(*t->findColumn("name"), 0, 2);
    FV_CHECK(std::get<std::vector<std::string>>(names.values) == std::vector<std::string>({"star", "ring"}));
    FV_CHECK(number("x_min", 0) == 1.5 && number("x_max", 0) == 5.5 && number("y_min", 0) == 2.5 && number("y_max", 0) == 8.5);
    FV_CHECK(number("pixels", 0) == 24 && number("valid", 0) == 23 && number("mean", 0) == 7.5 && number("max", 0) == 9);
    FV_CHECK(number("x_min", 1) == 6 && number("y_max", 1) == 15 && std::isnan(number("mean", 1)) && number("pixels", 1) == 0);
}

} // namespace

int main() {
    fv::test::run("names", testNames);
    fv::test::run("bounds", testBounds);
    fv::test::run("transformed", testTransformed);
    fv::test::run("contains", testContains);
    fv::test::run("snapping", testSnapping);
    fv::test::run("ROI shapes", testRoiShapes);
    fv::test::run("image moments", testMoments);
    fv::test::run("ROIs as a table", testRoiTable);
    return fv::test::report();
}
