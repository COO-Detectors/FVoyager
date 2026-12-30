// Writes a small array with each compression the package was built with, in
// Zarr v2 and v3 (there also sharded), and reads part of it back. Then checks
// that a chunk cut off is refused (patches/), rather than read past its end.
#include <z5/factory.hxx>
#include <z5/filesystem/handle.hxx>
#include <z5/multiarray/array_access.hxx>

#include <cstdint>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <numeric>
#include <string>
#include <vector>

namespace {

bool refusesCut(const std::filesystem::path& chunk, std::uintmax_t bytes, const z5::filesystem::handle::File& file) {
    if (std::filesystem::file_size(chunk) <= bytes) return false;   // nothing would be cut
    std::filesystem::resize_file(chunk, bytes);
    const std::vector<std::size_t> from{10, 12};
    std::vector<std::uint16_t> read(10 * 12);
    try {
        z5::multiarray::readSubarray<std::uint16_t>(
            *z5::openDataset(file, "a"), z5::multiarray::makeView(read.data(), {10, 12}), from.begin());
    } catch (const std::exception&) {
        return true;
    }
    return false;
}

bool roundTrip(const std::filesystem::path& folder, const std::string& compressor, int zarrFormat, bool sharded) {
    const z5::types::ShapeType shape{40, 60}, chunk{10, 12}, shard{20, 24};
    const std::string name = compressor + "-v" + std::to_string(zarrFormat) + (sharded ? "-sharded" : "");

    std::vector<std::uint16_t> data(40 * 60);
    std::iota(data.begin(), data.end(), std::uint16_t{1});
    z5::filesystem::handle::File file(folder / name);
    z5::createFile(file, true, zarrFormat);
    z5::DatasetOptions options;
    options.compressor = compressor;
    options.zarrFormat = zarrFormat;
    if (sharded) options.shardShape = shard;
    const std::vector<std::size_t> origin{0, 0}, from{7, 11};
    z5::multiarray::writeSubarray<std::uint16_t>(
        *z5::createDataset(file, "a", "uint16", shape, chunk, options),
        z5::multiarray::makeView(static_cast<const std::uint16_t*>(data.data()), shape), origin.begin());

    const z5::filesystem::handle::File again(folder / name, z5::FileMode(z5::FileMode::r));
    const z5::types::ShapeType part{25, 30};
    std::vector<std::uint16_t> read(25 * 30);
    z5::multiarray::readSubarray<std::uint16_t>(*z5::openDataset(again, "a"),
                                                z5::multiarray::makeView(read.data(), part), from.begin(), 2);
    for (std::size_t y = 0; y < part[0]; ++y)
        for (std::size_t x = 0; x < part[1]; ++x)
            if (read[y * part[1] + x] != data[(y + from[0]) * shape[1] + x + from[1]]) {
                std::printf("%s: wrong value at %zu, %zu\n", name.c_str(), y, x);
                return false;
            }
    if (!sharded)   // a shard's index says so by itself
        for (const std::uintmax_t bytes : {std::uintmax_t{100}, std::uintmax_t{0}})
            if (!refusesCut(folder / name / "a" / (zarrFormat == 2 ? "1.1" : "c.1.1"), bytes, again)) {
                std::printf("%s: a chunk cut to %d bytes was read\n", name.c_str(), static_cast<int>(bytes));
                return false;
            }
    std::printf("%s: ok\n", name.c_str());
    return true;
}

} // namespace

int main() {
    std::vector<std::string> compressors{"raw"};
#ifdef WITH_BLOSC
    compressors.push_back("blosc");
#endif
#ifdef WITH_ZLIB
    compressors.push_back("gzip");
#endif
#ifdef WITH_ZSTD
    compressors.push_back("zstd");
#endif
    const std::filesystem::path folder = std::filesystem::temp_directory_path() / "fvoyager-z5-test-package";
    std::filesystem::remove_all(folder);
    bool ok = true;
    try {
        for (const std::string& c : compressors) {
            ok = roundTrip(folder, c, 2, false) && ok;
            ok = roundTrip(folder, c, 3, false) && ok;
            ok = roundTrip(folder, c, 3, true) && ok;
        }
    } catch (const std::exception& e) {
        std::printf("%s\n", e.what());
        ok = false;
    }
    std::filesystem::remove_all(folder);
    return ok ? 0 : 1;
}
