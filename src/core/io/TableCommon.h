#pragma once
// Internal helpers shared by the table readers. Not installed.

#include "fv/core/Table.h"

#include <complex>
#include <cstdint>
#include <string>
#include <vector>

namespace fv::io::detail {

/// No values yet, in the vector that holds a column of this type.
inline ColumnValues emptyValues(ColumnType type) {
    switch (type) {
    case ColumnType::Bool:
    case ColumnType::Int: return std::vector<std::int64_t>{};
    case ColumnType::UInt: return std::vector<std::uint64_t>{};
    case ColumnType::Float: return std::vector<double>{};
    case ColumnType::Complex: return std::vector<std::complex<double>>{};
    case ColumnType::String:
    case ColumnType::Other: break;
    }
    return std::vector<std::string>{};
}

/// The path's last component, for a table's title.
inline std::string baseName(const std::string& path) { return path.substr(path.find_last_of("/\\") + 1); }

} // namespace fv::io::detail
