#include "TiledPanel.h"

#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QSettings>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <QVBoxLayout>

#include <optional>
#include <utility>

namespace fv::app {

namespace {

const QString kServersKey = QStringLiteral("tiled/recentServers");
constexpr int kKindRole = Qt::UserRole;            // Kind
constexpr int kAddressRole = Qt::UserRole + 1;     // tiled:// address
constexpr int kIdRole = Qt::UserRole + 2;          // for itemOf()
constexpr int kLoadedRole = Qt::UserRole + 3;      // folders: listed (or being listed)
constexpr int kNextRole = Qt::UserRole + 4;        // "more" items: where to go on
constexpr int kBusyRole = Qt::UserRole + 5;        // folders: being looked at, to open or expand

enum Kind { Note, Folder, Image, Other, More };

Kind kindOf(const QTreeWidgetItem* item) { return static_cast<Kind>(item->data(0, kKindRole).toInt()); }
tiled::Address addressOf(const QTreeWidgetItem* item) {
    return tiled::Address::parse(item->data(0, kAddressRole).toString());
}

/// A line saying how a listing went, not an entry: it cannot be clicked.
void addNote(QTreeWidgetItem* parent, const QString& text) {
    auto* note = new QTreeWidgetItem(parent, {text});
    note->setDisabled(true);
    note->setToolTip(0, text);
}

/// Takes away the lines that are no entries.
void clearNotes(QTreeWidgetItem* parent) {
    for (int i = parent->childCount(); i-- > 0;)
        if (const Kind k = kindOf(parent->child(i)); k == Note || k == More) delete parent->child(i);
}

/// A name as listed: long checksums, which some servers end names with, cut
/// short. The tooltip has it whole.
QString shortName(QString name) {
    static const QRegularExpression digits(QStringLiteral("(?<![0-9A-Za-z])([0-9a-f]{8})[0-9a-f]{24,}(?![0-9A-Za-z])"));
    return name.replace(digits, QStringLiteral("\\1…"));
}

void remember(const QString& server) {
    QStringList servers = QSettings().value(kServersKey).toStringList();
    servers.removeAll(server);
    servers.prepend(server);
    while (servers.size() > 10) servers.removeLast();
    QSettings().setValue(kServersKey, servers);
}

} // namespace

// --- TiledConnectDialog -----------------------------------------------------------

TiledConnectDialog::TiledConnectDialog(QWidget* parent) : QDialog(parent) {
    setWindowTitle(tr("Connect to Tiled Server"));
    address_ = new QComboBox(this);
    address_->setEditable(true);
    address_->setInsertPolicy(QComboBox::NoInsert);
    address_->addItems(QSettings().value(kServersKey).toStringList());
    address_->setCurrentIndex(address_->count() > 0 ? 0 : -1);
    address_->lineEdit()->setPlaceholderText(QStringLiteral("https://tiled.example.org"));
    address_->lineEdit()->selectAll();
    address_->setMinimumContentsLength(45);
    auto* label = new QLabel(tr("&Address:"), this);
    label->setBuddy(address_);
    auto* hint = new QLabel(tr("The server's web address, or one copied from its web page to go straight to that folder or image."), this);
    hint->setWordWrap(true);
    problem_ = new QLabel(this);
    problem_->setTextFormat(Qt::PlainText);
    problem_->setWordWrap(true);
    problem_->hide();
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    QPushButton* ok = buttons->button(QDialogButtonBox::Ok);
    ok->setText(tr("&Connect"));
    const auto check = [this, ok] {
        problem_->hide();
        ok->setEnabled(!address().isEmpty());
    };
    check();

    auto* form = new QFormLayout;
    form->addRow(label, address_);
    auto* layout = new QVBoxLayout(this);
    layout->addLayout(form);
    layout->addWidget(hint);
    layout->addWidget(problem_);
    layout->addWidget(buttons);
    connect(address_, &QComboBox::currentTextChanged, this, check);
    connect(buttons, &QDialogButtonBox::accepted, this, [this] {
        try {
            tiled::Address::fromWeb(address());
            accept();
        } catch (const InvalidInput& e) {
            problem_->setText(QString::fromStdString(e.what()));
            problem_->show();
        }
    });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
}

QString TiledConnectDialog::address() const { return address_->currentText().trimmed(); }

// --- TiledPanel -------------------------------------------------------------------

TiledPanel::TiledPanel(QWidget* parent) : QWidget(parent) {
    pool_.setMaxThreadCount(4);
    tree_ = new QTreeWidget(this);
    tree_->setObjectName(QStringLiteral("tiledTree"));
    tree_->setHeaderLabels({tr("Name"), tr("Contents")});
    tree_->headerItem()->setToolTip(1, tr("An array's size and type, or how many entries a folder has"));
    // Names tell files apart by their middles: never elided, scrolled to instead.
    tree_->header()->setSectionResizeMode(QHeaderView::ResizeToContents);
    tree_->setIndentation(12);
    tree_->setExpandsOnDoubleClick(false);   // activate() decides
    tree_->setContextMenuPolicy(Qt::CustomContextMenu);
    tree_->setToolTip(tr("Double-click an image to open it, or a folder that is a FITS file; other folders are listed"));
    auto* connectButton = new QPushButton(tr("Connect…"), this);
    refresh_ = new QPushButton(tr("Refresh"), this);
    disconnect_ = new QPushButton(tr("Disconnect"), this);
    refresh_->setEnabled(false);
    disconnect_->setEnabled(false);

    auto* buttons = new QHBoxLayout;
    buttons->addWidget(connectButton);
    buttons->addWidget(refresh_);
    buttons->addWidget(disconnect_);
    buttons->addStretch(1);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(2, 2, 2, 2);
    layout->addLayout(buttons);
    layout->addWidget(tree_, 1);

    connect(connectButton, &QPushButton::clicked, this, &TiledPanel::connectToServer);
    connect(refresh_, &QPushButton::clicked, this, &TiledPanel::refresh);
    connect(disconnect_, &QPushButton::clicked, this, &TiledPanel::disconnectSelected);
    connect(tree_, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* item) {
        refresh_->setEnabled(item != nullptr);
        disconnect_->setEnabled(item != nullptr);
    });
    connect(tree_, &QTreeWidget::itemDoubleClicked, this, &TiledPanel::activate);
    connect(tree_, &QTreeWidget::itemExpanded, this, [this](QTreeWidgetItem* item) {
        if (!item->data(0, kLoadedRole).toBool()) load(item);
    });
    connect(tree_, &QWidget::customContextMenuRequested, this, &TiledPanel::showMenu);
}

void TiledPanel::setClient(std::shared_ptr<tiled::Client> client, AskKey askKey) {
    client_ = std::move(client);
    askKey_ = std::move(askKey);
}

void TiledPanel::inBackground(std::function<std::function<void()>()> work) {
    pool_.start([self = QPointer<TiledPanel>(this), work = std::move(work)] {
        QMetaObject::invokeMethod(qApp, [self, apply = work()] {
            if (self) apply();
        });
    });
}

QTreeWidgetItem* TiledPanel::itemOf(int id) const {
    for (QTreeWidgetItemIterator it(tree_); *it; ++it)
        if ((*it)->data(0, kIdRole).toInt() == id) return *it;
    return nullptr;
}

void TiledPanel::connectToServer() {
    TiledConnectDialog dialog(this);
    if (dialog.exec() == QDialog::Accepted) connectTo(dialog.address());
}

void TiledPanel::showFailure(const QString& reason) {
    auto* box = new QMessageBox(QMessageBox::Warning, tr("Connect to Tiled Server"), reason, QMessageBox::Ok, this);
    box->setTextFormat(Qt::PlainText);   // partly the server's words
    box->setAttribute(Qt::WA_DeleteOnClose);
    box->open();
}

void TiledPanel::connectTo(const QString& text) {
    QByteArray key;
    tiled::Address address;
    try {
        address = tiled::Address::fromWeb(text, &key);
    } catch (const InvalidInput& e) {
        return showFailure(QString::fromStdString(e.what()));
    }
    if (!key.isEmpty()) client_->keys().set(address.origin, key, /*remember=*/false);
    auto* pending = new QTreeWidgetItem(tree_, {tr("%1 (connecting…)").arg(address.web())});
    pending->setData(0, kIdRole, ++lastId_);
    pending->setDisabled(true);
    inBackground([this, client = client_, address, id = lastId_]() -> std::function<void()> {
        QString error;
        bool wantsKey = false, opens = false;
        qsizetype prefix = 0;
        try {
            const tiled::Entry entry = entryAt(*client, address);
            prefix = client->prefixOf(address);
            opens = entry.image || (entry.folder && address.path.size() > prefix && holdsOneFile(*client, address));
            if (!entry.image && !entry.folder) error = tr("%1 is no image or folder, but: %2").arg(address.web(), entry.kind);
        } catch (const tiled::KeyNeeded& e) {
            wantsKey = true;
            error = QString::fromStdString(e.what());
        } catch (const std::exception& e) {
            error = QString::fromStdString(e.what());
        }
        return [this, address, id, error, wantsKey, opens, prefix] {
            QTreeWidgetItem* item = itemOf(id);
            if (!item) return;   // disconnected meanwhile
            delete item;
            if (wantsKey && askKey_(address.text(), [this, address] { connectTo(address.text()); })) return;
            if (!error.isEmpty()) return showFailure(error);
            tiled::Address folder = address;
            if (opens && folder.path.size() > prefix) folder.path.removeLast();
            remember(folder.web());
            addRoot(folder);
            if (opens) emit openRequested(address.text(), false);
        };
    });
}

QTreeWidgetItem* TiledPanel::addItem(QTreeWidgetItem* parent, const QString& name, const tiled::Address& address) {
    auto* item = new QTreeWidgetItem(QStringList{shortName(name)});
    item->setData(0, kIdRole, ++lastId_);
    item->setData(0, kAddressRole, address.text());
    item->setToolTip(0, name);
    if (parent) parent->addChild(item);
    else tree_->addTopLevelItem(item);
    return item;
}

void TiledPanel::addRoot(const tiled::Address& folder) {
    QTreeWidgetItem* root = nullptr;
    for (int i = 0; i < tree_->topLevelItemCount(); ++i)
        if (tree_->topLevelItem(i)->data(0, kAddressRole).toString() == folder.text()) root = tree_->topLevelItem(i);
    if (root) {   // connected already
        tree_->setCurrentItem(root);
        load(root);
        return;
    }
    QString name = folder.origin.host();
    if (folder.origin.port() > 0) name += QLatin1Char(':') + QString::number(folder.origin.port());
    for (const QString& step : folder.path) name += QLatin1Char('/') + step;
    root = addItem(nullptr, name, folder);
    root->setData(0, kKindRole, Folder);
    root->setChildIndicatorPolicy(QTreeWidgetItem::ShowIndicator);
    root->setToolTip(0, folder.web());
    tree_->setCurrentItem(root);
    root->setExpanded(true);   // which lists it
}

void TiledPanel::load(QTreeWidgetItem* item, std::size_t from) {
    if (from == 0) qDeleteAll(item->takeChildren());
    else clearNotes(item);
    item->setData(0, kLoadedRole, true);
    addNote(item, tr("Listing…"));
    // One asked for again meanwhile: only the latest answer counts.
    const int id = ++lastId_;
    item->setData(0, kIdRole, id);
    const tiled::Address folder = addressOf(item);
    inBackground([this, client = client_, folder, from, id]() -> std::function<void()> {
        std::optional<tiled::Listing> listing;
        QString error;
        try {
            listing = listFolder(*client, folder, from);
        } catch (const std::exception& e) {
            error = QString::fromStdString(e.what());
        }
        return [this, folder, from, id, listing = std::move(listing), error] {
            QTreeWidgetItem* it = itemOf(id);
            if (!it) return;
            clearNotes(it);
            if (listing) return fill(it, *listing);
            it->setData(0, kLoadedRole, false);   // expanding it again tries again
            addNote(it, error);
            askKey_(folder.text(), [this, from, id] {
                if (QTreeWidgetItem* again = itemOf(id)) load(again, from);
            });
        };
    });
}

void TiledPanel::fill(QTreeWidgetItem* item, const tiled::Listing& listing) {
    const tiled::Address folder = addressOf(item);
    for (const tiled::Entry& e : listing.entries) {
        tiled::Address address = folder;
        address.path << e.id;
        QTreeWidgetItem* child = nullptr;
        if (e.id == QLatin1String(".") || e.id == QLatin1String("..")) continue;   // not to be written in an address
        child = addItem(item, e.id, address);
        child->setText(1, e.folder ? e.size : (e.size + QLatin1Char(' ') + e.kind).trimmed());
        if (!child->text(1).isEmpty()) child->setToolTip(0, e.id + QLatin1Char('\n') + (e.folder ? tr("%1 entries").arg(e.size) : child->text(1)));
        child->setData(0, kKindRole, e.folder ? Folder : e.image ? Image : Other);
        if (e.folder && !e.empty) child->setChildIndicatorPolicy(QTreeWidgetItem::ShowIndicator);
        if (!e.folder && !e.image) {
            for (int column = 0; column < 2; ++column)
                child->setForeground(column, palette().brush(QPalette::Disabled, QPalette::Text));
            child->setToolTip(0, tr("%1\nNot an image: FVoyager cannot show it").arg(e.id));
        }
    }
    if (listing.more) {
        auto* more = new QTreeWidgetItem(
            item, {listing.total >= 0 ? tr("More… (%1 of %2 listed)").arg(listing.next).arg(listing.total) : tr("More…")});
        more->setData(0, kKindRole, More);
        more->setData(0, kNextRole, static_cast<qulonglong>(listing.next));
        more->setToolTip(0, tr("Double-click to list more"));
    } else if (item->childCount() == 0) {
        addNote(item, tr("Empty"));
    }
}

void TiledPanel::activate(QTreeWidgetItem* item) {
    switch (kindOf(item)) {
    case Image: emit openRequested(item->data(0, kAddressRole).toString(), false); return;
    case More: load(item->parent(), static_cast<std::size_t>(item->data(0, kNextRole).toULongLong())); return;
    case Folder: break;
    default: return;
    }
    if (item->isExpanded()) {
        item->setExpanded(false);
        return;
    }
    if (item->data(0, kBusyRole).toBool()) return;
    item->setData(0, kBusyRole, true);
    inBackground([this, client = client_, folder = addressOf(item), id = item->data(0, kIdRole).toInt()]() -> std::function<void()> {
        bool file = false;
        try {
            file = holdsOneFile(*client, folder);
        } catch (const std::exception&) {   // listing it says what is wrong
        }
        return [this, folder, id, file] {
            QTreeWidgetItem* it = itemOf(id);
            if (!it) return;
            it->setData(0, kBusyRole, false);
            if (file) emit openRequested(folder.text(), false);
            else it->setExpanded(true);
        };
    });
}

void TiledPanel::showMenu(const QPoint& at) {
    QTreeWidgetItem* item = tree_->itemAt(at);
    if (!item || item->data(0, kAddressRole).toString().isEmpty()) return;
    const QString address = item->data(0, kAddressRole).toString();
    QMenu menu(this);
    if (kindOf(item) == Image || (kindOf(item) == Folder && item->parent())) {
        menu.addAction(tr("&Open"), this, [this, address] { emit openRequested(address, false); });
        menu.addAction(tr("Open as New &Target"), this, [this, address] { emit openRequested(address, true); });
    }
    menu.addAction(tr("&Copy Address"), this, [address] { QApplication::clipboard()->setText(address); });
    menu.exec(tree_->viewport()->mapToGlobal(at));
}

void TiledPanel::refresh() {
    QTreeWidgetItem* item = tree_->currentItem();
    while (item && kindOf(item) != Folder) item = item->parent();
    if (!item) return;
    load(item);
    item->setExpanded(true);
}

void TiledPanel::disconnectSelected() {
    QTreeWidgetItem* item = tree_->currentItem();
    while (item && item->parent()) item = item->parent();
    delete item;
}

} // namespace fv::app
