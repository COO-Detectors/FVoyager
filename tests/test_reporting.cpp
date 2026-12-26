// Crash reports: what is taken out of messages, where reports wait, and that
// a build without a DSN does nothing. Real crashes: check_crash_reports.py.

#include "testing.h"

#include "fv/reporting/CrashReporter.h"

#include <string>

using namespace fv::reporting;

namespace {

void testScrub() {
    FV_CHECK(scrub("vector::_M_range_check: __n (which is 5) >= this->size() (which is 3)") ==
             "vector::_M_range_check: __n (which is 5) >= this->size() (which is 3)");
    FV_CHECK(scrub("cannot open '/data/night 1/a.fits': bad header") == "cannot open <...>: bad header");
    FV_CHECK(scrub("cannot open \"C:\\Data\\a.fits\"") == "cannot open <...>");
    // A quote inside the name, and one never closed.
    FV_CHECK(scrub("no 'Dan's file' here") == "no <...> here");
    FV_CHECK(scrub("no 'secret name\nnext line") == "no <...>\nnext line");
    FV_CHECK(scrub("doesn't fit: 3.5 of 2.") == "doesn't fit: 3.5 of 2.");
    FV_CHECK(scrub("read /home/me/x and flat.fits[1] at 1.5") == "read <...> and <...> at 1.5");
    FV_CHECK(scrub("~/x") == "<...>");
    FV_CHECK(scrub("") == "");
}

void testDirectories() {
    const auto viewer = databaseDirectory(Program::Viewer);
    const auto server = databaseDirectory(Program::Server);
    FV_CHECK(viewer != server);
    FV_CHECK(viewer.is_absolute());
}

void testNothingWithoutStart() {
    FV_CHECK(!running());
    reportError({"std::runtime_error", "x", "open_file", "1.0"});   // goes nowhere
    stop();
    if (!available(Program::Viewer)) FV_CHECK(!start(Program::Viewer));
    FV_CHECK(!running());
}

} // namespace

int main() {
    fv::test::run("scrub", testScrub);
    fv::test::run("directories", testDirectories);
    fv::test::run("nothing without start", testNothingWithoutStart);
    return fv::test::report();
}
