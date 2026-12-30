#include "fv/core/io/TableWriter.h"

#include "FitsCommon.h"
#include "Hdf5Common.h"
#include "WriteCommon.h"

#include "fv/core/Error.h"

#include <QByteArray>
#include <QLocale>
#include <QString>

#include <algorithm>
#include <bit>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <functional>
#include <limits>
#include <set>
#include <sstream>
#include <type_traits>
#include <utility>

namespace fv::io {

using namespace detail;

namespace {

constexpr std::uint64_t kRows = 8192;   // read and written at a time

struct Stopped {};   // options.progress said so

/// A column to write, with what only its values tell.
struct Column {
    std::size_t index = 0;
    TableColumn info;
    std::string name;            ///< none empty, no two alike
    bool nulls = false;          ///< some values are missing
    std::size_t width = 1;       ///< of the longest text, in bytes
    std::size_t characters = 1;  ///< the same in characters
    std::size_t longest = 0;     ///< values in the fullest cell, for cells of varying length

    /// One value per row: also text of "varying length" that is one text each.
    bool single() const {
        return info.isScalar() || (info.type == ColumnType::String && info.variableLength && longest <= 1);
    }
    bool varying() const { return info.variableLength && !single(); }
};

struct Table {
    const TableEntry* entry = nullptr;
    std::uint64_t rows = 0;
    std::vector<Column> columns;
};

/// Counts the rows read, of the first look and of the writing.
class Progress {
public:
    Progress(const TableWriteOptions& options, double total) : options_(options), total_(std::max(total, 1.0)) {}
    void add(double rows) {
        done_ += rows;
        if (options_.progress && !options_.progress(std::min(1.0, done_ / total_))) throw Stopped{};
    }

private:
    const TableWriteOptions& options_;
    double total_;
    double done_ = 0.0;
};

/// Whether a look at the values is needed before writing.
bool needsLook(const TableColumn& c) {
    return c.variableLength || c.type == ColumnType::String || c.type == ColumnType::Bool || c.type == ColumnType::Int ||
           c.type == ColumnType::UInt;
}

std::size_t characterCount(const std::string& utf8) {
    return static_cast<std::size_t>(
        std::count_if(utf8.begin(), utf8.end(), [](char c) { return (static_cast<unsigned char>(c) & 0xC0U) != 0x80U; }));
}

void look(Table& t, Progress& progress) {
    for (Column& c : t.columns) {
        if (!needsLook(c.info)) continue;
        for (std::uint64_t first = 0; first < t.rows; first += kRows) {
            const ColumnBlock block = t.entry->table->read(c.index, first, kRows);
            for (std::size_t i = 0; i < block.elementCount() && !c.nulls; ++i) c.nulls = block.isNull(i);
            for (std::size_t r = 0; r < block.rowCount(); ++r)
                c.longest = std::max(c.longest, block.offsets[r + 1] - block.offsets[r]);
            if (const auto* text = std::get_if<std::vector<std::string>>(&block.values))
                for (const std::string& s : *text) {
                    c.width = std::max(c.width, s.size());
                    c.characters = std::max(c.characters, characterCount(s));
                }
            progress.add(static_cast<double>(block.rowCount()));
        }
    }
}

Table tableOf(const TableEntry& entry, const TableFormat& format) {
    if (!entry.table) throw InvalidInput("no table to save");
    Table t{&entry, entry.table->rowCount(), {}};
    const std::vector<TableColumn>& all = entry.table->columns();
    std::vector<std::size_t> wanted = entry.columns;
    if (wanted.empty())
        for (std::size_t i = 0; i < all.size(); ++i) wanted.push_back(i);
    std::set<std::string> used;
    for (std::size_t i : wanted) {
        if (i >= all.size()) throw InvalidInput("no column " + std::to_string(i));
        if (const auto why = whyNotSaved(all[i], format)) throw InvalidInput(*why);
        const std::string name = all[i].name.empty() ? "column" + std::to_string(i + 1) : all[i].name;
        std::string unique = name;
        for (int n = 2; !used.insert(unique).second; ++n) unique = name + "_" + std::to_string(n);
        t.columns.push_back({i, all[i], unique});
    }
    if (t.columns.empty()) throw InvalidInput("no column to save");
    return t;
}

/// Calls `write(blocks, rows)` for the rows, some at a time.
void eachBlock(const Table& t, Progress& progress,
               const std::function<void(const std::vector<ColumnBlock>&, std::uint64_t first, std::size_t rows)>& write) {
    for (std::uint64_t first = 0; first < t.rows; first += kRows) {
        const auto rows = static_cast<std::size_t>(std::min(kRows, t.rows - first));
        std::vector<ColumnBlock> blocks;
        for (const Column& c : t.columns) {
            blocks.push_back(t.entry->table->read(c.index, first, rows));
            if (blocks.back().rowCount() != rows) throw Failure("column " + c.info.name + " ended early");
            const std::size_t each = c.info.cellSize();
            if (!c.info.variableLength && blocks.back().elementCount() != each * rows)
                throw Failure("column " + c.info.name + " lacks values");
        }
        write(blocks, first, rows);
        progress.add(static_cast<double>(rows * t.columns.size()));
    }
}

/// The readers' name for a column's type without what they add to it, as in
/// "int16, big-endian" and "float32 (stored as int16)".
std::string storedType(const TableColumn& c) {
    const auto end = std::find_if(c.typeName.begin(), c.typeName.end(),
                                  [](char x) { return !((x >= 'a' && x <= 'z') || (x >= '0' && x <= '9')); });
    const std::string name(c.typeName.begin(), end);
    return name == "float16" ? "float32" : name;
}

bool isSingle(const TableColumn& c) { return storedType(c) == "float32" || storedType(c) == "complex64"; }

// --- text -----------------------------------------------------------------------

/// As few digits as read back to the same number.
std::string numberText(double v, bool single) {
    if (std::isnan(v)) return "nan";
    if (std::isinf(v)) return v > 0 ? "inf" : "-inf";
    if (!single) return QByteArray::number(v, 'g', QLocale::FloatingPointShortest).toStdString();
    for (int digits = 6; digits < 9; ++digits)
        if (const QByteArray text = QByteArray::number(v, 'g', digits); text.toFloat() == static_cast<float>(v))
            return text.toStdString();
    return QByteArray::number(v, 'g', 9).toStdString();
}

struct TextStyle {
    char separator = ',';
    bool ecsv = false;
};

/// Text in double quotes, as JSON and YAML take it.
std::string quoted(const std::string& text) {
    std::string out = "\"";
    for (const char c : text) {
        if (c == '"' || c == '\\') {
            out += '\\';
            out += c;
        } else if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f) {
            char code[8];
            std::snprintf(code, sizeof code, "\\u%04x", static_cast<unsigned>(static_cast<unsigned char>(c)));
            out += code;
        } else {
            out += c;
        }
    }
    return out + '"';
}

/// One value; empty if it is missing. `json`: within an array of ECSV.
std::string valueText(const Column& c, const ColumnBlock& block, std::size_t i, const TextStyle& style, bool json) {
    if (block.isNull(i)) return json ? "null" : "";
    const bool single = isSingle(c.info);
    return std::visit(
        [&](const auto& v) -> std::string {
            using T = typename std::decay_t<decltype(v)>::value_type;
            if constexpr (std::is_same_v<T, std::string>) {
                return json ? quoted(v[i]) : v[i];
            } else if constexpr (std::is_same_v<T, std::complex<double>>) {
                std::string im = numberText(v[i].imag(), single);
                if (im.front() != '-') im.insert(0, 1, '+');
                return numberText(v[i].real(), single) + im + "j";
            } else if constexpr (std::is_same_v<T, double>) {
                if (json && std::isnan(v[i])) return "NaN";
                if (json && std::isinf(v[i])) return v[i] > 0 ? "Infinity" : "-Infinity";
                return numberText(v[i], single);
            } else {
                if (c.info.type != ColumnType::Bool) return std::to_string(v[i]);
                if (json) return v[i] ? "true" : "false";
                if (style.ecsv) return v[i] ? "True" : "False";
                return v[i] ? "T" : "F";
            }
        },
        block.values);
}

/// Values from `begin`, nested as numpy has them: the slowest axis first.
std::string nested(const Column& c, const ColumnBlock& block, const TextStyle& style, const std::vector<std::size_t>& shape,
                   std::size_t axis, std::size_t begin) {
    std::size_t inner = 1;
    for (std::size_t a = 0; a < axis; ++a) inner *= shape[a];
    std::string out = "[";
    for (std::size_t k = 0; k < shape[axis]; ++k) {
        if (k) out += style.ecsv ? "," : ", ";
        const std::size_t at = begin + k * inner;
        out += axis == 0 ? valueText(c, block, at, style, true) : nested(c, block, style, shape, axis - 1, at);
    }
    return out + "]";
}

std::string cellText(const Column& c, const ColumnBlock& block, std::size_t row, const TextStyle& style) {
    const std::size_t begin = block.offsets[row], end = block.offsets[row + 1];
    if (c.single()) return begin < end ? valueText(c, block, begin, style, false) : std::string();
    if (c.varying()) {
        if (begin == end) return "[]";
        return nested(c, block, style, {end - begin}, 0, begin);
    }
    return nested(c, block, style, c.info.cellShape, c.info.cellShape.size() - 1, begin);
}

std::string field(const std::string& text, char separator) {
    if (text.find_first_of(std::string{separator, '"', '\n', '\r'}) == std::string::npos) return text;
    std::string out = "\"";
    for (const char c : text) {
        if (c == '"') out += '"';
        out += c;
    }
    return out + '"';
}

std::string oneLine(std::string text) {
    std::replace_if(text.begin(), text.end(), [](char c) { return c == '\n' || c == '\r'; }, ' ');
    return text;
}

/// numpy's name for what a column is saved as.
std::string valueType(const TableColumn& c) {
    static const std::set<std::string, std::less<>> whole{"int8",  "int16",  "int32",  "int64",
                                                          "uint8", "uint16", "uint32", "uint64"};
    const std::string stored = storedType(c);
    switch (c.type) {
    case ColumnType::Bool: return "bool";
    case ColumnType::Int: return whole.contains(stored) ? stored : "int64";
    case ColumnType::UInt: return whole.contains(stored) && stored.front() == 'u' ? stored : "uint64";
    case ColumnType::Float: return isSingle(c) ? "float32" : "float64";
    case ColumnType::Complex: return isSingle(c) ? "complex64" : "complex128";
    default: return "string";
    }
}

/// ECSV's header: YAML in comments, read by astropy's Table.read().
std::string ecsvHeader(const Table& t) {
    std::string out = "# %ECSV 1.0\n# ---\n# delimiter: ','\n# datatype:\n";
    for (const Column& c : t.columns) {
        out += "# - {name: " + quoted(c.name);
        if (!c.info.unit.empty()) out += ", unit: " + quoted(c.info.unit);
        const std::string type = valueType(c.info);
        if (c.single()) {
            out += ", datatype: " + type;
        } else {
            std::string shape;
            if (c.varying()) shape = "null";
            else
                for (std::size_t a = c.info.cellShape.size(); a-- > 0;)
                    shape += std::to_string(c.info.cellShape[a]) + (a ? "," : "");
            out += ", datatype: string, subtype: " + quoted(type + "[" + shape + "]");
        }
        if (!c.info.description.empty()) out += ", description: " + quoted(c.info.description);
        out += "}\n";
    }
    if (!t.entry->notes.empty()) {
        out += "# meta:\n";
        std::set<std::string> used;
        std::string remarks;
        for (const MetadataRecord& r : t.entry->notes.records()) {
            if (isCommentary(r.key)) remarks += "#   - " + quoted(r.comment.empty() ? r.value : r.comment) + "\n";
            else if (used.insert(r.key).second) out += "#   " + quoted(r.key) + ": " + quoted(r.value) + "\n";
        }
        if (!remarks.empty()) out += "#   comments:\n" + remarks;
    }
    return out + "# schema: astropy-2.0\n";
}

/// Leaves the stream bad if it cannot be written.
void writeText(std::ostream& out, const Table& t, const TextStyle& style, const TableWriteOptions& options, Progress& progress) {
    if (style.ecsv) {
        out << ecsvHeader(t);
    } else if (options.notesInText) {
        for (const MetadataRecord& r : t.entry->notes.records())
            out << "# " << oneLine(isCommentary(r.key) ? (r.comment.empty() ? r.value : r.comment) : r.key + ": " + r.value)
                << '\n';
    }
    std::string line;
    const auto finish = [&] {
        line.back() = '\n';   // the last separator
        out << line;
        line.clear();
    };
    for (const Column& c : t.columns) {
        const bool unit = t.entry->unitsInNames && !style.ecsv && !c.info.unit.empty();
        line += field(unit ? c.name + " [" + c.info.unit + "]" : c.name, style.separator) + style.separator;
    }
    finish();
    eachBlock(t, progress, [&](const std::vector<ColumnBlock>& blocks, std::uint64_t, std::size_t rows) {
        for (std::size_t r = 0; r < rows; ++r) {
            for (std::size_t c = 0; c < blocks.size(); ++c)
                line += field(cellText(t.columns[c], blocks[c], r, style), style.separator) + style.separator;
            finish();
        }
        if (!out) throw Failure("cannot write the text: is the disk full?");
    });
}

TextStyle textStyle(const TableFormat& format) { return {format.id == "tsv" ? '\t' : ',', format.id == "ecsv"}; }

bool isText(const TableFormat& format) { return format.id == "csv" || format.id == "tsv" || format.id == "ecsv"; }

/// What Progress counts to.
double workFor(const Table& t) {
    double total = 0.0;
    for (const Column& c : t.columns) total += static_cast<double>(t.rows) * (needsLook(c.info) ? 2.0 : 1.0);
    return total;
}

// --- FITS -----------------------------------------------------------------------

struct FitsColumn {
    std::string form;
    long long null = 0;   ///< the stored value of a missing one
};

FitsColumn fitsColumn(const Column& c) {
    const std::string type = valueType(c.info);
    const std::string count = c.varying() ? "1P" : std::to_string(c.single() ? 1 : c.info.cellSize());
    const auto of = [&](const char* code, long long null = 0) {
        return FitsColumn{count + code + (c.varying() ? "(" + std::to_string(c.longest) + ")" : ""), null};
    };
    if (type == "string") {
        const std::size_t cells = c.single() ? 1 : c.info.cellSize();
        const std::string width = std::to_string(c.characters);   // '?' for each character outside ASCII
        return {std::to_string(cells * c.characters) + "A" + (cells > 1 ? width : ""), 0};
    }
    if (type == "bool") return of("L");
    if (type == "uint8") return of("B", 255);
    if (type == "int8") return of("S", 0);           // stored + (-128)
    if (type == "int16") return of("I", std::numeric_limits<std::int16_t>::min());
    if (type == "uint16") return of("U", std::numeric_limits<std::int16_t>::max());
    if (type == "int32") return of("J", std::numeric_limits<std::int32_t>::min());
    if (type == "uint32") return of("V", std::numeric_limits<std::int32_t>::max());
    if (type == "uint64") return of("W", std::numeric_limits<std::int64_t>::max());
    if (type == "float32") return of("E");
    if (type == "float64") return of("D");
    if (type == "complex64") return of("C");
    if (type == "complex128") return of("M");
    return of("K", std::numeric_limits<std::int64_t>::min());
}

/// Whether a value of the column is stored as `null` though it is not missing.
bool holds(const Table& t, const Column& c, long long null) {
    const std::string type = valueType(c.info);
    const std::uint64_t offset = type == "uint16" ? 1ULL << 15 : type == "uint32" ? 1ULL << 31 : type == "uint64" ? 1ULL << 63 : 0;
    for (std::uint64_t first = 0; first < t.rows; first += kRows) {
        const ColumnBlock block = t.entry->table->read(c.index, first, kRows);
        for (std::size_t i = 0; i < block.elementCount(); ++i) {
            if (block.isNull(i)) continue;
            if (const auto* u = std::get_if<std::vector<std::uint64_t>>(&block.values)) {
                if ((*u)[i] == static_cast<std::uint64_t>(null) + offset) return true;
            } else if (const auto* s = std::get_if<std::vector<std::int64_t>>(&block.values)) {
                if ((*s)[i] == null + (type == "int8" ? -128 : 0)) return true;
            }
        }
    }
    return false;
}

void writeFitsValues(fitsfile* f, int number, const Column& c, const ColumnBlock& block, LONGLONG row, std::size_t begin,
                     std::size_t count, int& status) {
    if (count == 0) return;
    const auto n = static_cast<LONGLONG>(count);
    std::visit(
        [&](const auto& v) {
            using T = typename std::decay_t<decltype(v)>::value_type;
            if constexpr (std::is_same_v<T, std::string>) {
                std::vector<std::string> text;
                for (std::size_t i = 0; i < count; ++i) text.push_back(ascii(v[begin + i]));
                std::vector<char*> pointers;
                for (std::string& s : text) pointers.push_back(s.data());
                fits_write_col(f, TSTRING, number, row, 1, n, pointers.data(), &status);
            } else if constexpr (std::is_same_v<T, std::complex<double>>) {
                fits_write_col(f, TDBLCOMPLEX, number, row, 1, n, const_cast<std::complex<double>*>(v.data() + begin), &status);
            } else if constexpr (std::is_same_v<T, double>) {
                fits_write_col(f, TDOUBLE, number, row, 1, n, const_cast<double*>(v.data() + begin), &status);
            } else if constexpr (std::is_same_v<T, std::uint64_t>) {
                std::vector<ULONGLONG> values(v.begin() + static_cast<std::ptrdiff_t>(begin),
                                              v.begin() + static_cast<std::ptrdiff_t>(begin + count));
                fits_write_col(f, TULONGLONG, number, row, 1, n, values.data(), &status);
            } else if (c.info.type == ColumnType::Bool) {
                std::vector<char> values;
                for (std::size_t i = 0; i < count; ++i) values.push_back(v[begin + i] ? 1 : 0);
                fits_write_col(f, TLOGICAL, number, row, 1, n, values.data(), &status);
            } else {
                std::vector<LONGLONG> values(v.begin() + static_cast<std::ptrdiff_t>(begin),
                                             v.begin() + static_cast<std::ptrdiff_t>(begin + count));
                fits_write_col(f, TLONGLONG, number, row, 1, n, values.data(), &status);
            }
        },
        block.values);
    if (!c.nulls || c.info.type == ColumnType::String || status != 0) return;
    for (std::size_t i = 0; i < count; ++i) {   // runs of missing values
        if (!block.isNull(begin + i)) continue;
        std::size_t end = i + 1;
        while (end < count && block.isNull(begin + end)) ++end;
        const std::size_t each = c.varying() ? count : c.single() ? 1 : c.info.cellSize();
        fits_write_col_null(f, number, row + static_cast<LONGLONG>(i / each), static_cast<LONGLONG>(i % each) + 1,
                            static_cast<LONGLONG>(end - i), &status);
        i = end;
    }
}

void writeFits(const std::string& path, const std::vector<Table>& tables, Progress& progress) {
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
    for (const Table& t : tables) {
        const std::string name = t.entry->name;
        std::vector<std::string> names, forms, units;
        for (const Column& c : t.columns) {
            names.push_back(ascii(c.name));
            forms.push_back(fitsColumn(c).form);
            units.push_back(ascii(c.info.unit));
        }
        const auto pointers = [](std::vector<std::string>& texts) {
            std::vector<char*> out;
            for (std::string& s : texts) out.push_back(s.data());
            return out;
        };
        std::vector<char*> ttype = pointers(names), tform = pointers(forms), tunit = pointers(units);
        fits_create_tbl(f, BINARY_TBL, 0, static_cast<int>(names.size()), ttype.data(), tform.data(), tunit.data(),
                        name.empty() ? nullptr : ascii(name).c_str(), &status);
        check(status, "creating the table " + name);
        for (std::size_t i = 0; i < t.columns.size(); ++i) {
            const Column& c = t.columns[i];
            const int number = static_cast<int>(i) + 1;
            if (!c.single() && !c.varying() && (c.info.cellShape.size() > 1 || c.info.type == ColumnType::String)) {
                std::vector<LONGLONG> axes;
                if (c.info.type == ColumnType::String) axes.push_back(static_cast<LONGLONG>(c.characters));
                for (const std::size_t n : c.info.cellShape) axes.push_back(static_cast<LONGLONG>(n));
                fits_write_tdimll(f, number, static_cast<int>(axes.size()), axes.data(), &status);
            }
            if (c.nulls && (c.info.type == ColumnType::Int || c.info.type == ColumnType::UInt)) {
                long long null = fitsColumn(c).null;
                if (holds(t, c, null))
                    throw InvalidInput("column " + c.name + " lacks values, and FITS has no other way to mark them; "
                                       "save as CSV or ECSV instead");
                LONGLONG value = null;
                fits_write_key(f, TLONGLONG, ("TNULL" + std::to_string(number)).c_str(), &value, "marks a missing value", &status);
            }
            check(status, "describing column " + c.name);
        }
        for (const MetadataRecord& r : t.entry->notes.records())
            if (r.key != "EXTNAME") writeRecord(f, r);
        fits_set_hdustruc(f, &status);   // takes note of TNULLn
        check(status, "writing the header of " + name);
        eachBlock(t, progress, [&](const std::vector<ColumnBlock>& blocks, std::uint64_t first, std::size_t rows) {
            for (std::size_t c = 0; c < blocks.size(); ++c) {
                const int number = static_cast<int>(c) + 1;
                const ColumnBlock& block = blocks[c];
                const auto row = static_cast<LONGLONG>(first) + 1;
                if (!t.columns[c].info.variableLength) {
                    writeFitsValues(f, number, t.columns[c], block, row, 0, block.elementCount(), status);
                } else {
                    for (std::size_t r = 0; r < rows; ++r)
                        writeFitsValues(f, number, t.columns[c], block, row + static_cast<LONGLONG>(r), block.offsets[r],
                                        block.offsets[r + 1] - block.offsets[r], status);
                }
                check(status, "writing column " + t.columns[c].name);
            }
        });
    }
    fits_close_file(std::exchange(f, nullptr), &status);
    check(status, "writing " + path);
}

// --- rows as they lie in memory: HDF5 and .npy -------------------------------------

enum class TextAs { Utf8, Utf32 };   // HDF5, numpy

struct Member {
    std::string type;        ///< valueType()
    std::size_t offset = 0;
    std::size_t size = 0;    ///< of a value, in bytes
    std::size_t count = 1;   ///< values in a cell
    std::size_t bytes() const { return size * count; }
};

struct RowLayout {
    std::vector<Member> members;
    std::size_t size = 0;
};

RowLayout layoutOf(const Table& t, TextAs text) {
    static const std::vector<std::pair<std::string, std::size_t>> sizes{
        {"bool", 1},   {"int8", 1},    {"uint8", 1},   {"int16", 2},   {"uint16", 2},    {"int32", 4},      {"uint32", 4},
        {"int64", 8},  {"uint64", 8},  {"float32", 4}, {"float64", 8}, {"complex64", 8}, {"complex128", 16}};
    RowLayout out;
    for (const Column& c : t.columns) {
        Member m;
        const bool whole = c.info.type == ColumnType::Bool || c.info.type == ColumnType::Int || c.info.type == ColumnType::UInt;
        m.type = c.nulls && whole ? "float64" : valueType(c.info);   // NaN where a value is missing
        if (m.type == "string") m.size = text == TextAs::Utf8 ? c.width : 4 * c.characters;
        else
            m.size = std::find_if(sizes.begin(), sizes.end(), [&](const auto& s) { return s.first == m.type; })->second;
        m.count = c.single() ? 1 : c.info.cellSize();
        m.offset = out.size;
        out.size += m.bytes();
        out.members.push_back(std::move(m));
    }
    return out;
}

template <typename T>
void put(char* at, T value) {
    std::memcpy(at, &value, sizeof value);
}

void putNumber(char* at, const std::string& type, const ColumnBlock& block, std::size_t i) {
    if (type == "float64") return put(at, block.number(i));
    if (type == "float32") return put(at, static_cast<float>(block.number(i)));
    std::visit(
        [&](const auto& v) {
            using T = typename std::decay_t<decltype(v)>::value_type;
            if constexpr (std::is_same_v<T, std::complex<double>>) {
                constexpr double nan = std::numeric_limits<double>::quiet_NaN();
                const std::complex<double> z = block.isNull(i) ? std::complex<double>(nan, nan) : v[i];
                if (type == "complex64") put(at, std::complex<float>(z));
                else put(at, z);
            } else if constexpr (std::is_integral_v<T>) {
                if (type == "bool") put(at, static_cast<std::uint8_t>(v[i] != 0));
                else if (type == "int8") put(at, static_cast<std::int8_t>(v[i]));
                else if (type == "uint8") put(at, static_cast<std::uint8_t>(v[i]));
                else if (type == "int16") put(at, static_cast<std::int16_t>(v[i]));
                else if (type == "uint16") put(at, static_cast<std::uint16_t>(v[i]));
                else if (type == "int32") put(at, static_cast<std::int32_t>(v[i]));
                else if (type == "uint32") put(at, static_cast<std::uint32_t>(v[i]));
                else put(at, v[i]);
            }
        },
        block.values);
}

void putText(char* at, const std::string& utf8, TextAs as) {
    if (as == TextAs::Utf8) {
        std::copy(utf8.begin(), utf8.end(), at);   // no final zero: the field is of fixed width, zeros already
        return;
    }
    for (const char32_t c : QString::fromUtf8(utf8.data(), static_cast<qsizetype>(utf8.size())).toStdU32String()) {
        put(at, static_cast<std::uint32_t>(c));
        at += 4;
    }
}

/// The rows of a block, one after another.
std::vector<char> packRows(const RowLayout& layout, const std::vector<ColumnBlock>& blocks, std::size_t rows, TextAs text) {
    std::vector<char> out(layout.size * rows, 0);
    for (std::size_t c = 0; c < blocks.size(); ++c) {
        const Member& m = layout.members[c];
        const auto* texts = std::get_if<std::vector<std::string>>(&blocks[c].values);
        for (std::size_t r = 0; r < rows; ++r) {
            const std::size_t begin = blocks[c].offsets[r];
            const std::size_t n = std::min(m.count, blocks[c].offsets[r + 1] - begin);
            char* at = out.data() + r * layout.size + m.offset;
            for (std::size_t k = 0; k < n; ++k, at += m.size) {
                if (texts) putText(at, (*texts)[begin + k], text);
                else putNumber(at, m.type, blocks[c], begin + k);
            }
        }
    }
    return out;
}

Id hdf5Member(const Member& m, const Column& c) {
    const std::string what = "describing column " + c.name;
    Id type;
    if (m.type == "bool") {
        type = boolType();
    } else if (m.type == "string") {
        type = checked(H5Tcopy(H5T_C_S1), H5Tclose, what);
        checked(H5Tset_size(type.get(), m.size), what);
        checked(H5Tset_strpad(type.get(), H5T_STR_NULLPAD), what);
        checked(H5Tset_cset(type.get(), H5T_CSET_UTF8), what);
    } else if (m.type.starts_with("complex")) {   // as h5py has it
        const hid_t part = m.size == 8 ? H5T_NATIVE_FLOAT : H5T_NATIVE_DOUBLE;
        type = checked(H5Tcreate(H5T_COMPOUND, m.size), H5Tclose, what);
        checked(H5Tinsert(type.get(), "r", 0, part), what);
        checked(H5Tinsert(type.get(), "i", m.size / 2, part), what);
    } else {
        const hid_t native = m.type == "int8"      ? H5T_NATIVE_INT8
                             : m.type == "uint8"   ? H5T_NATIVE_UINT8
                             : m.type == "int16"   ? H5T_NATIVE_INT16
                             : m.type == "uint16"  ? H5T_NATIVE_UINT16
                             : m.type == "int32"   ? H5T_NATIVE_INT32
                             : m.type == "uint32"  ? H5T_NATIVE_UINT32
                             : m.type == "int64"   ? H5T_NATIVE_INT64
                             : m.type == "uint64"  ? H5T_NATIVE_UINT64
                             : m.type == "float32" ? H5T_NATIVE_FLOAT
                                                   : H5T_NATIVE_DOUBLE;
        type = checked(H5Tcopy(native), H5Tclose, what);
    }
    if (c.single()) return type;
    std::vector<hsize_t> shape(c.info.cellShape.rbegin(), c.info.cellShape.rend());
    return checked(H5Tarray_create2(type.get(), static_cast<unsigned>(shape.size()), shape.data()), H5Tclose, what);
}

void writeHdf5(const std::string& path, const std::vector<Table>& tables, Progress& progress) {
    const QuietErrors quiet;
    Id access = checked(H5Pcreate(H5P_FILE_ACCESS), H5Pclose, "creating " + path);
#if H5_VERSION_GE(1, 10, 2)
    checked(H5Pset_libver_bounds(access.get(), H5F_LIBVER_V18, H5F_LIBVER_LATEST), "creating " + path);
#endif
    Id file = checked(H5Fcreate(path.c_str(), H5F_ACC_TRUNC, H5P_DEFAULT, access.get()), H5Fclose, "creating " + path);
    Id links = checked(H5Pcreate(H5P_LINK_CREATE), H5Pclose, "creating " + path);
    checked(H5Pset_create_intermediate_group(links.get(), 1), "creating " + path);
    std::set<std::string> used;
    for (const Table& t : tables) {
        const std::string name = datasetName(t.entry->name, used, "table");
        const RowLayout layout = layoutOf(t, TextAs::Utf8);
        Id type = checked(H5Tcreate(H5T_COMPOUND, layout.size), H5Tclose, "describing " + name);
        for (std::size_t c = 0; c < t.columns.size(); ++c)
            checked(H5Tinsert(type.get(), t.columns[c].name.c_str(), layout.members[c].offset,
                              hdf5Member(layout.members[c], t.columns[c]).get()),
                    "describing column " + t.columns[c].name);
        const hsize_t rows = t.rows;
        Id space = checked(H5Screate_simple(1, &rows, nullptr), H5Sclose, "creating " + name);
        Id dataset = checked(H5Dcreate2(file.get(), name.c_str(), type.get(), space.get(), links.get(), H5P_DEFAULT, H5P_DEFAULT),
                             H5Dclose, "creating " + name);
        eachBlock(t, progress, [&](const std::vector<ColumnBlock>& blocks, std::uint64_t first, std::size_t n) {
            const std::vector<char> data = packRows(layout, blocks, n, TextAs::Utf8);
            const hsize_t start = first, count = n;
            checked(H5Sselect_hyperslab(space.get(), H5S_SELECT_SET, &start, nullptr, &count, nullptr), "writing " + name);
            Id memory = checked(H5Screate_simple(1, &count, nullptr), H5Sclose, "writing " + name);
            checked(H5Dwrite(dataset.get(), type.get(), memory.get(), space.get(), H5P_DEFAULT, data.data()), "writing " + name);
        });
        for (std::size_t c = 0; c < t.columns.size(); ++c)   // named after PyTables' FIELD_n_NAME
            if (!t.columns[c].info.unit.empty())
                detail::writeText(dataset.get(), "FIELD_" + std::to_string(c) + "_UNITS", t.columns[c].info.unit);
        writeAttributes(dataset.get(), t.entry->notes);
    }
    checked(H5Fflush(file.get(), H5F_SCOPE_GLOBAL), "writing " + path);
}

/// A Python string literal.
std::string pythonText(const std::string& text) {
    std::string out = "'";
    for (const char c : text) {
        if (c == '\'' || c == '\\') out += '\\';
        out += static_cast<unsigned char>(c) < 0x20 ? ' ' : c;
    }
    return out + "'";
}

void writeNpy(const std::string& path, const Table& t, Progress& progress) {
    const RowLayout layout = layoutOf(t, TextAs::Utf32);
    const std::string order = std::endian::native == std::endian::little ? "<" : ">";
    const auto descr = [&](const Member& m) -> std::string {
        if (m.type == "string") return "'" + order + "U" + std::to_string(m.size / 4) + "'";
        const char kind = m.type == "bool" ? 'b' : m.type[0] == 'i' ? 'i' : m.type[0] == 'u' ? 'u' : m.type[0] == 'f' ? 'f' : 'c';
        return "'" + (m.size == 1 ? "|" : order) + kind + std::to_string(m.size) + "'";
    };
    const auto cell = [&](const Column& c) {   // its shape, slowest first, with a comma after each
        std::string out;
        if (!c.single())
            for (std::size_t a = c.info.cellShape.size(); a-- > 0;) out += std::to_string(c.info.cellShape[a]) + ", ";
        return out;
    };
    std::string dtype, shape = std::to_string(t.rows) + ", ";
    bool unicode = false;
    if (t.columns.size() == 1) {
        dtype = descr(layout.members.front());
        shape += cell(t.columns.front());
    } else {
        dtype = "[";
        for (std::size_t c = 0; c < t.columns.size(); ++c) {
            const std::string& name = t.columns[c].name;
            unicode = unicode || std::any_of(name.begin(), name.end(), [](char x) { return static_cast<unsigned char>(x) > 126; });
            const std::string axes = cell(t.columns[c]);
            dtype += (c ? ", (" : "(") + pythonText(name) + ", " + descr(layout.members[c]) +
                     (axes.empty() ? "" : ", (" + axes + ")") + ")";
        }
        dtype += "]";
    }
    std::string header = "{'descr': " + dtype + ", 'fortran_order': False, 'shape': (" + shape + "), }";
    const char version = unicode ? 3 : header.size() < 65000 ? 1 : 2;
    const std::size_t before = version == 1 ? 10 : 12;
    header.append(63 - (before + header.size()) % 64, ' ');
    header += '\n';
    std::ofstream out(path, std::ios::binary);
    if (!out) throw Failure("cannot write " + path);
    out << "\x93NUMPY" << version << '\0';
    for (std::size_t i = 0; i < before - 8; ++i) out << static_cast<char>((header.size() >> (8 * i)) & 0xFFU);
    out << header;
    eachBlock(t, progress, [&](const std::vector<ColumnBlock>& blocks, std::uint64_t, std::size_t rows) {
        const std::vector<char> data = packRows(layout, blocks, rows, TextAs::Utf32);
        out.write(data.data(), static_cast<std::streamsize>(data.size()));
        if (!out) throw Failure("cannot write " + path);
    });
    out.close();
    if (!out) throw Failure("cannot write " + path);
}

} // namespace

const std::vector<TableFormat>& tableFormats() {
    static const std::vector<TableFormat> formats{
        {"csv", "CSV", {"csv"}, false, true},
        {"tsv", "Tab-separated text", {"tsv", "txt"}, false, true},
        {"ecsv", "ECSV (astropy)", {"ecsv"}, false, true},
        {"fits", "FITS table", {"fits", "fit", "fts"}, true, true},
        {"hdf5", "HDF5", {"h5", "hdf5"}, true, true},
        {"npy", "NumPy", {"npy"}, false, false},
    };
    return formats;
}

const TableFormat* findTableFormat(const std::string& id) {
    for (const TableFormat& f : tableFormats())
        if (f.id == id) return &f;
    return nullptr;
}

std::optional<std::string> whyNotSaved(const TableColumn& column, const TableFormat& format) {
    if (column.type == ColumnType::Other) return "column " + column.name + " (" + column.typeName + ") cannot be read";
    if (!column.variableLength && column.cellSize() == 0) return "column " + column.name + " has no values in its cells";
    if (column.variableLength && column.type != ColumnType::String && (format.id == "hdf5" || format.id == "npy"))
        return "the cells of column " + column.name + " differ in length, which cannot be saved as " + format.name;
    if (format.id == "ecsv" && column.type == ColumnType::Complex && !column.isScalar())
        return "column " + column.name + " has several complex numbers in a cell, which ECSV cannot hold";
    return std::nullopt;
}

bool writeTables(const std::string& path, const TableFormat& format, const std::vector<TableEntry>& tables,
                 const TableWriteOptions& options) {
    if (tables.empty()) throw InvalidInput("no table to save");
    if (tables.size() > 1 && !format.several) throw InvalidInput(format.name + " holds one table per file");
    std::vector<Table> content;
    double total = 0.0;
    for (const TableEntry& entry : tables) {
        content.push_back(tableOf(entry, format));
        total += workFor(content.back());
    }
    Progress progress(options, total);
    try {
        for (Table& t : content) {
            look(t, progress);
            for (const Column& c : t.columns)
                if (c.varying() && c.info.type == ColumnType::String && !isText(format))
                    throw InvalidInput("the cells of column " + c.name + " hold differing numbers of texts, which cannot be saved as " +
                                       format.name);
        }
        replaceFile(path, [&](const std::string& partial) {
            if (format.id == "fits") writeFits(partial, content, progress);
            else if (format.id == "hdf5") writeHdf5(partial, content, progress);
            else if (format.id == "npy") writeNpy(partial, content.front(), progress);
            else {
                std::ofstream out(partial, std::ios::binary);
                if (out) writeText(out, content.front(), textStyle(format), options, progress);
                out.close();
                if (!out) throw Failure("cannot write " + path);
            }
        });
    } catch (const Stopped&) {
        return false;
    }
    return true;
}

std::string tableText(const TableEntry& table, const TableFormat& format, const TableWriteOptions& options) {
    if (!isText(format)) throw InvalidInput(format.name + " is not text");
    Table t = tableOf(table, format);
    Progress progress(options, workFor(t));
    look(t, progress);
    std::ostringstream out;
    writeText(out, t, textStyle(format), options, progress);
    return std::move(out).str();
}

} // namespace fv::io
