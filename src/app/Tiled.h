#pragma once
// Arrays from a Tiled server (https://blueskyproject.io/tiled), opened like
// files by their address: tiled://host/path/to/array. Only the viewer opens
// them; fvoyager-server serves files of its own folders alone.

#include "fv/core/Error.h"
#include "fv/core/io/DataFormat.h"

#include <QByteArray>
#include <QString>
#include <QStringList>
#include <QUrl>

#include <filesystem>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <vector>

class QThread;

namespace fv::app::tiled {

/// Where something is on a Tiled server.
struct Address {
    QUrl origin;        ///< http(s)://host[:port], nothing more
    QStringList path;   ///< decoded; starts with the server's own prefix, if it has one

    /// From "tiled://host/a/b": over HTTPS, or HTTP for this computer.
    /// "tiled+http://" and "tiled+https://" say which. An address copied from
    /// Tiled's web page ("…/ui/browse/a/b") with its scheme changed works
    /// too. Throws InvalidInput saying what is wrong with it.
    static Address parse(const QString& text);
    /// Whether `text` starts like one of these.
    static bool is(const QString& text);
    /// The one way of writing it, whichever way it was given.
    QString text() const;
};

/// The server wants an API key, or does not take the one it was sent.
class KeyNeeded : public Failure {
public:
    using Failure::Failure;
};

/// API keys by server, in a file only the user can read. Used from several threads.
class Keys {
public:
    /// An empty path: kept for this run only.
    explicit Keys(std::filesystem::path file = {});
    QByteArray of(const QUrl& origin) const;
    /// Keeps `key` (empty: forgets it), in the file too with `remember`.
    /// Returns why it could not be written, or nothing.
    QString set(const QUrl& origin, const QByteArray& key, bool remember);

private:
    QString write() const;   // with mutex_ held

    mutable std::mutex mutex_;
    std::filesystem::path file_;
    std::map<QString, QByteArray> keys_;    // this run's
    std::map<QString, QByteArray> saved_;   // the file's
};

/// Asks Tiled servers. The requests run on a thread of its own, so any
/// thread may call it and wait, the window's included.
class Client {
public:
    explicit Client(std::filesystem::path keyFile = {});
    ~Client();
    Client(const Client&) = delete;
    Client& operator=(const Client&) = delete;

    /// Ends the thread; requests running or made later fail.
    void stop();

    Keys& keys() { return keys_; }
    /// Whether that server refused the last request for want of a (right) key.
    bool wantsKey(const QUrl& origin) const;

    /// How many steps of address.path are the server's own prefix, as for
    /// https://lab.example/tiled/. Throws Failure if no Tiled answers there.
    qsizetype prefixOf(const Address& address);

    /// GET <server>/api/v1/<route>/<path>?<query>; `path` without the prefix,
    /// `query` encoded. The future gives the reply's body or throws Failure
    /// (KeyNeeded).
    struct Request {
        QString route;
        QStringList path;
        QByteArray query;
        QByteArray accept = "application/json";
    };
    std::future<QByteArray> get(const Address& server, qsizetype prefix, const Request& request);

private:
    std::future<QByteArray> fetch(const QUrl& url, const QByteArray& accept, const QByteArray& key);

    Keys keys_;
    mutable std::mutex mutex_;
    std::set<QString> wantKeys_;
    std::map<QString, qsizetype> prefixes_;   // by origin and the steps tried
    QThread* thread_ = nullptr;
    QObject* worker_ = nullptr;   // lives in thread_
    bool stopped_ = false;
};

/// Waits for what Client::get() asked for. Throws what the future does.
QByteArray wait(std::future<QByteArray> reply);

/// Opens tiled:// addresses, for the FormatRegistry.
std::shared_ptr<const io::DataFormat> format(std::shared_ptr<Client> client);

} // namespace fv::app::tiled
