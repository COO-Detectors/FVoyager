#include "fv/core/io/ImageWriter.h"

#include "../Text.h"
#include "FitsCommon.h"
#include "Hdf5Common.h"

#include "fv/core/Error.h"
#include "fv/core/ImageSplit.h"
#include "fv/core/io/FileCache.h"
#include "fv/core/io/FilePixels.h"
#include "fv/core/io/HeaderSections.h"

#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <set>
#include <string_view>
#include <system_error>
#include <utility>

namespace fv::io {

namespace fs = std::filesystem;
using fv::detail::lower;
using namespace detail;

namespace {

// --- headers --------------------------------------------------------------------

/// Keywords that describe how the pixels were stored: the writer makes its own.
bool isStorageKeyword(const std::string& key) {
    static const std::set<std::string, std::less<>> names{
        "SIMPLE", "XTENSION", "BITPIX",   "NAXIS",   "EXTEND",   "PCOUNT",  "GCOUNT", "GROUPS",    "BSCALE", "BZERO",
        "BLANK",  "CHECKSUM", "DATASUM",  "END",     "LONGSTRN", "INHERIT", "BLOCKED", "_FillValue", "DIMENSION_LIST"};
    if (names.contains(key)) return true;
    return key.size() > 5 && key.starts_with("NAXIS") &&
           std::all_of(key.begin() + 5, key.end(), [](char c) { return c >= '0' && c <= '9'; });
}

/// The text and comment of a CONTINUE card, which the reader gives whole as
/// the comment: "'more text&' / comment". nullopt if it is not one.
std::optional<std::pair<std::string, std::string>> continued(const MetadataRecord& r) {
    if (r.key != "CONTINUE") return std::nullopt;
    const std::string card = trim(r.comment.c_str());
    if (!card.starts_with('\'')) return std::nullopt;
    std::string text;
    std::size_t i = 1;
    for (; i < card.size(); ++i) {
        if (card[i] == '\'') {
            if (i + 1 >= card.size() || card[i + 1] != '\'') break;   // '' is one quote
            ++i;
        }
        text += card[i];
    }
    const std::size_t slash = card.find('/', i);
    return std::pair{text, slash == std::string::npos ? std::string() : trim(card.c_str() + slash + 1)};
}

/// The header without storage keywords, the descriptions that the HDF5,
/// NumPy and Archon readers put first, and the notes CFITSIO writes itself.
Metadata contentHeader(const Metadata& header) {
    Metadata out;
    std::set<std::string, std::less<>> described;
    if (!header.empty() && header.records().front().key == "FORMAT")
        described = {"FORMAT", "PATH",   "CLASS",         "TYPE",   "SIZE",   "SHAPE",  "LAYOUT",
                     "CHUNKS", "FILTERS", "DTYPE", "FORTRAN_ORDER", "ORIGIN", "PIXTYPE"};
    const std::vector<MetadataRecord>& records = header.records();
    for (std::size_t i = 0; i < records.size(); ++i) {
        MetadataRecord r = records[i];
        if (described.erase(r.key) > 0 || isStorageKeyword(r.key)) continue;
        if (r.key == "COMMENT" && (r.comment.find("FITS (Flexible Image Transport System) format is") != std::string::npos ||
                                   r.comment.find("and Astrophysics', volume 376, page 359") != std::string::npos))
            continue;
        // A long string goes on in CONTINUE cards while it ends in '&'.
        while (r.text && r.value.ends_with('&') && i + 1 < records.size()) {
            const auto more = continued(records[i + 1]);
            if (!more) break;
            r.value.pop_back();
            r.value += more->first;
            r.comment += more->second;
            ++i;
        }
        if (r.key == "CONTINUE") r.key = "COMMENT";   // of nothing: kept as a remark
        out.append(std::move(r));
    }
    return out;
}

enum class ValueKind { Text, Number, Logical, None };

ValueKind kindOf(const MetadataRecord& r) {
    if (r.text) return ValueKind::Text;
    if (r.value.empty()) return ValueKind::None;
    if (r.value == "T" || r.value == "F") return ValueKind::Logical;
    const char first = r.value.front();
    const bool numeric = (first >= '0' && first <= '9') || first == '-' || first == '+' || first == '.';
    Metadata one;
    one.append({"X", r.value, ""});
    const std::optional<double> number = numeric ? one.number("X") : std::nullopt;
    return number && std::isfinite(*number) ? ValueKind::Number : ValueKind::Text;
}

bool isCommentary(const std::string& key) { return key.empty() || key == "COMMENT" || key == "HISTORY"; }

/// `own` and what it lacks of `file`, the header of the file it is in.
Metadata withFileHeader(Metadata own, const Metadata& file) {
    for (const MetadataRecord& r : file.records())
        if (!isCommentary(r.key) && r.key != "EXTNAME" && r.key != "EXTVER" && !own.find(r.key)) own.append(r);
    return own;
}

/// What the file's own header says about all its images: not where its
/// primary image is on the sky or on the detector.
Metadata sharedHeader(const Metadata& primary) {
    const Metadata content = contentHeader(primary);
    Metadata out;
    const Metadata kept = outputHeader(content);
    for (const MetadataRecord& r : kept.records())
        if (!r.key.starts_with("LTV") && !r.key.starts_with("LTM")) out.append(r);
    return out;
}

/// The primary header of a FITS file, for images in its extensions; empty
/// for other formats, or if the file cannot be read any more.
Metadata primaryHeader(const std::string& path) {
    try {
        const FileCache::Lease file = FileCache::shared().open(path);
        if (file->formatName() == "FITS") return sharedHeader(file->readHeader(0));
    } catch (const std::exception&) {   // the pixels are here; only this header is lost
    }
    return {};
}

/// The DETSEC of a layer cut to its data section: where the pixels are on
/// the detector is then still true, and places the images as a mosaic.
const MetadataRecord* placeOnDetector(const Layer& layer, const PixelRect& rect) {
    const MetadataRecord* data = layer.metadata().find("DATASEC");
    const MetadataRecord* detector = layer.metadata().find("DETSEC");
    if (!data || !detector || layer.ignoresSection("DATASEC") || layer.ignoresSection("DETSEC")) return nullptr;
    const std::optional<HeaderSection> s = parseHeaderSection(data->value);
    if (!s || !(PixelRect{s->x0 - 1, s->x1 - 1, s->y0 - 1, s->y1 - 1} == rect)) return nullptr;
    return detector;
}

std::string baseName(const std::string& path) { return fs::path(path).filename().string(); }

// --- pixels ---------------------------------------------------------------------

/// The pixels of `rect` (all planes), x fastest without gaps, as the
/// libraries take them.
dip::Image packed(const dip::Image& image, const PixelRect& rect) {
    if (image.TensorElements() != 1) throw InvalidInput("an image with several values per pixel cannot be saved");
    dip::Image part = image.QuickCopy();
    const dip::uint dims = image.Dimensionality();
    dip::RangeArray ranges(dims);
    for (dip::uint d = 0; d < dims && d < 2; ++d)
        ranges[d] = dip::Range(static_cast<dip::sint>(d == 0 ? rect.x0 : rect.y0),
                               static_cast<dip::sint>(d == 0 ? rect.x1 : rect.y1));
    if (dims > 0) part = image.At(ranges);
    if (part.HasNormalStrides()) return part;
    dip::Image out(part.Sizes(), 1, part.DataType());
    out.Copy(part);
    return out;
}

ImagePixels pixelsOf(const ImageDocument& document, const PixelRect& rect) {
    return {packed(document.image(), rect), document.blankValue()};
}

// --- FITS -----------------------------------------------------------------------

/// Characters outside ASCII cannot be in a FITS header.
std::string ascii(const std::string& text) {
    std::string out;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const auto c = static_cast<unsigned char>(text[i]);
        if (c >= 32 && c < 127) out += text[i];
        else if (c < 0x80 || c >= 0xC0) out += c < 32 ? ' ' : '?';   // one for each UTF-8 character
    }
    return out;
}

struct FitsType {
    int image;    ///< for fits_create_img
    int memory;   ///< for fits_write_pix
    long double zero = 0.0L;   ///< stored value + zero = value
};

FitsType fitsType(dip::DataType t) {
    if (t == dip::DT_BIN || t == dip::DT_UINT8) return {BYTE_IMG, TBYTE};
    if (t == dip::DT_SINT8) return {SBYTE_IMG, TSBYTE, -128.0L};
    if (t == dip::DT_SINT16) return {SHORT_IMG, TSHORT};
    if (t == dip::DT_UINT16) return {USHORT_IMG, TUSHORT, 32768.0L};
    if (t == dip::DT_SINT32) return {LONG_IMG, TINT};
    if (t == dip::DT_UINT32) return {ULONG_IMG, TUINT, 2147483648.0L};
    if (t == dip::DT_SINT64) return {LONGLONG_IMG, TLONGLONG};
#ifdef ULONGLONG_IMG
    if (t == dip::DT_UINT64) return {ULONGLONG_IMG, TULONGLONG, 9223372036854775808.0L};
#endif
    if (t == dip::DT_SFLOAT) return {FLOAT_IMG, TFLOAT};
    if (t == dip::DT_DFLOAT) return {DOUBLE_IMG, TDOUBLE};
    throw InvalidInput(std::string("FITS cannot hold ") + t.Name() + " pixels; save as HDF5 (.h5) instead");
}

void writeRecord(fitsfile* f, const MetadataRecord& r) {
    int status = 0;
    const std::string comment = ascii(r.comment), key = ascii(r.key);
    if (isCommentary(key)) {
        const std::string text = comment.empty() ? ascii(r.value) : comment;
        if (key == "HISTORY") fits_write_history(f, text.c_str(), &status);
        else if (key == "COMMENT") fits_write_comment(f, text.c_str(), &status);
        else fits_write_record(f, (std::string(8, ' ') + text).substr(0, 80).c_str(), &status);
    } else if (const ValueKind kind = kindOf(r); kind == ValueKind::Text) {
        fits_write_key_longstr(f, key.c_str(), ascii(r.value).c_str(), comment.c_str(), &status);
    } else if (kind == ValueKind::None) {
        fits_write_key_null(f, key.c_str(), comment.c_str(), &status);
    } else {   // as it was written, so that no digit is lost
        std::string value = r.value;
        for (char& c : value)
            if (c == 'e' || c == 'd') c = 'E';
        char card[FLEN_CARD] = {};
        fits_make_key(key.c_str(), value.data(), comment.c_str(), card, &status);
        fits_write_record(f, card, &status);
    }
    if (status != 0) {   // a keyword FITS does not take must not lose the image
        status = 0;
        fits_clear_errmsg();
        const std::string note = "not a FITS keyword: " + key + " = " + ascii(r.value);
        fits_write_comment(f, note.c_str(), &status);
    }
    check(status, "writing keyword " + key);
}

void writeFits(const std::string& path, const ImageFileContent& content) {
    const LibraryGuard guard;
    fitsfile* f = nullptr;
    int status = 0;
    fits_create_diskfile(&f, path.c_str(), &status);
    check(status, "creating " + path);
    struct Closer {
        fitsfile*& f;
        ~Closer() {
            int ignored = 0;
            if (f) fits_close_file(f, &ignored);
            fits_clear_errmsg();
        }
    } closer{f};

    const bool several = content.images.size() > 1;
    if (several) {
        fits_create_img(f, BYTE_IMG, 0, nullptr, &status);
        check(status, "writing the primary header");
        for (const MetadataRecord& r : content.header.records()) writeRecord(f, r);
    }
    for (const ImageEntry& entry : content.images) {
        const ImagePixels pixels = entry.read();
        const FitsType type = fitsType(pixels.image.DataType());
        std::vector<LONGLONG> axes;
        LONGLONG total = 1;
        for (const dip::uint n : pixels.image.Sizes()) {
            axes.push_back(static_cast<LONGLONG>(n));
            total *= axes.back();
        }
        fits_create_imgll(f, type.image, static_cast<int>(axes.size()), axes.data(), &status);
        check(status, "writing " + entry.name);
        if (pixels.blank && !pixels.image.DataType().IsFloat() && std::isfinite(*pixels.blank)) {
            const long double stored = static_cast<long double>(*pixels.blank) - type.zero;
            if (stored == std::floor(stored) && std::fabs(stored) < 9.2e18L) {
                LONGLONG blank = static_cast<LONGLONG>(stored);
                fits_write_key(f, TLONGLONG, "BLANK", &blank, "stored value of pixels without data", &status);
            }
        }
        if (several) fits_write_key_longstr(f, "EXTNAME", ascii(entry.name).c_str(), nullptr, &status);
        check(status, "writing " + entry.name);
        for (const MetadataRecord& r : entry.header.records())
            if (!several || r.key != "EXTNAME") writeRecord(f, r);
        if (total > 0)
            fits_write_img(f, type.memory, 1, total, const_cast<void*>(pixels.image.Origin()), &status);
        check(status, "writing the pixels of " + entry.name);
    }
    fits_close_file(std::exchange(f, nullptr), &status);
    check(status, "writing " + path);
}

// --- HDF5 -----------------------------------------------------------------------

/// h5py's booleans.
Id boolType() {
    Id t = checked(H5Tenum_create(H5T_NATIVE_INT8), H5Tclose, "creating the boolean type");
    const std::int8_t no = 0, yes = 1;
    checked(H5Tenum_insert(t.get(), "FALSE", &no), "creating the boolean type");
    checked(H5Tenum_insert(t.get(), "TRUE", &yes), "creating the boolean type");
    return t;
}

/// The type in memory, and in the file.
Id hdf5Type(dip::DataType t) {
    if (t == dip::DT_BIN) return boolType();
    if (t.IsComplex()) {   // as h5py and numpy have it
        const hid_t part = t == dip::DT_SCOMPLEX ? H5T_NATIVE_FLOAT : H5T_NATIVE_DOUBLE;
        const std::size_t size = t == dip::DT_SCOMPLEX ? sizeof(float) : sizeof(double);
        Id c = checked(H5Tcreate(H5T_COMPOUND, 2 * size), H5Tclose, "creating the complex type");
        checked(H5Tinsert(c.get(), "r", 0, part), "creating the complex type");
        checked(H5Tinsert(c.get(), "i", size, part), "creating the complex type");
        return c;
    }
    const hid_t native = t == dip::DT_UINT8    ? H5T_NATIVE_UINT8
                         : t == dip::DT_SINT8  ? H5T_NATIVE_INT8
                         : t == dip::DT_UINT16 ? H5T_NATIVE_UINT16
                         : t == dip::DT_SINT16 ? H5T_NATIVE_INT16
                         : t == dip::DT_UINT32 ? H5T_NATIVE_UINT32
                         : t == dip::DT_SINT32 ? H5T_NATIVE_INT32
                         : t == dip::DT_UINT64 ? H5T_NATIVE_UINT64
                         : t == dip::DT_SINT64 ? H5T_NATIVE_INT64
                         : t == dip::DT_SFLOAT ? H5T_NATIVE_FLOAT
                                               : H5T_NATIVE_DOUBLE;
    return checked(H5Tcopy(native), H5Tclose, "copying a type");
}

void writeAttribute(hid_t object, const std::string& name, hid_t type, hid_t memory, const void* value) {
    Id space = checked(H5Screate(H5S_SCALAR), H5Sclose, "creating attribute " + name);
    Id attribute = checked(H5Acreate2(object, name.c_str(), type, space.get(), H5P_DEFAULT, H5P_DEFAULT), H5Aclose,
                           "creating attribute " + name);
    checked(H5Awrite(attribute.get(), memory, value), "writing attribute " + name);
}

void writeText(hid_t object, const std::string& name, const std::string& text) {
    Id type = checked(H5Tcopy(H5T_C_S1), H5Tclose, "creating a text type");
    checked(H5Tset_size(type.get(), std::max<std::size_t>(text.size(), 1)), "creating a text type");
    checked(H5Tset_strpad(type.get(), H5T_STR_NULLPAD), "creating a text type");
    checked(H5Tset_cset(type.get(), H5T_CSET_UTF8), "creating a text type");
    const std::string value = text.empty() ? std::string(1, '\0') : text;
    writeAttribute(object, name, type.get(), type.get(), value.data());
}

/// The header as attributes: numbers and logical values as such, COMMENT
/// and HISTORY as one text each. The first of several with one name.
void writeAttributes(hid_t object, const Metadata& header) {
    std::set<std::string> written;
    std::string comment, history;
    for (const MetadataRecord& r : header.records()) {
        if (isCommentary(r.key)) {
            std::string& all = r.key == "HISTORY" ? history : comment;
            const std::string& line = r.comment.empty() ? r.value : r.comment;
            if (r.key.empty() && line.empty()) continue;
            all += (all.empty() ? "" : "\n") + line;
            continue;
        }
        if (!written.insert(r.key).second) continue;
        switch (kindOf(r)) {
        case ValueKind::Logical: {
            const Id type = boolType();
            const std::int8_t v = r.value == "T" ? 1 : 0;
            writeAttribute(object, r.key, type.get(), type.get(), &v);
            break;
        }
        case ValueKind::Number: {
            const std::string_view digits = std::string_view(r.value).substr(r.value.front() == '+' ? 1 : 0);
            long long whole = 0;
            const auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), whole);
            if (error == std::errc{} && end == digits.data() + digits.size()) {
                writeAttribute(object, r.key, H5T_NATIVE_LLONG, H5T_NATIVE_LLONG, &whole);
            } else {
                const double v = *header.number(r.key);
                writeAttribute(object, r.key, H5T_NATIVE_DOUBLE, H5T_NATIVE_DOUBLE, &v);
            }
            break;
        }
        case ValueKind::Text:
        case ValueKind::None: writeText(object, r.key, r.value); break;
        }
    }
    if (!comment.empty() && written.insert("COMMENT").second) writeText(object, "COMMENT", comment);
    if (!history.empty() && written.insert("HISTORY").second) writeText(object, "HISTORY", history);
}

/// The dataset for an image: an HDF5 path stays one, other names go into
/// the root. No two alike.
std::string datasetName(std::string name, std::set<std::string>& used) {
    if (!name.starts_with('/')) std::replace(name.begin(), name.end(), '/', '_');
    while (name.ends_with('/')) name.pop_back();
    if (name.empty() || name == ".") name = "image";
    if (!name.starts_with('/')) name.insert(0, 1, '/');
    std::string unique = name;
    for (int n = 2; !used.insert(unique).second; ++n) unique = name + "_" + std::to_string(n);
    return unique;
}

void writeHdf5(const std::string& path, const ImageFileContent& content) {
    const QuietErrors quiet;
    Id access = checked(H5Pcreate(H5P_FILE_ACCESS), H5Pclose, "creating " + path);
#if H5_VERSION_GE(1, 10, 2)
    // Attributes beyond 64 KiB in all (long headers) need the 1.8 format.
    checked(H5Pset_libver_bounds(access.get(), H5F_LIBVER_V18, H5F_LIBVER_LATEST), "creating " + path);
#endif
    Id file = checked(H5Fcreate(path.c_str(), H5F_ACC_TRUNC, H5P_DEFAULT, access.get()), H5Fclose, "creating " + path);
    if (!content.header.empty()) {
        Id root = checked(H5Gopen2(file.get(), "/", H5P_DEFAULT), H5Gclose, "writing the file's attributes");
        writeAttributes(root.get(), content.header);
    }
    Id links = checked(H5Pcreate(H5P_LINK_CREATE), H5Pclose, "creating " + path);
    checked(H5Pset_create_intermediate_group(links.get(), 1), "creating " + path);

    std::set<std::string> used;
    for (const ImageEntry& entry : content.images) {
        const ImagePixels pixels = entry.read();
        const std::string name = datasetName(entry.name, used);
        std::vector<hsize_t> shape;   // slowest first: x is the last
        for (dip::uint d = pixels.image.Dimensionality(); d-- > 0;) shape.push_back(pixels.image.Size(d));
        Id space = checked(H5Screate_simple(static_cast<int>(shape.size()), shape.data(), nullptr), H5Sclose,
                           "creating " + name);
        const Id type = hdf5Type(pixels.image.DataType());
        Id dataset = checked(H5Dcreate2(file.get(), name.c_str(), type.get(), space.get(), links.get(), H5P_DEFAULT,
                                        H5P_DEFAULT),
                             H5Dclose, "creating " + name);
        checked(H5Dwrite(dataset.get(), type.get(), H5S_ALL, H5S_ALL, H5P_DEFAULT, pixels.image.Origin()),
                "writing the pixels of " + name);
        const dip::DataType held = pixels.image.DataType();
        if (pixels.blank && !held.IsBinary() && !held.IsComplex())
            writeAttribute(dataset.get(), "_FillValue", type.get(), H5T_NATIVE_DOUBLE, &*pixels.blank);
        writeAttributes(dataset.get(), entry.header);
    }
    checked(H5Fflush(file.get(), H5F_SCOPE_GLOBAL), "writing " + path);
}

bool sameFile(const std::string& a, const std::string& b) {
    std::error_code e;
    if (fs::equivalent(fs::path(a), fs::path(b), e)) return true;
    return fs::absolute(fs::path(a), e).lexically_normal() == fs::absolute(fs::path(b), e).lexically_normal();
}

} // namespace

ImageFileContent imagesToWrite(const Frame& frame, const ImageWriteOptions& options) {
    ImageFileContent out;
    std::set<std::string> sources;
    bool extensions = true;   // every image is in an extension of a file
    for (const Layer& layer : frame.layers()) {
        if (!layer.visible) continue;
        const std::string name = !layer.name.empty() ? layer.name : layer.source.displayName();
        if (layer.pending()) throw InvalidInput(name + " is still being read");
        const std::shared_ptr<const FilePixels> parts = filePixels(layer);
        if (!layer.document && !parts)
            throw InvalidInput("the pixels of " + name + " are on a server; only images held here can be saved");

        const PixelRect whole{0, static_cast<long long>(layer.width()) - 1, 0, static_cast<long long>(layer.height()) - 1};
        const PixelRect rect = options.shownOnly ? layer.shownPixels() : whole;
        if (rect.empty()) throw InvalidInput(name + " shows no pixels");

        ImageEntry entry;
        entry.name = layer.name;
        const Metadata& header = layer.metadata();
        const SplitOutput cut{{}, rect.x0, rect.y0, rect.width(), rect.height()};
        if (rect == whole) {
            entry.header = contentHeader(header);
        } else {
            entry.header = contentHeader(outputHeader(header));
            for (MetadataRecord& r : outputWorld(header, cut)) entry.header.append(std::move(r));
            if (const MetadataRecord* place = placeOnDetector(layer, rect)) entry.header.append(*place);
        }
        const std::string& path = layer.source.path;
        if (path.empty() || layer.source.hdu <= 0) extensions = false;
        if (!path.empty()) sources.insert(path);

        const std::string from = !path.empty() ? baseName(path) + (layer.source.hdu > 0 ? "[" + std::to_string(layer.source.hdu) + "]" : "")
                                               : std::string();
        if (!from.empty()) entry.header.append({"HISTORY", "", "Saved by FVoyager from " + from});
        if (rect != whole) entry.header.append({"HISTORY", "", "FVoyager: only pixels " + cut.section() + " of it"});
        if (layer.values && layer.values->applied)
            entry.header.append({"HISTORY", "", "FVoyager: values are " + layer.values->expression + " (profile " +
                                                    layer.values->profile + ")"});

        // The images are shared, not copied, until they are written.
        if (parts) {
            entry.read = [parts, rect] { return pixelsOf(*parts->readWhole(), rect); };
        } else {
            entry.read = [image = layer.document->image(), blank = layer.document->blankValue(), rect] {
                return ImagePixels{packed(image, rect), blank};
            };
        }
        out.images.push_back(std::move(entry));
    }
    if (out.images.empty()) throw InvalidInput("no visible image to save");
    out.sources.assign(sources.begin(), sources.end());
    if (extensions && sources.size() == 1) {
        Metadata primary = primaryHeader(*sources.begin());
        if (out.images.size() > 1) out.header = std::move(primary);
        else out.images.front().header = withFileHeader(std::move(out.images.front().header), primary);
    }
    return out;
}

const std::vector<std::string>& imageFileEndings() {
    static const std::vector<std::string> endings{"fits", "fit", "fts", "h5", "hdf5"};
    return endings;
}

void writeImages(const std::string& path, const ImageFileContent& content) {
    if (content.images.empty()) throw InvalidInput("no image to save");
    std::string ending = lower(fs::path(path).extension().string());
    if (!ending.empty()) ending.erase(0, 1);
    const auto& endings = imageFileEndings();
    if (std::find(endings.begin(), endings.end(), ending) == endings.end())
        throw InvalidInput("the name must end in .fits or .h5, to say which format to write");
    for (const std::string& source : content.sources)
        if (sameFile(path, source))
            throw InvalidInput(baseName(path) + " is the file the image came from; choose another name");

    const fs::path folder = fs::absolute(fs::path(path)).parent_path();
    if (!fs::is_directory(folder)) throw InvalidInput("there is no folder " + folder.string());

    // Beside the target, so that the rename stays on one disk.
    static std::atomic<unsigned> count{0};
    const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::string partial = path + "." + std::to_string(now) + "-" + std::to_string(count++) + ".part";
    std::error_code e;
    try {
        if (ending == "h5" || ending == "hdf5") writeHdf5(partial, content);
        else writeFits(partial, content);
        fs::rename(fs::path(partial), fs::path(path), e);
        if (e) throw Failure("cannot write " + path + ": " + e.message());
    } catch (...) {
        fs::remove(fs::path(partial), e);
        throw;
    }
}

} // namespace fv::io
