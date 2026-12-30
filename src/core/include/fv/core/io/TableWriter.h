#pragma once
// Writing tables (fv::TableReader) as CSV, tab-separated text, ECSV, FITS
// binary tables, HDF5 and NumPy .npy: what File > Export > Data... and the
// panels' Export... buttons save (docs/DESIGN.md §12).

#include "fv/core/Metadata.h"
#include "fv/core/Table.h"
#include "fv/core/export.h"

#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace fv::io {

/// A format writeTables() writes.
struct FV_CORE_EXPORT TableFormat {
    std::string id;                     ///< "csv", "tsv", "ecsv", "fits", "hdf5", "npy"
    std::string name;                   ///< for the user, e.g. "FITS table"
    std::vector<std::string> endings;   ///< without the dot, the usual one first
    bool several = false;               ///< one file can hold several tables
    bool notes = true;                  ///< there is a place for TableEntry::notes
};

FV_CORE_EXPORT const std::vector<TableFormat>& tableFormats();
/// The format `id`; null if there is none.
FV_CORE_EXPORT const TableFormat* findTableFormat(const std::string& id);

/// Why `format` cannot hold `column`, for the user; nullopt if it can.
FV_CORE_EXPORT std::optional<std::string> whyNotSaved(const TableColumn& column, const TableFormat& format);

/// One table to write.
struct FV_CORE_EXPORT TableEntry {
    std::string name;                     ///< EXTNAME, or the HDF5 dataset
    std::shared_ptr<TableReader> table;
    std::vector<std::size_t> columns;     ///< of the table, in this order; empty: all
    Metadata notes;                       ///< what is known of the whole table, e.g. the image it is from
    bool unitsInNames = false;            ///< CSV and TSV: "distance [px]" rather than "distance"
};

struct TableWriteOptions {
    /// CSV and TSV: the notes as lines "# key: value" before the names.
    bool notesInText = false;
    /// Called now and then with how much is done, 0 to 1; false stops.
    std::function<bool(double done)> progress;
};

/// Writes a new file, replacing an existing one only once it is complete.
/// Numbers keep every digit, and their type where the format has one. A
/// missing value is an empty field, FITS's TNULL, or NaN: in HDF5 and .npy a
/// column of whole numbers that lacks some becomes one of doubles. HDF5 and
/// .npy hold a table as a structured array, .npy a single column as a plain
/// one. Reads the tables on the calling thread. Returns false if `progress`
/// stopped it. Throws InvalidInput if there is nothing to write, a column
/// the format cannot hold, or several tables for one that holds one;
/// Failure (FitsError, Hdf5Error) if writing fails, or what a table throws.
FV_CORE_EXPORT bool writeTables(const std::string& path, const TableFormat& format, const std::vector<TableEntry>& tables,
                                const TableWriteOptions& options = {});

/// A table as writeTables() would write it as CSV or, for the clipboard,
/// TSV. Throws as it does.
FV_CORE_EXPORT std::string tableText(const TableEntry& table, const TableFormat& format, const TableWriteOptions& options = {});

} // namespace fv::io
