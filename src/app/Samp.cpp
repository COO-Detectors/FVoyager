#include "Samp.h"

#include <QCoreApplication>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QHostAddress>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSysInfo>
#include <QTcpServer>
#include <QTcpSocket>
#include <QXmlStreamReader>
#include <QXmlStreamWriter>

#include <algorithm>
#include <utility>

namespace fv::app {

namespace xmlrpc {
namespace {

constexpr int kMaxDepth = 32;

void writeValue(QXmlStreamWriter& xml, const QVariant& value) {
    xml.writeStartElement(QStringLiteral("value"));
    if (value.typeId() == QMetaType::QVariantMap) {
        xml.writeStartElement(QStringLiteral("struct"));
        const QVariantMap map = value.toMap();
        for (auto it = map.begin(); it != map.end(); ++it) {
            xml.writeStartElement(QStringLiteral("member"));
            xml.writeTextElement(QStringLiteral("name"), it.key());
            writeValue(xml, it.value());
            xml.writeEndElement();
        }
        xml.writeEndElement();
    } else if (value.typeId() == QMetaType::QVariantList || value.typeId() == QMetaType::QStringList) {
        xml.writeStartElement(QStringLiteral("array"));
        xml.writeStartElement(QStringLiteral("data"));
        for (const QVariant& item : value.toList()) writeValue(xml, item);
        xml.writeEndElement();
        xml.writeEndElement();
    } else {
        xml.writeTextElement(QStringLiteral("string"), value.toString());
    }
    xml.writeEndElement();
}

QByteArray document(const std::function<void(QXmlStreamWriter&)>& write) {
    QByteArray out;
    QXmlStreamWriter xml(&out);
    xml.writeStartDocument();
    write(xml);
    xml.writeEndDocument();
    return out;
}

/// The reader is on <value>; leaves it on </value>.
QVariant readValue(QXmlStreamReader& xml, int depth) {
    if (depth > kMaxDepth) {
        xml.raiseError(QStringLiteral("nested too deeply"));
        return {};
    }
    QString text;
    QVariant value;
    bool typed = false;
    while (!xml.atEnd()) {
        const auto token = xml.readNext();
        if (token == QXmlStreamReader::Characters && !typed) text += xml.text();
        if (token == QXmlStreamReader::EndElement) break;
        if (token != QXmlStreamReader::StartElement) continue;
        typed = true;
        if (xml.name() == QLatin1String("struct")) {
            QVariantMap map;
            while (xml.readNextStartElement()) {
                if (xml.name() != QLatin1String("member")) {
                    xml.skipCurrentElement();
                    continue;
                }
                QString name;
                QVariant member;
                while (xml.readNextStartElement()) {
                    if (xml.name() == QLatin1String("name")) name = xml.readElementText();
                    else if (xml.name() == QLatin1String("value")) member = readValue(xml, depth + 1);
                    else xml.skipCurrentElement();
                }
                map.insert(name, member);
            }
            value = map;
        } else if (xml.name() == QLatin1String("array")) {
            QVariantList list;
            while (xml.readNextStartElement()) {
                if (xml.name() != QLatin1String("data")) {
                    xml.skipCurrentElement();
                    continue;
                }
                while (xml.readNextStartElement()) {
                    if (xml.name() == QLatin1String("value")) list << readValue(xml, depth + 1);
                    else xml.skipCurrentElement();
                }
            }
            value = list;
        } else {
            value = xml.readElementText();
        }
    }
    return typed ? value : QVariant(text);   // without a type: a string
}

/// The reader is on <params>.
QVariantList readParams(QXmlStreamReader& xml) {
    QVariantList out;
    while (xml.readNextStartElement()) {
        if (xml.name() != QLatin1String("param")) {
            xml.skipCurrentElement();
            continue;
        }
        while (xml.readNextStartElement()) {
            if (xml.name() == QLatin1String("value")) out << readValue(xml, 0);
            else xml.skipCurrentElement();
        }
    }
    return out;
}

} // namespace

QByteArray writeCall(const QString& method, const QVariantList& arguments) {
    return document([&](QXmlStreamWriter& xml) {
        xml.writeStartElement(QStringLiteral("methodCall"));
        xml.writeTextElement(QStringLiteral("methodName"), method);
        xml.writeStartElement(QStringLiteral("params"));
        for (const QVariant& argument : arguments) {
            xml.writeStartElement(QStringLiteral("param"));
            writeValue(xml, argument);
            xml.writeEndElement();
        }
    });
}

QByteArray writeResponse(const QVariant& value) {
    return document([&](QXmlStreamWriter& xml) {
        xml.writeStartElement(QStringLiteral("methodResponse"));
        xml.writeStartElement(QStringLiteral("params"));
        xml.writeStartElement(QStringLiteral("param"));
        writeValue(xml, value);
    });
}

QByteArray writeFault(const QString& message) {
    return document([&](QXmlStreamWriter& xml) {
        xml.writeStartElement(QStringLiteral("methodResponse"));
        xml.writeStartElement(QStringLiteral("fault"));
        xml.writeStartElement(QStringLiteral("value"));
        xml.writeStartElement(QStringLiteral("struct"));
        xml.writeStartElement(QStringLiteral("member"));
        xml.writeTextElement(QStringLiteral("name"), QStringLiteral("faultCode"));
        xml.writeStartElement(QStringLiteral("value"));
        xml.writeTextElement(QStringLiteral("int"), QStringLiteral("1"));
        xml.writeEndElement();
        xml.writeEndElement();
        xml.writeStartElement(QStringLiteral("member"));
        xml.writeTextElement(QStringLiteral("name"), QStringLiteral("faultString"));
        writeValue(xml, message);
    });
}

std::optional<Call> parseCall(const QByteArray& data) {
    QXmlStreamReader xml(data);
    if (!xml.readNextStartElement() || xml.name() != QLatin1String("methodCall")) return std::nullopt;
    Call out;
    while (xml.readNextStartElement()) {
        if (xml.name() == QLatin1String("methodName")) out.method = xml.readElementText().trimmed();
        else if (xml.name() == QLatin1String("params")) out.arguments = readParams(xml);
        else xml.skipCurrentElement();
    }
    if (xml.hasError() || out.method.isEmpty()) return std::nullopt;
    return out;
}

Response parseResponse(const QByteArray& data) {
    QXmlStreamReader xml(data);
    Response out;
    bool found = false;
    if (xml.readNextStartElement() && xml.name() == QLatin1String("methodResponse")) {
        found = true;
        while (xml.readNextStartElement()) {
            if (xml.name() == QLatin1String("params")) {
                const QVariantList values = readParams(xml);
                if (!values.isEmpty()) out.value = values.front();
            } else if (xml.name() == QLatin1String("fault")) {
                out.fault = QStringLiteral("unknown error");
                while (xml.readNextStartElement()) {
                    if (xml.name() != QLatin1String("value")) {
                        xml.skipCurrentElement();
                        continue;
                    }
                    const QString why = readValue(xml, 0).toMap().value(QStringLiteral("faultString")).toString();
                    if (!why.isEmpty()) out.fault = why;
                }
            } else {
                xml.skipCurrentElement();
            }
        }
    }
    if (!found || xml.hasError()) return {{}, QStringLiteral("not an XML-RPC response")};
    return out;
}

} // namespace xmlrpc

QString localFileOf(const QString& text) {
    QUrl url(text.trimmed());
    if (!url.isLocalFile()) return {};
    // QUrl takes any host for a network share; "file://localhost/…", which
    // ds9 writes, is a file here.
    if (const QString host = url.host(); !host.isEmpty()) {
        if (host.compare(QLatin1String("localhost"), Qt::CaseInsensitive) != 0 && host != QLatin1String("127.0.0.1") &&
            host.compare(QSysInfo::machineHostName(), Qt::CaseInsensitive) != 0)
            return {};
        url.setHost(QString());
    }
    return url.toLocalFile();
}

QString fileUrlOf(const QString& path) {
    return QString::fromLatin1(QUrl::fromLocalFile(path).toEncoded());
}

namespace {

constexpr qsizetype kMaxHead = 64 * 1024;
constexpr qsizetype kMaxBody = 8 * 1024 * 1024;

const QString kHubEvents[] = {QStringLiteral("samp.hub.event.shutdown"), QStringLiteral("samp.hub.event.register"),
                              QStringLiteral("samp.hub.event.unregister"), QStringLiteral("samp.hub.event.metadata"),
                              QStringLiteral("samp.hub.event.subscriptions"), QStringLiteral("samp.hub.disconnect")};
const QString kPing = QStringLiteral("samp.app.ping");

bool isHubEvent(const QString& mtype) {
    return std::find(std::begin(kHubEvents), std::end(kHubEvents), mtype) != std::end(kHubEvents);
}

/// The file the hub writes: where it listens, and the secret to register.
struct Lockfile {
    QUrl hub;
    QString secret;
    QString problem;
};

Lockfile readLockfile() {
    Lockfile out;
    QString path = QDir::homePath() + QStringLiteral("/.samp");
    if (qEnvironmentVariableIsSet("SAMP_HUB")) {
        const QString value = qEnvironmentVariable("SAMP_HUB");
        const QString prefix = QStringLiteral("std-lockurl:");
        path = value.startsWith(prefix) ? localFileOf(value.mid(prefix.size())) : QString();
        if (path.isEmpty()) {
            out.problem = SampClient::tr("SAMP_HUB names no hub on this computer: %1").arg(value);
            return out;
        }
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        out.problem = SampClient::tr("no hub is running");
        return out;
    }
    QString text = QString::fromUtf8(file.read(kMaxHead));
    text.replace(QLatin1Char('\r'), QLatin1Char('\n'));
    for (const QString& line : text.split(QLatin1Char('\n'))) {
        const qsizetype equals = line.indexOf(QLatin1Char('='));
        if (line.startsWith(QLatin1Char('#')) || equals < 0) continue;
        const QString name = line.left(equals).trimmed(), value = line.mid(equals + 1).trimmed();
        if (name == QLatin1String("samp.secret")) out.secret = value;
        if (name == QLatin1String("samp.hub.xmlrpc.url")) out.hub = QUrl(value);
    }
    if (out.secret.isEmpty() || !out.hub.isValid() || out.hub.scheme() != QLatin1String("http"))
        out.problem = SampClient::tr("%1 does not describe a hub").arg(QDir::toNativeSeparators(path));
    return out;
}

QByteArray httpAnswer(const QByteArray& status, const QByteArray& body) {
    return "HTTP/1.1 " + status + "\r\nContent-Type: text/xml\r\nContent-Length: " + QByteArray::number(body.size()) +
           "\r\nConnection: close\r\n\r\n" + body;
}

} // namespace

bool SampClient::Peer::takes(const QString& mtype) const {
    return std::any_of(subscriptions.begin(), subscriptions.end(), [&](const QString& s) {
        if (s == QLatin1String("*") || s == mtype) return true;
        return s.endsWith(QLatin1String(".*")) && mtype.startsWith(QStringView(s).chopped(1));
    });
}

SampClient::SampClient(QObject* parent)
    : QObject(parent), network_(new QNetworkAccessManager(this)), server_(new QTcpServer(this)) {
    network_->setProxy(QNetworkProxy::NoProxy);   // the hub is on this computer
    server_->setProxy(QNetworkProxy::NoProxy);
    connect(server_, &QTcpServer::newConnection, this, [this] {
        while (QTcpSocket* socket = server_->nextPendingConnection()) {
            connect(socket, &QTcpSocket::readyRead, this, [this, socket] { readRequest(socket); });
            connect(socket, &QTcpSocket::disconnected, this, [this, socket] {
                requests_.remove(socket);
                socket->deleteLater();
            });
        }
    });
    timer_.setSingleShot(true);
    connect(&timer_, &QTimer::timeout, this, &SampClient::look);
    refresh_.setSingleShot(true);
    refresh_.setInterval(200);   // programs register, describe themselves and subscribe in a row
    connect(&refresh_, &QTimer::timeout, this, &SampClient::refreshPeers);
}

SampClient::~SampClient() { stop(); }

void SampClient::handle(const QString& mtype, Handler handler) { handlers_.insert(mtype, std::move(handler)); }

void SampClient::setIntervals(int lookMs, int checkMs) {
    lookMs_ = lookMs;
    checkMs_ = checkMs;
}

void SampClient::start() {
    if (running_) return;
    running_ = true;
    look();
}

void SampClient::stop() {
    if (!running_) return;
    running_ = false;
    timer_.stop();
    refresh_.stop();
    if (!key_.isEmpty()) {
        QEventLoop loop;
        QTimer::singleShot(1000, &loop, &QEventLoop::quit);
        hubCall(QStringLiteral("samp.hub.unregister"), {}, [&loop](const xmlrpc::Response&) { loop.quit(); });
        loop.exec(QEventLoop::ExcludeUserInputEvents);
    }
    lost({});
}

void SampClient::look() {
    if (!running_) return;
    if (connected_) {   // still there?
        call(QStringLiteral("samp.hub.ping"), {key_}, [this](const xmlrpc::Response& r) {
            if (r.fault.isEmpty()) timer_.start(checkMs_);
            else lost(tr("the hub no longer answers"));
        });
        return;
    }
    if (looking_) return;
    const Lockfile lock = readLockfile();
    if (!lock.problem.isEmpty()) {
        setProblem(lock.problem);
        timer_.start(lookMs_);
        return;
    }
    if (!server_->isListening() && !server_->listen(QHostAddress::LocalHost)) {
        setProblem(server_->errorString());
        timer_.start(lookMs_);
        return;
    }
    looking_ = true;
    hub_ = lock.hub;
    call(QStringLiteral("samp.hub.register"), {lock.secret}, [this](const xmlrpc::Response& r) {
        const QVariantMap info = r.value.toMap();
        key_ = info.value(QStringLiteral("samp.private-key")).toString();
        hubId_ = info.value(QStringLiteral("samp.hub-id")).toString();
        selfId_ = info.value(QStringLiteral("samp.self-id")).toString();
        if (key_.isEmpty()) lost(tr("the hub does not answer: %1").arg(r.fault.isEmpty() ? tr("no key") : r.fault));
        else setUp();
    });
}

void SampClient::setUp() {
    const auto then = [this](Answer next) -> Answer {
        return [this, next = std::move(next)](const xmlrpc::Response& r) {
            if (r.fault.isEmpty()) next(r);
            else lost(tr("the hub refused: %1").arg(r.fault));
        };
    };
    QVariantMap subscriptions;
    for (const QString& event : kHubEvents) subscriptions.insert(event, QVariantMap());
    subscriptions.insert(kPing, QVariantMap());
    for (auto it = handlers_.begin(); it != handlers_.end(); ++it) subscriptions.insert(it.key(), QVariantMap());
    const QVariantMap metadata{
        {QStringLiteral("samp.name"), QStringLiteral("FVoyager")},
        {QStringLiteral("samp.description.text"), QStringLiteral("Viewer for scientific detector images")}};
    const QString url = QStringLiteral("http://127.0.0.1:%1/").arg(server_->serverPort());

    hubCall(QStringLiteral("samp.hub.setXmlrpcCallback"), {url}, then([=, this](const xmlrpc::Response&) {
        hubCall(QStringLiteral("samp.hub.declareMetadata"), {metadata}, then([=, this](const xmlrpc::Response&) {
            hubCall(QStringLiteral("samp.hub.declareSubscriptions"), {subscriptions},
                    then([this](const xmlrpc::Response&) {
                        looking_ = false;
                        connected_ = true;
                        problem_.clear();
                        timer_.start(checkMs_);
                        emit connectionChanged();
                        refreshPeers();
                    }));
        }));
    }));
}

void SampClient::setProblem(const QString& why) {
    if (problem_ == why) return;
    problem_ = why;
    emit connectionChanged();
}

void SampClient::lost(const QString& why) {
    ++session_;
    ++refreshSerial_;
    key_.clear();
    hubId_.clear();
    selfId_.clear();
    looking_ = false;
    server_->close();
    const bool was = std::exchange(connected_, false);
    const bool had = !peers_.empty();
    peers_.clear();
    problem_ = why;
    const auto waiting = std::exchange(waiting_, {});
    for (const Done& done : waiting) done(tr("the hub went away"));
    if (running_) timer_.start(lookMs_);
    if (was || !why.isEmpty()) emit connectionChanged();
    if (had) emit peersChanged();
}

void SampClient::call(const QString& method, const QVariantList& arguments, Answer answer) {
    QNetworkRequest request(hub_);
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("text/xml"));
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("FVoyager"));
    request.setAttribute(QNetworkRequest::Http2AllowedAttribute, false);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setRawHeader("Connection", "close");
    request.setTransferTimeout(10000);
    QNetworkReply* reply = network_->post(request, xmlrpc::writeCall(method, arguments));
    connect(reply, &QNetworkReply::finished, this, [this, reply, session = session_, answer = std::move(answer)] {
        reply->deleteLater();
        if (session != session_) return;   // of a connection since lost
        if (reply->error() != QNetworkReply::NoError) answer({{}, reply->errorString()});
        else answer(xmlrpc::parseResponse(reply->readAll()));
    });
}

void SampClient::hubCall(const QString& method, QVariantList arguments, Answer answer) {
    arguments.prepend(key_);
    call(method, arguments, std::move(answer));
}

void SampClient::refreshPeers() {
    if (!connected_) return;
    const quint64 serial = ++refreshSerial_;
    hubCall(QStringLiteral("samp.hub.getRegisteredClients"), {}, [this, serial](const xmlrpc::Response& r) {
        if (serial != refreshSerial_) return;
        // Each program's name and subscriptions, asked for side by side; the
        // last answer brings the new list in.
        struct Found {
            std::vector<Peer> peers;
            std::size_t open = 1;
        };
        const auto found = std::make_shared<Found>();
        const auto one = [this, found, serial] {
            if (--found->open > 0 || serial != refreshSerial_) return;
            std::sort(found->peers.begin(), found->peers.end(), [](const Peer& a, const Peer& b) {
                const int order = a.name.localeAwareCompare(b.name);
                return order != 0 ? order < 0 : a.id < b.id;
            });
            peers_ = std::move(found->peers);
            emit peersChanged();
        };
        for (const QVariant& id : r.value.toList())
            if (id.toString() != hubId_ && id.toString() != selfId_)
                found->peers.push_back({id.toString(), id.toString(), {}});
        found->open += 2 * found->peers.size();
        for (std::size_t i = 0; i < found->peers.size(); ++i) {
            const QString id = found->peers[i].id;
            hubCall(QStringLiteral("samp.hub.getMetadata"), {id}, [found, i, one](const xmlrpc::Response& meta) {
                const QString name = meta.value.toMap().value(QStringLiteral("samp.name")).toString().simplified();
                if (!name.isEmpty()) found->peers[i].name = name;
                one();
            });
            hubCall(QStringLiteral("samp.hub.getSubscriptions"), {id}, [found, i, one](const xmlrpc::Response& subs) {
                found->peers[i].subscriptions = subs.value.toMap().keys();
                one();
            });
        }
        one();
    });
}

void SampClient::send(const QString& peer, const QString& mtype, const QVariantMap& parameters, const Done& done) {
    if (!connected_) {
        done(tr("not connected to a hub"));
        return;
    }
    const QString tag = QString::number(++nextTag_);
    waiting_.insert(tag, done);
    const QVariantMap message{{QStringLiteral("samp.mtype"), mtype}, {QStringLiteral("samp.params"), parameters}};
    hubCall(QStringLiteral("samp.hub.call"), {peer, tag, message}, [this, tag](const xmlrpc::Response& r) {
        if (r.fault.isEmpty()) return;   // its answer comes in receiveResponse
        if (const Done failed = waiting_.take(tag)) failed(r.fault);
    });
}

void SampClient::sendAll(const QString& mtype, const QVariantMap& parameters, Done done) {
    if (!connected_) {
        done(tr("not connected to a hub"));
        return;
    }
    const QVariantMap message{{QStringLiteral("samp.mtype"), mtype}, {QStringLiteral("samp.params"), parameters}};
    hubCall(QStringLiteral("samp.hub.notifyAll"), {message},
            [done = std::move(done)](const xmlrpc::Response& r) { done(r.fault); });
}

// --- calls from the hub -------------------------------------------------------

void SampClient::readRequest(QTcpSocket* socket) {
    QByteArray& data = requests_[socket];
    data += socket->readAll();
    const auto answer = [&](const QByteArray& bytes) {
        requests_.remove(socket);
        disconnect(socket, &QTcpSocket::readyRead, this, nullptr);
        socket->write(bytes);
        socket->disconnectFromHost();
    };
    const qsizetype head = data.indexOf("\r\n\r\n");
    if (head < 0) {
        if (data.size() > kMaxHead) answer(httpAnswer("431 Request Header Fields Too Large", {}));
        return;
    }
    const QList<QByteArray> lines = data.left(head).split('\n');
    if (!lines.front().startsWith("POST ")) return answer(httpAnswer("405 Method Not Allowed", {}));
    qsizetype length = -1;
    for (const QByteArray& line : lines) {
        const qsizetype colon = line.indexOf(':');
        if (colon < 0 || line.left(colon).trimmed().toLower() != "content-length") continue;
        bool ok = false;
        length = line.mid(colon + 1).trimmed().toLongLong(&ok);
        if (!ok) length = -1;
    }
    if (length < 0) return answer(httpAnswer("411 Length Required", {}));
    if (length > kMaxBody) return answer(httpAnswer("413 Content Too Large", {}));
    if (data.size() < head + 4 + length) return;   // more to come
    answer(httpAnswer("200 OK", answerRequest(data.mid(head + 4, length))));
}

QByteArray SampClient::answerRequest(const QByteArray& body) {
    const auto call = xmlrpc::parseCall(body);
    if (!call) return xmlrpc::writeFault(QStringLiteral("not an XML-RPC call"));
    // Any program or web page here could call this port; only the hub knows
    // the key.
    const QVariantList& a = call->arguments;
    if (key_.isEmpty() || a.isEmpty() || a.front().toString() != key_)
        return xmlrpc::writeFault(QStringLiteral("wrong key"));
    const auto text = [&a](int i) { return a.value(i).toString(); };
    // The hub waits for this answer, so the message is acted on after it.
    if (call->method == QLatin1String("samp.client.receiveNotification") && a.size() == 3) {
        QMetaObject::invokeMethod(this, [this, from = text(1), m = a[2].toMap()] { deliver(from, {}, m); },
                                  Qt::QueuedConnection);
    } else if (call->method == QLatin1String("samp.client.receiveCall") && a.size() == 4) {
        QMetaObject::invokeMethod(this, [this, from = text(1), id = text(2), m = a[3].toMap()] { deliver(from, id, m); },
                                  Qt::QueuedConnection);
    } else if (call->method == QLatin1String("samp.client.receiveResponse") && a.size() == 4) {
        const QVariantMap response = a[3].toMap();
        QString error;
        if (response.value(QStringLiteral("samp.status")).toString() == QLatin1String("samp.error")) {
            error = response.value(QStringLiteral("samp.error")).toMap().value(QStringLiteral("samp.errortxt")).toString();
            if (error.isEmpty()) error = tr("it gave no reason");
        }
        if (Done done = waiting_.take(text(2)))
            QMetaObject::invokeMethod(this, [done = std::move(done), error] { done(error); }, Qt::QueuedConnection);
    } else {
        return xmlrpc::writeFault(QStringLiteral("no such method: ") + call->method);
    }
    return xmlrpc::writeResponse(QString());
}

void SampClient::deliver(const QString& sender, const QString& messageId, const QVariantMap& message) {
    if (key_.isEmpty()) return;
    const QString mtype = message.value(QStringLiteral("samp.mtype")).toString();
    SampReply::Send send = [](const QString&) {};
    if (!messageId.isEmpty())
        send = [self = QPointer<SampClient>(this), messageId, session = session_](const QString& error) {
            if (!self || self->session_ != session) return;
            QVariantMap reply;
            if (error.isEmpty()) {
                reply = {{QStringLiteral("samp.status"), QStringLiteral("samp.ok")},
                         {QStringLiteral("samp.result"), QVariantMap()}};
            } else {
                reply = {{QStringLiteral("samp.status"), QStringLiteral("samp.error")},
                         {QStringLiteral("samp.error"), QVariantMap{{QStringLiteral("samp.errortxt"), error}}}};
            }
            self->hubCall(QStringLiteral("samp.hub.reply"), {messageId, reply}, [](const xmlrpc::Response&) {});
        };
    const auto reply = std::make_shared<SampReply>(std::move(send));
    if (isHubEvent(mtype)) {
        if (sender != hubId_) return reply->finish(QStringLiteral("only the hub sends this"));
        reply->finish({});
        if (mtype == QLatin1String("samp.hub.event.shutdown")) lost(tr("the hub was closed"));
        else if (mtype == QLatin1String("samp.hub.disconnect")) lost(tr("the hub ended the connection"));
        else refresh_.start();
        return;
    }
    if (mtype == kPing) return reply->finish({});
    const auto handler = handlers_.constFind(mtype);
    if (handler == handlers_.constEnd()) return reply->finish(QStringLiteral("not supported: ") + mtype);
    const auto peer = std::find_if(peers_.begin(), peers_.end(), [&](const Peer& p) { return p.id == sender; });
    (*handler)(peer != peers_.end() ? peer->name : sender, message.value(QStringLiteral("samp.params")).toMap(), reply);
}

} // namespace fv::app
