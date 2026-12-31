#pragma once
// The formats that can be opened, and who reads what
// (docs/notes/format-plugins-design.md). io::openDataSource() asks the
// registry; so do the Open dialog and fileStem(), for the extensions.

#include "fv/core/export.h"
#include "fv/core/io/DataSource.h"

#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace fv::io {

/// What a format may look at to tell whether a file is its own.
struct FV_CORE_EXPORT Probe {
    std::string path;        ///< or an address
    bool isFolder = false;
    std::string start;       ///< the first 4 kB; empty for a folder, an address or an unreadable file

    static Probe of(const std::string& path);
    /// True if the path ends in `extension` (".fits.gz"), in any case.
    bool endsWith(const std::string& extension) const;
};

/// How sure a format is that a file is its own.
enum class Match {
    No,
    ByName,      ///< only the name says so
    ByContent,   ///< what is in the file says so, or an ending only this format uses
};

/// A kind of file as the Open dialog lists it.
struct FV_CORE_EXPORT FileType {
    /// In English, e.g. "NumPy arrays"; translated in the context
    /// "fv::io::FileType", if there is a translation.
    std::string title;
    std::vector<std::string> extensions;   ///< lower case, e.g. ".fits", ".fits.gz"
    /// It is a folder that opens as one file (a Zarr array). The extensions
    /// are then endings of its name, if it has any of its own.
    bool folder = false;
};

/// A format that can be opened. Used from several threads at once.
class FV_CORE_EXPORT DataFormat {
public:
    virtual ~DataFormat();

    /// Short name, e.g. "FITS"; no two formats have the same.
    virtual std::string name() const = 0;
    virtual std::vector<FileType> fileTypes() const = 0;
    virtual Match match(const Probe& probe) const = 0;
    /// Opens what match() took. Throws std::runtime_error (or a subclass).
    virtual std::unique_ptr<DataSource> open(const std::string& path) const = 0;

protected:
    DataFormat() = default;
    DataFormat(const DataFormat&) = default;
    DataFormat& operator=(const DataFormat&) = default;
};

/// The formats known: FVoyager's own first, then those added.
class FV_CORE_EXPORT FormatRegistry {
public:
    /// The one io::openDataSource() uses.
    static FormatRegistry& shared();

    /// With the built-in formats.
    FormatRegistry();
    FormatRegistry(const FormatRegistry&) = delete;
    FormatRegistry& operator=(const FormatRegistry&) = delete;

    /// Adds a format. It gets what no built-in format recognises by its
    /// content. Throws InvalidInput if there is one of that name.
    void add(std::shared_ptr<const DataFormat> format);
    /// Takes an added format away again; false if there is none. The
    /// built-in ones stay.
    bool remove(const std::string& name);

    std::vector<std::shared_ptr<const DataFormat>> formats() const;
    /// Every format's fileTypes(), in the order of formats().
    std::vector<FileType> fileTypes() const;

    /// Who reads it: a format that knows the content before one that goes by
    /// the name, among equals the one that comes first. FITS if none does,
    /// as CFITSIO opens more than can be told from the first bytes
    /// (compressed and remote files) and says what is wrong with the rest.
    /// A folder is only shown to formats with a FileType for folders; throws
    /// Failure if none of them takes it.
    std::shared_ptr<const DataFormat> find(const Probe& probe) const;

    /// Whether there is a format that takes folders.
    bool opensFolders() const;
    /// Whether `path` is a file, or a folder that a format takes: something
    /// to open, though that may still fail. False for an address.
    bool canOpen(const std::string& path) const;

private:
    std::shared_ptr<const DataFormat> taker(const Probe& probe) const;   // null: none

    mutable std::mutex mutex_;
    std::vector<std::shared_ptr<const DataFormat>> formats_;   // guarded by `mutex_`
    std::size_t builtIn_ = 0;
    std::shared_ptr<const DataFormat> fallback_;               // FITS
};

} // namespace fv::io
