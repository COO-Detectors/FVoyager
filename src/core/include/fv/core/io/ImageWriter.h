#pragma once
// Saving images as FITS and HDF5 (docs/DESIGN.md §12, "Writing"): the pixels
// as they are held, in their own type, with the header they came with less
// what no longer holds. The readers never write; files are written beside
// their name and renamed when complete, so a failed save leaves nothing and
// an existing file as it was.

#include "fv/core/Frame.h"
#include "fv/core/Metadata.h"
#include "fv/core/export.h"

#include <diplib.h>

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace fv::io {

struct FV_CORE_EXPORT ImagePixels {
    dip::Image image;              ///< x first, row 0 at the bottom
    std::optional<double> blank;   ///< the value that marks no data
};

/// One image of a file to write.
struct FV_CORE_EXPORT ImageEntry {
    std::string name;       ///< EXTNAME, or the dataset's path
    Metadata header;        ///< without what describes the pixels' storage
    std::function<ImagePixels()> read;   ///< called once, when its turn comes
};

struct FV_CORE_EXPORT ImageFileContent {
    std::vector<ImageEntry> images;
    Metadata header;   ///< of the file: the primary header, or the root's attributes
    std::vector<std::string> sources;   ///< the files the images were read from: never written over
};

struct ImageWriteOptions {
    /// Only the pixels shown of a layer (its crop); else the whole image.
    bool shownOnly = true;
};

/// The visible layers of `frame`, to be written. Each is saved in the
/// orientation of its file: turns and placement on the canvas are not
/// applied. Cut out, its header loses the sections (DATASEC, ...) and its
/// world coordinates move with the pixels. HISTORY says what was done.
/// Throws InvalidInput if a layer's pixels are still being read or on a
/// server, or none is visible.
FV_CORE_EXPORT ImageFileContent imagesToWrite(const Frame& frame, const ImageWriteOptions& options = {});

/// Endings writeImages() takes, without the dot: "fits", "fit", "fts",
/// "h5", "hdf5".
FV_CORE_EXPORT const std::vector<std::string>& imageFileEndings();

/// Writes a new file in the format its ending names, replacing an existing
/// one. FITS: one image in the primary HDU, several as extensions after an
/// empty one. HDF5: a dataset each, the header as its attributes. Throws
/// InvalidInput for another ending, a type FITS cannot hold (complex) or a
/// `path` that is one of the sources; FitsError or Hdf5Error if writing fails.
FV_CORE_EXPORT void writeImages(const std::string& path, const ImageFileContent& content);

} // namespace fv::io
