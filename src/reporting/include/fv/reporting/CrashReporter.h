#pragma once

// Crash and error reports, sent to sentry.io (docs/DESIGN.md §10, Crash
// reports). Only in builds given a DSN (FV_SENTRY_DSN_VIEWER and
// FV_SENTRY_DSN_SERVER, as the released packages are): in every other build
// available() is false and the rest does nothing.
//
// Nothing is collected, written or sent before start(), which the programs
// call only once the user has agreed. A report names the functions
// running, and holds none of the program's memory (docs/manual/crash-reports.md).

#include <filesystem>
#include <string>
#include <string_view>

namespace fv::reporting {

/// Each program reports to its own Sentry project.
enum class Program { Viewer, Server };

/// Whether this build can send reports for `program`.
bool available(Program program);

/// Where reports wait to be sent: a folder of the user's local state.
std::filesystem::path databaseDirectory(Program program);

/// Starts catching crashes, and sends reports left by earlier runs. False if
/// not available or if it could not start. Does nothing if already running.
bool start(Program program);
/// Stops catching crashes, after giving reports a moment to go out.
void stop();
bool running();

/// An unexpected error the program caught and survived.
struct ErrorReport {
    std::string type;      ///< the exception's class
    std::string message;   ///< scrubbed before it is sent
    std::string request;   ///< the API request it answered ("open_file"), if any
    std::string version;   ///< of the program it happened in
};
/// Sends `error`, unless not running, or the same error was sent before in
/// this run, or kMaxErrors were. Any thread.
void reportError(const ErrorReport& error);
inline constexpr int kMaxErrors = 20;

/// `message` with what could name the user's files taken out: quoted text,
/// and words that look like a path or a file name.
std::string scrub(std::string_view message);

/// Crashes the program, to test reporting (the hidden --crash-test option).
void crashOnPurpose();

} // namespace fv::reporting
