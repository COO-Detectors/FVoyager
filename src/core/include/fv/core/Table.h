#pragma once
// Tables (docs/DESIGN.md §3, "Tables"): FITS ASCII and binary tables, HDF5
// compound datasets, ... read column by column and a block of rows at a
// time, so a viewer can page through catalogues of millions of rows without
// loading them. No Qt dependency.

#include "fv/core/export.h"

#include <complex>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace fv {

/// How a column's values are held once read. Integers keep their full
/// 64-bit range; floats are widened to double.
enum class ColumnType {
    Bool,      ///< FITS L and X (bits), HDF5 bool enums; held as Int 0/1
    Int,       ///< signed integers, held as int64
    UInt,      ///< unsigned integers (FITS TZERO conventions too), held as uint64
    Float,     ///< held as double
    Complex,   ///< held as complex<double>
    String,    ///< text, also HDF5 enum names
    Other,     ///< not readable as values (HDF5 references, opaque, ...): typeName only
};

struct FV_CORE_EXPORT TableColumn {
    std::string name;
    std::string unit;          ///< FITS TUNITn; may be empty
    std::string description;   ///< e.g. FITS "TFORM 3E", HDF5 type text; for tooltips
    ColumnType type = ColumnType::Float;
    std::string typeName;      ///< stored type, e.g. "int16", "float32", "string[12]", "bit"
    /// Elements per cell, as a shape (FITS TDIMn order: fastest first). Empty
    /// for scalar cells.
    std::vector<std::size_t> cellShape;
    bool variableLength = false;   ///< FITS P/Q columns: cells differ in length
    std::optional<std::int64_t> nullValue;   ///< FITS TNULLn (integer columns)

    /// Elements in a fixed-size cell (1 for scalars).
    std::size_t cellSize() const;
    bool isNumeric() const { return type != ColumnType::String && type != ColumnType::Other; }
    bool isScalar() const { return cellShape.empty() && !variableLength; }
};

using ColumnValues = std::variant<std::vector<std::int64_t>,   // Bool, Int
                                  std::vector<std::uint64_t>,  // UInt
                                  std::vector<double>,         // Float
                                  std::vector<std::complex<double>>,
                                  std::vector<std::string>>;   // String, Other (empty)

/// Some consecutive rows of one column.
struct FV_CORE_EXPORT ColumnBlock {
    std::uint64_t firstRow = 0;
    ColumnValues values;
    /// rows + 1 entries: the elements of row r (relative to firstRow) are
    /// values[offsets[r] .. offsets[r + 1]).
    std::vector<std::size_t> offsets;
    /// Per element, true where the value is undefined (FITS TNULLn, a
    /// variable-length cell that could not be read). Empty if none is.
    std::vector<bool> null;

    std::size_t rowCount() const { return offsets.empty() ? 0 : offsets.size() - 1; }
    std::size_t elementCount() const { return offsets.empty() ? 0 : offsets.back(); }
    bool isNull(std::size_t element) const { return element < null.size() && null[element]; }
    /// Element as a number: NaN for strings, nulls and Other; the modulus of
    /// complex values.
    double number(std::size_t element) const;
};

/// One table of a file. Readers keep their own file handle, so they stay
/// usable after the DataSource they came from is closed. Not thread-safe.
class FV_CORE_EXPORT TableReader {
public:
    virtual ~TableReader();

    /// e.g. "cat.fits[1] EVENTS", "data.h5:/catalog"
    virtual std::string title() const = 0;
    virtual const std::vector<TableColumn>& columns() const = 0;
    virtual std::uint64_t rowCount() const = 0;
    /// Number shown for the first row: 1 for FITS (as fv and CFITSIO count),
    /// 0 for HDF5 and NumPy. Reading always counts from 0.
    virtual int firstRowNumber() const { return 0; }

    /// Rows [first, first + count) of `column`, clipped to the table. Throws
    /// std::runtime_error (or a reader's subclass) when it cannot.
    virtual ColumnBlock read(std::size_t column, std::uint64_t first, std::uint64_t count) = 0;

    /// Index of the column named `name` (exact, else case-insensitive), or nullopt.
    std::optional<std::size_t> findColumn(const std::string& name) const;

protected:
    TableReader() = default;
    TableReader(const TableReader&) = default;
    TableReader& operator=(const TableReader&) = default;
};

/// A table held in memory: columns made by a program, all with the same number
/// of rows. What a plugin hands to PluginHost::addTable() unless its table is
/// too large to hold.
class FV_CORE_EXPORT MemoryTable final : public TableReader {
public:
    explicit MemoryTable(std::string title, int firstRowNumber = 0);

    /// Adds a column of one value per row; its type is that of the values
    /// (int64, uint64, double, complex<double> or string). Throws
    /// InvalidInput if the name is empty or taken, or the rows do not match
    /// the columns before it.
    void addColumn(std::string name, ColumnValues values, std::string unit = {}, std::string description = {});
    /// Adds a column of any kind but Other and variable-length ones: Bool (as
    /// int64 0/1), or several values per row (cellShape; `values` holds the
    /// rows one after another). `null` marks undefined values: empty, or one
    /// per value. Throws InvalidInput as above, or if they do not fit.
    void addColumn(TableColumn column, ColumnValues values, std::vector<bool> null = {});
    /// Adds a column of numbers (as doubles) of which some rows have none.
    void addNumbers(std::string name, const std::vector<std::optional<double>>& values, std::string unit = {});

    std::string title() const override { return title_; }
    const std::vector<TableColumn>& columns() const override { return columns_; }
    std::uint64_t rowCount() const override { return rows_; }
    int firstRowNumber() const override { return firstRowNumber_; }
    ColumnBlock read(std::size_t column, std::uint64_t first, std::uint64_t count) override;

private:
    struct Data {
        ColumnValues values;
        std::vector<bool> null;
    };
    std::string title_;
    int firstRowNumber_;
    std::uint64_t rows_ = 0;
    std::vector<TableColumn> columns_;
    std::vector<Data> data_;
};

/// Text of one cell: a value, or "[a, b, c, …]" for array cells with at most
/// `maxElements` shown (0: all). Nulls show as "null", floats with up to
/// `precision` significant digits.
FV_CORE_EXPORT std::string formatCell(const TableColumn& column, const ColumnBlock& block, std::size_t row,
                                      std::size_t maxElements = 8, int precision = 10);

/// A whole numeric scalar column as doubles (nulls as NaN); for plotting.
/// Throws std::invalid_argument for string, array or Other columns.
FV_CORE_EXPORT std::vector<double> columnAsDoubles(TableReader& table, std::size_t column);

/// Short name of a ColumnType, e.g. "int", "float", "string".
FV_CORE_EXPORT const char* columnTypeName(ColumnType type);

} // namespace fv
