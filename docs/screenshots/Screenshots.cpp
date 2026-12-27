#include "Screenshots.h"

#include "fv/core/Error.h"
#include "fv/ui/CanvasView.h"
#include "fv/ui/plugin/PluginHost.h"

#include <QAbstractButton>
#include <QAbstractItemView>
#include <QApplication>
#include <QComboBox>
#include <QDialog>
#include <QDockWidget>
#include <QJsonArray>
#include <QJsonObject>
#include <QMainWindow>
#include <QMenu>
#include <QMenuBar>
#include <QMouseEvent>
#include <QPlainTextEdit>
#include <QTimer>
#include <QTreeWidget>

namespace {

[[noreturn]] void missing(const QString& what) { throw fv::InvalidInput("screenshots: no " + what.toStdString()); }

/// "&Zoom to Fit" and "Settings…" as "Zoom to Fit" and "Settings".
QString plain(QString text) { return text.remove(QLatin1Char('&')).remove(QChar(0x2026)).trimmed(); }

QMainWindow* mainWindow(const fv::ui::PluginHost& host) {
    auto* w = qobject_cast<QMainWindow*>(host.window());
    if (!w) missing(QStringLiteral("main window"));
    return w;
}

/// The action at "Tools/Draw Cut Line": menu titles, then the entry. An entry
/// may be named by how it starts.
QAction* actionAt(const QMainWindow* window, const QString& path) {
    QList<QAction*> level = window->menuBar()->actions();
    QAction* found = nullptr;
    for (const QString& part : path.split(QLatin1Char('/'))) {
        found = nullptr;
        for (QAction* a : level) {
            if (plain(a->text()) == part) found = a;
        }
        for (QAction* a : level) {
            if (!found && plain(a->text()).startsWith(part)) found = a;
        }
        if (!found) missing(QStringLiteral("menu entry \"%1\" in \"%2\"").arg(part, path));
        if (QMenu* menu = found->menu()) {
            emit menu->aboutToShow();   // some are filled only then
            level = menu->actions();
        }
    }
    return found;
}

/// "window", "dialog" (the open one), or the object name or class of a widget
/// that can be seen.
QWidget* widgetNamed(const fv::ui::PluginHost& host, const QString& name) {
    QMainWindow* window = mainWindow(host);
    if (name == QLatin1String("window")) return window;
    if (name == QLatin1String("dialog")) {
        if (QWidget* dialog = QApplication::activeModalWidget()) return dialog;
        for (QWidget* w : QApplication::topLevelWidgets()) {
            if (w->isVisible() && qobject_cast<QDialog*>(w)) return w;
        }
        missing(QStringLiteral("open dialog"));
    }
    for (QWidget* w : window->findChildren<QWidget*>()) {
        if (w->isVisible() && (w->objectName() == name || w->inherits(name.toUtf8().constData()))) return w;
    }
    missing(QStringLiteral("visible widget \"%1\"").arg(name));
}

void drag(const fv::ui::PluginHost& host, const QJsonObject& params) {
    fv::ui::CanvasView* view = host.canvas();
    QWidget* canvas = view->canvas();
    const auto at = [&](const QJsonValue& point) {
        const QJsonArray p = point.toArray();
        return QPointF(view->transform(QwtPlot::xBottom, p.at(0).toDouble()),
                       view->transform(QwtPlot::yLeft, p.at(1).toDouble()));
    };
    const auto send = [&](QEvent::Type type, QPointF p, Qt::MouseButtons buttons) {
        QMouseEvent event(type, p, canvas->mapToGlobal(p),
                          type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton, buttons, Qt::NoModifier);
        QApplication::sendEvent(canvas, &event);
    };
    const QPointF from = at(params.value(QLatin1String("from"))), to = at(params.value(QLatin1String("to")));
    send(QEvent::MouseButtonPress, from, Qt::LeftButton);
    for (const double t : {0.25, 0.5, 1.0}) send(QEvent::MouseMove, from + (to - from) * t, Qt::LeftButton);
    send(QEvent::MouseButtonRelease, to, Qt::NoButton);
}

/// Clicks a button, selects a list entry or chooses from a box, by its text.
void press(const fv::ui::PluginHost& host, const QJsonObject& params) {
    QWidget* in = widgetNamed(host, params.value(QLatin1String("in")).toString());
    const QString text = params.value(QLatin1String("text")).toString();
    const QJsonValue checked = params.value(QLatin1String("checked"));
    for (auto* b : in->findChildren<QAbstractButton*>()) {
        if (!b->isVisible() || plain(b->text()) != text) continue;
        if (checked.isUndefined() || b->isChecked() != checked.toBool()) b->click();
        return;
    }
    for (auto* tree : in->findChildren<QTreeWidget*>()) {
        for (QTreeWidgetItemIterator i(tree); *i; ++i) {
            if ((*i)->text(0) != text) continue;
            const QJsonValue column = params.value(QLatin1String("column"));
            if (!checked.isUndefined()) {
                (*i)->setCheckState(column.toInt(), checked.toBool() ? Qt::Checked : Qt::Unchecked);
            } else {
                tree->setCurrentItem(*i);
            }
            return;
        }
    }
    for (auto* box : in->findChildren<QComboBox*>()) {
        const int i = box->isVisible() ? box->findText(text) : -1;
        if (i < 0) continue;
        box->setCurrentIndex(i);
        emit box->activated(i);
        return;
    }
    missing(QStringLiteral("button, list entry or choice \"%1\"").arg(text));
}

/// Types into a text box, replacing what it holds.
void type(const fv::ui::PluginHost& host, const QJsonObject& params) {
    QWidget* in = widgetNamed(host, params.value(QLatin1String("in")).toString());
    auto* box = in->findChild<QPlainTextEdit*>();
    if (!box) missing(QStringLiteral("text box"));
    box->setPlainText(params.value(QLatin1String("text")).toString());
}

void dock(const fv::ui::PluginHost& host, const QJsonObject& params) {
    QMainWindow* window = mainWindow(host);
    const QString name = params.value(QLatin1String("name")).toString();
    auto* d = window->findChild<QDockWidget*>(name);
    if (!d) missing(QStringLiteral("panel \"%1\"").arg(name));
    d->show();
    d->raise();
    if (params.value(QLatin1String("close")).toBool()) d->hide();
    const int size = params.value(QLatin1String("size")).toInt();
    if (size <= 0) return;
    const Qt::DockWidgetArea area = window->dockWidgetArea(d);
    const bool side = area == Qt::LeftDockWidgetArea || area == Qt::RightDockWidgetArea;
    window->resizeDocks({d}, {size}, side ? Qt::Horizontal : Qt::Vertical);
}

void grab(const fv::ui::PluginHost& host, const QJsonObject& params) {
    const QString file = params.value(QLatin1String("file")).toString();
    const QPixmap picture = widgetNamed(host, params.value(QLatin1String("what")).toString())->grab();
    if (!picture.toImage().convertToFormat(QImage::Format_RGB888).save(file, "PNG", 0)) throw fv::Failure("cannot write " + file.toStdString());
}

} // namespace

void ScreenshotsPlugin::initialize(fv::ui::PluginHost& host) {
    const auto add = [&host](const char* name, void (*what)(const fv::ui::PluginHost&, const QJsonObject&)) {
        host.addRemoteMethod(QStringLiteral("screenshots"), QString::fromLatin1(name),
                             [&host, what](const QJsonObject& params) {
                                 what(host, params);
                                 return fv::remote::PluginResult{};
                             });
    };
    add("dock", dock);
    add("drag", drag);
    add("press", press);
    add("type", type);
    add("grab", grab);
    add("resize", [](const fv::ui::PluginHost& h, const QJsonObject& p) {
        mainWindow(h)->resize(p.value(QLatin1String("width")).toInt(), p.value(QLatin1String("height")).toInt());
    });
    // Later, as a dialog only returns when it is closed.
    add("menu", [](const fv::ui::PluginHost& h, const QJsonObject& p) {
        QAction* action = actionAt(mainWindow(h), p.value(QLatin1String("path")).toString());
        const QJsonValue checked = p.value(QLatin1String("checked"));
        if (!checked.isUndefined() && action->isChecked() == checked.toBool()) return;
        QTimer::singleShot(0, action, &QAction::trigger);
    });
    add("close_dialog", [](const fv::ui::PluginHost& h, const QJsonObject&) {
        QTimer::singleShot(0, widgetNamed(h, QStringLiteral("dialog")), &QWidget::close);
    });
    add("quit", [](const fv::ui::PluginHost& h, const QJsonObject&) {
        QTimer::singleShot(0, mainWindow(h), &QWidget::close);
    });
}
