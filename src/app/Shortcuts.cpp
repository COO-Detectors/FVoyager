#include "Shortcuts.h"

#include <QAction>
#include <QCoreApplication>
#include <QDialogButtonBox>
#include <QFont>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QKeySequenceEdit>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QVBoxLayout>

#include <algorithm>
#include <functional>
#include <iterator>
#include <set>

namespace fv::app {

namespace {

constexpr int kNameRole = Qt::UserRole;

/// Menu text as read: without the mnemonics' & and the "..." of a dialog.
QString plain(QString text) {
    text.replace(QLatin1String("&&"), QString(QChar(1)));
    text.remove(QLatin1Char('&'));
    text.replace(QChar(1), QLatin1Char('&'));
    if (text.endsWith(QChar(0x2026))) text.chop(1);
    return text;
}

QString shown(const QList<QKeySequence>& keys) {
    return keys.isEmpty() ? QString() : keys.front().toString(QKeySequence::NativeText);
}

/// A tooltip that names the default shortcut, "(Ctrl+K)" or "(R; or ...)", with the current one.
QString toolTipWith(QString tip, const QList<QKeySequence>& defaults, const QList<QKeySequence>& now) {
    if (defaults.isEmpty() || defaults == now) return tip;
    const QString was = defaults.front().toString(QKeySequence::PortableText), is = shown(now);
    if (is.isEmpty()) return tip.remove(QStringLiteral(" (%1)").arg(was)).replace(QStringLiteral("(%1; or ").arg(was), QStringLiteral("("));
    for (const QChar end : {QLatin1Char(')'), QLatin1Char(';')})
        tip.replace(QLatin1Char('(') + was + end, QLatin1Char('(') + is + end);
    return tip;
}

} // namespace

bool Shortcuts::clash(const QKeySequence& a, const QKeySequence& b) {
    if (a.isEmpty() || b.isEmpty()) return false;
    return a.matches(b) != QKeySequence::NoMatch || b.matches(a) != QKeySequence::NoMatch;
}

bool Shortcuts::reserved(const QKeySequence& keys) {
    if (keys.isEmpty()) return false;
    const QKeyCombination first = keys[0];
    if (first.keyboardModifiers() & ~(Qt::ShiftModifier | Qt::KeypadModifier)) return false;
    switch (first.key()) {
    case Qt::Key_Delete:
    case Qt::Key_Backspace:
    case Qt::Key_Escape:
    case Qt::Key_Return:
    case Qt::Key_Enter:
    case Qt::Key_Tab:
    case Qt::Key_Backtab:
    case Qt::Key_Space:
    case Qt::Key_Left:
    case Qt::Key_Right:
    case Qt::Key_Up:
    case Qt::Key_Down: return true;
    default: return false;
    }
}

QString Shortcuts::nameFromText(const QString& text) {
    QString out;
    bool start = false;
    for (const QChar c : plain(text)) {
        if (!c.isLetterOrNumber()) {
            start = !out.isEmpty();
            continue;
        }
        out += start ? c.toUpper() : out.isEmpty() ? c.toLower() : c;
        start = false;
    }
    return out;
}

void Shortcuts::collect(const QMenuBar& bar) {
    std::set<const QAction*> seen;
    std::set<QString> names;
    const std::function<void(const QMenu&, const QString&)> visit = [&](const QMenu& menu, const QString& path) {
        for (QAction* a : menu.actions()) {
            if (a->menu()) {
                visit(*a->menu(), path + QStringLiteral(" ▸ ") + plain(a->text()));
                continue;
            }
            // An action in two menus (a panel under Tools too) is listed once.
            if (a->isSeparator() || a->objectName().isEmpty() || !seen.insert(a).second) continue;
            if (!names.insert(a->objectName()).second) {
                qWarning("FVoyager: two actions are named %s", qUtf8Printable(a->objectName()));
                continue;
            }
            entries_.push_back({a->objectName(), a, path, plain(a->text()), a->shortcuts(), a->toolTip()});
        }
    };
    for (const QAction* a : bar.actions())
        if (a->menu()) visit(*a->menu(), plain(a->text()));
}

std::vector<QList<QKeySequence>> Shortcuts::resolve(const Changes& changes, QStringList* problems) const {
    std::vector<QList<QKeySequence>> out(entries_.size());
    std::vector<std::pair<QKeySequence, const Entry*>> taken;
    const auto holder = [&](const QKeySequence& keys) -> const Entry* {
        const auto it = std::find_if(taken.begin(), taken.end(), [&](const auto& t) { return clash(t.first, keys); });
        return it != taken.end() ? it->second : nullptr;
    };
    for (std::size_t i = 0; i < entries_.size(); ++i) {   // the changed ones first
        const auto it = changes.find(entries_[i].name);
        if (it == changes.end() || it->second.isEmpty()) continue;
        if (const Entry* other = holder(it->second)) {
            if (problems)
                *problems << QCoreApplication::translate("Shortcuts", "%1 is set for both %2 and %3")
                                 .arg(it->second.toString(QKeySequence::NativeText), other->text, entries_[i].text);
            continue;
        }
        out[i] = {it->second};
        taken.emplace_back(it->second, &entries_[i]);
    }
    for (std::size_t i = 0; i < entries_.size(); ++i) {
        if (changes.count(entries_[i].name)) continue;
        for (const QKeySequence& keys : entries_[i].defaults) {
            if (holder(keys)) continue;
            out[i] << keys;
        }
        for (const QKeySequence& keys : out[i]) taken.emplace_back(keys, &entries_[i]);
    }
    return out;
}

QStringList Shortcuts::apply(const Changes& changes) {
    changes_ = changes;
    QStringList problems;
    const auto keys = resolve(changes, &problems);
    // All off first: two at once with the same keys would be ambiguous.
    for (const Entry& e : entries_)
        if (e.action) e.action->setShortcuts(QList<QKeySequence>{});
    for (std::size_t i = 0; i < entries_.size(); ++i) {
        const Entry& e = entries_[i];
        if (!e.action) continue;
        e.action->setShortcuts(keys[i]);
        e.action->setToolTip(toolTipWith(e.toolTip, e.defaults, keys[i]));
    }
    return problems;
}

Shortcuts::Changes Shortcuts::parse(const std::vector<std::string>& texts, QStringList* problems) {
    Changes out;
    for (const std::string& t : texts) {
        const QString text = QString::fromStdString(t);
        const qsizetype at = text.indexOf(QLatin1Char('='));   // names have none; the keys may ("Ctrl+=")
        const QString name = text.left(at).trimmed(), keys = text.mid(at + 1).trimmed();
        const QKeySequence sequence = QKeySequence::fromString(keys, QKeySequence::PortableText);
        const bool understood = keys.isEmpty() || (!sequence.isEmpty() && sequence[0].key() != Qt::Key_unknown);
        if (at > 0 && reserved(sequence)) {
            if (problems)
                *problems << QCoreApplication::translate("Shortcuts", "%1 is used by the image and the panels themselves").arg(keys);
            continue;
        }
        if (at <= 0 || name.isEmpty() || !understood) {
            if (problems) *problems << QCoreApplication::translate("Shortcuts", "\"%1\" is not NAME=KEYS, e.g. view.fit=Ctrl+F").arg(text);
            continue;
        }
        out[name] = sequence;
    }
    return out;
}

std::vector<std::string> Shortcuts::format(const Changes& changes) {
    std::vector<std::string> out;
    for (const auto& [name, keys] : changes)
        out.push_back((name + QLatin1Char('=') + keys.toString(QKeySequence::PortableText)).toStdString());
    return out;
}

// --- the dialog ----------------------------------------------------------------

ShortcutsDialog::ShortcutsDialog(const Shortcuts& shortcuts, QWidget* parent)
    : QDialog(parent), shortcuts_(shortcuts), changes_(shortcuts.changes()) {
    setWindowTitle(tr("Keyboard Shortcuts"));
    resize(560, 620);
    search_ = new QLineEdit(this);
    search_->setPlaceholderText(tr("Search by name or keys"));
    search_->setClearButtonEnabled(true);
    connect(search_, &QLineEdit::textChanged, this, &ShortcutsDialog::filter);

    tree_ = new QTreeWidget(this);
    tree_->setHeaderLabels({tr("Action"), tr("Shortcut")});
    tree_->setUniformRowHeights(true);
    std::map<QString, QTreeWidgetItem*> menus;
    for (const Shortcuts::Entry& e : shortcuts_.entries()) {
        QTreeWidgetItem*& menu = menus[e.menu];
        if (!menu) {
            menu = new QTreeWidgetItem(tree_, {e.menu});
            menu->setFlags(Qt::ItemIsEnabled);
            menu->setExpanded(true);
        }
        auto* item = new QTreeWidgetItem(menu, {e.text});
        item->setData(0, kNameRole, e.name);
        item->setToolTip(0, e.name);   // as in the configuration file
        items_[e.name] = item;
    }
    tree_->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    tree_->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    tree_->header()->setStretchLastSection(false);

    keys_ = new QKeySequenceEdit(this);
    clear_ = new QPushButton(tr("&No Shortcut"), this);
    reset_ = new QPushButton(tr("&Default"), this);
    note_ = new QLabel(this);
    note_->setWordWrap(true);
    note_->setTextFormat(Qt::PlainText);
    auto* row = new QHBoxLayout;
    auto* label = new QLabel(tr("New &keys:"), this);
    label->setBuddy(keys_);
    row->addWidget(label);
    row->addWidget(keys_, 1);
    row->addWidget(clear_);
    row->addWidget(reset_);

    connect(tree_, &QTreeWidget::currentItemChanged, this, [this] {
        note_->clear();
        refresh();
    });
    connect(keys_, &QKeySequenceEdit::editingFinished, this, [this] {
        const QKeySequence typed = keys_->keySequence();
        if (typed.isEmpty() || selectedName().isEmpty()) return;
        assign(selectedName(), QKeySequence(typed[0]));   // one key with its modifiers
    });
    connect(clear_, &QPushButton::clicked, this, [this] { assign(selectedName(), {}); });
    connect(reset_, &QPushButton::clicked, this, [this] { reset(selectedName()); });

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    buttons->button(QDialogButtonBox::Ok)->setAutoDefault(false);
    auto* all = buttons->addButton(tr("&All to Default"), QDialogButtonBox::ResetRole);
    for (QPushButton* b : {clear_, reset_, all}) b->setAutoDefault(false);   // Enter is for the search and keys
    connect(all, &QPushButton::clicked, this, &ShortcutsDialog::resetAll);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    auto* layout = new QVBoxLayout(this);
    layout->addWidget(search_);
    layout->addWidget(tree_, 1);
    layout->addLayout(row);
    layout->addWidget(note_);
    layout->addWidget(buttons);
    refresh();
}

void ShortcutsDialog::setNote(const QString& note) {
    note_->setText(note);
}

QString ShortcutsDialog::selectedName() const {
    const QTreeWidgetItem* item = tree_->currentItem();
    return item ? item->data(0, kNameRole).toString() : QString();
}

void ShortcutsDialog::refresh() {
    const auto keys = shortcuts_.resolve(changes_);
    const auto& entries = shortcuts_.entries();
    QString current;
    for (std::size_t i = 0; i < entries.size(); ++i) {
        QTreeWidgetItem* item = items_[entries[i].name];
        item->setText(1, shown(keys[i]));
        QFont font = tree_->font();
        font.setBold(changes_.count(entries[i].name) > 0);
        for (const int column : {0, 1}) item->setFont(column, font);
        if (entries[i].name == selectedName()) current = shown(keys[i]);
    }
    const bool any = !selectedName().isEmpty();
    const QSignalBlocker blocker(keys_);
    keys_->setKeySequence(QKeySequence::fromString(current, QKeySequence::NativeText));
    keys_->setEnabled(any);
    clear_->setEnabled(any && !current.isEmpty());
    reset_->setEnabled(any && changes_.count(selectedName()) > 0);
}

bool ShortcutsDialog::assign(const QString& name, const QKeySequence& keys) {
    const auto& entries = shortcuts_.entries();
    const auto entry = std::find_if(entries.begin(), entries.end(), [&](const auto& e) { return e.name == name; });
    if (entry == entries.end()) return false;
    note_->clear();
    if (Shortcuts::reserved(keys)) {
        note_->setText(tr("%1 is used by the image and the panels themselves.").arg(keys.toString(QKeySequence::NativeText)));
        refresh();
        return false;
    }
    const auto now = shortcuts_.resolve(changes_);
    for (std::size_t i = 0; i < entries.size(); ++i) {
        if (entries[i].name == name) continue;
        if (std::none_of(now[i].begin(), now[i].end(), [&](const auto& k) { return Shortcuts::clash(k, keys); })) continue;
        changes_[entries[i].name] = QKeySequence();
        note_->setText(tr("%1 was the shortcut of %2, which has none now.")
                           .arg(keys.toString(QKeySequence::NativeText), entries[i].text));
    }
    const bool asDefault = keys.isEmpty() ? entry->defaults.isEmpty()
                                          : !entry->defaults.isEmpty() && entry->defaults.front() == keys;
    if (asDefault) changes_.erase(name);
    else changes_[name] = keys;
    refresh();
    return true;
}

void ShortcutsDialog::reset(const QString& name) {
    const auto& entries = shortcuts_.entries();
    const auto entry = std::find_if(entries.begin(), entries.end(), [&](const auto& e) { return e.name == name; });
    if (entry == entries.end()) return;
    assign(name, entry->defaults.isEmpty() ? QKeySequence() : entry->defaults.front());
}

void ShortcutsDialog::resetAll() {
    // Those of actions not here now (a plugin not loaded) go too: all means all.
    changes_.clear();
    note_->clear();
    refresh();
}

void ShortcutsDialog::filter(const QString& text) {
    for (int m = 0; m < tree_->topLevelItemCount(); ++m) {
        QTreeWidgetItem* menu = tree_->topLevelItem(m);
        const bool all = menu->text(0).contains(text, Qt::CaseInsensitive);
        bool any = false;
        for (int i = 0; i < menu->childCount(); ++i) {
            QTreeWidgetItem* item = menu->child(i);
            // The keys also as they are typed out: macOS shows Ctrl+0 as a symbol, ⌘0.
            const QString typed = QKeySequence::fromString(item->text(1), QKeySequence::NativeText)
                                      .toString(QKeySequence::PortableText);
            const bool match = all || item->text(0).contains(text, Qt::CaseInsensitive) ||
                               item->text(1).contains(text, Qt::CaseInsensitive) ||
                               typed.contains(text, Qt::CaseInsensitive);
            item->setHidden(!match);
            any = any || match;
        }
        menu->setHidden(!any);
    }
}

} // namespace fv::app
