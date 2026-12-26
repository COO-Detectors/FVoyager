// Files as FVoyager shows them (fv::loadFile): the instrument profile's
// placement, correction, labels, readout and defaults, and what was chosen
// by hand for a file. The instrument is made up: two outputs of 4 x 3
// pixels each, B stored right to left, and a raw readout that is no image.

#include "testing.h"

#include "fv/core/FileLoad.h"
#include "fv/core/ImageDocument.h"
#include "fv/core/ImagePlane.h"
#include "fv/core/io/FitsFile.h"

#include <fitsio.h>

#include <filesystem>
#include <fstream>
#include <memory>
#include <random>
#include <string>
#include <vector>

using namespace fv;
namespace fs = std::filesystem;

namespace {

const fs::path& tempDir() {
    static const fs::path dir = [] {
        std::random_device rd;
        fs::path d = fs::temp_directory_path() / ("fvoyager-load-test-" + std::to_string(rd()));
        fs::create_directories(d);
        return d;
    }();
    return dir;
}

struct Hdu {
    const char* name;
    int first;   ///< pixel (x, y) is first + x + 10 y
};

/// An exposure of the made-up instrument: 6 x 3 pixels per output, the
/// first two of a line being the prescan.
std::string writeFile(const char* name, const std::vector<Hdu>& hdus, const char* instrument = "TWOAMP") {
    const std::string path = (tempDir() / name).string();
    fitsfile* f = nullptr;
    int status = 0;
    fits_create_file(&f, ("!" + path).c_str(), &status);
    fits_create_img(f, BYTE_IMG, 0, nullptr, &status);
    fits_update_key_str(f, "INSTRUME", instrument, nullptr, &status);
    for (const Hdu& hdu : hdus) {
        long axes[2] = {6, 3};
        fits_create_img(f, LONG_IMG, 2, axes, &status);
        std::vector<int> pixels;
        for (int y = 0; y < 3; ++y)
            for (int x = 0; x < 6; ++x) pixels.push_back(hdu.first + x + 10 * y);
        fits_write_img(f, TINT, 1, 18, pixels.data(), &status);
        fits_update_key_str(f, "EXTNAME", hdu.name, nullptr, &status);
    }
    fits_close_file(f, &status);
    FV_CHECK(status == 0);
    return path;
}

const char* const kProfile = R"(
version = 1
id = "two"
name = "Two outputs"
[match]
header.INSTRUME = "TWOAMP"
[detector_types.t]
size = [8, 3]
pitch_um = 10
outputs.A = { columns = [0, 3], serial_prescan = 2 }
outputs.B = { columns = [4, 7], corner = "bottom-right", serial_prescan = 2 }
[layout]
detector = "{INSTRUME}"
output = "{EXTNAME:AMP*}"
exclude = ["RAW"]
[layout.detectors]
TWOAMP = { type = "t" }
[labels]
layer = "out {EXTNAME:AMP*}"
[sections]
ignore = ["BIASSEC"]
[values]
expression = "x / 2"
[defaults]
hidden = ["AMPB"]
)";

LoadContext context(const std::vector<std::string>& profiles = {kProfile}) {
    static int made = 0;
    const fs::path folder = tempDir() / ("profiles" + std::to_string(made++));
    fs::create_directories(folder);
    for (std::size_t i = 0; i < profiles.size(); ++i)
        std::ofstream(folder / ("p" + std::to_string(i) + ".toml"), std::ios::binary) << profiles[i];
    LoadContext c;
    c.profiles = std::make_shared<ProfileLibrary>(std::vector<fs::path>{folder});
    FV_CHECK(c.profiles->problems().empty() && c.profiles->profiles().size() == profiles.size());
    return c;
}

double pixel(const Layer& layer, std::size_t x, std::size_t y) {
    return layer.document ? sampleAt(planeView(*layer.document), x, y).value_or(-1.0) : -1.0;
}

bool mentions(const std::vector<std::string>& notes, const std::string& what) {
    for (const std::string& n : notes)
        if (n.find(what) != std::string::npos) return true;
    return false;
}

const std::vector<Hdu> kExposure = {{"AMPA", 100}, {"AMPB", 200}, {"RAW", 1000}};

void testMosaic() {
    io::FitsFile file = io::FitsFile::open(writeFile("two.fits", kExposure));
    std::vector<std::string> notes;
    const LoadedFile out = loadFile(context(), {{&file}, {}, nullptr, false}, notes);
    FV_CHECK(notes.empty());
    FV_CHECK(!out.hdu && out.file == file.path() && out.mosaicFiles.empty() && out.name == "two");
    FV_CHECK(out.frame.layoutName() == "Two outputs");
    FV_CHECK(out.frame.layers().size() == 2);   // not RAW
    if (out.frame.layers().size() != 2) return;
    const Layer& a = out.frame.layers()[0];
    const Layer& b = out.frame.layers()[1];
    FV_CHECK(a.label == "out A" && b.label == "out B");
    FV_CHECK((a.crop == PixelRect{2, 5, 0, 2}) && (b.crop == PixelRect{2, 5, 0, 2}));
    FV_CHECK((a.scan == ScanOrder{}) && a.ccd && a.ccd->serialPrescan == 2);
    FV_CHECK(a.ignoredSections == std::vector<std::string>{"BIASSEC"});
    FV_CHECK_NEAR(pixel(a, 3, 1), 113.0 / 2, 1e-6);
    FV_CHECK_NEAR(pixel(b, 5, 2), 225.0 / 2, 1e-6);
    FV_CHECK(a.values && a.values->applied && appliedValues(out.frame) == "x / 2");
    // B's first image pixel is at the right edge.
    const auto [bx, by] = b.toFrame.apply(2, 0);
    const auto [ax, ay] = a.toFrame.apply(5, 0);
    FV_CHECK_NEAR(bx - ax, 4.0, 1e-9);
    FV_CHECK_NEAR(by - ay, 0.0, 1e-9);
    // How it starts out.
    FV_CHECK(out.start.settings.world && out.start.settings.world->profile);
    FV_CHECK(out.start.visible && out.start.visible->at("AMPA") && !out.start.visible->at("AMPB"));
}

void testOneEntry() {
    io::FitsFile file = io::FitsFile::open(writeFile("two.fits", kExposure));
    io::FitsFile other = io::FitsFile::open(writeFile("other.fits", kExposure));
    io::FitsFile plain = io::FitsFile::open(writeFile("plain.fits", {{"AMPA", 100}}, "SOMETHING ELSE"));
    const LoadContext c = context();
    std::vector<std::string> notes;

    const LoadedFile b = loadFile(c, {{&file}, 2, nullptr, false}, notes);
    FV_CHECK(b.hdu == 2 && b.name == "two[AMPB]" && b.frame.layers().size() == 1);
    FV_CHECK_NEAR(pixel(b.frame.layers().front(), 0, 0), 100.0, 1e-6);
    FV_CHECK((b.frame.layers().front().scan == ScanOrder{}) && b.frame.layers().front().ccd);
    FV_CHECK(!b.start.settings.world);   // no focal plane for one output

    // Not an image of the detector: as stored.
    const LoadedFile raw = loadFile(c, {{&file}, 3, nullptr, false}, notes);
    FV_CHECK_NEAR(pixel(raw.frame.layers().front(), 0, 0), 1000.0, 1e-6);
    FV_CHECK(!raw.frame.layers().front().values && !raw.frame.layers().front().ccd);

    // No image there: an empty frame, whose header there is to show.
    const LoadedFile primary = loadFile(c, {{&file}, 0, nullptr, false}, notes);
    FV_CHECK(primary.frame.empty() && primary.hdu == 0);

    // An entry of another of the files, by that file's own profile.
    const LoadedFile there = loadFile(c, {{&file, &other}, 1, &other, false}, notes);
    FV_CHECK(there.file == other.path() && there.name == "other[AMPA]" && there.mosaicFiles.size() == 2);
    const LoadedFile without = loadFile(c, {{&file, &plain}, 1, &plain, false}, notes);
    FV_CHECK_NEAR(pixel(without.frame.layers().front(), 0, 0), 100.0, 1e-6);

    // A file with one image is that image, no mosaic; no profile matches it.
    const LoadedFile single = loadFile(c, {{&plain}, {}, nullptr, false}, notes);
    FV_CHECK(single.hdu == 1 && single.name == "plain" && appliedValues(single.frame).empty());
    FV_CHECK(notes.empty());

    bool threw = false;
    try {
        loadFile(c, {{&file}, 9, nullptr, false}, notes);
    } catch (const std::exception&) {
        threw = true;
    }
    FV_CHECK(threw);
}

void testChoices() {
    io::FitsFile file = io::FitsFile::open(writeFile("two.fits", kExposure));
    LoadContext c = context();
    FileChoices& chosen = c.choices[file.path()];
    std::vector<std::string> notes;

    chosen.valuesAsStored = true;
    const LoadedFile stored = loadFile(c, {{&file}, {}, nullptr, false}, notes);
    FV_CHECK_NEAR(pixel(stored.frame.layers().front(), 0, 0), 100.0, 1e-6);
    FV_CHECK(appliedValues(stored.frame).empty() && stored.frame.layers().front().values);   // noted, not applied
    chosen.valuesAsStored = false;

    chosen.untrimmed = true;
    const LoadedFile whole = loadFile(c, {{&file}, {}, nullptr, false}, notes);
    FV_CHECK(!whole.frame.layers().front().crop && !whole.start.settings.world);
    FV_CHECK(mentions(notes, "two.fits: outputs shown whole"));
    chosen.untrimmed = false;
    notes.clear();

    chosen.profile = "";   // none
    FV_CHECK(!profileFor(c, file));
    const LoadedFile none = loadFile(c, {{&file}, {}, nullptr, false}, notes);
    FV_CHECK(none.frame.layers().size() == 3 && none.frame.layoutName() != "Two outputs" && notes.empty());

    chosen.profile = "gone";
    std::string note;
    const Profile* best = profileFor(c, file, &note);
    FV_CHECK(best && best->id() == "two" && note.find("(gone) is gone") != std::string::npos);

    c.profiles.reset();
    FV_CHECK(!profileFor(c, file));
}

void testProblems() {
    io::FitsFile file = io::FitsFile::open(writeFile("two.fits", kExposure));
    std::vector<std::string> notes;
    // The same again under another name: a tie, which is said.
    std::string twin = kProfile;
    twin.replace(twin.find("\"two\""), 5, "\"twin\"");
    loadFile(context({kProfile, twin}), {{&file}, {}, nullptr, false}, notes);
    FV_CHECK(mentions(notes, "other profiles match as well"));
    notes.clear();

    // An output it does not know: placed otherwise, with its correction.
    io::FitsFile odd = io::FitsFile::open(writeFile("odd.fits", {{"AMPA", 100}, {"AMPQ", 200}}));
    const LoadedFile out = loadFile(context(), {{&odd}, {}, nullptr, false}, notes);
    FV_CHECK(mentions(notes, "odd.fits: profile Two outputs does not fit this file"));
    FV_CHECK(!out.start.settings.world && appliedValues(out.frame) == "x / 2");
    notes.clear();

    // An expression that cannot be used: as stored, and said.
    std::string wrong = kProfile;
    wrong.replace(wrong.find("x / 2"), 5, "x - d");
    const LoadedFile bad = loadFile(context({wrong}), {{&file}, {}, nullptr, false}, notes);
    FV_CHECK(mentions(notes, "values are as stored") && !bad.frame.layers().front().values->problem.empty());
    FV_CHECK_NEAR(pixel(bad.frame.layers().front(), 0, 0), 100.0, 1e-6);
}

void testSeveralFiles() {
    io::FitsFile one = io::FitsFile::open(writeFile("one.fits", {{"AMPA", 100}}));
    io::FitsFile two = io::FitsFile::open(writeFile("two.fits", {{"AMPB", 200}}));
    std::vector<std::string> notes;
    const LoadedFile out = loadFile(context(), {{&one, &two}, {}, nullptr, false}, notes);
    FV_CHECK(out.name == "one +1 file(s)" && out.file == one.path());
    FV_CHECK((out.mosaicFiles == std::vector<std::string>{one.path(), two.path()}));
    FV_CHECK(out.frame.layoutName() == "Two outputs" && out.frame.layers().size() == 2 && notes.empty());
}

} // namespace

int main() {
    fv::test::run("a mosaic by its profile", testMosaic);
    fv::test::run("one entry", testOneEntry);
    fv::test::run("what was chosen by hand", testChoices);
    fv::test::run("what could not be used", testProblems);
    fv::test::run("several files", testSeveralFiles);
    std::error_code ec;
    fs::remove_all(tempDir(), ec);
    return fv::test::report();
}
