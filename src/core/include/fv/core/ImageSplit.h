#pragma once
// Splitting one image that holds several outputs of a detector (the
// amplifiers of a CCD, the channels of a CMOS or infrared detector) into an
// image for each (docs/DESIGN.md §12). What says where the outputs are, an
// even grid or a controller's configuration, is the caller's.

#include "fv/core/Frame.h"
#include "fv/core/Geometry.h"
#include "fv/core/Metadata.h"
#include "fv/core/export.h"

#include <diplib.h>

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace fv {

class ImageDocument;

/// One output's block of an image, in the image's pixels (0-based, y up).
struct SplitOutput {
    std::string name = {};
    long long x0 = 0, y0 = 0;
    long long width = 0, height = 0;
    bool flipX = false;   ///< the pixel read first is in the block's last column
    bool flipY = false;   ///< ... in its last row

    /// The block as a FITS section, "[1:64,1:2048]".
    FV_CORE_EXPORT std::string section() const;
    friend bool operator==(const SplitOutput&, const SplitOutput&) = default;
};

/// The way the outputs of a grid are read along one axis.
enum class ReadDirection {
    Unknown,
    Forward,            ///< from the left, or the bottom
    Backward,           ///< from the right, or the top
    Alternate,          ///< forward, backward, forward, ...
    AlternateBackward,  ///< backward, forward, backward, ...
};
FV_CORE_EXPORT const char* readDirectionName(ReadDirection d);   ///< "unknown", "forward", "alternate_backward", ...
FV_CORE_EXPORT std::optional<ReadDirection> readDirectionFromName(const std::string& name);

/// Equal outputs side by side.
struct SplitGrid {
    long long columns = 1, rows = 1;
    ReadDirection x = ReadDirection::Unknown;   ///< along x, by the output's column
    ReadDirection y = ReadDirection::Unknown;   ///< along y, by its row
    bool fastAlongY = false;                    ///< lines run along y (ScanOrder)
    /// Each output's name: {n} counts from 1, along the rows from the
    /// bottom left; {column} and {row} count from 1.
    std::string names = "out{n}";

    /// The scan order of a cut output (cutOutput() starts with the pixel
    /// read first), if both directions are known.
    std::optional<ScanOrder> scan() const {
        if (x == ReadDirection::Unknown || y == ReadDirection::Unknown) return std::nullopt;
        return ScanOrder{false, false, fastAlongY};
    }
    friend bool operator==(const SplitGrid&, const SplitGrid&) = default;
};
/// The grid's outputs in an image of width × height pixels. Throws
/// InvalidInput if it does not divide evenly.
FV_CORE_EXPORT std::vector<SplitOutput> splitGrid(const SplitGrid& grid, std::size_t width, std::size_t height);

/// The header of a cut output: outputHeader() and outputWorld() of the
/// image's, plus OUTNAME, OUTBLOCK, OUTFLIPX, OUTFLIPY and OUTSRC (the
/// image it was cut from, `source`).
FV_CORE_EXPORT Metadata outputMetadata(const Metadata& header, const SplitOutput& output, const std::string& source);

/// The output's pixels as an image of its own, in the order they were read:
/// (0, 0) was read first. Of one plane, or all of them (a third dimension).
/// The type stays the image's, except that
/// - with `divideBy` the values are divided by it, as float32;
/// - an integer image with a blank value becomes floating point, with NaN
///   there.
/// Throws InvalidInput if the block is not inside the image, Failure for a
/// pixel type without order (complex).
FV_CORE_EXPORT dip::Image cutOutput(const ImageDocument& source, const SplitOutput& output,
                                    std::optional<std::size_t> plane = std::nullopt,
                                    std::optional<double> divideBy = std::nullopt);

/// The cut image's pixels -> the whole image's: where they were, mirrored
/// as they were; or with `readoutOrder` not mirrored, in the same block, so
/// that every output starts at its block's lower left.
FV_CORE_EXPORT Affine2D outputPlacement(const SplitOutput& output, bool readoutOrder);

/// The image's header for one output: without what describes the whole
/// image, its sections, size and world coordinates.
FV_CORE_EXPORT Metadata outputHeader(const Metadata& header);

/// The world coordinate keywords of `header` for the cut image's pixels:
/// the same position on the sky for the same pixel. Empty if there are
/// none, or they cannot be carried over (lookup-table distortions; for a
/// mirrored output also SIP distortions and CROTAn).
FV_CORE_EXPORT std::vector<MetadataRecord> outputWorld(const Metadata& header, const SplitOutput& output);

/// The outputs of a layer that holds its pixels, as layers in the same
/// place (or with `readoutOrder` as outputPlacement() puts them): cut with
/// cutOutput(), named after the output and, unless `prefix` is empty,
/// "<prefix> <output>". Their headers are outputHeader() and outputWorld()
/// plus OUTNAME, OUTBLOCK, OUTFLIPX, OUTFLIPY and OUTSRC, which say where
/// they came from; `scan` is their scan order. The layer's crop is cut up
/// with it, leaving out outputs that show nothing. Throws as splitGrid()
/// and cutOutput() do.
FV_CORE_EXPORT std::vector<Layer> splitLayer(const Layer& layer, const SplitGrid& grid, const std::string& prefix = {},
                                             bool readoutOrder = false);

} // namespace fv
