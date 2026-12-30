// SAMP (src/app/Samp.h): the XML-RPC documents, and the client against a hub
// played by the test, over real sockets.

#include "Samp.h"
#include "testing.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>

#include <functional>
#include <map>
#include <vector>

using namespace fv::app;

namespace {

bool waitFor(const std::function<bool()>& condition, int ms = 5000) {
    QElapsedTimer clock;
    clock.start();
    while (!condition() && clock.elapsed() < ms) QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    return condition();
}

/// A POST as another program's library writes it, in two pieces. The whole
/// answer, head included.
QByteArray post(const QUrl& url, const QByteArray& body, const QByteArray& verb = "POST") {
    QTcpSocket socket;
    socket.connectToHost(url.host(), static_cast<quint16>(url.port()));
    if (!waitFor([&] { return socket.state() == QAbstractSocket::ConnectedState; })) return "no connection";
    socket.write(verb + " / HTTP/1.0\r\ncontent-length: " + QByteArray::number(body.size()) + "\r\n\r\n" + body.left(10));
    socket.flush();
    waitFor([] { return false; }, 30);
    socket.write(body.mid(10));
    waitFor([&] { return socket.state() == QAbstractSocket::UnconnectedState; });
    return socket.readAll();
}

QByteArray callText(const QByteArray& method, const std::vector<QByteArray>& values) {
    QByteArray xml = "<?xml version='1.0'?>\n<methodCall>\n<methodName>" + method + "</methodName>\n<params>\n";
    for (const QByteArray& v : values) xml += "<param>\n<value>" + v + "</value>\n</param>\n";
    return xml + "</params>\n</methodCall>\n";
}

QByteArray messageText(const QByteArray& mtype, const std::map<QByteArray, QByteArray>& parameters) {
    QByteArray xml = "<struct>\n<member><name>samp.mtype</name><value>" + mtype +
                     "</value></member>\n<member><name>samp.params</name><value><struct>";
    for (const auto& [k, v] : parameters)
        xml += "<member><name>" + k + "</name><value><string>" + v + "</string></value></member>";
    return xml + "</struct></value></member></struct>";
}

/// Answers a client's calls and records them. Programs: "c1" is ds9.
class Hub {
public:
    explicit Hub(const QString& folder) : lockfile(folder + QStringLiteral("/hub lock")) {
        server.listen(QHostAddress::LocalHost);
        QObject::connect(&server, &QTcpServer::newConnection, &server, [this] {
            QTcpSocket* socket = server.nextPendingConnection();
            auto data = std::make_shared<QByteArray>();
            QObject::connect(socket, &QTcpSocket::readyRead, socket, [this, socket, data] {
                *data += socket->readAll();
                const auto head = data->indexOf("\r\n\r\n");
                if (head < 0) return;
                const QByteArray lower = data->left(head).toLower();
                const auto at = lower.indexOf("content-length:");
                const auto length = lower.mid(at + 15).split('\r').front().trimmed().toInt();
                if (data->size() < head + 4 + length) return;
                const auto call = xmlrpc::parseCall(data->mid(head + 4));
                const QByteArray body = call ? answer(*call) : xmlrpc::writeFault(QStringLiteral("bad call"));
                socket->write("HTTP/1.0 200 OK\r\nContent-Type: text/xml\r\nContent-Length: " +
                              QByteArray::number(body.size()) + "\r\n\r\n" + body);
                socket->disconnectFromHost();
            });
        });
        QFile f(lockfile);
        if (f.open(QIODevice::WriteOnly))
            f.write("# a hub\r\nsamp.secret=s3cret\r\nsamp.hub.xmlrpc.url=http://127.0.0.1:" +
                    QByteArray::number(server.serverPort()) + "/xmlrpc\r\nsamp.profile.version=1.3\r\n");
    }

    QByteArray answer(const xmlrpc::Call& call) {
        calls[call.method].push_back(call.arguments);
        const QString first = call.arguments.value(0).toString();
        if (call.method == "samp.hub.register") {
            if (first != "s3cret") return xmlrpc::writeFault(QStringLiteral("bad secret"));
            return xmlrpc::writeResponse(
                QVariantMap{{"samp.private-key", key}, {"samp.hub-id", "hub"}, {"samp.self-id", "me"}});
        }
        if (first != key) return xmlrpc::writeFault(QStringLiteral("bad key"));
        if (call.method == "samp.hub.setXmlrpcCallback") callback = QUrl(call.arguments.value(1).toString());
        if (call.method == "samp.hub.getRegisteredClients") return xmlrpc::writeResponse(QVariantList{"hub", "c2", "c1", "me"});
        if (call.method == "samp.hub.getMetadata")
            return xmlrpc::writeResponse(call.arguments.value(1) == "c1" ? QVariantMap{{"samp.name", "ds9"}} : QVariantMap{});
        if (call.method == "samp.hub.getSubscriptions")
            return xmlrpc::writeResponse(call.arguments.value(1) == "c1"
                                             ? QVariantMap{{"image.load.fits", QVariantMap{}}, {"coord.*", QVariantMap{}}}
                                             : QVariantMap{{"table.load.votable", QVariantMap{}}});
        if (call.method == "samp.hub.call" && call.arguments.value(1) != "c1")
            return xmlrpc::writeFault(QStringLiteral("not subscribed"));
        return xmlrpc::writeResponse(QString());
    }

    QTcpServer server;
    QString lockfile;
    QString key = QStringLiteral("k1");
    QUrl callback;
    std::map<QString, std::vector<QVariantList>> calls;
};

void useHub(const QString& lockfile) {
    qputenv("SAMP_HUB", "std-lockurl:file://localhost" + QUrl::fromLocalFile(lockfile).toEncoded().mid(7));
}

void documents() {
    // The registration of the standard's section 4.4, and its answer.
    const auto call = xmlrpc::parseCall("<?xml version=\"1.0\"?><methodCall><methodName>samp.hub.register</methodName><params>"
                                        "<param><value><string>734144fdaab8400a1ec2</string></value></param>"
                                        "</params></methodCall>");
    FV_CHECK(call && call->method == "samp.hub.register");
    FV_CHECK(call && call->arguments == QVariantList{"734144fdaab8400a1ec2"});
    const auto answer = xmlrpc::parseResponse(
        "<?xml version=\"1.0\"?><methodResponse>\n <params><param><value><struct>\n"
        "<member>\n<name>samp.private-key</name>\n<value><string>client-key:1a52fdf</string></value>\n</member>"
        "<member><name>plain</name><value>a &amp; b</value></member>"
        "<member><name>n</name><value><i4>7</i4></value></member>"
        "<member><name>empty</name><value/></member>"
        "<member><name>list</name><value> <array> <data> <value>x</value> <value><string/></value></data></array> </value>"
        "</member></struct></value></param></params></methodResponse>");
    FV_CHECK(answer.fault.isEmpty());
    const QVariantMap map = answer.value.toMap();
    FV_CHECK(map.size() == 5);
    FV_CHECK(map["samp.private-key"] == "client-key:1a52fdf");
    FV_CHECK(map["plain"] == "a & b");
    FV_CHECK(map["n"] == "7");
    FV_CHECK(map["empty"].toString().isEmpty());
    FV_CHECK((map["list"].toList() == QVariantList{"x", ""}));

    const auto fault = xmlrpc::parseResponse(
        "<methodResponse><fault><value><struct><member><name>faultCode</name><value><int>4</int></value></member>"
        "<member><name>faultString</name><value><string>Too many.</string></value></member></struct></value></fault>"
        "</methodResponse>");
    FV_CHECK(fault.fault == "Too many.");
    FV_CHECK(xmlrpc::parseResponse(xmlrpc::writeFault("why <not>")).fault == "why <not>");
    FV_CHECK(!xmlrpc::parseResponse("<html>404</html>").fault.isEmpty());
    FV_CHECK(!xmlrpc::parseResponse("<methodResponse><params>").fault.isEmpty());
    FV_CHECK(!xmlrpc::parseCall("nonsense"));

    // Only strings are written, whatever the text.
    const QByteArray written = xmlrpc::writeCall("m", {QVariantMap{{"a<b", QVariantList{"1", "é&"}}}});
    FV_CHECK(written.contains("<name>a&lt;b</name><value><array><data><value><string>1</string></value>"));
    FV_CHECK(written.contains("<string>é&amp;</string>"));

    QByteArray deep = "<methodCall><methodName>m</methodName><params><param>";
    for (int i = 0; i < 100000; ++i) deep += "<value><array><data>";
    FV_CHECK(!xmlrpc::parseCall(deep));   // and no crash
}

void urls() {
    const QString path = QDir::tempPath() + "/a b#1.fits";
    FV_CHECK(localFileOf(fileUrlOf(path)) == path);
    FV_CHECK(localFileOf(QString(fileUrlOf(path)).replace("file:///", "file://localhost/")) == path);
    FV_CHECK(localFileOf(QString(fileUrlOf(path)).replace("file:///", "file:/")) == path);
    FV_CHECK(localFileOf("file://elsewhere.example/a.fits").isEmpty());
    FV_CHECK(localFileOf("http://127.0.0.1/a.fits").isEmpty());
    FV_CHECK(localFileOf("/tmp/a.fits").isEmpty());
}

void conversation() {
    QTemporaryDir folder;
    useHub(folder.path() + "/none");
    SampClient client;
    client.setIntervals(50, 60000);
    std::vector<QVariantMap> images;
    QStringList senders;
    std::shared_ptr<SampReply> owed;
    client.handle("image.load.fits", [&](const QString& sender, const QVariantMap& p, std::shared_ptr<SampReply> reply) {
        senders << sender;
        images.push_back(p);
        owed = std::move(reply);
    });
    client.start();
    FV_CHECK(!client.connected() && !client.problem().isEmpty());

    // A hub that comes later is found.
    Hub hub(folder.path());
    useHub(hub.lockfile);
    FV_CHECK(waitFor([&] { return client.connected() && client.peers().size() == 2; }));
    FV_CHECK(hub.callback.host() == "127.0.0.1");
    const QVariantMap wants = hub.calls["samp.hub.declareSubscriptions"].at(0).at(1).toMap();
    FV_CHECK(wants.contains("image.load.fits") && wants.contains("samp.app.ping") && !wants.contains("coord.pointAt.sky"));
    FV_CHECK(hub.calls["samp.hub.declareMetadata"].at(0).at(1).toMap()["samp.name"] == "FVoyager");
    FV_CHECK(client.peers()[0].name == "c2" && client.peers()[1].name == "ds9");
    FV_CHECK(client.peers()[1].takes("image.load.fits") && client.peers()[1].takes("coord.pointAt.sky"));
    FV_CHECK(!client.peers()[1].takes("coord") && !client.peers()[1].takes("table.load.votable"));

    // A call: answered at once, acted on after, replied to when done.
    const QByteArray image = messageText("image.load.fits", {{"url", "file:///x.fits"}});
    QByteArray got = post(hub.callback, callText("samp.client.receiveCall", {"k1", "c1", "msg7", image}));
    FV_CHECK(got.startsWith("HTTP/1.1 200") && got.contains("<methodResponse>") && !got.contains("fault"));
    FV_CHECK(waitFor([&] { return images.size() == 1; }));
    FV_CHECK(senders == QStringList{"ds9"} && images.at(0)["url"] == "file:///x.fits");
    FV_CHECK(hub.calls["samp.hub.reply"].empty());
    owed->finish({});
    owed->finish("only the first counts");
    FV_CHECK(waitFor([&] { return hub.calls["samp.hub.reply"].size() == 1; }));
    FV_CHECK(hub.calls["samp.hub.reply"][0].at(1) == "msg7");
    FV_CHECK(hub.calls["samp.hub.reply"][0].at(2).toMap()["samp.status"] == "samp.ok");
    // Dropped unanswered, it is an error; so is a type not subscribed to.
    post(hub.callback, callText("samp.client.receiveCall", {"k1", "c1", "msg8", image}));
    FV_CHECK(waitFor([&] { return images.size() == 2; }));
    owed.reset();
    FV_CHECK(waitFor([&] { return hub.calls["samp.hub.reply"].size() == 2; }));
    FV_CHECK(hub.calls["samp.hub.reply"][1].at(2).toMap()["samp.status"] == "samp.error");
    post(hub.callback, callText("samp.client.receiveCall", {"k1", "c1", "msg9", messageText("table.load.fits", {})}));
    FV_CHECK(waitFor([&] { return hub.calls["samp.hub.reply"].size() == 3; }));
    FV_CHECK(hub.calls["samp.hub.reply"][2].at(2).toMap()["samp.status"] == "samp.error");
    // A notification has no reply.
    post(hub.callback, callText("samp.client.receiveNotification", {"k1", "c1", image}));
    FV_CHECK(waitFor([&] { return images.size() == 3; }));
    owed->finish({});

    // Without the key, and not as a call: nothing happens.
    FV_CHECK(post(hub.callback, callText("samp.client.receiveNotification", {"k2", "c1", image})).contains("wrong key"));
    FV_CHECK(post(hub.callback, "<html/>").contains("fault"));
    FV_CHECK(post(hub.callback, "", "GET").startsWith("HTTP/1.1 405"));
    // Only the hub can say that it closes.
    QStringList states;
    QObject::connect(&client, &SampClient::connectionChanged, &client,
                     [&] { states << (client.connected() ? QStringLiteral("on") : QStringLiteral("off")); });
    post(hub.callback, callText("samp.client.receiveNotification", {"k1", "c1", messageText("samp.hub.event.shutdown", {})}));
    waitFor([] { return false; }, 100);
    FV_CHECK(images.size() == 3 && hub.calls["samp.hub.reply"].size() == 3);
    FV_CHECK(client.connected() && states.isEmpty());

    // Sending: the answer that comes is that message's.
    QStringList results;
    client.send("c1", "image.load.fits", {{"url", "a"}}, [&](const QString& e) { results << "a:" + e; });
    client.send("c1", "image.load.fits", {{"url", "b"}}, [&](const QString& e) { results << "b:" + e; });
    FV_CHECK(waitFor([&] { return hub.calls["samp.hub.call"].size() == 2; }));
    waitFor([] { return false; }, 100);
    FV_CHECK(results.isEmpty());
    std::map<QString, QByteArray> tags;
    for (const QVariantList& c : hub.calls["samp.hub.call"]) {
        FV_CHECK(c.at(3).toMap()["samp.mtype"] == "image.load.fits");
        tags[c.at(3).toMap()["samp.params"].toMap()["url"].toString()] = c.at(2).toString().toUtf8();
    }
    post(hub.callback, callText("samp.client.receiveResponse",
                                {"k1", "c1", tags["b"],
                                 "<struct><member><name>samp.status</name><value>samp.error</value></member><member>"
                                 "<name>samp.error</name><value><struct><member><name>samp.errortxt</name><value>no room"
                                 "</value></member></struct></value></member></struct>"}));
    FV_CHECK(waitFor([&] { return results == QStringList{"b:no room"}; }));
    post(hub.callback, callText("samp.client.receiveResponse",
                                {"k1", "c1", tags["a"],
                                 "<struct><member><name>samp.status</name><value>samp.ok</value></member></struct>"}));
    FV_CHECK(waitFor([&] { return results == QStringList{"b:no room", "a:"}; }));
    client.send("c2", "image.load.fits", {}, [&](const QString& e) { results << e; });
    FV_CHECK(waitFor([&] { return results.size() == 3; }) && results.last() == "not subscribed");
    client.sendAll("coord.pointAt.sky", {{"ra", "1.5"}}, [&](const QString& e) { results << e; });
    FV_CHECK(waitFor([&] { return results.size() == 4; }) && results.last().isEmpty());
    FV_CHECK(hub.calls["samp.hub.notifyAll"].at(0).at(1).toMap()["samp.params"].toMap()["ra"] == "1.5");

    // The hub closes: what was sent is given up, and a new hub is joined.
    client.send("c1", "image.load.fits", {}, [&](const QString& e) { results << e; });
    FV_CHECK(waitFor([&] { return hub.calls["samp.hub.call"].size() == 4; }));
    hub.key = "k3";
    post(hub.callback, callText("samp.client.receiveNotification", {"k1", "hub", messageText("samp.hub.event.shutdown", {})}));
    FV_CHECK(waitFor([&] { return states == QStringList{"off", "on"}; }));
    FV_CHECK(results.size() == 5 && !results.last().isEmpty());

    client.stop();
    FV_CHECK(hub.calls["samp.hub.unregister"].size() == 1 && hub.calls["samp.hub.unregister"][0].at(0) == "k3");
    FV_CHECK(!client.connected() && client.peers().empty());
    const auto before = hub.calls["samp.hub.register"].size();
    waitFor([] { return false; }, 200);
    FV_CHECK(hub.calls["samp.hub.register"].size() == before);
}

void vanishedHub() {
    QTemporaryDir folder;
    auto hub = std::make_unique<Hub>(folder.path());
    useHub(hub->lockfile);
    SampClient client;
    client.setIntervals(50, 50);
    client.start();
    FV_CHECK(waitFor([&] { return client.connected(); }));
    hub.reset();   // killed: its file stays
    FV_CHECK(waitFor([&] { return !client.connected() && !client.problem().isEmpty(); }));
    hub = std::make_unique<Hub>(folder.path());
    FV_CHECK(waitFor([&] { return client.connected(); }));
}

} // namespace

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    fv::test::run("documents", documents);
    fv::test::run("urls", urls);
    fv::test::run("conversation", conversation);
    fv::test::run("vanished hub", vanishedHub);
    return fv::test::report();
}
