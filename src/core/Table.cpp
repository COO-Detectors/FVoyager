#include "fv/core/Table.h"

#include "Text.h"
#include "fv/core/Error.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <limits>
#include <sstream>
#include <stdexcept>

namespace fv {

std::size_t TableColumn::cellSize() const {
    std::size_t n = 1;
    for (std::size_t d : cellShape) n *= d;
    return n;
}

double ColumnBlock::number(std::size_t element) const {
    constexpr double nan = std::numeric_limits<double>::quiet_NaN();
    if (isNull(element)) return nan;
    return std::visit(
        [&](const auto& v) -> double {
            using T = typename std::decay_t<decltype(v)>::value_type;
            if (element >= v.size()) return nan;
            if constexpr (std::is_same_v<T, std::string>) return nan;
            else if constexpr (std::is_same_v<T, std::complex<double>>) return std::abs(v[element]);
            else return static_cast<double>(v[element]);
        },
        values);
}

TableReader::~TableReader() = default;

std::optional<std::size_t> TableReader::findColumn(const std::string& name) const {
    const auto& cols = columns();
    for (std::size_t i = 0; i < cols.size(); ++i)
        if (cols[i].name == name) return i;
    const std::string wanted = detail::lower(name);
    for (std::size_t i = 0; i < cols.size(); ++i)
        if (detail::lower(cols[i].name) == wanted) return i;
    return std::nullopt;
}

// --- MemoryTable -------------------------------------------------------------------

MemoryTable::MemoryTable(std::string title, int firstRowNumber)
    : title_(std::move(title)), firstRowNumber_(firstRowNumber) {}

void MemoryTable::addColumn(std::string name, ColumnValues values, std::string unit, std::string description) {
    constexpr ColumnType kTypes[] = {ColumnType::Int, ColumnType::UInt, ColumnType::Float, ColumnType::Complex,
                                     ColumnType::String};
    TableColumn column;
    column.name = std::move(name);
    column.unit = std::move(unit);
    column.description = std::move(description);
    column.type = kTypes[values.index()];
    addColumn(std::move(column), std::move(values));
}

void MemoryTable::addColumn(TableColumn column, ColumnValues values, std::vector<bool> null) {
    const std::string what = "table column '" + column.name + "': ";
    if (column.name.empty()) throw InvalidInput("a table column needs a name");
    for (const TableColumn& c : columns_)
        if (c.name == column.name) throw InvalidInput(what + "the table already has one of that name");
    if (column.type == ColumnType::Other || column.variableLength)
        throw InvalidInput(what + "unreadable and variable-length columns cannot be held");

    struct Kind {
        std::size_t values;     // index in ColumnValues
        const char* typeName;
    };
    const Kind kind = [&]() -> Kind {
        switch (column.type) {
        case ColumnType::Bool: return {0, "bool"};
        case ColumnType::Int: return {0, "int64"};
        case ColumnType::UInt: return {1, "uint64"};
        case ColumnType::Float: return {2, "float64"};
        case ColumnType::Complex: return {3, "complex128"};
        default: return {4, "string"};
        }
    }();
    if (values.index() != kind.values) throw InvalidInput(what + "its values are not of its type");
    const std::size_t size = std::visit([](const auto& v) { return v.size(); }, values);
    const std::size_t cell = column.cellSize();
    if (cell == 0 || size % cell != 0) throw InvalidInput(what + "its values do not fill whole rows");
    if (!columns_.empty() && size / cell != rows_)
        throw InvalidInput(what + std::to_string(size / cell) + " rows, but the table has " + std::to_string(rows_));
    if (!null.empty() && null.size() != size) throw InvalidInput(what + "'null' must have one entry per value");

    if (column.typeName.empty()) column.typeName = kind.typeName;
    rows_ = size / cell;
    columns_.push_back(std::move(column));
    data_.push_back({std::move(values), std::move(null)});
}

void MemoryTable::addNumbers(std::string name, const std::vector<std::optional<double>>& values, std::string unit) {
    TableColumn column;
    column.name = std::move(name);
    column.unit = std::move(unit);
    std::vector<double> numbers;
    std::vector<bool> null;
    for (const std::optional<double>& v : values) {
        numbers.push_back(v.value_or(std::numeric_limits<double>::quiet_NaN()));
        null.push_back(!v);
    }
    addColumn(std::move(column), std::move(numbers), std::move(null));
}

ColumnBlock MemoryTable::read(std::size_t column, std::uint64_t first, std::uint64_t count) {
    if (column >= columns_.size()) throw InvalidInput("no column " + std::to_string(column));
    first = std::min(first, rows_);
    count = std::min(count, rows_ - first);
    const Data& data = data_[column];
    const std::size_t cell = columns_[column].cellSize();
    const auto begin = static_cast<std::ptrdiff_t>(first * cell);
    const auto end = static_cast<std::ptrdiff_t>((first + count) * cell);
    ColumnBlock block;
    block.firstRow = first;
    block.values = std::visit(
        [&](const auto& v) -> ColumnValues { return std::decay_t<decltype(v)>(v.begin() + begin, v.begin() + end); },
        data.values);
    if (!data.null.empty()) block.null.assign(data.null.begin() + begin, data.null.begin() + end);
    block.offsets.reserve(static_cast<std::size_t>(count) + 1);
    for (std::size_t r = 0; r <= count; ++r) block.offsets.push_back(r * cell);
    return block;
}

namespace {

std::string formatDouble(double v, int precision) {
    if (std::isnan(v)) return "nan";
    if (std::isinf(v)) return v > 0 ? "inf" : "-inf";
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out.precision(precision);
    out << v;
    return out.str();
}

std::string formatElement(const TableColumn& column, const ColumnBlock& block, std::size_t element, int precision) {
    if (block.isNull(element)) return "null";
    return std::visit(
        [&](const auto& v) -> std::string {
            using T = typename std::decay_t<decltype(v)>::value_type;
            if (element >= v.size()) return {};
            if constexpr (std::is_same_v<T, std::string>) {
                return v[element];
            } else if constexpr (std::is_same_v<T, std::complex<double>>) {
                const std::complex<double> c = v[element];
                std::string im = formatDouble(c.imag(), precision);
                if (im.front() != '-') im = "+" + im;
                return formatDouble(c.real(), precision) + im + "j";
            } else if constexpr (std::is_same_v<T, double>) {
                return formatDouble(v[element], precision);
            } else {
                if (column.type == ColumnType::Bool) return v[element] ? "T" : "F";
                return std::to_string(v[element]);
            }
        },
        block.values);
}

} // namespace

std::string formatCell(const TableColumn& column, const ColumnBlock& block, std::size_t row, std::size_t maxElements,
                       int precision) {
    if (row + 1 >= block.offsets.size()) return {};
    const std::size_t begin = block.offsets[row], end = block.offsets[row + 1];
    if (column.type == ColumnType::Other) return "(" + column.typeName + ")";
    if (column.isScalar()) return begin < end ? formatElement(column, block, begin, precision) : std::string{};
    // A string column with one string per cell reads as a scalar.
    if (column.type == ColumnType::String && end - begin == 1 && !column.variableLength)
        return formatElement(column, block, begin, precision);

    std::string out = "[";
    const std::size_t n = end - begin;
    const std::size_t shown = maxElements == 0 ? n : std::min(n, maxElements);
    for (std::size_t i = 0; i < shown; ++i) {
        if (i) out += ", ";
        std::string text = formatElement(column, block, begin + i, precision);
        if (column.type == ColumnType::String) text = "'" + text + "'";
        out += text;
    }
    if (shown < n) out += ", …";
    return out + "]";
}

std::vector<double> columnAsDoubles(TableReader& table, std::size_t column) {
    const auto& cols = table.columns();
    if (column >= cols.size()) throw InvalidInput("no column " + std::to_string(column));
    const TableColumn& c = cols[column];
    if (!c.isNumeric() || !c.isScalar())
        throw InvalidInput("column " + c.name + " is not a numeric scalar column");
    std::vector<double> out;
    out.reserve(static_cast<std::size_t>(table.rowCount()));
    constexpr std::uint64_t kBlock = 1 << 20;
    for (std::uint64_t first = 0; first < table.rowCount(); first += kBlock) {
        const ColumnBlock block = table.read(column, first, kBlock);
        for (std::size_t r = 0; r < block.rowCount(); ++r)
            out.push_back(block.offsets[r] < block.offsets[r + 1] ? block.number(block.offsets[r])
                                                                   : std::numeric_limits<double>::quiet_NaN());
    }
    return out;
}

const char* columnTypeName(ColumnType type) {
    switch (type) {
    case ColumnType::Bool: return "bool";
    case ColumnType::Int: return "int";
    case ColumnType::UInt: return "uint";
    case ColumnType::Float: return "float";
    case ColumnType::Complex: return "complex";
    case ColumnType::String: return "string";
    case ColumnType::Other: return "other";
    }
    return "other";
}

} // namespace fv
