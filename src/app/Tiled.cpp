#include "Tiled.h"

#include "TiledJson.h"

#include <QCoreApplication>
#include <QFile>
#include <QHostAddress>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSaveFile>
#include <QThread>
#include <QUrlQuery>

#include <algorithm>
#include <utility>

namespace fv::app::tiled {

namespace {

const QString kScheme = QStringLiteral("tiled");
constexpr int kTimeoutMs = 30000;       // without anything arriving
constexpr qsizetype kDeepestPrefix = 3;

bool thisComputer(const QString& host) {
    return host == QLatin1String("localhost") || host.endsWith(QLatin1String(".localhost")) ||
           QHostAddress(host).isLoopback();
}

/// One step of a path as it stands in an address: what would mean something
/// else there, brackets included ("…[Segment10]" picks an entry), is encoded.
QString encoded(const QString& step) {
    return QString::fromLatin1(QUrl::toPercentEncoding(step, ":@!$&'()*+,;="));
}

QString hostText(const QUrl& origin) { return origin.toString(QUrl::FullyEncoded).section(QStringLiteral("//"), 1); }

/// There was no answer at all.
class Unreachable : public Failure {
public:
    using Failure::Failure;
};

/// What went wrong, in one line.
std::string problemOf(QNetworkReply& reply, int status) {
    if (status >= 400) {
        try {
            const Json body = Json::parse(reply.readAll());
            if (const std::string detail = body["detail"].string(); !detail.empty()) return detail;
        } catch (const Failure&) {   // not Tiled's own error page
        }
        return "HTTP error " + std::to_string(status);
    }
    return reply.errorString().toStdString();
}

} // namespace

// --- Address ----------------------------------------------------------------------

bool Address::is(const QString& text) {
    const QString scheme = text.section(QStringLiteral("://"), 0, 0).toLower();
    return text.contains(QStringLiteral("://")) &&
           (scheme == kScheme || scheme == QLatin1String("tiled+http") || scheme == QLatin1String("tiled+https"));
}

Address Address::parse(const QString& text) {
    const auto refuse = [&text](const QString& why) {
        return InvalidInput((text + QStringLiteral(": ") + why).toStdString());
    };
    if (!is(text)) throw refuse(QStringLiteral("not a tiled:// address"));
    const QString scheme = text.section(QStringLiteral("://"), 0, 0).toLower();
    QString rest = text.section(QStringLiteral("://"), 1);
    // Nothing after a "?" is used, and an API key put there would end up in
    // every place the address is shown or remembered.
    if (rest.contains(QLatin1Char('?')) || rest.contains(QLatin1Char('#')))
        throw InvalidInput("a tiled:// address cannot have a \"?\" or \"#\" part; FVoyager asks for an API key when one is needed");
    const QString host = rest.section(QLatin1Char('/'), 0, 0);
    if (host.contains(QLatin1Char('@'))) throw InvalidInput("a tiled:// address cannot have a user name or password");

    Address out;
    out.origin = QUrl(QStringLiteral("https://") + host, QUrl::StrictMode);
    if (!out.origin.isValid() || out.origin.host().isEmpty()) throw refuse(QStringLiteral("no server is named"));
    const bool plain = scheme == QLatin1String("tiled+http") ||
                       (scheme == kScheme && thisComputer(out.origin.host()));
    if (plain) out.origin.setScheme(QStringLiteral("http"));
    if (out.origin.port() == (plain ? 80 : 443)) out.origin.setPort(-1);

    const QStringList steps = rest.section(QLatin1Char('/'), 1).split(QLatin1Char('/'), Qt::SkipEmptyParts);
    for (const QString& step : steps) {
        const QString decoded = QUrl::fromPercentEncoding(step.toUtf8());
        if (decoded == QLatin1String(".") || decoded == QLatin1String(".."))
            throw refuse(QStringLiteral("\"%1\" is not a name").arg(decoded));
        out.path << decoded;
    }
    // As its web page has it.
    for (qsizetype i = 0; i + 1 < out.path.size() && i <= kDeepestPrefix; ++i)
        if (out.path[i] == QLatin1String("ui") && out.path[i + 1] == QLatin1String("browse")) {
            out.path.remove(i, 2);
            break;
        }
    return out;
}

Address Address::fromWeb(const QString& given, QByteArray* key) {
    QString text = given.trimmed();
    if (is(text)) return parse(text);
    const auto starts = [&text](const char* scheme) { return text.startsWith(QLatin1String(scheme), Qt::CaseInsensitive); };
    if (!text.contains(QStringLiteral("://"))) {
        const QString host = QUrl(QStringLiteral("http://") + text.section(QLatin1Char('/'), 0, 0)).host();
        text.prepend(thisComputer(host) ? QStringLiteral("http://") : QStringLiteral("https://"));
    }
    if (!starts("http://") && !starts("https://"))
        throw InvalidInput("a Tiled server's address starts with http:// or https://");
    text = text.section(QLatin1Char('#'), 0, 0);
    if (key) *key = QUrlQuery(text.section(QLatin1Char('?'), 1)).queryItemValue(QStringLiteral("api_key"), QUrl::FullyDecoded).toUtf8();
    return parse(QStringLiteral("tiled+") + text.section(QLatin1Char('?'), 0, 0));
}

QString Address::web() const {
    QString out = origin.toString(QUrl::FullyEncoded);
    for (const QString& step : path) out += QLatin1Char('/') + encoded(step);
    return out;
}

QString Address::text() const {
    const bool plain = origin.scheme() == QLatin1String("http");
    const bool usual = plain == thisComputer(origin.host());
    QString out = (usual ? kScheme : plain ? QStringLiteral("tiled+http") : QStringLiteral("tiled+https")) +
                  QStringLiteral("://") + hostText(origin);
    for (const QString& step : path) out += QLatin1Char('/') + encoded(step);
    return out;
}

// --- Keys -------------------------------------------------------------------------

Keys::Keys(std::filesystem::path file) : file_(std::move(file)) {
    if (file_.empty()) return;
    QFile in(file_);
    if (!in.open(QIODevice::ReadOnly)) return;   // none saved yet
    const QJsonObject all = QJsonDocument::fromJson(in.readAll()).object();
    for (auto it = all.begin(); it != all.end(); ++it)
        if (it.value().isString()) saved_[it.key()] = it.value().toString().toUtf8();
    keys_ = saved_;
}

QByteArray Keys::of(const QUrl& origin) const {
    const std::lock_guard lock(mutex_);
    const auto it = keys_.find(origin.toString());
    return it == keys_.end() ? QByteArray() : it->second;
}

QString Keys::set(const QUrl& origin, const QByteArray& key, bool remember) {
    const std::lock_guard lock(mutex_);
    const QString server = origin.toString();
    if (key.isEmpty()) keys_.erase(server);
    else keys_[server] = key;
    const std::map<QString, QByteArray> before = saved_;
    if (remember && !key.isEmpty()) saved_[server] = key;
    else saved_.erase(server);
    return saved_ == before ? QString() : write();
}

QString Keys::write() const {
    if (file_.empty()) return QStringLiteral("there is no settings folder");
    std::error_code ec;
    std::filesystem::create_directories(file_.parent_path(), ec);
    QJsonObject all;
    for (const auto& [server, key] : saved_) all[server] = QString::fromUtf8(key);
    QSaveFile out(QString::fromStdU16String(file_.u16string()));
    // For the user alone, before anything is in it.
    if (!out.open(QIODevice::WriteOnly) || !out.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner))
        return out.errorString();
    out.write(QJsonDocument(all).toJson());
    return out.commit() ? QString() : out.errorString();
}

// --- Client -----------------------------------------------------------------------

Client::Client(std::filesystem::path keyFile) : keys_(std::move(keyFile)) {}
Client::~Client() { stop(); }

void Client::stop() {
    QThread* thread = nullptr;
    {
        const std::lock_guard lock(mutex_);
        stopped_ = true;
        thread = std::exchange(thread_, nullptr);
        if (!thread) return;
        // Its access manager goes with it, and that one's replies: a request
        // left without an answer breaks its promise.
        worker_->deleteLater();
        worker_ = nullptr;
    }
    thread->quit();
    thread->wait();
    delete thread;
}

std::future<QByteArray> Client::fetch(const QUrl& url, const QByteArray& accept, const QByteArray& key) {
    auto promise = std::make_shared<std::promise<QByteArray>>();
    std::future<QByteArray> future = promise->get_future();
    const std::lock_guard lock(mutex_);
    if (stopped_) throw Failure("FVoyager is closing");
    if (!thread_) {
        thread_ = new QThread;
        thread_->setObjectName(QStringLiteral("tiled"));
        worker_ = new QObject;
        worker_->moveToThread(thread_);
        thread_->start();
    }
    QObject* worker = worker_;
    QMetaObject::invokeMethod(worker, [this, worker, promise, url, accept, key] {
        auto* network = worker->findChild<QNetworkAccessManager*>();
        if (!network) {
            network = new QNetworkAccessManager(worker);
            network->setTransferTimeout(kTimeoutMs);
        }
        QNetworkRequest request(url);
        // A key must not follow a redirection to another server.
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::SameOriginRedirectPolicy);
        request.setRawHeader("Accept", accept);
        // Blank images compress by more than Qt takes for an attack; what
        // arrives is checked against the size asked for.
        request.setDecompressedSafetyCheckThreshold(-1);
        if (thisComputer(url.host())) request.setRawHeader("Accept-Encoding", "identity");   // nothing gained by packing it
        if (!key.isEmpty()) request.setRawHeader("Authorization", "Apikey " + key);
        QNetworkReply* reply = network->get(request);
        QObject::connect(reply, &QNetworkReply::finished, reply, [this, reply, promise, url, sentKey = !key.isEmpty()] {
            reply->deleteLater();
            const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            const QUrl origin = url.adjusted(QUrl::RemovePath | QUrl::RemoveQuery);
            const std::string host = hostText(origin).toStdString();
            const bool refused = status == 401 || (status == 403 && !sentKey);
            {
                const std::lock_guard guard(mutex_);
                if (refused) wantKeys_.insert(origin.toString());
                else if (sentKey) wantKeys_.erase(origin.toString());
            }
            std::exception_ptr error;
            if (refused)
                error = std::make_exception_ptr(KeyNeeded(
                    "the Tiled server " + host + (sentKey ? " does not accept the API key it was given" : " needs an API key")));
            else if (status == 0)
                error = std::make_exception_ptr(Unreachable("the Tiled server " + host + ": " + problemOf(*reply, status)));
            else if (reply->error() != QNetworkReply::NoError || status != 200)
                error = std::make_exception_ptr(Failure("the Tiled server " + host + ": " + problemOf(*reply, status)));
            if (error) promise->set_exception(error);
            else promise->set_value(reply->readAll());
        });
    });
    return future;
}

bool Client::wantsKey(const QUrl& origin) const {
    const std::lock_guard lock(mutex_);
    return wantKeys_.contains(origin.toString());
}

/// One that never comes means the client was stopped.
QByteArray wait(std::future<QByteArray> reply) {
    try {
        return reply.get();
    } catch (const std::future_error&) {
        throw Failure("FVoyager is closing");
    }
}

namespace {
QUrl apiUrl(const QUrl& origin, const QStringList& steps, const QByteArray& query) {
    QByteArray text = origin.toEncoded();
    for (const QString& step : steps) text += '/' + QUrl::toPercentEncoding(step);
    if (!query.isEmpty()) text += '?' + query;
    return QUrl::fromEncoded(text, QUrl::StrictMode);
}
} // namespace

qsizetype Client::prefixOf(const Address& address) {
    const QString origin = address.origin.toString();
    const auto id = [&](qsizetype n) { return origin + QLatin1Char('/') + address.path.first(n).join(QLatin1Char('/')); };
    const qsizetype most = std::min(address.path.size(), kDeepestPrefix);
    {
        const std::lock_guard lock(mutex_);
        for (qsizetype n = 0; n <= most; ++n)
            if (prefixes_.contains(id(n))) return n;
    }
    for (qsizetype n = 0; n <= most; ++n) {
        QStringList steps = address.path.first(n);
        steps << QStringLiteral("api") << QStringLiteral("v1") << QString();
        try {
            // Without the key: it goes to no server not known to be Tiled.
            const Json about = Json::parse(wait(fetch(apiUrl(address.origin, steps, {}), "application/json", {})));
            if (!about["library_version"].string().empty() && about["queries"].isArray()) {
                const std::lock_guard lock(mutex_);
                prefixes_[id(n)] = n;
                return n;
            }
        } catch (const Unreachable& e) {   // no use in trying further
            const bool hint = address.origin.scheme() == QLatin1String("https");
            throw Failure(std::string(e.what()) + (hint ? " (for a server without HTTPS, write tiled+http://)" : ""));
        } catch (const Failure&) {   // something else answers there
        }
    }
    throw Failure("no Tiled server answers at " + hostText(address.origin).toStdString());
}

std::future<QByteArray> Client::get(const Address& server, qsizetype prefix, const Request& request) {
    QStringList steps = server.path.first(prefix);
    steps << QStringLiteral("api") << QStringLiteral("v1");
    steps << request.route.split(QLatin1Char('/'));
    if (request.path.isEmpty()) steps << QString();   // the server's root: "search/"
    steps << request.path;
    return fetch(apiUrl(server.origin, steps, request.query), request.accept, keys_.of(server.origin));
}

} // namespace fv::app::tiled
