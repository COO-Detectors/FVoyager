#include "fv/core/ImageSplit.h"

#include "fv/core/Error.h"
#include "fv/core/ImageDocument.h"
#include "fv/core/ImagePlane.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <limits>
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

} // namespace fv
