#pragma once
// SAMP, the Virtual Observatory's messaging between desktop programs
// (docs/DESIGN.md §12, "SAMP"; the standard: IVOA SAMP 1.3, its Standard
// Profile). Programs find a hub on this computer through a file
// (~/.samp) and call it, and are called back, with XML-RPC over HTTP.
// This is a client; it never starts a hub.

#include <QByteArray>
#include <QHash>
#include <QMap>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QUrl>
#include <QVariant>

#include <functional>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

class QNetworkAccessManager;
class QTcpServer;
class QTcpSocket;

namespace fv::app {

/// XML-RPC as SAMP uses it: values are strings (QString), lists
/// (QVariantList) and maps with string keys (QVariantMap), nothing else.
namespace xmlrpc {

struct Call {
    QString method;
    QVariantList arguments;
};
struct Response {
    QVariant value;
    QString fault;   ///< not empty: the call failed, and why
};

QByteArray writeCall(const QString& method, const QVariantList& arguments);
QByteArray writeResponse(const QVariant& value);
QByteArray writeFault(const QString& message);
/// nullopt if `xml` is not one.
std::optional<Call> parseCall(const QByteArray& xml);
/// Numbers and other scalars come as their text. A document that is no
/// response comes as a fault.
Response parseResponse(const QByteArray& xml);

} // namespace xmlrpc

/// The local file a file: URL names, with "localhost" or this computer's
/// name as its host too; empty for any other URL.
QString localFileOf(const QString& url);
QString fileUrlOf(const QString& path);

/// The reply owed to a message. A message that wants none has one all the
/// same. Dropped without an answer, it answers with an error, so that no
/// program is left waiting.
class SampReply {
public:
    using Send = std::function<void(const QString& error)>;
    explicit SampReply(Send send) : send_(std::move(send)) {}
    ~SampReply() { finish(QStringLiteral("not done")); }
    SampReply(const SampReply&) = delete;
    SampReply& operator=(const SampReply&) = delete;

    /// Empty: done. Only the first answer counts.
    void finish(const QString& error) {
        if (const Send send = std::exchange(send_, nullptr)) send(error);
    }

private:
    Send send_;
};

class SampClient : public QObject {
    Q_OBJECT

public:
    struct Peer {
        QString id;
        QString name;   ///< as the program calls itself, else its id
        QStringList subscriptions;

        /// Takes messages of this type (wildcards included).
        bool takes(const QString& mtype) const;
    };
    using Handler =
        std::function<void(const QString& sender, const QVariantMap& parameters, std::shared_ptr<SampReply> reply)>;
    using Done = std::function<void(const QString& error)>;

    explicit SampClient(QObject* parent = nullptr);
    ~SampClient() override;

    /// Called for messages of type `mtype`; `sender` is the program's name.
    /// Set before start().
    void handle(const QString& mtype, Handler handler);

    /// Connects to the hub, now or once there is one, and again after it
    /// went away.
    void start();
    /// Leaves the hub, waiting up to a second for it to hear of it.
    void stop();
    bool running() const { return running_; }
    bool connected() const { return connected_; }
    /// Why there is no connection.
    const QString& problem() const { return problem_; }
    /// The other programs on the hub, by name.
    const std::vector<Peer>& peers() const { return peers_; }

    /// Sends one program a message; `done` runs once it has answered, with
    /// its error if that was one.
    void send(const QString& peer, const QString& mtype, const QVariantMap& parameters, const Done& done);
    /// Sends it to every program that takes it, wanting no answer.
    void sendAll(const QString& mtype, const QVariantMap& parameters, Done done);

    /// How often to look for a hub, and to see whether it is still there.
    void setIntervals(int lookMs, int checkMs);

signals:
    void connectionChanged();
    void peersChanged();

private:
    using Answer = std::function<void(const xmlrpc::Response&)>;

    void look();
    void call(const QString& method, const QVariantList& arguments, Answer answer);
    void hubCall(const QString& method, QVariantList arguments, Answer answer);
    void setUp();
    void lost(const QString& why);
    void setProblem(const QString& why);
    void refreshPeers();
    void readRequest(QTcpSocket* socket);
    QByteArray answerRequest(const QByteArray& body);
    void deliver(const QString& sender, const QString& messageId, const QVariantMap& message);

    QNetworkAccessManager* network_;
    QTcpServer* server_;
    QTimer timer_;
    QTimer refresh_;
    int lookMs_ = 5000;
    int checkMs_ = 30000;
    QHash<QString, Handler> handlers_;
    std::vector<Peer> peers_;
    QHash<QTcpSocket*, QByteArray> requests_;
    QMap<QString, Done> waiting_;   // sent messages, by tag
    quint64 nextTag_ = 0;
    quint64 session_ = 0;           // answers of an earlier connection are dropped
    quint64 refreshSerial_ = 0;
    QUrl hub_;
    QString key_;                   // our private key
    QString hubId_;
    QString selfId_;
    QString problem_;
    bool running_ = false;
    bool looking_ = false;
    bool connected_ = false;
};

} // namespace fv::app
