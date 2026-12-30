#include "WriteCommon.h"

#include "FitsCommon.h"

#include "fv/core/Error.h"

#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string_view>
#include <system_error>

namespace fv::io::detail {

namespace {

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

} // namespace

bool isCommentary(const std::string& key) { return key.empty() || key == "COMMENT" || key == "HISTORY"; }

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

/// h5py's booleans.
Id boolType() {
    Id t = checked(H5Tenum_create(H5T_NATIVE_INT8), H5Tclose, "creating the boolean type");
    const std::int8_t no = 0, yes = 1;
    checked(H5Tenum_insert(t.get(), "FALSE", &no), "creating the boolean type");
    checked(H5Tenum_insert(t.get(), "TRUE", &yes), "creating the boolean type");
    return t;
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
std::string datasetName(std::string name, std::set<std::string>& used, const std::string& otherwise) {
    if (!name.starts_with('/')) std::replace(name.begin(), name.end(), '/', '_');
    while (name.ends_with('/')) name.pop_back();
    if (name.empty() || name == ".") name = otherwise;
    if (!name.starts_with('/')) name.insert(0, 1, '/');
    std::string unique = name;
    for (int n = 2; !used.insert(unique).second; ++n) unique = name + "_" + std::to_string(n);
    return unique;
}

void replaceFile(const std::string& path, const std::function<void(const std::string& partial)>& write) {
    namespace fs = std::filesystem;
    const fs::path folder = fs::absolute(fs::path(path)).parent_path();
    if (!fs::is_directory(folder)) throw InvalidInput("there is no folder " + folder.string());

    // Beside the target, so that the rename stays on one disk.
    static std::atomic<unsigned> count{0};
    const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::string partial = path + "." + std::to_string(now) + "-" + std::to_string(count++) + ".part";
    std::error_code e;
    try {
        write(partial);
        fs::rename(fs::path(partial), fs::path(path), e);
        if (e) throw Failure("cannot write " + path + ": " + e.message());
    } catch (...) {
        fs::remove(fs::path(partial), e);
        throw;
    }
}

} // namespace fv::io::detail
