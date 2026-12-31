// What is at a tiled:// address, as a file with entries (io::DataSource).

#include "Tiled.h"
#include "TiledJson.h"

#include "fv/core/ImageDocument.h"
#include "fv/core/remote/ArrayCodec.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <deque>
#include <limits>
#include <list>
#include <optional>
#include <utility>

namespace fv::app::tiled {

namespace {

constexpr std::size_t kInPartsAbove = std::size_t{64} << 20;   ///< bytes: a few seconds on a slow line
constexpr std::size_t kPiece = std::size_t{16} << 20;          ///< bytes asked for at a time (Tiled limits a reply's size)
constexpr std::size_t kAtOnce = 4;                             ///< requests running at a time
constexpr std::size_t kBlocksHeld = std::size_t{32} << 20;     ///< bytes of blocks kept for the next tiles
constexpr std::size_t kMostEntries = 1000;
constexpr int kMostFolders = 30;                               ///< folders looked into, each a request
constexpr std::size_t kMostRecords = 5000;

struct Range {
    std::size_t from = 0, count = 0, step = 1;   ///< count: before striding
    std::size_t taken() const { return (count + step - 1) / step; }
};

/// How an array of the server's is shown as an image.
struct ArrayShape {
    std::string dtype;                   ///< numpy's, e.g. "<u2"
    std::size_t item = 0;                ///< bytes
    std::vector<std::uint64_t> shape;    ///< numpy order
    std::vector<std::uint64_t> chunk;    ///< of the first chunk
    bool colours = false;                ///< rows x columns x 3 or 4: each colour is a plane

    std::size_t rowAxis() const { return colours ? 0 : shape.size() - 2; }
    std::size_t columnAxis() const { return colours ? 1 : shape.size() - 1; }

    std::vector<long long> axes() const {   // x first
        if (colours)
            return {static_cast<long long>(shape[1]), static_cast<long long>(shape[0]), static_cast<long long>(shape[2])};
        return {shape.rbegin(), shape.rend()};
    }
    std::size_t bytes() const {
        double n = static_cast<double>(item);
        for (const std::uint64_t s : shape) n *= static_cast<double>(s);
        return n < 1e18 ? static_cast<std::size_t>(n) : std::numeric_limits<std::size_t>::max();
    }
    /// For Tiled's `slice`: a rectangle of one plane.
    QByteArray slice(std::size_t plane, const Range& x, const Range& y) const {
        const auto text = [](const Range& r) {
            QByteArray out = QByteArray::number(static_cast<qulonglong>(r.from)) + ':' +
                             QByteArray::number(static_cast<qulonglong>(r.from + r.count));
            if (r.step > 1) out += ':' + QByteArray::number(static_cast<qulonglong>(r.step));
            return out;
        };
        if (colours) return text(y) + ',' + text(x) + ',' + QByteArray::number(static_cast<qulonglong>(plane));
        QByteArray out = text(y) + ',' + text(x);
        for (std::size_t axis = shape.size() - 2; axis-- > 0;) {   // the last of them runs fastest
            out.prepend(QByteArray::number(static_cast<qulonglong>(plane % shape[axis])) + ',');
            plane /= static_cast<std::size_t>(shape[axis]);
        }
        return out;
    }
};

/// Nothing for what is no array of numbers.
std::optional<ArrayShape> shapeOf(const Json& structure) {
    ArrayShape out;
    const Json& type = structure["data_type"];
    const std::string kind = type["kind"].string();
    const auto item = type["itemsize"].integer();
    if (kind.size() != 1 || !item || *item <= 0) return std::nullopt;
    const std::string order = type["endianness"].string();
    out.dtype = (order == "big" ? ">" : order == "little" ? "<" : "|") + kind + std::to_string(*item);
    try {
        remote::dataTypeFromTypestr(out.dtype);
    } catch (const remote::ArrayError&) {
        return std::nullopt;
    }
    out.item = static_cast<std::size_t>(*item);
    for (const Json& n : structure["shape"].items) {
        const auto size = n.integer();
        if (!size || *size < 0) return std::nullopt;
        out.shape.push_back(static_cast<std::uint64_t>(*size));
    }
    if (out.shape.empty()) return std::nullopt;
    for (const Json& axis : structure["chunks"].items)
        out.chunk.push_back(static_cast<std::uint64_t>(
            std::max(0LL, axis.items.empty() ? 0LL : axis.items.front().integer().value_or(0))));
    out.chunk.resize(out.shape.size(), 0);
    // A colour picture (a TIFF or PNG file, say) rather than a stack of
    // images three pixels wide.
    out.colours = out.shape.size() == 3 && (out.shape[2] == 3 || out.shape[2] == 4) && out.shape[0] > 16 && out.shape[1] > 16;
    return out;
}

std::string typeName(const ArrayShape& a) {
    switch (a.dtype[1]) {
    case 'u': return "uint" + std::to_string(a.item * 8);
    case 'i': return "int" + std::to_string(a.item * 8);
    case 'c': return "complex" + std::to_string(a.item * 8);
    case 'b': return "bool";
    default: return "float" + std::to_string(a.item * 8);
    }
}

// --- metadata ---------------------------------------------------------------------

/// The FITS header in an entry's metadata, wherever the server puts it: the
/// metadata itself or one of its members. Null if there is none.
const Json* fitsHeader(const Json& metadata) {
    const auto isHeader = [](const Json& j) {
        return j.isObject() && std::any_of(j.members.begin(), j.members.end(), [](const auto& m) {
                   for (const char* key : {"SIMPLE", "XTENSION", "BITPIX", "NAXIS", "EXTNAME", "DATASEC", "DETSEC", "CTYPE1", "CRPIX1"})
                       if (m.name == key) return true;
                   return false;
               });
    };
    if (isHeader(metadata)) return &metadata;
    for (const auto& [name, value] : metadata.members)
        if (isHeader(value)) return &value;
    return nullptr;
}

void addCards(const Json& header, Metadata& out) {
    for (const auto& [key, value] : header.members) {
        if (key == "COMMENT" || key == "HISTORY" || key.empty()) {   // text, a line to a card
            const auto lines = [&](const std::string& text) {
                std::size_t from = 0;
                for (std::size_t end = 0; end != std::string::npos && from <= text.size(); from = end + 1) {
                    end = text.find('\n', from);
                    out.append({key, "", text.substr(from, end == std::string::npos ? end : end - from)});
                }
            };
            if (value.isArray())
                for (const Json& line : value.items) lines(line.string());
            else lines(value.string());
        } else if (value.type == Json::Type::Bool) {
            out.append({key, value.flag ? "T" : "F", ""});
        } else if (!value.isObject() && !value.isArray()) {
            out.append({key, value.text, "", value.type == Json::Type::String});
        }
    }
}

/// Any other metadata, a member of a member as "sample.name". What is in
/// `except` is left out.
void addValues(const std::string& key, const Json& value, const Json* except, Metadata& out) {
    if (&value == except || out.size() >= kMostRecords) return;
    const auto scalar = [](const Json& j) {
        return j.type == Json::Type::Bool ? std::string(j.flag ? "true" : "false") : j.text;
    };
    if (value.isObject()) {
        for (const auto& [name, member] : value.members) addValues(key.empty() ? name : key + "." + name, member, except, out);
    } else if (value.isArray()) {
        const bool plain = std::none_of(value.items.begin(), value.items.end(),
                                        [](const Json& j) { return j.isObject() || j.isArray(); });
        if (plain && value.items.size() <= 32) {
            std::string text;
            for (const Json& j : value.items) text += (text.empty() ? "" : ", ") + scalar(j);
            out.append({key, "[" + text + "]", "", true});
        } else if (value.items.size() <= 32) {
            for (std::size_t i = 0; i < value.items.size(); ++i)
                addValues(key + "[" + std::to_string(i) + "]", value.items[i], except, out);
        } else {
            out.append({key, "", std::to_string(value.items.size()) + " values, not shown"});
        }
    } else {
        out.append({key, scalar(value), "", value.type == Json::Type::String});
    }
}

// --- the source -------------------------------------------------------------------

class Source final : public io::DataSource {
public:
    Source(std::shared_ptr<Client> client, const std::string& path)
        : client_(std::move(client)), path_(path), address_(Address::parse(QString::fromStdString(path))),
          prefix_(client_->prefixOf(address_)) {
        const QStringList steps = address_.path.mid(prefix_);
        const Json reply = Json::parse(wait(client_->get(address_, prefix_, {QStringLiteral("metadata"), steps, {}})));
        const Json& node = reply["data"];
        if (!node.isObject()) throw Failure(path_ + ": the Tiled server's answer was not understood");
        if (node["attributes"]["structure_family"].string() != "container") {
            add(node, steps, address_.path.isEmpty() ? std::string() : address_.path.back().toStdString(), -1);
            return;
        }
        folder(steps, "", -1);
        // What is said of the folder itself, unless its first entry stands
        // for it, as a FITS file's primary HDU does.
        const Json& metadata = node["attributes"]["metadata"];
        if (!metadata.members.empty() && (nodes_.empty() || !nodes_.front().fits)) {
            Metadata about;
            addValues("", metadata, nullptr, about);
            io::DataSourceEntry entry;
            entry.kind = io::EntryKind::Other;
            entry.kindName = "container";
            entry.extName = "/";
            entries_.insert(entries_.begin(), std::move(entry));
            nodes_.insert(nodes_.begin(), Node{steps, std::move(about), std::nullopt, false});
            for (std::size_t i = 1; i < entries_.size(); ++i) {
                ++entries_[i].index;
                if (entries_[i].parent >= 0) ++entries_[i].parent;
            }
        }
    }

    const std::string& path() const override { return path_; }
    std::string formatName() const override { return "Tiled"; }
    const std::vector<io::DataSourceEntry>& hdus() const override { return entries_; }
    Metadata readHeader(int hdu) override { return node(hdu).metadata; }

    std::shared_ptr<ImageDocument> readImage(int hdu) override {
        const Node& n = imageNode(hdu);
        const ArrayShape& a = *n.array;
        const std::size_t bytes = a.bytes();
        if (bytes >= static_cast<std::size_t>(std::numeric_limits<std::ptrdiff_t>::max()))
            throw Failure(path_ + ": array too large to read");
        const std::shared_ptr<std::byte[]> buffer(new std::byte[bytes]);
        readWhole(n, buffer.get());
        remote::ArraySpec spec;
        spec.dtype = a.dtype;
        spec.shape = a.shape;
        if (a.colours) {
            const auto item = static_cast<std::int64_t>(a.item), colours = static_cast<std::int64_t>(a.shape[2]);
            spec.shape = {a.shape[2], a.shape[0], a.shape[1]};
            spec.strides = {item, static_cast<std::int64_t>(a.shape[1]) * colours * item, colours * item};
        }
        auto document = std::make_shared<ImageDocument>(
            remote::decodeArray(spec, std::shared_ptr<void>(buffer, buffer.get()), buffer.get(), bytes), n.metadata,
            Provenance{path_, hdu, entries_[static_cast<std::size_t>(hdu)].extName});
        document->setBlankValue(blankOf(n));
        return document;
    }

    bool canReadRegion(int hdu) const override {
        if (hdu < 0 || hdu >= static_cast<int>(nodes_.size())) return false;
        const Node& n = nodes_[static_cast<std::size_t>(hdu)];
        return n.array && n.array->shape.size() >= 2 && n.array->dtype[1] != 'c';
    }

    std::size_t partsAbove(int /*hdu*/) const override { return kInPartsAbove; }

    /// A FITS file's images, not those of a folder of files or of one that
    /// says nothing of where they belong.
    bool opensTogether() const override {
        std::optional<int> parent;
        for (std::size_t i = 0; i < nodes_.size(); ++i) {
            if (!nodes_[i].array) continue;
            if (!nodes_[i].fits || (parent && *parent != entries_[i].parent)) return false;
            parent = entries_[i].parent;
        }
        return true;
    }

    void readRegion(int hdu, std::size_t plane, std::size_t x0, std::size_t y0, std::size_t w, std::size_t h,
                    std::size_t step, float* out) override {
        const Node& n = imageNode(hdu);
        const ArrayShape& a = *n.array;
        step = std::max<std::size_t>(step, 1);
        const std::size_t width = static_cast<std::size_t>(a.shape[a.columnAxis()]);
        const std::size_t height = static_cast<std::size_t>(a.shape[a.rowAxis()]);
        if (w == 0 || h == 0 || x0 + w > width || y0 + h > height) throw InvalidInput(path_ + ": outside the image");
        const std::size_t bw = blockSize(a.chunk[a.columnAxis()]), bh = blockSize(a.chunk[a.rowAxis()]);
        if (step == 1 && w <= bw && h <= bh) {
            // Tiles come one after another, each a small part of a block: the
            // block is fetched once.
            for (std::size_t by = y0 / bh; by * bh < y0 + h; ++by)
                for (std::size_t bx = x0 / bw; bx * bw < x0 + w; ++bx) {
                    const Range x{bx * bw, std::min(bw, width - bx * bw), 1}, y{by * bh, std::min(bh, height - by * bh), 1};
                    const std::vector<float>& block = heldBlock(n, hdu, plane, x, y);
                    const std::size_t fromX = std::max(x.from, x0), toX = std::min(x.from + x.count, x0 + w);
                    for (std::size_t r = std::max(y.from, y0); r < std::min(y.from + y.count, y0 + h); ++r)
                        std::copy_n(block.data() + (r - y.from) * x.count + (fromX - x.from), toX - fromX,
                                    out + (r - y0) * w + (fromX - x0));
                }
            return;
        }
        // Otherwise as it is asked for, some rows at a time.
        const Range x{x0, w, step};
        const std::size_t rows = std::max<std::size_t>(1, kPiece / (x.taken() * a.item));
        std::vector<Piece> pieces;
        for (std::size_t from = 0; from < h; from += rows * step) {
            const Range y{y0 + from, std::min(rows * step, h - from), step};
            pieces.push_back({a.slice(plane, x, y), x.taken() * y.taken()});
        }
        const std::optional<double> blank = blankOf(n);
        fetch(n, pieces, [&](const Piece& piece, const QByteArray& bytes) {
            toFloat(a, bytes, piece.values, blank, out);
            out += piece.values;
        });
    }

private:
    struct Node {
        QStringList steps;                 ///< on the server
        Metadata metadata;
        std::optional<ArrayShape> array;   ///< an array of numbers
        bool fits = false;                 ///< its metadata has a FITS header
    };
    struct Piece {
        QByteArray slice;
        std::size_t values = 0;
    };
    struct Block {
        int hdu = -1;
        std::size_t plane = 0, x = 0, y = 0;
        std::vector<float> values;
    };

    const Node& node(int hdu) const {
        if (hdu < 0 || hdu >= static_cast<int>(nodes_.size())) throw Failure(path_ + " has no entry " + std::to_string(hdu));
        return nodes_[static_cast<std::size_t>(hdu)];
    }
    const Node& imageNode(int hdu) const {
        const Node& n = node(hdu);
        if (!n.array || !entries_[static_cast<std::size_t>(hdu)].hasImageData())
            throw Failure(path_ + ": entry " + std::to_string(hdu) + " holds no image");
        return n;
    }

    /// Adds a node of the server's as an entry; its index.
    int add(const Json& node, const QStringList& steps, const std::string& name, int parent) {
        const Json& attributes = node["attributes"];
        const std::string family = attributes["structure_family"].string();
        const Json& metadata = attributes["metadata"];
        io::DataSourceEntry entry;
        entry.index = static_cast<int>(entries_.size());
        entry.extName = name;
        entry.parent = parent;
        entry.kind = io::EntryKind::Other;
        entry.kindName = family.empty() ? "unknown" : family;
        Node n{steps, {}, std::nullopt, false};
        if (family == "array") {
            n.array = shapeOf(attributes["structure"]);
            if (n.array) {
                entry.kind = io::EntryKind::Image;
                entry.axes = n.array->axes();
                entry.pixelType = typeName(*n.array);
            } else {
                entry.kindName = "array, not of numbers";
            }
        }
        const Json* header = fitsHeader(metadata);
        n.fits = header != nullptr;
        if (header) {
            addCards(*header, n.metadata);
        } else if (n.array) {
            n.metadata.append({"DTYPE", n.array->dtype, typeName(*n.array), true});
            std::string shape;
            for (const std::uint64_t s : n.array->shape) shape += (shape.empty() ? "" : ", ") + std::to_string(s);
            n.metadata.append({"SHAPE", "(" + shape + ")", "numpy order: ..., rows, columns", true});
        }
        if (header != &metadata) addValues("", metadata, header, n.metadata);
        entries_.push_back(std::move(entry));
        nodes_.push_back(std::move(n));
        return static_cast<int>(entries_.size()) - 1;
    }

    /// Adds what a folder holds, and what the folders in it do.
    void folder(const QStringList& steps, const std::string& prefix, int parent) {
        if (++folders_ > kMostFolders) return;
        for (std::size_t offset = 0; entries_.size() < kMostEntries;) {
            const QByteArray query = "page%5Boffset%5D=" + QByteArray::number(static_cast<qulonglong>(offset)) + "&page%5Blimit%5D=100";
            const Json reply = Json::parse(wait(client_->get(address_, prefix_, {QStringLiteral("search"), steps, query})));
            const std::vector<Json>& found = reply["data"].items;
            for (const Json& child : found) {
                const std::string id = child["id"].string();
                if (id.empty() || entries_.size() >= kMostEntries) continue;
                const QStringList at = steps + QStringList{QString::fromStdString(id)};
                const int index = add(child, at, prefix + id, parent);
                // Empty ones (an HDU without data) are not worth a request.
                if (child["attributes"]["structure_family"].string() == "container" &&
                    child["attributes"]["structure"]["count"].integer().value_or(1) != 0)
                    folder(at, prefix + id + "/", index);
            }
            offset += found.size();
            if (found.empty() || reply["links"]["next"].string().empty()) return;
        }
    }

    /// Asks for the pieces, a few at a time, and hands them on in order.
    template <class Use>
    void fetch(const Node& n, const std::vector<Piece>& pieces, Use&& use) const {
        std::deque<std::future<QByteArray>> running;
        std::size_t asked = 0;
        for (const Piece& piece : pieces) {
            for (; asked < pieces.size() && running.size() < kAtOnce; ++asked) {
                QByteArray query = "format=application/octet-stream";
                if (!pieces[asked].slice.isEmpty()) query += "&slice=" + pieces[asked].slice;
                running.push_back(client_->get(address_, prefix_, {QStringLiteral("array/full"), n.steps, query, "application/octet-stream"}));
            }
            const QByteArray bytes = wait(std::move(running.front()));
            running.pop_front();
            if (static_cast<std::size_t>(bytes.size()) != piece.values * n.array->item)
                throw Failure(path_ + ": the Tiled server sent " + std::to_string(bytes.size()) + " bytes where " +
                              std::to_string(piece.values * n.array->item) + " were asked for");
            use(piece, bytes);
        }
    }

    void readWhole(const Node& n, std::byte* out) const {
        const ArrayShape& a = *n.array;
        // Cut along the first axis that gives small enough pieces; those
        // before it are gone through one by one.
        std::size_t axis = 0, inner = a.item;   // inner: bytes of one step along `axis`
        for (std::size_t i = 1; i < a.shape.size(); ++i) inner *= static_cast<std::size_t>(a.shape[i]);
        while (inner > kPiece && axis + 1 < a.shape.size()) inner /= static_cast<std::size_t>(a.shape[++axis]);
        std::size_t outer = 1;
        for (std::size_t i = 0; i < axis; ++i) outer *= static_cast<std::size_t>(a.shape[i]);
        const auto length = static_cast<std::size_t>(a.shape[axis]);
        const std::size_t most = std::max<std::size_t>(1, kPiece / inner);
        std::vector<Piece> pieces;
        for (std::size_t o = 0; o < outer; ++o) {
            QByteArray before;
            for (std::size_t i = axis, rest = o; i-- > 0; rest /= static_cast<std::size_t>(a.shape[i]))
                before.prepend(QByteArray::number(static_cast<qulonglong>(rest % a.shape[i])) + ',');
            for (std::size_t from = 0; from < length; from += most) {
                const std::size_t to = std::min(from + most, length);
                pieces.push_back({before + QByteArray::number(static_cast<qulonglong>(from)) + ':' +
                                      QByteArray::number(static_cast<qulonglong>(to)),
                                  (to - from) * inner / a.item});
            }
        }
        if (pieces.size() == 1) pieces.front().slice.clear();
        fetch(n, pieces, [&out](const Piece&, const QByteArray& bytes) {
            std::memcpy(out, bytes.constData(), static_cast<std::size_t>(bytes.size()));
            out += bytes.size();
        });
    }

    /// A header's BLANK, as the pixels have it: the server has scaled them.
    static std::optional<double> blankOf(const Node& n) {
        const auto blank = n.fits && n.array->dtype[1] != 'f' ? n.metadata.number("BLANK") : std::nullopt;
        if (!blank) return std::nullopt;
        return *blank * n.metadata.number("BSCALE").value_or(1.0) + n.metadata.number("BZERO").value_or(0.0);
    }

    static void toFloat(const ArrayShape& a, const QByteArray& bytes, std::size_t values, std::optional<double> blank, float* out) {
        dip::Image image = remote::decodeArray({a.dtype, {values}, {}, remote::Origin::Lower}, bytes.constData(),
                                               static_cast<std::size_t>(bytes.size()));
        image.Convert(dip::DT_SFLOAT);
        image.ForceNormalStrides();
        const auto* v = static_cast<const float*>(image.Origin());
        const float none = blank ? static_cast<float>(*blank) : 0.0F;
        std::transform(v, v + values, out, [&](float value) {
            return !std::isfinite(value) || (blank && value == none) ? std::numeric_limits<float>::quiet_NaN() : value;
        });
    }

    /// A block's side: the server's chunks if they are of a useful size, as it reads them whole.
    static std::size_t blockSize(std::uint64_t chunk) {
        if (chunk == 0 || chunk > 2048) return 1024;
        return static_cast<std::size_t>(chunk < 512 ? chunk * ((511 + chunk) / chunk) : chunk);
    }

    const std::vector<float>& heldBlock(const Node& n, int hdu, std::size_t plane, const Range& x, const Range& y) {
        const auto it = std::find_if(blocks_.begin(), blocks_.end(), [&](const Block& b) {
            return b.hdu == hdu && b.plane == plane && b.x == x.from && b.y == y.from;
        });
        if (it != blocks_.end()) {
            blocks_.splice(blocks_.begin(), blocks_, it);
            return blocks_.front().values;
        }
        Block block{hdu, plane, x.from, y.from, std::vector<float>(x.count * y.count)};
        fetch(n, {{n.array->slice(plane, x, y), block.values.size()}}, [&](const Piece& piece, const QByteArray& bytes) {
            toFloat(*n.array, bytes, piece.values, blankOf(n), block.values.data());
        });
        blocks_.push_front(std::move(block));
        std::size_t held = 0;
        for (auto b = blocks_.begin(); b != blocks_.end();) {
            held += b->values.size() * sizeof(float);
            b = held > kBlocksHeld && b != blocks_.begin() ? blocks_.erase(b) : std::next(b);
        }
        return blocks_.front().values;
    }

    std::shared_ptr<Client> client_;
    std::string path_;
    Address address_;
    qsizetype prefix_ = 0;
    std::vector<io::DataSourceEntry> entries_;
    std::vector<Node> nodes_;   // one for each entry
    int folders_ = 0;
    std::list<Block> blocks_;   // most recent first
};

class Format final : public io::DataFormat {
public:
    explicit Format(std::shared_ptr<Client> client) : client_(std::move(client)) {}
    std::string name() const override { return "Tiled"; }
    std::vector<io::FileType> fileTypes() const override { return {}; }   // no files
    io::Match match(const io::Probe& probe) const override {
        return Address::is(QString::fromStdString(probe.path)) ? io::Match::ByContent : io::Match::No;
    }
    std::unique_ptr<io::DataSource> open(const std::string& path) const override {
        return std::make_unique<Source>(client_, path);
    }

private:
    std::shared_ptr<Client> client_;
};

} // namespace

// --- browsing ---------------------------------------------------------------------

namespace {

Entry entryOf(const Json& node) {
    const Json& attributes = node["attributes"];
    const Json& structure = attributes["structure"];
    const std::string family = attributes["structure_family"].string();
    Entry out;
    out.id = QString::fromStdString(node["id"].string());
    out.kind = QString::fromStdString(family);
    if (family == "container") {
        out.folder = true;
        if (const auto count = structure["count"].integer()) {
            out.size = QString::number(*count);
            out.empty = *count == 0;
        }
    } else if (family == "array") {
        if (const auto shape = shapeOf(structure)) {
            out.kind = QString::fromStdString(typeName(*shape));
            for (const long long n : shape->axes())
                out.size += (out.size.isEmpty() ? QString() : QStringLiteral(" x ")) + QString::number(n);
            out.image = shape->shape.size() >= 2;
        }
    }
    return out;
}

/// The first or next page of a folder, as the server sends it.
Json page(Client& client, const Address& folder, std::size_t from, const QByteArray& fields) {
    const qsizetype prefix = client.prefixOf(folder);
    const QByteArray query = "page%5Boffset%5D=" + QByteArray::number(static_cast<qulonglong>(from)) + "&page%5Blimit%5D=100" + fields;
    return Json::parse(wait(client.get(folder, prefix, {QStringLiteral("search"), folder.path.mid(prefix), query})));
}

} // namespace

Listing listFolder(Client& client, const Address& folder, std::size_t from) {
    // Without the metadata, which may be a long header for each.
    const Json reply = page(client, folder, from, "&fields=structure_family&fields=structure");
    Listing out;
    for (const Json& node : reply["data"].items)
        if (Entry e = entryOf(node); !e.id.isEmpty()) out.entries.push_back(std::move(e));
    out.next = from + reply["data"].items.size();
    out.more = !reply["data"].items.empty() && !reply["links"]["next"].string().empty();
    out.total = reply["meta"]["count"].integer().value_or(-1);
    return out;
}

Entry entryAt(Client& client, const Address& address) {
    const qsizetype prefix = client.prefixOf(address);
    const Json reply = Json::parse(wait(client.get(address, prefix, {QStringLiteral("metadata"), address.path.mid(prefix), {}})));
    if (!reply["data"].isObject()) throw Failure(address.text().toStdString() + ": the Tiled server's answer was not understood");
    return entryOf(reply["data"]);
}

bool holdsOneFile(Client& client, const Address& folder) {
    bool any = false;
    const Json reply = page(client, folder, 0, {});
    for (const Json& node : reply["data"].items) {
        if (!entryOf(node).image) continue;
        if (!fitsHeader(node["attributes"]["metadata"])) return false;
        any = true;
    }
    return any;
}

std::shared_ptr<const io::DataFormat> format(std::shared_ptr<Client> client) {
    return std::make_shared<Format>(std::move(client));
}

} // namespace fv::app::tiled
