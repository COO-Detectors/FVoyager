#include "fv/core/io/FilePixels.h"

#include "../Statistics.h"
#include "../TileCache.h"

#include "fv/core/Error.h"
#include "fv/core/Analysis.h"
#include "fv/core/Fourier.h"
#include "fv/core/ImageMath.h"
#include "fv/core/Roi.h"
#include "fv/core/io/FileCache.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <limits>
#include <map>
#include <mutex>
#include <string>
#include <stdexcept>
#include <thread>

#if defined(_WIN32)
#include <windows.h>
#elif defined(__APPLE__)
#include <sys/sysctl.h>
#include <sys/types.h>
#else
#include <unistd.h>
#endif

namespace fv::io {

namespace {

constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();

std::mutex& limitsMutex() {
    static std::mutex m;
    return m;
}
ReadLimits& limitsValue() {
    static ReadLimits l;
    return l;
}

/// dip type and bytes per pixel of an entry as read whole.
std::pair<dip::DataType, std::size_t> pixelOf(const DataSourceEntry& e) {
    std::string t = e.pixelTypeName();
    if (t.starts_with("enum ")) t.erase(0, 5);
    static const std::string complexSuffix = " (complex)";   // MATLAB: the class of its two parts
    const bool complexParts = t.ends_with(complexSuffix);
    if (complexParts) t.erase(t.size() - complexSuffix.size());
    if ((complexParts && t == "single") || t == "complex64" || t == "complex32") return {dip::DT_SCOMPLEX, 8};
    if (complexParts || t.starts_with("complex")) return {dip::DT_DCOMPLEX, 16};
    static const std::pair<const char*, std::pair<dip::DataType, std::size_t>> names[] = {
        {"uint8", {dip::DT_UINT8, 1}},     {"int8", {dip::DT_SINT8, 1}},     {"uint16", {dip::DT_UINT16, 2}},
        {"int16", {dip::DT_SINT16, 2}},    {"uint32", {dip::DT_UINT32, 4}},  {"int32", {dip::DT_SINT32, 4}},
        {"uint64", {dip::DT_UINT64, 8}},   {"int64", {dip::DT_SINT64, 8}},   {"float32", {dip::DT_SFLOAT, 4}},
        {"float64", {dip::DT_DFLOAT, 8}},  {"single", {dip::DT_SFLOAT, 4}},  {"double", {dip::DT_DFLOAT, 8}},
        {"float16", {dip::DT_SFLOAT, 4}},  {"bool", {dip::DT_BIN, 1}},       {"logical", {dip::DT_BIN, 1}}};
    for (const auto& [name, p] : names)
        if (t == name) return p;
    return {dip::DT_DFLOAT, 8};   // unknown: as if double
}

/// One plane of `image` as a 2-D view (dimensions 2.. as one index, the first fastest).
dip::Image planeOf(const dip::Image& image, std::size_t plane) {
    const dip::uint nd = image.Dimensionality();
    if (nd <= 2) return image;
    dip::RangeArray ranges(nd);
    std::size_t rest = plane;
    for (dip::uint d = 2; d < nd; ++d) {
        ranges[d] = dip::Range(static_cast<dip::sint>(rest % image.Size(d)));
        rest /= image.Size(d);
    }
    dip::Image view = image.At(ranges);
    for (dip::uint d = nd; d-- > 2;) view.Squeeze(d);   // not a width or height of 1
    return view;
}

} // namespace

// --- limits ---------------------------------------------------------------------

std::size_t physicalMemory() {
#if defined(_WIN32)
    MEMORYSTATUSEX status{};
    status.dwLength = sizeof status;
    return GlobalMemoryStatusEx(&status) ? static_cast<std::size_t>(status.ullTotalPhys) : 0;
#elif defined(__APPLE__)
    std::uint64_t bytes = 0;
    std::size_t size = sizeof bytes;
    return sysctlbyname("hw.memsize", &bytes, &size, nullptr, 0) == 0 ? static_cast<std::size_t>(bytes) : 0;
#else
    const long pages = sysconf(_SC_PHYS_PAGES);
    const long page = sysconf(_SC_PAGE_SIZE);
    return pages > 0 && page > 0 ? static_cast<std::size_t>(pages) * static_cast<std::size_t>(page) : 0;
#endif
}

namespace {
std::size_t share(double percent) {
    const std::size_t memory = physicalMemory();
    if (memory == 0) return std::size_t{4} << 30;   // unknown: as if 20 % of 20 GB
    return static_cast<std::size_t>(static_cast<double>(memory) * std::max(percent, 0.0) / 100.0);
}
} // namespace

std::size_t ReadLimits::partsAbove() const {
    return partsPercent <= 0 ? std::numeric_limits<std::size_t>::max() : share(partsPercent);
}
std::size_t ReadLimits::wholeLimit() const { return share(wholePercent); }

void ReadLimits::set(const ReadLimits& limits) {
    // Shares of memory, 0-100 % (the settings check their own, narrower,
    // ranges); not numbers: the defaults.
    ReadLimits checked;
    if (std::isfinite(limits.partsPercent)) checked.partsPercent = std::clamp(limits.partsPercent, 0.0, 100.0);
    if (std::isfinite(limits.wholePercent)) checked.wholePercent = std::clamp(limits.wholePercent, 0.0, 100.0);
    const std::lock_guard lock(limitsMutex());
    limitsValue() = checked;
}

ReadLimits ReadLimits::current() {
    const std::lock_guard lock(limitsMutex());
    return limitsValue();
}

std::size_t imageBytes(const DataSourceEntry& entry) {
    if (!entry.hasImageData()) return 0;
    double n = static_cast<double>(pixelOf(entry).second);
    for (long long a : entry.axes) n *= static_cast<double>(std::max(a, 0LL));
    return static_cast<std::size_t>(n);
}

std::string formatBytes(std::size_t bytes) {
    char text[32];
    const double b = static_cast<double>(bytes);
    if (b >= 1e9) std::snprintf(text, sizeof text, "%.1f GB", b / 1e9);
    else if (b >= 1e6) std::snprintf(text, sizeof text, "%.0f MB", b / 1e6);
    else std::snprintf(text, sizeof text, "%.0f kB", b / 1e3);
    return text;
}

namespace {
std::string percentText(double p) {
    char text[32];
    std::snprintf(text, sizeof text, "%g", p);
    return text;
}
} // namespace

std::string tooLargeMessage(const std::string& what, std::size_t bytes) {
    const ReadLimits limits = ReadLimits::current();
    return what + " is " + formatBytes(bytes) + ", more than may be read whole (" + formatBytes(limits.wholeLimit()) +
           ", " + percentText(limits.wholePercent) + " % of memory: the setting files.whole_read_limit). Ask for a region instead (an ROI's data, or a "
           "cut-out), or raise the limit.";
}

bool readsInParts(const DataSource& file, int hdu) {
    if (hdu < 0 || hdu >= static_cast<int>(file.hdus().size())) return false;
    const DataSourceEntry& e = file.hdus()[static_cast<std::size_t>(hdu)];
    return e.hasImageData() && e.axes.size() >= 2 && imageBytes(e) > std::min(ReadLimits::current().partsAbove(), file.partsAbove(hdu)) &&
           file.canReadRegion(hdu);
}

// --- tiles ----------------------------------------------------------------------

namespace {

/// Halves cw × ch pixels (both even) by `method`, with no data around the
/// edges for one that reaches past its blocks.
void halve(const Downsampler& method, const std::vector<float>& cur, std::size_t cw, std::size_t ch, float* out) {
    const std::size_t m = method.margin();
    if (m == 0) {
        method.downsample(cur.data(), out, cw / 2, ch / 2);
        return;
    }
    const std::size_t pw = cw + 2 * m;
    std::vector<float> padded(pw * (ch + 2 * m), kNaN);
    for (std::size_t y = 0; y < ch; ++y) std::copy_n(cur.data() + y * cw, cw, padded.data() + (y + m) * pw + m);
    method.downsample(padded.data(), out, cw / 2, ch / 2);
}

} // namespace

/// The tiles of one plane, cached for all sources of that plane: level 0
/// and the samples once, the exact coarser levels under one id per
/// downsampling method.
struct FilePixels::Plane {
    std::string path;
    int hdu = -1;
    std::size_t plane = 0;
    std::shared_ptr<const math::PixelExpression> values;   // unset: as stored
    std::vector<std::pair<std::size_t, std::size_t>> sizes;
    std::uint64_t fullId = detail::nextTileSourceId();
    std::uint64_t sampleId = detail::nextTileSourceId();
    std::mutex methodsMutex;
    std::map<std::string, std::uint64_t> methodIds;

    ~Plane() {
        detail::TileCache::instance().removePyramid(fullId);
        detail::TileCache::instance().removePyramid(sampleId);
        for (const auto& [name, id] : methodIds) detail::TileCache::instance().removePyramid(id);
    }

    std::uint64_t methodId(const std::string& name) {
        const std::lock_guard lock(methodsMutex);
        const auto [it, added] = methodIds.try_emplace(name, 0);
        if (added) it->second = detail::nextTileSourceId();
        return it->second;
    }

    std::size_t width(std::size_t level) const { return sizes.at(level).first; }
    std::size_t height(std::size_t level) const { return sizes.at(level).second; }
    std::size_t tilesX(std::size_t level) const { return (width(level) + TileSource::kTileSize - 1) / TileSource::kTileSize; }
    std::size_t tilesY(std::size_t level) const { return (height(level) + TileSource::kTileSize - 1) / TileSource::kTileSize; }
    bool inside(const TileIndex& t) const { return t.level < sizes.size() && t.tx < tilesX(t.level) && t.ty < tilesY(t.level); }

    std::shared_ptr<const PyramidTile> cachedSample(const TileIndex& t) const {
        return detail::TileCache::instance().find({sampleId, t.level, t.tx, t.ty});
    }
    /// `id` is the method's (methodId).
    std::shared_ptr<const PyramidTile> cachedExact(const TileIndex& t, std::uint64_t id) const {
        return detail::TileCache::instance().find({t.level == 0 ? fullId : id, t.level, t.tx, t.ty});
    }

    std::shared_ptr<PyramidTile> blankTile(const TileIndex& t) const {
        auto tile = std::make_shared<PyramidTile>();
        tile->width = std::min(TileSource::kTileSize, width(t.level) - t.tx * TileSource::kTileSize);
        tile->height = std::min(TileSource::kTileSize, height(t.level) - t.ty * TileSource::kTileSize);
        tile->data.assign(tile->width * tile->height, kNaN);
        return tile;
    }

    /// Every 2^level-th pixel of the file under the tile: quick, as only
    /// those rows are read.
    std::shared_ptr<const PyramidTile> sample(const TileIndex& t) const {
        if (auto found = cachedSample(t)) return found;
        auto tile = blankTile(t);
        const std::size_t step = TileSource::scale(t.level);
        const std::size_t x0 = t.tx * TileSource::kTileSize * step, y0 = t.ty * TileSource::kTileSize * step;
        const std::size_t w = std::min(tile->width * step, width(0) - x0);
        const std::size_t h = std::min(tile->height * step, height(0) - y0);
        const FileCache::Lease file = FileCache::shared().open(path);
        file->readRegion(hdu, plane, x0, y0, w, h, step, tile->data.data());
        if (values) values->apply(tile->data.data(), tile->data.size());
        return detail::TileCache::instance().insert({sampleId, t.level, t.tx, t.ty}, std::move(tile));
    }

    /// Level 0 from the file; higher levels by `method` (its id: methodId)
    /// from the level below.
    std::shared_ptr<const PyramidTile> exact(const TileIndex& t, const Downsampler& method, std::uint64_t id) const {
        if (auto found = cachedExact(t, id)) return found;
        auto tile = blankTile(t);
        const std::size_t x0 = t.tx * TileSource::kTileSize, y0 = t.ty * TileSource::kTileSize;
        if (t.level == 0) {
            const FileCache::Lease file = FileCache::shared().open(path);
            file->readRegion(hdu, plane, x0, y0, tile->width, tile->height, 1, tile->data.data());
            if (values) values->apply(tile->data.data(), tile->data.size());
        } else {
            const std::size_t inW = 2 * tile->width, inH = 2 * tile->height;
            std::vector<float> in(inW * inH, kNaN);
            // The four tiles below (or fewer, at the edges).
            for (std::size_t dy = 0; dy < 2; ++dy)
                for (std::size_t dx = 0; dx < 2; ++dx) {
                    const TileIndex below{t.level - 1, 2 * t.tx + dx, 2 * t.ty + dy};
                    if (!inside(below)) continue;
                    const auto b = exact(below, method, id);
                    for (std::size_t y = 0; y < b->height; ++y) {
                        const float* src = b->data.data() + y * b->width;
                        std::copy(src, src + b->width,
                                  in.data() + (dy * TileSource::kTileSize + y) * inW + dx * TileSource::kTileSize);
                    }
                }
            halve(method, in, inW, inH, tile->data.data());
        }
        return detail::TileCache::instance().insert({t.level == 0 ? fullId : id, t.level, t.tx, t.ty}, std::move(tile));
    }
};

namespace {

class FileTileSource final : public TileSource, public std::enable_shared_from_this<FileTileSource> {
public:
    FileTileSource(const std::shared_ptr<FilePixels::Plane>& plane, std::shared_ptr<const Downsampler> method)
        : plane_(plane), method_(std::move(method)), methodId_(plane->methodId(method_->name())),
          id_(detail::nextTileSourceId()) {}

    std::size_t levelCount() const override { return plane_->sizes.size(); }
    std::size_t width(std::size_t level) const override { return plane_->width(level); }
    std::size_t height(std::size_t level) const override { return plane_->height(level); }

    PlaneView readyTile(const TileIndex& index, std::shared_ptr<const void>& keep) const override {
        keep.reset();
        if (!plane_->inside(index)) return {};
        auto t = plane_->cachedExact(index, methodId_);
        if (!t && index.level > 0) t = plane_->cachedSample(index);
        if (!t) return {};
        const PlaneView view = t->view();
        keep = std::move(t);
        return view;
    }

    bool settled(const TileIndex& index) const override {
        if (!plane_->inside(index) || plane_->cachedExact(index, methodId_)) return true;
        return index.level > FilePixels::kExactLevels || method_->strided();   // its sample is all there is
    }

    void request(std::vector<TileIndex> tiles, std::function<void()> onReady) const override {
        const std::weak_ptr<const FileTileSource> self = weak_from_this();
        auto callback = std::make_shared<const std::function<void()>>(std::move(onReady));
        std::vector<detail::TileWorkers::Job> jobs;
        const auto job = [&](const TileIndex& t, bool sampled) {
            jobs.push_back({id_,
                            [self, t, sampled] {
                                const auto source = self.lock();
                                if (!source) return false;
                                if (sampled) source->plane_->sample(t);
                                else source->plane_->exact(t, *source->method_, source->methodId_);
                                return true;
                            },
                            callback});
        };
        // A quick sample of every tile first, then exact tiles where they
        // cost a bounded read (a strided method's are the samples).
        for (const TileIndex& t : tiles) {
            if (!plane_->inside(t) || plane_->cachedExact(t, methodId_)) continue;
            if (t.level == 0) job(t, false);
            else if (!plane_->cachedSample(t)) job(t, true);
        }
        if (!method_->strided())
            for (const TileIndex& t : tiles)
                if (plane_->inside(t) && t.level > 0 && t.level <= FilePixels::kExactLevels &&
                    !plane_->cachedExact(t, methodId_))
                    job(t, false);
        detail::TileWorkers::instance().replace(id_, std::move(jobs));
    }

    ~FileTileSource() override { detail::TileWorkers::instance().replace(id_, {}); }

private:
    std::shared_ptr<const FilePixels::Plane> plane_;
    std::shared_ptr<const Downsampler> method_;
    std::uint64_t methodId_;
    std::uint64_t id_;
};

/// A frame whose layers read in parts became cut-outs of what the
/// analysis needs, and all layers one plane: the local analyses then run
/// on it (at plane 0).
class FileFrameServer final : public FrameServer {
public:
    FrameHistogram histogram(const Frame& frame, std::size_t plane, const std::optional<Region>& area,
                             const HistogramSpec& spec) override {
        // Small parts: read them and count as for any image. Large ones (a
        // whole image read in parts): stream through them twice, without
        // holding them (rectangles only; other shapes read their box).
        std::size_t bytes = 0;
        for (const Layer& layer : frame.layers())
            if (filePixels(layer)) {
                const PixelRect r = area ? layerPixelsInside(layer, *area) : layer.shownPixels();
                bytes += static_cast<std::size_t>(r.width() * r.height()) * sizeof(float);
            }
        if (bytes <= kStreamAbove || (area && !area->isAxisRectangle()))
            return frameHistogram(local(frame, plane, area), 0, area, spec);
        return streamedHistogram(frame, plane, area, spec);
    }
    LineProfile profile(const Frame& frame, std::size_t plane, double x0, double y0, double x1, double y1,
                        double width, ProfileReduce reduce) override {
        const double reach = std::max(width, 1.0) / 2.0 + 1.0;
        Region box;
        box.xMin = std::min(x0, x1) - reach;
        box.xMax = std::max(x0, x1) + reach;
        box.yMin = std::min(y0, y1) - reach;
        box.yMax = std::max(y0, y1) + reach;
        return lineProfile(local(frame, plane, box), 0, x0, y0, x1, y1, width, reduce);
    }
    FrameRaster raster(const Frame& frame, std::size_t plane, const std::optional<Region>& area) override {
        return frameRaster(local(frame, plane, area), 0, area);
    }
    RoiStats stats(const Frame& frame, const Region& roi, std::size_t plane) override {
        return roiStats(local(frame, plane, roi), roi, 0);
    }

private:
    static constexpr std::size_t kStreamAbove = std::size_t{64} << 20;   ///< bytes of float pixels
    static constexpr std::size_t kStrip = std::size_t{8} << 20;          ///< pixels read at a time
    static constexpr std::size_t kSample = std::size_t{1} << 20;         ///< values to choose the bins from

    /// Calls fn(values, n) for the layers' pixels (in `area`, else shown) in
    /// strips: those read in parts from their files, the others at once.
    template <class F>
    static void forEachStrip(const Frame& frame, std::size_t plane, const std::optional<Region>& area, F&& fn) {
        std::vector<float> buffer;
        for (const Layer& layer : frame.layers()) {
            if (!layer.visible) continue;
            if (const auto pixels = filePixels(layer)) {
                if (plane >= pixels->planeCount()) continue;
                const PixelRect r = area ? layerPixelsInside(layer, *area) : layer.shownPixels();
                if (r.empty()) continue;
                const auto w = static_cast<std::size_t>(r.width());
                const std::size_t rows = std::max<std::size_t>(1, kStrip / w);
                for (long long y = r.y0; y <= r.y1; y += static_cast<long long>(rows)) {
                    const std::size_t h = std::min<std::size_t>(rows, static_cast<std::size_t>(r.y1 - y + 1));
                    buffer.resize(w * h);
                    {   // leased strip by strip, so tiles of the file are read in between
                        const FileCache::Lease file = FileCache::shared().open(pixels->path());
                        pixels->read(*file, plane, static_cast<std::size_t>(r.x0), static_cast<std::size_t>(y), w, h,
                                     1, buffer.data());
                    }
                    fn(buffer.data(), buffer.size());
                }
            } else if (layer.document) {
                Frame one;
                one.layers().push_back(layer);
                const std::vector<double> values = frameValues(one, plane, area);
                buffer.assign(values.begin(), values.end());
                fn(buffer.data(), buffer.size());
            }
        }
    }

    static FrameHistogram streamedHistogram(const Frame& frame, std::size_t plane, const std::optional<Region>& area,
                                            const HistogramSpec& spec) {
        // Pass 1: the range, the count, and every k-th value to choose the bins.
        double mn = std::numeric_limits<double>::infinity(), mx = -mn;
        std::uint64_t n = 0;
        std::size_t total = 0;
        for (const Layer& layer : frame.layers()) {
            const PixelRect r = area ? layerPixelsInside(layer, *area) : layer.shownPixels();
            total += static_cast<std::size_t>(std::max(0LL, r.width() * r.height()));
        }
        const std::size_t every = std::max<std::size_t>(1, total / kSample);
        std::vector<double> sample;
        std::size_t seen = 0;
        forEachStrip(frame, plane, area, [&](const float* v, std::size_t count) {
            for (std::size_t i = 0; i < count; ++i, ++seen) {
                if (std::isnan(v[i])) continue;
                ++n;
                mn = std::min(mn, static_cast<double>(v[i]));
                mx = std::max(mx, static_cast<double>(v[i]));
                if (seen % every == 0) sample.push_back(v[i]);
            }
        });
        FrameHistogram out;
        if (n) {
            out.low = mn;
            out.high = mx;
        }
        const std::size_t bins = fv::detail::chooseRange(out, sample, spec);
        // Pass 2: count into those bins, strip by strip.
        ValueHistogram h = valueHistogram({}, out.low, out.high, bins, false);
        std::vector<double> values;
        forEachStrip(frame, plane, area, [&](const float* v, std::size_t count) {
            values.clear();
            for (std::size_t i = 0; i < count; ++i)
                if (!std::isnan(v[i])) values.push_back(v[i]);
            const ValueHistogram part = valueHistogram(values, out.low, out.high, bins, false);
            h.total += part.total;
            h.below += part.below;
            h.above += part.above;
            for (std::size_t i = 0; i < part.counts.size() && i < h.counts.size(); ++i) h.counts[i] += part.counts[i];
        });
        if (spec.cumulative) {
            h.cumulative = true;
            double running = static_cast<double>(h.below);
            for (double& c : h.counts) c = running += c;
        }
        out.histogram = std::move(h);
        return out;
    }

    static Frame local(const Frame& frame, std::size_t plane, const std::optional<Region>& area) {
        Frame out;
        out.setLayoutName(frame.layoutName());
        for (const Layer& layer : frame.layers()) {
            Layer l = layer;
            if (const auto pixels = filePixels(layer)) {
                if (plane >= pixels->planeCount()) continue;
                PixelRect need = area ? layerPixelsInside(layer, *area) : layer.shownPixels();
                if (need.empty()) continue;
                l.document = pixels->readCutout(need, plane);
                l.remote.reset();
                // Cut-out pixel (0, 0) is layer pixel (x0, y0).
                l.toFrame.tx += l.toFrame.a * static_cast<double>(need.x0) + l.toFrame.b * static_cast<double>(need.y0);
                l.toFrame.ty += l.toFrame.c * static_cast<double>(need.x0) + l.toFrame.d * static_cast<double>(need.y0);
                const PixelRect shown = layer.shownPixels().intersected(need);
                l.crop = PixelRect{shown.x0 - need.x0, shown.x1 - need.x0, shown.y0 - need.y0, shown.y1 - need.y0};
            } else if (layer.document) {
                if (plane >= std::max<std::size_t>(layer.document->planeCount(), 1)) continue;
                auto doc = std::make_shared<ImageDocument>(planeOf(layer.document->image(), plane),
                                                           layer.document->metadata());
                doc->setBlankValue(layer.document->blankValue());
                l.document = std::move(doc);
            } else {
                continue;   // a server's: not mixed in
            }
            out.layers().push_back(std::move(l));
        }
        return out;
    }
};

} // namespace

// --- FilePixels -------------------------------------------------------------------

FilePixels::~FilePixels() {
    for (const auto& [set, id] : tileSets_) detail::TileCache::instance().removePyramid(id);
}

std::shared_ptr<FilePixels> FilePixels::open(DataSource& file, int hdu) {
    if (!file.canReadRegion(hdu)) file.readRegion(hdu, 0, 0, 0, 1, 1, 1, nullptr);   // throws why
    const DataSourceEntry& e = file.hdus().at(static_cast<std::size_t>(hdu));
    std::shared_ptr<FilePixels> p(new FilePixels);
    p->path_ = file.path();
    p->hdu_ = hdu;
    p->width_ = static_cast<std::size_t>(e.axes.at(0));
    p->height_ = static_cast<std::size_t>(e.axes.at(1));
    for (std::size_t a = 2; a < e.axes.size(); ++a) p->planes_ *= static_cast<std::size_t>(e.axes[a]);
    p->bytes_ = imageBytes(e);
    p->type_ = pixelOf(e).first;
    p->extName_ = e.extName;
    p->metadata_ = file.readHeader(hdu);
    return p;
}

std::shared_ptr<FilePixels> FilePixels::corrected(std::shared_ptr<const math::PixelExpression> values) const {
    if (values_) throw std::logic_error("the values of " + displayName() + " are corrected already");
    std::shared_ptr<FilePixels> p(new FilePixels);
    p->path_ = path_;
    p->hdu_ = hdu_;
    p->width_ = width_;
    p->height_ = height_;
    p->planes_ = planes_;
    p->bytes_ = width_ * height_ * planes_ * sizeof(float);
    p->type_ = dip::DT_SFLOAT;
    p->extName_ = extName_;
    p->metadata_ = values->header(metadata_);
    p->values_ = std::move(values);
    return p;
}

void FilePixels::read(DataSource& file, std::size_t plane, std::size_t x0, std::size_t y0, std::size_t w,
                      std::size_t h, std::size_t step, float* out) const {
    file.readRegion(hdu_, plane, x0, y0, w, h, step, out);
    if (values_) values_->apply(out, ((w + step - 1) / step) * ((h + step - 1) / step));
}

std::string FilePixels::displayName() const {
    return SourceRef{path_, hdu_}.displayName() + " (read in parts)";
}

PixelRect FilePixels::tiledPixels() const {
    return {0, static_cast<long long>(width_) - 1, 0, static_cast<long long>(height_) - 1};
}

std::shared_ptr<const TileSource> FilePixels::tiles(std::size_t plane, const std::string& downsample) const {
    auto method = downsample.empty() ? meanDownsampler() : findDownsampler(downsample);
    if (!method) throw std::invalid_argument("unknown downsampling method '" + downsample + "'");
    std::shared_ptr<Plane> shared;
    {
        const std::lock_guard lock(mutex_);
        std::weak_ptr<Plane>& slot = planesShared_[plane];
        shared = slot.lock();
        if (!shared) {
            shared = std::make_shared<Plane>();
            shared->path = path_;
            shared->hdu = hdu_;
            shared->plane = plane;
            shared->values = values_;
            shared->sizes = TileSource::levelSizes(width_, height_);
            slot = shared;
        }
    }
    return std::make_shared<FileTileSource>(shared, std::move(method));
}

std::shared_ptr<FrameServer> FilePixels::server() const {
    static const std::shared_ptr<FrameServer> one = std::make_shared<FileFrameServer>();
    return one;
}

std::shared_ptr<ImageDocument> FilePixels::readCutout(const PixelRect& wanted, std::size_t plane) const {
    const PixelRect r = wanted.intersected(tiledPixels());
    if (r.empty()) throw Failure("no pixels of " + displayName() + " there");
    const auto w = static_cast<std::size_t>(r.width()), h = static_cast<std::size_t>(r.height());
    const std::size_t bytes = w * h * sizeof(float);
    if (bytes > ReadLimits::current().wholeLimit())
        throw Failure(tooLargeMessage("The part of " + displayName() + " needed", bytes));
    dip::Image image({w, h}, 1, dip::DT_SFLOAT);
    {
        const FileCache::Lease file = FileCache::shared().open(path_);
        read(*file, plane, static_cast<std::size_t>(r.x0), static_cast<std::size_t>(r.y0), w, h, 1,
             static_cast<float*>(image.Origin()));
    }
    return std::make_shared<ImageDocument>(std::move(image), metadata_, Provenance{path_, hdu_, extName_});
}

dip::Image FilePixels::tile(std::size_t plane, const PixelRect& shown, std::size_t level, std::size_t tx,
                            std::size_t ty, const Downsampler& method, bool* sampled) const {
    if (sampled) *sampled = false;
    const PixelRect area = shown.intersected(tiledPixels());
    if (area.empty()) throw std::out_of_range("no pixels shown");
    const auto W = static_cast<std::size_t>(area.width()), H = static_cast<std::size_t>(area.height());
    const auto sizes = TileSource::levelSizes(W, H);
    if (level >= sizes.size()) throw std::out_of_range("level out of range");
    constexpr std::size_t T = TileSource::kTileSize;
    const std::size_t s = TileSource::scale(level);
    if (tx * T >= sizes[level].first || ty * T >= sizes[level].second) throw std::out_of_range("tile out of range");
    const std::size_t w = std::min(T, sizes[level].first - tx * T), h = std::min(T, sizes[level].second - ty * T);
    // The level-0 pixels it covers.
    const std::size_t x0 = static_cast<std::size_t>(area.x0) + tx * T * s;
    const std::size_t y0 = static_cast<std::size_t>(area.y0) + ty * T * s;
    const std::size_t w0 = std::min(w * s, W - tx * T * s), h0 = std::min(h * s, H - ty * T * s);
    dip::Image out({w, h}, 1, dip::DT_SFLOAT);
    auto* result = static_cast<float*>(out.Origin());
    if (level == 0) {   // as it is; not kept, being quick to read
        {
            const FileCache::Lease file = FileCache::shared().open(path_);
            read(*file, plane, x0, y0, w0, h0, 1, result);
        }
        // Integers have no NaN: with missing pixels the tile stays float.
        const bool missing = !type_.IsFloat() && std::any_of(result, result + w * h, [](float v) { return std::isnan(v); });
        if (type_ != dip::DT_SFLOAT && !missing) out.Convert(type_);
        return out;
    }

    std::uint64_t set = 0;
    {
        const std::lock_guard lock(mutex_);
        const auto [it, added] = tileSets_.try_emplace({plane, area.x0, area.x1, area.y0, area.y1, method.name()}, 0);
        if (added) it->second = detail::nextTileSourceId();
        set = it->second;
    }
    const detail::TileKey key{set, level, tx, ty};
    if (const auto kept = detail::TileCache::instance().find(key)) {
        std::copy(kept->data.begin(), kept->data.end(), result);
        return out;
    }
    const auto keep = [&] {
        auto tile = std::make_shared<PyramidTile>();
        tile->width = w;
        tile->height = h;
        tile->data.assign(result, result + w * h);
        detail::TileCache::instance().insert(key, std::move(tile));
    };
    const bool exact = level <= kExactLevels && !method.strided();
    if (!exact || sampled) {   // every s-th pixel
        const FileCache::Lease file = FileCache::shared().open(path_);
        read(*file, plane, x0, y0, w0, h0, s, result);
        if (exact) *sampled = true;
        else keep();
        return out;
    }
    // Full resolution, NaN beyond the image, halved `level` times.
    std::size_t cw = w * s, ch = h * s;
    std::vector<float> cur(cw * ch, kNaN);
    {
        std::vector<float> pixels(w0 * h0);
        const FileCache::Lease file = FileCache::shared().open(path_);
        read(*file, plane, x0, y0, w0, h0, 1, pixels.data());
        for (std::size_t y = 0; y < h0; ++y) std::copy_n(pixels.data() + y * w0, w0, cur.data() + y * cw);
    }
    for (std::size_t l = 1; l <= level; ++l) {
        const std::size_t ow = cw / 2, oh = ch / 2;
        std::vector<float> next(ow * oh);
        halve(method, cur, cw, ch, next.data());
        cur = std::move(next);
        cw = ow;
        ch = oh;
    }
    std::copy_n(cur.data(), w * h, result);
    keep();
    return out;
}

std::shared_ptr<ImageDocument> FilePixels::readWhole() const {
    if (bytes_ > ReadLimits::current().wholeLimit()) throw Failure(tooLargeMessage(displayName(), bytes_));
    const FileCache::Lease file = FileCache::shared().open(path_);
    const std::shared_ptr<ImageDocument> image = file->readImage(hdu_);
    return values_ ? values_->apply(*image) : image;
}

std::shared_ptr<const FilePixels> filePixels(const Layer& layer) {
    if (layer.document) return nullptr;
    return std::dynamic_pointer_cast<const FilePixels>(layer.remote);
}

} // namespace fv::io
