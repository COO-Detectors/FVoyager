// Files as FVoyager shows them (fv::loadFile): the instrument profile's
// placement, correction, labels, readout and defaults, and what was chosen
// by hand for a file. The instrument is made up: two outputs of 4 x 3
// pixels each, B stored right to left, and a raw readout that is no image.

#include "testing.h"

#include "fv/core/FileLoad.h"
#include "fv/core/ImageDocument.h"
#include "fv/core/ImagePlane.h"
#include "fv/core/io/FitsFile.h"
#include "fv/core/remote/RemoteClient.h"
#include "fv/core/remote/RemoteServer.h"
#include "fv/core/remote/TargetStore.h"

#include <fitsio.h>

#include <algorithm>
#include <chrono>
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

/// Whether `f` fails with a request error.
template <typename F>
bool errorOf(F&& f) {
    try {
        f();
    } catch (const remote::RemoteError&) {
        return true;
    }
    return false;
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

// An image that holds several outputs: a layer for each.
const char* const kSplitProfile = R"(
version = 1
id = "split"
name = "Two in one"
[match]
header.INSTRUME = "TWOAMP"
[split]
columns = 2
x_order = "alternate"
y_order = "forward"
names = "o{n}"
images = ["AMP*"]
[labels]
layer = "{EXTNAME:AMP*}-{OUTNAME}"
[values]
expression = "x / 2"
[defaults]
hidden = ["*o2"]
)";

/// Its outputs placed on a detector, one pixel of prescan each.
const char* const kSplitLayout = R"(
[detector_types.t]
size = [4, 3]
pitch_um = 10
outputs.o1 = { columns = [0, 1], serial_prescan = 1 }
outputs.o2 = { columns = [2, 3], corner = "bottom-right", serial_prescan = 1 }
[layout]
detector = "{INSTRUME}"
output = "{OUTNAME}"
[layout.detectors]
TWOAMP = { type = "t" }
)";

void testSplitEntry() {
    io::FitsFile file = io::FitsFile::open(writeFile("one.fits", {{"AMPA", 100}}));
    std::vector<std::string> notes;
    LoadContext c = context({kSplitProfile});
    const LoadedFile out = loadFile(c, {{&file}, {}, nullptr, true}, notes);
    FV_CHECK(notes.empty() && out.hdu == 1 && out.name == "one" && out.profile.id == "split");
    FV_CHECK(out.frame.layers().size() == 2);
    if (out.frame.layers().size() != 2) return;
    const Layer& a = out.frame.layers()[0];
    const Layer& b = out.frame.layers()[1];
    FV_CHECK(a.name == "o1" && b.name == "o2" && b.label == "A-o2");
    FV_CHECK(b.source.output == "o2" && b.source.hdu == 1 && b.source.displayName() == "one.fits[1] o2");
    FV_CHECK((a.scan == ScanOrder{}) && (b.scan == ScanOrder{}) && !a.ccd);
    // Each starts with the pixel read first, and is where it was.
    FV_CHECK_NEAR(pixel(a, 0, 1), 110.0 / 2, 1e-6);
    FV_CHECK_NEAR(pixel(b, 0, 1), 115.0 / 2, 1e-6);
    FV_CHECK(b.toFrame.apply(0, 1) == std::pair(5.0, 1.0) && b.toFrame.apply(2, 0) == std::pair(3.0, 0.0));
    FV_CHECK(out.start.visible && out.start.visible->at("o1") && !out.start.visible->at("o2"));
    FV_CHECK(!out.start.settings.world);

    // No profile: whole.
    c.choices[file.path()].profile = "";
    FV_CHECK(loadFile(c, {{&file}, {}, nullptr, false}, notes).frame.layers().size() == 1 && notes.empty());
}

void testSplitMosaic() {
    io::FitsFile file = io::FitsFile::open(writeFile("two.fits", kExposure));
    std::vector<std::string> notes;
    const LoadedFile out = loadFile(context({kSplitProfile}), {{&file}, {}, nullptr, true}, notes);
    std::string names;
    for (const Layer& l : out.frame.layers()) names += l.name + ",";
    FV_CHECK(names == "AMPA o1,AMPA o2,AMPB o1,AMPB o2,RAW," && notes.empty() && !out.hdu);
    const LoadedFile none = loadFile(context({"version = 1\nid = \"n\"\n"}), {{&file}, {}, nullptr, false}, notes);
    const Bounds x = out.frame.bounds(), y = none.frame.bounds();
    FV_CHECK(x.xMin == y.xMin && x.xMax == y.xMax && x.yMin == y.yMin && x.yMax == y.yMax);
    // One of the images on its own is split too.
    const LoadedFile entry = loadFile(context({kSplitProfile}), {{&file}, 2, nullptr, false}, notes);
    FV_CHECK(entry.frame.layers().size() == 2 && entry.name == "two[AMPB]");
    FV_CHECK(loadFile(context({kSplitProfile}), {{&file}, 3, nullptr, false}, notes).frame.layers().size() == 1);
}

void testSplitLayout() {
    io::FitsFile file = io::FitsFile::open(writeFile("one.fits", {{"AMPA", 100}}));
    std::vector<std::string> notes;
    LoadContext c = context({std::string(kSplitProfile) + kSplitLayout});
    const LoadedFile out = loadFile(c, {{&file}, {}, nullptr, false}, notes);
    FV_CHECK(notes.empty() && out.frame.layoutName() == "Two in one" && out.frame.layers().size() == 2);
    if (out.frame.layers().size() != 2) return;
    const Layer& b = out.frame.layers()[1];
    FV_CHECK((b.crop == PixelRect{1, 2, 0, 2}) && b.ccd && b.ccd->serialPrescan == 1);
    FV_CHECK(b.toFrame.apply(1, 0) == std::pair(3.0, 0.0));
    FV_CHECK(out.start.settings.world && out.start.settings.world->profile);
    c.choices[file.path()].untrimmed = true;
    const LoadedFile whole = loadFile(c, {{&file}, {}, nullptr, false}, notes);
    FV_CHECK(!whole.frame.layers()[0].crop && !whole.start.settings.world && mentions(notes, "spread apart"));
    notes.clear();

    // A mosaic whose images are not all known: in place, and said.
    io::FitsFile two = io::FitsFile::open(writeFile("two.fits", kExposure));
    std::string odd = std::string(kSplitProfile) + kSplitLayout;
    odd.replace(odd.find("outputs.o2"), 10, "outputs.o3");
    const LoadedFile in = loadFile(context({odd}), {{&two}, {}, nullptr, false}, notes);
    FV_CHECK(in.frame.layers().size() == 5 && mentions(notes, "does not fit this file") && !in.start.settings.world);
    notes.clear();
    const LoadedFile one = loadFile(context({odd}), {{&file}, {}, nullptr, false}, notes);
    FV_CHECK(one.frame.layers().size() == 2 && mentions(notes, "does not fit this file") && !one.start.settings.world);
}

void testSplitProblems() {
    io::FitsFile file = io::FitsFile::open(writeFile("one.fits", {{"AMPA", 100}}));
    const auto loaded = [&](const std::string& from, const std::string& to, const std::string& note) {
        std::string text = kSplitProfile;
        text.replace(text.find(from), from.size(), to);
        std::vector<std::string> notes;
        const LoadedFile out = loadFile(context({text}), {{&file}, {}, nullptr, false}, notes);
        return out.frame.layers().size() == 1 && notes.size() == 1 && mentions(notes, note);
    };
    FV_CHECK(loaded("columns = 2", "columns = 4", "do not divide into 4"));
    FV_CHECK(loaded("columns = 2", "columns = 1", "needs columns or rows"));
    FV_CHECK(loaded("columns = 2", "columns = 2.5", "whole number"));
    FV_CHECK(loaded("columns = 2", "column = 2", "unknown setting \"column\""));
    FV_CHECK(loaded("\"alternate\"", "\"sideways\"", "x_order must be"));
    FV_CHECK(loaded("[\"AMP*\"]", "\"AMP*\"", "images must be a list"));
}

// Files opened on a server: by the profiles a viewer sends, or its own.
void testOnServer() {
    using namespace fv::remote;
    const std::string path = writeFile("two.fits", kExposure);
    TargetStore store;
    store.setFileRoots({tempDir()});
    std::vector<TargetEvent> events;
    store.setListener([&](const std::string&, TargetEvent e) { events.push_back(e); });
    ServerOptions options;
    options.publishConnectionFile = false;
    RemoteServer server(store, {}, options);
    RemoteClient client(server.connection(), std::chrono::milliseconds(5000));
    const auto open = [&](OpenFileCommand command) {
        command.path = path;
        return client.openFile(command);
    };
    const auto value = [&](const char* layer) {   // pixel (3, 1)
        for (const LayerData& d : client.data("two.fits", layer)) return d.image.At(3, 1).As<double>();
        return -1.0;
    };

    // No profiles at all: as stored, RAW included.
    TargetSummary s = open({});
    FV_CHECK(s.layers.size() == 3 && s.profile && s.profile->id.empty() && !s.profile->byHand);
    FV_CHECK_NEAR(value("AMPA"), 113.0, 1e-9);

    // A viewer's.
    OpenFileCommand command;
    command.profiles = context().profiles->texts();
    events.clear();
    s = open(command);
    FV_CHECK((s.layers == std::vector<std::string>{"AMPA", "AMPB"}) && s.layout == "Two outputs");
    FV_CHECK(s.profile && s.profile->id == "two" && s.profile->name == "Two outputs" && s.profile->notes.empty());
    FV_CHECK(s.worldSource == WorldSource::Profile);
    FV_CHECK(std::find(events.begin(), events.end(), TargetEvent::Settings) != events.end());
    FV_CHECK_NEAR(value("AMPA"), 56.5, 1e-6);
    std::vector<LayerInfo> g = client.geometry("two.fits");
    FV_CHECK(g.size() == 2);
    if (g.size() != 2) return;
    FV_CHECK(g[1].label == "out B" && g[1].hidden && !g[0].hidden && (g[1].crop == PixelRect{2, 5, 0, 2}));
    FV_CHECK(g[1].scan == ScanOrder{});   // stored as read out
    Target& kept = *store.find("two.fits");
    kept.frame.layers()[1].scan = ScanOrder{true, false, true};
    FV_CHECK((client.geometry("two.fits")[1].scan == ScanOrder{true, false, true}));
    FV_CHECK(g[0].ccd && g[0].ccd->serialPrescan == 2 && g[0].ccd->columns == 4 && g[0].ccd->rows == 3);
    FV_CHECK(g[0].ignoredSections == std::vector<std::string>{"BIASSEC"});
    FV_CHECK((g[0].values == LayerValues{"x / 2", "Two outputs", true, ""}));

    // The profile's map is said, never taken from a client, and stays.
    FrameSettings settings = client.frameSettings("two.fits").settings;
    FV_CHECK(settings.world && settings.world->profile);
    FV_CHECK(errorOf([&] { client.setFrameSettings({"two.fits", settings}); }));
    const auto map = settings.world ? settings.world->profile : std::nullopt;
    settings.world->profile.reset();
    settings.world->headerAlt = 'A';
    settings.turns = {{"AMPA", Affine2D{-1, 0, 0, 1, 0, 0}}};
    settings.trims = {{TrimMode::ShowOnly, "SOMEWHERE"}};
    client.setFrameSettings({"two.fits", settings});
    settings = client.frameSettings("two.fits").settings;
    FV_CHECK(settings.world->headerAlt == 'A' && settings.world->profile == map);

    // Opened again by a script that sends none: the same profile, and what was set stays.
    s = open({});
    FV_CHECK(s.profile->id == "two" && client.frameSettings("two.fits").settings == settings);
    // One entry and back.
    command = {};
    command.hdu = 2;
    s = open(command);
    FV_CHECK(s.hdu == 2 && s.profile->id == "two" && s.worldSource != WorldSource::Profile);
    FV_CHECK_NEAR(value("AMPB"), 106.5, 1e-6);
    s = open({});
    settings = client.frameSettings("two.fits").settings;
    FV_CHECK(!s.hdu && settings.world->profile == map && settings.trims && settings.trims->size() == 1);

    // As stored, until told otherwise.
    command = {};
    command.valuesAsStored = true;
    s = open(command);
    FV_CHECK(s.profile->valuesAsStored && s.layers.size() == 2);
    s = open({});
    FV_CHECK(s.profile->valuesAsStored);
    FV_CHECK_NEAR(value("AMPA"), 113.0, 1e-9);
    g = client.geometry("two.fits");
    FV_CHECK(g[0].values && !g[0].values->applied && g[0].values->problem.empty());

    // Whole and spread apart; none; the best again.
    command = {};
    command.untrimmed = true;
    command.valuesAsStored = false;
    s = open(command);
    FV_CHECK(s.profile->untrimmed && !s.profile->notes.empty() && !client.geometry("two.fits")[0].crop);
    FV_CHECK(!client.frameSettings("two.fits").settings.trims.has_value());   // placed anew
    command = {};
    command.profile = "";
    s = open(command);
    FV_CHECK(s.profile->byHand && s.profile->id.empty() && s.layers.size() == 3);
    FV_CHECK(open({}).profile->id.empty());
    command.profile = "two";
    command.untrimmed = false;
    s = open(command);
    FV_CHECK(s.profile->byHand && s.profile->id == "two");
    command.profile = OpenFileCommand::kBestProfile;
    s = open(command);
    FV_CHECK(!s.profile->byHand && s.profile->id == "two");
    command.profile = "other";
    FV_CHECK(errorOf([&] { open(command); }));
    FV_CHECK(open({}).profile->id == "two");   // as it was

    // Images split into their outputs, on the server.
    command = {};
    command.profiles = std::vector<std::string>{kSplitProfile};
    s = open(command);
    FV_CHECK(s.layers.size() == 5 && s.layers[1] == "AMPA o2");
    FV_CHECK(client.geometry("two.fits")[1].scan == ScanOrder{});
    for (const LayerData& d : client.data("two.fits", "AMPA o2")) FV_CHECK_NEAR(d.image.At(0, 1).As<double>(), 57.5, 1e-6);

    // A bad profile is said; the server's own are for those who send none.
    command = {};
    command.profiles = std::vector<std::string>{"nonsense"};
    s = open(command);
    FV_CHECK(s.profile->id.empty() && mentions(s.profile->notes, "not taken in"));
    TargetStore own;
    own.setFileRoots({tempDir()});
    own.setProfiles(context().profiles);
    FV_CHECK(own.openFile({path, "", {}, {}}).profile->id == "two");
    command.profiles->clear();
    command.path = path;
    FV_CHECK(own.openFile(command).profile->id.empty());
}

} // namespace

int main() {
    fv::test::run("a mosaic by its profile", testMosaic);
    fv::test::run("one entry", testOneEntry);
    fv::test::run("what was chosen by hand", testChoices);
    fv::test::run("what could not be used", testProblems);
    fv::test::run("several files", testSeveralFiles);
    fv::test::run("an image split into its outputs", testSplitEntry);
    fv::test::run("a mosaic of images split", testSplitMosaic);
    fv::test::run("split and placed by a layout", testSplitLayout);
    fv::test::run("what could not be split", testSplitProblems);
    fv::test::run("on a server", testOnServer);
    std::error_code ec;
    fs::remove_all(tempDir(), ec);
    return fv::test::report();
}
