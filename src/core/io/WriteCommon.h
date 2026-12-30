#pragma once
// What the writers of images and tables share (private to fvcore): headers
// as FITS keywords and HDF5 attributes, and replacing a file in one go.

#include "Hdf5Common.h"

#include "fv/core/Metadata.h"

#include <fitsio.h>

#include <functional>
#include <set>
#include <string>

namespace fv::io::detail {

/// COMMENT, HISTORY and cards without a keyword.
bool isCommentary(const std::string& key);

/// For FITS headers and tables: other characters become '?'.
std::string ascii(const std::string& text);

/// Appends a header record; one FITS does not take becomes a COMMENT.
void writeRecord(fitsfile* f, const MetadataRecord& r);

/// h5py's booleans.
Id boolType();
void writeAttribute(hid_t object, const std::string& name, hid_t type, hid_t memory, const void* value);
void writeText(hid_t object, const std::string& name, const std::string& text);
/// The header as attributes: numbers and logical values as such, COMMENT
/// and HISTORY as one text each. The first of several with one name.
void writeAttributes(hid_t object, const Metadata& header);

/// The dataset for something called `name`: an HDF5 path stays one, other
/// names go into the root; `otherwise` if there is none. No two alike.
std::string datasetName(std::string name, std::set<std::string>& used, const std::string& otherwise);

/// `write` makes the file `partial` beside `path`, which then takes the
/// place of `path`. If it throws, an existing file stays as it was. Throws
/// InvalidInput if the folder does not exist, Failure if it cannot be put there.
void replaceFile(const std::string& path, const std::function<void(const std::string& partial)>& write);

} // namespace fv::io::detail
