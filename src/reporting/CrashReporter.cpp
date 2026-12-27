#include "fv/reporting/CrashReporter.h"

#include "fv/core/BuildInfo.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <mutex>
#include <set>
#include <system_error>

#if FV_HAVE_SENTRY
#include <sentry.h>
#endif

namespace fv::reporting {

namespace {

[[maybe_unused]] std::string_view dsn(Program program) {
    return program == Program::Viewer ? std::string_view(FV_SENTRY_DSN_VIEWER) : std::string_view(FV_SENTRY_DSN_SERVER);
}

std::filesystem::path fromEnvironment(const char* name) {
    const char* value = std::getenv(name);
    return value ? std::filesystem::path(value) : std::filesystem::path();
}

} // namespace

std::filesystem::path databaseDirectory(Program program) {
    const char* leaf = program == Program::Viewer ? "viewer" : "server";
#ifdef _WIN32
    std::filesystem::path base = fromEnvironment("LOCALAPPDATA");
    return base.empty() ? base : base / "FVoyager" / "crash-reports" / leaf;
#elif defined(__APPLE__)
    std::filesystem::path base = fromEnvironment("HOME");
    return base.empty() ? base : base / "Library" / "Caches" / "FVoyager" / "crash-reports" / leaf;
#else
    std::filesystem::path base = fromEnvironment("XDG_STATE_HOME");
    if (!base.is_absolute()) {
        base = fromEnvironment("HOME");
        if (base.empty()) return base;
        base = base / ".local" / "state";
    }
    return base / "fvoyager" / "crash-reports" / leaf;
#endif
}

std::string scrub(std::string_view message) {
    std::string out;
    std::size_t i = 0;
    const auto alnum = [&](std::size_t k) {
        return k < message.size() && std::isalnum(static_cast<unsigned char>(message[k])) != 0;
    };
    while (i < message.size()) {
        const char c = message[i];
        // Quoted text, up to the last such quote on the line: a file name may
        // hold a quote itself. An apostrophe inside a word opens nothing.
        if (c == '"' || c == '`' || (c == '\'' && !(i > 0 && alnum(i - 1)))) {
            const std::size_t line = std::min(message.find('\n', i), message.size());
            const std::size_t close = message.substr(0, line).find_last_of(c == '`' ? "`'" : std::string_view(&c, 1));
            out += "<...>";
            i = close != std::string_view::npos && close > i ? close + 1 : line;
            continue;
        }
        if (std::isspace(static_cast<unsigned char>(c)) != 0) {
            out += c;
            ++i;
            continue;
        }
        // A word: a path (a slash), or a name with an extension.
        std::size_t end = i;
        bool names = false;
        while (end < message.size() && std::isspace(static_cast<unsigned char>(message[end])) == 0) {
            const char w = message[end];
            // A quote ends the word, but not an apostrophe inside it.
            if (w == '"' || w == '`' || (w == '\'' && !(end > 0 && alnum(end - 1)))) break;
            if (w == '/' || w == '\\' || w == '~') names = true;
            if (w == '.' && end > i && end + 1 < message.size() &&
                std::isalpha(static_cast<unsigned char>(message[end + 1])) != 0)
                names = true;
            ++end;
        }
        out += names ? std::string_view("<...>") : message.substr(i, end - i);
        i = end;
    }
    return out;
}

#if FV_HAVE_SENTRY

namespace {

struct State {
    std::mutex mutex;
    bool running = false;
    std::set<std::string> sent;   // one entry per different error
};

State& state() {
    static State s;
    return s;
}

} // namespace

bool available(Program program) { return !dsn(program).empty(); }

bool running() {
    const std::lock_guard lock(state().mutex);
    return state().running;
}

bool start(Program program) {
    State& s = state();
    const std::lock_guard lock(s.mutex);
    if (s.running) return true;
    if (!available(program)) return false;
    const std::filesystem::path database = databaseDirectory(program);
    std::error_code ec;
    if (database.empty() || (std::filesystem::create_directories(database, ec), ec)) return false;

    sentry_options_t* options = sentry_options_new();
    sentry_options_set_dsn(options, std::string(dsn(program)).c_str());
#ifdef _WIN32
    sentry_options_set_database_pathw(options, database.c_str());
#else
    sentry_options_set_database_path(options, database.c_str());
#endif
    const std::string release = "fvoyager@" + fv::version();
    sentry_options_set_release(options, release.c_str());
    // Between releases, versions are X.Y.Z.postN+gHASH (FVGitVersion.cmake).
    sentry_options_set_environment(options, release.find("post") == std::string::npos ? "release" : "development");
    // Crashes and errors only: no usage pings, no trail of what was done.
    sentry_options_set_auto_session_tracking(options, 0);
    sentry_options_set_max_breadcrumbs(options, 0);
    // Without a network, reports wait here for a later run.
    sentry_options_set_http_retry(options, 1);
    sentry_options_set_cache_max_items(options, 10);
#if FV_SENTRY_NATIVE
    // Which functions were running, and no memory: a minidump, even of the
    // stacks only, holds the environment (with any passwords and tokens in it)
    // and the command line.
    sentry_options_set_crash_reporting_mode(options, SENTRY_CRASH_REPORTING_MODE_NATIVE);
#endif
    s.running = sentry_init(options) == 0;
    return s.running;
}

void stop() {
    State& s = state();
    const std::lock_guard lock(s.mutex);
    if (!s.running) return;
    s.running = false;
    sentry_close();
}

void reportError(const ErrorReport& error) {
    const std::string message = scrub(error.message);
    State& s = state();
    const std::lock_guard lock(s.mutex);
    if (!s.running || s.sent.size() >= static_cast<std::size_t>(kMaxErrors)) return;
    if (!s.sent.insert(error.type + '\n' + error.request + '\n' + message).second) return;
    sentry_value_t event = sentry_value_new_event();
    sentry_event_add_exception(event, sentry_value_new_exception(error.type.c_str(), message.c_str()));
    sentry_value_t tags = sentry_value_new_object();
    if (!error.request.empty()) sentry_value_set_by_key(tags, "request", sentry_value_new_string(error.request.c_str()));
    if (!error.version.empty())
        sentry_value_set_by_key(tags, "failed_in", sentry_value_new_string(error.version.c_str()));
    sentry_value_set_by_key(event, "tags", tags);
    sentry_capture_event(event);
}

#else

bool available(Program) { return false; }
bool running() { return false; }
bool start(Program) { return false; }
void stop() {}
void reportError(const ErrorReport&) {}

#endif

void crashOnPurpose() {
    // Through a volatile pointer, so the compiler cannot see it coming. Not
    // address 0, which some compilers turn into a trap instruction.
    volatile std::uintptr_t address = 8;
    *reinterpret_cast<volatile int*>(address) = 42;   // NOLINT: the point
}

} // namespace fv::reporting
