// Images read in parts from disk (docs/DESIGN.md, milestone 7, step 4):
// DataSource::readRegion for FITS and HDF5, FilePixels' tiles, cut-outs,
// the whole-read limit and the analyses of its frame server.

#include "testing.h"

#include "fv/core/Fourier.h"
#include "fv/core/Analysis.h"
#include "fv/core/ImageMath.h"
#include "fv/core/ImagePlane.h"
#include "fv/core/Roi.h"
#include "fv/core/io/FileCache.h"
#include "fv/core/io/FilePixels.h"
#include "fv/core/Pyramid.h"
#include "fv/core/io/FitsFile.h"
#include "fv/core/io/Hdf5File.h"
#include "fv/core/io/Mosaic.h"
#include "fv/core/remote/RemoteClient.h"
#include "fv/core/remote/RemoteServer.h"
#include "fv/core/remote/RemoteTileSource.h"
#include "fv/core/remote/TargetStore.h"

#include <fitsio.h>
#include <hdf5.h>

#include <chrono>
#include <cmath>
#include <filesystem>
#include <future>
#include <random>
#include <string>
#include <thread>
#include <vector>

using namespace fv;
namespace fs = std::filesystem;

namespace {

constexpr long kW = 700, kH = 600, kPlanes = 2;

fs::path tempDir() {
    static const fs::path dir = [] {
        std::random_device rd;
        fs::path d = fs::temp_directory_path() / ("fvoyager-parts-test-" + std::to_string(rd()));
        fs::create_directories(d);
        return d;
    }();
    return dir;
}

/// Pixel (x, y) of plane p: distinct everywhere, so reads can be checked.
float value(long x, long y, long p) { return static_cast<float>(x + 1000 * y + 1000000 * p); }

/// An int32 cube kW × kH × kPlanes with BLANK at (5, 7) of plane 0.
std::string writeFits(const char* name = "cube.fits") {
    const std::string path = (tempDir() / name).string();
    fitsfile* f = nullptr;
    int status = 0;
    fits_create_file(&f, ("!" + path).c_str(), &status);
    long axes[3] = {kW, kH, kPlanes};
    fits_create_img(f, LONG_IMG, 3, axes, &status);
    long blank = -999;
    fits_update_key(f, TLONG, "BLANK", &blank, nullptr, &status);
    std::vector<int> px(static_cast<std::size_t>(kW * kH * kPlanes));
    for (long p = 0; p < kPlanes; ++p)
        for (long y = 0; y < kH; ++y)
            for (long x = 0; x < kW; ++x) px[static_cast<std::size_t>((p * kH + y) * kW + x)] = static_cast<int>(value(x, y, p));
    px[static_cast<std::size_t>(7 * kW + 5)] = -999;
    fits_write_img(f, TINT, 1, static_cast<LONGLONG>(px.size()), px.data(), &status);
    fits_close_file(f, &status);
    FV_CHECK(status == 0);
    return path;
}

/// The same as a float32 HDF5 dataset /cube (planes slowest), chunked.
std::string writeHdf5() {
    const std::string path = (tempDir() / "cube.h5").string();
    const hid_t file = H5Fcreate(path.c_str(), H5F_ACC_TRUNC, H5P_DEFAULT, H5P_DEFAULT);
    const hsize_t dims[3] = {kPlanes, kH, kW};
    const hid_t space = H5Screate_simple(3, dims, nullptr);
    const hid_t plist = H5Pcreate(H5P_DATASET_CREATE);
    const hsize_t chunk[3] = {1, 64, 64};
    H5Pset_chunk(plist, 3, chunk);
    const hid_t set = H5Dcreate2(file, "cube", H5T_NATIVE_FLOAT, space, H5P_DEFAULT, plist, H5P_DEFAULT);
    std::vector<float> px(static_cast<std::size_t>(kW * kH * kPlanes));
    for (long p = 0; p < kPlanes; ++p)
        for (long y = 0; y < kH; ++y)
            for (long x = 0; x < kW; ++x) px[static_cast<std::size_t>((p * kH + y) * kW + x)] = value(x, y, p);
    px[static_cast<std::size_t>(7 * kW + 5)] = std::nanf("");
    H5Dwrite(set, H5T_NATIVE_FLOAT, H5S_ALL, H5S_ALL, H5P_DEFAULT, px.data());
    H5Dclose(set);
    H5Pclose(plist);
    H5Sclose(space);
    H5Fclose(file);
    return path;
}

void checkRegions(io::DataSource& file, int hdu) {
    FV_CHECK(file.canReadRegion(hdu));
    // A rect of plane 1, every pixel.
    std::vector<float> out(30 * 20);
    file.readRegion(hdu, 1, 100, 200, 30, 20, 1, out.data());
    bool same = true;
    for (long y = 0; y < 20; ++y)
        for (long x = 0; x < 30; ++x) same = same && out[static_cast<std::size_t>(y * 30 + x)] == value(100 + x, 200 + y, 1);
    FV_CHECK(same);
    // Every 4th pixel of plane 0: ceil(70/4) x ceil(50/4), the blank as NaN.
    std::vector<float> sampled(18 * 13);
    file.readRegion(hdu, 0, 1, 3, 70, 50, 4, sampled.data());
    FV_CHECK(std::isnan(sampled[1 * 18 + 1]));   // (5, 7)
    FV_CHECK(sampled[2 * 18 + 3] == value(13, 11, 0));
    FV_CHECK(sampled[12 * 18 + 17] == value(69, 51, 0));
    // Outside the image: refused.
    bool threw = false;
    try {
        file.readRegion(hdu, 0, kW - 5, 0, 10, 1, 1, out.data());
    } catch (const std::exception&) {
        threw = true;
    }
    FV_CHECK(threw);
}

void testRegions() {
    io::FitsFile fits = io::FitsFile::open(writeFits());
    checkRegions(fits, 0);
    io::Hdf5File h5 = io::Hdf5File::open(writeHdf5());
    const int set = h5.findHdu("/cube");
    FV_CHECK(set >= 0);
    if (set >= 0) checkRegions(h5, set);
}

/// Waits (up to 10 s) until the tile is ready.
PlaneView await(const TileSource& source, const TileIndex& t, std::shared_ptr<const void>& keep) {
    for (int i = 0; i < 1000; ++i) {
        const PlaneView v = source.readyTile(t, keep);
        if (v.valid()) return v;
        source.request({t}, {});
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return {};
}

void testFilePixels() {
    const std::string path = writeFits();
    // Read in parts above 0 bytes: everything. (A lease is the file for
    // one thread at a time: let it go before tiles are read.)
    io::ReadLimits::set({1e-9, 50.0});
    std::shared_ptr<io::FilePixels> pixels;
    {
        const io::FileCache::Lease file = io::FileCache::shared().open(path);
        FV_CHECK(io::readsInParts(*file, 0));
        pixels = io::FilePixels::open(*file, 0);
    }
    FV_CHECK(pixels->width() == kW && pixels->height() == kH && pixels->planeCount() == kPlanes);
    FV_CHECK(pixels->bytes() == static_cast<std::size_t>(kW * kH * kPlanes * 4));
    FV_CHECK(pixels->metadata().value("BLANK") == "-999");

    // Level 0 from the file; level 1 first sampled, exact once computed.
    const auto source = pixels->tiles(1);
    FV_CHECK(source->levelCount() == 3);   // 700 x 600 -> 350 x 300 -> 175 x 150
    std::shared_ptr<const void> keep;
    PlaneView v = await(*source, {0, 1, 0}, keep);
    FV_CHECK(v.valid() && v.width == 256 && sampleAt(v, 3, 2) == value(259, 2, 1));
    v = await(*source, {2, 0, 0}, keep);
    FV_CHECK(v.valid() && v.width == 175 && v.height == 150);
    // Exact (level ≤ kExactLevels): the mean of the 4×4 block, not a sample.
    const auto settles = [&](const TileSource& tiles, double expected) {
        for (int i = 0; i < 1000; ++i) {
            const PlaneView t = tiles.readyTile({2, 0, 0}, keep);
            if (sampleAt(t, 10, 10) && std::abs(*sampleAt(t, 10, 10) - expected) < 0.2) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        return false;
    };
    double mean = 0;
    for (long y = 40; y < 44; ++y)
        for (long x = 40; x < 44; ++x) mean += value(x, y, 1) / 16.0;
    FV_CHECK(settles(*source, mean));

    // A cut-out, and the analyses through the layer.
    const auto cut = pixels->readCutout({4, 9, 6, 8}, 0);
    FV_CHECK(cut->width() == 6 && cut->height() == 3);
    const auto blank = sampleAt(planeView(*cut), 1, 1);   // (5, 7)
    FV_CHECK(!blank || std::isnan(*blank));
    Frame frame;
    Layer layer;
    layer.name = "cube";
    layer.source = SourceRef{path, 0};
    layer.remote = pixels;
    frame.layers().push_back(layer);
    FV_CHECK(io::filePixels(frame.layers()[0]) == pixels);
    Region box;
    box.xMin = 99.5;
    box.xMax = 109.5;
    box.yMin = 199.5;
    box.yMax = 209.5;
    const RoiStats stats = roiStats(frame, box, 1);
    double expected = 0;
    for (long y = 200; y < 210; ++y)
        for (long x = 100; x < 110; ++x) expected += value(x, y, 1) / 100.0;
    FV_CHECK(stats.count == 100 && std::abs(stats.mean - expected) < 1e-6 * expected);
    HistogramSpec spec;
    spec.bins.rule = BinRule::Count;
    spec.bins.count = 10;
    const FrameHistogram h = frameHistogram(frame, 0, std::nullopt, spec);
    FV_CHECK(h.histogram.total == static_cast<std::uint64_t>(kW * kH - 1));   // all but the blank

    // An averaged spectrum reads strips of the file; in memory it is the same.
    SpectralSpec welch;
    welch.method = SpectralMethod::Welch;
    welch.segment = 64;
    dip::Image held({static_cast<dip::uint>(kW), static_cast<dip::uint>(kH)}, 1, dip::DT_DFLOAT);
    for (long y = 0; y < kH; ++y)
        for (long x = 0; x < kW; ++x) held.At(dip::uint(x), dip::uint(y)) = double(value(x, y, 1));
    const SpectralEstimate a = frameSpectral(frame, 1, std::nullopt, welch);
    const SpectralEstimate b = frameSpectral(Frame::single(std::make_shared<ImageDocument>(held)), 0, std::nullopt, welch);
    FV_CHECK(a.segments == b.segments && a.segments > 100 && a.valid == b.valid && a.values.Sizes() == b.values.Sizes());
    double difference = 0, power = 0;
    for (dip::uint y = 0; y < 64; ++y)
        for (dip::uint x = 0; x < 64; ++x) {
            power += b.values.At(x, y).As<double>();
            difference += std::abs(a.values.At(x, y).As<double>() - b.values.At(x, y).As<double>());
        }
    FV_CHECK(power > 0 && difference < 1e-6 * power);

    // Tiles for the remote API, read now: level 0 in the file's type, a
    // coarser one the mean of its block, over the part shown (a crop).
    const auto method = meanDownsampler();
    const PixelRect all{0, kW - 1, 0, kH - 1};
    const dip::Image t0 = pixels->tile(1, all, 0, 1, 0, *method);
    FV_CHECK(t0.DataType() == dip::DT_SINT32 && t0.Size(0) == 256 && t0.Size(1) == 256);
    FV_CHECK(static_cast<const std::int32_t*>(t0.Origin())[2 * t0.Stride(1) + 3] == value(259, 2, 1));
    const PixelRect shown{10, kW - 1, 20, kH - 1};   // 690 x 580: level 1 is 345 x 290
    const dip::Image t1 = pixels->tile(1, shown, 1, 1, 0, *method);
    FV_CHECK(t1.DataType() == dip::DT_SFLOAT && t1.Size(0) == 345 - 256 && t1.Size(1) == 256);
    // Pixel (3, 4) of tile (1, 0): level-0 shown (2*(256+3), 2*4) = image (528, 28).
    double block = 0;
    for (long y = 28; y < 30; ++y)
        for (long x = 528; x < 530; ++x) block += value(x, y, 1) / 4.0;
    const float got = static_cast<const float*>(t1.Origin())[4 * t1.Stride(1) + 3];
    FV_CHECK(std::abs(got - block) < 1e-5 * block);
    bool outside = false;
    try {
        pixels->tile(1, shown, 1, 2, 0, *method);
    } catch (const std::out_of_range&) {
        outside = true;
    }
    FV_CHECK(outside);

    // Corrected values, wherever they are read: tiles sampled and exact,
    // cut-outs, histograms, whole.
    const auto half = std::make_shared<const math::PixelExpression>("x / 2 + 1");
    const auto corrected = pixels->corrected(half);
    const auto fixed = [](long x, long y, long p) { return value(x, y, p) / 2 + 1; };
    FV_CHECK(corrected->dataType() == dip::DT_SFLOAT && !corrected->metadata().value("BLANK"));
    FV_CHECK(corrected->width() == kW && corrected->height() == kH && corrected->planeCount() == kPlanes);
    const auto fixedTiles = corrected->tiles(1);
    v = await(*fixedTiles, {0, 1, 0}, keep);
    FV_CHECK(v.valid() && sampleAt(v, 3, 2) == fixed(259, 2, 1));
    v = await(*fixedTiles, {2, 0, 0}, keep);   // sampled first, then the mean: both corrected
    FV_CHECK(v.valid() && sampleAt(v, 10, 10) && std::abs(*sampleAt(v, 10, 10) - fixed(40, 40, 1)) < 2000);
    FV_CHECK(settles(*fixedTiles, mean / 2 + 1));
    const auto fixedCut = corrected->readCutout({4, 9, 6, 8}, 0);
    FV_CHECK(sampleAt(planeView(*fixedCut), 0, 0) == fixed(4, 6, 0) && !sampleAt(planeView(*fixedCut), 1, 1));
    const auto fixedWhole = corrected->readWhole();
    FV_CHECK(fixedWhole->image().DataType() == dip::DT_SFLOAT && fixedWhole->planeCount() == kPlanes);
    FV_CHECK(sampleAt(planeView(*fixedWhole, 1), 259, 2) == fixed(259, 2, 1) && !sampleAt(planeView(*fixedWhole), 5, 7));
    const dip::Image fixedTile = corrected->tile(1, all, 0, 1, 0, *method);
    FV_CHECK(fixedTile.DataType() == dip::DT_SFLOAT &&
             static_cast<const float*>(fixedTile.Origin())[2 * fixedTile.Stride(1) + 3] == fixed(259, 2, 1));
    const dip::Image fixedCoarse = corrected->tile(1, shown, 1, 1, 0, *method);
    FV_CHECK(std::abs(static_cast<const float*>(fixedCoarse.Origin())[4 * fixedCoarse.Stride(1) + 3] - (block / 2 + 1)) <
             1e-5 * block);
    Frame fixedFrame = frame;
    fixedFrame.layers()[0].remote = corrected;
    const RoiStats fixedStats = roiStats(fixedFrame, box, 1);
    FV_CHECK(fixedStats.count == 100 && std::abs(fixedStats.mean - (expected / 2 + 1)) < 1e-6 * expected);

    // Whole reads within the limit, refused above it.
    FV_CHECK(pixels->readWhole()->width() == static_cast<std::size_t>(kW));
    io::ReadLimits::set({1e-9, 1e-9});
    bool refused = false;
    try {
        pixels->readWhole();
    } catch (const std::runtime_error& e) {
        refused = std::string(e.what()).find("files.whole_read_limit") != std::string::npos;
    }
    FV_CHECK(refused);
    io::ReadLimits::set({});
    FV_CHECK(!io::readsInParts(*io::FileCache::shared().open(path), 0));   // 20 % of memory: a small file loads whole
}

/// Every plane of an ROI on a cube one pixel wide, and of one a pixel high.
void testThinCubes() {
    for (const auto& [w, h] : {std::pair<long, long>{1, 6}, {6, 1}}) {
        const std::string path = (tempDir() / ("thin" + std::to_string(w) + ".fits")).string();
        fitsfile* f = nullptr;
        int status = 0;
        fits_create_file(&f, ("!" + path).c_str(), &status);
        long axes[3] = {w, h, 3};
        fits_create_img(f, LONG_IMG, 3, axes, &status);
        std::vector<int> px;
        for (int i = 0; i < 18; ++i) px.push_back(i);
        fits_write_img(f, TINT, 1, 18, px.data(), &status);
        fits_close_file(f, &status);
        FV_CHECK(status == 0);

        Frame frame;
        Layer layer;
        layer.name = "thin";
        {
            const io::FileCache::Lease file = io::FileCache::shared().open(path);
            layer.remote = io::FilePixels::open(*file, 0);
        }
        frame.layers() = {layer};
        remote::TargetStore store;
        store.showFrame("thin", frame, true, false, false);
        store.setRoi("thin", Region::pixelRect("all", 0, w - 1, 0, h - 1));
        const auto data = store.roiData("thin", "all", std::nullopt);
        FV_CHECK(data.size() == 1 &&
                 data[0].image.Sizes() == dip::UnsignedArray({static_cast<dip::uint>(w), static_cast<dip::uint>(h), 3}));
        bool same = data.size() == 1;
        for (dip::uint i = 0; same && i < 18; ++i) {
            const dip::uint in = i % 6;
            same = data[0].image.At(w == 1 ? 0 : in, w == 1 ? in : 0, i / 6).As<double>() == static_cast<double>(i);
        }
        FV_CHECK(same);
    }
}

/// Sources of one plane with different downsampling methods, at the same
/// time: each gets its own coarser levels.
void testDownsamplingMethods() {
    // Its own file: the cache may still hold the other test's open, and
    // Windows does not let an open file be replaced.
    const std::string path = writeFits("methods.fits");
    io::ReadLimits::set({1e-9, 50.0});
    std::shared_ptr<io::FilePixels> pixels;
    {
        const io::FileCache::Lease file = io::FileCache::shared().open(path);
        pixels = io::FilePixels::open(*file, 0);
    }
    const auto brightest = pixels->tiles(1, "max");
    const auto mean = pixels->tiles(1);
    const auto nth = pixels->tiles(1, "decimate");
    FV_CHECK_THROWS(pixels->tiles(1, "nope"), std::invalid_argument);
    const TileIndex top{2, 0, 0};
    std::shared_ptr<const void> keep;
    // A sample comes first, the method's own tile after it.
    const auto settles = [&](const TileSource& source, double expected) {
        source.request({top}, [] {});
        for (int i = 0; i < 1000; ++i) {
            const PlaneView v = source.readyTile(top, keep);
            if (v.valid() && sampleAt(v, 10, 10) && std::abs(*sampleAt(v, 10, 10) - expected) < 0.2) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        return false;
    };
    FV_CHECK(settles(*brightest, value(43, 43, 1)));
    FV_CHECK(settles(*mean, (static_cast<double>(value(40, 40, 1)) + value(43, 43, 1)) / 2.0));
    FV_CHECK(settles(*nth, value(40, 40, 1)));
    FV_CHECK(settles(*brightest, value(43, 43, 1)));   // still its own

    // The same through the server's way of making them.
    const PixelRect all{0, kW - 1, 0, kH - 1};
    const auto at = [&](const char* method) {
        const dip::Image t = pixels->tile(1, all, 2, 0, 0, *findDownsampler(method));
        return static_cast<const float*>(t.Origin())[10 * t.Stride(1) + 10];
    };
    FV_CHECK(at("max") == value(43, 43, 1));
    FV_CHECK(at("decimate") == value(40, 40, 1));
    io::ReadLimits::set({});
}

/// tile() for a client that takes samples: a sample until the exact tile
/// was made, which is then kept; and a source says which it has.
void testSamples() {
    const std::string path = writeFits("samples.fits");
    std::shared_ptr<io::FilePixels> pixels;
    {
        const io::FileCache::Lease file = io::FileCache::shared().open(path);
        pixels = io::FilePixels::open(*file, 0);
    }
    const auto method = meanDownsampler();
    const PixelRect all{0, kW - 1, 0, kH - 1};
    const auto at = [](const dip::Image& t) { return static_cast<const float*>(t.Origin())[10 * t.Stride(1) + 10]; };
    const float sample = value(40, 40, 1), exact = value(40, 40, 1) + 1501.5f;   // the mean of 4 x 4 from (40, 40)
    bool sampled = false;
    FV_CHECK(at(pixels->tile(1, all, 2, 0, 0, *method, &sampled)) == sample && sampled);
    FV_CHECK(std::abs(at(pixels->tile(1, all, 2, 0, 0, *method)) - exact) < 0.2);
    FV_CHECK(std::abs(at(pixels->tile(1, all, 2, 0, 0, *method, &sampled)) - exact) < 0.2 && !sampled);
    // Kept for these pixels, this plane and this method only.
    FV_CHECK(at(pixels->tile(0, all, 2, 0, 0, *method, &sampled)) == value(40, 40, 0) && sampled);
    pixels->tile(1, {4, kW - 1, 0, kH - 1}, 2, 0, 0, *method, &sampled);
    FV_CHECK(sampled);
    pixels->tile(1, all, 2, 0, 0, *findDownsampler("max"), &sampled);
    FV_CHECK(sampled);
    // Nothing better than a sample is to come at level 0 or for "decimate".
    pixels->tile(1, all, 0, 0, 0, *method, &sampled);
    FV_CHECK(!sampled);
    pixels->tile(1, all, 2, 0, 0, *findDownsampler("decimate"), &sampled);
    FV_CHECK(!sampled);

    // Integers cannot say "missing": the tile with the blank is float.
    const dip::Image gap = pixels->tile(0, all, 0, 0, 0, *method);
    FV_CHECK(gap.DataType() == dip::DT_SFLOAT);
    FV_CHECK(std::isnan(static_cast<const float*>(gap.Origin())[7 * gap.Stride(1) + 5]));
    FV_CHECK(pixels->tile(0, all, 0, 1, 0, *method).DataType() == dip::DT_SINT32);

    const auto source = pixels->tiles(1);
    std::shared_ptr<const void> keep;
    source->request({{2, 0, 0}}, {});
    bool settled = false;
    for (int i = 0; i < 1000 && !settled; ++i) {
        settled = source->settled({2, 0, 0});
        const PlaneView v = source->readyTile({2, 0, 0}, keep);
        if (settled) FV_CHECK(v.valid() && std::abs(*sampleAt(v, 10, 10) - exact) < 0.2);
        else std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    FV_CHECK(settled);
    FV_CHECK(pixels->tiles(1, "decimate")->settled({2, 0, 0}));
}

/// A server whose target is read in parts: slow reads hold up nobody else,
/// and a viewer gets samples first, then the exact tiles.
void testServer() {
    // Resolved, as the server opens it: the lease below must be of the same entry.
    const std::string path = fs::canonical(writeFits("served.fits")).string();
    io::ReadLimits::set({1e-9, 50.0});
    remote::TargetStore store;
    store.setFileRoots({tempDir()});
    remote::ServerOptions options;
    options.runtimeDir = tempDir() / "runtime";
    remote::RemoteServer server(store, {}, options);
    remote::RemoteClient client(server.connection(), std::chrono::seconds(20));
    remote::RemoteClient other(server.connection(), std::chrono::seconds(5));
    remote::OpenFileCommand open;
    open.path = path;
    const std::string name = client.openFile(open).name;
    const std::vector<remote::LayerInfo> g = client.geometry(name);
    FV_CHECK(g.size() == 1 && g[0].width == static_cast<std::size_t>(kW) && g[0].type == dip::DT_SINT32);

    remote::TilesCommand exact;
    exact.target = name;
    exact.plane = 1;
    exact.level = 2;
    exact.tiles = {{0, 0}};
    remote::FrameQuery query;
    query.target = name;
    query.plane = 1;
    HistogramSpec spec;
    spec.bins.rule = BinRule::Count;
    spec.bins.count = 10;
    {
        // While the file is busy, what needs it waits and the rest is answered.
        std::future<std::vector<remote::TileData>> tiles;
        std::future<FrameHistogram> histogram;
        {
            const io::FileCache::Lease busy = io::FileCache::shared().open(path);
            tiles = std::async(std::launch::async, [&] { return client.tiles(exact); });
            remote::RemoteClient third(server.connection(), std::chrono::seconds(20));
            histogram = std::async(std::launch::async,
                                   [&, c = std::move(third)]() mutable { return c.histogram(query, spec); });
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
            FV_CHECK(other.targets().size() == 1);
            FV_CHECK(other.geometry(name).size() == 1);
            FV_CHECK(tiles.wait_for(std::chrono::seconds(0)) == std::future_status::timeout);
            FV_CHECK(histogram.wait_for(std::chrono::seconds(0)) == std::future_status::timeout);
        }
        const auto got = tiles.get();
        FV_CHECK(got.size() == 1 && !got[0].sampled);
        FV_CHECK(histogram.get().histogram.total == static_cast<std::uint64_t>(kW * kH));
    }
    // What a request gets wrong is still told.
    exact.tiles = {{9, 9}};
    FV_CHECK_THROWS(client.tiles(exact), remote::RemoteError);
    query.plane = 7;
    FV_CHECK_THROWS(client.histogram(query, spec), remote::RemoteError);

    // The canvas's way, on the plane whose tiles are not made yet.
    const auto fetcher = std::make_shared<remote::TileFetcher>(server.connection());
    const auto source = std::make_shared<const remote::RemoteTileSource>(fetcher, name, g[0], 0);
    const TileIndex top{2, 0, 0};
    const auto arrives = [&](bool wantSettled) -> double {
        std::shared_ptr<const void> keep;
        for (int i = 0; i < 1000; ++i) {
            const bool settled = source->settled(top);
            const PlaneView v = source->readyTile(top, keep);
            if (v.valid() && settled == wantSettled) return sampleAt(v, 10, 10).value_or(-1);
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        return -1;
    };
    source->request({top}, [] {});
    FV_CHECK(arrives(false) == value(40, 40, 0));   // the sample; the exact one only when asked for again
    source->request({top}, [] {});
    FV_CHECK(std::abs(arrives(true) - (value(40, 40, 0) + 1501.5)) < 0.2);
    const std::uint64_t sent = fetcher->requestsSent();
    FV_CHECK(sent == 2);
    source->request({top}, [] {});   // settled: nothing to ask for
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    FV_CHECK(fetcher->requestsSent() == sent && fetcher->lastError().empty());
    io::ReadLimits::set({});
}

/// An HDF5 file of two image datasets plans as a mosaic, like FITS.
void testHdf5Mosaic() {
    const std::string path = (tempDir() / "two.h5").string();
    {
        const hid_t file = H5Fcreate(path.c_str(), H5F_ACC_TRUNC, H5P_DEFAULT, H5P_DEFAULT);
        const hsize_t dims[2] = {40, 50};
        std::vector<float> px(40 * 50, 1.0f);
        for (const char* name : {"a", "b"}) {
            const hid_t space = H5Screate_simple(2, dims, nullptr);
            const hid_t set = H5Dcreate2(file, name, H5T_NATIVE_FLOAT, space, H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT);
            H5Dwrite(set, H5T_NATIVE_FLOAT, H5S_ALL, H5S_ALL, H5P_DEFAULT, px.data());
            H5Dclose(set);
            H5Sclose(space);
        }
        H5Fclose(file);
    }
    io::Hdf5File h5 = io::Hdf5File::open(path);
    std::vector<io::DataSource*> files{&h5};
    const auto planned = io::planMosaic(files);
    FV_CHECK(planned && planned->layers().size() == 2);
    if (planned && planned->layers().size() == 2) {
        FV_CHECK(planned->layers()[0].width() == 50 && planned->layers()[0].height() == 40);
        std::size_t read = 0;
        io::readPlannedLayers(*planned, files, [&](std::size_t, std::shared_ptr<ImageDocument> d) {
            read += d->width() == 50 && d->height() == 40;
        });
        FV_CHECK(read == 2);
    }
}

} // namespace

int main() {
    test::run("regions of FITS and HDF5 images", testRegions);
    test::run("an image read in parts", testFilePixels);
    test::run("cubes one pixel wide or high", testThinCubes);
    test::run("downsampling methods", testDownsamplingMethods);
    test::run("samples first", testSamples);
    test::run("a server reading in parts", testServer);
    test::run("an HDF5 mosaic planned", testHdf5Mosaic);
    std::error_code ec;
    fs::remove_all(tempDir(), ec);
    return test::report();
}
