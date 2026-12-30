// Saving images (io/ImageWriter.h): what is written is read back with the
// readers, and FITS headers with CFITSIO itself.

#include "testing.h"

#include "fv/core/Error.h"
#include "fv/core/Frame.h"
#include "fv/core/ImageDocument.h"
#include "fv/core/io/DataSource.h"
#include "fv/core/io/FileCache.h"
#include "fv/core/io/FilePixels.h"
#include "fv/core/io/ImageWriter.h"
#include "fv/core/io/Mosaic.h"

#include <fitsio.h>

#include <cmath>
#include <complex>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <random>
#include <string>
#include <vector>

using namespace fv;
namespace fs = std::filesystem;

namespace {

fs::path tempDir() {
    static const fs::path dir = [] {
        std::random_device rd;
        fs::path d = fs::temp_directory_path() / ("fvoyager-writer-test-" + std::to_string(rd()));
        fs::create_directories(d);
        return d;
    }();
    return dir;
}

std::string at(const std::string& name) { return (tempDir() / name).string(); }

template <typename T>
dip::Image filled(dip::UnsignedArray sizes, dip::DataType type, const std::vector<T>& values) {
    dip::Image image(std::move(sizes), 1, type);
    for (std::size_t i = 0; i < image.NumberOfPixels(); ++i) static_cast<T*>(image.Origin())[i] = values[i % values.size()];
    return image;
}

template <typename T>
std::vector<T> valuesOf(const dip::Image& image) {
    dip::Image packed(image.Sizes(), 1, image.DataType());
    packed.Copy(image);
    const T* p = static_cast<const T*>(packed.Origin());
    return {p, p + packed.NumberOfPixels()};
}

Frame frameOf(dip::Image image, Metadata header = {}, std::string name = "image") {
    Frame frame = Frame::single(std::make_shared<ImageDocument>(std::move(image), std::move(header)));
    frame.layers().front().name = std::move(name);
    return frame;
}

std::string valueOf(const Metadata& m, const std::string& key) {
    const MetadataRecord* r = m.find(key);
    return r ? r->value : "(none)";
}

bool historyHas(const Metadata& m, const std::string& text) {
    for (const MetadataRecord& r : m.records())
        if (r.key == "HISTORY" && (r.comment + r.value).find(text) != std::string::npos) return true;
    return false;
}

template <typename Fn>
std::string refusal(Fn&& fn) {
    try {
        fn();
    } catch (const std::exception& e) {
        return e.what();
    }
    return {};
}

std::size_t filesInDir() {
    return static_cast<std::size_t>(std::distance(fs::directory_iterator(tempDir()), fs::directory_iterator{}));
}

template <typename T>
void typeRoundTrip(dip::DataType type, const std::vector<T>& values, bool fits = true) {
    for (const char* ending : {".fits", ".h5"}) {
        const std::string path = at(std::string("type") + ending);
        const dip::Image image = filled<T>({3, 2}, type, values);
        const auto save = [&] { io::writeImages(path, io::imagesToWrite(frameOf(image))); };
        if (!fits && std::string(ending) == ".fits") {
            FV_CHECK(refusal(save).find("HDF5") != std::string::npos);
            continue;
        }
        save();
        const auto file = io::openDataSource(path);
        const auto back = file->readImage(file->defaultImageHdu());
        if (back->image().DataType() != type || back->image().Sizes() != image.Sizes() ||
            valuesOf<T>(back->image()) != valuesOf<T>(image))
            fv::test::fail(__FILE__, __LINE__, std::string(type.Name()) + " did not survive " + ending);
    }
}

void testTypes() {
    typeRoundTrip<std::uint8_t>(dip::DT_UINT8, {0, 1, 127, 128, 255, 7});
    typeRoundTrip<std::int16_t>(dip::DT_SINT16, {-32768, -1, 0, 1, 32767, 7});
    typeRoundTrip<std::uint16_t>(dip::DT_UINT16, {0, 1, 32767, 32768, 65535, 7});
    typeRoundTrip<std::int32_t>(dip::DT_SINT32, {INT32_MIN, -1, 0, 1, INT32_MAX, 7});
    typeRoundTrip<std::uint32_t>(dip::DT_UINT32, {0, 1, 2147483648u, UINT32_MAX, 5, 7});
    typeRoundTrip<float>(dip::DT_SFLOAT, {-1.5f, 0.1f, 1e30f, 3.0f, 1e-30f, 7.0f});
    typeRoundTrip<double>(dip::DT_DFLOAT, {-1.5, 0.1, 1e300, 1.0 / 3.0, 1e-300, 7.0});
    typeRoundTrip<std::complex<float>>(dip::DT_SCOMPLEX, {{1, 2}, {3, -4}, {0, 1}, {5, 6}, {7, 8}, {9, 0}}, false);
}

/// Types the readers may widen: the values must be the same.
void testWideTypes() {
    const std::vector<std::int64_t> big{INT64_MIN + 1, -1, 0, 1, INT64_MAX, 7};
    const std::string fits = at("wide.fits");
    io::writeImages(fits, io::imagesToWrite(frameOf(filled<std::int64_t>({3, 2}, dip::DT_SINT64, big))));
    fitsfile* f = nullptr;
    int status = 0, anyNull = 0, type = 0;
    std::vector<LONGLONG> back(6);
    fits_open_diskfile(&f, fits.c_str(), READONLY, &status);
    fits_get_img_type(f, &type, &status);
    fits_read_img(f, TLONGLONG, 1, 6, nullptr, back.data(), &anyNull, &status);
    fits_close_file(f, &status);
    FV_CHECK(status == 0 && type == LONGLONG_IMG);
    FV_CHECK(std::equal(back.begin(), back.end(), big.begin(), [](LONGLONG a, std::int64_t b) { return a == b; }));

    const std::string bytes = at("sbyte.fits");
    io::writeImages(bytes, io::imagesToWrite(frameOf(filled<std::int8_t>({3, 2}, dip::DT_SINT8, {-128, -1, 0, 1, 127, 7}))));
    const auto image = io::openDataSource(bytes)->readImage(0);
    FV_CHECK(image->image().At(0, 0).As<double>() == -128.0 && image->image().At(1, 1).As<double>() == 127.0);
}

/// A value with more digits than a float, text that looks like a number, a
/// text longer than a card, a long keyword, and comments.
Metadata richHeader() {
    Metadata m;
    m.append({"SIMPLE", "T", ""});
    m.append({"BITPIX", "-64", ""});
    m.append({"NAXIS1", "999", ""});
    m.append({"BSCALE", "2.5", ""});
    m.append({"BZERO", "100", ""});
    m.append({"CRVAL1", "123.45678901234567", "[deg] position"});
    m.append({"CRPIX1", "10.5", ""});
    m.append({"EXPTIME", "30", "[s]"});
    m.append({"BIAS_ON", "T", ""});
    m.append({"RUNID", "0042", "a name, not a number", true});
    m.append({"OBJECT", "O'Neill 7", "", true});
    m.append({"NOTES", std::string(150, 'x') + "end", "long", true});
    m.append({"Temp.Sensor.One", "4.5", ""});
    m.append({"COMMENT", "", "first remark"});
    m.append({"COMMENT", "", "second remark"});
    return m;
}

void testFitsHeader() {
    const std::string path = at("header.fits");
    io::writeImages(path, io::imagesToWrite(frameOf(filled<float>({3, 2}, dip::DT_SFLOAT, {1, 2, 3, 4, 5, 6}), richHeader())));

    fitsfile* f = nullptr;
    int status = 0;
    fits_open_diskfile(&f, path.c_str(), READONLY, &status);
    char value[FLEN_VALUE] = {}, comment[FLEN_COMMENT] = {};
    const auto raw = [&](const char* key) {
        fits_read_keyword(f, key, value, comment, &status);
        return std::string(value);
    };
    FV_CHECK(raw("NAXIS1") == "3" && raw("BITPIX") == "-32");
    FV_CHECK(raw("CRVAL1") == "123.45678901234567");
    FV_CHECK(std::string(comment) == "[deg] position");
    FV_CHECK(raw("EXPTIME") == "30" && raw("BIAS_ON") == "T");
    FV_CHECK(raw("RUNID").starts_with("'0042"));
    FV_CHECK(raw("Temp.Sensor.One") == "4.5");
    char* text = nullptr;
    fits_read_key_longstr(f, "NOTES", &text, nullptr, &status);
    FV_CHECK(status == 0 && text && std::string(text) == std::string(150, 'x') + "end");
    fits_free_memory(text, &status);
    fits_read_key(f, TSTRING, "OBJECT", value, nullptr, &status);
    FV_CHECK(std::string(value) == "O'Neill 7");
    FV_CHECK(status == 0);
    fits_read_keyword(f, "BSCALE", value, comment, &status);
    FV_CHECK(status == KEY_NO_EXIST);   // the pixels are written as they are
    status = 0;
    fits_close_file(f, &status);

    // Saved again, nothing changes: the long text is one again, no card twice.
    const auto file = io::openDataSource(path);
    const std::string again = at("again.fits");
    Frame frame = Frame::single(file->readImage(0));
    io::writeImages(again, io::imagesToWrite(frame));
    char* kept = nullptr;
    fits_open_diskfile(&f, again.c_str(), READONLY, &status);
    fits_read_key_longstr(f, "NOTES", &kept, comment, &status);
    FV_CHECK(status == 0 && kept && std::string(kept) == std::string(150, 'x') + "end" && std::string(comment) == "long");
    fits_free_memory(kept, &status);
    fits_close_file(f, &status);
    const Metadata one = file->readHeader(0), two = io::openDataSource(again)->readHeader(0);
    const auto count = [](const Metadata& m, const std::string& key) {
        std::size_t n = 0;
        for (const MetadataRecord& r : m.records()) n += r.key == key;
        return n;
    };
    for (const char* key : {"CRVAL1", "RUNID", "NOTES", "CONTINUE", "LONGSTRN", "NAXIS1", "EXPTIME"})
        if (count(one, key) != count(two, key) || valueOf(one, key) != valueOf(two, key))
            fv::test::fail(__FILE__, __LINE__, std::string(key) + " changed: " + std::to_string(count(two, key)) + " x " + valueOf(two, key) + ", was " + std::to_string(count(one, key)) + " x " + valueOf(one, key));
    FV_CHECK(count(one, "CONTINUE") >= 1 && count(one, "COMMENT") == count(two, "COMMENT"));
}

void testHdf5Header() {
    const std::string path = at("header.h5");
    Metadata header = richHeader();
    header.append({"SITE", "Mauna K\xC3\xA9" "a", "", true});
    io::writeImages(path, io::imagesToWrite(frameOf(filled<float>({3, 2}, dip::DT_SFLOAT, {1, 2, 3, 4, 5, 6}), header, "/raw/ccd1")));
    const auto file = io::openDataSource(path);
    const int entry = file->findHdu("/raw/ccd1");
    FV_CHECK(entry >= 0);
    if (entry < 0) return;
    const Metadata back = file->readHeader(entry);
    FV_CHECK(back.number("CRVAL1") == 123.45678901234567);
    FV_CHECK(back.number("EXPTIME") == 30.0);
    FV_CHECK(valueOf(back, "RUNID") == "0042" && back.find("RUNID")->text && !back.find("EXPTIME")->text);
    FV_CHECK(valueOf(back, "NOTES") == std::string(150, 'x') + "end");
    FV_CHECK(valueOf(back, "SITE") == "Mauna K\xC3\xA9" "a");
    FV_CHECK(valueOf(back, "COMMENT").find("first remark") != std::string::npos &&
             valueOf(back, "COMMENT").find("second remark") != std::string::npos);
    FV_CHECK(!back.find("BSCALE") && !back.find("BITPIX"));

    // On to FITS: the reader's own description of the dataset stays behind.
    const std::string fits = at("fromh5.fits");
    io::writeImages(fits, io::imagesToWrite(Frame::single(file->readImage(entry))));
    const Metadata converted = io::openDataSource(fits)->readHeader(0);
    FV_CHECK(converted.number("CRVAL1") == 123.45678901234567 && valueOf(converted, "RUNID") == "0042");
    for (const char* key : {"FORMAT", "SHAPE", "LAYOUT", "CLASS"}) FV_CHECK(!converted.find(key));
}

void testLongHdf5Header() {
    Metadata m;
    for (int i = 0; i < 3000; ++i) m.append({"KEY" + std::to_string(i), std::string(40, 'v'), "", true});
    const std::string path = at("long.h5");
    io::writeImages(path, io::imagesToWrite(frameOf(filled<float>({2, 1}, dip::DT_SFLOAT, {1, 2}), m)));
    const auto file = io::openDataSource(path);
    FV_CHECK(file->readHeader(file->defaultImageHdu()).find("KEY2999") != nullptr);
}

void testBlank() {
    for (const char* ending : {".fits", ".h5"}) {
        auto doc = std::make_shared<ImageDocument>(filled<std::uint16_t>({3, 1}, dip::DT_UINT16, {5, 65535, 7}));
        doc->setBlankValue(65535.0);
        const std::string path = at(std::string("blank") + ending);
        io::writeImages(path, io::imagesToWrite(Frame::single(doc)));
        const auto file = io::openDataSource(path);
        const auto back = file->readImage(file->defaultImageHdu());
        FV_CHECK(back->blankValue() == 65535.0);
        FV_CHECK(valuesOf<std::uint16_t>(back->image()) == (std::vector<std::uint16_t>{5, 65535, 7}));
    }
}

/// Two amplifiers of 6 x 3 pixels whose DATASEC leaves out two columns.
std::string writeAmplifiers() {
    const std::string path = at("amps.fits");
    io::FileCache::shared().clear();   // an earlier test's, still open: Windows would not remove it
    fs::remove(path);
    fitsfile* f = nullptr;
    int status = 0;
    long axes[2] = {6, 3};
    fits_create_diskfile(&f, path.c_str(), &status);
    fits_create_img(f, BYTE_IMG, 0, nullptr, &status);
    fits_write_key_str(f, "TELESCOP", "Test", "whole file", &status);
    fits_write_key_lng(f, "GAINSET", 3, nullptr, &status);
    for (int amp = 0; amp < 2; ++amp) {
        std::vector<short> pixels(18);
        for (int i = 0; i < 18; ++i) pixels[static_cast<std::size_t>(i)] = static_cast<short>(100 * (amp + 1) + i);
        fits_create_img(f, SHORT_IMG, 2, axes, &status);
        fits_write_key_str(f, "EXTNAME", amp ? "AMP2" : "AMP1", nullptr, &status);
        fits_write_key_lng(f, "GAINSET", 10 + amp, nullptr, &status);
        fits_write_key_str(f, "DATASEC", "[2:5,1:3]", nullptr, &status);
        fits_write_key_str(f, "BIASSEC", "[6:6,1:3]", nullptr, &status);
        fits_write_key_str(f, "DETSEC", amp ? "[8:5,1:3]" : "[1:4,1:3]", nullptr, &status);
        fits_write_key_str(f, "CTYPE1", "RA---TAN", nullptr, &status);
        fits_write_key_str(f, "CTYPE2", "DEC--TAN", nullptr, &status);
        fits_write_key_dbl(f, "CRPIX1", 3.5, 6, nullptr, &status);
        fits_write_key_dbl(f, "CRPIX2", 2.0, 6, nullptr, &status);
        fits_write_img(f, TSHORT, 1, 18, pixels.data(), &status);
    }
    fits_close_file(f, &status);
    FV_CHECK(status == 0);
    return path;
}

void testTrimmedMosaic() {
    const std::string source = writeAmplifiers();
    const auto file = io::openDataSource(source);
    Frame frame = io::loadMosaic(*file);
    FV_CHECK(frame.layers().size() == 2);
    if (frame.layers().size() != 2) return;

    const std::string path = at("trimmed.fits");
    io::writeImages(path, io::imagesToWrite(frame));
    const auto saved = io::openDataSource(path);
    FV_CHECK(saved->hdus().size() == 3);
    FV_CHECK(valueOf(saved->readHeader(0), "TELESCOP") == "Test");
    FV_CHECK(saved->findHdu("AMP2") == 2);
    const auto amp = saved->readImage(2);
    FV_CHECK(amp->width() == 4 && amp->height() == 3);
    FV_CHECK(valuesOf<std::int16_t>(amp->image()) ==
             (std::vector<std::int16_t>{201, 202, 203, 204, 207, 208, 209, 210, 213, 214, 215, 216}));
    const Metadata h = saved->readHeader(2);
    FV_CHECK(!h.find("DATASEC") && !h.find("BIASSEC") && valueOf(h, "GAINSET") == "11");
    FV_CHECK(h.number("CRPIX1") == 2.5 && h.number("CRPIX2") == 2.0);   // one column fewer on the left
    FV_CHECK(historyHas(h, "amps.fits[2]") && historyHas(h, "[2:5,1:3]"));

    // It opens as the same mosaic: AMP2 still mirrored, in its place.
    const Frame again = io::loadMosaic(*saved);
    FV_CHECK(again.layers().size() == 2);
    for (std::size_t i = 0; i < again.layers().size(); ++i) {
        const Bounds a = frame.layers()[i].frameBounds(), b = again.layers()[i].frameBounds();
        FV_CHECK(a.xMin == b.xMin && a.xMax == b.xMax && a.yMin == b.yMin && a.yMax == b.yMax);
    }

    // Whole: everything as it was, sections included.
    const std::string whole = at("whole.fits");
    io::writeImages(whole, io::imagesToWrite(frame, {.shownOnly = false}));
    const auto all = io::openDataSource(whole);
    FV_CHECK(all->readImage(1)->width() == 6 && valueOf(all->readHeader(1), "DATASEC") == "[2:5,1:3]");
    FV_CHECK(all->readHeader(1).number("CRPIX1") == 3.5);

    // A crop that is not the data section: the place on the detector no longer holds.
    Frame other = frame;
    other.layers()[1].crop = PixelRect{0, 1, 0, 1};
    // One layer hidden: a single image, with what it lacks of the file's header.
    other.layers()[0].visible = false;
    const std::string single = at("single.fits");
    io::writeImages(single, io::imagesToWrite(other));
    const auto one = io::openDataSource(single);
    FV_CHECK(one->hdus().size() == 1);
    const Metadata oh = one->readHeader(0);
    FV_CHECK(!oh.find("DETSEC") && valueOf(oh, "TELESCOP") == "Test" && valueOf(oh, "GAINSET") == "11");
    FV_CHECK(valuesOf<std::int16_t>(one->readImage(0)->image()) == (std::vector<std::int16_t>{200, 201, 206, 207}));

    // As HDF5: a dataset each, the file's header on the root.
    const std::string h5 = at("trimmed.h5");
    io::writeImages(h5, io::imagesToWrite(frame));
    const auto datasets = io::openDataSource(h5);
    FV_CHECK(datasets->findHdu("/AMP1") >= 0 && datasets->findHdu("/AMP2") >= 0);
    FV_CHECK(valuesOf<std::int16_t>(datasets->readImage(datasets->findHdu("/AMP2"))->image()) ==
             valuesOf<std::int16_t>(amp->image()));
}

void testReadInParts() {
    const std::string source = writeAmplifiers();
    const auto file = io::openDataSource(source);
    Frame frame = Frame::single(file->readImage(1));
    frame.layers().front().document.reset();
    frame.layers().front().remote = io::FilePixels::open(*file, 1);
    frame.layers().front().crop = PixelRect{1, 4, 1, 2};
    const std::string path = at("parts.fits");
    io::writeImages(path, io::imagesToWrite(frame));
    FV_CHECK(valuesOf<std::int16_t>(io::openDataSource(path)->readImage(0)->image()) ==
             (std::vector<std::int16_t>{107, 108, 109, 110, 113, 114, 115, 116}));
}

void testCube() {
    std::vector<float> v(24);
    for (std::size_t i = 0; i < v.size(); ++i) v[i] = static_cast<float>(i);
    Frame frame = frameOf(filled<float>({4, 3, 2}, dip::DT_SFLOAT, v));
    frame.layers().front().crop = PixelRect{1, 2, 0, 1};
    for (const char* ending : {".fits", ".h5"}) {
        const std::string path = at(std::string("cube") + ending);
        io::writeImages(path, io::imagesToWrite(frame));
        const auto file = io::openDataSource(path);
        const auto back = file->readImage(file->defaultImageHdu());
        FV_CHECK(back->image().Sizes() == (dip::UnsignedArray{2, 2, 2}));
        FV_CHECK(valuesOf<float>(back->image()) == (std::vector<float>{1, 2, 5, 6, 13, 14, 17, 18}));
    }
}

void testNames() {
    Frame frame = frameOf(filled<float>({2, 1}, dip::DT_SFLOAT, {1, 2}), {}, "a/b");
    for (const char* name : {"a/b", ""}) {
        Layer layer = frame.layers().front();
        layer.name = name;
        frame.layers().push_back(layer);
    }
    const std::string path = at("names.h5");
    io::writeImages(path, io::imagesToWrite(frame));
    const auto file = io::openDataSource(path);
    for (const char* name : {"/a_b", "/a_b_2", "/image"}) FV_CHECK(file->findHdu(name) >= 0);
}

void testProfileValues() {
    Frame frame = frameOf(filled<float>({2, 1}, dip::DT_SFLOAT, {1, 2}));
    frame.layers().front().values = LayerValues{"x / 65536", "Camera"};
    const std::string path = at("values.fits");
    io::writeImages(path, io::imagesToWrite(frame));
    FV_CHECK(historyHas(io::openDataSource(path)->readHeader(0), "x / 65536"));
    frame.layers().front().values->applied = false;
    io::writeImages(path, io::imagesToWrite(frame));
    FV_CHECK(!historyHas(io::openDataSource(path)->readHeader(0), "x / 65536"));
}

std::string contents(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

void testRefusals() {
    const Frame frame = frameOf(filled<float>({2, 1}, dip::DT_SFLOAT, {1, 2}));
    const io::ImageFileContent content = io::imagesToWrite(frame);
    FV_CHECK(refusal([&] { io::writeImages(at("x.png"), content); }).find(".fits") != std::string::npos);
    FV_CHECK(!refusal([&] { io::imagesToWrite(Frame{}); }).empty());

    // Never over the file the pixels came from, however it is spelled.
    const std::string source = writeAmplifiers(), before = contents(source);
    const Frame mosaic = io::loadMosaic(*io::openDataSource(source));
    FV_CHECK(!refusal([&] { io::writeImages(source, io::imagesToWrite(mosaic)); }).empty());
    const std::string roundabout = (tempDir() / "." / "amps.fits").string();
    FV_CHECK(!refusal([&] { io::writeImages(roundabout, io::imagesToWrite(mosaic)); }).empty());
    FV_CHECK(contents(source) == before);

    // A save that fails half way leaves the file there as it was, and nothing else.
    for (const char* ending : {".fits", ".h5"}) {
        const std::string path = at(std::string("kept") + ending);
        io::writeImages(path, content);
        const std::string kept = contents(path);
        const std::size_t files = filesInDir();
        io::ImageFileContent broken = io::imagesToWrite(frame);
        broken.images.push_back({"second", {}, []() -> io::ImagePixels { throw Failure("disk gone"); }});
        FV_CHECK(refusal([&] { io::writeImages(path, broken); }) == "disk gone");
        FV_CHECK(contents(path) == kept && filesInDir() == files);
        io::writeImages(path, content);   // and can be replaced
        FV_CHECK(filesInDir() == files);
    }
    FV_CHECK(refusal([&] { io::writeImages(at("no/such/folder/x.fits"), content); }).find("no folder") != std::string::npos);

    Frame pending = frame;
    pending.layers().front().document.reset();
    pending.layers().front().remote = std::make_shared<PendingPixels>(2, 1, 1, Metadata{}, "late");
    FV_CHECK(refusal([&] { io::imagesToWrite(pending); }).find("being read") != std::string::npos);
}

} // namespace

int main() {
    using fv::test::run;
    run("every pixel type", testTypes);
    run("64-bit and signed bytes", testWideTypes);
    run("FITS header", testFitsHeader);
    run("HDF5 attributes", testHdf5Header);
    run("a long header in HDF5", testLongHdf5Header);
    run("blank value", testBlank);
    run("trimmed mosaic", testTrimmedMosaic);
    run("image read in parts", testReadInParts);
    run("cube", testCube);
    run("dataset names", testNames);
    run("profile values noted", testProfileValues);
    run("refusals and failed saves", testRefusals);
    io::FileCache::shared().clear();
    std::error_code e;
    fs::remove_all(tempDir(), e);
    return fv::test::report();
}
