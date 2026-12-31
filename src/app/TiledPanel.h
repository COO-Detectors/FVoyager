#pragma once
// The Tiled dock: the folders of Tiled servers (Tiled.h), listed as they are
// expanded. Double-click an image to open it.

#include "Tiled.h"

#include <QDialog>
#include <QString>
#include <QThreadPool>
#include <QWidget>

#include <functional>
#include <memory>

class QComboBox;
class QLabel;
class QPoint;
class QPushButton;
class QTreeWidget;
class QTreeWidgetItem;

namespace fv::app {

/// File ▸ Connect to Tiled Server…: a web address, taken to be Tiled's.
class TiledConnectDialog : public QDialog {
    Q_OBJECT

public:
    explicit TiledConnectDialog(QWidget* parent = nullptr);
    QString address() const;

private:
    QComboBox* address_ = nullptr;
    QLabel* problem_ = nullptr;
};

class TiledPanel : public QWidget {
    Q_OBJECT

public:
    explicit TiledPanel(QWidget* parent = nullptr);

    /// Asks for a server's API key if it wants one, and calls `retry` once
    /// there is one. False if it wants none.
    using AskKey = std::function<bool(const QString& address, std::function<void()> retry)>;
    /// Before anything else. The client has to be stopped before the panel goes.
    void setClient(std::shared_ptr<tiled::Client> client, AskKey askKey);

    /// Asks for an address and connects to it.
    void connectToServer();
    /// Lists what is at an address (Address::fromWeb). One image, or a file's,
    /// is opened, and the folder it is in listed.
    void connectTo(const QString& address);

signals:
    /// Something was picked to be shown: its tiled:// address.
    void openRequested(const QString& address, bool newTarget);

private:
    void showFailure(const QString& reason);
    /// Runs `work` on another thread, and what it returns on this one.
    void inBackground(std::function<std::function<void()>()> work);
    /// By its number: it may have been removed meanwhile.
    QTreeWidgetItem* itemOf(int id) const;
    QTreeWidgetItem* addItem(QTreeWidgetItem* parent, const QString& name, const tiled::Address& address);
    void addRoot(const tiled::Address& folder);
    /// Lists a folder's entries, from the start or from `from` on.
    void load(QTreeWidgetItem* item, std::size_t from = 0);
    void fill(QTreeWidgetItem* item, const tiled::Listing& listing);
    void activate(QTreeWidgetItem* item);
    void showMenu(const QPoint& at);
    void refresh();
    void disconnectSelected();

    std::shared_ptr<tiled::Client> client_;
    AskKey askKey_;
    QTreeWidget* tree_ = nullptr;
    QPushButton* refresh_ = nullptr;
    QPushButton* disconnect_ = nullptr;
    int lastId_ = 0;
    QThreadPool pool_;   // last: waits for what it runs before the rest goes
};

} // namespace fv::app
