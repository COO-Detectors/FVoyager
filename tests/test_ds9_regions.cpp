// ds9 region files: shapes and properties in image and physical
// coordinates, shapes that are skipped, writing and reading back, and sky
// coordinates through a header WCS (when built with wcslib).

#include "testing.h"

#include "fv/core/Ds9Regions.h"
#include "fv/core/Metadata.h"
#include "fv/core/Wcs.h"
#include "fv/core/World.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <utility>
#include <vector>

using namespace fv;

namespace {

bool warned(const std::vector<std::string>& warnings, const std::string& part) {
    return std::any_of(warnings.begin(), warnings.end(),
                       [&](const std::string& w) { return w.find(part) != std::string::npos; });
}

const Region* named(const std::vector<Region>& regions, const std::string& name) {
    const auto it = std::find_if(regions.begin(), regions.end(), [&](const Region& r) { return r.name == name; });
    return it == regions.end() ? nullptr : &*it;
}

void testImage() {
    const char* file = R"(# Region file format: DS9 version 4.1
global color=red dashlist=8 3 width=1 font="helvetica 10 normal roman" select=1
image
circle(11,21,5)
box(11,21,4,2,0) # text={amp A}
box(31,41,4,2,90) # text={turned}
-ellipse(11,21,6,3,30) # color=#0080ff width=3 dash=1 tag={blob}
polygon(1,1,5,1,3,4) # text={tri} fill=1
point(5,5) # point=x 15 text={px}
diamond point(6,6) # text={pd}
line(1,1,11,1) # line=1 0 text={ln}
vector(1,1,10,90) # vector=0 text={vec}
text(3,4) # text={hello world} textangle=45 font="helvetica 14 bold roman"
# text(8,9) text={commented}
circle(1,1,1);circle(2,2,1) # text={second}
annulus(11,21,2,4)
circle(1,1,1) # color=chartreuse
fk5;circle(150,2,10")
)";
    const Ds9ReadResult read = readDs9Regions(file, {});
    const auto& rs = read.regions;
    FV_CHECK(rs.size() == 14);

    FV_CHECK(!rs.empty() && rs[0].shape == RegionShape::Circle);
    if (!rs.empty()) {
        FV_CHECK_NEAR(rs[0].cx, 10.0, 1e-12);   // ds9 counts from 1
        FV_CHECK_NEAR(rs[0].cy, 20.0, 1e-12);
        FV_CHECK_NEAR(rs[0].rx, 5.0, 1e-12);
        FV_CHECK(rs[0].style.color == (Rgba{255, 0, 0, 255}));   // the global colour
        FV_CHECK(rs[0].name == "circle" && !rs[0].style.showLabel && rs[0].source == "ds9");
        FV_CHECK(rs[0].style.lineWidth == 0.0);   // width=1 is ds9's default
    }
    if (const Region* r = named(rs, "amp A")) {
        FV_CHECK(r->isAxisRectangle() && r->style.showLabel);
        FV_CHECK_NEAR(r->xMin, 8.0, 1e-12);
        FV_CHECK_NEAR(r->xMax, 12.0, 1e-12);
        FV_CHECK_NEAR(r->yMin, 19.0, 1e-12);
        FV_CHECK_NEAR(r->yMax, 21.0, 1e-12);
    } else {
        FV_CHECK(false);
    }
    if (const Region* r = named(rs, "turned")) {   // a quarter turn is an unrotated box
        FV_CHECK(r->isAxisRectangle());
        FV_CHECK_NEAR(r->width(), 2.0, 1e-9);
        FV_CHECK_NEAR(r->height(), 4.0, 1e-9);
        FV_CHECK_NEAR((r->xMin + r->xMax) / 2.0, 30.0, 1e-9);
    } else {
        FV_CHECK(false);
    }
    if (const Region* r = named(rs, "blob")) {
        FV_CHECK(r->shape == RegionShape::Ellipse && !r->style.showLabel);
        FV_CHECK_NEAR(r->angle, 30.0, 1e-9);
        FV_CHECK_NEAR(r->rx, 6.0, 1e-12);
        FV_CHECK_NEAR(r->ry, 3.0, 1e-12);
        FV_CHECK(r->style.color == (Rgba{0, 128, 255, 255}));
        FV_CHECK(r->style.lineWidth == 3.0 && r->style.line == LineStyle::Dashed);
    } else {
        FV_CHECK(false);
    }
    if (const Region* r = named(rs, "tri")) {
        FV_CHECK(r->shape == RegionShape::Polygon && r->points.size() == 3 && r->style.filled());
        FV_CHECK(!r->points.empty() && r->points[0] == std::pair(0.0, 0.0));
    } else {
        FV_CHECK(false);
    }
    const Region* px = named(rs, "px");
    FV_CHECK(px && px->shape == RegionShape::Point && px->marker == PointMarker::X && px->markerSize == 15.0);
    const Region* pd = named(rs, "pd");
    FV_CHECK(pd && pd->marker == PointMarker::Diamond && pd->markerSize == 11.0);
    const Region* ln = named(rs, "ln");
    FV_CHECK(ln && ln->shape == RegionShape::Line && ln->arrowStart && !ln->arrowEnd);
    if (const Region* v = named(rs, "vec")) {
        FV_CHECK(v->shape == RegionShape::Vector && !v->arrowEnd);
        FV_CHECK_NEAR(v->rx, 10.0, 1e-9);
        FV_CHECK_NEAR(v->angle, 90.0, 1e-9);
    } else {
        FV_CHECK(false);
    }
    if (const Region* t = named(rs, "hello world")) {
        FV_CHECK(t->shape == RegionShape::Text && t->markerSize == 14.0);
        FV_CHECK_NEAR(t->angle, 45.0, 1e-9);
        FV_CHECK_NEAR(t->cx, 2.0, 1e-12);
    } else {
        FV_CHECK(false);
    }
    FV_CHECK(named(rs, "commented") != nullptr);   // ds9's "# text(...)"
    FV_CHECK(named(rs, "second") != nullptr && std::count_if(rs.begin(), rs.end(), [](const Region& r) {
                                                    return r.name == "circle";
                                                }) == 3);   // circle(1,1,1); and the unknown colour's

    FV_CHECK(warned(read.warnings, "line 16: annulus regions are not supported"));
    FV_CHECK(warned(read.warnings, "line 17: color 'chartreuse'"));
    FV_CHECK(warned(read.warnings, "line 18: fk5 coordinates need a celestial WCS"));
}

void testBadLines() {
    const Ds9ReadResult read = readDs9Regions("image\ncircle(1,2)\npolygon(1,1,2,2)\nbox(1,1,a,2)\nwibble\n"
                                              "star point(1,1)\ncircle(1,1,1\nwcsb\ncircle(1,1,1)\n",
                                              {});
    FV_CHECK(read.regions.empty());
    FV_CHECK(warned(read.warnings, "line 2: circle needs 3 values, not 2"));
    FV_CHECK(warned(read.warnings, "line 3: polygon needs at least three"));
    FV_CHECK(warned(read.warnings, "line 4: 'a' is not a size"));
    FV_CHECK(warned(read.warnings, "line 5: 'wibble' is not understood"));
    FV_CHECK(warned(read.warnings, "line 6: 'star' is not a point type"));
    FV_CHECK(warned(read.warnings, "line 7:"));
    FV_CHECK(warned(read.warnings, "line 9: 'wcsb' coordinates are not supported"));
}

Region cut(double x0, double y0, double x1, double y1, double across) {
    Region r = Region::line(x0, y0, x1, y1, false, false);
    r.name = "cut1";
    r.across = across;
    r.style.color = {255, 0, 0, 255};
    return r;
}

/// The five numbers of the file's projection.
std::vector<double> projectionIn(const std::string& text) {
    std::vector<double> out;
    std::size_t at = text.find("# projection(");
    if (at == std::string::npos) return out;
    at += 13;
    const std::size_t end = text.find(')', at);
    while (at < end) {
        std::size_t used = 0;
        out.push_back(std::stod(text.substr(at), &used));
        at = text.find(',', at);
        if (at == std::string::npos) break;
        ++at;
    }
    return out;
}

/// A line with a width is ds9's projection. ds9 averages the pixels at
/// p1 + j * left, j = 0 .. width - 1 (tksao/frame/frblt.C).
void testProjection() {
    const Ds9WriteResult level = writeDs9Regions(std::vector{cut(10, 20, 30, 20, 5)}, Ds9System::Image, {});
    FV_CHECK(level.text.find("# projection(11,19,31,19,5) text={cut1} color=red\n") != std::string::npos);

    // Whichever way it runs, the rows ds9 takes are ours: centred on the line.
    for (const auto& [x1, y1] : {std::pair{40.0, 20.0}, {-20.0, 20.0}, {10.0, 50.0}, {10.0, -10.0}, {34.0, 38.0}}) {
        const Region line = cut(10, 20, x1, y1, 7);
        const Ds9WriteResult written = writeDs9Regions(std::vector{line}, Ds9System::Image, {});
        const std::vector<double> p = projectionIn(written.text);
        FV_CHECK(p.size() == 5);
        if (p.size() != 5) continue;
        const double dx = p[2] - p[0], dy = p[3] - p[1], length = std::hypot(dx, dy);
        FV_CHECK_NEAR(length, 30.0, 1e-5);
        double x = 0, y = 0;
        for (int j = 0; j < 7; ++j) x += p[0] - dy / length * j - 1, y += p[1] + dx / length * j - 1;
        FV_CHECK_NEAR(x / 7, 10.0, 1e-5);
        FV_CHECK_NEAR(y / 7, 20.0, 1e-5);
    }

    // Read back where it was, also on an image turned or mirrored in its frame.
    Ds9Coordinates turned, mirrored;
    turned.imageToFrame = {0.0, -1.0, 1.0, 0.0, 99.0, 0.0};
    mirrored.imageToFrame = {-1.0, 0.0, 0.0, 1.0, 99.0, 0.0};
    for (const Ds9Coordinates& c : {Ds9Coordinates{}, turned, mirrored}) {
        const Region line = cut(10, 20, 34, 38, 7);
        const Ds9ReadResult back = readDs9Regions(writeDs9Regions(std::vector{line}, Ds9System::Image, c).text, c);
        FV_CHECK(back.warnings.empty() && back.regions.size() == 1);
        if (back.regions.empty()) continue;
        const Region& r = back.regions[0];
        FV_CHECK(r.shape == RegionShape::Line && r.name == "cut1" && r.style.color == line.style.color);
        FV_CHECK_NEAR(r.across, 7.0, 1e-5);
        for (std::size_t i = 0; i < 2; ++i) {
            FV_CHECK_NEAR(r.points[i].first, line.points[i].first, 1e-5);
            FV_CHECK_NEAR(r.points[i].second, line.points[i].second, 1e-5);
        }
    }

    // As ds9 saves one with no width set: one pixel, on the line.
    const Ds9ReadResult plain = readDs9Regions("image\n# projection(11,21,31,21,0)\nprojection(1,2)\n", {});
    FV_CHECK(plain.regions.size() == 1 && warned(plain.warnings, "line 3: projection needs 5 values"));
    if (!plain.regions.empty()) {
        FV_CHECK(plain.regions[0].across == 1.0 && !plain.regions[0].style.showLabel);
        FV_CHECK_NEAR(plain.regions[0].points[0].second, 20.0, 1e-9);
    }
    // A plain line stays one.
    FV_CHECK(writeDs9Regions(std::vector{cut(1, 1, 5, 1, 0)}, Ds9System::Image, {}).text.find("\nline(") != std::string::npos);
}

void testPhysical() {
    Metadata h;
    h.append({"LTV1", "-10", ""});
    h.append({"LTV2", "-20", ""});
    h.append({"LTM1_1", "0.5", ""});
    h.append({"LTM2_2", "0.5", ""});
    const auto physical = ds9PhysicalToImage(h);
    FV_CHECK(physical.has_value());
    FV_CHECK(!ds9PhysicalToImage(Metadata{}).has_value());
    Ds9Coordinates c;
    c.physicalToImage = physical;
    // No system line: ds9's default, physical. Image = 0.5 physical + LTV.
    const Ds9ReadResult read = readDs9Regions("circle(30,60,4)\nimage;circle(30,60,4)", c);
    FV_CHECK(read.regions.size() == 2 && read.warnings.empty());
    if (read.regions.size() == 2) {
        FV_CHECK_NEAR(read.regions[0].cx, 4.0, 1e-12);   // 0.5 * 30 - 10, from 1
        FV_CHECK_NEAR(read.regions[0].cy, 9.0, 1e-12);
        FV_CHECK_NEAR(read.regions[0].rx, 2.0, 1e-12);
        FV_CHECK_NEAR(read.regions[1].cx, 29.0, 1e-12);
    }
}

void checkSame(const Region& a, const Region& b, double tolerance) {
    FV_CHECK(a.shape == b.shape && a.name == b.name && a.style.showLabel == b.style.showLabel);
    FV_CHECK(a.style.color == b.style.color && a.style.lineWidth == b.style.lineWidth);
    if (a.shape == RegionShape::Point || a.shape == RegionShape::Text) FV_CHECK(a.markerSize == b.markerSize);
    // ds9 has one dash pattern: dotted and dash-dot come back dashed.
    FV_CHECK((a.style.effectiveLine() == LineStyle::Solid) == (b.style.effectiveLine() == LineStyle::Solid));
    FV_CHECK_NEAR(a.xMin, b.xMin, tolerance);
    FV_CHECK_NEAR(a.xMax, b.xMax, tolerance);
    FV_CHECK_NEAR(a.yMin, b.yMin, tolerance);
    FV_CHECK_NEAR(a.yMax, b.yMax, tolerance);
    FV_CHECK(a.points.size() == b.points.size());   // a polygon's or line's
    for (std::size_t i = 0; i < std::min(a.points.size(), b.points.size()); ++i) {
        FV_CHECK_NEAR(a.points[i].first, b.points[i].first, tolerance);
        FV_CHECK_NEAR(a.points[i].second, b.points[i].second, tolerance);
    }
    if (a.shape != RegionShape::Rectangle && a.shape != RegionShape::Polygon && a.shape != RegionShape::Line) {
        FV_CHECK_NEAR(a.cx, b.cx, tolerance);
        FV_CHECK_NEAR(a.cy, b.cy, tolerance);
    }
    if (a.shape == RegionShape::Ellipse || a.shape == RegionShape::Vector || a.shape == RegionShape::Text ||
        (a.shape == RegionShape::Rectangle && a.angle != 0.0))
        FV_CHECK_NEAR(std::remainder(a.angle - b.angle, 360.0), 0.0, 1e-4);
    FV_CHECK(a.marker == b.marker && a.arrowStart == b.arrowStart && a.arrowEnd == b.arrowEnd);
}

std::vector<Region> sample() {
    std::vector<Region> rs;
    Region box = Region::box(40, 50, 10, 6, 0);
    box.name = "DATASEC {A}";
    rs.push_back(box);
    Region turned = Region::box(40, 50, 10, 6, 25);
    turned.name = "turned";
    turned.style.color = {0, 128, 255, 255};
    turned.style.line = LineStyle::Dotted;
    rs.push_back(turned);
    Region e = Region::ellipse(30, 40, 8, 3, 120);
    e.name = "hidden label";
    e.style.showLabel = false;
    rs.push_back(e);
    Region c = Region::circle(45, 52, 4);
    c.name = "c";
    c.style.lineWidth = 3;
    rs.push_back(c);
    Region p = Region::polygon({{30, 30}, {50, 30}, {40, 45}});
    p.name = "p";
    rs.push_back(p);
    Region pt = Region::point(35, 36, PointMarker::BoxCircle, 9);
    pt.name = "pt";
    rs.push_back(pt);
    Region l = Region::line(30, 30, 60, 55, false, true);
    l.name = "l";
    rs.push_back(l);
    Region v = Region::vector(40, 40, 12, 200, true);
    v.name = "v";
    rs.push_back(v);
    Region t = Region::text(42, 44, "a 'note'", 30);
    t.markerSize = 12;
    rs.push_back(t);
    return rs;
}

void testImageRoundTrip() {
    const std::vector<Region> rs = sample();
    const Ds9WriteResult written = writeDs9Regions(rs, Ds9System::Image, {});
    FV_CHECK(written.warnings.empty());
    FV_CHECK(written.text.find("\nimage\n") != std::string::npos);
    FV_CHECK(written.text.find("box(41,51,10,6,0) # text=\"DATASEC {A}\"") != std::string::npos);
    FV_CHECK(written.text.find("tag={hidden label}") != std::string::npos);
    const Ds9ReadResult read = readDs9Regions(written.text, {});
    FV_CHECK(read.warnings.empty() && read.regions.size() == rs.size());
    for (std::size_t i = 0; i < std::min(rs.size(), read.regions.size()); ++i) checkSame(rs[i], read.regions[i], 1e-6);

    // An image turned a quarter in its frame: image (x, y) is frame (99 - y, x).
    Ds9Coordinates turned;
    turned.imageToFrame = {0.0, -1.0, 1.0, 0.0, 99.0, 0.0};
    const Ds9ReadResult one = readDs9Regions("image;box(11,21,4,2,0) # text={b}", turned);
    FV_CHECK(one.regions.size() == 1);
    if (!one.regions.empty()) {
        const Region& b = one.regions[0];
        FV_CHECK(b.isAxisRectangle());   // a quarter turn swaps the sides
        FV_CHECK_NEAR((b.xMin + b.xMax) / 2.0, 79.0, 1e-9);
        FV_CHECK_NEAR((b.yMin + b.yMax) / 2.0, 10.0, 1e-9);
        FV_CHECK_NEAR(b.width(), 2.0, 1e-9);
        FV_CHECK_NEAR(b.height(), 4.0, 1e-9);
    }
    const Ds9ReadResult back = readDs9Regions(writeDs9Regions(rs, Ds9System::Image, turned).text, turned);
    FV_CHECK(back.regions.size() == rs.size());
    for (std::size_t i = 0; i < std::min(rs.size(), back.regions.size()); ++i) checkSame(rs[i], back.regions[i], 1e-6);
}

/// A TAN projection of 101 x 101 pixels of 0.36″, centred on RA 150, Dec
/// 2 at pixel (50, 50); RA grows to the left unless `flipped`.
std::shared_ptr<const Wcs> skyWcs(const char* system, bool flipped) {
    Metadata h;
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, const char*>>{
             {"NAXIS", "2"},       {"NAXIS1", "101"},     {"NAXIS2", "101"},  {"CTYPE1", "RA---TAN"},
             {"CTYPE2", "DEC--TAN"}, {"CRPIX1", "51"},    {"CRPIX2", "51"},   {"CRVAL1", "150.0"},
             {"CRVAL2", "2.0"},    {"CD1_2", "0.0"},      {"CD2_1", "0.0"},   {"CD2_2", "1.0E-4"}})
        h.append({key, value, ""});
    h.append({"CD1_1", flipped ? "1.0E-4" : "-1.0E-4", ""});
    h.append({"RADESYS", system, ""});
    return std::make_shared<const Wcs>(Wcs::fromHeader(h));
}

void testSky() {
    if (!Wcs::available()) fv::test::skip("built without wcslib");
    const FrameWorld world = FrameWorld::fromHeader(skyWcs("ICRS", false), Affine2D{}, "test");
    FV_CHECK(world.wcs() && world.wcs()->celestialSystem() == "icrs");
    FV_CHECK(!ds9SkyUnavailable(&world).has_value());
    FV_CHECK(ds9SkyUnavailable(nullptr).has_value());
    Ds9Coordinates c;
    c.world = &world;
    c.referenceX = c.referenceY = 50.0;

    // 0.36″ a pixel: 36″ is 100 pixels. fk5 and icrs count as one.
    const Ds9ReadResult read = readDs9Regions("fk5\ncircle(150,2,36\")\nbox(10:00:00,+02:00:00,36\",18\",0) # text={b}\n"
                                              "ellipse(150d,2d,0.01d,0.6',30) # text={e}\n"
                                              "icrs;point(150,2.001) # text={pt}\nfk4;circle(150,2,1\")\n"
                                              "galactic;circle(150,2,1\")\nimage;circle(51,51,2\")",
                                              c);
    FV_CHECK(read.regions.size() == 5);
    FV_CHECK(warned(read.warnings, "line 6: fk4 coordinates need a header WCS in fk4"));
    FV_CHECK(warned(read.warnings, "line 7: galactic coordinates"));
    if (read.regions.size() == 5) {
        FV_CHECK_NEAR(read.regions[0].cx, 50.0, 1e-6);
        FV_CHECK_NEAR(read.regions[0].cy, 50.0, 1e-6);
        FV_CHECK_NEAR(read.regions[0].rx, 100.0, 1e-3);
        const Region& b = read.regions[1];
        FV_CHECK(b.isAxisRectangle());   // west is +x here: angle 0 stays 0
        FV_CHECK_NEAR(b.width(), 100.0, 1e-3);
        FV_CHECK_NEAR(b.height(), 50.0, 1e-3);
        FV_CHECK_NEAR(read.regions[2].angle, 30.0, 1e-4);
        FV_CHECK_NEAR(read.regions[2].ry, 100.0, 1e-3);
        FV_CHECK_NEAR(read.regions[3].cy, 60.0, 1e-3);   // 3.6″ north
        FV_CHECK_NEAR(read.regions[4].rx, 2.0 / 0.36, 1e-3);   // an angle in an image-coordinate file
    }

    // East to the right: ds9's sky angles turn the other way.
    const FrameWorld flipped = FrameWorld::fromHeader(skyWcs("FK5", true), Affine2D{}, "flipped");
    FV_CHECK(flipped.wcs() && flipped.wcs()->celestialSystem() == "fk5");
    Ds9Coordinates f;
    f.world = &flipped;
    const Ds9ReadResult turned = readDs9Regions("fk5;ellipse(150,2,10\",5\",30)", f);
    FV_CHECK(turned.regions.size() == 1);
    if (!turned.regions.empty()) FV_CHECK_NEAR(std::remainder(turned.regions[0].angle - 150.0, 360.0), 0.0, 1e-4);

    // A line with a width: arcseconds, which ds9 turns into pixels and cuts
    // down to a whole number.
    for (const Ds9Coordinates* coordinates : {&c, &f}) {
        const Region line = cut(40, 50, 64, 68, 5);
        const Ds9WriteResult written = writeDs9Regions(std::vector{line}, Ds9System::Sky, *coordinates);
        const std::vector<double> p = projectionIn(written.text);
        FV_CHECK(p.size() == 5 && static_cast<int>(p[4] / 0.36) == 5 && written.text.find("\")") != std::string::npos);
        const Ds9ReadResult back = readDs9Regions(written.text, *coordinates);
        FV_CHECK(back.regions.size() == 1);
        if (back.regions.empty()) continue;
        FV_CHECK_NEAR(back.regions[0].across, 5.0, 0.02);
        FV_CHECK_NEAR(back.regions[0].points[0].first, 40.0, 0.02);
        FV_CHECK_NEAR(back.regions[0].points[1].second, 68.0, 0.02);
    }

    // Written in the header's system and read back.
    for (const Ds9Coordinates* coordinates : {&c, &f}) {
        const std::vector<Region> rs = sample();
        const Ds9WriteResult written = writeDs9Regions(rs, Ds9System::Sky, *coordinates);
        FV_CHECK(written.warnings.empty());
        const Ds9ReadResult back = readDs9Regions(written.text, *coordinates);
        FV_CHECK(back.warnings.empty() && back.regions.size() == rs.size());
        for (std::size_t i = 0; i < std::min(rs.size(), back.regions.size()); ++i) checkSame(rs[i], back.regions[i], 1e-3);
    }
}

} // namespace

int main() {
    fv::test::run("image coordinates", testImage);
    fv::test::run("bad lines", testBadLines);
    fv::test::run("lines with a width are projections", testProjection);
    fv::test::run("physical coordinates", testPhysical);
    fv::test::run("image round trip", testImageRoundTrip);
    fv::test::run("sky coordinates", testSky);
    return fv::test::report();
}
