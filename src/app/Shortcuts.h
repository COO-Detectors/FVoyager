#pragma once

// The keyboard shortcuts of the menus' actions, which can be changed
// (File > Keyboard Shortcuts...). An action takes part by having a name (its
// objectName, e.g. "view.fit"; a panel's entry is named after its dock), and
// has as default the shortcut it was made with. Only changes are kept, in the
// configuration key shortcuts.changed.

#include <QDialog>
#include <QKeySequence>
#include <QList>
#include <QPointer>
#include <QString>
#include <QStringList>

#include <map>
#include <string>
#include <vector>

class QAction;
class QKeySequenceEdit;
class QLabel;
class QLineEdit;
class QMenuBar;
class QPushButton;
class QTreeWidget;
class QTreeWidgetItem;

namespace fv::app {

class Shortcuts {
public:
    /// By action name; an empty sequence: no shortcut.
    using Changes = std::map<QString, QKeySequence>;

    struct Entry {
        QString name;
        QPointer<QAction> action;
        QString menu;    ///< where it is, e.g. "View > Panels"
        QString text;    ///< its menu text without mnemonics
        QList<QKeySequence> defaults;
        QString toolTip;   ///< as made, naming the default shortcut
    };

    /// Takes in the menus' named actions, with their shortcuts as the
    /// defaults. Once, before apply().
    void collect(const QMenuBar& bar);
    const std::vector<Entry>& entries() const { return entries_; }

    /// Gives every action its shortcut with these changes. A changed one goes
    /// before a default that wants the same keys. Returns what could not be
    /// done (two changes to the same keys), to tell the user.
    QStringList apply(const Changes& changes);
    const Changes& changes() const { return changes_; }

    /// Each action's shortcuts under `changes`, in the order of entries().
    std::vector<QList<QKeySequence>> resolve(const Changes& changes, QStringList* problems = nullptr) const;

    /// "NAME=KEYS" strings, as in the configuration ("view.fit=Ctrl+F";
    /// nothing after the = for no shortcut).
    static Changes parse(const std::vector<std::string>& texts, QStringList* problems = nullptr);
    static std::vector<std::string> format(const Changes& changes);

    /// One would keep the other from working: the same keys, or its beginning.
    static bool clash(const QKeySequence& a, const QKeySequence& b);
    /// Keys the image and the panels use themselves: Delete, Esc, the arrows...
    static bool reserved(const QKeySequence& keys);
    /// A name for an action without one: "Draw Cut &Line" -> "drawCutLine".
    static QString nameFromText(const QString& text);

private:
    std::vector<Entry> entries_;
    Changes changes_;
};

/// Lists every action with its shortcut, to change, clear or reset.
class ShortcutsDialog : public QDialog {
    Q_OBJECT

public:
    explicit ShortcutsDialog(const Shortcuts& shortcuts, QWidget* parent = nullptr);

    /// The changes to keep, as edited.
    const Shortcuts::Changes& changes() const { return changes_; }

    /// Gives action `name` these keys, taking them from an action that has
    /// them. False, with the reason shown, if they cannot be used.
    bool assign(const QString& name, const QKeySequence& keys);
    void reset(const QString& name);
    void resetAll();

    void setNote(const QString& note);

private:
    void refresh();
    void filter(const QString& text);
    QString selectedName() const;

    const Shortcuts& shortcuts_;
    Shortcuts::Changes changes_;
    QLineEdit* search_;
    QTreeWidget* tree_;
    std::map<QString, QTreeWidgetItem*> items_;
    QKeySequenceEdit* keys_;
    QPushButton* clear_;
    QPushButton* reset_;
    QLabel* note_;
};

} // namespace fv::app
