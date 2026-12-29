#pragma once

// Region geometry shared by fvcore's sources. Not installed.

#include "fv/core/Geometry.h"
#include "fv/core/Region.h"

#include <cmath>
#include <numbers>
#include <utility>

namespace fv::detail {

inline constexpr double kDegree = std::numbers::pi / 180.0;

/// A direction `angle` degrees from +x through t's linear part: its new
/// angle, and how much a unit length along it grows.
inline std::pair<double, double> mapDirection(const Affine2D& t, double angle) {
    const double ux = std::cos(angle * kDegree), uy = std::sin(angle * kDegree);
    const double vx = t.a * ux + t.b * uy, vy = t.c * ux + t.d * uy;
    return {std::atan2(vy, vx) / kDegree, std::hypot(vx, vy)};
}

/// A rectangle mapped through `t` as a box: centre, sides and angle, so an
/// unrotated box under a rotation turns rather than growing to its
/// bounding box.
inline Region mapBox(Region box, const Affine2D& t) {
    const auto [x, y] = t.apply((box.xMin + box.xMax) / 2.0, (box.yMin + box.yMax) / 2.0);
    const auto [angle, alongX] = mapDirection(t, box.angle);
    const double w = box.width() * alongX, h = box.height() * mapDirection(t, box.angle + 90.0).second;
    box.xMin = x - w / 2.0;
    box.xMax = x + w / 2.0;
    box.yMin = y - h / 2.0;
    box.yMax = y + h / 2.0;
    box.cx = x;
    box.cy = y;
    box.angle = angle;
    return box;
}

} // namespace fv::detail
