#pragma once
// Saved mosaics (docs/DESIGN.md §3, "Saved mosaics"): a small JSON file,
// .fvmosaic, that lists the images of a mosaic, the files they are in and
// where each goes. It is read as a data source whose entries are the
// layers, so whatever opens files opens it: the viewer, servers, Python.
//
//   {"format": "fvoyager-mosaic", "version": 1,
//    "layers": [{"file": "a.fits", "entry": "AMPA", "to_frame": [1, 0, 0, 0, 1, 0]},
//               {"file": "a.fits", "entry": "AMPB", "to_frame": [-1, 0, 4095, 0, 1, 0]}]}

#include "fv/core/Frame.h"
#include "fv/core/Geometry.h"
#include "fv/core/ImageSplit.h"
#include "fv/core/Layout.h"
#include "fv/core/World.h"
#include "fv/core/export.h"
#include "fv/core/io/DataSource.h"

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace fv::io {

/// One image of a saved mosaic. Everything but `path` may be left out.
struct MosaicLayer {
    std::string path = {};    ///< absolute (in the file: relative to its folder if in or below it)
    int hdu = -1;             ///< the entry's index; used if `entry` is empty. Neither: the default image
    std::string entry = {};   ///< the entry's name (EXTNAME, HDF5 path)
    /// This output of the image only (an instrument profile split it).
    std::optional<SplitOutput> output = std::nullopt;
    std::string name = {};    ///< the layer's; empty: from the entry
    std::string label = {};   ///< Layer::label
    Affine2D toFrame = {};
    std::optional<PixelRect> crop = std::nullopt;   ///< the pixels shown
    bool visible = true;
    std::optional<ScanOrder> scan = std::nullopt;
    std::optional<CcdSections> ccd = std::nullopt;
    std::vector<std::string> ignoredSections = {};
    std::string values = {};  ///< an expression for the values, x being the one in the file; empty: as stored
    friend bool operator==(const MosaicLayer&, const MosaicLayer&) = default;
};

/// What a .fvmosaic file says.
struct FV_CORE_EXPORT MosaicDefinition {
    std::vector<MosaicLayer> layers;
    std::string layout = {};                          ///< Frame::layoutName(); empty: "saved"
    std::optional<LinearWorld> world = std::nullopt;  ///< frame -> world coordinates, if not the headers'
    bool useHeaderWorld = true;                       ///< WorldSettings::useHeader

    /// Whether `path` names one, by its extension (case ignored).
    static bool isDefinition(const std::string& path);
    /// Reads one, without looking at the files it names. Throws Failure,
    /// saying what is wrong and with which layer.
    static MosaicDefinition read(const std::string& path);
    /// Writes one, replacing the file. Throws Failure.
    void write(const std::string& path) const;
    /// `frame` as it is: placement, crops, hidden layers, labels, values.
    /// Layers from another saved mosaic refer to its files. Throws
    /// InvalidInput if a layer does not come from a file here.
    static MosaicDefinition of(const Frame& frame, const WorldSettings& world = {});

    friend bool operator==(const MosaicDefinition&, const MosaicDefinition&) = default;
};

/// A saved mosaic as a data source: entry i is its layer i. The files it
/// names are read through FileCache::shared(). fv::loadFile() places the
/// entries as saved; read one by one they are plain images.
class FV_CORE_EXPORT MosaicFile final : public DataSource {
public:
    /// Opens it and looks up each layer's image. Throws Failure if a file
    /// or an entry is missing.
    static std::unique_ptr<MosaicFile> open(const std::string& path);

    const std::string& path() const override { return path_; }
    std::string formatName() const override { return "FVoyager mosaic"; }
    const std::vector<DataSourceEntry>& hdus() const override { return entries_; }
    Metadata readHeader(int hdu) override;
    std::shared_ptr<ImageDocument> readImage(int hdu) override;
    bool canReadRegion(int hdu) const override;
    void readRegion(int hdu, std::size_t plane, std::size_t x0, std::size_t y0, std::size_t w, std::size_t h,
                    std::size_t step, float* out) override;
    std::size_t partsAbove(int hdu) const override;
    std::vector<std::string> otherFiles() const override;

    const MosaicDefinition& definition() const { return definition_; }
    /// The layers' places, for all of its entries in order.
    std::shared_ptr<ILayoutProvider> layout() const;

private:
    MosaicFile() = default;
    const MosaicLayer& layerAt(int hdu) const;
    Metadata headerOf(int hdu, const Metadata& stored) const;

    std::string path_;
    MosaicDefinition definition_;             ///< with every layer's `hdu` and `name` filled in
    std::vector<DataSourceEntry> entries_;
    std::vector<char> inParts_;               ///< canReadRegion()
    /// The image last cut into outputs, while more of them are to come.
    std::shared_ptr<ImageDocument> whole_;
    int wholeOf_ = -1;                        ///< a layer it was read for
};

} // namespace fv::io
