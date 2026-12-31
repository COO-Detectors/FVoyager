// io::FileCache: open files shared, reopened when changed, bounded.

#include "testing.h"

#include "fv/core/io/DataFormat.h"
#include "fv/core/io/FileCache.h"

#include <fitsio.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <future>
#include <memory>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
using fv::io::FileCache;

namespace {

fs::path tempDir() {
    static const fs::path dir = [] {
        std::random_device rd;
        fs::path d = fs::temp_directory_path() / ("fvoyager-cache-test-" + std::to_string(rd()));
        fs::create_directories(d);
        return d;
    }();
    return dir;
}

/// A little-endian float64 .npy of `rows` x 3, every value `value`.
std::string writeNpy(const std::string& name, int rows, double value) {
    std::string header = "{'descr': '<f8', 'fortran_order': False, 'shape': (" + std::to_string(rows) + ", 3), }";
    const std::size_t unpadded = 10 + header.size() + 1;
    header += std::string((64 - unpadded % 64) % 64, ' ') + "\n";
    std::string file = "\x93NUMPY";
    file += char(1);
    file += char(0);
    file += char(header.size() & 0xff);
    file += char(header.size() >> 8);
    file += header;
    for (int i = 0; i < rows * 3; ++i) {
        char b[8];
        std::memcpy(b, &value, 8);
        file.append(b, 8);
    }
    const fs::path path = tempDir() / name;
    std::ofstream(path, std::ios::binary) << file;
    return path.string();
}

/// A gzipped FITS image of 100 x 100 int16: 20000 bytes once decompressed.
std::string writeGzip(const std::string& name) {
    const fs::path path = tempDir() / name;
    fitsfile* f = nullptr;
    int status = 0;
    long axes[2] = {100, 100};
    std::vector<short> pixels(10000, 7);
    fits_create_file(&f, ("!" + path.string()).c_str(), &status);
    fits_create_img(f, SHORT_IMG, 2, axes, &status);
    fits_write_img(f, TSHORT, 1, 10000, pixels.data(), &status);
    fits_close_file(f, &status);
    FV_CHECK(status == 0 && fs::file_size(path) < 5000);   // compressed
    return path.string();
}

double first(FileCache::Lease& f) { return f->readImage(0)->image().At(0, 0).As<double>(); }

void testReuse() {
    FileCache cache;
    const std::string a = writeNpy("a.npy", 2, 1.0);
    {
        auto f = cache.open(a);
        FV_CHECK(first(f) == 1.0);
        auto again = cache.open(a);   // the same thread may take it twice
        FV_CHECK(again.get() == f.get());
    }
    FV_CHECK(cache.hits() == 1);
    auto f = cache.open(a);
    FV_CHECK(cache.hits() == 2 && cache.openFiles() == 1);
    FV_CHECK(FileCache::estimatedBytes(*f) == 0);   // not gzipped: nothing held
}

void testChangedOnDisk() {
    FileCache cache;
    const std::string a = writeNpy("b.npy", 2, 1.0);
    FileCache::Lease held = cache.open(a);
    writeNpy("b.npy", 4, 7.0);   // another size: seen as changed
    auto f = cache.open(a);
    FV_CHECK(f.get() != held.get());
    FV_CHECK(first(f) == 7.0 && f->hdus()[0].axes[1] == 4);
    // (The old handle stays open for whoever holds it; what it reads now
    // depends on the reader, as the file under it was replaced.)
}

void testLimits() {
    FileCache cache;
    cache.setLimits(2, std::size_t(1) << 30);
    for (int i = 0; i < 5; ++i) cache.open(writeNpy("l" + std::to_string(i) + ".npy", 1, i));
    FV_CHECK(cache.openFiles() == 2);
    const auto before = cache.hits();
    cache.open((tempDir() / "l4.npy").string());   // the newest stayed
    FV_CHECK(cache.hits() == before + 1);
    cache.forget((tempDir() / "l4.npy").string());
    FV_CHECK(cache.openFiles() == 1);
    bool threw = false;
    try {
        cache.open((tempDir() / "missing.npy").string());
    } catch (const std::exception&) {
        threw = true;
    }
    FV_CHECK(threw && cache.openFiles() == 1);

    // By what they hold in memory: two of these fit, not three.
    FileCache held;
    held.setLimits(16, 50000);
    std::vector<std::string> gz;
    for (int i = 0; i < 3; ++i) gz.push_back(writeGzip("m" + std::to_string(i) + ".fits.gz"));
    FV_CHECK(FileCache::estimatedBytes(*held.open(gz[0])) == 20000);
    held.open(gz[1]);
    FV_CHECK(held.openFiles() == 2 && held.heldBytes() == 40000);
    held.open(gz[2]);
    FV_CHECK(held.openFiles() == 2 && held.heldBytes() == 40000);
    const auto hits = held.hits();
    held.open(gz[1]);
    FV_CHECK(held.hits() == hits + 1);   // the oldest went, not this one
    held.setLimits(16, 30000);           // a lower limit takes effect at once
    FV_CHECK(held.openFiles() == 1 && held.heldBytes() == 20000);
}

void testThreads() {
    // Readers of one file take turns; of different files, run together.
    FileCache cache;
    const std::string a = writeNpy("t1.npy", 50, 3.0), b = writeNpy("t2.npy", 50, 5.0);
    std::atomic<int> inside{0}, maxInside{0}, bad{0};
    std::vector<std::thread> threads;
    for (int t = 0; t < 6; ++t)
        threads.emplace_back([&, t] {
            for (int i = 0; i < 20; ++i) {
                auto f = cache.open(t % 2 ? b : a);
                if (t % 2 == 0) {
                    const int now = ++inside;
                    int m = maxInside.load();
                    while (now > m && !maxInside.compare_exchange_weak(m, now)) {}
                }
                if (first(f) != (t % 2 ? 5.0 : 3.0)) ++bad;
                if (t % 2 == 0) --inside;
            }
        });
    for (auto& th : threads) th.join();
    FV_CHECK(bad == 0);
    FV_CHECK(maxInside == 1);
    FV_CHECK(cache.openFiles() == 2);

    // One file held here does not keep another thread from the other file.
    std::future<double> other;
    {
        const FileCache::Lease mine = cache.open(a);
        other = std::async(std::launch::async, [&] {
            auto f = cache.open(b);
            return first(f);
        });
        FV_CHECK(other.wait_for(std::chrono::seconds(10)) == std::future_status::ready);
    }
    FV_CHECK(other.get() == 5.0);
}

/// A folder with a file "shared" (may be read by several threads) or "single".
/// readImage() waits until two threads are in it, for `patience` at most.
struct MeetingPlace final : fv::io::DataSource {
    MeetingPlace(std::string p, bool several) : where(std::move(p)), shared(several) { ++open; }
    ~MeetingPlace() override { --open; }
    const std::string& path() const override { return where; }
    std::string formatName() const override { return "Meeting"; }
    const std::vector<fv::io::DataSourceEntry>& hdus() const override { return entries; }
    fv::Metadata readHeader(int) override { return {}; }
    bool concurrentReads() const override { return shared; }
    std::shared_ptr<fv::ImageDocument> readImage(int) override {
        std::unique_lock<std::mutex> lock(mutex);
        ++inside;
        arrived.notify_all();
        if (arrived.wait_for(lock, patience, [this] { return inside >= 2; })) met = true;
        else --inside;
        return nullptr;
    }
    static inline std::atomic<int> open{0};
    static inline std::chrono::milliseconds patience{100};
    std::string where;
    bool shared;
    std::vector<fv::io::DataSourceEntry> entries;
    std::mutex mutex;
    std::condition_variable arrived;
    int inside = 0;
    std::atomic<bool> met{false};
};

struct MeetingFormat final : fv::io::DataFormat {
    std::string name() const override { return "Meeting"; }
    std::vector<fv::io::FileType> fileTypes() const override { return {{"Meeting places", {}, true}}; }
    fv::io::Match match(const fv::io::Probe& probe) const override {
        const fs::path p(probe.path);
        return fs::exists(p / "shared") || fs::exists(p / "single") ? fv::io::Match::ByContent : fv::io::Match::No;
    }
    std::unique_ptr<fv::io::DataSource> open(const std::string& path) const override {
        return std::make_unique<MeetingPlace>(path, fs::exists(fs::path(path) / "shared"));
    }
};

std::string makeFolder(const std::string& name, const std::string& file) {
    fs::create_directories(tempDir() / name);
    std::ofstream(tempDir() / name / file) << "x";
    return (tempDir() / name).string();
}

/// Two threads read `path`; whether they were in there together.
bool meet(FileCache& cache, const std::string& path) {
    const auto read = [&] { cache.open(path)->readImage(0); };
    std::thread one(read), two(read);
    one.join();
    two.join();
    const auto file = cache.open(path);
    return dynamic_cast<MeetingPlace&>(*file).met;
}

void testSharedReads() {
    const std::string shared = makeFolder("meet", "shared"), single = makeFolder("alone", "single");
    FileCache cache;
    FV_CHECK(!meet(cache, single));   // takes turns
    MeetingPlace::patience = std::chrono::seconds(20);
    FV_CHECK(meet(cache, shared));
    FV_CHECK(MeetingPlace::open == 2);   // opened once each

    // In use, it stays open whatever the limits, here and on another thread.
    cache.clear();
    FV_CHECK(MeetingPlace::open == 0);
    cache.setLimits(1, std::size_t(1) << 30);
    {
        const FileCache::Lease mine = cache.open(shared);
        std::thread([&] { cache.open(writeNpy("s1.npy", 5, 1.0)); }).join();
        FV_CHECK(cache.open(shared).get() == mine.get());   // not opened a second time
        cache.forget(shared);
        FV_CHECK(MeetingPlace::open == 1 && mine->path() == shared);
    }
    FV_CHECK(MeetingPlace::open == 0);
    // Released: closed when the next one needs its place.
    cache.open(shared);
    cache.open(writeNpy("s2.npy", 5, 1.0));
    FV_CHECK(MeetingPlace::open == 0 && cache.openFiles() == 1);
}

void testFolderChanged() {
    const std::string path = makeFolder("changes", "shared");
    FileCache cache;
    cache.open(path);
    cache.open(path);
    FV_CHECK(cache.hits() == 1);
    fs::last_write_time(path, fs::last_write_time(path) + std::chrono::seconds(5));   // as adding a file does
    cache.open(path);
    FV_CHECK(cache.hits() == 1 && cache.openFiles() == 1);
}

} // namespace

int main() {
    fv::io::FormatRegistry::shared().add(std::make_shared<MeetingFormat>());
    fv::test::run("reuse", testReuse);
    fv::test::run("changed on disk", testChangedOnDisk);
    fv::test::run("limits", testLimits);
    fv::test::run("threads", testThreads);
    fv::test::run("read by several threads", testSharedReads);
    fv::test::run("a folder changed", testFolderChanged);
    std::error_code ec;
    fs::remove_all(tempDir(), ec);
    return fv::test::report();
}
