#include "fv/core/remote/RoiSync.h"

#include "fv/core/Roi.h"
#include "fv/core/remote/RemoteClient.h"

#include <algorithm>

namespace fv::remote {

namespace {

const Region* named(const std::vector<Region>& rois, const std::string& name) {
    const auto it = std::find_if(rois.begin(), rois.end(), [&](const Region& r) { return r.name == name; });
    return it == rois.end() ? nullptr : &*it;
}

/// Both absent, or both there and the same.
bool same(const Region* a, const Region* b) {
    return a && b ? sameRoi(*a, *b) : a == b;
}

} // namespace

bool sameRoi(const Region& a, const Region& b) {
    if (a.shape != b.shape || a.visible != b.visible || a.description != b.description) return false;
    if (a.style.color != b.style.color || a.style.fill != b.style.fill || a.style.line != b.style.line ||
        a.style.lineWidth != b.style.lineWidth)
        return false;
    if (a.shape == RegionShape::Rectangle)
        return a.xMin == b.xMin && a.xMax == b.xMax && a.yMin == b.yMin && a.yMax == b.yMax && a.angle == b.angle;
    return a.cx == b.cx && a.cy == b.cy && a.rx == b.rx && a.ry == b.ry && a.angle == b.angle;
}

RoiChanges roiChanges(const std::vector<Region>& from, const std::vector<Region>& to) {
    RoiChanges out;
    for (const Region& r : to)
        if (!same(named(from, r.name), &r)) out.set.push_back(r);
    for (const Region& r : from)
        if (!named(to, r.name)) out.removed.push_back(r.name);
    return out;
}

std::vector<Region> mergedRois(const std::optional<std::vector<Region>>& known, const std::vector<Region>& here,
                               const std::vector<Region>& there) {
    const std::vector<Region> none;
    const std::vector<Region>& before = known ? *known : none;
    std::vector<Region> out, renamed;
    for (const Region& t : there) {
        const Region* h = named(here, t.name);
        const Region* b = named(before, t.name);
        if (!h) {
            if (!same(b, &t)) out.push_back(t);   // new or changed there; else deleted here
        } else if (same(h, &t) || same(h, b)) {
            out.push_back(t);
        } else if (b) {
            out.push_back(*h);   // changed here, and perhaps there too
        } else {                 // two of one name, drawn apart
            out.push_back(t);
            renamed.push_back(*h);
        }
    }
    for (const Region& h : here)
        if (!named(there, h.name) && !same(named(before, h.name), &h)) out.push_back(h);   // else deleted there
    for (Region& r : renamed) {
        std::vector<Region> taken = out;
        taken.insert(taken.end(), here.begin(), here.end());
        taken.insert(taken.end(), before.begin(), before.end());
        r.name = nextRoiName(taken);
        out.push_back(std::move(r));
    }
    return out;
}

std::vector<Region> exchangeRois(RemoteClient& client, const std::string& target,
                                 const std::optional<std::vector<Region>>& known, const std::vector<Region>& here) {
    std::vector<Region> there = client.regions(target);
    std::erase_if(there, [](const Region& r) { return r.source != kRoiSource; });
    std::vector<Region> out = mergedRois(known, here, there);
    const RoiChanges send = roiChanges(there, out);
    for (const std::string& name : send.removed) {
        try {
            client.removeRoi(target, name);
        } catch (const RemoteError& e) {
            if (e.code() != RemoteError::Code::NotFound) throw;   // gone there meanwhile: as wanted
        }
    }
    for (const Region& r : send.set) {
        const Region stored = client.setRoi(target, r, /*replaceStyle=*/true);
        *std::find_if(out.begin(), out.end(), [&](const Region& o) { return o.name == r.name; }) = stored;
    }
    return out;
}

} // namespace fv::remote
