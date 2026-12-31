// Opening tiled:// addresses from a server the test plays itself: the
// addresses, what becomes an entry, pixels and headers, reading in parts, API
// keys and what goes wrong.

#include "Tiled.h"
#include "TiledJson.h"
#include "TiledPanel.h"
#include "testing.h"

#include "fv/core/ImageDocument.h"
#include "fv/core/io/DataSource.h"
#include "fv/core/io/FileCache.h"
#include "fv/core/io/FilePixels.h"
#include "fv/core/io/MosaicFile.h"
#include "fv/core/ViewMemory.h"

#include <QApplication>
#include <QElapsedTimer>
#include <QMessageBox>
#include <QSettings>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QThread>
#include <QTreeWidget>
#include <QUrlQuery>

#include <atomic>
#include <cmath>
#include <cstring>
#include <functional>
#include <map>
#include <mutex>

using namespace fv;
using fv::app::tiled::Address;
using fv::app::tiled::Client;
using fv::app::tiled::Json;
using fv::app::tiled::KeyNeeded;

namespace {

struct Array {
    std::vector<int> shape;
    char kind = 'u';
    int item = 2;
    bool big = false;
    QByteArray metadata = "{}";
    int chunk = 0;                                         ///< rows and columns; 0: all in one
    std::function<double(const std::vector<int>&)> value;  ///< of a pixel, by numpy index
};

/// One of a slice's parts: "3", "2:10" or "2:10:4".
struct Cut {
    int from, to, step;
};

/// The few answers of a Tiled server that are asked for. It runs on its own thread.
class Server {
public:
    std::map<QByteArray, Array> arrays;                       ///< by path, e.g. "run/a"
    std::map<QByteArray, QByteArray> folders{{"", "{}"}};     ///< metadata by path
    std::map<QByteArray, std::vector<QByteArray>> children;   ///< in order
    std::map<QByteArray, QByteArray> others;                  ///< structure family by path
    QByteArray prefix;                                        ///< e.g. "/lab"
    QByteArray key;                                           ///< asked for if set
    QByteArray redirect;                                      ///< sends pixels' requests there
    std::atomic<bool> cutShort = false;                       ///< pixels stop half-way
    std::atomic<int> pixelRequests = 0;

    void add(const QByteArray& path, Array a) {
        arrays[path] = std::move(a);
        child(path);
    }
    void addFolder(const QByteArray& path, const QByteArray& metadata) {
        folders[path] = metadata;
        child(path);
    }
    void addOther(const QByteArray& path, const QByteArray& family) {
        others[path] = family;
        child(path);
    }

    Server() {
        thread_.start();
        listener_ = new QTcpServer;
        listener_->listen(QHostAddress::LocalHost);
        port_ = listener_->serverPort();
        QObject::connect(listener_, &QTcpServer::newConnection, listener_, [this] {
            while (QTcpSocket* s = listener_->nextPendingConnection()) {
                QObject::connect(s, &QTcpSocket::disconnected, s, &QObject::deleteLater);
                QObject::connect(s, &QTcpSocket::readyRead, s, [this, s] {
                    QByteArray& got = pending_[s];
                    got += s->readAll();
                    for (qsizetype end = 0; (end = got.indexOf("\r\n\r\n")) >= 0;) {
                        answer(*s, got.first(end));
                        got.remove(0, end + 4);
                    }
                });
            }
        });
        listener_->moveToThread(&thread_);
    }
    ~Server() {
        listener_->deleteLater();
        thread_.quit();
        thread_.wait();
    }
    Server(const Server&) = delete;
    Server& operator=(const Server&) = delete;

    std::string at(const QByteArray& path) const {
        return "tiled://127.0.0.1:" + std::to_string(port_) + (prefix + "/" + path).toStdString();
    }
    quint16 port() const { return port_; }
    /// The requests' paths and headers since the last call.
    QList<QByteArray> seen() {
        const std::lock_guard lock(mutex_);
        return std::exchange(seen_, {});
    }

private:
    void child(const QByteArray& path) {
        const qsizetype cut = path.lastIndexOf('/');
        children[cut < 0 ? QByteArray() : path.first(cut)].push_back(path.mid(cut + 1));
    }

    static void send(QTcpSocket& s, int status, const QByteArray& body, const QByteArray& extra = {}) {
        s.write("HTTP/1.1 " + QByteArray::number(status) + " x\r\nContent-Length: " + QByteArray::number(body.size()) +
                "\r\n" + extra + "\r\n" + body);
    }

    QByteArray node(const QByteArray& path) const {
        const QByteArray start = "{\"id\":\"" + path.mid(path.lastIndexOf('/') + 1) + "\",\"attributes\":{\"structure_family\":\"";
        if (const auto o = others.find(path); o != others.end()) return start + o->second + "\",\"metadata\":{},\"structure\":null}}";
        if (const auto f = folders.find(path); f != folders.end()) {
            const auto c = children.find(path);
            return start + "container\",\"metadata\":" + f->second + ",\"structure\":{\"contents\":null,\"count\":" +
                   QByteArray::number(c == children.end() ? 0 : qsizetype(c->second.size())) + "}}}";
        }
        const auto found = arrays.find(path);
        if (found == arrays.end()) return {};
        const Array& a = found->second;
        QByteArray shape, chunks;
        for (const int n : a.shape) {
            shape += (shape.isEmpty() ? "" : ",") + QByteArray::number(n);
            QByteArray parts;
            for (int left = n, c = a.chunk ? a.chunk : n; left > 0; left -= c)
                parts += (parts.isEmpty() ? "" : ",") + QByteArray::number(std::min(c, left));
            chunks += (chunks.isEmpty() ? "[" : ",[") + parts + "]";
        }
        return start + "array\",\"metadata\":" + a.metadata + ",\"structure\":{\"data_type\":{\"endianness\":\"" +
               (a.item == 1 ? "not_applicable" : a.big ? "big" : "little") + "\",\"kind\":\"" + a.kind +
               "\",\"itemsize\":" + QByteArray::number(a.item) + "},\"chunks\":[" + chunks + "],\"shape\":[" + shape + "]}}}";
    }

    static QByteArray pixel(const Array& a, double v) {
        QByteArray out(a.item, '\0');
        const auto put = [&out](auto x) { std::memcpy(out.data(), &x, sizeof x); };
        if (a.kind == 'f' && a.item == 4) put(static_cast<float>(v));
        else if (a.kind == 'f') put(v);
        else if (a.item == 1) put(static_cast<std::uint8_t>(v));
        else if (a.kind == 'i') put(static_cast<std::int16_t>(v));
        else put(static_cast<std::uint16_t>(v));
        if (a.big) std::reverse(out.begin(), out.end());
        return out;
    }

    static QByteArray pixels(const Array& a, const QByteArray& slice) {
        std::vector<Cut> cuts;
        const QList<QByteArray> parts = slice.isEmpty() ? QList<QByteArray>() : slice.split(',');
        for (std::size_t i = 0; i < a.shape.size(); ++i) {
            Cut c{0, a.shape[i], 1};
            if (static_cast<qsizetype>(i) < parts.size()) {
                const QList<QByteArray> n = parts[static_cast<qsizetype>(i)].split(':');
                c.from = n[0].toInt();
                c.to = n.size() > 1 ? n[1].toInt() : c.from + 1;
                if (n.size() > 2) c.step = n[2].toInt();
            }
            cuts.push_back(c);
        }
        QByteArray out;
        std::vector<int> index(a.shape.size());
        const std::function<void(std::size_t)> each = [&](std::size_t axis) {
            if (axis == a.shape.size()) {
                out += pixel(a, a.value(index));
                return;
            }
            for (index[axis] = cuts[axis].from; index[axis] < cuts[axis].to; index[axis] += cuts[axis].step) each(axis + 1);
        };
        each(0);
        return out;
    }

    void answer(QTcpSocket& s, const QByteArray& request) {
        {
            const std::lock_guard lock(mutex_);
            seen_ << request;
        }
        const QByteArray target = request.split(' ').value(1);
        const qsizetype q = target.indexOf('?');
        QByteArray path = target.first(q < 0 ? target.size() : q);
        const QUrlQuery query(QString::fromUtf8(QByteArray::fromPercentEncoding(q < 0 ? QByteArray() : target.mid(q + 1))));
        const QByteArray api = prefix + "/api/v1/";
        if (!path.startsWith(api)) return send(s, 404, "<html>no such page</html>");
        path.remove(0, api.size());
        if (path.isEmpty()) return send(s, 200, R"({"api_version":0,"library_version":"0.2.25","queries":["eq"]})");
        if (!key.isEmpty() && !request.contains("Authorization: Apikey " + key + "\r\n") &&
            !request.endsWith("Authorization: Apikey " + key))
            return send(s, 401, R"({"detail":"Not enough permissions"})");
        const auto after = [&path](const QByteArray& route) { return QByteArray::fromPercentEncoding(path.mid(route.size() + 1)); };
        if (path.startsWith("metadata/")) {
            const QByteArray n = node(after("metadata"));
            return n.isEmpty() ? send(s, 404, R"({"detail":"No such entry: ['x']"})") : send(s, 200, "{\"data\":" + n + "}");
        }
        if (path.startsWith("search/")) {
            const QByteArray folder = after("search");
            const std::vector<QByteArray>& all = children[folder];
            const int offset = query.queryItemValue(QStringLiteral("page[offset]")).toInt();
            const int limit = std::min(7, query.queryItemValue(QStringLiteral("page[limit]")).toInt());
            QByteArray data;
            int i = offset;
            for (; i < std::min(offset + limit, static_cast<int>(all.size())); ++i)
                data += (data.isEmpty() ? "" : ",") +
                        node((folder.isEmpty() ? QByteArray() : folder + "/") + all[static_cast<std::size_t>(i)]);
            return send(s, 200, "{\"data\":[" + data + "],\"links\":{\"next\":" +
                                    (i < static_cast<int>(all.size()) ? "\"more\"" : "null") + "},\"meta\":{\"count\":" +
                                    QByteArray::number(static_cast<qsizetype>(all.size())) + "}}");
        }
        if (path.startsWith("array/full/")) {
            ++pixelRequests;
            if (!redirect.isEmpty()) return send(s, 302, {}, "Location: " + redirect + "\r\n");
            QByteArray body = pixels(arrays.at(after("array/full")), query.queryItemValue(QStringLiteral("slice")).toLatin1());
            if (cutShort) body.truncate(body.size() / 2);
            return send(s, 200, body);
        }
        send(s, 404, R"({"detail":"Not Found"})");
    }

    QThread thread_;
    QTcpServer* listener_ = nullptr;
    quint16 port_ = 0;
    std::map<QTcpSocket*, QByteArray> pending_;
    std::mutex mutex_;
    QList<QByteArray> seen_;
};

/// The server and a client whose format is known while it lives.
struct Setup {
    Server server;
    std::shared_ptr<Client> client = std::make_shared<Client>();
    Setup() { io::FormatRegistry::shared().add(app::tiled::format(client)); }
    ~Setup() {
        io::FormatRegistry::shared().remove("Tiled");
        client->stop();
    }
    Setup(const Setup&) = delete;
    Setup& operator=(const Setup&) = delete;
};

double yx(const std::vector<int>& i) { return i[i.size() - 2] * 100 + i.back(); }

std::string messageOf(const std::function<void()>& f) {
    try {
        f();
    } catch (const std::exception& e) {
        return e.what();
    }
    return "";
}
bool has(const std::string& text, const char* part) { return text.find(part) != std::string::npos; }

void testAddresses() {
    const auto one = [](const char* text) { return Address::parse(QString::fromUtf8(text)); };
    FV_CHECK(one("tiled://lab.example/a/b").origin == QUrl(QStringLiteral("https://lab.example")));
    FV_CHECK(one("tiled://localhost:8000/a").origin == QUrl(QStringLiteral("http://localhost:8000")));
    FV_CHECK(one("tiled://127.0.0.1:8000/a").origin.scheme() == QStringLiteral("http"));
    FV_CHECK(one("tiled+http://lab.example:8000/a").origin == QUrl(QStringLiteral("http://lab.example:8000")));
    FV_CHECK(one("tiled+https://localhost/a").origin.scheme() == QStringLiteral("https"));
    // One way of writing each.
    for (const auto& [given, text] : std::map<const char*, QString>{
             {"TILED://Lab.Example:443//a/b/", QStringLiteral("tiled://lab.example/a/b")},
             {"tiled+https://lab.example/a", QStringLiteral("tiled://lab.example/a")},
             {"tiled+http://localhost:8000/a", QStringLiteral("tiled://localhost:8000/a")},
             {"tiled+http://lab.example:80/a", QStringLiteral("tiled+http://lab.example/a")},
             {"tiled+https://127.0.0.1:1/a", QStringLiteral("tiled+https://127.0.0.1:1/a")},
             {"tiled://h/ui/browse/a/b", QStringLiteral("tiled://h/a/b")},
             {"tiled://h/lab/ui/browse/a", QStringLiteral("tiled://h/lab/a")},
             {"tiled://h/f.fits~sha256%3A1/a%20b", QStringLiteral("tiled://h/f.fits~sha256:1/a%20b")},
             {"tiled://h/a%5B1%5D/c%2Fd", QStringLiteral("tiled://h/a%5B1%5D/c%2Fd")},
             {"tiled://h", QStringLiteral("tiled://h")}}) {
        FV_CHECK(one(given).text() == text);
        FV_CHECK(Address::parse(text).text() == text);
    }
    FV_CHECK((one("tiled://h/a%5B1%5D/c%2Fd").path == QStringList{QStringLiteral("a[1]"), QStringLiteral("c/d")}));
    for (const char* bad : {"tiled://", "tiled:///a", "http://h/a", "/data/a.fits", "tiled://h/a/../b", "tiled://h/a?api_key=1",
                            "tiled://me:pw@h/a", "tiled://h/%2E%2E/b"})
        FV_CHECK_THROWS(one(bad), InvalidInput);
    FV_CHECK(!has(messageOf([&] { one("tiled://h/a?api_key=secret1"); }), "secret1"));
    FV_CHECK(io::isAddress("tiled://h/a") && !io::isAddress("/data/a.fits") && !io::isAddress("C://x") && !io::isAddress("a b://x"));
}

void testWebAddresses() {
    for (const auto& [given, text] : std::map<const char*, QString>{
             {"https://lab.example", QStringLiteral("tiled://lab.example")},
             {" http://127.0.0.1:8000/ ", QStringLiteral("tiled://127.0.0.1:8000")},
             {"HTTP://lab.example:8000/lab/ui/browse/a%20b#top", QStringLiteral("tiled+http://lab.example:8000/lab/a%20b")},
             {"localhost:8000/a", QStringLiteral("tiled://localhost:8000/a")},
             {"lab.example/a", QStringLiteral("tiled://lab.example/a")},
             {"tiled+http://lab.example/a", QStringLiteral("tiled+http://lab.example/a")}}) {
        const Address a = Address::fromWeb(QString::fromUtf8(given));
        FV_CHECK(a.text() == text);
        FV_CHECK(Address::fromWeb(a.web()).text() == text);
    }
    FV_CHECK(Address::fromWeb(QStringLiteral("lab.example")).origin.scheme() == QStringLiteral("https"));
    FV_CHECK(Address::fromWeb(QStringLiteral("http://lab.example/a")).web() == QStringLiteral("http://lab.example/a"));
    QByteArray key;
    const Address printed = Address::fromWeb(QStringLiteral("http://127.0.0.1:8000?api_key=s3%2Bcret"), &key);   // by `tiled serve`
    FV_CHECK(key == "s3+cret" && !printed.web().contains(QStringLiteral("cret")) && printed.path.isEmpty());
    for (const char* bad : {"", "ftp://h/a", "file:///a", "http://", "https://me:pw@h/a"})
        FV_CHECK_THROWS(Address::fromWeb(QString::fromUtf8(bad)), InvalidInput);
}

void testJson() {
    const Json j = Json::parse(R"( {"Z": 1.50, "A": [true, null, -2e3], "s": "a\n\u00e9\ud83d\ude00\"", "Z2": {}} )");
    FV_CHECK(j.members.size() == 4 && j.members[0].name == "Z" && j.members[1].name == "A");
    FV_CHECK(j["Z"].text == "1.50" && !j["Z"].integer() && j["A"].items[2].text == "-2e3");
    FV_CHECK(j["s"].string() == "a\n\xC3\xA9\xF0\x9F\x98\x80\"");
    FV_CHECK(j["no"]["such"].type == Json::Type::Null);
    FV_CHECK(Json::parse("9007199254740993").integer() == 9007199254740993LL);
    for (const char* bad : {"", "{", "[1,]", "{\"a\" 1}", "\"abc", "\"\\u12", "\"\\q\"", "tru", "1 2", "<html>"})
        FV_CHECK_THROWS(Json::parse(bad), Failure);
    FV_CHECK_THROWS(Json::parse(QByteArray(200, '[') + QByteArray(200, ']')), Failure);
}

void testArrays() {
    Setup t;
    t.server.add("a", {{40, 30}, 'u', 2, false, R"({"sample":{"name":"Cu","temps":[1,2.5]},"ok":true,"id":"007"})", 0, yx});
    t.server.add("big", {{40, 30}, 'i', 2, true, "{}", 0, [](const auto& i) { return yx(i) - 2000; }});
    t.server.add("cube", {{2, 3, 20, 10}, 'f', 4, false, "{}", 0, [](const auto& i) { return i[0] * 1000 + i[1] * 500 + i[2] * 10 + i[3]; }});
    t.server.add("rgb", {{20, 30, 3}, 'u', 1, false, "{}", 0, [](const auto& i) { return i[0] + i[1] + i[2] * 100; }});
    t.server.add("names", {{4}, 'S', 8, false, "{}", 0, yx});

    const auto a = io::openDataSource(t.server.at("a"));
    FV_CHECK(a->path() == t.server.at("a") && a->hdus().size() == 1 && a->formatName() == "Tiled");
    FV_CHECK((a->hdus()[0].axes == std::vector<long long>{30, 40}) && a->hdus()[0].pixelTypeName() == "uint16");
    const auto image = a->readImage(0);
    FV_CHECK(image->image().DataType() == dip::DT_UINT16 && image->width() == 30 && image->height() == 40);
    FV_CHECK(image->image().At(7, 5).As<int>() == 507);
    const Metadata m = a->readHeader(0);
    FV_CHECK(m.value("SHAPE") == "(40, 30)" && m.value("sample.name") == "Cu" && m.value("sample.temps") == "[1, 2.5]" &&
             m.value("ok") == "true" && m.value("id") == "007");

    const auto big = io::openDataSource(t.server.at("big"));
    FV_CHECK(big->readImage(0)->image().At(7, 5).As<int>() == -1493);
    std::vector<float> out(6);
    big->readRegion(0, 0, 3, 5, 10, 8, 4, out.data());   // every 4th of 10 x 8
    FV_CHECK(out[0] == -1497 && out[2] == -1489 && out[3] == -1097 && out[5] == -1089);

    // Planes run through the higher axes, the last of them fastest.
    const auto cube = io::openDataSource(t.server.at("cube"));
    const auto whole = cube->readImage(0);
    FV_CHECK(whole->planeCount() == 6 && whole->image().At(dip::UnsignedArray{4, 5, 2, 1}).As<double>() == 2054);
    std::vector<float> plane(200);
    cube->readRegion(0, 5, 0, 0, 10, 20, 1, plane.data());
    FV_CHECK(plane[54] == 2054);
    cube->readRegion(0, 4, 0, 0, 10, 20, 1, plane.data());   // the same place in another plane
    FV_CHECK(plane[54] == 1554);

    const auto rgb = io::openDataSource(t.server.at("rgb"));
    FV_CHECK((rgb->hdus()[0].axes == std::vector<long long>{30, 20, 3}));
    FV_CHECK(rgb->readImage(0)->image().At(dip::UnsignedArray{7, 5, 2}).As<int>() == 212);
    std::vector<float> one(1);
    rgb->readRegion(0, 1, 7, 5, 1, 1, 1, one.data());
    FV_CHECK(one[0] == 112);

    const auto names = io::openDataSource(t.server.at("names"));
    FV_CHECK(!names->hdus()[0].hasImageData());
    FV_CHECK_THROWS(names->readImage(0), Failure);
    FV_CHECK_THROWS(big->readRegion(0, 0, 25, 0, 10, 1, 1, out.data()), InvalidInput);
}

/// As a server that knows FITS serves a file.
void addFitsFile(Server& s, const QByteArray& path) {
    s.addFolder(path, R"({"rel_path":"x/y.fits"})");
    s.addFolder(path + "/PRIMARY", R"({"header":{"SIMPLE":true,"INSTRUME":"Cam","COMMENT":"one\ntwo"}})");
    for (int i = 0; i < 2; ++i) {
        const QByteArray n = QByteArray::number(i);
        s.add(path + "/SEG" + n,
              {{40, 30}, 'u', 2, false, "{\"hdu_index\":" + QByteArray::number(i + 1) +
                                            ",\"header\":{\"XTENSION\":\"IMAGE\",\"BSCALE\":1,\"BZERO\":32768,\"BLANK\":-32761,"
                                            "\"DATASEC\":\"[1:30,1:40]\",\"DETSEC\":\"[" +
                                            QByteArray::number(i * 30 + 1) + ":" + QByteArray::number(i * 30 + 30) +
                                            ",1:40]\",\"EXTNAME\":\"SEG" + n + "\"}}",
               0, yx});
    }
}

void testFolders() {
    Setup t;
    addFitsFile(t.server, "night/f.fits");
    t.server.folders["night"] = "{}";
    t.server.children[""] = {"night"};
    addFitsFile(t.server, "night/g.fits");
    const auto file = io::openDataSource(t.server.at("night/f.fits"));
    FV_CHECK(file->hdus().size() == 3 && file->hdus()[0].extName == "PRIMARY" && file->findHdu("SEG1") == 2);
    FV_CHECK(file->opensTogether());
    const Metadata primary = file->readHeader(0);
    FV_CHECK(primary.value("SIMPLE") == "T" && primary.value("INSTRUME") == "Cam");
    FV_CHECK(primary.records().size() == 4 && primary.records()[2].comment == "one" && primary.records()[3].comment == "two");
    const Metadata header = file->readHeader(1);
    FV_CHECK(header.records()[0].key == "XTENSION" && header.records()[1].key == "BSCALE");   // the header's own order
    FV_CHECK(header.value("DETSEC") == "[1:30,1:40]" && header.value("hdu_index") == "1");
    // The server has scaled the pixels: not once more, and BLANK is what it became.
    const auto image = file->readImage(1);
    FV_CHECK(image->image().At(7, 5).As<int>() == 507 && image->blankValue() == 7.0);
    std::vector<float> row(10);
    file->readRegion(1, 0, 0, 0, 10, 1, 1, row.data());
    FV_CHECK(std::isnan(row[7]) && row[8] == 8);

    // A folder of files: all listed, but nothing says they are one image.
    const auto night = io::openDataSource(t.server.at("night"));
    FV_CHECK(night->hdus().size() == 8 && night->findHdu("g.fits/SEG0") == 6 && night->hdus()[6].parent == 4);
    FV_CHECK(!night->opensTogether());
    // What the folder says of itself comes first, and moves the rest on.
    t.server.folders["night"] = R"({"observer":"B"})";
    const auto described = io::openDataSource(t.server.at("night"));
    FV_CHECK(described->hdus().size() == 9 && described->hdus()[0].extName == "/" && described->hdus()[1].parent == -1);
    FV_CHECK(described->findHdu("g.fits/SEG0") == 7 && described->hdus()[7].parent == 5);

    // More than a page of plain arrays, with what is no array between them.
    t.server.addFolder("run", R"({"operator":"A"})");
    for (int i = 0; i < 9; ++i) t.server.add("run/a" + QByteArray::number(i), {{8, 8}, 'u', 1, false, "{}", 0, yx});
    t.server.addOther("run/log", "table");
    t.server.addFolder("run/empty", "{}");
    t.server.seen();
    const auto run = io::openDataSource(t.server.at("run"));
    FV_CHECK(run->hdus().size() == 12 && run->hdus()[0].extName == "/" && run->readHeader(0).value("operator") == "A");
    FV_CHECK(run->hdus()[3].index == 3 && run->findHdu("a8") == 9 && run->hdus()[10].kindName == "table" && !run->opensTogether());
    FV_CHECK(run->defaultImageHdu() == 1);
    for (const QByteArray& r : t.server.seen()) FV_CHECK(!r.contains("search/run/empty"));
}

void testParts() {
    Setup t;
    t.server.add("large", {{3000, 2500}, 'u', 2, false, "{}", 250, [](const auto& i) { return (i[0] * 7 + i[1]) % 60000; }});
    const auto large = io::openDataSource(t.server.at("large"));
    const auto expected = [](std::size_t x, std::size_t y) { return static_cast<float>((y * 7 + x) % 60000); };
    std::vector<float> tile(256 * 256);
    const auto check = [&](std::size_t x0, std::size_t y0, std::size_t w, std::size_t h) {
        large->readRegion(0, 0, x0, y0, w, h, 1, tile.data());
        bool good = true;
        for (std::size_t y = 0; y < h; ++y)
            for (std::size_t x = 0; x < w; ++x) good = good && tile[y * w + x] == expected(x0 + x, y0 + y);
        return good;
    };
    // Tiles beside each other come from one block of the server's chunks.
    FV_CHECK(check(0, 0, 256, 256) && check(256, 0, 256, 256) && check(0, 256, 256, 256));
    FV_CHECK(t.server.pixelRequests == 1);
    // One across four blocks, and one at the far corner.
    FV_CHECK(check(700, 700, 256, 256) && check(2500 - 200, 3000 - 100, 200, 100));
    FV_CHECK(large->canReadRegion(0) && !io::readsInParts(*large, 0));   // small enough to hold
    FV_CHECK(large->partsAbove(0) < (std::size_t{1} << 30));

    // More than one request's worth, put together in order.
    t.server.add("tall", {{70, 400, 400}, 'f', 8, false, "{}", 0, [](const auto& i) { return i[0] * 1e6 + i[1] * 1000 + i[2]; }});
    t.server.pixelRequests = 0;
    const auto tall = io::openDataSource(t.server.at("tall"))->readImage(0);
    FV_CHECK(t.server.pixelRequests == 6);
    bool good = true;
    for (const int p : {0, 12, 13, 14, 38, 69})
        good = good && tall->image().At(dip::UnsignedArray{399, 7, dip::uint(p)}).As<double>() == p * 1e6 + 7399;
    FV_CHECK(good);
}

void testKeys() {
    QTemporaryDir dir;
    const std::filesystem::path file = std::filesystem::path(dir.path().toStdString()) / "sub" / "keys.json";
    Setup t;
    t.server.key = "s3cret";
    t.server.add("a", {{4, 5}, 'u', 2, false, "{}", 0, yx});
    const QUrl origin = Address::parse(QString::fromStdString(t.server.at("a"))).origin;
    const std::string wanted = messageOf([&] { io::openDataSource(t.server.at("a")); });
    FV_CHECK(has(wanted, "needs an API key") && t.client->wantsKey(origin));
    FV_CHECK_THROWS(io::openDataSource(t.server.at("a")), KeyNeeded);
    t.client->keys().set(origin, "wrong", false);
    const std::string refused = messageOf([&] { io::openDataSource(t.server.at("a")); });
    FV_CHECK(has(refused, "does not accept the API key") && !has(refused, "wrong"));
    t.client->keys().set(origin, "s3cret", false);
    FV_CHECK(io::openDataSource(t.server.at("a"))->readImage(0)->image().At(1, 1).As<int>() == 101);
    FV_CHECK(!t.client->wantsKey(origin));

    // It does not follow a redirection to another server.
    Server other;
    t.server.redirect = "http://127.0.0.1:" + QByteArray::number(other.port()) + "/api/v1/array/full/a";
    FV_CHECK_THROWS(io::openDataSource(t.server.at("a"))->readImage(0), Failure);
    FV_CHECK(other.seen().isEmpty());

    // Kept in a file for the user alone, only if asked to.
    app::tiled::Keys keys(file);
    FV_CHECK(keys.set(origin, "k1", false).isEmpty() && !std::filesystem::exists(file));
    FV_CHECK(keys.set(origin, "k2", true).isEmpty());
    FV_CHECK(app::tiled::Keys(file).of(origin) == "k2" && app::tiled::Keys(file).of(QUrl(QStringLiteral("http://else"))).isEmpty());
#ifndef _WIN32
    using std::filesystem::perms;
    FV_CHECK((std::filesystem::status(file).permissions() & (perms::group_all | perms::others_all)) == perms::none);
#endif
    FV_CHECK(keys.set(origin, {}, true).isEmpty() && app::tiled::Keys(file).of(origin).isEmpty());
}

void testProblems() {
    Setup t;
    t.server.prefix = "/lab/tiled";
    t.server.add("a", {{40, 30}, 'u', 2, false, "{}", 0, yx});
    const auto a = io::openDataSource(t.server.at("a"));   // the prefix is found
    FV_CHECK(a->readImage(0)->width() == 30);
    FV_CHECK(has(messageOf([&] { io::openDataSource(t.server.at("nope")); }), "No such entry"));
    t.server.cutShort = true;
    FV_CHECK(has(messageOf([&] { a->readImage(0); }), "1200 bytes where 2400"));
    t.server.cutShort = false;

    Server plain;   // answers, but is no Tiled where it is looked for
    plain.prefix = "/a/b/c/d";
    const std::string none = messageOf([&] { io::openDataSource("tiled://127.0.0.1:" + std::to_string(plain.port()) + "/x"); });
    FV_CHECK(has(none, "no Tiled server answers"));

    // Part of a saved mosaic, by its address wherever that file is.
    QTemporaryDir dir;
    const std::string saved = dir.path().toStdString() + "/m.fvmosaic";
    io::MosaicDefinition d;
    io::MosaicLayer l;
    l.path = t.server.at("a");
    l.hdu = 0;
    d.layers = {l};
    d.write(saved);
    FV_CHECK(io::MosaicDefinition::read(saved).layers[0].path == l.path);
    const auto mosaic = io::openDataSource(saved);
    FV_CHECK(mosaic->readImage(0)->image().At(7, 5).As<int>() == 507);
    FV_CHECK(mosaic->partsAbove(0) == a->partsAbove(0));
    FV_CHECK(ViewMemory::canonical(l.path).string() == l.path);

    t.client->stop();
    FV_CHECK(has(messageOf([&] { a->readImage(0); }), "closing"));
}

/// A night of two FITS files, and more plain things than a page holds.
void addTree(Server& s) {
    s.folders["night"] = "{}";
    s.children[""] = {"night", "run"};
    addFitsFile(s, "night/f.fits");
    addFitsFile(s, "night/g.fits");
    s.folders["run"] = "{}";
    s.addOther("run/log", "table");
    s.addFolder("run/empty", "{}");
    s.addFolder("sha256:" + QByteArray(8, 'a') + QByteArray(56, '0'), "{}");
    s.add("run/line", {{9}, 'f', 4, false, "{}", 0, yx});
    for (int i = 0; i < 9; ++i) s.add("run/a" + QByteArray::number(i), {{8, 6, 3}, 'f', 4, false, "{}", 0, yx});
}

void testListing() {
    Setup t;
    t.server.prefix = "/lab";
    addTree(t.server);
    const auto at = [&](const char* path) { return Address::parse(QString::fromStdString(t.server.at(path))); };
    t.server.seen();
    app::tiled::Listing run = listFolder(*t.client, at("run"));
    FV_CHECK(run.entries.size() == 7 && run.more && run.next == 7 && run.total == 12);
    FV_CHECK(!run.entries[0].image && !run.entries[0].folder && run.entries[0].kind == QStringLiteral("table"));
    FV_CHECK(run.entries[1].folder && run.entries[1].empty);
    FV_CHECK(!run.entries[2].image && run.entries[2].size == QStringLiteral("9"));   // a line is no image
    FV_CHECK(run.entries[3].image && run.entries[3].id == QStringLiteral("a0") && run.entries[3].kind == QStringLiteral("float32") &&
             run.entries[3].size == QStringLiteral("3 x 6 x 8"));
    run = listFolder(*t.client, at("run"), run.next);
    FV_CHECK(run.entries.size() == 5 && !run.more && run.next == 12 && run.entries.back().id == QStringLiteral("a8"));
    const auto seen = t.server.seen();
    FV_CHECK(seen.back().contains("fields=structure&") || seen.back().contains("fields=structure "));   // no headers sent
    const app::tiled::Listing night = listFolder(*t.client, at("night"));
    FV_CHECK(night.entries.size() == 2 && night.entries[0].folder && !night.entries[0].empty && night.entries[0].size == QStringLiteral("3"));

    FV_CHECK(holdsOneFile(*t.client, at("night/f.fits")) && !holdsOneFile(*t.client, at("night")) && !holdsOneFile(*t.client, at("run")) &&
             !holdsOneFile(*t.client, at("run/empty")));
    FV_CHECK(entryAt(*t.client, at("night/f.fits/SEG0")).image && entryAt(*t.client, at("")).folder);
    FV_CHECK_THROWS(entryAt(*t.client, at("nope")), Failure);
}

/// Lets the window's events run until something holds, 10 s at most.
bool until(const std::function<bool()>& done) {
    QElapsedTimer t;
    t.start();
    while (!done() && t.elapsed() < 10000) QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    return done();
}

void testPanel() {
    Setup t;
    t.server.key = "s3cret";
    addTree(t.server);
    app::TiledPanel panel;
    QStringList opened;
    std::vector<std::function<void()>> retries;
    panel.setClient(t.client, [&](const QString& address, std::function<void()> retry) {
        if (!t.client->wantsKey(Address::parse(address).origin)) return false;
        retries.push_back(std::move(retry));
        return true;
    });
    QObject::connect(&panel, &app::TiledPanel::openRequested, [&](const QString& address, bool) { opened << address; });
    auto* tree = panel.findChild<QTreeWidget*>();
    const auto child = [](QTreeWidgetItem* parent, const char* name) {
        for (int i = 0; i < parent->childCount(); ++i)
            if (parent->child(i)->text(0) == QString::fromUtf8(name)) return parent->child(i);
        return static_cast<QTreeWidgetItem*>(nullptr);
    };
    const auto address = [&](const char* path) { return QString::fromStdString(t.server.at(path)); };
    const QString server = QStringLiteral("http://127.0.0.1:%1").arg(t.server.port());

    // The key is asked for, then all goes on; the server is remembered without it.
    panel.connectTo(server);
    FV_CHECK(until([&] { return retries.size() == 1; }) && tree->topLevelItemCount() == 0);
    panel.connectTo(server + QStringLiteral("/?api_key=s3cret"));
    FV_CHECK(until([&] { return tree->topLevelItemCount() == 1 && child(tree->topLevelItem(0), "night"); }));
    FV_CHECK(QSettings().value(QStringLiteral("tiled/recentServers")).toStringList() == QStringList{server});
    FV_CHECK(opened.isEmpty());
    FV_CHECK(child(tree->topLevelItem(0), "sha256:aaaaaaaa\xE2\x80\xA6"));   // a checksum, cut short

    // A folder that is a file is opened; another is listed, page by page.
    QTreeWidgetItem* root = tree->topLevelItem(0);
    QTreeWidgetItem* night = child(root, "night");
    emit tree->itemDoubleClicked(night, 0);
    FV_CHECK(until([&] { return child(night, "g.fits"); }) && night->isExpanded() && opened.isEmpty());
    emit tree->itemDoubleClicked(child(night, "g.fits"), 0);
    FV_CHECK(until([&] { return !opened.isEmpty(); }) && opened == QStringList{address("night/g.fits")});
    FV_CHECK(!child(night, "g.fits")->isExpanded());
    QTreeWidgetItem* run = child(root, "run");
    run->setExpanded(true);
    FV_CHECK(until([&] { return child(run, "a3"); }) && run->childCount() == 8 && !child(run, "a8"));
    opened.clear();
    emit tree->itemDoubleClicked(run->child(7), 0);   // "More…"
    FV_CHECK(run->childCount() == 8 && run->child(7)->isDisabled());   // "Listing…" in its place
    FV_CHECK(until([&] { return child(run, "a8"); }) && run->childCount() == 12);
    emit tree->itemDoubleClicked(child(run, "log"), 0);
    emit tree->itemDoubleClicked(child(run, "a8"), 0);
    FV_CHECK(opened == QStringList{address("run/a8")});

    // Straight to an image: it opens, and the folder it is in is listed.
    opened.clear();
    panel.connectTo(server + QStringLiteral("/ui/browse/night/f.fits/SEG1"));
    FV_CHECK(until([&] { return tree->topLevelItemCount() == 2 && !opened.isEmpty(); }) && opened == QStringList{address("night/f.fits/SEG1")});
    FV_CHECK(until([&] { return child(tree->topLevelItem(1), "SEG0"); }));

    // The server is known already: the same item, listed again.
    panel.connectTo(server);
    FV_CHECK(until([&] { return tree->currentItem() == root && child(root, "night"); }) && tree->topLevelItemCount() == 2);

    // A listing that fails says so, and is tried again with a new key.
    t.server.key = "changed";
    root->setExpanded(false);
    QTreeWidgetItem* again = child(root, "night");
    again->setExpanded(true);
    retries.clear();
    FV_CHECK(until([&] { return retries.size() == 1; }) && again->childCount() == 1 && again->child(0)->isDisabled());
    t.client->keys().set(Address::parse(address("")).origin, "changed", false);
    retries.front()();
    FV_CHECK(until([&] { return child(again, "f.fits"); }) && again->childCount() == 2);
    // Without the question answered, expanding it once more does it.
    t.server.key = "s3cret";
    QTreeWidgetItem* other = child(root, "run");
    other->setExpanded(true);
    FV_CHECK(until([&] { return retries.size() == 2; }) && other->childCount() == 1);
    t.client->keys().set(Address::parse(address("")).origin, "s3cret", false);
    other->setExpanded(false);
    other->setExpanded(true);
    FV_CHECK(until([&] { return child(other, "a0"); }));

    // What cannot be connected to is said, and leaves nothing behind.
    const auto box = [&] { return panel.findChild<QMessageBox*>(); };
    panel.connectTo(server + QStringLiteral("/nope"));
    FV_CHECK(until([&] { return box(); }) && box()->text().contains(QStringLiteral("No such entry")));
    FV_CHECK(tree->topLevelItemCount() == 2);
    t.client->stop();
}

} // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    QTemporaryDir settings;   // not the user's own
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
    QCoreApplication::setOrganizationName(QStringLiteral("FVoyagerTest"));
    QCoreApplication::setApplicationName(QStringLiteral("tiled"));
    fv::test::run("addresses", testAddresses);
    fv::test::run("web addresses", testWebAddresses);
    fv::test::run("JSON", testJson);
    fv::test::run("arrays", testArrays);
    fv::test::run("folders", testFolders);
    fv::test::run("reading in parts", testParts);
    fv::test::run("API keys", testKeys);
    fv::test::run("problems", testProblems);
    fv::test::run("listing", testListing);
    fv::test::run("panel", testPanel);
    return fv::test::report();
}
