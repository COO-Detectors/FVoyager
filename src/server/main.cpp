// fvoyager-server: the headless server (docs/DESIGN.md §8, Headless
// server). Runs on the host where the data is, without a display: scripts
// there show arrays into it (fv.connect() finds it like a viewer), and
// viewers connect to it over SSH (File ▸ Connect to Server…) to browse its
// targets and the files under its roots, pulling tiles as they view them.
//
//   fvoyager-server [--name NAME] [--root DIR]... [--runtime-dir DIR] ...
//   fvoyager-server --version | --self-test
//
// Every option is also a key of server.toml and an environment variable
// (docs/DESIGN.md §10, Configuration; fvoyager-server --help lists them).
// Prints the connection file's path once ready and serves until SIGINT or
// SIGTERM (so it runs under nohup, tmux or systemd --user).

#include "fv/core/io/FileCache.h"
#include "fv/core/BuildInfo.h"
#include "fv/core/ColorMapLibrary.h"
#include "fv/core/Config.h"
#include "fv/core/ConfigCli.h"
#include "fv/core/PluginFolders.h"
#include "fv/core/Profile.h"
#include "fv/core/io/FilePixels.h"
#include "fv/core/io/FormatPlugins.h"
#include "fv/core/remote/ConnectionFile.h"
#include "fv/core/remote/InternalError.h"
#include "fv/core/remote/RemoteServer.h"
#include "fv/core/remote/TargetStore.h"
#include "fv/reporting/CrashReporter.h"

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#endif

namespace {

volatile std::sig_atomic_t stopRequested = 0;

extern "C" void onSignal(int) { stopRequested = 1; }

std::filesystem::path homeDirectory() {
#ifdef _WIN32
    const char* home = std::getenv("USERPROFILE");
#else
    const char* home = std::getenv("HOME");
#endif
    return home && *home ? std::filesystem::path(home) : std::filesystem::current_path();
}

/// This program's folder, links followed; empty if unknown.
std::filesystem::path executableDirectory() {
    std::filesystem::path exe;
#if defined(_WIN32)
    std::wstring buffer(32768, L'\0');
    buffer.resize(GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size())));
    exe = buffer;
#elif defined(__APPLE__)
    std::uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::string buffer(size, '\0');
    if (_NSGetExecutablePath(buffer.data(), &size) == 0) exe = buffer.c_str();
#else
    exe = "/proc/self/exe";
#endif
    std::error_code ec;
    exe = std::filesystem::canonical(exe, ec);
    return ec ? std::filesystem::path() : exe.parent_path();
}

/// Where instrument profiles are looked for unless told otherwise: those
/// shipped with this program (the one-file server has none), then the user's.
std::vector<std::filesystem::path> defaultProfileFolders() {
    std::vector<std::filesystem::path> out;
    if (const std::filesystem::path here = executableDirectory(); !here.empty()) {
        std::istringstream candidates(FV_PROFILE_RELATIVE_DIRS);
        for (std::string relative; std::getline(candidates, relative, '|');) {
            const std::filesystem::path dir = (here / relative).lexically_normal();
            std::error_code ec;
            if (!relative.empty() && std::filesystem::is_directory(dir, ec)) {
                out.push_back(dir);
                break;
            }
        }
    }
    out.push_back(fv::ProfileLibrary::userDirectory());
    return out;
}

fv::config::Schema serverSchema() {
    using fv::config::Key;
    using fv::config::Type;
    using fv::config::Value;
    fv::config::Schema s{"fvoyager-server", "server.toml", "FVOYAGER_SERVER_", {}};
    s.keys = {
        Key{"name", Type::String, Value(std::string()),
            "the name viewers and fv.connect(name=...) see (empty: the first free one)", {}, {}, {}},
        Key{"roots", Type::StringList, Value(std::vector<std::string>{}),
            "directories whose files viewers may open (empty: your home directory)", {}, {}, {}},
        Key{"runtime_dir", Type::String, Value(std::string()),
            "where to publish the connection file (empty: $FVOYAGER_RUNTIME_DIR or the platform's own)", {}, {}, {}},
        Key{"profiles", Type::StringList, Value(std::vector<std::string>{}),
            "folders with instrument profiles, for clients that send none; viewers send their own (empty: those "
            "shipped with the server and yours)", {}, {}, {}},
        Key{"files.open", Type::Int, Value(std::int64_t(16)), "files kept open for the next read", {}, 1, 1000},
        Key{"files.memory_mb", Type::Int, Value(std::int64_t(1024)),
            "what open files may hold decompressed (gzipped FITS), in MB", {}, 0, {}},
        Key{"files.read_in_parts", Type::Double, Value(fv::io::ReadLimits{}.partsPercent),
            "read an image in parts from disk, as viewers ask for it, when larger than this share of memory "
            "(percent; 0: never)",
            {}, 0.0, 100.0},
        Key{"files.whole_read_limit", Type::Double, Value(fv::io::ReadLimits{}.wholePercent),
            "refuse to read an image read in parts whole (Python data, Image Math) above this share of memory "
            "(percent)",
            {}, 0.1, 100.0},
        Key{"reports.send", Type::Bool, Value(false),
            "send a report to the developers when the server crashes or fails unexpectedly (released packages only)",
            {}, {}, {}},
    };
    return s;
}

/// Prints the format plugins and whether each can be used; the exit code.
int listPlugins() {
    int failed = 0;
    const auto plugins = fv::io::FormatPlugins::shared().list();
    for (const fv::io::FormatPluginInfo& p : plugins) {
        std::cout << (p.loaded ? "loaded " : "FAILED ") << p.id << " " << p.version << "  " << p.path.string();
        if (!p.loaded) std::cout << ": " << p.error;
        std::cout << "\n";
        failed += p.loaded ? 0 : 1;
    }
    if (plugins.empty()) std::cout << "no format plugins found\n";
    return failed ? 1 : 0;
}

} // namespace

int main(int argc, char** argv) {
    using namespace fv::remote;
    fv::config::Config config(serverSchema());
    CLI::App app{"Serves targets shown by scripts on this host, and the FITS, HDF5, MAT, .npy and Archon .raw "
                 "files under the roots, to viewers connecting over SSH (File > Connect to Server...). Stop it "
                 "with Ctrl+C or SIGTERM.",
                 "fvoyager-server"};
    bool showVersion = false, selfTest = false, crashTest = false, showPlugins = false;
    app.add_flag("--version", showVersion, "print the versions of the server and its libraries, and exit");
    app.add_flag("--self-test", selfTest, "exercise each library once in memory, and exit");
    app.add_flag("--list-plugins", showPlugins, "load the plugins that read more file formats, list them and exit");
    fv::config::CliOptions cli;
    fv::config::addKeyOption(app, cli, "--name", "name", "the name viewers and fv.connect(name=...) see", "NAME");
    std::vector<std::string> roots;
    CLI::Option* rootOption =
        app.add_option("--root", roots, "a directory whose files viewers may open; repeat for several (key roots)")
            ->type_name("DIR")
            ->allow_extra_args(false);
    fv::config::addKeyOption(app, cli, "--runtime-dir", "runtime_dir", "where to publish the connection file", "DIR");
    fv::config::addKeyOption(app, cli, "--open-files", "files.open", "files kept open for the next read", "N");
    fv::config::addKeyOption(app, cli, "--open-files-memory", "files.memory_mb",
                             "what they may hold decompressed, gzipped FITS, in MB", "MB");
    fv::config::addKeyOption(app, cli, "--send-reports", "reports.send",
                             "send crash reports to the developers (off unless set)", "true|false");
    app.add_flag("--crash-test", crashTest)->group("");   // hidden: tests crash reports (docs/BUILDING.md)
    fv::config::addConfigOptions(app, cli, config);
    try {
        app.parse(argc, argv);
    } catch (const CLI::ParseError& e) {
        return fv::config::handleParseError(app, e, config);
    }
    if (showVersion) {
        std::cout << "fvoyager-server " << fv::version() << "\n";
        for (const auto& [name, version] : fv::coreComponentVersions())
            std::cout << "  " << name << ": " << version << "\n";
        return 0;
    }
    if (selfTest) {
        // Checks that every library is wired up, e.g. a portable build
        // dropped on another distribution; needs no files, network or
        // configuration.
        const std::string failures = fv::selfTest();
        if (!failures.empty()) {
            std::cerr << "self-test FAILED:\n" << failures;
            return 1;
        }
        std::cout << "self-test passed\n";
        return 0;
    }
    if (showPlugins) {
        fv::io::FormatPlugins::shared().add(fv::pluginFolders(executableDirectory()));
        return listPlugins();
    }
    if (!fv::config::loadConfig(config, cli)) return 2;
    if (rootOption->count()) config.setValue("roots", roots, fv::config::Source::CommandLine, "--root");
    if (cli.printConfig) {
        std::cout << config.describe();
        return 0;
    }

    if (config.getBool("reports.send")) {
        if (!fv::reporting::available(fv::reporting::Program::Server))
            std::cerr << "fvoyager-server: reports.send is set, but this build cannot send crash reports\n";
        else if (!fv::reporting::start(fv::reporting::Program::Server))
            std::cerr << "fvoyager-server: crash reports could not start (they need libcurl, and the folder "
                      << fv::reporting::databaseDirectory(fv::reporting::Program::Server).string() << ")\n";
        setInternalErrorHandler([](const InternalError& e) {
            fv::reporting::reportError({e.exception, e.message, e.request, e.version});
        });
    }
    struct StopReports {
        ~StopReports() { fv::reporting::stop(); }
    } const stopReports;
    if (crashTest) {
        if (!fv::reporting::running()) {
            std::cerr << "fvoyager-server: crash reports are not on (--send-reports=true), or not in this build\n";
            return 1;
        }
        fv::reporting::crashOnPurpose();
    }

    ServerOptions options;
    options.serverName = "FVoyager server " + fv::version();
    options.window = false;
    options.name = config.getString("name");
    options.runtimeDir = config.getString("runtime_dir");
    std::vector<std::filesystem::path> rootPaths;
    for (const std::string& r : config.getStrings("roots")) rootPaths.emplace_back(r);
    if (rootPaths.empty()) rootPaths.push_back(homeDirectory());
    fv::io::ReadLimits::set({config.getDouble("files.read_in_parts"), config.getDouble("files.whole_read_limit")});
    fv::io::FileCache::shared().setLimits(static_cast<std::size_t>(config.getInt("files.open")),
                                          static_cast<std::size_t>(config.getInt("files.memory_mb")) << 20);

    try {
        // Colour maps named by scripts: the presets and this computer's own.
        auto colorMaps = std::make_shared<fv::ColorMapLibrary>(fv::ColorMapLibrary::defaultDirectory());
        for (const auto& problem : colorMaps->problems())
            std::cerr << "fvoyager-server: colour map " << problem.file.string() << " not taken in: " << problem.message << "\n";
        fv::ColorMapLibrary::setShared(std::move(colorMaps));

        std::vector<std::filesystem::path> profileFolders;
        for (const std::string& p : config.getStrings("profiles")) profileFolders.emplace_back(p);
        if (profileFolders.empty()) profileFolders = defaultProfileFolders();
        auto profiles = std::make_shared<const fv::ProfileLibrary>(profileFolders);
        for (const auto& problem : profiles->problems())
            std::cerr << "fvoyager-server: profile " << problem.file.string() << " not taken in: " << problem.message << "\n";

        fv::io::FormatPlugins::shared().add(fv::pluginFolders(executableDirectory()));

        TargetStore store;
        store.setFileRoots(rootPaths);
        store.setProfiles(std::move(profiles));
        // No dispatcher: requests run on the server thread, the only one
        // touching the store.
        RemoteServer server(store, {}, options);
        store.setListener([&](const std::string& t, TargetEvent e) { server.notifyTarget(t, e); });
        store.setRegionsListener([&](const std::string& t) { server.notifyRegions(t); });

        std::signal(SIGINT, onSignal);
        std::signal(SIGTERM, onSignal);
        std::cout << server.connectionFilePath().string() << std::endl;
        std::cerr << "fvoyager-server: serving";
        for (const std::filesystem::path& r : store.fileRoots()) std::cerr << " " << r.string();
        std::cerr << "; stop with Ctrl+C" << std::endl;
        while (!stopRequested) std::this_thread::sleep_for(std::chrono::milliseconds(200));
        std::cerr << "fvoyager-server: stopping" << std::endl;
    } catch (const std::exception& e) {
        std::cerr << "fvoyager-server: " << e.what() << "\n";
        return 1;
    }
    return 0;
}
