// Which format takes a file: by content, by name, or FITS as the last
// resort; formats added to the built-in ones, which they cannot replace.

#include "testing.h"

#include "fv/core/Error.h"
#include "fv/core/io/ArchonRawFile.h"
#include "fv/core/io/DataFormat.h"
#include "fv/core/io/FitsFile.h"
#include "fv/core/io/NpyFile.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <memory>
#include <random>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace fv;
using io::FormatRegistry;
using io::Match;
using io::Probe;

namespace {

fs::path tempDir() {
    static const fs::path dir = [] {
        std::random_device rd;
        fs::path d = fs::temp_directory_path() / ("fvoyager-data-format-test-" + std::to_string(rd()));
        fs::create_directories(d);
        return d;
    }();
    return dir;
}

std::string writeFile(const std::string& name, const std::string& data) {
    const fs::path path = tempDir() / name;
    std::ofstream(path, std::ios::binary).write(data.data(), static_cast<std::streamsize>(data.size()));
    return path.string();
}

const std::string kFits = "SIMPLE  =                    T";
const std::string kNpy = "\x93NUMPY";
const std::string kHdf5("\x89HDF\r\n\x1a\n", 8);

std::string nameFor(const FormatRegistry& registry, const std::string& path) {
    return registry.find(Probe::of(path))->name();
}

/// What a lab's reader could look like: files that start with "LAB1", and by
/// name also any .lab file. `greedy`: claims to recognise everything.
class LabFormat final : public io::DataFormat {
public:
    struct Source final : io::DataSource {
        explicit Source(std::string p) : where(std::move(p)) {}
        const std::string& path() const override { return where; }
        std::string formatName() const override { return "Lab"; }
        const std::vector<io::DataSourceEntry>& hdus() const override { return entries; }
        Metadata readHeader(int) override { return {}; }
        std::shared_ptr<ImageDocument> readImage(int) override { throw Failure("no images"); }
        std::string where;
        std::vector<io::DataSourceEntry> entries;
    };

    explicit LabFormat(std::string name = "Lab", bool greedy = false) : name_(std::move(name)), greedy_(greedy) {}
    std::string name() const override { return name_; }
    std::vector<io::FileType> fileTypes() const override { return {{"Lab files", {".lab", ".lab.gz"}}}; }
    Match match(const Probe& probe) const override {
        if (greedy_ || probe.start.starts_with("LAB1")) return Match::ByContent;
        return probe.endsWith(".lab") ? Match::ByName : Match::No;
    }
    std::unique_ptr<io::DataSource> open(const std::string& path) const override {
        return std::make_unique<Source>(path);
    }

private:
    std::string name_;
    bool greedy_;
};

void testProbe() {
    const Probe small = Probe::of(writeFile("Small.FITS.gz", "abc"));
    FV_CHECK(small.start == "abc" && !small.isFolder);
    FV_CHECK(small.endsWith(".fits.gz") && small.endsWith(".GZ") && !small.endsWith(".fits"));
    FV_CHECK(Probe::of(writeFile("large.dat", std::string(10000, 'x'))).start == std::string(4096, 'x'));
    const Probe folder = Probe::of(tempDir().string());
    FV_CHECK(folder.isFolder && folder.start.empty());
    const Probe address = Probe::of("https://example.org/a.fits");
    FV_CHECK(!address.isFolder && address.start.empty() && address.path == "https://example.org/a.fits");
}

void testBuiltIn() {
    const FormatRegistry registry;
    const auto takes = [&](const std::string& name, const std::string& data) {
        return nameFor(registry, writeFile(name, data));
    };
    // By content, whatever the name says.
    FV_CHECK(takes("a.dat", kFits) == "FITS");
    FV_CHECK(takes("b.fits", kNpy) == "NumPy");
    FV_CHECK(takes("c.fits", kHdf5) == "HDF5");
    FV_CHECK(takes("d.mat", std::string(512, ' ') + kHdf5) == "HDF5");   // after a user block
    FV_CHECK(takes("e.mat", "MATLAB 5.0 MAT-file") == "HDF5");           // to be refused with a hint
    FV_CHECK(takes("misnamed.raw", kFits) == "FITS");
    // By name.
    FV_CHECK(takes("f_4x3_1.raw", std::string(24, '\0')) == "Archon");
    FV_CHECK(takes("f_4x3_1.RAW", std::string(23, '\0')) == "Archon");
    FV_CHECK(takes("g.fvmosaic", "{}") == "Mosaic");
    FV_CHECK(takes("h.fvmosaic", "") == "Mosaic" && takes("k.fvmosaic", kFits) == "Mosaic");
    // Nobody's: CFITSIO's, as are files that are not there and addresses.
    FV_CHECK(takes("i.npy", "text") == "FITS");
    FV_CHECK(takes("j.h5", "text") == "FITS");
    FV_CHECK(nameFor(registry, (tempDir() / "missing.h5").string()) == "FITS");
    FV_CHECK(nameFor(registry, "https://example.org/a") == "FITS");
}

void testAdded() {
    FormatRegistry registry;
    const std::string byContent = writeFile("one.dat", "LAB1 data");
    const std::string byName = writeFile("two.lab", "data");
    FV_CHECK(nameFor(registry, byContent) == "FITS");
    registry.add(std::make_shared<LabFormat>());
    FV_CHECK(nameFor(registry, byContent) == "Lab" && nameFor(registry, byName) == "Lab");
    // Its content beats a built-in format that only goes by the name.
    FV_CHECK(nameFor(registry, writeFile("capture.raw", "LAB1 data")) == "Lab");
    FV_CHECK(nameFor(registry, writeFile("other.raw", "data")) == "Archon");

    FV_CHECK_THROWS(registry.add(std::make_shared<LabFormat>()), InvalidInput);
    FV_CHECK_THROWS(registry.add(std::make_shared<LabFormat>("FITS")), InvalidInput);
    FV_CHECK_THROWS(registry.add(nullptr), InvalidInput);

    FV_CHECK(registry.remove("Lab") && !registry.remove("Lab") && !registry.remove("FITS"));
    FV_CHECK(nameFor(registry, byContent) == "FITS");
}

void testBuiltInStay() {
    FormatRegistry registry;
    registry.add(std::make_shared<LabFormat>("Greedy", true));
    const auto takes = [&](const std::string& name, const std::string& data) {
        return nameFor(registry, writeFile(name, data));
    };
    FV_CHECK(takes("a.fits", kFits) == "FITS" && takes("a.fits.gz", "\x1f\x8b...") == "FITS");
    FV_CHECK(takes("a.npy", kNpy) == "NumPy" && takes("a.h5", kHdf5) == "HDF5");
    FV_CHECK(takes("a_4x3_1.raw", std::string(24, '\0')) == "Archon" && takes("a.fvmosaic", "?") == "Mosaic");
    FV_CHECK(takes("a.txt", "text") == "Greedy");
}

/// Folders with a file "lab.txt". Counts the folders it is shown.
class FolderFormat final : public io::DataFormat {
public:
    std::string name() const override { return "LabFolder"; }
    std::vector<io::FileType> fileTypes() const override { return {{"Lab folders", {".labdir"}, true}}; }
    Match match(const Probe& probe) const override {
        return probe.isFolder && fs::exists(fs::path(probe.path) / "lab.txt") ? Match::ByContent : Match::No;
    }
    std::unique_ptr<io::DataSource> open(const std::string& path) const override {
        return std::make_unique<LabFormat::Source>(path);
    }
};

void testFolders() {
    const fs::path mine = tempDir() / "run[1]", other = tempDir() / "other.fits";
    fs::create_directories(mine);
    fs::create_directories(other);
    writeFile("run[1]/lab.txt", "x");
    const std::string file = writeFile("plain.dat", "x");

    FormatRegistry registry;
    // This one takes everything, but does not say that it takes folders.
    registry.add(std::make_shared<LabFormat>("Greedy", true));
    FV_CHECK(!registry.opensFolders() && !registry.canOpen(mine.string()));
    FV_CHECK_THROWS(registry.find(Probe::of(mine.string())), Failure);

    registry.add(std::make_shared<FolderFormat>());
    FV_CHECK(registry.opensFolders());
    FV_CHECK(nameFor(registry, mine.string()) == "LabFolder" && nameFor(registry, file) == "Greedy");
    FV_CHECK(registry.canOpen(mine.string()) && registry.canOpen(file));
    FV_CHECK(!registry.canOpen(other.string()) && !registry.canOpen((tempDir() / "gone").string()) &&
             !registry.canOpen("tiled://host/a"));
    // Named as FITS, but a folder: said so, not left to CFITSIO.
    std::string why;
    try {
        registry.find(Probe::of(other.string()));
    } catch (const Failure& e) {
        why = e.what();
    }
    FV_CHECK(why.find("other.fits is a folder") != std::string::npos);

    // A folder whose name ends in brackets, and an entry of one.
    FV_CHECK(!io::parseEntrySpec(mine.string()).picked());
    const io::EntrySpec entry = io::parseEntrySpec(mine.string() + "[2]");
    FV_CHECK(entry.path == mine.string() && entry.hdu == 2);
}

void testFileTypes() {
    FormatRegistry registry;
    const auto has = [&](const std::string& extension) {
        for (const io::FileType& type : registry.fileTypes())
            if (std::count(type.extensions.begin(), type.extensions.end(), extension) > 0) return true;
        return false;
    };
    for (const char* e : {".fits", ".fit", ".fts", ".fits.gz", ".fit.gz", ".fz", ".fits.fz", ".npy", ".h5", ".hdf5",
                          ".he5", ".nxs", ".mat", ".raw", ".fvmosaic"})
        FV_CHECK(has(e));
    FV_CHECK(!has(".lab"));
    registry.add(std::make_shared<LabFormat>());
    FV_CHECK(has(".lab") && registry.fileTypes().back().title == "Lab files");
}

/// Through the shared registry, which openDataSource() uses.
void testOpen() {
    const std::string path = writeFile("shared.lab", "LAB1");
    FV_CHECK_THROWS(io::openDataSource(path), io::FitsError);
    FormatRegistry::shared().add(std::make_shared<LabFormat>());
    const auto source = io::openDataSource(path);
    FV_CHECK(source->formatName() == "Lab" && source->path() == path);
    FV_CHECK_THROWS(io::openDataSource(writeFile("bad.raw", "x")), io::ArchonRawError);
    FV_CHECK(FormatRegistry::shared().remove("Lab"));
    FV_CHECK_THROWS(io::openDataSource(path), io::FitsError);
}

} // namespace

int main() {
    test::run("what is looked at", testProbe);
    test::run("the built-in formats", testBuiltIn);
    test::run("folders", testFolders);
    test::run("a format added", testAdded);
    test::run("built-in formats are not replaced", testBuiltInStay);
    test::run("extensions", testFileTypes);
    test::run("opening", testOpen);
    std::error_code ec;
    fs::remove_all(tempDir(), ec);
    return test::report();
}
