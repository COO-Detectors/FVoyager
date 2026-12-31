#include "fv/core/FileLoad.h"

#include "fv/core/Error.h"
#include "fv/core/ImageDocument.h"
#include "fv/core/ImageMath.h"
#include "fv/core/ImageSplit.h"
#include "fv/core/Layout.h"
#include "fv/core/ProfileLayout.h"
#include "fv/core/Trim.h"
#include "fv/core/io/DataSource.h"
#include "fv/core/io/FilePixels.h"
#include "fv/core/io/Mosaic.h"
#include "fv/core/io/MosaicFile.h"
#include "fv/core/remote/TargetStore.h"

#include <QFile>
#include <QFileInfo>

#include <algorithm>
#include <cstddef>
#include <exception>
#include <filesystem>
#include <functional>
#include <iterator>
#include <mutex>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>

namespace fv {

namespace {

using Notes = std::vector<std::string>;

/// A file's name without its folder, as UTF-8.
std::string shownName(const io::DataSource& file) {
    return QFileInfo(QFile::decodeName(QByteArray::fromStdString(file.path()))).fileName().toStdString();
}

const io::DataSourceEntry& entryAt(const io::DataSource& file, int hdu) {
    return file.hdus()[static_cast<std::size_t>(hdu)];
}

/// The header of the file's first entry; nullopt if there is none to read.
std::optional<Metadata> primaryHeader(io::DataSource& file) {
    if (file.hdus().empty()) return std::nullopt;
    try {
        return file.readHeader(file.hdus().front().index);
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

/// A mosaic big enough to show placed before its pixels are read: 32 MB
/// of pixels (a few tenths of a second to read, more if compressed).
bool worthPlanning(const std::vector<io::DataSource*>& files) {
    std::size_t bytes = 0;
    for (io::DataSource* f : files)
        for (int hdu : io::mosaicHdus(*f)) bytes += io::imageBytes(entryAt(*f, hdu));
    return bytes >= std::size_t{32} << 20;
}

/// The planned layers' pixels, read here and now.
void readNow(Frame& planned, const std::vector<io::DataSource*>& files) {
    std::vector<std::pair<std::size_t, std::shared_ptr<ImageDocument>>> read;
    std::mutex mutex;
    io::readPlannedLayers(planned, files, [&](std::size_t i, std::shared_ptr<ImageDocument> d) {
        const std::lock_guard lock(mutex);
        read.emplace_back(i, std::move(d));
    });
    for (auto& [i, d] : read) {
        planned.layers()[i].document = std::move(d);
        planned.layers()[i].remote.reset();
    }
}

/// The headers of the files' first entries, by path.
class PrimaryHeaders {
public:
    explicit PrimaryHeaders(const std::vector<io::DataSource*>& files) {
        for (io::DataSource* f : files)
            if (auto header = primaryHeader(*f)) byPath_[f->path()] = std::move(*header);
    }

    /// The one of the layer's file; null if there is none.
    const Metadata* of(const Layer& layer) const {
        const auto p = byPath_.find(layer.source.path);
        return p != byPath_.end() ? &p->second : nullptr;
    }

private:
    std::map<std::string, Metadata> byPath_;
};

/// The layers' `[labels]`, from each one's header, then its file's primary.
/// Labels that cannot be used are noted.
void labelLayers(Frame& frame, const Profile& profile, const std::vector<io::DataSource*>& files, Notes& notes) {
    try {
        const auto labels = ProfileLabels::of(profile);
        if (!labels) return;
        const PrimaryHeaders primaries(files);
        for (Layer& layer : frame.layers())
            if (const auto label =
                    labels->layerLabel(layer.hasPixels() ? &layer.metadata() : nullptr, primaries.of(layer)))
                layer.label = *label;
    } catch (const std::exception& e) {
        notes.push_back(std::string("layer labels not used: ") + e.what());
    }
}

/// The profile's `[split]`; nullopt also if it cannot be used, which is noted.
std::optional<ProfileSplit> splitOf(const Profile& profile, Notes& notes) {
    try {
        return ProfileSplit::of(profile);
    } catch (const std::exception& e) {
        notes.push_back(std::string("not split into its outputs: ") + e.what());
        return std::nullopt;
    }
}

/// Puts a layer for each output in the place of the images the profile
/// splits, where they were. Images it cannot split stay as they are, which
/// is noted. Whether any was split.
bool splitImages(Frame& frame, const ProfileSplit& split, const ProfileLayout* layout, Notes& notes) {
    const bool several = frame.layers().size() > 1;
    std::vector<Layer> out;
    bool any = false;
    std::string problem;
    for (Layer& layer : frame.layers()) {
        std::vector<Layer> pieces;
        if (split.applies(layer.metadata()) &&
            !(layout && layout->excluded({&layer.metadata(), layer.width(), layer.height(), nullptr}))) {
            try {
                if (!layer.document) throw Failure("it is too large to hold in memory");
                pieces = splitLayer(layer, split.grid, several ? layer.name : std::string());
            } catch (const std::exception& e) {
                if (problem.empty()) problem = (several ? layer.name + " " : std::string()) + "not split into its outputs: " + e.what();
            }
        }
        if (pieces.empty()) {
            out.push_back(std::move(layer));
            continue;
        }
        any = true;
        std::move(pieces.begin(), pieces.end(), std::back_inserter(out));
    }
    frame.layers() = std::move(out);
    if (!problem.empty()) notes.push_back(std::move(problem));
    return any;
}

/// Places the frame's layers by the profile's layout, if it knows them all.
void placeOutputs(Frame& frame, const ProfileLayout& layout, const std::vector<io::DataSource*>& files) {
    const PrimaryHeaders primaries(files);
    std::vector<LayoutInput> inputs;
    for (const Layer& layer : frame.layers())
        inputs.push_back({&layer.metadata(), layer.width(), layer.height(), primaries.of(layer)});
    const auto placed = layout.place(inputs);
    if (!placed) return;
    for (std::size_t i = 0; i < placed->size(); ++i) {
        Layer& layer = frame.layers()[i];
        layer.toFrame = (*placed)[i].toFrame;
        layer.crop = (*placed)[i].crop;
        layer.scan = (*placed)[i].scan;
        layer.ccd = (*placed)[i].ccd;
    }
    frame.setLayoutName(layout.name());
}

struct LoadedMosaic {
    Frame frame;
    std::optional<ProfileWorld> world;
    const Profile* profile = nullptr;   ///< null if it could not be used
};

/// The files' images as one mosaic: placed by `profile` if it fits
/// (outputs shown whole when `untrimmed`), else by DETSEC or in a grid,
/// with the profile's labels and world.
LoadedMosaic loadMosaic(const std::vector<io::DataSource*>& files, const Profile* profile,
                        const std::vector<std::string>& ignoredSections, bool untrimmed, bool plan, Notes& notes) {
    LoadedMosaic out;
    // The profile, if any, places the layers first; the DETSEC and grid
    // layouts remain for files it does not fit.
    const std::vector<std::shared_ptr<ILayoutProvider>> fallback = {std::make_shared<DetsecLayout>(ignoredSections),
                                                                    std::make_shared<GridLayout>()};
    std::vector<std::shared_ptr<ILayoutProvider>> providers = fallback;
    std::shared_ptr<ProfileLayout> layout;
    io::LeaveOut leaveOut;   // what the profile says is no image of the detector
    if (profile) {
        try {
            if (ProfileLayout::hasLayout(*profile)) {
                layout = std::make_shared<ProfileLayout>(*profile);
                layout->setTrimmed(!untrimmed);
                providers.insert(providers.begin(), layout);
                leaveOut = [layout](const LayoutInput& input) { return layout->excluded(input); };
            }
            out.world = profileWorld(*profile);
        } catch (const std::exception& e) {
            providers = fallback;
            layout.reset();
            leaveOut = {};
            out.world.reset();
            notes.push_back("profile " + profile->name() + " not used: " + e.what());
            profile = nullptr;
        }
    }
    // A saved mosaic on its own: as it was saved.
    if (const auto* saved = files.size() == 1 ? dynamic_cast<const io::MosaicFile*>(files.front()) : nullptr)
        providers.insert(providers.begin(), saved->layout());
    const std::optional<ProfileSplit> split = profile ? splitOf(*profile, notes) : std::nullopt;
    plan = plan && !split;   // cut up once they are read
    bool inParts = false;    // a layer too large to hold
    for (io::DataSource* f : files)
        for (int hdu : io::mosaicHdus(*f)) inParts = inParts || io::readsInParts(*f, hdu);
    std::optional<Frame> planned;
    if (inParts || (plan && worthPlanning(files))) planned = io::planMosaic(files, providers, leaveOut);
    if (planned && inParts) {
        for (Layer& layer : planned->layers())
            for (io::DataSource* f : files)
                if (f->path() == layer.source.path && io::readsInParts(*f, layer.source.hdu))
                    layer.remote = io::FilePixels::open(*f, layer.source.hdu);
        if (!plan) readNow(*planned, files);
    }
    out.frame = planned ? std::move(*planned) : io::loadMosaic(files, providers, leaveOut);
    if (split && splitImages(out.frame, *split, layout.get(), notes) && layout &&
        out.frame.layoutName() != layout->name())
        placeOutputs(out.frame, *layout, files);
    if (profile && layout) {
        if (out.frame.layoutName() != layout->name()) {
            if (out.world && !out.world->fixed) out.world->map.reset();
            notes.push_back("profile " + profile->name() + " does not fit this file");
        } else if (untrimmed && out.world && out.world->map) {
            // Spread apart, the layout is no longer to scale.
            out.world->map.reset();
            notes.emplace_back("outputs shown whole and spread apart, so no focal-plane coordinates");
        }
    }
    if (profile) labelLayers(out.frame, *profile, files, notes);
    out.profile = profile;
    return out;
}

/// One entry of a file as a frame, with its readout when `profile` knows
/// it (for CCD Regions).
Frame entryFrame(io::DataSource& file, int hdu, const Profile* profile) {
    Frame frame;
    if (io::readsInParts(file, hdu)) {   // too large to hold: its tiles are read as they are shown
        Layer layer;
        const io::DataSourceEntry& e = entryAt(file, hdu);
        layer.name = e.extName.empty() ? "HDU " + std::to_string(hdu) : e.extName;
        layer.source = SourceRef{file.path(), hdu};
        layer.remote = io::FilePixels::open(file, hdu);
        frame.layers().push_back(std::move(layer));
    } else {
        frame = Frame::single(file.readImage(hdu));
    }
    if (!profile || frame.layers().size() != 1 || !ProfileLayout::hasLayout(*profile)) return frame;
    // Its scan order and CCD sections when the profile knows them (e.g. for CCD Regions).
    try {
        std::optional<Metadata> primary;
        if (!file.hdus().empty()) primary = file.readHeader(file.hdus().front().index);
        const ProfileLayout layout(*profile);
        Layer& l = frame.layers().front();
        if (const auto p = layout.placement({&l.metadata(), l.width(), l.height(), primary ? &*primary : nullptr})) {
            l.scan = p->scan;
            l.ccd = p->ccd;
        }
    } catch (const std::exception&) {
        // A malformed profile, or an unreadable primary header: no readout.
    }
    return frame;
}

/// Splits one entry shown on its own into its outputs if the profile says
/// so, placed by its layout if that knows them, and labels them. The focal
/// plane they are then placed in, if any.
std::optional<ProfileWorld> splitEntry(Frame& frame, io::DataSource& file, const Profile& profile, bool untrimmed,
                                       Notes& notes) {
    const std::optional<ProfileSplit> split = splitOf(profile, notes);
    if (!split) return std::nullopt;
    std::optional<ProfileLayout> layout;
    std::optional<ProfileWorld> world;
    try {
        if (ProfileLayout::hasLayout(profile)) {
            layout.emplace(profile);
            layout->setTrimmed(!untrimmed);
        }
        world = profileWorld(profile);
    } catch (const std::exception& e) {
        layout.reset();
        notes.push_back("the profile's layout was not used: " + std::string(e.what()));
    }
    const bool known = frame.layers().front().scan.has_value();   // whole, it is one of the layout's outputs
    if (!splitImages(frame, *split, layout ? &*layout : nullptr, notes)) return std::nullopt;
    if (layout) placeOutputs(frame, *layout, {&file});
    labelLayers(frame, profile, {&file}, notes);
    const bool placed = layout && frame.layoutName() == layout->name();
    if (layout && !placed && !known) notes.push_back("profile " + profile.name() + " does not fit this file");
    if (!placed || !world) return std::nullopt;   // shown as it would be whole: its header's coordinates
    if (untrimmed && world->map) {
        world->map.reset();
        notes.emplace_back("outputs shown whole and spread apart, so no focal-plane coordinates");
    }
    return world;
}

/// Puts a layer's pixels (those still to be read: by whoever reads them)
/// through `expression`.
void correct(Layer& l, const std::shared_ptr<const math::PixelExpression>& expression) {
    if (const auto parts = io::filePixels(l)) l.remote = parts->corrected(expression);
    else if (l.pending())   // its pixels when they are read
        l.remote = std::make_shared<PendingPixels>(l.width(), l.height(), l.planeCount(),
                                                   expression->header(l.metadata()), l.remote->displayName());
    else if (l.document) l.document = expression->apply(*l.document);
}

/// What a saved mosaic says of its layers besides their places.
void asSaved(Frame& frame, const std::vector<io::DataSource*>& files, Notes& notes) {
    for (Layer& layer : frame.layers()) {
        const io::MosaicFile* file = nullptr;
        for (const io::DataSource* f : files)
            if (f->path() == layer.source.path) file = dynamic_cast<const io::MosaicFile*>(f);
        if (!file) continue;
        const io::MosaicLayer& saved = file->definition().layers.at(static_cast<std::size_t>(layer.source.hdu));
        layer.label = saved.label;
        layer.scan = saved.scan;
        layer.ccd = saved.ccd;
        layer.ignoredSections = saved.ignoredSections;
        if (saved.values.empty()) continue;
        LayerValues values{saved.values, shownName(*file)};
        try {
            correct(layer, std::make_shared<const math::PixelExpression>(saved.values));
        } catch (const std::exception& e) {
            values.applied = false;
            values.problem = e.what();
            notes.push_back(layer.name + ": values are as stored, as the saved expression was not used: " + e.what());
        }
        layer.values = std::move(values);
    }
}

/// How a saved mosaic starts out: its hidden layers and world coordinates.
void startAsSaved(ViewRecord& start, Frame& frame, const io::MosaicDefinition& saved) {
    std::map<std::string, bool> visible;
    for (std::size_t i = 0; i < frame.layers().size() && i < saved.layers.size(); ++i)
        visible[turnKey(frame.layers()[i], i)] = frame.layers()[i].visible = saved.layers[i].visible;
    if (std::any_of(visible.begin(), visible.end(), [](const auto& v) { return !v.second; }))
        start.visible = std::move(visible);
    // None, rather than unset: a window would keep those of the image before
    // for layers of the same names.
    start.settings.turns.emplace();
    start.settings.trims.emplace();
    if (saved.world || !saved.useHeaderWorld) {
        WorldSettings w;
        w.profile = saved.world;
        w.useHeader = saved.useHeaderWorld;
        start.settings.world = w;
    }
}

/// The profile's `[values]` expression put through `frame`'s pixels (those
/// still to be read: by whoever reads them), or with `asStored` only noted
/// on its layers. Images its layout excludes are left alone. One that
/// cannot be used is noted there and in `notes`.
void applyValues(Frame& frame, const Profile& profile, bool asStored, const std::string& fileName, Notes& notes) {
    LayerValues values;
    values.profile = profile.name();
    std::shared_ptr<const math::PixelExpression> expression;
    try {
        const auto given = ProfileValues::of(profile);
        if (!given) return;
        values.expression = given->expression;
        expression = std::make_shared<const math::PixelExpression>(given->expression);
    } catch (const std::exception& e) {
        values.applied = false;
        values.problem = e.what();
        notes.push_back(fileName + ": values are as stored, as the profile's expression was not used: " + e.what());
        for (Layer& l : frame.layers()) l.values = values;
        return;
    }
    std::optional<ProfileLayout> layout;
    try {
        if (ProfileLayout::hasLayout(profile)) layout.emplace(profile);
    } catch (const std::exception&) {   // reported where it is used
    }
    values.applied = !asStored;
    for (Layer& l : frame.layers()) {
        if (!l.hasPixels()) continue;
        // Not an image of the detector, so not in its units either.
        if (layout && layout->excluded({&l.metadata(), l.width(), l.height(), nullptr})) continue;
        l.values = values;
        if (asStored) continue;
        correct(l, expression);
    }
}

/// Header sections the profile says are wrong in these files.
std::vector<std::string> ignoredBy(const Profile* profile, const std::string& fileName, Notes& notes) {
    if (!profile) return {};
    try {
        if (auto sections = ProfileSections::of(*profile)) return std::move(sections->ignore);
    } catch (const std::exception& e) {
        notes.push_back(fileName + ": the profile's sections were not used: " + e.what());
    }
    return {};
}

/// What the profile's `[defaults]` say, for the frame's layers.
void startWithDefaults(ViewRecord& start, const Frame& frame, const Profile& profile, const std::string& fileName,
                       Notes& notes) {
    try {
        const auto defaults = ProfileDefaults::of(profile);
        if (!defaults) return;
        std::vector<std::string> names;
        for (std::size_t i = 0; i < frame.layers().size(); ++i) names.push_back(turnKey(frame.layers()[i], i));
        ViewRecord d = defaults->record(names);
        start.settings.trims = std::move(d.settings.trims);
        start.settings.turns = std::move(d.settings.turns);
        start.visible = std::move(d.visible);
    } catch (const std::exception& e) {
        notes.push_back(fileName + ": the profile's defaults were not used: " + e.what());
    }
}

/// Layers too large to hold: said, as some tools then work on parts.
void noteReadInParts(const Frame& frame, const std::string& fileName, Notes& notes) {
    std::size_t n = 0, bytes = 0;
    for (const Layer& l : frame.layers())
        if (const auto p = io::filePixels(l)) {
            ++n;
            bytes += p->bytes();
        }
    if (n)
        notes.push_back((n == 1 ? fileName : std::to_string(n) + " layer(s)") + " (" + io::formatBytes(bytes) +
                        ") read in parts from disk, as shown");
}

} // namespace

FileChoices LoadContext::choicesFor(const std::string& path) const {
    const auto it = choices.find(path);
    return it != choices.end() ? it->second : FileChoices{};
}

LoadedFile loadFile(const LoadContext& context, const LoadRequest& request, std::vector<std::string>& notes) {
    if (request.files.empty()) throw std::invalid_argument("loadFile: no file");
    LoadedFile out;
    const std::vector<io::DataSource*>& files = request.files;
    io::DataSource& main = *files.front();
    const std::string fileName = shownName(main);
    std::string profileNote;
    const Profile* profile = profileFor(context, main, &profileNote);
    std::vector<std::string> ignoredSections;
    std::optional<ProfileWorld> world;
    const std::size_t notesBefore = notes.size();
    if (!profileNote.empty()) notes.push_back(profileNote);
    out.name = io::fileStem(main.path());
    if (files.size() > 1)
        for (const io::DataSource* f : files) out.mosaicFiles.push_back(f->path());
    out.hdu = request.hdu;
    if (!out.hdu && files.size() == 1)
        out.hdu = remote::TargetStore::entryToOpen(main, std::nullopt, {}, /*together=*/true);
    if (out.hdu) {   // that entry alone
        io::DataSource& file = request.hdu && request.entryFile ? *request.entryFile : main;
        remote::TargetStore::entryToOpen(file, out.hdu, {}, /*together=*/false);   // throws if there is none
        const io::DataSourceEntry& entry = entryAt(file, *out.hdu);
        if (&file != &main) {
            profile = profileFor(context, file);
            out.name = io::fileStem(file.path());
        }
        // Else a table or a group: no image; the HDU list, the header and
        // the Table panel show it.
        if (entry.hasImageData()) out.frame = entryFrame(file, *out.hdu, profile);
        out.file = file.path();
        if (profile && !out.frame.empty()) {
            Notes said;
            world = splitEntry(out.frame, file, *profile, context.choicesFor(file.path()).untrimmed, said);
            for (const std::string& note : said) notes.push_back(shownName(file) + ": " + note);
        }
        if (io::mosaicHdus(file).size() > 1)
            out.name += "[" + (entry.extName.empty() ? std::to_string(*out.hdu) : entry.extName) + "]";
        ignoredSections = ignoredBy(profile, fileName, notes);
    } else {   // several images as one, as Ctrl+M would show them
        ignoredSections = ignoredBy(profile, fileName, notes);
        Notes said;
        LoadedMosaic m = loadMosaic(files, profile, ignoredSections, context.choicesFor(main.path()).untrimmed,
                                    request.plan, said);
        out.frame = std::move(m.frame);
        world = m.world;
        profile = m.profile;
        std::string together;
        for (const std::string& note : said) together += (together.empty() ? "" : "; ") + note;
        if (!together.empty()) notes.push_back(fileName + ": " + together);
        out.file = main.path();
        if (files.size() > 1) out.name += " +" + std::to_string(files.size() - 1) + " file(s)";
    }
    for (Layer& l : out.frame.layers()) l.ignoredSections = ignoredSections;
    asSaved(out.frame, files, notes);
    if (const auto* saved = dynamic_cast<const io::MosaicFile*>(&main); saved && !out.hdu && files.size() == 1)
        startAsSaved(out.start, out.frame, saved->definition());
    if (profile) applyValues(out.frame, *profile, context.choicesFor(out.file).valuesAsStored, fileName, notes);
    if (profile && !out.frame.empty()) startWithDefaults(out.start, out.frame, *profile, fileName, notes);
    noteReadInParts(out.frame, fileName, notes);
    if (world && world->map) {
        WorldSettings w;
        w.profile = world->map;
        w.useHeader = world->useHeader;
        out.start.settings.world = w;
    }
    const FileChoices choices = context.choicesFor(out.file);
    if (profile) {
        out.profile.id = profile->id();
        out.profile.name = profile->name();
    }
    out.profile.byHand = choices.profile.has_value();
    out.profile.untrimmed = choices.untrimmed;
    out.profile.valuesAsStored = choices.valuesAsStored;
    out.profile.notes.assign(notes.begin() + static_cast<std::ptrdiff_t>(notesBefore), notes.end());
    return out;
}

const Profile* profileFor(const LoadContext& context, io::DataSource& file, std::string* note) {
    if (note) note->clear();
    if (!context.profiles || dynamic_cast<const io::MosaicFile*>(&file)) return nullptr;   // a saved mosaic says it all
    if (const auto chosenName = context.choicesFor(file.path()).profile) {
        if (chosenName->empty()) return nullptr;   // none, by hand
        if (const Profile* chosen = context.profiles->find(*chosenName)) return chosen;
        if (note)
            *note = "the profile chosen for " + shownName(file) + " (" + *chosenName + ") is gone; using the best match";
    }
    std::vector<Metadata> headers;
    const ProfileLibrary::Choice choice = context.profiles->best(matchInput(file, headers));
    if (note && note->empty() && choice.profile && choice.tie)
        *note = "other profiles match as well (Image ▸ Profile to choose)";
    return choice.profile;
}

std::vector<std::filesystem::path> exposureFiles(
    const LoadContext& context, io::DataSource& file,
    const std::function<std::optional<Metadata>(const std::filesystem::path&)>& readPrimary) {
    if (io::isAddress(file.path())) throw Failure("the other files of an exposure are only looked for on disk");
    const Profile* profile = profileFor(context, file);
    if (!profile) throw Failure("no profile for " + shownName(file) + ", so nothing says which files belong with it");
    const std::optional<ProfileGroup> group = ProfileGroup::of(*profile);
    if (!group)
        throw Failure("profile " + profile->name() + " has no [group], so nothing says which files belong with " +
                      shownName(file));
    const std::filesystem::path mine(file.path());
    std::vector<std::filesystem::path> out{mine};
    for (const std::filesystem::path& p : group->members(mine, readPrimary)) {
        std::error_code e;
        if (!std::filesystem::equivalent(p, mine, e)) out.push_back(p);
    }
    if (out.size() < 2) throw Failure("no other files of the exposure of " + shownName(file) + " in its folder");
    return out;
}

ProfileMatchInput matchInput(io::DataSource& file, std::vector<Metadata>& headers) {
    ProfileMatchInput in;
    headers.clear();
    if (file.hdus().empty()) return in;
    in.fileName = shownName(file);
    const std::vector<int> images = io::mosaicHdus(file);
    headers.reserve(images.size() + 1);
    auto read = [&](int hdu) {
        try {
            headers.push_back(file.readHeader(hdu));
        } catch (const std::exception&) {   // matched without it
        }
    };
    const int primary = file.hdus().front().index;
    read(primary);
    for (int hdu : images) {
        if (hdu != primary) read(hdu);
        const std::vector<long long>& axes = entryAt(file, hdu).axes;
        if (axes.size() >= 2)
            in.imageSizes.push_back({static_cast<std::size_t>(axes[0]), static_cast<std::size_t>(axes[1])});
    }
    for (const Metadata& header : headers) in.headers.push_back(&header);
    return in;
}

std::string appliedValues(const Frame& frame) {
    for (const Layer& l : frame.layers())
        if (l.values && l.values->applied) return l.values->expression;
    return {};
}

} // namespace fv
