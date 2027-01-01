// Folding dock areas (src/app/DockAreas): tabs and a panel on its own share
// the strip at the window's edge.
#include "DockAreas.h"

#include "testing.h"

#include <QApplication>
#include <QDockWidget>
#include <QElapsedTimer>
#include <QLabel>
#include <QMainWindow>
#include <QSizePolicy>
#include <QTabBar>

using namespace fv;

namespace {

void settle(int ms = 60) {
    QElapsedTimer t;
    t.start();
    do QApplication::processEvents(QEventLoop::AllEvents, 5);
    while (t.elapsed() < ms);
}

/// As MainWindow lays out its left side: tabs, and the overview under them.
struct Window : QMainWindow {
    QList<QDockWidget*> tabs;
    QDockWidget* lone = nullptr;
    app::DockAreas* areas = nullptr;

    Window() {
        setTabPosition(Qt::LeftDockWidgetArea, QTabWidget::West);
        setCentralWidget(new QLabel(QStringLiteral("image")));
        for (const char* name : {"HDUs", "Layers", "Regions", "Targets", "Servers", "Tiled"}) tabs << add(name);
        lone = add("Overview");
        splitDockWidget(tabs[0], lone, Qt::Vertical);
        for (qsizetype i = 1; i < tabs.size(); ++i) tabifyDockWidget(tabs[0], tabs[i]);
        areas = new app::DockAreas(this);
        for (QDockWidget* d : tabs) areas->watch(d);
        areas->watch(lone);
        resize(1000, 800);
    }
    QDockWidget* add(const char* name) {
        auto* dock = new QDockWidget(QString::fromLatin1(name), this);
        dock->setObjectName(QString::fromLatin1(name));
        auto* content = new QLabel(QStringLiteral("content"));
        content->setMinimumSize(150, 120);
        dock->setWidget(content);
        addDockWidget(Qt::LeftDockWidgetArea, dock);
        return dock;
    }
    QTabBar* bar() const {
        for (QTabBar* b : findChildren<QTabBar*>(QString(), Qt::FindDirectChildrenOnly))
            if (b->isVisible()) return b;
        return nullptr;
    }
};

/// The first tab group and the panel below it share the left edge as before.
void testFoldedStrip() {
    Window w;
    w.show();
    settle();
    w.resizeDocks({w.lone}, {400}, Qt::Horizontal);
    settle();
    const int tabsHeight = w.bar()->height(), loneHeight = w.lone->height(), loneWidth = w.lone->width();
    w.areas->foldAll();
    settle();
    FV_CHECK(w.areas->collapsed(Qt::LeftDockWidgetArea));
    // Every tab can be read, and so can the title of the panel below.
    FV_CHECK(w.bar()->height() >= w.bar()->sizeHint().height());
    FV_CHECK(w.lone->height() >= w.lone->fontMetrics().horizontalAdvance(w.lone->windowTitle()) + 50);
    FV_CHECK_NEAR(w.bar()->height(), tabsHeight, 10);   // but for the divider, gone while folded
    FV_CHECK_NEAR(w.lone->height(), loneHeight, 10);
    FV_CHECK(w.lone->geometry().bottom() == w.height() - 1);   // the strip is filled
    // Narrow, and not to be dragged wider.
    FV_CHECK(w.lone->width() < 40);
    w.resizeDocks({w.lone}, {300}, Qt::Horizontal);
    settle();
    FV_CHECK(w.lone->width() < 40);

    w.areas->expandAll();
    settle();
    FV_CHECK(w.bar()->height() == tabsHeight);
    FV_CHECK(w.lone->height() == loneHeight);
    FV_CHECK(w.lone->width() == loneWidth);
}

/// The width set by hand comes back, whichever tab is in front and however often.
void testWidthRestored() {
    for (bool loneOpen : {true, false})
        for (int current : {0, 3, 5}) {
            Window w;
            w.show();
            w.lone->setVisible(loneOpen);
            w.tabs[current]->raise();
            settle();
            w.resizeDocks({w.tabs[current]}, {400}, Qt::Horizontal);
            settle();
            const int before = w.centralWidget()->x();
            FV_CHECK(before > 350);
            for (int i = 0; i < 2; ++i) {
                w.areas->foldAll();
                settle();
                FV_CHECK(w.centralWidget()->x() < 50);
                w.areas->expandAll();
                settle();
                FV_CHECK(w.centralWidget()->x() == before);
            }
        }
}

/// A panel's content gets back exactly what folding changed on it.
void testContentRestored() {
    Window w;
    w.lone->widget()->setMaximumSize(700, 600);
    w.show();
    settle();
    const QWidget* content = w.lone->widget();
    w.areas->setCollapsed(Qt::LeftDockWidgetArea, true);
    settle();
    FV_CHECK(!content->isVisible());
    w.areas->setCollapsed(Qt::LeftDockWidgetArea, false);
    settle();
    FV_CHECK(content->isVisible());
    FV_CHECK(content->minimumSize() == QSize(150, 120));
    FV_CHECK(content->maximumSize() == QSize(700, 600));
    FV_CHECK(!content->sizePolicy().retainSizeWhenHidden());
}

/// Along the bottom it is the height that folds, and the widths that stay.
void testBottom() {
    Window w;
    w.addDockWidget(Qt::BottomDockWidgetArea, w.tabs[0]);
    w.addDockWidget(Qt::BottomDockWidgetArea, w.tabs[1]);
    w.splitDockWidget(w.tabs[0], w.tabs[1], Qt::Horizontal);
    w.show();
    settle();
    const QSize before = w.tabs[1]->size();
    w.areas->setCollapsed(Qt::BottomDockWidgetArea, true);
    settle();
    FV_CHECK_NEAR(w.tabs[1]->width(), before.width(), 10);
    FV_CHECK(w.tabs[1]->height() < 40);
    w.areas->setCollapsed(Qt::BottomDockWidgetArea, false);
    settle();
    FV_CHECK(w.tabs[1]->size() == before);
}

} // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    fv::test::run("folded strip", testFoldedStrip);
    fv::test::run("width restored", testWidthRestored);
    fv::test::run("content restored", testContentRestored);
    fv::test::run("bottom", testBottom);
    return fv::test::report();
}
