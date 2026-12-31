#include "fv/core/io/MosaicFile.h"

#include "../Text.h"
#include "fv/core/Error.h"
#include "fv/core/QtPath.h"
#include "fv/core/io/DataFormat.h"
#include "fv/core/io/FileCache.h"
#include "fv/core/io/HeaderSections.h"
#include "fv/core/io/Mosaic.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QSaveFile>
#include <QString>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <initializer_list>
#include <set>
#include <system_error>
#include <utility>

namespace fv::io {

namespace fs = std::filesystem;

namespace {

constexpr const char* kExtension = ".fvmosaic";
constexpr const char* kFormat = "fvoyager-mosaic";
constexpr int kVersion = 1;
constexpr qint64 kMaxBytes = 16 << 20;

QString q(const std::string& s) { return QString::fromStdString(s); }
QString decoded(const std::string& path) { return QFile::decodeName(QByteArray::fromStdString(path)); }
std::string shownName(const std::string& path) { return fs::path(path).filename().string(); }

// --- reading ----------------------------------------------------------------------

/// A JSON object read key by key; `where` starts its errors. A key it does
/// not know is an error, so that a typing mistake is not ignored.
class Reader {
public:
    Reader(QJsonObject object, std::string where, std::initializer_list<const char*> known)
        : object_(std::move(object)), where_(std::move(where)) {
        for (auto it = object_.begin(); it != object_.end(); ++it)
            if (std::none_of(known.begin(), known.end(), [&](const char* k) { return it.key() == QLatin1String(k); }))
                fail("unknown key \"" + it.key().toStdString() + "\"");
    }

    [[noreturn]] void fail(const std::string& what) const { throw Failure(where_ + what); }
    bool has(const char* key) const { return object_.contains(QLatin1String(key)); }
    QJsonValue value(const char* key) const { return object_.value(QLatin1String(key)); }

    std::string text(const char* key, const std::string& otherwise = {}) const {
        if (!has(key)) return otherwise;
        if (!value(key).isString()) fail(std::string("\"") + key + "\" must be text");
        return value(key).toString().toStdString();
    }
    bool flag(const char* key, bool otherwise) const {
        if (!has(key)) return otherwise;
        if (!value(key).isBool()) fail(std::string("\"") + key + "\" must be true or false");
        return value(key).toBool();
    }
    double number(const char* key, double otherwise) const {
        if (!has(key)) return otherwise;
        const double v = value(key).toDouble(std::nan(""));
        if (!std::isfinite(v)) fail(std::string("\"") + key + "\" must be a number");
        return v;
    }
    long long count(const char* key, long long otherwise) const {
        const double v = number(key, static_cast<double>(otherwise));
        if (v < 0 || v != std::floor(v) || v > 1e9) fail(std::string("\"") + key + "\" must be a whole number, 0 or more");
        return static_cast<long long>(v);
    }
    /// "[1:64,1:2048]", as FITS headers have it, as 0-based pixels.
    std::optional<PixelRect> section(const char* key) const {
        if (!has(key)) return std::nullopt;
        const auto s = parseHeaderSection(text(key));
        if (!s || s->flippedX() || s->flippedY())
            fail(std::string("\"") + key + "\" must be a section such as \"[1:64,1:2048]\"");
        return PixelRect{s->x0 - 1, s->x1 - 1, s->y0 - 1, s->y1 - 1};
    }
    QJsonObject object(const char* key) const {
        if (!value(key).isObject()) fail(std::string("\"") + key + "\" must be an object");
        return value(key).toObject();
    }

private:
    QJsonObject object_;
    std::string where_;
};

MosaicLayer layerFrom(const QJsonValue& json, const std::string& where, const fs::path& folder) {
    if (!json.isObject()) throw Failure(where + "must be an object");
    const Reader in(json.toObject(), where,
                    {"file", "entry", "hdu", "output", "name", "label", "to_frame", "shown", "visible", "scan", "ccd",
                     "ignored_sections", "values"});
    MosaicLayer out;
    const std::string file = in.text("file");
    if (file.empty()) in.fail("needs a \"file\"");
    const fs::path path = toPath(q(file));
    out.path = isAddress(file) ? file : (path.is_absolute() ? path : folder / path).lexically_normal().string();
    if (MosaicDefinition::isDefinition(out.path)) in.fail("a mosaic cannot hold another one (" + file + ")");
    out.entry = in.text("entry");
    out.hdu = in.has("hdu") ? static_cast<int>(in.count("hdu", 0)) : -1;
    if (in.has("output")) {
        const Reader o(in.object("output"), where + "output: ", {"name", "section", "flip_x", "flip_y"});
        const auto block = o.section("section");
        if (!block) o.fail("needs a \"section\"");
        out.output = SplitOutput{o.text("name"),   block->x0, block->y0, block->width(), block->height(),
                                 o.flag("flip_x", false), o.flag("flip_y", false)};
    }
    out.name = in.text("name");
    out.label = in.text("label");
    if (in.has("to_frame")) {
        const QJsonArray a = in.value("to_frame").toArray();
        double v[6] = {};
        bool good = a.size() == 6;
        for (int i = 0; good && i < 6; ++i) {
            v[i] = a[i].toDouble(std::nan(""));
            good = std::isfinite(v[i]);
        }
        out.toFrame = {v[0], v[1], v[3], v[4], v[2], v[5]};
        if (!good || !out.toFrame.invertible())
            in.fail("\"to_frame\" must be six numbers [a, b, tx, c, d, ty], for x' = a x + b y + tx and "
                    "y' = c x + d y + ty");
    }
    out.crop = in.section("shown");
    out.visible = in.flag("visible", true);
    if (in.has("scan")) {
        const Reader s(in.object("scan"), where + "scan: ", {"from_right", "from_top", "fast_along_y"});
        out.scan = ScanOrder{s.flag("from_right", false), s.flag("from_top", false), s.flag("fast_along_y", false)};
    }
    if (in.has("ccd")) {
        const Reader c(in.object("ccd"), where + "ccd: ", {"serial_prescan", "parallel_prescan", "columns", "rows"});
        out.ccd = CcdSections{c.count("serial_prescan", 0), c.count("parallel_prescan", 0), c.count("columns", 0),
                              c.count("rows", 0)};
    }
    if (in.has("ignored_sections")) {
        const QJsonValue v = in.value("ignored_sections");
        if (!v.isArray()) in.fail("\"ignored_sections\" must be a list of keywords");
        for (const QJsonValue& k : v.toArray()) {
            if (!k.isString()) in.fail("\"ignored_sections\" must be a list of keywords");
            out.ignoredSections.push_back(k.toString().toUpper().toStdString());
        }
    }
    out.values = in.text("values");
    return out;
}

// --- writing ----------------------------------------------------------------------

/// Relative to the definition's folder if in it or below, so that they can
/// be moved together.
QString pathToWrite(const std::string& path, const fs::path& folder) {
    if (isAddress(path)) return q(path);
    const fs::path relative = fs::path(path).lexically_normal().lexically_relative(folder);
    const bool below = !relative.empty() && *relative.begin() != "..";
    return QString(toQString(below ? relative : fs::path(path))).replace(u'\\', u'/');
}

QString sectionText(const PixelRect& r) {
    return QStringLiteral("[%1:%2,%3:%4]").arg(r.x0 + 1).arg(r.x1 + 1).arg(r.y0 + 1).arg(r.y1 + 1);
}

QJsonObject toJson(const MosaicLayer& l, const fs::path& folder) {
    QJsonObject o;
    const auto set = [](QJsonObject& to, const char* key, const QJsonValue& v) { to.insert(QLatin1String(key), v); };
    set(o, "file", pathToWrite(l.path, folder));
    if (!l.entry.empty()) set(o, "entry", q(l.entry));
    if (l.hdu >= 0) set(o, "hdu", l.hdu);
    if (l.output) {
        QJsonObject out;
        set(out, "name", q(l.output->name));
        set(out, "section", q(l.output->section()));
        set(out, "flip_x", l.output->flipX);
        set(out, "flip_y", l.output->flipY);
        set(o, "output", out);
    }
    if (!l.name.empty()) set(o, "name", q(l.name));
    if (!l.label.empty()) set(o, "label", q(l.label));
    const Affine2D& t = l.toFrame;
    set(o, "to_frame", QJsonArray{t.a, t.b, t.tx, t.c, t.d, t.ty});
    if (l.crop) set(o, "shown", sectionText(*l.crop));
    if (!l.visible) set(o, "visible", false);
    if (l.scan) {
        QJsonObject s;
        set(s, "from_right", l.scan->fromRight);
        set(s, "from_top", l.scan->fromTop);
        set(s, "fast_along_y", l.scan->fastAlongY);
        set(o, "scan", s);
    }
    if (l.ccd) {
        QJsonObject c;
        set(c, "serial_prescan", static_cast<qint64>(l.ccd->serialPrescan));
        set(c, "parallel_prescan", static_cast<qint64>(l.ccd->parallelPrescan));
        set(c, "columns", static_cast<qint64>(l.ccd->columns));
        set(c, "rows", static_cast<qint64>(l.ccd->rows));
        set(o, "ccd", c);
    }
    if (!l.ignoredSections.empty()) {
        QJsonArray a;
        for (const std::string& k : l.ignoredSections) a.append(q(k));
        set(o, "ignored_sections", a);
    }
    if (!l.values.empty()) set(o, "values", q(l.values));
    return o;
}

/// The block a split layer was cut from, from its header (splitLayer()).
SplitOutput outputOf(const Layer& layer) {
    const Metadata& header = layer.metadata();
    const auto block = parseHeaderSection(header.value("OUTBLOCK").value_or(""));
    if (!block) throw InvalidInput(layer.name + ": where it is in the image it was split from is not known");
    return {layer.source.output,
            block->x0 - 1,
            block->y0 - 1,
            block->x1 - block->x0 + 1,
            block->y1 - block->y0 + 1,
            header.value("OUTFLIPX").value_or("F") == "T",
            header.value("OUTFLIPY").value_or("F") == "T"};
}

/// Places the entries as saved.
class SavedLayout final : public ILayoutProvider {
public:
    explicit SavedLayout(const MosaicDefinition& d) : name_(d.layout.empty() ? "saved" : d.layout) {
        for (const MosaicLayer& l : d.layers) places_.push_back({l.toFrame, l.crop, l.scan, l.ccd});
    }
    std::string name() const override { return name_; }
    std::optional<std::vector<Placement>> place(const std::vector<LayoutInput>& inputs) const override {
        if (inputs.size() != places_.size()) return std::nullopt;
        return places_;
    }

private:
    std::string name_;
    std::vector<Placement> places_;
};

} // namespace

// --- MosaicDefinition -------------------------------------------------------------

bool MosaicDefinition::isDefinition(const std::string& path) {
    return fv::detail::lower(path).ends_with(kExtension);
}

MosaicDefinition MosaicDefinition::read(const std::string& path) {
    const std::string where = shownName(path) + ": ";
    QFile file(decoded(path));
    if (!file.open(QIODevice::ReadOnly)) throw Failure("cannot read " + path + ": " + file.errorString().toStdString());
    if (file.size() > kMaxBytes) throw Failure(where + "too large to be a saved mosaic");
    QJsonParseError error;
    const QJsonDocument json = QJsonDocument::fromJson(file.readAll(), &error);
    if (error.error != QJsonParseError::NoError)
        throw Failure(where + "not valid JSON at byte " + std::to_string(error.offset) + ": " +
                      error.errorString().toStdString());
    if (json.object().value(QLatin1String("format")).toString() != QLatin1String(kFormat))
        throw Failure(where + "not a saved mosaic (no \"format\": \"" + kFormat + "\")");
    if (const int version = json.object().value(QLatin1String("version")).toInt(-1); version != kVersion)
        throw Failure(where + (version > kVersion ? "saved by a newer FVoyager" : "needs \"version\": 1"));
    const Reader in(json.object(), where, {"format", "version", "layout", "world", "use_header_world", "layers"});
    MosaicDefinition out;
    out.layout = in.text("layout");
    out.useHeaderWorld = in.flag("use_header_world", true);
    if (in.has("world")) {
        const Reader w(in.object("world"), where + "world: ",
                       {"scale_x", "offset_x", "scale_y", "offset_y", "unit", "name_x", "name_y"});
        LinearWorld world;
        world.scaleX = w.number("scale_x", 1.0);
        world.offsetX = w.number("offset_x", 0.0);
        world.scaleY = w.number("scale_y", 1.0);
        world.offsetY = w.number("offset_y", 0.0);
        world.unit = w.text("unit");
        world.nameX = w.text("name_x", "x");
        world.nameY = w.text("name_y", "y");
        if (!world.valid()) w.fail("scales must not be 0");
        out.world = std::move(world);
    }
    const QJsonArray layers = in.value("layers").toArray();
    if (layers.isEmpty()) in.fail("needs \"layers\", a list with at least one");
    const fs::path folder = fs::absolute(fs::path(path)).parent_path();
    for (qsizetype i = 0; i < layers.size(); ++i)
        out.layers.push_back(layerFrom(layers[i], where + "layer " + std::to_string(i + 1) + ": ", folder));
    return out;
}

void MosaicDefinition::write(const std::string& path) const {
    const fs::path folder = fs::absolute(fs::path(path)).lexically_normal().parent_path();
    QJsonArray all;
    for (const MosaicLayer& l : layers) all.append(toJson(l, folder));
    QJsonObject o{{QStringLiteral("format"), QLatin1String(kFormat)},
                  {QStringLiteral("version"), kVersion},
                  {QStringLiteral("layers"), all}};
    if (!layout.empty()) o[QStringLiteral("layout")] = q(layout);
    if (!useHeaderWorld) o[QStringLiteral("use_header_world")] = false;
    if (world)
        o[QStringLiteral("world")] = QJsonObject{
            {QStringLiteral("scale_x"), world->scaleX}, {QStringLiteral("offset_x"), world->offsetX},
            {QStringLiteral("scale_y"), world->scaleY}, {QStringLiteral("offset_y"), world->offsetY},
            {QStringLiteral("unit"), q(world->unit)},   {QStringLiteral("name_x"), q(world->nameX)},
            {QStringLiteral("name_y"), q(world->nameY)}};
    QSaveFile file(decoded(path));
    const QByteArray text = QJsonDocument(o).toJson();
    if (!file.open(QIODevice::WriteOnly) || file.write(text) != text.size() || !file.commit())
        throw Failure("cannot write " + path + ": " + file.errorString().toStdString());
}

MosaicDefinition MosaicDefinition::of(const Frame& frame, const WorldSettings& world) {
    if (frame.empty()) throw InvalidInput("no image to save as a mosaic");
    MosaicDefinition out;
    out.layout = frame.layoutName();
    out.world = world.manual ? world.manual : world.profile;
    out.useHeaderWorld = world.useHeader;
    for (const Layer& layer : frame.layers()) {
        if (layer.source.path.empty() || layer.source.hdu < 0)
            throw InvalidInput((layer.name.empty() ? "a layer" : layer.name) + " does not come from a file");
        MosaicLayer l;
        if (isDefinition(layer.source.path)) {   // that one's file, not itself
            const FileCache::Lease file = FileCache::shared().open(layer.source.path);
            l = dynamic_cast<const MosaicFile&>(*file).definition().layers.at(static_cast<std::size_t>(layer.source.hdu));
        } else {
            l.path = isAddress(layer.source.path)
                         ? layer.source.path
                         : fs::absolute(fs::path(layer.source.path)).lexically_normal().string();
            l.hdu = layer.source.hdu;
            // By name too if that is enough to find it, whatever its number becomes.
            const FileCache::Lease file = FileCache::shared().open(layer.source.path);
            const auto& all = file->hdus();
            const std::string& name = all.at(static_cast<std::size_t>(l.hdu)).extName;
            if (!name.empty() && std::count_if(all.begin(), all.end(), [&](const auto& e) { return e.extName == name; }) == 1)
                l.entry = name;
            if (!layer.source.output.empty()) l.output = outputOf(layer);
        }
        l.name = layer.name;
        l.label = layer.label;
        l.toFrame = layer.toFrame;
        l.crop = layer.crop;
        l.visible = layer.visible;
        l.scan = layer.scan;
        l.ccd = layer.ccd;
        l.ignoredSections = layer.ignoredSections;
        l.values = layer.values ? layer.values->appliedExpression() : std::string();
        out.layers.push_back(std::move(l));
    }
    return out;
}

// --- MosaicFile -------------------------------------------------------------------

std::unique_ptr<MosaicFile> MosaicFile::open(const std::string& path) {
    std::unique_ptr<MosaicFile> out(new MosaicFile);
    out->path_ = path;
    out->definition_ = MosaicDefinition::read(path);
    std::vector<MosaicLayer>& layers = out->definition_.layers;
    std::vector<std::string> paths;   // each once, in order
    for (const MosaicLayer& l : layers)
        if (std::find(paths.begin(), paths.end(), l.path) == paths.end()) paths.push_back(l.path);
    std::string missing;
    for (const std::string& p : paths) {
        if (!isAddress(p) && !FormatRegistry::shared().canOpen(p)) missing += (missing.empty() ? "" : ", ") + p;
    }
    if (!missing.empty()) throw Failure(shownName(path) + ": files of this mosaic are missing: " + missing);

    const std::vector<std::string> tags = distinctNameParts(paths);
    for (std::size_t i = 0; i < layers.size(); ++i) {
        MosaicLayer& l = layers[i];
        const std::string where = shownName(path) + ": layer " + std::to_string(i + 1) + ": ";
        const FileCache::Lease file = FileCache::shared().open(l.path);
        const int found = !l.entry.empty() ? file->findHdu(l.entry) : l.hdu >= 0 ? l.hdu : file->defaultImageHdu();
        if (found < 0 || found >= static_cast<int>(file->hdus().size()))
            throw Failure(where + shownName(l.path) + " has no " +
                          (!l.entry.empty() ? "entry \"" + l.entry + "\""
                           : l.hdu >= 0     ? "HDU " + std::to_string(l.hdu)
                                            : std::string("image")));
        l.hdu = found;
        DataSourceEntry entry = file->hdus()[static_cast<std::size_t>(found)];
        if (!entry.hasImageData() || entry.axes.size() < 2)
            throw Failure(where + entry.describe() + " of " + shownName(l.path) + " is not an image");
        if (l.output) {
            const SplitOutput& o = *l.output;
            if (o.x0 + o.width > entry.axes[0] || o.y0 + o.height > entry.axes[1])
                throw Failure(where + "output " + o.section() + " is not inside the image, " +
                              std::to_string(entry.axes[0]) + " x " + std::to_string(entry.axes[1]) + " pixels");
            entry.axes[0] = o.width;
            entry.axes[1] = o.height;
        }
        if (l.name.empty()) {
            l.name = entry.extName.empty() ? "HDU " + std::to_string(found) : entry.extName;
            if (l.output && !l.output->name.empty()) l.name += " " + l.output->name;
            const auto at = static_cast<std::size_t>(std::find(paths.begin(), paths.end(), l.path) - paths.begin());
            if (paths.size() > 1) l.name = (tags[at].empty() ? std::to_string(at + 1) : tags[at]) + " " + l.name;
        }
        entry.index = static_cast<int>(i);
        entry.extName = l.name;
        entry.parent = -1;
        out->entries_.push_back(std::move(entry));
        out->inParts_.push_back(!l.output && file->canReadRegion(found));
    }
    return out;
}

const MosaicLayer& MosaicFile::layerAt(int hdu) const {
    if (hdu < 0 || hdu >= static_cast<int>(definition_.layers.size()))
        throw Failure(shownName(path_) + " has no layer " + std::to_string(hdu));
    return definition_.layers[static_cast<std::size_t>(hdu)];
}

Metadata MosaicFile::headerOf(int hdu, const Metadata& stored) const {
    const MosaicLayer& l = layerAt(hdu);
    const std::string source = SourceRef{l.path, l.hdu}.displayName();
    Metadata out = l.output ? outputMetadata(stored, *l.output, source) : stored;
    out.append({"FVSOURCE", source, "where the saved mosaic has it from"});
    return out;
}

Metadata MosaicFile::readHeader(int hdu) {
    const MosaicLayer& l = layerAt(hdu);
    return headerOf(hdu, FileCache::shared().open(l.path)->readHeader(l.hdu));
}

std::shared_ptr<ImageDocument> MosaicFile::readImage(int hdu) {
    const MosaicLayer& l = layerAt(hdu);
    const auto sameImage = [&](const MosaicLayer& o) { return o.output && o.path == l.path && o.hdu == l.hdu; };
    std::shared_ptr<ImageDocument> image;
    if (l.output && whole_ && sameImage(layerAt(wholeOf_))) image = whole_;
    else image = FileCache::shared().open(l.path)->readImage(l.hdu);
    // Kept for the next output of the same image, read right after this one.
    const std::size_t next = static_cast<std::size_t>(hdu) + 1;
    const bool more = l.output && next < definition_.layers.size() && sameImage(definition_.layers[next]);
    whole_ = more ? image : nullptr;
    wholeOf_ = more ? hdu : -1;

    dip::Image pixels = l.output ? cutOutput(*image, *l.output) : image->image();
    auto out = std::make_shared<ImageDocument>(std::move(pixels), headerOf(hdu, image->metadata()),
                                               Provenance{path_, hdu, l.name});
    if (!l.output) out->setBlankValue(image->blankValue());   // cutOutput() made them NaN
    return out;
}

bool MosaicFile::canReadRegion(int hdu) const {
    return hdu >= 0 && hdu < static_cast<int>(inParts_.size()) && inParts_[static_cast<std::size_t>(hdu)];
}

void MosaicFile::readRegion(int hdu, std::size_t plane, std::size_t x0, std::size_t y0, std::size_t w, std::size_t h,
                            std::size_t step, float* out) {
    if (!canReadRegion(hdu)) return DataSource::readRegion(hdu, plane, x0, y0, w, h, step, out);
    const MosaicLayer& l = layerAt(hdu);
    FileCache::shared().open(l.path)->readRegion(l.hdu, plane, x0, y0, w, h, step, out);
}

std::size_t MosaicFile::partsAbove(int hdu) const {
    const MosaicLayer& l = layerAt(hdu);
    return FileCache::shared().open(l.path)->partsAbove(l.hdu);
}

std::vector<std::string> MosaicFile::otherFiles() const {
    std::set<std::string> paths;
    for (const MosaicLayer& l : definition_.layers) paths.insert(l.path);
    return {paths.begin(), paths.end()};
}

std::shared_ptr<ILayoutProvider> MosaicFile::layout() const { return std::make_shared<SavedLayout>(definition_); }

} // namespace fv::io
