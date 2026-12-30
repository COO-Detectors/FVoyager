#include "fv/core/Roi.h"

#include "fv/core/FrameServer.h"
#include "fv/core/ImagePlane.h"

#include "Statistics.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <utility>

namespace fv {

const std::vector<Rgba>& roiColors() {
    static const std::vector<Rgba> list{{255, 200, 0, 255},   {255, 80, 200, 255},  {150, 255, 80, 255},
                                        {180, 140, 255, 255}, {90, 150, 255, 255},  {255, 140, 0, 255}};
    return list;
}

RegionStyle roiStyle(const std::vector<Region>& others) {
    std::vector<Rgba> used;
    for (const Region& r : others)
        if (r.source == kRoiSource) used.push_back(r.style.color);
    RegionStyle style;
    style.color = leastUsedColor(roiColors(), used);
    return style;
}

Region snappedToPixels(Region region) {
    if (region.shape == RegionShape::Circle || region.shape == RegionShape::Ellipse) {
        // Centre and radii in half-pixel steps: a centre on a pixel or on a
        // pixel corner, so the pixels inside are symmetric about it.
        auto half = [](double v) { return std::round(2.0 * v) / 2.0; };
        region.cx = half(region.cx);
        region.cy = half(region.cy);
        region.rx = std::max(half(std::abs(region.rx)), 0.5);
        region.ry = region.shape == RegionShape::Circle ? region.rx : std::max(half(std::abs(region.ry)), 0.5);
        region.updateBounds();
        return region;
    }
    // Nearest pixel edge: k + 0.5 for integer k.
    auto edge = [](double v) { return std::round(v - 0.5) + 0.5; };
    // Less than a pixel after snapping: the pixel holding the centre.
    auto snap = [&](double a, double b, double& lo, double& hi) {
        lo = edge(std::min(a, b));
        hi = edge(std::max(a, b));
        if (hi < lo + 1.0) {
            const double centre = std::round(0.5 * (a + b));
            lo = centre - 0.5;
            hi = centre + 0.5;
        }
    };
    snap(region.xMin, region.xMax, region.xMin, region.xMax);
    snap(region.yMin, region.yMax, region.yMin, region.yMax);
    // A drag in the window sets the edges only.
    region.cx = 0.5 * (region.xMin + region.xMax);
    region.cy = 0.5 * (region.yMin + region.yMax);
    return region;
}

std::string nextRoiName(const std::vector<Region>& rois) {
    for (int i = 1;; ++i) {
        std::string name = "roi" + std::to_string(i);
        if (std::none_of(rois.begin(), rois.end(), [&](const Region& r) { return r.name == name; })) return name;
    }
}

PixelRect layerPixelsInside(const Layer& layer, const Region& rect) {
    if (!layer.hasPixels() || !layer.toFrame.invertible()) return {};
    const Bounds inLayer = mapBounds(layer.toFrame.inverse(), Bounds{rect.xMin, rect.xMax, rect.yMin, rect.yMax, true});
    // Centres i with lo <= i <= hi; a small tolerance absorbs rounding in the map.
    constexpr double eps = 1e-9;
    // (ROI edges are snapped to half integers, so no centre lies on an edge.)
    const PixelRect inside{static_cast<long long>(std::ceil(inLayer.xMin - eps)),
                           static_cast<long long>(std::floor(inLayer.xMax + eps)),
                           static_cast<long long>(std::ceil(inLayer.yMin - eps)),
                           static_cast<long long>(std::floor(inLayer.yMax + eps))};
    return inside.intersected(layer.shownPixels());
}

double ImageMoments::major() const {
    return std::sqrt((xx + yy) / 2.0 + std::hypot((xx - yy) / 2.0, xy));
}

double ImageMoments::minor() const {
    // Rounding can take a line's width just below 0.
    const double v = (xx + yy) / 2.0 - std::hypot((xx - yy) / 2.0, xy);
    return std::isnan(v) ? v : std::sqrt(std::max(v, 0.0));
}

double ImageMoments::ellipticity() const {
    return major() > 0.0 ? 1.0 - minor() / major() : kNaN;
}

double ImageMoments::angle() const {
    if (!(std::hypot(xx - yy, 2.0 * xy) > 1e-9 * (xx + yy))) return kNaN;   // NaN too
    const double degrees = std::atan2(2.0 * xy, xx - yy) / 2.0 * 180.0 / std::numbers::pi;
    return degrees <= -90.0 ? 90.0 : degrees;
}

namespace {

ImageMoments imageMoments(const Frame& frame, const Region& roi, std::size_t plane) {
    // Calls fn(layer, layer pixel, value) for each valid pixel that `wanted`
    // takes by its place: asked first, as reading the value costs more.
    const auto each = [&](auto&& wanted, auto&& fn) {
        for (const Layer& layer : frame.layers()) {
            if (!layer.visible || !layer.document || plane >= layer.document->planeCount()) continue;
            const PlaneView view = planeView(*layer.document, plane);
            forEachPixelInside(layer, roi, [&](long long x, long long y) {
                if (!wanted(layer, x, y)) return;
                if (const auto v = sampleAt(view, static_cast<std::size_t>(x), static_cast<std::size_t>(y));
                    v && std::isfinite(*v))
                    fn(layer, x, y, *v);
            });
        }
    };
    // The ROI's edge: a neighbour (in the layer) is outside it. An edge cut off by
    // the image's own does not count, unless there is no other.
    constexpr std::array<std::pair<int, int>, 4> kNeighbours{{{-1, 0}, {1, 0}, {0, -1}, {0, 1}}};
    std::vector<double> edge;
    const bool rectangle = roi.isAxisRectangle();
    const auto onEdge = [&](const Layer& layer, long long x, long long y) {
        for (const auto& [dx, dy] : kNeighbours) {
            const auto [fx, fy] = layer.toFrame.apply(static_cast<double>(x + dx), static_cast<double>(y + dy));
            const bool inside = rectangle ? fx > roi.xMin && fx < roi.xMax && fy > roi.yMin && fy < roi.yMax
                                          : roi.contains(fx, fy);
            if (!inside) return true;
        }
        return false;
    };
    const auto everywhere = [](const Layer&, long long, long long) { return true; };
    const auto keep = [&](const Layer&, long long, long long, double v) { edge.push_back(v); };
    each(onEdge, keep);
    ImageMoments m;
    if (edge.empty()) each(everywhere, keep);
    if (edge.empty()) return m;
    m.background = detail::medianInPlace(edge.begin(), edge.end());
    for (double& v : edge) v = std::abs(v - m.background);
    m.noise = detail::medianInPlace(edge.begin(), edge.end()) * RoiStats::kMadToSigma;

    // About the ROI's centre: stable far from the origin.
    const double cx = (roi.xMin + roi.xMax) / 2.0, cy = (roi.yMin + roi.yMax) / 2.0;
    double sum = 0.0, sx = 0.0, sy = 0.0, sxx = 0.0, syy = 0.0, sxy = 0.0;
    each(everywhere, [&](const Layer& layer, long long x, long long y, double v) {
        const double w = v - m.background;
        if (!(w > ImageMoments::kThreshold * m.noise)) return;
        const auto [fx, fy] = layer.toFrame.apply(static_cast<double>(x), static_cast<double>(y));
        const double dx = fx - cx, dy = fy - cy;
        ++m.count;
        sum += w;
        sx += w * dx;
        sy += w * dy;
        sxx += w * dx * dx;
        syy += w * dy * dy;
        sxy += w * dx * dy;
    });
    if (m.count == 0) return m;
    const double mx = sx / sum, my = sy / sum;
    m.flux = sum;
    m.x = cx + mx;
    m.y = cy + my;
    m.xx = std::max(0.0, sxx / sum - mx * mx);
    m.yy = std::max(0.0, syy / sum - my * my);
    m.xy = sxy / sum - mx * my;
    return m;
}

} // namespace

RoiStats roiStats(const Frame& frame, const Region& roi, std::size_t plane) {
    if (const std::shared_ptr<FrameServer> server = frameServer(frame)) return server->stats(frame, roi, plane);
    RoiStats stats;
    std::vector<double> values;
    for (const Layer& layer : frame.layers()) {
        if (!layer.visible || !layer.document || plane >= layer.document->planeCount()) continue;
        const PixelRect p = layerPixelsInside(layer, roi);
        if (p.empty()) continue;
        const PlaneView view = planeView(*layer.document, plane);
        values.reserve(values.size() + static_cast<std::size_t>(p.width() * p.height()));
        forEachPixelInside(layer, roi, [&](long long x, long long y) {
            ++stats.pixels;
            if (const auto v = sampleAt(view, static_cast<std::size_t>(x), static_cast<std::size_t>(y));
                v && std::isfinite(*v))
                values.push_back(*v);
        });
    }
    stats.count = values.size();
    if (values.empty()) return stats;

    double sum = 0.0;
    double lo = values.front();
    double hi = values.front();
    for (double v : values) {
        sum += v;
        lo = std::min(lo, v);
        hi = std::max(hi, v);
    }
    const double n = static_cast<double>(values.size());
    const double mean = sum / n;
    double squares = 0.0, cubes = 0.0, fourths = 0.0;   // two-pass: stable for large offsets
    for (double v : values) {
        const double d = v - mean, d2 = d * d;
        squares += d2;
        cubes += d2 * d;
        fourths += d2 * d2;
    }

    const double median = detail::medianInPlace(values.begin(), values.end());

    // MAD: median of |v - median|, reusing the buffer (order no longer needed).
    for (double& v : values) v = std::abs(v - median);
    const double mad = detail::medianInPlace(values.begin(), values.end());

    stats.sum = sum;
    stats.mean = mean;
    stats.median = median;
    stats.stddev = std::sqrt(squares / n);
    stats.mad = mad;
    stats.madStd = mad * RoiStats::kMadToSigma;
    const double m2 = squares / n;
    if (m2 > 0.0) {
        stats.skewness = (cubes / n) / std::pow(m2, 1.5);
        stats.kurtosis = (fourths / n) / (m2 * m2) - 3.0;
    }
    stats.min = lo;
    stats.max = hi;
    stats.moments = imageMoments(frame, roi, plane);
    return stats;
}

std::shared_ptr<MemoryTable> roiTable(const std::vector<Region>& rois, const std::vector<RoiStats>& stats) {
    auto out = std::make_shared<MemoryTable>("ROI statistics");
    const auto text = [&](const char* name, const auto& value) {
        std::vector<std::string> v;
        for (const Region& r : rois) v.push_back(value(r));
        out->addColumn(name, std::move(v));
    };
    const auto place = [&](const char* name, const char* unit, const auto& value) {
        std::vector<double> v;
        for (const Region& r : rois) v.push_back(value(r));
        out->addColumn(name, std::move(v), unit);
    };
    const RoiStats none;
    const auto of = [&](std::size_t i) -> const RoiStats& { return i < stats.size() ? stats[i] : none; };
    const auto count = [&](const char* name, std::size_t RoiStats::*what) {
        std::vector<std::int64_t> v;
        for (std::size_t i = 0; i < rois.size(); ++i) v.push_back(static_cast<std::int64_t>(of(i).*what));
        out->addColumn(name, std::move(v), "px");
    };
    const auto statistic = [&](const char* name, const char* unit, const auto& value) {
        std::vector<double> v;
        for (std::size_t i = 0; i < rois.size(); ++i) v.push_back(value(of(i)));
        out->addColumn(name, std::move(v), unit);
    };
    text("name", [](const Region& r) { return r.name; });
    text("shape", [](const Region& r) { return std::string(regionShapeName(r.shape)); });
    // The edges: a rectangle of whole pixels has them at half integers.
    place("x_min", "px", [](const Region& r) { return r.xMin; });
    place("x_max", "px", [](const Region& r) { return r.xMax; });
    place("y_min", "px", [](const Region& r) { return r.yMin; });
    place("y_max", "px", [](const Region& r) { return r.yMax; });
    place("rotation", "deg", [](const Region& r) { return r.angle; });
    count("pixels", &RoiStats::pixels);
    count("valid", &RoiStats::count);
    statistic("mean", "", [](const RoiStats& s) { return s.mean; });
    statistic("median", "", [](const RoiStats& s) { return s.median; });
    statistic("std", "", [](const RoiStats& s) { return s.stddev; });
    statistic("mad_std", "", [](const RoiStats& s) { return s.madStd; });
    statistic("skewness", "", [](const RoiStats& s) { return s.skewness; });
    statistic("kurtosis", "", [](const RoiStats& s) { return s.kurtosis; });
    statistic("min", "", [](const RoiStats& s) { return s.min; });
    statistic("max", "", [](const RoiStats& s) { return s.max; });
    statistic("sum", "", [](const RoiStats& s) { return s.sum; });
    statistic("source_x", "px", [](const RoiStats& s) { return s.moments.x; });
    statistic("source_y", "px", [](const RoiStats& s) { return s.moments.y; });
    statistic("source_major", "px", [](const RoiStats& s) { return s.moments.major(); });
    statistic("source_minor", "px", [](const RoiStats& s) { return s.moments.minor(); });
    statistic("source_angle", "deg", [](const RoiStats& s) { return s.moments.angle(); });
    statistic("source_ellipticity", "", [](const RoiStats& s) { return s.moments.ellipticity(); });
    return out;
}

} // namespace fv
