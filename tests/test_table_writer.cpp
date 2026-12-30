// Saving tables (io/TableWriter.h): what is written is read back with the
// readers where there is one, and compared byte by byte where there is not.

#include "testing.h"

#include "fv/core/Error.h"
#include "fv/core/Table.h"
#include "fv/core/io/DataSource.h"
#include "fv/core/io/FileCache.h"
#include "fv/core/io/TableWriter.h"

#include <fitsio.h>

#include <cmath>
#include <complex>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <memory>
#include <random>
#include <string>
#include <vector>

using namespace fv;
namespace fs = std::filesystem;

namespace {

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

const fs::path& tempDir() {
    static const fs::path dir = [] {
        std::random_device rd;
        fs::path d = fs::temp_directory_path() / ("fvoyager-tables-test-" + std::to_string(rd()));
        fs::create_directories(d);
        return d;
    }();
    return dir;
}

std::string at(const std::string& name) { return (tempDir() / name).string(); }

std::string contentOf(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

const io::TableFormat& format(const char* id) {
    const io::TableFormat* f = io::findTableFormat(id);
    if (!f) throw std::runtime_error(std::string("no format ") + id);
    return *f;
}

TableColumn column(std::string name, ColumnType type, std::string typeName = {}, std::vector<std::size_t> shape = {},
                   std::string unit = {}) {
    TableColumn c;
    c.name = std::move(name);
    c.type = type;
    c.typeName = std::move(typeName);
    c.cellShape = std::move(shape);
    c.unit = std::move(unit);
    return c;
}

/// Three rows of every kind of column a MemoryTable holds.
std::shared_ptr<MemoryTable> sample() {
    auto t = std::make_shared<MemoryTable>("sample");
    t->addColumn("x", std::vector<double>{0.1, kNaN, -2.5e300}, "px");
    t->addColumn(column("single", ColumnType::Float, "float32"), std::vector<double>{0.1F, 3.0F, 1e-20F});
    t->addColumn(column("short", ColumnType::Int, "int16"), std::vector<std::int64_t>{-32000, 7, 32000}, {false, true, false});
    t->addColumn("long", std::vector<std::int64_t>{-9007199254740993, 0, 9007199254740993});
    t->addColumn("big", std::vector<std::uint64_t>{0, 1, 18446744073709551615ULL});
    t->addColumn(column("ok", ColumnType::Bool), std::vector<std::int64_t>{1, 0, 1});
    t->addColumn("z", std::vector<std::complex<double>>{{1, -2}, {0, 0.5}, {3, 4}});
    t->addColumn("name", std::vector<std::string>{"a,b", "say \"hi\"", "µm"});
    t->addColumn(column("pair", ColumnType::Float, {}, {2, 3}), [] {
        std::vector<double> v;
        for (int i = 0; i < 18; ++i) v.push_back(i);
        return v;
    }());
    return t;
}

Metadata notes() {
    Metadata m;
    m.append({"SOURCE", "roi1", "", true});
    m.append({"TOTAL", "42", ""});
    return m;
}

std::shared_ptr<TableReader> readBack(const std::string& path, const std::string& name) {
    const auto file = io::openDataSource(path);
    for (const io::DataSourceEntry& e : file->hdus())
        if (e.isTable() && (name.empty() || e.extName == name || e.extName == "/" + name)) return file->openTable(e.index);
    throw std::runtime_error("no table " + name + " in " + path);
}

template <typename T>
std::vector<T> values(TableReader& t, const std::string& name) {
    const auto c = t.findColumn(name);
    if (!c) throw std::runtime_error("no column " + name);
    return std::get<std::vector<T>>(t.read(*c, 0, t.rowCount()).values);
}

bool same(const std::vector<double>& a, const std::vector<double>& b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i)
        if (!(a[i] == b[i] || (std::isnan(a[i]) && std::isnan(b[i])))) return false;
    return true;
}

/// What HDF5 and FITS both keep of sample().
void checkSample(TableReader& t) {
    FV_CHECK(t.rowCount() == 3 && t.columns().size() == 9);
    FV_CHECK(same(values<double>(t, "x"), {0.1, kNaN, -2.5e300}));
    FV_CHECK(same(values<double>(t, "single"), {0.1F, 3.0F, 1e-20F}));
    FV_CHECK(t.columns()[*t.findColumn("single")].typeName.starts_with("float32"));
    FV_CHECK(values<std::int64_t>(t, "long") == std::vector<std::int64_t>({-9007199254740993, 0, 9007199254740993}));
    FV_CHECK(values<std::uint64_t>(t, "big") == std::vector<std::uint64_t>({0, 1, 18446744073709551615ULL}));
    FV_CHECK(t.columns()[*t.findColumn("ok")].type == ColumnType::Bool);
    FV_CHECK(values<std::int64_t>(t, "ok") == std::vector<std::int64_t>({1, 0, 1}));
    FV_CHECK(values<std::complex<double>>(t, "z") == std::vector<std::complex<double>>({{1, -2}, {0, 0.5}, {3, 4}}));
    const TableColumn& pair = t.columns()[*t.findColumn("pair")];
    FV_CHECK(pair.cellShape == std::vector<std::size_t>({2, 3}));
    const std::vector<double> cells = values<double>(t, "pair");
    FV_CHECK(cells.size() == 18 && cells[1] == 1 && cells[6] == 6 && cells[17] == 17);
}

} // namespace

int main() {
    test::run("CSV and TSV: names, quotes, every digit, missing values empty", [] {
        const std::string path = at("a.csv");
        FV_CHECK(io::writeTables(path, format("csv"), {{"t", sample(), {}, notes()}}));
        FV_CHECK(contentOf(path) ==
                 "x,single,short,long,big,ok,z,name,pair\n"
                 "0.1,0.1,-32000,-9007199254740993,0,T,1-2j,\"a,b\",\"[[0, 1], [2, 3], [4, 5]]\"\n"
                 "nan,3,,0,1,F,0+0.5j,\"say \"\"hi\"\"\",\"[[6, 7], [8, 9], [10, 11]]\"\n"
                 "-2.5e+300,1e-20,32000,9007199254740993,18446744073709551615,T,3+4j,µm,\"[[12, 13], [14, 15], [16, 17]]\"\n");
        // Chosen columns in their order, notes, units.
        FV_CHECK(io::writeTables(path, format("csv"), {{"t", sample(), {7, 0}, notes(), true}}, {.notesInText = true, .progress = {}}));
        FV_CHECK(contentOf(path) == "# SOURCE: roi1\n# TOTAL: 42\nname,x [px]\n\"a,b\",0.1\n\"say \"\"hi\"\"\",nan\nµm,-2.5e+300\n");
        FV_CHECK(io::writeTables(at("a.tsv"), format("tsv"), {{"t", sample(), {7, 3}, {}}}));
        FV_CHECK(contentOf(at("a.tsv")) ==
                 "name\tlong\na,b\t-9007199254740993\n\"say \"\"hi\"\"\"\t0\nµm\t9007199254740993\n");
    });

    test::run("ECSV: types, units, shapes and notes in its header", [] {
        const std::string path = at("a.ecsv");
        FV_CHECK(io::writeTables(path, format("ecsv"), {{"t", sample(), {0, 1, 2, 5, 7, 8}, notes()}}));
        FV_CHECK(contentOf(path) ==
                 "# %ECSV 1.0\n# ---\n# delimiter: ','\n# datatype:\n"
                 "# - {name: \"x\", unit: \"px\", datatype: float64}\n"
                 "# - {name: \"single\", datatype: float32}\n"
                 "# - {name: \"short\", datatype: int16}\n"
                 "# - {name: \"ok\", datatype: bool}\n"
                 "# - {name: \"name\", datatype: string}\n"
                 "# - {name: \"pair\", datatype: string, subtype: \"float64[3,2]\"}\n"
                 "# meta:\n#   \"SOURCE\": \"roi1\"\n#   \"TOTAL\": \"42\"\n# schema: astropy-2.0\n"
                 "x,single,short,ok,name,pair\n"
                 "0.1,0.1,-32000,True,\"a,b\",\"[[0,1],[2,3],[4,5]]\"\n"
                 "nan,3,,False,\"say \"\"hi\"\"\",\"[[6,7],[8,9],[10,11]]\"\n"
                 "-2.5e+300,1e-20,32000,True,µm,\"[[12,13],[14,15],[16,17]]\"\n");
    });

    test::run("FITS: read back with types, units, nulls, shapes and notes", [] {
        const std::string path = at("a.fits");
        FV_CHECK(io::writeTables(path, format("fits"), {{"first", sample(), {}, notes()}, {"second", sample(), {3}, {}}}));
        const auto t = readBack(path, "first");
        checkSample(*t);
        FV_CHECK(t->columns()[0].unit == "px");
        const ColumnBlock shorts = t->read(*t->findColumn("short"), 0, 3);
        FV_CHECK(!shorts.isNull(0) && shorts.isNull(1) && !shorts.isNull(2) && shorts.number(0) == -32000);
        FV_CHECK(t->columns()[*t->findColumn("short")].typeName == "int16");
        FV_CHECK(values<std::string>(*t, "name") == std::vector<std::string>({"a,b", "say \"hi\"", "?m"}));   // ASCII only
        FV_CHECK(readBack(path, "second")->columns().size() == 1);
        fitsfile* f = nullptr;
        int status = 0;
        char source[FLEN_VALUE] = {};
        long total = 0;
        fits_open_table(&f, path.c_str(), READONLY, &status);
        fits_read_key(f, TSTRING, "SOURCE", source, nullptr, &status);
        fits_read_key(f, TLONG, "TOTAL", &total, nullptr, &status);
        fits_close_file(f, &status);
        FV_CHECK(status == 0 && std::string(source) == "roi1" && total == 42);
    });

    test::run("FITS: a value that would read as missing is not written", [] {
        auto t = std::make_shared<MemoryTable>("t");
        t->addColumn(column("n", ColumnType::Int, "int16"), std::vector<std::int64_t>{-32768, 1}, {false, true});
        FV_CHECK_THROWS(io::writeTables(at("null.fits"), format("fits"), {{"t", t, {}, {}}}), InvalidInput);
        FV_CHECK(!fs::exists(at("null.fits")));
    });

    test::run("HDF5: several tables, UTF-8, missing whole numbers as NaN", [] {
        const std::string path = at("a.h5");
        FV_CHECK(io::writeTables(path, format("hdf5"), {{"first", sample(), {}, notes()}, {"first", sample(), {3}, {}}}));
        const auto t = readBack(path, "first");
        checkSample(*t);
        FV_CHECK(same(values<double>(*t, "short"), {-32000, kNaN, 32000}));
        FV_CHECK(values<std::string>(*t, "name") == std::vector<std::string>({"a,b", "say \"hi\"", "µm"}));
        FV_CHECK(readBack(path, "first_2")->columns().size() == 1);
    });

    test::run("from one file to another, types stay", [] {
        for (const char* id : {"fits", "hdf5"}) {
            const std::string to = at(std::string("again.") + format(id).endings.front());
            FV_CHECK(io::writeTables(to, format(id), {{"t", readBack(at("a.fits"), "first"), {}, {}}}));
            const auto t = readBack(to, "t");
            checkSample(*t);
            FV_CHECK(io::writeTables(at("again.csv"), format("csv"), {{"t", t, {1}, {}}}));
            FV_CHECK(contentOf(at("again.csv")) == "single\n0.1\n3\n1e-20\n");
        }
    });

    test::run("FITS: missing values within cells and in runs of rows", [] {
        auto t = std::make_shared<MemoryTable>("t");
        t->addColumn(column("n", ColumnType::Int, "int32", {2}), std::vector<std::int64_t>{1, 2, 3, 4, 5, 6},
                     {false, true, true, false, false, true});
        t->addColumn(column("m", ColumnType::Bool), std::vector<std::int64_t>{1, 0, 1}, {false, true, true});
        FV_CHECK(io::writeTables(at("cells.fits"), format("fits"), {{"t", t, {}, {}}}));
        const auto back = readBack(at("cells.fits"), "t");
        const ColumnBlock n = back->read(0, 0, 3), m = back->read(1, 0, 3);
        const bool missing[] = {false, true, true, false, false, true};
        for (std::size_t i = 0; i < 6; ++i) FV_CHECK(n.isNull(i) == missing[i] && (missing[i] || n.number(i) == double(i + 1)));
        FV_CHECK(!m.isNull(0) && m.isNull(1) && m.isNull(2) && m.number(0) == 1);
    });

    test::run("npy: one column plain, several as a structured array", [] {
        FV_CHECK(io::writeTables(at("one.npy"), format("npy"), {{"t", sample(), {3}, notes()}}));
        const std::string one = contentOf(at("one.npy"));
        FV_CHECK(one.size() == 128 + 3 * 8 && one.substr(0, 8) == std::string("\x93NUMPY\x01\0", 8));
        FV_CHECK(one.substr(10, 60) == "{'descr': '<i8', 'fortran_order': False, 'shape': (3, ), }  ");
        std::int64_t last = 0;
        std::memcpy(&last, one.data() + 128 + 16, 8);
        FV_CHECK(last == 9007199254740993 && one[127] == '\n');

        FV_CHECK(io::writeTables(at("all.npy"), format("npy"), {{"t", sample(), {}, {}}}));
        const std::string all = contentOf(at("all.npy"));
        FV_CHECK(all.find("[('x', '<f8'), ('single', '<f4'), ('short', '<f8'), ('long', '<i8'), ('big', '<u8'), ('ok', '|b1'), "
                          "('z', '<c16'), ('name', '<U8'), ('pair', '<f8', (3, 2, ))]") != std::string::npos);
        const std::size_t row = 8 + 4 + 8 + 8 + 8 + 1 + 16 + 32 + 48;
        FV_CHECK((all.size() - 3 * row) % 64 == 0);
        std::uint32_t mu = 0;
        std::memcpy(&mu, all.data() + all.size() - row + 53, 4);
        FV_CHECK(mu == 0xB5);
    });

    test::run("more rows than are read at a time", [] {
        std::vector<double> x(20000);
        std::vector<std::string> s(20000, "a");
        for (std::size_t i = 0; i < x.size(); ++i) x[i] = static_cast<double>(i) * 0.5;
        s[19999] = "the longest";
        auto t = std::make_shared<MemoryTable>("t");
        t->addColumn("x", x);
        t->addColumn("s", s);
        for (const char* id : {"fits", "hdf5"}) {
            const std::string path = at(std::string("many.") + format(id).endings.front());
            double last = 0.0;
            bool rising = true;
            FV_CHECK(io::writeTables(path, format(id), {{"t", t, {}, {}}}, {.notesInText = false, .progress = [&](double done) {
                rising = rising && done >= last;
                last = done;
                return true;
            }}));
            FV_CHECK(rising && last == 1.0);
            const auto back = readBack(path, "");
            FV_CHECK(values<double>(*back, "x") == x && values<std::string>(*back, "s") == s);
        }
    });

    test::run("stopped or refused, an existing file stays as it was", [] {
        const std::string path = at("kept.csv");
        std::ofstream(path) << "mine";
        FV_CHECK(!io::writeTables(path, format("csv"), {{"t", sample(), {}, {}}}, {.notesInText = false, .progress = [](double) { return false; }}));
        int calls = 0;
        FV_CHECK(!io::writeTables(path, format("csv"), {{"t", sample(), {0}, {}}}, {.notesInText = false, .progress = [&](double) { return ++calls < 1; }}));
        FV_CHECK_THROWS(io::writeTables(path, format("csv"), {{"a", sample(), {}, {}}, {"b", sample(), {}, {}}}), InvalidInput);
        FV_CHECK_THROWS(io::writeTables(path, format("csv"), {{"a", sample(), {99}, {}}}), InvalidInput);
        FV_CHECK(contentOf(path) == "mine");
        std::size_t files = 0;
        for (const auto& e : fs::directory_iterator(tempDir())) files += e.path().extension() == ".part" ? 1 : 0;
        FV_CHECK(files == 0);
    });

    test::run("columns a format cannot hold", [] {
        TableColumn lists = column("v", ColumnType::Float);
        lists.variableLength = true;
        FV_CHECK(!io::whyNotSaved(lists, format("fits")) && !io::whyNotSaved(lists, format("csv")));
        FV_CHECK(io::whyNotSaved(lists, format("hdf5")) && io::whyNotSaved(lists, format("npy")));
        for (const io::TableFormat& f : io::tableFormats()) FV_CHECK(io::whyNotSaved(column("o", ColumnType::Other), f));
    });

    if (std::getenv("FV_KEEP_FILES")) {   // to look at them with other programs
        std::cout << "files: " << tempDir().string() << "\n";
    } else {
        io::FileCache::shared().clear();
        std::error_code e;
        fs::remove_all(tempDir(), e);
    }
    return test::report();
}
