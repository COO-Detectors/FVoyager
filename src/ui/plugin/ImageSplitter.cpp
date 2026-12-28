#include "fv/ui/plugin/ImageSplitter.h"

#include "fv/core/Error.h"
#include "fv/core/Region.h"
#include "fv/ui/plugin/PluginHost.h"

#include <QTimer>

#include <algorithm>
#include <utility>

namespace fv::ui {

namespace {

const QString kSplits = QStringLiteral("splits");

/// The colour and style tell the outputs from header and CCD Regions sections.
fv::Region outline(const std::string& name, long long width, long long height, const std::string& source,
                   const std::string& description) {
    fv::Region r = fv::Region::pixelRect(name, 0, width - 1, 0, height - 1);
    r.source = source;
    r.description = description;
    r.style.color = {255, 230, 0, 255};
    r.style.line = fv::LineStyle::DashDot;
    return r;
}

bool sameOutline(const fv::Region& a, const fv::Region& b) {
    return a.name == b.name && a.layer == b.layer && a.xMin == b.xMin && a.xMax == b.xMax && a.yMin == b.yMin &&
           a.yMax == b.yMax;
}

} // namespace

ImageSplitter::ImageSplitter(PluginHost& host, PluginMemory memory, QString id, QObject* parent)
    : QObject(parent), host_(host), memory_(std::move(memory)), id_(std::move(id)) {
    connect(&host_, &PluginHost::dataChanged, this, &ImageSplitter::updateOutlines);
    connect(&host_, &PluginHost::fileChanged, this, [this] { recalled_.clear(); });
    connect(&host_, &PluginHost::shownEntryChanged, this, &ImageSplitter::recall);
}

ImageSplitter::Source ImageSplitter::source() const {
    if (host_.displayName() == id_ && !source_.layers.empty()) return source_;
    Source s{{}, host_.plane(), host_.displayName()};
    for (const fv::Layer& layer : host_.frame().layers()) {
        if (!layer.visible) continue;
        if (layer.pending()) throw fv::Failure("the image is still being read");
        if (!layer.document) throw fv::Failure("an image on a server cannot be split here");
        s.layers.push_back(layer);
    }
    if (s.layers.empty()) throw fv::Failure("no image is shown");
    return s;
}

void ImageSplitter::show(Source source, std::vector<remote::LayerData> layers, const QJsonObject& options,
                         bool resetView) {
    remote::ShowCommand command;
    command.target = id_.toStdString();
    command.layers = std::move(layers);
    command.layout = "explicit";
    command.resetView = resetView;
    command.resetLevels = resetView;
    // The source's entry of the open file (also while the result is shown), if any.
    const QString entry = memory_.entry().section(QLatin1Char('/'), 0, 0);
    // The result's memory goes with the source's.
    host_.showTarget(std::move(command), PluginHost::TargetMemory::OfShown);
    source_ = std::move(source);
    if (entry.isEmpty()) return;
    QJsonObject splits = memory_.value(kSplits, PluginMemory::Scope::File).toObject();
    splits[entry] = options;
    memory_.setValue(kSplits, splits, PluginMemory::Scope::File);
}

bool ImageSplitter::splitIsOpen() const { return !source_.layers.empty() && host_.hasTarget(id_); }

void ImageSplitter::recall() {
    const QString entry = memory_.entry();
    if (!splitAgain_ || entry.isEmpty() || entry.contains(QLatin1Char('/')) || recalled_.contains(entry)) return;
    recalled_.insert(entry);   // once per file opening: going back to the image shows the image
    const QJsonObject last = memory_.value(kSplits, PluginMemory::Scope::File).toObject().value(entry).toObject();
    if (last.isEmpty()) return;
    // After the window has finished showing the entry: splitting shows another image.
    QTimer::singleShot(0, this, [this, entry, last] {
        const std::vector<fv::Layer>& layers = host_.frame().layers();
        const bool whole = std::all_of(layers.begin(), layers.end(),
                                       [](const fv::Layer& l) { return l.source.output.empty(); });
        // Else moved on meanwhile, or its profile has split it by now.
        if (memory_.entry() == entry && whole) emit again(last);
    });
}

void ImageSplitter::setOutlines(bool on) {
    outlines_ = on;
    updateOutlines();
}

void ImageSplitter::setPreview(bool on) {
    preview_ = on;
    updateOutlines();
}

void ImageSplitter::setOutputs(Outputs outputs, std::string blockKey) {
    outputs_ = std::move(outputs);
    blockKey_ = std::move(blockKey);
    updateOutlines();
}

void ImageSplitter::updateOutlines() {
    std::vector<fv::Region> regions;
    const std::string source = id_.toStdString();
    const std::vector<fv::Layer>& layers = host_.frame().layers();
    const bool result = host_.displayName() == id_;
    const bool wanted = outlines_ || (preview_ && !result);
    for (std::size_t i = 0; wanted && i < layers.size(); ++i) {
        const fv::Layer& layer = layers[i];
        if (!layer.visible) continue;
        if (result) {   // each layer is an output, wherever it was placed or turned
            const fv::MetadataRecord* block = layer.metadata().find(blockKey_);
            fv::Region r = outline(layer.name, static_cast<long long>(layer.width()),
                                   static_cast<long long>(layer.height()), source, block ? block->value : std::string());
            r.layer = static_cast<int>(i);
            regions.push_back(fv::transformed(std::move(r), layer.toFrame));
        } else if (outputs_) {
            for (const fv::SplitOutput& o : outputs_(layer))
                regions.push_back(fv::transformed(outline(o.name, o.width, o.height, source, o.section()),
                                                  layer.toFrame * fv::Affine2D::translation(static_cast<double>(o.x0),
                                                                                            static_cast<double>(o.y0))));
        }
    }
    if (std::equal(regions.begin(), regions.end(), sent_.begin(), sent_.end(), sameOutline)) return;
    sent_ = regions;
    host_.setPluginRegions(id_, std::move(regions));
}

} // namespace fv::ui
