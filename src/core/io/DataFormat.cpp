#include "fv/core/io/DataFormat.h"

#include "../Text.h"
#include "fv/core/Error.h"
#include "fv/core/io/ArchonRawFile.h"
#include "fv/core/io/FitsFile.h"
#include "fv/core/io/Hdf5File.h"
#include "fv/core/io/MosaicFile.h"
#include "fv/core/io/NpyFile.h"

#include <QtGlobal>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string_view>
#include <utility>

namespace fv::io {

namespace {

constexpr std::size_t kProbeBytes = 4096;

// QT_TRANSLATE_NOOP marks the titles for lupdate; the Open dialog translates them.

/// The ending is FVoyager's own, so it is as good as the content: whatever
/// is in such a file, open() says what is wrong with it.
class MosaicFormat final : public DataFormat {
public:
    std::string name() const override { return "Mosaic"; }
    std::vector<FileType> fileTypes() const override { return {{QT_TRANSLATE_NOOP("fv::io::FileType", "Saved mosaics"), {".fvmosaic"}}}; }
    Match match(const Probe& probe) const override {
        return MosaicDefinition::isDefinition(probe.path) ? Match::ByContent : Match::No;
    }
    std::unique_ptr<DataSource> open(const std::string& path) const override { return MosaicFile::open(path); }
};

class NpyFormat final : public DataFormat {
public:
    std::string name() const override { return "NumPy"; }
    std::vector<FileType> fileTypes() const override { return {{QT_TRANSLATE_NOOP("fv::io::FileType", "NumPy arrays"), {".npy"}}}; }
    Match match(const Probe& probe) const override {
        return probe.start.starts_with("\x93NUMPY") ? Match::ByContent : Match::No;
    }
    std::unique_ptr<DataSource> open(const std::string& path) const override {
        return std::make_unique<NpyFile>(NpyFile::open(path));
    }
};

/// Also MAT v7.3, which is HDF5, and older MAT-files, to say why not.
class Hdf5Format final : public DataFormat {
public:
    std::string name() const override { return "HDF5"; }
    std::vector<FileType> fileTypes() const override {
        return {{QT_TRANSLATE_NOOP("fv::io::FileType", "HDF5 files"), {".h5", ".hdf5", ".he5", ".nxs"}},
                {QT_TRANSLATE_NOOP("fv::io::FileType", "MATLAB v7.3 files"), {".mat"}}};
    }
    Match match(const Probe& probe) const override {
        return probe.start.starts_with("MATLAB") || Hdf5File::isHdf5(probe.path) ? Match::ByContent : Match::No;
    }
    std::unique_ptr<DataSource> open(const std::string& path) const override {
        if (!Hdf5File::isHdf5(path))
            if (const std::string mat = matFileHeaderText(path); !mat.empty())
                throw Hdf5Error("This MAT-file uses MATLAB's older v5/v7 format, which is not HDF5 (\"" + mat +
                                "\"). FVoyager reads MAT-files saved in the -v7.3 format; in MATLAB: "
                                "save('file.mat', 'A', '-v7.3').");
        return std::make_unique<Hdf5File>(Hdf5File::open(path));
    }
};

/// Archon GUI frames have no header, so the name decides; what it says of
/// the size has to be right for the content to count as recognised. Any
/// other .raw file is refused by open(), which says why.
class ArchonFormat final : public DataFormat {
public:
    std::string name() const override { return "Archon"; }
    std::vector<FileType> fileTypes() const override { return {{QT_TRANSLATE_NOOP("fv::io::FileType", "Archon GUI frames"), {".raw"}}}; }
    Match match(const Probe& probe) const override {
        if (!ArchonRawFile::hasRawExtension(probe.path)) return Match::No;
        const std::filesystem::path path(probe.path);
        const auto frame = parseArchonRawName(path.filename().string());
        std::error_code error;
        const std::uintmax_t size = std::filesystem::file_size(path, error);
        if (!frame || error) return Match::ByName;
        const auto pixels = static_cast<std::uintmax_t>(frame->width) * static_cast<std::uintmax_t>(frame->height);
        return size == pixels * 2 || size == pixels * 4 ? Match::ByContent : Match::ByName;
    }
    std::unique_ptr<DataSource> open(const std::string& path) const override {
        return std::make_unique<ArchonRawFile>(ArchonRawFile::open(path));
    }
};

class FitsFormat final : public DataFormat {
public:
    std::string name() const override { return "FITS"; }
    std::vector<FileType> fileTypes() const override {
        return {{QT_TRANSLATE_NOOP("fv::io::FileType", "FITS files"), {".fits", ".fit", ".fts", ".fits.gz", ".fit.gz", ".fz", ".fits.fz"}}};
    }
    Match match(const Probe& probe) const override {
        if (probe.start.starts_with("SIMPLE  =")) return Match::ByContent;
        const std::vector<std::string> endings = fileTypes().front().extensions;
        if (std::none_of(endings.begin(), endings.end(), [&](const std::string& e) { return probe.endsWith(e); }))
            return Match::No;
        // Compressed, and named as FITS: as sure as one can be without unpacking it.
        return probe.start.starts_with("\x1f\x8b") ? Match::ByContent : Match::ByName;
    }
    std::unique_ptr<DataSource> open(const std::string& path) const override {
        return std::make_unique<FitsFile>(FitsFile::open(path));
    }
};

} // namespace

Probe Probe::of(const std::string& path) {
    Probe probe{path, false, {}};
    std::error_code error;
    const std::filesystem::file_status status = std::filesystem::status(std::filesystem::path(path), error);
    probe.isFolder = std::filesystem::is_directory(status);
    if (!std::filesystem::is_regular_file(status)) return probe;   // not a pipe either: reading would eat it
    std::ifstream in(path, std::ios::binary);
    probe.start.resize(kProbeBytes);
    in.read(probe.start.data(), static_cast<std::streamsize>(probe.start.size()));
    probe.start.resize(static_cast<std::size_t>(in.gcount()));
    return probe;
}

bool Probe::endsWith(const std::string& extension) const {
    return fv::detail::lower(path).ends_with(fv::detail::lower(extension));
}

DataFormat::~DataFormat() = default;

FormatRegistry& FormatRegistry::shared() {
    static FormatRegistry* registry = new FormatRegistry;   // never destroyed: readers may run at exit
    return *registry;
}

FormatRegistry::FormatRegistry() {
    fallback_ = std::make_shared<FitsFormat>();
    // Mosaics first: they go by the ending alone, whatever the file starts with.
    formats_ = {std::make_shared<MosaicFormat>(), fallback_, std::make_shared<Hdf5Format>(),
                std::make_shared<NpyFormat>(), std::make_shared<ArchonFormat>()};
    builtIn_ = formats_.size();
}

void FormatRegistry::add(std::shared_ptr<const DataFormat> format) {
    if (!format) throw InvalidInput("no format to add");
    const std::string name = format->name();
    const std::lock_guard<std::mutex> guard(mutex_);
    if (std::any_of(formats_.begin(), formats_.end(), [&](const auto& f) { return f->name() == name; }))
        throw InvalidInput("there is a format named " + name + " already");
    formats_.push_back(std::move(format));
}

bool FormatRegistry::remove(const std::string& name) {
    const std::lock_guard<std::mutex> guard(mutex_);
    const auto added = formats_.begin() + static_cast<std::ptrdiff_t>(builtIn_);
    const auto it = std::find_if(added, formats_.end(), [&](const auto& f) { return f->name() == name; });
    if (it == formats_.end()) return false;
    formats_.erase(it);
    return true;
}

std::vector<std::shared_ptr<const DataFormat>> FormatRegistry::formats() const {
    const std::lock_guard<std::mutex> guard(mutex_);
    return formats_;
}

std::vector<FileType> FormatRegistry::fileTypes() const {
    std::vector<FileType> out;
    for (const auto& format : formats())
        for (FileType& type : format->fileTypes()) out.push_back(std::move(type));
    return out;
}

namespace {
bool takesFolders(const DataFormat& format) {
    const std::vector<FileType> types = format.fileTypes();
    return std::any_of(types.begin(), types.end(), [](const FileType& t) { return t.folder; });
}
} // namespace

std::shared_ptr<const DataFormat> FormatRegistry::taker(const Probe& probe) const {
    const std::vector<std::shared_ptr<const DataFormat>> all = formats();   // match() may take a while: not locked
    std::shared_ptr<const DataFormat> byName;
    for (const auto& format : all) {
        if (probe.isFolder && !takesFolders(*format)) continue;
        const Match match = format->match(probe);
        if (match == Match::ByContent) return format;
        if (match == Match::ByName && !byName) byName = format;
    }
    return byName;
}

std::shared_ptr<const DataFormat> FormatRegistry::find(const Probe& probe) const {
    if (auto format = taker(probe)) return format;
    if (probe.isFolder) throw Failure(probe.path + " is a folder, and no format here takes it");
    return fallback_;
}

bool FormatRegistry::opensFolders() const {
    const auto all = formats();
    return std::any_of(all.begin(), all.end(), [](const auto& f) { return takesFolders(*f); });
}

bool FormatRegistry::canOpen(const std::string& path) const {
    std::error_code error;
    const std::filesystem::file_status status = std::filesystem::status(std::filesystem::path(path), error);
    if (std::filesystem::is_regular_file(status)) return true;
    return std::filesystem::is_directory(status) && taker(Probe{path, true, {}}) != nullptr;
}

} // namespace fv::io
