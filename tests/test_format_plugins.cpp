// Format plugins: found and described without being loaded, loaded when a
// file needs them, and those built for another FVoyager refused by name when
// one of their files is opened. The argument is the folder with "this",
// "other" and "none", each a plugin folder with the plugin built from
// format_plugin.cpp for this FVoyager, for another one, and with no stamp.

#include "testing.h"

#include "fv/core/Error.h"
#include "fv/core/PluginFolders.h"
#include "fv/core/io/DataFormat.h"
#include "fv/core/io/FitsFile.h"
#include "fv/core/io/FormatPlugins.h"

#include <QByteArray>
#include <QtGlobal>

#include <atomic>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
using namespace fv;
using io::FormatPlugins;
using io::FormatRegistry;
using io::Probe;

namespace {

fs::path plugins;   // the argument

fs::path tempDir() {
    static const fs::path dir = [] {
        std::random_device rd;
        fs::path d = fs::temp_directory_path() / ("fvoyager-format-plugins-test-" + std::to_string(rd()));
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

int timesLoaded() { return qEnvironmentVariableIntValue("FV_TEST_FORMAT_LOADED"); }

std::string reader(const FormatRegistry& registry, const std::string& path) {
    return registry.find(Probe::of(path))->name();
}

std::string failureOf(const FormatRegistry& registry, const std::string& path) {
    try {
        registry.find(Probe::of(path))->open(path);
    } catch (const Failure& e) {
        return e.what();
    }
    return {};
}

bool offered(const FormatRegistry& registry, const std::string& extension) {
    for (const io::FileType& type : registry.fileTypes())
        for (const std::string& e : type.extensions)
            if (e == extension) return true;
    return false;
}

/// First: nothing may have loaded the library yet.
void testLoadedWhenNeeded() {
    FormatRegistry registry;
    FormatPlugins formats(registry);
    formats.add({plugins / "missing", plugins / "this"});
    FV_CHECK(offered(registry, ".lab") && offered(registry, ".lab.gz") && !offered(registry, "nonsense"));
    FV_CHECK(reader(registry, writeFile("a.dat", "SIMPLE  =                    T")) == "FITS");
    FV_CHECK(timesLoaded() == 0);

    // Many files at once, as a mosaic is read: it is loaded once.
    const std::string path = writeFile("one.dat", "LAB1");
    std::atomic<int> good = 0;
    std::vector<std::thread> threads;
    for (int i = 0; i < 8; ++i)
        threads.emplace_back([&] {
            const auto file = registry.find(Probe::of(path))->open(path);
            if (file->formatName() == "Lab" && file->readImage(0)->image().At(2, 1).As<int>() == 7) ++good;
        });
    for (std::thread& t : threads) t.join();
    FV_CHECK(good == 8);
    FV_CHECK(timesLoaded() == 1);

    const auto list = formats.list();
    FV_CHECK(list.size() == 1 && list[0].loaded && list[0].error.empty());
    FV_CHECK(list[0].id == "lab" && list[0].name == "Lab" && list[0].version == "1.2");
}

void testFiles() {
    FormatRegistry registry;
    FormatPlugins formats(registry);
    formats.add({plugins / "this"});
    FV_CHECK(reader(registry, writeFile("by_name.lab", "text")) == "Lab");
    FV_CHECK(reader(registry, writeFile("text.txt", "text")) == "FITS");
    FV_CHECK(failureOf(registry, writeFile("broken.lab", "LAB1")) == "the lab file is broken");
    FV_CHECK(failureOf(registry, writeFile("empty.lab", "LAB1")).find("did not open") != std::string::npos);
    // Folders: only its own; the type is not one for files.
    const fs::path folder = tempDir() / "run1.labdir";
    fs::create_directories(folder);
    FV_CHECK(registry.opensFolders() && !registry.canOpen(folder.string()));
    FV_CHECK_THROWS(registry.find(Probe::of(folder.string())), Failure);
    writeFile("run1.labdir/lab.txt", "x");
    FV_CHECK(registry.canOpen(folder.string()) && reader(registry, folder.string()) == "Lab");
    FV_CHECK(failureOf(registry, folder.string()).empty());
    FV_CHECK(registry.fileTypes().back().folder && registry.fileTypes().back().title == "Lab folders");
    // One that fails to look at a file does not keep it from the others.
    FV_CHECK(reader(registry, writeFile("bad.raw", "BAD!")) == "Archon");
}

void testRefused() {
    for (const char* which : {"other", "none"}) {
        FormatRegistry registry;
        FormatPlugins formats(registry);
        const int before = timesLoaded();
        formats.add({plugins / which});
        const auto list = formats.list();
        FV_CHECK(list.size() == 1 && !list[0].loaded && list[0].id == "lab");
        FV_CHECK(list[0].error.find("rebuild") != std::string::npos);

        // Its files say which plugin, where it is and what is wrong with it.
        const std::string why = failureOf(registry, writeFile("mine.lab", "LAB1"));
        std::cout << why << "\n";
        for (const std::string& part : {std::string("mine.lab"), std::string("\"Lab\""), std::string("rebuild")})
            FV_CHECK(why.find(part) != std::string::npos);
        // A folder named as one of its folders, but not one named as its files.
        fs::create_directories(tempDir() / "mine.labdir");
        fs::create_directories(tempDir() / "folder.lab");
        FV_CHECK(failureOf(registry, (tempDir() / "mine.labdir").string()).find("rebuild") != std::string::npos);
        FV_CHECK(!registry.canOpen((tempDir() / "folder.lab").string()));
        FV_CHECK(reader(registry, writeFile("file.labdir", "text")) == "FITS");
        // Only by their name, as its code must not run.
        FV_CHECK(reader(registry, writeFile("mine.dat", "LAB1")) == "FITS");
        FV_CHECK(timesLoaded() == before);
    }
}

void testSeveral() {
    {   // one that can be used is, wherever it is
        FormatRegistry registry;
        FormatPlugins formats(registry);
        formats.add({plugins / "other", plugins / "this"});
        FV_CHECK(io::FormatPlugins::shared().list().empty());
        const auto list = formats.list();
        FV_CHECK(list.size() == 2 && !list[0].loaded && list[1].loaded);
        FV_CHECK(failureOf(registry, writeFile("two.lab", "LAB1")).empty());
    }
    {   // the first of two
        FormatRegistry registry;
        FormatPlugins formats(registry);
        formats.add({plugins / "this", plugins / "this"});
        const auto list = formats.list();
        FV_CHECK(list.size() == 2 && list[0].loaded && !list[1].loaded);
        FV_CHECK(list[1].error.find("with id \"lab\" was found already") != std::string::npos);
    }
}

void testFolders() {
    const fs::path a = tempDir() / "a", b = tempDir() / "b";
    fs::create_directories(a);
    fs::create_directories(b);
#ifdef _WIN32
    const char* separator = ";";
#else
    const char* separator = ":";
#endif
    const QByteArray old = qgetenv("FV_PLUGIN_PATH");
    qputenv("FV_PLUGIN_PATH", QByteArray::fromStdString(b.string() + separator + (tempDir() / "gone").string() +
                                                        separator + a.string() + separator + b.string()));
    const std::vector<fs::path> folders = pluginFolders({});
    FV_CHECK(folders.size() >= 2 && fs::equivalent(folders[0], b) && fs::equivalent(folders[1], a));
    FV_CHECK(folders.size() == 2 || fs::equivalent(folders[2], pluginUserFolder()));
    old.isNull() ? qunsetenv("FV_PLUGIN_PATH") : qputenv("FV_PLUGIN_PATH", old);
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) return 2;
    plugins = argv[1];
    test::run("loaded when needed", testLoadedWhenNeeded);
    test::run("which files", testFiles);
    test::run("built for another FVoyager", testRefused);
    test::run("several copies", testSeveral);
    test::run("folders", testFolders);
    std::error_code ec;
    fs::remove_all(tempDir(), ec);
    return test::report();
}
