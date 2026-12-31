#include "fv/core/remote/TargetStore.h"

#include "fv/core/Error.h"
#include "fv/core/ColorMap.h"
#include "fv/core/ColorMapLibrary.h"
#include "fv/core/FileLoad.h"
#include "fv/core/ImageMath.h"
#include "fv/core/ImagePlane.h"
#include "fv/core/Layout.h"
#include "fv/core/Profile.h"
#include "fv/core/Pyramid.h"
#include "fv/core/Trim.h"
#include "fv/core/World.h"
#include "fv/core/io/DataFormat.h"
#include "fv/core/io/DataSource.h"
#include "fv/core/io/FileCache.h"
#include "fv/core/io/MosaicFile.h"
#include "fv/core/io/FilePixels.h"
#include "fv/core/io/Mosaic.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <memory>
#include <set>
#include <stdexcept>
#include <system_error>
#include <utility>

namespace fv::remote {

namespace {

RemoteError badRequest(const std::string& message) { return RemoteError(RemoteError::Code::BadRequest, message); }

/// One plane of `image` as a 2-D view: dimensions 2.. indexed as one number,
/// dimension 2 fastest (as planeView()).
dip::Image planeOf(const dip::Image& image, std::size_t plane) {
    const dip::uint nd = image.Dimensionality();
    if (nd <= 2) return image;
    dip::RangeArray ranges(nd);
    std::size_t rest = plane;
    for (dip::uint d = 2; d < nd; ++d) {
        ranges[d] = dip::Range(static_cast<dip::sint>(rest % image.Size(d)));
        rest /= image.Size(d);
    }
    dip::Image out = image.At(ranges);
    for (dip::uint d = nd; d-- > 2;) out.Squeeze(d);
    return out;
}

std::size_t framePlanes(const Frame& frame) { return std::max<std::size_t>(frame.planeCount(), 1); }

void checkFramePlane(const Frame& frame, std::size_t plane) {
    if (plane >= framePlanes(frame))
        throw badRequest("plane " + std::to_string(plane) + " out of range (" + std::to_string(framePlanes(frame)) +
                         " plane(s))");
}

} // namespace

const Target* TargetStore::find(const std::string& name) const {
    auto it = std::find_if(targets_.begin(), targets_.end(), [&](const Target& t) { return t.name == name; });
    return it == targets_.end() ? nullptr : &*it;
}

Target* TargetStore::find(const std::string& name) {
    return const_cast<Target*>(std::as_const(*this).find(name));
}

void TargetStore::setDisplayed(const std::string& name) {
    if (displayed_ == name || !find(name)) return;
    displayed_ = name;
    notifyEvent(name, TargetEvent::Displayed);
}

Target& TargetStore::resolve(const std::string& name) {
    const std::string& wanted = name.empty() ? displayed_ : name;
    if (wanted.empty()) throw RemoteError(RemoteError::Code::NotFound, "no target is displayed");
    Target* t = find(wanted);
    if (!t) throw RemoteError(RemoteError::Code::NotFound, "no target named '" + wanted + "'");
    return *t;
}

Target& TargetStore::resolvePixels(const std::string& name) {
    Target& t = resolve(name);
    PendingRead read;
    for (const Layer& l : t.frame.layers())
        if (l.pending()) {
            const io::FileCache::Lease file = io::FileCache::shared().open(l.source.path);
            read.emplace_back(l.remote, file->readImage(l.source.hdu));
        }
    if (read.empty()) return t;
    const std::string kept = t.name;   // showFrame replaces the frame (and may move targets)
    fillPending(read);
    return resolve(kept);
}

bool TargetStore::fillPending(const PendingRead& read) {
    std::vector<std::pair<std::string, Frame>> updates;
    for (const Target& t : targets_) {
        Frame frame = t.frame;
        bool changed = false;
        for (Layer& layer : frame.layers()) {
            if (!layer.remote || layer.document) continue;
            for (const auto& [pending, document] : read)
                if (layer.remote == pending) {
                    layer.document = document;
                    layer.remote.reset();
                    changed = true;
                    break;
                }
        }
        if (changed) updates.emplace_back(t.name, std::move(frame));
    }
    for (auto& [name, frame] : updates)
        showFrame(name, std::move(frame), /*display=*/false, /*resetView=*/false, /*resetLevels=*/false);
    return !updates.empty();
}

void TargetStore::notifyEvent(const std::string& target, TargetEvent event) {
    if (listener_) listener_(target, event);
}

void TargetStore::emitRegions(const std::string& target) {
    if (regionsListener_) regionsListener_(target);
}

Frame TargetStore::buildFrame(const ShowCommand& command) {
    if (command.target.empty()) throw badRequest("show needs a target name");
    if (command.layers.empty()) throw badRequest("show needs at least one array");
    const std::string layout = command.layout.empty() ? "auto" : command.layout;
    if (layout != "auto" && layout != "grid" && layout != "detsec" && layout != "explicit")
        throw badRequest("unknown layout '" + command.layout + "'");

    Frame frame;
    bool anyTransform = false;
    for (std::size_t i = 0; i < command.layers.size(); ++i) {
        const LayerData& in = command.layers[i];
        if (!in.image.IsForged() || in.image.Dimensionality() < 2)
            throw badRequest("array " + std::to_string(i) + " is not an image (needs at least 2 dimensions)");
        Layer layer;
        layer.name = in.name.empty() ? (command.layers.size() == 1 ? command.target : "layer " + std::to_string(i))
                                     : in.name;
        layer.source = SourceRef{"remote:" + command.target, -1};
        layer.document = std::make_shared<ImageDocument>(in.image, in.metadata,
                                                         Provenance{command.target, -1, layer.name});
        if (in.toFrame) {
            const Affine2D& t = *in.toFrame;
            for (const double v : {t.a, t.b, t.c, t.d, t.tx, t.ty})
                if (!std::isfinite(v)) throw badRequest("transform of array " + std::to_string(i) + " is not finite");
            if (!t.invertible()) throw badRequest("transform of array " + std::to_string(i) + " is singular");
            layer.toFrame = t;
            anyTransform = true;
        }
        layer.crop = in.crop;
        layer.label = in.label;
        layer.ignoredSections = in.ignoredSections;
        layer.scan = in.scan;
        layer.ccd = in.ccd;
        frame.layers().push_back(std::move(layer));
    }

    if (layout == "explicit" || anyTransform) {
        frame.setLayoutName("explicit");
        return frame;
    }
    if (frame.layers().size() == 1 && layout == "auto") {
        frame.setLayoutName("single");
        return frame;
    }

    std::vector<LayoutInput> inputs;
    for (const Layer& l : frame.layers()) inputs.push_back({&l.document->metadata(), l.width(), l.height()});
    LayoutResult placed;
    if (layout == "grid") {
        placed = {"grid", *GridLayout().place(inputs)};
    } else if (layout == "detsec") {
        auto p = DetsecLayout().place(inputs);
        if (!p) throw badRequest("layout 'detsec' needs DETSEC in every array's metadata");
        placed = {"DETSEC", std::move(*p)};
    } else {
        placed = autoLayout(inputs);
    }
    for (std::size_t i = 0; i < frame.layers().size() && i < placed.placements.size(); ++i) {
        frame.layers()[i].toFrame = placed.placements[i].toFrame;
        // An explicit crop wins over the layout's (e.g. DATASEC).
        if (!frame.layers()[i].crop) frame.layers()[i].crop = placed.placements[i].crop;
    }
    frame.setLayoutName(placed.name);
    return frame;
}

bool TargetStore::sameGeometry(const Frame& a, const Frame& b) {
    if (a.layers().size() != b.layers().size()) return false;
    for (std::size_t i = 0; i < a.layers().size(); ++i) {
        const Layer& x = a.layers()[i];
        const Layer& y = b.layers()[i];
        if (x.name != y.name || x.width() != y.width() || x.height() != y.height() || !(x.toFrame == y.toFrame) ||
            x.crop != y.crop)
            return false;
    }
    return true;
}

void TargetStore::show(ShowCommand command) {
    Frame frame = buildFrame(command);
    showFrame(command.target, std::move(frame), command.display, command.resetView, command.resetLevels);
    if (Target* t = find(command.target)) {   // the script's data now, not the file's
        t->file.clear();
        t->fileHdu.reset();
    }
}

void TargetStore::showFrame(const std::string& name, Frame frame, bool display, bool /*resetView*/,
                            bool resetLevels) {
    if (name.empty()) throw badRequest("a target needs a name");
    Target* existing = find(name);
    if (existing) {
        // Keep per-layer visibility for layers that still exist.
        for (Layer& layer : frame.layers())
            for (const Layer& old : existing->frame.layers())
                if (old.name == layer.name) layer.visible = old.visible;
        existing->frame = std::move(frame);
        existing->revision = ++lastRevision_;
        existing->expression.clear();   // shown anew: no longer a computed result
        existing->bindings.clear();
        existing->inputs.clear();
        existing->recompute = false;
        existing->mathNote.clear();
        if (resetLevels) existing->display.levels.reset();
        notifyEvent(name, TargetEvent::Updated);
    } else {
        Target t;
        t.name = name;
        t.frame = std::move(frame);
        t.revision = ++lastRevision_;
        targets_.push_back(std::move(t));
        notifyEvent(name, TargetEvent::Added);
    }
    prunePyramids();
    if (display) setDisplayed(name);
    if (!installing_) inputChanged(name);
}

std::string TargetStore::freeName(const std::string& base, const std::string& file, std::optional<int> hdu) const {
    std::string name = base;
    for (int k = 2; const Target* t = find(name); ++k) {
        if (!file.empty() && t->file == file && t->fileHdu == hdu) break;   // the same entry: replaced
        name = base + " (" + std::to_string(k) + ")";
    }
    return name;
}

bool TargetStore::sameFiles(const Target& t, const FileTarget& from) {
    const auto files = [](const std::string& file, const std::vector<std::string>& mosaic) {
        return mosaic.empty() ? std::vector<std::string>{file} : mosaic;
    };
    if (t.file.empty() || from.file.empty() || !t.expression.empty()) return false;
    const auto a = files(t.file, t.mosaicFiles), b = files(from.file, from.mosaicFiles);
    return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](const std::string& x, const std::string& y) {
        std::error_code e;
        return x == y || std::filesystem::equivalent(x, y, e);
    });
}

void TargetStore::addFileFrame(const std::string& name, Frame frame, FileTarget from, bool display) {
    if (name.empty()) throw badRequest("a target needs a name");
    const Target* before = find(name);
    const bool again = before && sameFiles(*before, from);   // showFrame changes the target
    showFrame(name, std::move(frame), /*display=*/false, /*resetView=*/true, /*resetLevels=*/true);
    Target& t = *find(name);
    t.file = std::move(from.file);
    t.fileHdu = from.hdu;
    t.mosaicFiles = std::move(from.mosaicFiles);
    t.profile = std::move(from.profile);
    t.settings = std::move(from.settings);
    // The same file, opened anew: what was drawn on it stays.
    if (!again || t.rois.empty()) {
        for (Region& r : from.rois) r.source = kRoiSource;
        t.rois = std::move(from.rois);
    }
    if (!again) t.remoteRegions = std::move(from.regions);
    notifyEvent(name, TargetEvent::Settings);
    emitRegions(name);
    if (display) setDisplayed(name);
}

void TargetStore::renameTarget(const std::string& from, const std::string& to) {
    Target& t = resolve(from);
    if (to.empty()) throw badRequest("a target needs a name");
    if (to == t.name) return;
    if (find(to)) throw badRequest("a target named '" + to + "' exists");
    const std::string old = t.name;
    t.name = to;
    // Results computed from it follow the new name: a binding to it, or the
    // name written in the expression (a binding if it cannot be written).
    for (Target& r : targets_) {
        if (r.expression.empty() || std::find(r.inputs.begin(), r.inputs.end(), old) == r.inputs.end()) continue;
        for (auto& [label, bound] : r.bindings)
            if (bound == old) bound = to;
        if (!r.bindings.count(old)) {
            const std::optional<std::string> rewritten =
                r.bindings.count(to) ? std::nullopt : math::renameInput(r.expression, old, to);
            if (rewritten) r.expression = *rewritten;
            else r.bindings[old] = to;
        }
        std::replace(r.inputs.begin(), r.inputs.end(), old, to);
        if (r.name != to) mathChanged(r.name);
    }
    const bool shown = displayed_ == old;
    if (shown) displayed_ = to;
    notifyEvent(old, TargetEvent::Removed);
    notifyEvent(to, TargetEvent::Added);
    if (shown) notifyEvent(to, TargetEvent::Displayed);
    emitRegions(to);
}

TargetSummary TargetStore::summaryOf(const Target& t) const {
    TargetSummary s;
    s.name = t.name;
    for (const Layer& l : t.frame.layers()) s.layers.push_back(l.name);
    s.layout = t.frame.layoutName();
    s.displayed = t.name == displayed_;
    s.source = !t.expression.empty() ? "math:" + t.expression : t.file.empty() ? "remote" : "file:" + t.file;
    s.hdu = t.fileHdu;
    s.revision = t.revision;
    s.files = t.mosaicFiles;
    if (!t.file.empty() && t.expression.empty()) s.profile = t.profile;
    s.worldSource =
        describeSettings(t.frame, t.settings, [&t](const Frame& turned) { return targetRegions(t, turned); }).worldSource;
    return s;
}

std::vector<TargetSummary> TargetStore::targets() {
    std::vector<TargetSummary> out;
    for (const Target& t : targets_) out.push_back(summaryOf(t));
    return out;
}

std::vector<Region> TargetStore::regions(const std::string& target) {
    const Target& t = resolve(target);
    return targetRegions(t, t.frame);
}

const Region& TargetStore::findRoi(const std::vector<Region>& rois, const std::string& name) {
    const auto it = std::find_if(rois.begin(), rois.end(), [&](const Region& r) { return r.name == name; });
    if (it == rois.end()) throw RemoteError(RemoteError::Code::NotFound, "no ROI named '" + name + "'");
    return *it;
}

std::vector<Region> TargetStore::rois(const std::string& target) {
    return resolve(target).rois;
}

Region TargetStore::setRoi(const std::string& target, Region roi) {
    if (!roi.isRoiShape())
        throw RemoteError(RemoteError::Code::Unsupported, "only unrotated rectangles, circles and ellipses can be ROIs");
    for (double v : {roi.xMin, roi.xMax, roi.yMin, roi.yMax, roi.cx, roi.cy, roi.rx, roi.ry, roi.angle})
        if (!std::isfinite(v)) throw RemoteError(RemoteError::Code::BadRequest, "an ROI's geometry must be finite");
    Target& t = resolve(target);
    std::vector<Region>& list = t.rois;
    if (roi.name.empty()) roi.name = nextRoiName(list);
    roi = snappedToPixels(std::move(roi));
    roi.source = kRoiSource;
    const auto it = std::find_if(list.begin(), list.end(), [&](const Region& r) { return r.name == roi.name; });
    // The default region colour means "not chosen": keep the ROI's, or give a new one its own.
    if (roi.style.color == RegionStyle{}.color) roi.style.color = it != list.end() ? it->style.color : roiStyle(list).color;
    // Likewise the default line style and width and no fill (a move, or a
    // client that does not set them), unless replaceRoi replaces the style.
    if (it != list.end() && !replaceStyle_) {
        if (roi.style.line == LineStyle::Default) roi.style.line = it->style.line;
        if (roi.style.lineWidth <= 0.0) roi.style.lineWidth = it->style.lineWidth;
        if (roi.style.fill == Rgba{0, 0, 0, 0}) roi.style.fill = it->style.fill;
    }
    if (it != list.end()) *it = roi;
    else list.push_back(roi);
    emitRegions(t.name);
    return roi;
}

Region TargetStore::setRoiStyle(const std::string& target, const std::string& name, const RegionStyle& style) {
    Region roi = findRoi(resolve(target).rois, name);
    roi.style = style;
    return replaceRoi(target, std::move(roi));
}

Region TargetStore::replaceRoi(const std::string& target, Region roi) {
    replaceStyle_ = true;
    try {
        Region stored = setRoi(target, std::move(roi));
        replaceStyle_ = false;
        return stored;
    } catch (...) {
        replaceStyle_ = false;
        throw;
    }
}

void TargetStore::removeRoi(const std::string& target, const std::string& name) {
    Target& t = resolve(target);
    std::vector<Region>& list = t.rois;
    if (name.empty()) {
        list.clear();
    } else {
        findRoi(list, name);   // throws if missing
        list.erase(std::remove_if(list.begin(), list.end(), [&](const Region& r) { return r.name == name; }),
                   list.end());
    }
    emitRegions(t.name);
}

namespace {

/// Same shape in the same place (an ROI's other fields are its style).
bool sameRoiGeometry(const Region& a, const Region& b) {
    return a.shape == b.shape && a.xMin == b.xMin && a.xMax == b.xMax && a.yMin == b.yMin && a.yMax == b.yMax &&
           a.cx == b.cx && a.cy == b.cy && a.rx == b.rx && a.ry == b.ry && a.angle == b.angle;
}

/// The placement of the pixels `cut` of `layer`: cut-out pixel (0, 0) is
/// layer pixel (x0, y0).
Affine2D cutoutToFrame(const Layer& layer, const PixelRect& cut) {
    const double x0 = static_cast<double>(cut.x0), y0 = static_cast<double>(cut.y0);
    Affine2D t = layer.toFrame;
    t.tx += t.a * x0 + t.b * y0;
    t.ty += t.c * x0 + t.d * y0;
    return t;
}

} // namespace

TargetStore::RoiCopy TargetStore::copyRoiToAll(const std::string& from, const std::string& name, bool dryRun) {
    const Target& source = resolve(from);
    const Region roi = findRoi(source.rois, name);
    RoiCopy out;
    for (Target& t : targets_) {
        if (&t == &source) continue;
        const auto it = std::find_if(t.rois.begin(), t.rois.end(), [&](const Region& r) { return r.name == name; });
        if (it != t.rois.end() && !sameRoiGeometry(*it, roi)) out.replaced.push_back(t.name);
        out.copied.push_back(t.name);
        if (dryRun) continue;
        if (it != t.rois.end()) *it = roi;
        else t.rois.push_back(roi);
        emitRegions(t.name);
    }
    return out;
}

std::vector<LayerData> TargetStore::roiData(const std::string& target, const std::string& roi,
                                            std::optional<std::size_t> plane) {
    const Target& t = resolvePixels(target);
    const Region& r = findRoi(t.rois, roi);
    if (plane) checkFramePlane(t.frame, *plane);
    std::vector<LayerData> out;
    for (const Layer& layer : t.frame.layers()) {
        if (!layer.visible) continue;
        if (const auto pixels = io::filePixels(layer)) {   // read in parts: only the ROI's pixels
            const PixelRect p = layerPixelsInside(layer, r);
            if (p.empty() || (plane && *plane >= pixels->planeCount())) continue;
            std::shared_ptr<ImageDocument> cut;
            try {
                if (plane || pixels->planeCount() <= 1) {
                    cut = pixels->readCutout(p, plane.value_or(0));
                } else {   // every plane, stacked
                    const auto w = static_cast<dip::uint>(p.width()), h = static_cast<dip::uint>(p.height());
                    const std::size_t bytes = w * h * pixels->planeCount() * sizeof(float);
                    if (bytes > io::ReadLimits::current().wholeLimit())
                        throw Failure(io::tooLargeMessage("The ROI's pixels in every plane", bytes));
                    dip::Image cube({w, h, static_cast<dip::uint>(pixels->planeCount())}, 1, dip::DT_SFLOAT);
                    for (std::size_t k = 0; k < pixels->planeCount(); ++k) {
                        dip::RangeArray at(3);
                        at[2] = dip::Range(static_cast<dip::sint>(k));
                        dip::Image slot = cube.At(at);
                        slot.Squeeze(2);   // not a width or height of 1
                        slot.Copy(pixels->readCutout(p, k)->image());
                    }
                    cut = std::make_shared<ImageDocument>(std::move(cube), pixels->metadata());
                }
            } catch (const std::runtime_error& e) {
                throw badRequest(e.what());
            }
            const Affine2D toFrame = cutoutToFrame(layer, p);
            out.push_back(LayerData{layer.name, cut->image(), pixels->metadata(), toFrame, std::nullopt, layer.label});
            continue;
        }
        if (!layer.document) continue;
        if (plane && *plane >= std::max<std::size_t>(layer.document->planeCount(), 1)) continue;
        const PixelRect p = layerPixelsInside(layer, r);
        if (p.empty()) continue;
        const dip::Image image = plane ? planeOf(layer.document->image(), *plane) : layer.document->image();
        dip::RangeArray ranges(image.Dimensionality());
        ranges[0] = dip::Range(static_cast<dip::sint>(p.x0), static_cast<dip::sint>(p.x1));
        ranges[1] = dip::Range(static_cast<dip::sint>(p.y0), static_cast<dip::sint>(p.y1));
        const Affine2D toFrame = cutoutToFrame(layer, p);
        out.push_back(LayerData{layer.name, image.At(ranges).Copy(), layer.document->metadata(), toFrame,
                                std::nullopt, layer.label});
    }
    return out;
}

RoiStats TargetStore::roiStats(const std::string& target, const std::string& roi, std::size_t plane) {
    const Target& t = resolvePixels(target);
    const Region& r = findRoi(t.rois, roi);
    checkFramePlane(t.frame, plane);
    return fv::roiStats(t.frame, r, plane);
}

PluginResult TargetStore::callPlugin(const std::string& plugin, const std::string& method,
                                     const std::string& paramsJson) {
    if (!pluginHandler_) throw RemoteError(RemoteError::Code::Unsupported, "this viewer has no plugins");
    return pluginHandler_(plugin, method, paramsJson);
}

ViewState TargetStore::view(const std::string& target) {
    ViewState s = viewOf(target);
    s.keepView = keepView_;
    s.keepParts = keepParts_;
    return s;
}

ViewState TargetStore::viewOf(const std::string& target) {
    const Target& t = resolve(target);
    const bool shown = t.name == displayed_;
    if (shown && windowView_.get) {
        ViewState s = windowView_.get();
        s.target = t.name;
        s.shown = true;
        s.planes = framePlanes(t.frame);
        return s;
    }
    // Not on screen (or headless): the kept view, else the image centre, fitted.
    ViewState s;
    s.target = t.name;
    s.shown = shown;
    s.planes = framePlanes(t.frame);
    const Bounds b = t.frame.bounds();
    if (b.valid) {
        s.centerX = 0.5 * (b.xMin + b.xMax);
        s.centerY = 0.5 * (b.yMin + b.yMax);
    }
    if (const auto& v = t.pendingView) {
        if (v->centerX) s.centerX = *v->centerX;
        if (v->centerY) s.centerY = *v->centerY;
        if (v->zoom) s.zoom = *v->zoom;
        if (v->plane) s.plane = *v->plane;
    }
    return s;
}

void TargetStore::setView(const ViewCommand& command) {
    const auto finite = [](const std::optional<double>& v) { return !v || std::isfinite(*v); };
    if (!finite(command.centerX) || !finite(command.centerY)) throw badRequest("the view centre must be finite");
    if (command.zoom && !(std::isfinite(*command.zoom) && *command.zoom > 0.0))
        throw badRequest("zoom must be a positive number");
    if (command.fit && command.zoom) throw badRequest("give either fit or zoom, not both");

    Target& t = resolve(command.target);
    if (command.plane) checkFramePlane(t.frame, *command.plane);
    if (t.name == displayed_ && windowView_.set) {
        windowView_.set(command);
        return;
    }
    // Keep it for when the target is shown, merged with an earlier one.
    ViewCommand kept = t.pendingView.value_or(ViewCommand{});
    if (command.fit) kept = ViewCommand{};
    kept.target = t.name;
    kept.fit = kept.fit || command.fit;
    if (command.centerX) kept.centerX = command.centerX;
    if (command.centerY) kept.centerY = command.centerY;
    if (command.zoom) kept.zoom = command.zoom;
    if (command.plane) kept.plane = command.plane;
    t.pendingView = kept;
}

// --- trims, turns and world settings ------------------------------------------

void TargetStore::validateSettings(const FrameSettings& settings) {
    if (settings.trims)
        for (const Trim& t : *settings.trims)
            if (t.region.empty()) throw badRequest("a trim needs a region name");
    if (settings.turns)
        for (const auto& [key, turn] : *settings.turns) {
            if (key.empty()) throw badRequest("a turn needs a layer name");
            if (!isOrientation(turn))
                throw badRequest("the turn of layer '" + key + "' is not made of flips and quarter turns");
        }
    if (settings.world) {
        const WorldSettings& w = *settings.world;
        if (w.manual && !w.manual->valid())
            throw badRequest("the manual world map needs finite numbers and non-zero scales");
        if (w.profile) throw badRequest("a profile's world map comes from instrument profiles, not from clients");
        if (w.headerAlt != ' ' && (w.headerAlt < 'A' || w.headerAlt > 'Z'))
            throw badRequest(std::string("header WCS alternate '") + w.headerAlt + "' is not ' ' or 'A' to 'Z'");
    }
}

FrameSettingsState TargetStore::describeSettings(const Frame& frame, const FrameSettings& settings,
                                                 const std::function<std::vector<Region>(const Frame&)>& regions) {
    FrameSettingsState out;
    out.settings = settings;
    const Frame shown = frameWithSettings(frame, settings, regions, &out.trimNotes);
    const std::vector<WorldLayer> layers = worldLayers(shown);
    const FrameWorld world = resolveWorld(layers, settings.world.value_or(WorldSettings{}));
    out.worldSource = world.source();
    out.worldDescription = world.description();
    out.worldNotes = world.notes();
    out.worldAxes = world.axes();
    return out;
}

Frame TargetStore::frameWithSettings(const Frame& frame, const FrameSettings& settings,
                                     const std::function<std::vector<Region>(const Frame&)>& regions,
                                     std::vector<std::string>* trimNotes) {
    Frame shown = frame;
    if (settings.turns)
        for (std::size_t i = 0; i < shown.layers().size(); ++i) {
            Layer& layer = shown.layers()[i];
            if (const auto it = settings.turns->find(turnKey(layer, i)); it != settings.turns->end())
                orientLayer(layer, it->second);
        }
    if (settings.trims && !settings.trims->empty()) {
        std::vector<std::optional<PixelRect>> base;
        for (const Layer& layer : shown.layers()) base.push_back(layer.crop);
        TrimResult trimmed = applyTrims(shown, base, regions ? regions(shown) : std::vector<Region>{}, *settings.trims);
        for (std::size_t i = 0; i < shown.layers().size() && i < trimmed.crops.size(); ++i)
            shown.layers()[i].crop = trimmed.crops[i];
        if (trimNotes) *trimNotes = std::move(trimmed.notes);
    }
    return shown;
}

Frame TargetStore::frameAsShown(const Target& target) {
    return frameWithSettings(target.frame, target.settings,
                             [&target](const Frame& turned) { return targetRegions(target, turned); });
}

std::vector<Region> TargetStore::targetRegions(const Target& target, const Frame& turned) {
    std::vector<Region> out = io::frameSectionRegions(turned);
    out.insert(out.end(), target.remoteRegions.begin(), target.remoteRegions.end());
    out.insert(out.end(), target.rois.begin(), target.rois.end());
    return out;
}

FrameSettingsState TargetStore::frameSettings(const std::string& target) {
    const Target& t = resolve(target);
    const bool shown = t.name == displayed_;
    FrameSettingsState s;
    if (shown && windowSettings_.get) s = windowSettings_.get(t.name);
    else s = describeSettings(t.frame, t.settings, [&t](const Frame& turned) { return targetRegions(t, turned); });
    s.target = t.name;
    s.shown = shown;
    return s;
}

void TargetStore::setFrameSettings(const FrameSettingsCommand& command) {
    validateSettings(command.settings);
    FrameSettings given = command.settings;
    if (given.turns) std::erase_if(*given.turns, [](const auto& entry) { return entry.second == Affine2D{}; });

    Target& t = resolve(command.target);
    if (given.trims) t.settings.trims = given.trims;
    if (given.turns) t.settings.turns = given.turns;
    if (given.world) {   // the profile's map stays: a client never sends one
        given.world->profile = t.settings.world ? t.settings.world->profile : std::nullopt;
        t.settings.world = given.world;
    }
    if (t.name == displayed_ && windowSettings_.set) windowSettings_.set(t.name, given);
    notifyEvent(t.name, TargetEvent::Settings);
}

std::vector<LayerData> TargetStore::data(const std::string& target, const std::string& layer,
                                         std::optional<std::size_t> plane) {
    const Target& t = resolvePixels(target);
    const std::string name = "target '" + t.name + "'";
    std::vector<LayerData> out;
    for (const Layer& l : t.frame.layers()) {
        if (!layer.empty() && l.name != layer) continue;
        std::shared_ptr<ImageDocument> whole;   // read in parts: read whole now, not kept
        if (const auto p = io::filePixels(l)) {
            try {
                whole = p->readWhole();
            } catch (const std::runtime_error& e) {
                throw badRequest(e.what());
            }
        }
        if (!l.document && !whole) continue;
        const ImageDocument& doc = whole ? *whole : *l.document;
        if (!plane) {
            out.push_back(LayerData{l.name, doc.image(), doc.metadata(), l.toFrame, l.crop, l.label});
            continue;
        }
        if (*plane >= std::max<std::size_t>(doc.planeCount(), 1))
            throw badRequest("plane " + std::to_string(*plane) + " out of range: layer '" + l.name + "' has " +
                             std::to_string(std::max<std::size_t>(doc.planeCount(), 1)) + " plane(s)");
        out.push_back(LayerData{l.name, planeOf(doc.image(), *plane), doc.metadata(), l.toFrame, l.crop, l.label});
    }
    if (out.empty())
        throw RemoteError(RemoteError::Code::NotFound, name + " has no layer '" + layer + "'");
    return out;
}

void TargetStore::setDisplay(const DisplayCommand& command) {
    Target& t = resolve(command.target);
    TargetDisplay d = t.display;
    if (command.low.has_value() != command.high.has_value())
        throw badRequest("give both level_low and level_high");
    if (command.low) {
        if (!(*command.low < *command.high)) throw badRequest("level_low must be below level_high");
        d.levels = Levels{*command.low, *command.high};
    }
    const bool percent = command.lowPercent || command.highPercent;
    if (command.autoLevels.empty() && (percent || command.contrast || command.sigma))
        throw badRequest("percent, contrast and sigma go with auto_levels");
    if (!command.levelsRoi.empty() && command.autoLevels.empty())
        throw badRequest("levels_roi goes with auto_levels");
    if (command.low) {
        d.autoLevels.reset();
        d.levelsRoi.clear();
    }
    if (!command.autoLevels.empty()) {
        if (command.low) throw badRequest("give either levels or auto_levels, not both");
        const auto mode = autoLevelModeFromName(command.autoLevels);
        if (!mode)
            throw badRequest("unknown auto_levels '" + command.autoLevels + "' (percentile, minmax, zscale, sigma)");
        AutoLevels a;
        a.mode = *mode;
        if (percent && *mode != AutoLevelMode::Percentile) throw badRequest("percent goes with auto_levels='percentile'");
        if (command.contrast && *mode != AutoLevelMode::ZScale) throw badRequest("contrast goes with auto_levels='zscale'");
        if (command.sigma && *mode != AutoLevelMode::SigmaClip) throw badRequest("sigma goes with auto_levels='sigma'");
        a.lowPercent = command.lowPercent.value_or(a.lowPercent);
        a.highPercent = command.highPercent.value_or(a.highPercent);
        if (!(a.lowPercent >= 0.0 && a.lowPercent < a.highPercent && a.highPercent <= 100.0))
            throw badRequest("percent must be (low, high) with 0 <= low < high <= 100");
        a.contrast = command.contrast.value_or(a.contrast);
        if (!(a.contrast > 0.0)) throw badRequest("contrast must be above 0");
        a.sigma = command.sigma.value_or(a.sigma);
        if (!(a.sigma > 0.0)) throw badRequest("sigma must be above 0");
        if (!command.levelsRoi.empty() &&
            std::none_of(t.rois.begin(), t.rois.end(), [&](const Region& r) { return r.name == command.levelsRoi; }))
            throw badRequest("no ROI '" + command.levelsRoi + "' on this target");
        d.autoLevels = a;
        d.levelsRoi = command.levelsRoi;
        d.levels.reset();
    }
    if (!command.stretch.empty()) {
        auto s = stretchFromName(command.stretch);
        if (!s) throw badRequest("unknown stretch '" + command.stretch + "'");
        d.stretch = *s;
    }
    if (!command.colormap.empty()) {
        if (!namedColorMap(command.colormap))
            throw badRequest("unknown colormap '" + command.colormap +
                             "' (a preset or a map in the colour map folder; + \"_r\" reversed)");
        d.colormap = command.colormap;
    }
    if (command.colorContrast) {
        if (!(*command.colorContrast > 0.0) || !std::isfinite(*command.colorContrast))
            throw badRequest("color_contrast must be above 0");
        d.colorContrast = command.colorContrast;
    }
    if (command.colorBias) {
        if (!std::isfinite(*command.colorBias)) throw badRequest("color_bias must be a finite number");
        d.colorBias = command.colorBias;
    }
    t.display = std::move(d);
    notifyEvent(t.name, TargetEvent::Updated);
}

void TargetStore::addRegions(RegionsCommand command) {
    Target& t = resolve(command.target);
    if (command.replace) t.remoteRegions.clear();
    for (Region& r : command.regions) {
        if (r.source.empty() || r.source == kRoiSource) r.source = "remote";   // a copy of an ROI is not one
        t.remoteRegions.push_back(std::move(r));
    }
    emitRegions(t.name);
}

void TargetStore::closeTarget(const std::string& target) {
    const std::string name = resolve(target).name;
    targets_.erase(std::remove_if(targets_.begin(), targets_.end(), [&](const Target& t) { return t.name == name; }),
                   targets_.end());
    prunePyramids();
    notifyEvent(name, TargetEvent::Removed);
    // Results computed from it keep what they have, but stop recomputing.
    for (Target& r : targets_)
        if (r.recompute && std::find(r.inputs.begin(), r.inputs.end(), name) != r.inputs.end()) {
            r.recompute = false;
            r.mathNote = "no longer recomputed: its input " + name + " was closed";
            mathChanged(r.name);
        }
    if (displayed_ == name) {
        displayed_.clear();
        if (!targets_.empty()) setDisplayed(targets_.back().name);
    }
}

const Frame& TargetStore::pullFrame(const std::string& target) {
    return resolvePixels(target).frame;
}

std::shared_ptr<RemoteApi> TargetStore::snapshot(const std::string& target, const std::string& layer) {
    const Target& t = resolvePixels(target);
    const auto& layers = t.frame.layers();
    if (std::none_of(layers.begin(), layers.end(), [&](const Layer& l) {
            return (layer.empty() || l.name == layer) && io::filePixels(l);
        }))
        return nullptr;
    auto apart = std::make_shared<TargetStore>();
    Target copy;   // what requests about pixels look at; the layers share theirs
    copy.name = t.name;
    copy.frame = t.frame;
    copy.rois = t.rois;
    apart->displayed_ = t.name;
    apart->targets_.push_back(std::move(copy));
    return apart;
}

std::vector<LayerInfo> TargetStore::geometry(const std::string& target) {
    std::vector<LayerInfo> out;
    for (const Layer& l : pullFrame(target).layers()) {
        LayerInfo info;
        if (const auto p = io::filePixels(l)) {   // read in parts: from its header
            info.width = p->width();
            info.height = p->height();
            info.planes = p->planeCount();
            info.type = p->dataType();
            info.metadata = p->metadata();
        } else if (l.document) {
            const ImageDocument& doc = *l.document;
            info.width = doc.width();
            info.height = doc.height();
            info.planes = std::max<std::size_t>(doc.planeCount(), 1);
            info.type = doc.displayImage().DataType();
            info.metadata = doc.metadata();
            info.blank = doc.blankValue();
        } else {
            continue;
        }
        info.name = l.name;
        info.label = l.label;
        info.toFrame = l.toFrame;
        info.crop = l.crop;
        info.shown = l.shownPixels();
        // What the file's profile says of it.
        info.scan = l.scan;
        info.ccd = l.ccd;
        info.ignoredSections = l.ignoredSections;
        info.values = l.values;
        info.hidden = !l.visible;
        out.push_back(std::move(info));
    }
    return out;
}

// --- files on the server's disk ---------------------------------------------------

void TargetStore::setFileRoots(const std::vector<std::filesystem::path>& roots) {
    std::vector<std::filesystem::path> out;
    for (const std::filesystem::path& r : roots) {
        std::error_code ec;
        const std::filesystem::path c = std::filesystem::canonical(r, ec);
        if (ec || !std::filesystem::is_directory(c)) throw Failure("not a directory: " + r.string());
        if (std::find(out.begin(), out.end(), c) == out.end()) out.push_back(c);
    }
    roots_ = std::move(out);
}

std::filesystem::path TargetStore::resolveInRoots(const std::string& path) const {
    if (roots_.empty()) throw RemoteError(RemoteError::Code::Unsupported, "this server serves no files");
    const std::filesystem::path p(path);
    if (!p.is_absolute()) throw badRequest("not an absolute path: " + path);
    std::error_code ec;
    const std::filesystem::path c = std::filesystem::canonical(p, ec);   // follows links: no way out through one
    if (ec) throw RemoteError(RemoteError::Code::NotFound, "no such file or directory: " + path);
    for (const std::filesystem::path& root : roots_) {
        const std::filesystem::path rel = c.lexically_relative(root);
        if (!rel.empty() && *rel.begin() != "..") return c;
    }
    throw badRequest("outside the served directories: " + path);
}

FileListing TargetStore::listFiles(const std::string& path) {
    if (roots_.empty()) throw RemoteError(RemoteError::Code::Unsupported, "this server serves no files");
    FileListing out;
    for (const std::filesystem::path& r : roots_) out.roots.push_back(r.string());
    const auto modified = [](const std::filesystem::path& p) -> std::int64_t {
        std::error_code ec;
        const auto t = std::filesystem::last_write_time(p, ec);
        if (ec) return 0;
        // Through the clocks' offset now: Apple's libc++ has no clock_cast,
        // and seconds are all a listing needs.
        const auto sys = std::chrono::time_point_cast<std::chrono::system_clock::duration>(
            t - std::filesystem::file_time_type::clock::now() + std::chrono::system_clock::now());
        return std::chrono::duration_cast<std::chrono::seconds>(sys.time_since_epoch()).count();
    };
    if (path.empty()) {
        for (const std::filesystem::path& r : roots_) out.entries.push_back({r.string(), true, 0, modified(r), false});
        return out;
    }
    const std::filesystem::path dir = resolveInRoots(path);
    if (!std::filesystem::is_directory(dir)) throw badRequest("not a directory: " + path);
    out.path = dir.string();
    const io::FormatRegistry& registry = io::FormatRegistry::shared();
    const bool folders = registry.opensFolders();
    const auto opens = [&](const std::filesystem::path& folder) {
        try {
            return registry.canOpen(resolveInRoots(folder.string()).string());
        } catch (const RemoteError&) {   // a link that leads outside: not to be looked at
            return false;
        }
    };
    if (std::find(roots_.begin(), roots_.end(), dir) == roots_.end()) out.parent = dir.parent_path().string();
    std::error_code ec;
    for (std::filesystem::directory_iterator it(dir, std::filesystem::directory_options::skip_permission_denied, ec), end;
         !ec && it != end; it.increment(ec)) {
        const std::string name = it->path().filename().string();
        if (name.empty() || name.front() == '.') continue;
        if (out.entries.size() >= kMaxFileEntries) {
            out.truncated = true;
            break;
        }
        std::error_code e2;
        const bool isDir = it->is_directory(e2);   // follows links, like the resolution
        FileEntry f{name, isDir, 0, modified(it->path()), isDir && folders && opens(it->path())};
        if (!isDir) {
            const std::uintmax_t size = it->file_size(e2);
            f.size = e2 ? 0 : static_cast<std::uint64_t>(size);
        }
        out.entries.push_back(std::move(f));
    }
    if (ec) throw badRequest("cannot read " + path + ": " + ec.message());
    std::sort(out.entries.begin(), out.entries.end(), [](const FileEntry& a, const FileEntry& b) {
        if (a.directory != b.directory) return a.directory;
        return a.name < b.name;
    });
    return out;
}

void TargetStore::checkLinks(const std::filesystem::path& folder, const std::string& given) const {
    // Its format reads what it likes in there, so nothing may lead out of the
    // served directories. Folders that links lead to are looked through too.
    namespace fs = std::filesystem;
    std::vector<fs::path> left{folder};
    std::set<fs::path> seen{folder};
    while (!left.empty()) {
        const fs::path dir = left.back();
        left.pop_back();
        std::error_code ec;
        fs::recursive_directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec);
        for (const fs::recursive_directory_iterator end; !ec && it != end; it.increment(ec)) {
            std::error_code none;
            const fs::file_type type = it->symlink_status(none).type();
            if (type == fs::file_type::regular || type == fs::file_type::directory) continue;   // else a link, or a junction (Windows)
            const fs::path to = fs::canonical(it->path(), none);
            if (none) continue;   // leads nowhere
            try {
                resolveInRoots(to.string());
            } catch (const RemoteError&) {
                throw badRequest(given + " has a link to outside the served directories: " + it->path().filename().string());
            }
            if (fs::is_directory(to, none) && seen.insert(to).second) left.push_back(to);
        }
        if (ec) throw badRequest("cannot look through " + given + ": " + ec.message());
    }
}

std::string TargetStore::resolveFile(const std::string& path) const {
    const std::filesystem::path file = resolveInRoots(path);
    if (std::filesystem::is_directory(file)) {
        if (!io::FormatRegistry::shared().canOpen(file.string()))
            throw badRequest("a folder that no format here takes: " + path);
        checkLinks(file, path);
        return file.string();
    }
    if (!std::filesystem::is_regular_file(file)) throw badRequest("not a file: " + path);
    // A saved mosaic's own files have to be served as well.
    if (io::MosaicDefinition::isDefinition(file.string())) {
        io::MosaicDefinition mosaic;
        try {
            mosaic = io::MosaicDefinition::read(file.string());
        } catch (const std::exception& e) {
            throw badRequest(e.what());
        }
        for (const io::MosaicLayer& l : mosaic.layers) resolveInRoots(l.path);
    }
    return file.string();
}

namespace {

/// A reader's error for the client's path `given` (most name the file themselves).
RemoteError cannotOpen(const std::exception& e, const std::string& file, const std::string& given) {
    const std::string what = e.what();
    return badRequest(what.find(file) != std::string::npos ? what : "cannot open " + given + ": " + what);
}

} // namespace

TargetSummary TargetStore::openFile(const OpenFileCommand& given) {
    OpenFileCommand command = given;
    if (!command.hdu && command.hduName.empty()) {   // "flat.fits[1]", as ds9 takes it
        const io::EntrySpec spec = io::parseEntrySpec(command.path);
        command.path = spec.path;
        command.hdu = spec.hdu;
        command.hduName = spec.name;
    }
    const std::string asked = command.path;
    command.path = resolveFile(asked);
    std::string name;
    try {
        name = loadFile(command);
    } catch (const RemoteError&) {
        throw;
    } catch (const std::exception& e) {
        throw cannotOpen(e, command.path, asked);
    }
    if (const Target* t = find(name)) return summaryOf(*t);
    throw RemoteError(RemoteError::Code::Internal, "the opened target vanished");
}

namespace {

/// The settings of a target whose file was opened again (or for the first
/// time: `before` is all unset): what was set by hand stays, unless the file
/// is now shown by another profile (`anew`), and `start` is what the profile
/// says. `had`: the layers it had, by turnKey.
FrameSettings settingsOnOpening(const FrameSettings& before, FrameSettings start, bool anew,
                                const std::set<std::string>& had) {
    FrameSettings out = before;
    if (anew || !out.trims) out.trims = std::move(start.trims);
    if (anew) out.turns.reset();
    if (start.turns)
        for (const auto& [layer, turn] : *start.turns)
            if (anew || !had.contains(layer)) {   // else as it was left
                if (!out.turns) out.turns.emplace();
                out.turns->emplace(layer, turn);
            }
    const bool hadMap = before.world && before.world->profile;
    const bool hasMap = start.world && start.world->profile;
    if (hadMap || hasMap) {
        if (!out.world) out.world.emplace();
        out.world->profile = hasMap ? start.world->profile : std::nullopt;
        if (anew || hadMap != hasMap) out.world->useHeader = hasMap ? start.world->useHeader : true;
    }
    return out;
}

} // namespace

std::vector<std::string> TargetStore::filesOfExposure(const LoadContext& context, io::DataSource& file) const {
    // Files of the folder that lead out of the served directories are left
    // out unread, as are those that cannot be read.
    const auto header = [this](const std::filesystem::path& p) -> std::optional<Metadata> {
        try {
            const auto f = io::FileCache::shared().open(resolveInRoots(p.string()).string());
            if (!f->hdus().empty()) return f->readHeader(f->hdus().front().index);
        } catch (const std::exception&) {
        }
        return std::nullopt;
    };
    std::vector<std::string> out;
    try {
        for (const std::filesystem::path& p : exposureFiles(context, file, header)) {
            const std::string path = resolveInRoots(p.string()).string();
            if (std::find(out.begin(), out.end(), path) == out.end()) out.push_back(path);   // two links to one file
        }
    } catch (const Failure& e) {
        throw RemoteError(RemoteError::Code::NotFound, e.what());
    }
    return out;
}

std::string TargetStore::loadFile(const OpenFileCommand& command) {
    // The file's name, unless another file (or a script's data) has it.
    std::string name = command.target;
    if (name.empty()) {
        const std::string base = std::filesystem::path(command.path).filename().string();
        name = base;
        for (int k = 2; const Target* t = find(name); ++k) {
            if (t->file == command.path) break;   // reopened: reload it
            name = base + " (" + std::to_string(k) + ")";
        }
    }
    const Target* open = find(name);
    if (open && open->file != command.path) open = nullptr;

    LoadContext context;
    std::shared_ptr<const ProfileLibrary> sent;   // by a client: kept with the target
    if (command.profiles) sent = std::make_shared<const ProfileLibrary>(ProfileLibrary::fromTexts(*command.profiles));
    else if (open) sent = open->profiles;
    context.profiles = sent ? sent : profiles_;
    FileChoices choices;
    if (open) {
        if (open->profile.byHand) choices.profile = open->profile.id;
        choices.untrimmed = open->profile.untrimmed;
        choices.valuesAsStored = open->profile.valuesAsStored;
    }
    if (command.profile) {
        choices.profile = command.profile;
        if (*command.profile == OpenFileCommand::kBestProfile) choices.profile.reset();
        else if (!command.profile->empty() && !(context.profiles && context.profiles->find(*command.profile)))
            throw badRequest("no instrument profile has the id '" + *command.profile + "'");
    }
    if (command.untrimmed) choices.untrimmed = *command.untrimmed;
    if (command.valuesAsStored) choices.valuesAsStored = *command.valuesAsStored;

    LoadedFile loaded;
    std::error_code ec;   // of a folder, not every change can be seen
    if (std::filesystem::is_directory(command.path, ec)) io::FileCache::shared().forget(command.path);
    {
        io::FileCache::Lease f = io::FileCache::shared().open(command.path);
        context.choices[f->path()] = choices;
        std::vector<std::string> files;   // the exposure's, this one first
        if (command.wholeExposure.value_or(false)) files = filesOfExposure(context, *f);
        else if (open && !command.wholeExposure) files = open->mosaicFiles;
        LoadRequest request;
        request.files = {f.get()};
        std::vector<io::FileCache::Lease> others;
        if (files.size() > 1) {
            request.hdu = entryOf(*f, command.hdu, command.hduName);
            for (std::size_t i = 1; i < files.size() && !request.hdu; ++i) {   // one entry: of this file
                others.push_back(io::FileCache::shared().open(resolveInRoots(files[i]).string()));
                request.files.push_back(others.back().get());
            }
        } else {
            request.hdu = entryToOpen(*f, command.hdu, command.hduName, /*together=*/true);
        }
        std::vector<std::string> notes;
        loaded = fv::loadFile(context, request, notes);
        if (files.size() > 1) loaded.mosaicFiles = std::move(files);   // also while one entry is shown
    }
    if (const auto& problems = context.profiles ? context.profiles->problems() : std::vector<ProfileLibrary::Problem>{};
        command.profiles && !problems.empty())
        loaded.profile.notes.push_back("a profile sent was not taken in: " + problems.front().message);

    FrameSettings before;
    ProfileUse usedBefore;
    std::set<std::string> had;
    if (const Target* t = find(name)) {
        before = t->settings;
        usedBefore = t->profile;
        for (std::size_t i = 0; i < t->frame.layers().size(); ++i) had.insert(turnKey(t->frame.layers()[i], i));
    }
    // Placed anew: by another profile, or a mosaic trimmed or not.
    const bool anew = usedBefore.id != loaded.profile.id ||
                      (!loaded.hdu && usedBefore.untrimmed != loaded.profile.untrimmed);
    showFrame(name, std::move(loaded.frame), true, true, true);
    Target& t = *find(name);
    t.file = command.path;
    t.fileHdu = loaded.hdu;
    t.mosaicFiles = std::move(loaded.mosaicFiles);
    t.profile = std::move(loaded.profile);
    t.profiles = std::move(sent);
    for (std::size_t i = 0; i < t.frame.layers().size(); ++i) {   // the profile's hidden layers
        Layer& layer = t.frame.layers()[i];
        const std::string key = turnKey(layer, i);
        if (!anew && had.contains(key)) continue;   // as it was left
        layer.visible = true;
        if (loaded.start.visible)
            if (const auto v = loaded.start.visible->find(key); v != loaded.start.visible->end())
                layer.visible = v->second;
    }
    t.settings = settingsOnOpening(before, std::move(loaded.start.settings), anew, had);
    if (t.settings != before) notifyEvent(name, TargetEvent::Settings);
    emitRegions(name);
    return name;
}

math::Resolver TargetStore::mathResolver() {
    return [this](const std::string& name) -> std::optional<math::Operand> {
        if (name.empty() || !find(name)) return std::nullopt;
        math::Operand op;
        op.frame = pullFrame(name);   // shares the layers' pixels (read in parts: when evaluated)
        return op;
    };
}

namespace {

math::Request mathRequest(const MathCommand& command) {
    return {command.expression, command.bindings,
            command.float64 ? math::ResultType::Float64 : math::ResultType::Float32};
}

/// A MathError as a request error, with a caret under where it is.
RemoteError badExpression(const math::MathError& e, const std::string& expression) {
    return badRequest(e.marked(expression));
}

/// Resolves from frames taken earlier: safe on a worker.
math::Resolver snapshotResolver(std::shared_ptr<const std::map<std::string, std::optional<math::Operand>>> operands) {
    return [operands](const std::string& name) -> std::optional<math::Operand> {
        const auto it = operands->find(name);
        return it == operands->end() ? std::nullopt : it->second;
    };
}

/// What `plan` says of a run; the result's target is left unset.
MathOutcome outcomeOf(const math::Plan& plan) {
    MathOutcome out;
    out.inputs = plan.names;
    out.reference = plan.reference;
    out.notes = plan.notes;
    out.summary = plan.summary();
    return out;
}

} // namespace

TargetStore::MathStart TargetStore::prepareMath(const MathCommand& command) {
    MathStart start;
    start.request = mathRequest(command);
    const math::Resolver resolver = mathResolver();
    try {
        start.plan = math::plan(start.request, resolver);
    } catch (const math::MathError& e) {
        throw badExpression(e, command.expression);
    }
    const std::vector<std::string>& names = start.plan.names;
    start.name = command.target.empty() ? "math (" + names.front() + ")" : command.target;
    if (std::find(names.begin(), names.end(), start.name) != names.end())
        throw badRequest("the result cannot replace its input " + start.name + ": give it another name");
    if (command.recompute && reaches(names, start.name))
        throw badRequest("an input of " + start.name + " is computed from it: it cannot recompute in a loop");
    for (const std::string& n : names) start.operands[n] = resolver(n);
    return start;
}

void TargetStore::installResult(const std::string& name, Frame frame, const MathCommand& command,
                                const math::Plan& plan, bool fresh) {
    FrameSettings settings;
    std::vector<Region> rois;
    if (fresh)
        if (const Target* ref = find(plan.reference)) {
            // The reference's trims, turns, world and ROIs, so the result
            // looks and measures like it.
            settings = ref->settings;
            rois = ref->rois;
        }
    installing_ = true;   // its dependents are recomputed below, once it is a result
    try {
        showFrame(name, std::move(frame), /*display=*/false, /*resetView=*/fresh, /*resetLevels=*/fresh);
    } catch (...) {
        installing_ = false;
        throw;
    }
    installing_ = false;
    Target& t = *find(name);
    t.expression = command.expression;
    t.bindings = command.bindings;
    t.float64 = command.float64;
    t.inputs = plan.names;
    t.recompute = command.recompute;
    t.mathNote.clear();
    if (fresh) {
        t.file.clear();
        t.fileHdu.reset();
        t.mosaicFiles.clear();
        t.settings = std::move(settings);
        t.rois = std::move(rois);
        t.remoteRegions.clear();
        notifyEvent(name, TargetEvent::Settings);
        emitRegions(name);
        setDisplayed(name);
    }
    mathChanged(name);
    inputChanged(name);   // results computed from this one
}

MathOutcome TargetStore::math(const MathCommand& command) {
    MathStart start = prepareMath(command);
    MathOutcome out = outcomeOf(start.plan);
    if (command.checkOnly) return out;
    math::Result result;
    try {
        result = math::evaluate(start.request, mathResolver());
    } catch (const math::MathError& e) {
        throw badExpression(e, command.expression);
    }
    installResult(start.name, std::move(result.frame), command, result.plan, /*fresh=*/true);
    if (const Target* t = find(start.name)) out.target = summaryOf(*t);
    return out;
}

void TargetStore::runJob(const std::string& key, Job job) {
    if (taskRunner_) {
        taskRunner_(key, std::move(job));
        return;
    }
    if (std::function<void()> apply = job()) apply();
}

void TargetStore::startMath(const MathCommand& command, MathDone done) {
    MathStart start = prepareMath(command);
    MathCommand cmd = command;
    cmd.target = start.name;
    cmd.checkOnly = false;
    auto operands = std::make_shared<const Operands>(std::move(start.operands));
    runJob("run:" + start.name, [this, cmd, request = start.request, operands, done]() -> std::function<void()> {
        std::shared_ptr<math::Result> result;
        std::string error;
        try {
            result = std::make_shared<math::Result>(math::evaluate(request, snapshotResolver(operands)));
        } catch (const math::MathError& e) {
            error = badExpression(e, cmd.expression).what();
        } catch (const std::exception& e) {
            error = e.what();
        }
        return [this, cmd, result, error, done] {
            if (!result) {
                if (done) done(nullptr, error);
                return;
            }
            MathOutcome out = outcomeOf(result->plan);
            try {
                installResult(cmd.target, std::move(result->frame), cmd, result->plan, /*fresh=*/true);
            } catch (const std::exception& e) {
                if (done) done(nullptr, e.what());
                return;
            }
            if (const Target* t = find(cmd.target)) out.target = summaryOf(*t);
            if (done) done(&out, {});
        };
    });
}

bool TargetStore::reaches(const std::vector<std::string>& inputs, const std::string& name) const {
    std::vector<std::string> todo = inputs;
    std::vector<std::string> seen;
    while (!todo.empty()) {
        const std::string n = todo.back();
        todo.pop_back();
        if (n == name) return true;
        if (std::find(seen.begin(), seen.end(), n) != seen.end()) continue;
        seen.push_back(n);
        if (const Target* t = find(n); t && t->recompute) todo.insert(todo.end(), t->inputs.begin(), t->inputs.end());
    }
    return false;
}

void TargetStore::setRecompute(const std::string& target, bool on) {
    Target& t = resolve(target);
    if (t.expression.empty()) throw badRequest(t.name + " is not computed by Image Math");
    if (on && reaches(t.inputs, t.name))
        throw badRequest("an input of " + t.name + " is computed from it: it cannot recompute in a loop");
    if (t.recompute == on) return;
    t.recompute = on;
    if (on) t.mathNote.clear();
    mathChanged(t.name);
}

void TargetStore::recomputeNow(const std::string& target) {
    const Target& t = resolve(target);
    if (t.expression.empty()) throw badRequest(t.name + " is not computed by Image Math");
    recompute(t.name);
}

void TargetStore::inputChanged(const std::string& name) {
    std::vector<std::string> dependents;
    for (const Target& t : targets_)
        if (t.recompute && t.name != name && std::find(t.inputs.begin(), t.inputs.end(), name) != t.inputs.end())
            dependents.push_back(t.name);
    for (const std::string& d : dependents) recompute(d);
}

void TargetStore::recompute(const std::string& name) {
    Target* t = find(name);
    if (!t || t->expression.empty()) return;
    MathCommand cmd;
    cmd.expression = t->expression;
    cmd.bindings = t->bindings;
    cmd.float64 = t->float64;
    cmd.recompute = t->recompute;
    cmd.target = name;
    MathStart start;
    try {
        start = prepareMath(cmd);
    } catch (const RemoteError& e) {
        // An input gone or no longer matching: keep the old result.
        const std::string what = e.what();
        t->mathNote = "not recomputed: " + what.substr(0, what.find('\n'));
        mathChanged(name);
        return;
    }
    auto operands = std::make_shared<const Operands>(std::move(start.operands));
    runJob("recompute:" + name, [this, cmd, request = start.request, operands]() -> std::function<void()> {
        std::shared_ptr<math::Result> result;
        std::string error;
        try {
            result = std::make_shared<math::Result>(math::evaluate(request, snapshotResolver(operands)));
        } catch (const std::exception& e) {
            error = e.what();
        }
        return [this, cmd, result, error] {
            Target* r = find(cmd.target);
            // Replaced or shown anew meanwhile: this result is out of date.
            if (!r || r->expression != cmd.expression || r->bindings != cmd.bindings) return;
            if (!result) {
                r->mathNote = "not recomputed: " + error.substr(0, error.find('\n'));
                mathChanged(cmd.target);
                return;
            }
            MathCommand now = cmd;
            now.recompute = r->recompute;
            installResult(cmd.target, std::move(result->frame), now, result->plan, /*fresh=*/false);
        };
    });
}

std::optional<int> TargetStore::entryOf(const io::DataSource& file, const std::optional<int>& hdu,
                                        const std::string& name) {
    const int n = static_cast<int>(file.hdus().size());
    if (!name.empty()) {
        const int found = file.findHdu(name);
        if (found < 0) throw badRequest("no entry named " + name + " in " + file.path());
        return found;
    }
    if (!hdu) return std::nullopt;
    if (*hdu < 0 || *hdu >= n) throw badRequest("no entry " + std::to_string(*hdu) + " (" + std::to_string(n) + " entries)");
    return hdu;
}

std::optional<int> TargetStore::entryToOpen(const io::DataSource& file, const std::optional<int>& hdu,
                                            const std::string& name, bool together) {
    if (const std::optional<int> entry = entryOf(file, hdu, name)) return entry;
    if (dynamic_cast<const io::MosaicFile*>(&file)) return std::nullopt;   // what it is for
    if (together && io::mosaicHdus(file).size() > 1) return std::nullopt;
    if (const int image = file.defaultImageHdu(); image >= 0) return image;
    if (const int table = file.firstTableHdu(); table >= 0) return table;
    throw badRequest(file.path() + " contains no image or table data");
}

Metadata TargetStore::readHeader(const HeaderCommand& command) {
    const std::string file = resolveFile(command.path);
    io::FileCache::Lease f;
    try {
        f = io::FileCache::shared().open(file);
    } catch (const std::exception& e) {
        throw cannotOpen(e, file, command.path);
    }
    if (f->hdus().empty()) throw badRequest(command.path + " has no entries");
    const int entry = entryOf(*f, command.hdu, command.hduName).value_or(0);
    try {
        return f->readHeader(entry);
    } catch (const std::exception& e) {
        throw badRequest(std::string("cannot read the header: ") + e.what());
    }
}

HduListing TargetStore::listHdus(const std::string& path) {
    HduListing out;
    out.path = resolveFile(path);
    try {
        io::FileCache::Lease f = io::FileCache::shared().open(out.path);
        out.hdus = f->hdus();
        out.mosaic = io::mosaicHdus(*f);
    } catch (const std::exception& e) {
        throw cannotOpen(e, out.path, path);
    }
    return out;
}

Frame TargetStore::queryFrame(const FrameQuery& query) {
    const Frame& source = pullFrame(query.target);
    Frame frame;
    frame.setLayoutName(source.layoutName());
    for (const Layer& l : source.layers())
        if (l.document || io::filePixels(l)) frame.layers().push_back(l);   // analyses read parts of the latter
    if (!query.layers.empty()) {
        if (query.layers.size() != frame.layers().size())
            throw badRequest("the target has " + std::to_string(frame.layers().size()) + " layer(s), the query " +
                             std::to_string(query.layers.size()) + " (did it change?)");
        for (std::size_t i = 0; i < query.layers.size(); ++i) {
            const LayerState& s = query.layers[i];
            Layer& l = frame.layers()[i];
            if (s.name != l.name)
                throw badRequest("layer " + std::to_string(i) + " is \"" + l.name + "\", not \"" + s.name +
                                 "\" (did the target change?)");
            l.visible = s.visible;
            l.crop = s.crop;
        }
    }
    checkFramePlane(frame, query.plane);
    return frame;
}

FrameHistogram TargetStore::histogram(const FrameQuery& query, const HistogramSpec& spec) {
    return fv::frameHistogram(queryFrame(query), query.plane, query.area, spec);
}

LineProfile TargetStore::profile(const FrameQuery& query, double x0, double y0, double x1, double y1, double width,
                                 ProfileReduce reduce) {
    for (double v : {x0, y0, x1, y1, width})
        if (!std::isfinite(v)) throw badRequest("line ends and width must be finite");
    // lineProfile samples length + 1 points, each `width` wide.
    if (std::hypot(x1 - x0, y1 - y0) > 1e7 || width > 1e4) throw badRequest("line too long or too wide");
    return fv::lineProfile(queryFrame(query), query.plane, x0, y0, x1, y1, width, reduce);
}

FrameRaster TargetStore::raster(const FrameQuery& query, std::size_t maxPixels) {
    const Frame frame = queryFrame(query);
    const std::size_t limit = maxPixels == 0 ? kMaxRasterPixels : std::min(maxPixels, kMaxRasterPixels);
    const PixelRect box = rasterPixels(frame, query.area);
    if (static_cast<double>(box.width()) * static_cast<double>(box.height()) > static_cast<double>(limit))
        throw badRequest("the area holds " + std::to_string(box.width()) + " x " + std::to_string(box.height()) +
                         " pixels; at most " + std::to_string(limit) + " are sent");
    return fv::frameRaster(frame, query.plane, query.area);
}

SpectralEstimate TargetStore::spectral(const FrameQuery& query, const SpectralSpec& spec) {
    const Frame frame = queryFrame(query);
    const PixelRect box = rasterPixels(frame, query.area);
    double w = static_cast<double>(box.width()), h = static_cast<double>(box.height());
    if (spec.method != SpectralMethod::Periodogram) {
        w = std::min(w, static_cast<double>(spec.segment));
        h = std::min(h, static_cast<double>(spec.segment));
    }
    if (w * h > static_cast<double>(kMaxRasterPixels))
        throw badRequest("the result would hold " + std::to_string(static_cast<long long>(w)) + " x " +
                         std::to_string(static_cast<long long>(h)) + " values; at most " +
                         std::to_string(kMaxRasterPixels) + " are sent: average over segments or choose a smaller area");
    try {
        return fv::frameSpectral(frame, query.plane, query.area, spec);
    } catch (const std::invalid_argument& e) {
        throw badRequest(e.what());
    }
}

RoiStats TargetStore::areaStats(const FrameQuery& query, const Region& roi) {
    return fv::roiStats(queryFrame(query), roi, query.plane);
}

void TargetStore::prunePyramids() {
    if (pyramids_.empty()) return;
    std::vector<const ImageDocument*> live;
    for (const Target& t : targets_)
        for (const Layer& l : t.frame.layers())
            if (l.document) live.push_back(l.document.get());
    std::erase_if(pyramids_, [&live](const KeptPyramid& k) {
        const std::shared_ptr<const ImageDocument> doc = k.document.lock();
        return !doc || doc->version() != k.version || std::find(live.begin(), live.end(), doc.get()) == live.end();
    });
}

std::shared_ptr<const Pyramid> TargetStore::pyramidFor(const Layer& layer, std::size_t plane,
                                                      std::shared_ptr<const Downsampler> method) {
    const ImageDocument& doc = *layer.document;
    const PixelRect shown = layer.shownPixels();
    const std::string name = method->name();
    for (const KeptPyramid& k : pyramids_)
        if (k.document.lock() == layer.document && k.version == doc.version() && k.plane == plane &&
            k.shown.x0 == shown.x0 && k.shown.x1 == shown.x1 && k.shown.y0 == shown.y0 && k.shown.y1 == shown.y1 &&
            k.method == name)
            return k.pyramid;

    // The pyramid holds its own reference to the pixels: an update that
    // replaces the document's image cannot pull them away from under it.
    auto pixels = std::make_shared<const dip::Image>(doc.displayImage());
    const PlaneView part = cropView(planeView(doc, plane), static_cast<std::size_t>(shown.x0),
                                    static_cast<std::size_t>(shown.y0), static_cast<std::size_t>(shown.width()),
                                    static_cast<std::size_t>(shown.height()));
    auto pyramid = std::make_shared<const Pyramid>(part, pixels, std::move(method));
    pyramids_.push_back({layer.document, doc.version(), plane, shown, name, pyramid});
    return pyramid;
}

namespace {

/// A copy of a tile's pixels as a 2-D image of the same type.
dip::Image copyTile(const PlaneView& v) {
    dip::Image out({v.width, v.height}, 1, v.type);
    const std::size_t bytes = v.type.SizeOf();
    auto* dst = static_cast<std::uint8_t*>(out.Origin());
    const auto* src = static_cast<const std::uint8_t*>(v.data);
    const std::ptrdiff_t outStrideY = out.Stride(1);
    for (std::size_t y = 0; y < v.height; ++y) {
        const std::uint8_t* row = src + static_cast<std::ptrdiff_t>(y) * v.strideY * static_cast<std::ptrdiff_t>(bytes);
        std::uint8_t* to = dst + static_cast<std::ptrdiff_t>(y) * outStrideY * static_cast<std::ptrdiff_t>(bytes);
        if (v.strideX == 1) {
            std::memcpy(to, row, v.width * bytes);
        } else {
            for (std::size_t x = 0; x < v.width; ++x)
                std::memcpy(to + x * bytes, row + static_cast<std::ptrdiff_t>(x) * v.strideX * static_cast<std::ptrdiff_t>(bytes),
                            bytes);
        }
    }
    return out;
}

} // namespace

std::vector<TileData> TargetStore::tiles(const TilesCommand& command) {
    if (command.tiles.size() > TilesCommand::kMaxTiles)
        throw badRequest("at most " + std::to_string(TilesCommand::kMaxTiles) + " tiles per request");
    prunePyramids();
    const Frame& frame = pullFrame(command.target);
    const Layer* layer = nullptr;
    std::size_t withData = 0;
    for (const Layer& l : frame.layers()) {
        if (!l.document && !io::filePixels(l)) continue;
        ++withData;
        if (command.layer.empty() ? !layer : l.name == command.layer) layer = &l;
    }
    if (!layer || (command.layer.empty() && withData > 1))
        throw RemoteError(RemoteError::Code::NotFound,
                          withData == 0           ? std::string("the frame has no pixels")
                          : command.layer.empty() ? std::string("name a layer: the frame has several")
                                                  : "no layer '" + command.layer + "'");
    const auto inParts = io::filePixels(*layer);
    const std::size_t planes =
        std::max<std::size_t>(inParts ? inParts->planeCount() : layer->document->planeCount(), 1);
    if (command.plane >= planes)
        throw badRequest("plane " + std::to_string(command.plane) + " out of range: layer '" + layer->name + "' has " +
                         std::to_string(planes) + " plane(s)");
    const std::string methodName = command.downsample.empty() ? std::string("mean") : command.downsample;
    std::shared_ptr<const Downsampler> method = findDownsampler(methodName);
    if (!method) throw badRequest("unknown downsampling method '" + methodName + "'");
    if (layer->shownPixels().empty()) throw badRequest("layer '" + layer->name + "' shows no pixels");
    if (inParts) {   // read in parts: each tile from the file
        const PixelRect shown = layer->shownPixels();
        std::vector<TileData> out;
        out.reserve(command.tiles.size());
        for (const auto& [tx, ty] : command.tiles) {
            try {
                bool sampled = false;
                dip::Image image = inParts->tile(command.plane, shown, command.level, tx, ty, *method,
                                                 command.sampleOk ? &sampled : nullptr);
                out.push_back(TileData{tx, ty, std::move(image), sampled});
            } catch (const std::out_of_range&) {
                throw badRequest("tile (" + std::to_string(tx) + ", " + std::to_string(ty) + ") of level " +
                                 std::to_string(command.level) + " is outside the pyramid of layer '" + layer->name +
                                 "'");
            }
        }
        return out;
    }

    const std::shared_ptr<const Pyramid> pyramid = pyramidFor(*layer, command.plane, std::move(method));
    if (command.level >= pyramid->levelCount())
        throw badRequest("level " + std::to_string(command.level) + " out of range: the pyramid has " +
                         std::to_string(pyramid->levelCount()) + " level(s)");
    std::vector<TileData> out;
    out.reserve(command.tiles.size());
    for (const auto& [tx, ty] : command.tiles) {
        if (tx >= pyramid->tilesX(command.level) || ty >= pyramid->tilesY(command.level))
            throw badRequest("tile (" + std::to_string(tx) + ", " + std::to_string(ty) + ") is outside level " +
                             std::to_string(command.level));
        std::shared_ptr<const PyramidTile> keep;
        out.push_back(TileData{tx, ty, copyTile(pyramid->tileView(command.level, tx, ty, keep))});
    }
    return out;
}

} // namespace fv::remote
