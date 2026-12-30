#include "fv/core/ImageSplit.h"

#include "fv/core/Error.h"
#include "fv/core/ImageDocument.h"
#include "fv/core/ImagePlane.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <set>
#include <string_view>
#include <type_traits>

namespace fv {

namespace {

constexpr std::array<std::pair<ReadDirection, const char*>, 5> kDirections{{
    {ReadDirection::Unknown, "unknown"},
    {ReadDirection::Forward, "forward"},
    {ReadDirection::Backward, "backward"},
    {ReadDirection::Alternate, "alternate"},
    {ReadDirection::AlternateBackward, "alternate_backward"},
}};

bool backward(ReadDirection d, long long index) {
    switch (d) {
    case ReadDirection::Unknown:
    case ReadDirection::Forward: return false;
    case ReadDirection::Backward: return true;
    case ReadDirection::Alternate: return index % 2 == 1;
    case ReadDirection::AlternateBackward: return index % 2 == 0;
    }
    return false;
}

std::string named(std::string pattern, long long n, long long column, long long row) {
    for (const auto& [key, value] : {std::pair{"{n}", n}, {"{column}", column}, {"{row}", row}})
        for (std::size_t at; (at = pattern.find(key)) != std::string::npos;)
            pattern.replace(at, std::string_view(key).size(), std::to_string(value));
    return pattern;
}

template <typename In, typename Out, typename Convert>
void cutPlane(const PlaneView& view, const SplitOutput& o, Out* out, Convert convert) {
    const auto* first = static_cast<const In*>(view.data);
    const std::ptrdiff_t step = o.flipX ? -view.strideX : view.strideX;
    for (long long y = 0; y < o.height; ++y) {
        const long long row = o.y0 + (o.flipY ? o.height - 1 - y : y);
        const In* in = first + row * view.strideY + (o.flipX ? o.x0 + o.width - 1 : o.x0) * view.strideX;
        for (long long x = 0; x < o.width; ++x, in += step) *out++ = convert(*in);
    }
}

/// Calls f with a value of the pixel type.
template <typename F>
void withType(dip::DataType type, F f) {
    if (type == dip::DT_UINT8) return f(std::uint8_t{});
    if (type == dip::DT_SINT8) return f(std::int8_t{});
    if (type == dip::DT_UINT16) return f(std::uint16_t{});
    if (type == dip::DT_SINT16) return f(std::int16_t{});
    if (type == dip::DT_UINT32) return f(std::uint32_t{});
    if (type == dip::DT_SINT32) return f(std::int32_t{});
    if (type == dip::DT_UINT64) return f(std::uint64_t{});
    if (type == dip::DT_SINT64) return f(std::int64_t{});
    if (type == dip::DT_SFLOAT) return f(float{});
    if (type == dip::DT_DFLOAT) return f(double{});
    throw Failure(std::string("images of type ") + type.Name() + " cannot be split");
}

/// A keyword of a world coordinate system, which is the whole image's.
bool isWorldKeyword(std::string_view key) {
    static constexpr std::string_view kWhole[] = {"WCSAXES", "WCSNAME", "LONPOLE", "LATPOLE"};
    static constexpr std::string_view kNumbered[] = {"CTYPE", "CRVAL", "CRPIX", "CDELT", "CUNIT", "CROTA", "CD",
                                                     "PC",    "PV",    "PS",    "LTV",   "LTM"};
    const auto alternate = [](std::string_view rest) {   // the letter of an alternate system
        return rest.empty() || (rest.size() == 1 && std::isupper(static_cast<unsigned char>(rest[0])));
    };
    for (std::string_view k : kWhole)
        if (key.starts_with(k) && alternate(key.substr(k.size()))) return true;
    for (std::string_view k : kNumbered) {
        if (!key.starts_with(k)) continue;
        std::string_view rest = key.substr(k.size());
        if (rest.empty() || !std::isdigit(static_cast<unsigned char>(rest[0]))) continue;
        while (!rest.empty() && (std::isdigit(static_cast<unsigned char>(rest[0])) || rest[0] == '_')) rest.remove_prefix(1);
        if (alternate(rest)) return true;
    }
    return false;
}

} // namespace

std::string SplitOutput::section() const {
    return "[" + std::to_string(x0 + 1) + ":" + std::to_string(x0 + width) + "," + std::to_string(y0 + 1) + ":" +
           std::to_string(y0 + height) + "]";
}

const char* readDirectionName(ReadDirection d) {
    for (const auto& [value, name] : kDirections)
        if (value == d) return name;
    return "";
}

std::optional<ReadDirection> readDirectionFromName(const std::string& name) {
    for (const auto& [value, known] : kDirections)
        if (name == known) return value;
    return std::nullopt;
}

std::vector<SplitOutput> splitGrid(const SplitGrid& grid, std::size_t width, std::size_t height) {
    const auto w = static_cast<long long>(width), h = static_cast<long long>(height);
    if (grid.columns < 1 || grid.rows < 1) throw InvalidInput("a grid needs at least one column and one row");
    if (w < grid.columns || w % grid.columns != 0)
        throw InvalidInput(std::to_string(w) + " pixels across do not divide into " + std::to_string(grid.columns) +
                           " equal outputs");
    if (h < grid.rows || h % grid.rows != 0)
        throw InvalidInput(std::to_string(h) + " rows do not divide into " + std::to_string(grid.rows) + " equal outputs");
    std::vector<SplitOutput> out;
    for (long long row = 0; row < grid.rows; ++row)
        for (long long column = 0; column < grid.columns; ++column) {
            SplitOutput o;
            o.width = w / grid.columns;
            o.height = h / grid.rows;
            o.x0 = column * o.width;
            o.y0 = row * o.height;
            o.flipX = backward(grid.x, column);
            o.flipY = backward(grid.y, row);
            const auto n = static_cast<long long>(out.size()) + 1;
            o.name = named(grid.names, n, column + 1, row + 1);
            // Layers are told apart by name.
            const auto same = [&](const SplitOutput& other) { return other.name == o.name; };
            if (o.name.empty() || std::any_of(out.begin(), out.end(), same)) o.name += "#" + std::to_string(n);
            out.push_back(std::move(o));
        }
    return out;
}

dip::Image cutOutput(const ImageDocument& source, const SplitOutput& output, std::optional<std::size_t> plane,
                     std::optional<double> divideBy) {
    const std::size_t from = plane.value_or(0), planes = plane ? 1 : source.planeCount();
    PlaneView view = planeView(source, from);
    if (output.width < 1 || output.height < 1 || output.x0 < 0 || output.y0 < 0 ||
        output.x0 + output.width > static_cast<long long>(view.width) ||
        output.y0 + output.height > static_cast<long long>(view.height))
        throw InvalidInput("output " + output.name + " " + output.section() + " is not inside the image");
    dip::UnsignedArray sizes{static_cast<dip::uint>(output.width), static_cast<dip::uint>(output.height)};
    if (planes > 1) sizes.push_back(planes);

    dip::Image image;
    withType(view.type, [&]<typename In>(In) {
        const auto cut = [&]<typename Out>(dip::DataType type, Out, auto convert) {
            image = dip::Image(sizes, 1, type);
            image.ForceNormalStrides();
            auto* out = static_cast<Out*>(image.Origin());
            for (std::size_t p = 0; p < planes; ++p) {
                view = planeView(source, from + p);
                cutPlane<In>(view, output, out, convert);
                out += output.width * output.height;
            }
        };
        constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
        const std::optional<double> blank = std::is_integral_v<In> ? view.blank : std::nullopt;
        const auto value = [blank](In v) { return blank && static_cast<double>(v) == *blank ? kNaN : static_cast<double>(v); };
        if (divideBy)
            cut(dip::DT_SFLOAT, float{}, [value, by = *divideBy](In v) { return static_cast<float>(value(v) / by); });
        else if (blank && sizeof(In) <= 2)
            cut(dip::DT_SFLOAT, float{}, [value](In v) { return static_cast<float>(value(v)); });
        else if (blank)
            cut(dip::DT_DFLOAT, double{}, value);
        else
            cut(view.type, In{}, [](In v) { return v; });
    });
    return image;
}

Affine2D outputPlacement(const SplitOutput& o, bool readoutOrder) {
    const bool flipX = o.flipX && !readoutOrder, flipY = o.flipY && !readoutOrder;
    return {flipX ? -1.0 : 1.0,
            0.0,
            0.0,
            flipY ? -1.0 : 1.0,
            static_cast<double>(flipX ? o.x0 + o.width - 1 : o.x0),
            static_cast<double>(flipY ? o.y0 + o.height - 1 : o.y0)};
}

Metadata outputHeader(const Metadata& header) {
    Metadata out;
    for (const MetadataRecord& r : header.records()) {
        const bool section = r.key.ends_with("SEC") && r.value.find('[') != std::string::npos;
        if (section || r.key == "NAXIS1" || r.key == "NAXIS2" || isWorldKeyword(r.key)) continue;
        out.append(r);
    }
    return out;
}

namespace {

/// A keyword for a pixel axis of a world coordinate system: CRPIX2A is
/// {"CRPIX", 0, 2, "A"}, CD1_2 {"CD", 1, 2, ""}.
struct AxisKey {
    std::string_view name;
    int world = 0, pixel = 0;
    std::string alternate;
};

std::optional<AxisKey> axisKey(std::string_view key) {
    static constexpr std::string_view kNames[] = {"CRPIX", "CDELT", "CROTA", "CD", "PC"};
    for (std::string_view name : kNames) {
        if (!key.starts_with(name)) continue;
        const char* at = key.data() + name.size();
        const char* const end = key.data() + key.size();
        AxisKey out{name, 0, 0, {}};
        const auto first = std::from_chars(at, end, out.pixel);
        if (first.ec != std::errc{}) continue;
        at = first.ptr;
        if (name == "CD" || name == "PC") {
            if (at == end || *at != '_') continue;
            out.world = out.pixel;
            const auto second = std::from_chars(at + 1, end, out.pixel);
            if (second.ec != std::errc{}) continue;
            at = second.ptr;
        }
        out.alternate.assign(at, end);
        return out;
    }
    return std::nullopt;
}

std::string numberText(double v) {
    std::array<char, 32> text{};
    const auto end = std::to_chars(text.data(), text.data() + text.size(), v).ptr;
    std::string out(text.data(), end);
    for (char& c : out)
        if (c == 'e') c = 'E';
    return out;
}

} // namespace

std::vector<MetadataRecord> outputWorld(const Metadata& header, const SplitOutput& o) {
    const bool flipped = o.flipX || o.flipY;
    std::vector<MetadataRecord> out;
    std::set<std::string> alternates, withCd, withPc;   // the letter of each system
    for (const MetadataRecord& r : header.records()) {
        if (r.key.starts_with("CPDIS") || r.key.starts_with("D2IM")) return {};
        if (flipped && (r.key == "A_ORDER" || r.key == "B_ORDER")) return {};
        if (r.key.starts_with("LTV") || r.key.starts_with("LTM") || !isWorldKeyword(r.key)) continue;
        out.push_back(r);
        if (const auto k = axisKey(r.key)) {
            if (flipped && k->name == "CROTA" && header.number(r.key).value_or(0.0) != 0.0) return {};
            if (k->name == "CD") withCd.insert(k->alternate);
            if (k->name == "PC") withPc.insert(k->alternate);
        }
        if (r.key.starts_with("CTYPE") || r.key.starts_with("CRVAL") || r.key.starts_with("CRPIX")) {
            const std::size_t digits = r.key.find_first_not_of("0123456789", 5);
            alternates.insert(digits == std::string::npos ? std::string() : r.key.substr(digits));
        }
    }
    if (alternates.empty()) return {};

    // Sets a keyword, or adds it where its default would no longer do.
    const auto set = [&](const std::string& key, double value) {
        const auto it = std::find_if(out.begin(), out.end(), [&](const MetadataRecord& r) { return r.key == key; });
        if (it != out.end()) it->value = numberText(value);
        else out.push_back({key, numberText(value), ""});
    };
    for (const std::string& a : alternates)
        for (const int axis : {1, 2}) {
            const std::string n = std::to_string(axis);
            const bool flip = axis == 1 ? o.flipX : o.flipY;
            const auto start = static_cast<double>(axis == 1 ? o.x0 : o.y0);
            const auto size = static_cast<double>(axis == 1 ? o.width : o.height);
            // Pixel p of the output (from 1) is start + p of the image, or start + size + 1 - p.
            const double at = header.number("CRPIX" + n + a).value_or(0.0);
            set("CRPIX" + n + a, flip ? start + size + 1.0 - at : at - start);
            if (!flip) continue;
            const bool matrix = withCd.contains(a) || withPc.contains(a);
            if (!matrix) {
                set("CDELT" + n + a, -header.number("CDELT" + n + a).value_or(1.0));
                continue;
            }
            const std::string_view name = withCd.contains(a) ? "CD" : "PC";
            const std::string diagonal = "PC" + n + "_" + n + a;
            if (name == "PC" && !header.find(diagonal)) set(diagonal, 1.0);   // its default
            for (MetadataRecord& r : out)
                if (const auto k = axisKey(r.key); k && k->name == name && k->pixel == axis && k->alternate == a)
                    r.value = numberText(-(header.number(r.key).value_or(r.key == diagonal ? 1.0 : 0.0)));
        }
    return out;
}

Metadata outputMetadata(const Metadata& header, const SplitOutput& o, const std::string& source) {
    Metadata m = outputHeader(header);
    for (MetadataRecord& r : outputWorld(header, o)) m.append(std::move(r));
    m.append({"OUTNAME", o.name, "detector output"});
    m.append({"OUTBLOCK", o.section(), "the output's pixels in the image it was split from"});
    m.append({"OUTFLIPX", o.flipX ? "T" : "F", "read from the right of its block"});
    m.append({"OUTFLIPY", o.flipY ? "T" : "F", "read from the top of its block"});
    m.append({"OUTSRC", source, "the image the output was split from"});
    return m;
}

std::vector<Layer> splitLayer(const Layer& layer, const SplitGrid& grid, const std::string& prefix, bool readoutOrder) {
    if (!layer.document) throw InvalidInput("the image's pixels are not here");
    std::vector<Layer> out;
    for (const SplitOutput& o : splitGrid(grid, layer.width(), layer.height())) {
        Layer piece;
        if (layer.crop) {   // in the output's pixels
            const PixelRect shown = layer.crop->intersected({o.x0, o.x0 + o.width - 1, o.y0, o.y0 + o.height - 1});
            if (shown.empty()) continue;
            const auto along = [](long long a, long long b, long long start, long long size, bool flip) {
                return flip ? std::pair{start + size - 1 - b, start + size - 1 - a} : std::pair{a - start, b - start};
            };
            const auto [x0, x1] = along(shown.x0, shown.x1, o.x0, o.width, o.flipX);
            const auto [y0, y1] = along(shown.y0, shown.y1, o.y0, o.height, o.flipY);
            piece.crop = PixelRect{x0, x1, y0, y1};
        }
        piece.name = prefix.empty() ? o.name : prefix + " " + o.name;
        piece.source = layer.source;
        piece.source.output = o.name;
        piece.toFrame = layer.toFrame * outputPlacement(o, readoutOrder);
        piece.visible = layer.visible;
        piece.ignoredSections = layer.ignoredSections;
        piece.scan = grid.scan();
        Metadata m = outputMetadata(layer.metadata(), o, layer.document->displayName());
        Provenance from = layer.document->provenance();
        from.hduName = piece.name;
        piece.document = std::make_shared<ImageDocument>(cutOutput(*layer.document, o), std::move(m), std::move(from));
        out.push_back(std::move(piece));
    }
    return out;
}

} // namespace fv
