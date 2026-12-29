// Changing the menus' keyboard shortcuts: which action gets which keys, how
// changes are written, and the dialog.

#include "Shortcuts.h"
#include "testing.h"

#include <QAction>
#include <QApplication>
#include <QKeySequenceEdit>
#include <QLineEdit>
#include <QMainWindow>
#include <QMenu>
#include <QMenuBar>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>

using fv::app::Shortcuts;
using fv::app::ShortcutsDialog;

namespace {

/// A window whose menus hold a few actions, as the viewer's do.
struct Window {
    QMainWindow window;
    QAction *fit, *box, *line, *plain, *unnamed;
    Shortcuts shortcuts;

    Window() {
        QMenu* view = window.menuBar()->addMenu("&View");
        fit = add(view, "Zoom to &Fit", "view.fit", "Ctrl+0");
        box = add(view->addMenu("&More"), "&Box Zoom…", "view.boxZoom", "Z");
        box->setToolTip("Box zoom (Z): drag a box");
        QMenu* tools = window.menuBar()->addMenu("&Tools");
        line = add(tools, "Draw &Line", "cutline.draw", "L");
        plain = add(tools, "Image && Math", "panel.math", "");
        tools->addAction(fit);   // in two menus
        unnamed = add(tools, "Unnamed", "", "U");
        shortcuts.collect(*window.menuBar());
    }
    static QAction* add(QMenu* menu, const char* text, const char* name, const char* keys) {
        QAction* a = menu->addAction(QString::fromUtf8(text));
        a->setObjectName(QString::fromLatin1(name));
        a->setShortcut(QKeySequence(QString::fromLatin1(keys)));
        return a;
    }
};

QString keysOf(const QAction* a) { return a->shortcut().toString(QKeySequence::PortableText); }
QKeySequence keys(const char* text) { return QKeySequence(QString::fromLatin1(text), QKeySequence::PortableText); }

void testCollect() {
    Window w;
    const auto& e = w.shortcuts.entries();
    FV_CHECK(e.size() == 4);   // the unnamed one takes no part, the one in two menus is there once
    if (e.size() != 4) return;
    FV_CHECK(e[0].name == "view.fit" && e[0].text == "Zoom to Fit" && e[0].menu == "View");
    FV_CHECK(e[1].text == "Box Zoom" && e[1].menu == QString::fromUtf8("View ▸ More"));
    FV_CHECK(e[3].text == "Image & Math" && e[3].defaults.isEmpty());
    FV_CHECK(Shortcuts::nameFromText("Draw Cut &Line…") == "drawCutLine");
}

void testApply() {
    Window w;
    FV_CHECK(w.shortcuts.apply({{"view.fit", keys("Ctrl+F")}, {"view.boxZoom", keys("X")}}).isEmpty());
    FV_CHECK(keysOf(w.fit) == "Ctrl+F" && keysOf(w.box) == "X" && keysOf(w.line) == "L");
    FV_CHECK(keysOf(w.unnamed) == "U");
    FV_CHECK(w.box->toolTip() == "Box zoom (X): drag a box");

    // A change goes before another action's default with the same keys.
    FV_CHECK(w.shortcuts.apply({{"panel.math", keys("L")}}).isEmpty());
    FV_CHECK(keysOf(w.plain) == "L" && keysOf(w.line).isEmpty());
    FV_CHECK(keysOf(w.fit) == "Ctrl+0" && keysOf(w.box) == "Z");   // the earlier changes are gone
    FV_CHECK(w.box->toolTip() == "Box zoom (Z): drag a box");

    // None at all; and names not here (a plugin not loaded) do no harm and are kept.
    FV_CHECK(w.shortcuts.apply({{"view.boxZoom", {}}, {"gone.tool", keys("G")}}).isEmpty());
    FV_CHECK(keysOf(w.box).isEmpty() && w.box->toolTip() == "Box zoom: drag a box");
    FV_CHECK(w.shortcuts.changes().count("gone.tool") == 1);

    // Two changes to the same keys: one works, and it is said.
    const QStringList problems = w.shortcuts.apply({{"view.fit", keys("K")}, {"cutline.draw", keys("K")}});
    FV_CHECK(problems.size() == 1 && problems[0].contains("Zoom to Fit") && problems[0].contains("Draw Line"));
    FV_CHECK(keysOf(w.fit) == "K" && keysOf(w.line).isEmpty());
}

void testText() {
    QStringList problems;
    const Shortcuts::Changes changes{{"a.b", keys("Ctrl+=")}, {"c.d", {}}, {"e.f", keys("Shift+F5")}};
    const auto text = Shortcuts::format(changes);
    FV_CHECK((text == std::vector<std::string>{"a.b=Ctrl+=", "c.d=", "e.f=Shift+F5"}));
    FV_CHECK(Shortcuts::parse(text, &problems) == changes && problems.isEmpty());

    const auto some = Shortcuts::parse({"no keys", "=Ctrl+F", "a.b=Nonsense+", "c.d=Del", " e.f = Ctrl+G "}, &problems);
    FV_CHECK(some.size() == 1 && some.count("e.f") && some.at("e.f") == keys("Ctrl+G"));
    FV_CHECK(problems.size() == 4);
    for (const char* k : {"Del", "Esc", "Left", "Shift+Up", "Return", "Space", "Tab"}) FV_CHECK(Shortcuts::reserved(keys(k)));
    for (const char* k : {"Ctrl+Left", "F", "F5", "Ctrl+Tab", "Alt+Del"}) FV_CHECK(!Shortcuts::reserved(keys(k)));
    FV_CHECK(!Shortcuts::reserved({}));
}

QTreeWidgetItem* itemFor(const ShortcutsDialog& dialog, const char* text) {
    for (QTreeWidgetItemIterator it(dialog.findChild<QTreeWidget*>()); *it; ++it)
        if ((*it)->text(0) == QLatin1String(text)) return *it;
    return nullptr;
}

void testDialog() {
    Window w;
    w.shortcuts.apply({{"gone.tool", keys("G")}});
    ShortcutsDialog dialog(w.shortcuts);
    auto* tree = dialog.findChild<QTreeWidget*>();
    QTreeWidgetItem *fit = itemFor(dialog, "Zoom to Fit"), *line = itemFor(dialog, "Draw Line");
    FV_CHECK(fit && line && itemFor(dialog, "Unnamed") == nullptr);
    if (!fit || !line) return;
    FV_CHECK(line->text(1) == "L" && !line->font(1).bold());

    // Typed: takes the keys from the action that had them.
    tree->setCurrentItem(fit);
    auto* edit = dialog.findChild<QKeySequenceEdit*>();
    FV_CHECK(edit->keySequence() == keys("Ctrl+0"));
    edit->setKeySequence(keys("L"));
    emit edit->editingFinished();
    FV_CHECK(fit->text(1) == "L" && fit->font(1).bold() && line->text(1).isEmpty());
    FV_CHECK((dialog.changes() == Shortcuts::Changes{{"gone.tool", keys("G")}, {"view.fit", keys("L")}, {"cutline.draw", {}}}));
    FV_CHECK(keysOf(w.fit) == "Ctrl+0");   // nothing changes before OK

    FV_CHECK(!dialog.assign("view.fit", keys("Del")) && fit->text(1) == "L");
    dialog.reset("cutline.draw");   // takes L back
    FV_CHECK(line->text(1) == "L" && !line->font(1).bold() && fit->text(1).isEmpty());
    dialog.reset("view.fit");
    FV_CHECK((dialog.changes() == Shortcuts::Changes{{"gone.tool", keys("G")}}));

    // Search, by name or by keys.
    auto* search = dialog.findChild<QLineEdit*>();
    for (const char* text : {"zoom to", "ctrl+0"}) {
        search->setText(QString::fromLatin1(text));
        FV_CHECK(!fit->isHidden() && line->isHidden() && line->parent()->isHidden());
    }
    dialog.resetAll();
    FV_CHECK(dialog.changes().empty());
}

} // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    fv::test::run("collect", testCollect);
    fv::test::run("apply", testApply);
    fv::test::run("text", testText);
    fv::test::run("dialog", testDialog);
    return fv::test::report();
}
