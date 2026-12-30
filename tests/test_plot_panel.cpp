// The Plot panel: curves sent to it, the list in sections, and following
// what other panels offer. Offscreen.

#include "exported.h"
#include "testing.h"

#include "FitDialog.h"
#include "Plot.h"

#include "fv/ui/CurveList.h"
#include "fv/ui/ExpressionEdit.h"
#include "fv/ui/FitWidgets.h"
#include "fv/ui/ImageView.h"
#include "fv/ui/plugin/PluginHost.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDockWidget>
#include <QLabel>
#include <QInputDialog>
#include <QLineEdit>
#include <QMainWindow>
#include <QMouseEvent>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSettings>
#include <QStyle>
#include <QTemporaryDir>
#include <QTimer>
#include <QToolButton>
#include <QElapsedTimer>
#include <QTreeWidget>

#include <cmath>
#include <stdexcept>

using namespace fv;
using fv::plugins::plot::Panel;

namespace {

Series series(const std::string& title, std::vector<double> values) {
    Series s;
    s.title = title;
    s.x = {"row", ""};
    s.y = {"flux", "Jy"};
    s.values = std::move(values);
    return s;
}

struct Fixture {
    QMainWindow window;
    ui::ImageView* view = new ui::ImageView;
    std::unique_ptr<ui::PluginHost> host;
    plugins::plot::Plugin plugin;
    Panel* panel = nullptr;
    QDockWidget* dock = nullptr;
    std::vector<std::pair<QString, QStringList>> exportsAsked;

    Fixture() {
        window.setCentralWidget(view);
        ui::PluginHost::Backend backend;
        backend.addDock = [this](QDockWidget* d, Qt::DockWidgetArea area, ui::PanelGroup) {
            dock = d;
            window.addDockWidget(area, d);
        };
        backend.openExport = [this](QWidget*, const QString& id, const QStringList& keys) { exportsAsked.emplace_back(id, keys); };
        host = std::make_unique<ui::PluginHost>(view, backend);
        window.resize(900, 700);
        window.show();
        FV_CHECK(!host->plotSeries(series("early", {1}), "Tables"));   // no plugin yet
        host->registerPlugin(plugin, "plot");
        plugin.initialize(*host);
        panel = dock->findChild<Panel*>();
    }
    QStringList exported(const QString& key) const { return fv::test::exported(*host, "plot", key); }
    QTreeWidget* list() const { return panel->findChild<QTreeWidget*>(); }
    /// Entry i of the list, not counting the headings.
    QTreeWidgetItem* item(int i) const {
        for (int s = 0; s < list()->topLevelItemCount(); ++s) {
            QTreeWidgetItem* section = list()->topLevelItem(s);
            if (i < section->childCount()) return section->child(i);
            i -= section->childCount();
        }
        throw std::runtime_error("no such entry");
    }
    void tick(int i, bool on = true) const { item(i)->setCheckState(0, on ? Qt::Checked : Qt::Unchecked); }
    /// "Cut lines: one, two; Tables: three"
    QString contents() const {
        QStringList out;
        for (int s = 0; s < list()->topLevelItemCount(); ++s) {
            QTreeWidgetItem* section = list()->topLevelItem(s);
            QStringList names;
            for (int i = 0; i < section->childCount(); ++i) names << section->child(i)->text(0);
            out << section->text(0) + ": " + names.join(", ");
        }
        return out.join("; ");
    }
    QToolButton* button(const QString& text) const {
        for (auto* b : panel->findChildren<QToolButton*>())
            if (b->text() == text) return b;
        throw std::runtime_error("no such button");
    }
    QString info() const { return panel->findChildren<QLabel*>(Qt::FindDirectChildrenOnly).last()->text(); }
    const std::vector<ui::PlotCurve>& curves() const { return panel->plot()->curves(); }
};

void settle(int ms = 80) {
    QElapsedTimer t;
    t.start();
    do QApplication::processEvents(QEventLoop::AllEvents, 5);
    while (t.elapsed() < ms);
}

/// The Fit window of a panel with a curve y = 1 + 2x (x 0 to 9), errors 0.5.
struct FitFixture : Fixture {
    plugins::plot::FitDialog* dialog = nullptr;

    explicit FitFixture(bool errors = true) {
        std::vector<double> y;
        for (int i = 0; i < 10; ++i) y.push_back(1 + 2 * i + (i % 2 ? 0.1 : -0.1));
        Series s = series("points", y);
        s.position = Series::Points{{{0.0, 1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0, 9.0}}};
        if (errors) s.error = std::vector<double>(10, 0.5);
        host->plotSeries(s, "Tables");
        button("Fit…")->click();
        dialog = panel->findChild<plugins::plot::FitDialog*>();
        wait();
    }
    /// Until the fits and the start values are done.
    void wait() const {
        QElapsedTimer t;
        t.start();
        do settle(30);
        while (panel->fitting() && t.elapsed() < 20000);
    }
    const plugins::plot::Fit& fit() const { return *panel->fit(dialog->curve(), dialog->fit()); }
    template <class Button>
    Button* press(const QString& text) const {
        for (auto* b : dialog->findChildren<Button*>())
            if (b->text() == text) return b;
        throw std::runtime_error("no such button");
    }
    void run() const {
        press<QPushButton>("Fit")->click();
        wait();
    }
    void choose(const QString& function) const {
        for (auto* box : dialog->findChildren<QComboBox*>())
            if (const int i = box->findText(function); i >= 0) {
                box->setCurrentIndex(i);
                emit box->activated(i);
                return wait();
            }
        throw std::runtime_error("no such function");
    }
    void type(const QString& formula) const {
        dialog->findChild<ui::ExpressionEdit*>()->setPlainText(formula);
        wait();
    }
    QTreeWidget* fits() const { return dialog->findChild<ui::CurveList*>(); }
    ui::FitParameterTable* table() const { return dialog->findChild<ui::FitParameterTable*>(); }
    ui::SeriesPlot* plot() const {
        for (auto* p : dialog->findChildren<ui::SeriesPlot*>())
            if (!qobject_cast<ui::ResidualPlot*>(p)) return p;
        throw std::runtime_error("no plot");
    }
    ui::ResidualPlot* residuals() const { return dialog->findChild<ui::ResidualPlot*>(); }
    bool says(const QString& text) const {
        for (auto* l : dialog->findChildren<QLabel*>())
            if (l->text().contains(text)) return true;
        return dialog->findChildren<QPlainTextEdit*>().last()->toPlainText().contains(text);
    }
};

} // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    const QTemporaryDir settings;   // not the user's
    QCoreApplication::setOrganizationName("FVoyagerTest");
    QCoreApplication::setApplicationName("test_plot_panel");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());

    fv::test::run("curves are added and shown", [] {
        Fixture f;
        FV_CHECK(!f.dock->isVisible() && !f.button("Copy")->isEnabled() && f.info().startsWith("Nothing to plot yet"));
        FV_CHECK(f.host->plotSeries(series("one", {1, 2, 3}), "Tables"));
        FV_CHECK(f.dock->isVisible() && f.curves().size() == 1 && f.contents() == "Tables: one");
        FV_CHECK(f.host->plotSeries(series("two", {4, 5}), "Tables"));
        FV_CHECK(f.item(1)->text(0) == "two" && f.item(1)->isSelected() && !f.item(0)->isSelected());
        FV_CHECK(f.curves()[0].color != f.curves()[1].color);
        Series wrong = series("wrong", {1, 2});
        wrong.error = {{1.0}};
        FV_CHECK_THROWS(f.host->plotSeries(wrong, "Tables"), std::invalid_argument);
        FV_CHECK(f.curves().size() == 2);
    });

    fv::test::run("the list changes the plot", [] {
        Fixture f;
        f.host->plotSeries(series("one", {1, 2, 3}), "Tables");
        f.host->plotSeries(series("two", {4, 5}), "Tables");
        f.tick(0, false);
        f.item(1)->setText(0, "renamed");
        FV_CHECK(!f.curves()[0].visible && f.curves()[1].visible && f.curves()[1].series.title == "renamed");
        f.button("Copy")->click();
        FV_CHECK(QApplication::clipboard()->text() == "row\tflux [Jy]\n0\t4\n1\t5\n");

        auto* style = f.panel->findChild<QComboBox*>();
        style->setCurrentIndex(style->findText("Points"));
        emit style->activated(style->currentIndex());
        FV_CHECK(f.curves()[1].style == ui::CurveStyle::Points && f.curves()[0].style == ui::CurveStyle::Auto);
        f.list()->clearSelection();
        f.item(0)->setSelected(true);
        FV_CHECK(style->currentText() == "Automatic");

        f.button("Remove")->click();
        FV_CHECK(f.curves().size() == 1 && f.curves()[0].series.title == "renamed" && f.item(0)->isSelected());
        f.button("Remove")->click();
        FV_CHECK(f.curves().empty() && f.contents().isEmpty() && !f.button("Remove")->isEnabled());
    });

    fv::test::run("selected curves stand out", [] {
        Fixture f;
        for (const char* name : {"one", "two", "three"}) f.host->plotSeries(series(name, {1, 2, 3}), "Tables");
        FV_CHECK(f.curves()[2].selected && !f.curves()[0].selected);   // the one just added
        f.list()->clearSelection();
        f.item(0)->setSelected(true);
        f.item(1)->setSelected(true);
        FV_CHECK(f.curves()[0].selected && f.curves()[1].selected && !f.curves()[2].selected);
        f.tick(2, false);   // still so once the curves are set again
        FV_CHECK(f.curves()[0].selected && f.curves()[1].selected && !f.curves()[2].selected);
        f.button("Remove")->click();
        FV_CHECK(f.contents() == "Tables: three");
    });

    fv::test::run("logarithmic axes and the readout", [] {
        Fixture f;
        Series s = series("ptc", {0, 25});
        s.position = Series::Points{{{10.0, 1000.0}}};
        s.x = {"signal", "ADU"};
        s.error = {{1.0, 2.0}};
        s.excluded = {false, true};
        s.details = {{{"exposures", ""}, std::vector<std::string>{"1+2", "3+4"}}};
        f.host->plotSeries(s, "Tables");
        for (auto* box : f.panel->findChildren<QCheckBox*>())
            if (box->text() == "Log y") box->setChecked(true);
        FV_CHECK(f.panel->plot()->logY() && !f.panel->plot()->logX() && f.info().contains("not shown"));
        emit f.panel->plot()->pointHovered(0, 1);
        FV_CHECK(f.info() == QStringLiteral("ptc: signal = 1000 ADU, flux = 25 ± 2 Jy, exposures = 3+4, excluded"));
        emit f.panel->plot()->pointHovered(-1, -1);
        FV_CHECK(f.info().contains("not shown"));
    });

    fv::test::run("what other panels offer is listed, and followed when ticked", [] {
        Fixture f;
        f.dock->show();
        double level = 1.0;
        int reads = 0;
        const auto cut = [&] {
            ++reads;
            return series("Cut line cut1 (long)", {level, level});
        };
        f.host->addSeries("cut", "Cut line cut1", "Cut lines", cut);
        f.host->addSeries("none", "Overscan profile", "Overscan", [] { return series("", {}); });
        f.host->plotSeries(series("mine", {5, 6}), "Tables");
        FV_CHECK(f.contents() == "Cut lines: Cut line cut1; Overscan: Overscan profile; Tables: mine");
        FV_CHECK(!f.curves()[0].visible && !f.curves()[1].visible && f.curves()[2].visible);
        f.host->notifySeriesChanged("cut");
        settle();
        FV_CHECK(reads == 0);   // not until it is wanted

        f.tick(0);
        FV_CHECK(reads == 1 && f.curves()[0].visible && f.curves()[0].series.values[0] == 1.0);
        FV_CHECK(f.item(0)->text(0) == "Cut line cut1 (long)");
        FV_CHECK(f.curves()[0].color.isValid() && f.curves()[0].color != f.curves()[2].color);
        level = 9.0;
        for (int i = 0; i < 5; ++i) f.host->notifySeriesChanged("cut");   // together
        settle();
        FV_CHECK(reads == 2 && f.curves()[0].series.values[0] == 9.0);

        f.dock->hide();   // read when it is shown again
        level = 10.0;
        f.host->notifySeriesChanged("cut");
        settle();
        FV_CHECK(reads == 2);
        f.dock->show();
        settle();
        FV_CHECK(reads == 3 && f.curves()[0].series.values[0] == 10.0);

        f.tick(1);
        FV_CHECK(f.info() == "Overscan profile: no data to plot");
        f.tick(1, false);
        FV_CHECK(f.info().isEmpty());

        f.item(0)->setText(0, "left amplifier");   // a name of the user's stays
        f.host->notifySeriesChanged("cut");
        settle();
        FV_CHECK(f.item(0)->text(0) == "left amplifier");
        f.item(0)->setText(0, "");
        FV_CHECK(f.item(0)->text(0) == "Cut line cut1 (long)");

        // Another line keeps the selection and the ticks; a line deleted goes.
        f.list()->clearSelection();
        f.item(2)->setSelected(true);
        f.host->addSeries("cut2", "Cut line cut2", "Cut lines", cut);
        FV_CHECK(f.contents() == "Cut lines: Cut line cut1 (long), Cut line cut2; Overscan: Overscan profile; Tables: mine");
        FV_CHECK(f.item(3)->isSelected() && f.item(0)->checkState(0) == Qt::Checked && f.item(1)->checkState(0) == Qt::Unchecked);
        f.host->removeSeries("cut");
        FV_CHECK(f.contents() == "Cut lines: Cut line cut2; Overscan: Overscan profile; Tables: mine");
        FV_CHECK(!f.curves()[0].visible && f.item(2)->isSelected());
    });

    fv::test::run("a series not made yet is not listed", [] {
        Fixture f;
        f.dock->show();
        int reads = 0;
        bool data = true;
        f.host->addSeries("h", "Histogram", "Histogram", [&] {   // as the panels do: made or not is known once computed
            ++reads;
            f.host->setSeriesMade("h", data);
            return series("Histogram", data ? std::vector<double>{1, 2} : std::vector<double>{});
        }, false);
        f.host->notifySeriesChanged("h");
        settle();
        FV_CHECK(f.contents().isEmpty() && reads == 0 && f.info().startsWith("Nothing to plot yet"));
        FV_CHECK(f.host->seriesList().size() == 1);   // FFT can ask for it

        f.host->setSeriesMade("h", true);
        FV_CHECK(f.contents() == "Histogram: Histogram" && !f.curves()[0].visible && reads == 0);
        f.host->setSeriesMade("h", false);
        FV_CHECK(f.contents().isEmpty());

        // Ticked, it stays without data, and comes back with it.
        f.host->setSeriesMade("h", true);
        f.tick(0);
        data = false;
        f.host->notifySeriesChanged("h");
        settle();
        FV_CHECK(f.contents() == "Histogram: Histogram" && f.info() == "Histogram: no data to plot");
        data = true;
        f.host->notifySeriesChanged("h");
        settle();
        FV_CHECK(f.curves()[0].visible && f.curves()[0].series.size() == 2);
        data = false;
        f.host->notifySeriesChanged("h");
        settle();
        f.tick(0, false);   // nothing to tick again
        settle();
        FV_CHECK(f.contents().isEmpty() && f.curves().empty());
    });

    fv::test::run("a series that cannot be read says why", [] {
        Fixture f;
        f.dock->show();
        f.host->addSeries("bad", "Bad", "Cut lines", []() -> Series { throw std::runtime_error("server gone"); });
        f.tick(0);
        FV_CHECK(f.info() == "Bad: server gone" && !f.button("Copy")->isEnabled());
        f.item(0)->setSelected(true);
        f.button("Keep Copy")->click();
        FV_CHECK(f.curves().size() == 1);
    });

    fv::test::run("copies to compare with", [] {
        Fixture f;
        f.dock->show();
        double level = 1.0;
        f.host->addSeries("h", "Histogram", "Histogram", [&] { return series("Histogram", {level, level}); });
        f.item(0)->setSelected(true);
        FV_CHECK(!f.button("Remove")->isEnabled());   // the panel's own
        f.button("Keep Copy")->click();               // not ticked: read now
        FV_CHECK(f.contents() == "Histogram: Histogram, Histogram, copy");
        level = 2.0;
        f.host->notifySeriesChanged("h");
        f.tick(0);
        FV_CHECK(f.curves()[0].series.values[0] == 2.0 && f.curves()[1].series.values[0] == 1.0 && f.curves()[1].visible);
        f.list()->clearSelection();
        f.item(0)->setSelected(true);
        f.button("Keep Copy")->click();
        FV_CHECK(f.contents() == "Histogram: Histogram, Histogram, copy, Histogram, copy 2" && f.item(2)->isSelected());

        for (int i = 0; i < 3; ++i) f.item(i)->setSelected(true);
        f.button("Remove")->click();
        FV_CHECK(f.contents() == "Histogram: Histogram" && f.curves()[0].visible);
    });

    fv::test::run("a section stays collapsed until something is added to it", [] {
        Fixture f;
        f.dock->show();
        f.host->plotSeries(series("one", {1, 2}), "Tables");
        f.list()->topLevelItem(0)->setExpanded(false);
        f.host->addSeries("h", "Histogram", "Histogram", [] { return series("Histogram", {1}); });
        FV_CHECK(f.list()->topLevelItem(0)->isExpanded() && !f.list()->topLevelItem(1)->isExpanded());
        f.host->plotSeries(series("two", {1, 2}), "Tables");
        FV_CHECK(f.list()->topLevelItem(1)->isExpanded());
    });

    fv::test::run("a fit, from its start to the panel", [] {
        FitFixture f;
        FV_CHECK(f.dialog->isVisible() && f.fits()->topLevelItemCount() == 1 && f.table()->rowCount() == 2);
        FV_CHECK(f.plot()->curves().size() == 2);   // the points and the start
        FV_CHECK(!f.fit().result && f.curves().size() == 1);
        f.run();
        const auto& r = f.fit().result;
        FV_CHECK(r && r->converged && r->errorsKnown);
        FV_CHECK_NEAR(r->value("b"), 2.0, 0.02);
        FV_CHECK(f.plot()->curves().size() == 3 && f.residuals()->curves().size() == 1 && f.says("χ²/ndf"));
        FV_CHECK(f.curves().size() == 2 && f.curves()[1].alone && f.curves()[1].color == f.fit().color);
        FV_CHECK(!f.table()->item(0, ui::FitParameterTable::Value)->text().isEmpty());
        bool summary = false;
        for (auto* l : f.panel->findChildren<QLabel*>(Qt::FindDirectChildrenOnly))
            summary = summary || l->text().startsWith("points: Straight line: a = ");
        FV_CHECK(summary);

        f.button("Copy")->click();   // the points alone
        FV_CHECK(QApplication::clipboard()->text().count('\n') == 11);
        f.press<QPushButton>("Copy")->click();
        const QString copied = QApplication::clipboard()->text();
        FV_CHECK(copied.startsWith("fit\tparameter\tvalue") && copied.contains("1\tb\t2.0") && copied.contains("1\tchi2\t"));

        f.press<QPushButton>("Export…")->click();
        FV_CHECK(!f.exportsAsked.empty() && f.exportsAsked.back() == std::pair(QString("plot"), QStringList{"fits"}));
        const QStringList results = f.exported("fits");
        FV_CHECK(results.value(0) == "fit,function,parameter,value,error,fixed,start");
        FV_CHECK(results.filter("1,a + b*x,b,2.0").size() == 1 && results.filter(",chi2,").size() == 1);
        const QStringList points = f.exported("points");
        FV_CHECK(points.size() == 11 && points.value(0) == "point,x,y [Jy],y error [Jy],model [Jy],residual / error");
        for (const QString& row : points.mid(1)) {   // y = model + residual, in units of the error
            const QStringList v = row.split(',');
            FV_CHECK_NEAR(v.value(4).toDouble() + v.value(5).toDouble() * v.value(3).toDouble(), v.value(2).toDouble(), 1e-9);
        }
        FV_CHECK(f.exported("curves").size() == 11);   // the points alone, without the fit

        f.tick(0, false);   // a hidden curve hides its fits
        FV_CHECK(f.curves().size() == 1);
        FV_CHECK(f.says("Nothing to fit"));
        f.tick(0);
        settle();
        FV_CHECK(f.curves().size() == 2 && f.fits()->topLevelItemCount() == 1);
    });

    fv::test::run("several models side by side", [] {
        FitFixture f;
        f.run();
        f.press<QToolButton>("Add")->click();
        f.wait();
        FV_CHECK(f.fits()->topLevelItemCount() == 2 && !f.fit().result && f.fit().settings.model == "line");
        f.choose("Quadratic");
        FV_CHECK(f.table()->rowCount() == 3);
        f.run();
        FV_CHECK(f.residuals()->curves().size() == 2 && f.curves().size() == 3);
        FV_CHECK(f.curves()[1].color != f.curves()[2].color && f.curves()[1].color != f.curves()[0].color);
        const int second = f.dialog->fit();
        f.fits()->setCurrentItem(f.fits()->topLevelItem(0));
        settle();
        FV_CHECK(f.dialog->fit() != second && f.fit().settings.model == "line" && f.table()->rowCount() == 2);
        f.fits()->topLevelItem(1)->setCheckState(0, Qt::Unchecked);
        settle();
        FV_CHECK(f.curves().size() == 2 && f.residuals()->curves().size() == 1);
        f.press<QToolButton>("Remove")->click();
        settle();
        FV_CHECK(f.fits()->topLevelItemCount() == 1 && f.dialog->fit() == second && f.curves().size() == 1);
        f.press<QToolButton>("Remove")->click();
        settle();
        FV_CHECK(f.fits()->topLevelItemCount() == 0 && f.says("Add a fit") && !f.press<QPushButton>("Fit")->isEnabled());
    });

    fv::test::run("fits have a section of their own in the list", [] {
        FitFixture f;
        FV_CHECK(f.contents() == "Tables: points");   // nothing fitted yet
        f.run();
        FV_CHECK(f.contents() == "Tables: points; Fits: Straight line, points");
        FV_CHECK(f.item(0)->isSelected() && f.item(1)->checkState(0) == Qt::Checked);
        f.press<QToolButton>("Add")->click();
        f.choose("Quadratic");
        FV_CHECK(f.contents() == "Tables: points; Fits: Straight line, points");
        f.run();
        FV_CHECK(f.contents() == "Tables: points; Fits: Straight line, points, Quadratic, points");
        const int second = f.dialog->fit();

        f.tick(1, false);
        settle();
        FV_CHECK(f.curves().size() == 2 && f.fits()->topLevelItem(0)->checkState(0) == Qt::Unchecked);
        f.tick(1);
        FV_CHECK(f.curves().size() == 3);
        f.item(0)->setText(0, "renamed");
        FV_CHECK(f.item(1)->text(0) == "Straight line, renamed");

        f.list()->clearSelection();
        f.item(1)->setSelected(true);   // the window goes to it
        FV_CHECK(f.dialog->fit() != second && f.fit().settings.model == "line");
        FV_CHECK(!f.button("Keep Copy")->isEnabled() && f.button("Colour…")->isEnabled() && f.button("Remove")->isEnabled());
        f.dialog->close();
        f.list()->clearSelection();
        f.item(2)->setSelected(true);
        f.button("Fit…")->click();
        FV_CHECK(f.dialog->isVisible() && f.dialog->fit() == second);
        f.host->addSeries("cut", "Cut", "Cut lines", [] { return series("Cut", {1, 2}); });
        FV_CHECK(f.item(3)->isSelected());   // still, in the list made anew

        f.button("Remove")->click();
        settle();
        FV_CHECK(f.contents() == "Cut lines: Cut; Tables: renamed; Fits: Straight line, renamed");
        FV_CHECK(f.fits()->topLevelItemCount() == 1 && !f.button("Remove")->isEnabled());
        f.tick(1, false);   // its curve hidden, it stays listed
        FV_CHECK(f.contents().endsWith("Fits: Straight line, renamed") && f.item(2)->toolTip(0).contains("Not drawn"));
        f.item(1)->setSelected(true);
        f.button("Remove")->click();
        FV_CHECK(f.contents() == "Cut lines: Cut");
    });

    fv::test::run("the box of curves is as wide as the window lets it be", [] {
        const QString style = QApplication::style()->name();
        QApplication::setStyle("windows");   // one that leaves the fields of a form small, as Breeze does
        {
            FitFixture f;
            auto* box = f.dialog->findChild<QComboBox*>();
            FV_CHECK(box->currentText() == "points" && box->width() > box->parentWidget()->width() * 3 / 4);
        }
        QApplication::setStyle(style);
    });

    fv::test::run("a formula typed in, and saved", [] {
        {
            FitFixture f;
            f.choose("Formula");
            FV_CHECK(f.fit().settings.model == "a + b*x");
            f.type("p*x + q*");   // not finished: the last good one stays
            FV_CHECK(f.fit().settings.model == "a + b*x" && !f.press<QPushButton>("Fit")->isEnabled());
            f.type("p*x + q");
            FV_CHECK(f.fit().settings.model == "p*x + q" && f.table()->item(0, 0)->text() == "p");
            f.table()->item(1, ui::FitParameterTable::Start)->setText("1");
            f.table()->item(1, ui::FitParameterTable::Fixed)->setCheckState(Qt::Checked);
            f.type("p*x");    // q goes, and comes back as it was
            f.run();
            FV_CHECK(f.fit().result && f.fit().result->values.size() == 1);
            f.type("p*x + q");
            f.run();
            FV_CHECK(f.fit().result && f.fit().result->fixed == std::vector<bool>({false, true}) && f.fit().result->values[1] == 1.0);
            f.type("line");   // a parameter, not the ready-made model
            FV_CHECK(!f.press<QPushButton>("Fit")->isEnabled() && f.says("nothing to fit"));
            f.type("p*x + q");
            QTimer::singleShot(0, [] {
                auto* ask = qobject_cast<QInputDialog*>(QApplication::activeModalWidget());
                ask->setTextValue("mine");
                ask->accept();
            });
            f.press<QToolButton>("Save…")->click();
        }
        FitFixture f;   // another run
        f.choose("mine");
        FV_CHECK(f.fit().settings.model == "p*x + q" && f.press<QToolButton>("Forget")->isEnabled());
        f.press<QToolButton>("Forget")->click();
        FV_CHECK(!f.press<QToolButton>("Forget")->isEnabled() && f.fit().settings.model == "p*x + q");
        FV_CHECK_THROWS(f.choose("mine"), std::runtime_error);
    });

    fv::test::run("residuals are drawn right below their points", [] {
        FitFixture f;
        Series s = series("far", {1, 3, 2, 4});
        s.position = Series::Points{{{2500.0, 20000.0, 40000.0, 60000.0}}};   // wide labels at the ends of the axis
        f.host->plotSeries(s, "Tables");
        f.dialog->showCurve(f.panel->entries().back().key);
        f.wait();
        f.run();
        settle(100);
        auto* below = f.dialog->findChild<ui::ResidualPlot*>();
        ui::SeriesPlot* above = nullptr;
        for (auto* plot : f.dialog->findChildren<ui::SeriesPlot*>())
            if (plot != below) above = plot;
        FV_CHECK(above && below);
        for (const double x : {2500.0, 60000.0}) {
            const auto at = [x](ui::SeriesPlot* p) {
                return p->canvas()->mapToGlobal(QPointF(p->canvasMap(QwtAxis::XBottom).transform(x), 0)).x();
            };
            FV_CHECK(std::abs(at(above) - at(below)) < 1.0);
        }
    });

    fv::test::run("a parameter the points cannot tell is said to be unknown", [] {
        FitFixture f;
        f.choose("Formula");
        f.type("a*b*x");
        f.run();
        FV_CHECK(f.fit().result && !f.fit().result->message.empty());
        FV_CHECK(plugins::plot::fitSummary(f.fit()).contains("(error unknown)"));
    });

    fv::test::run("range, points left out, and refitting", [] {
        FitFixture f(false);
        f.run();
        FV_CHECK(f.fit().result && !f.fit().result->errorsKnown && f.says("no errors"));
        auto low = f.dialog->findChildren<QLineEdit*>();
        low[0]->setText("2.5");   // one end alone
        emit low[0]->editingFinished();
        settle();
        FV_CHECK(f.fit().settings.range == ui::PlotRange(2.5, 9.0) && f.fit().stale && f.says("Fit again"));
        FV_CHECK(f.fit().result->points == 10);
        f.press<QCheckBox>("Auto refit")->setChecked(true);
        f.wait();
        FV_CHECK(f.fit().result->points == 7 && !f.fit().stale);

        f.panel->setExcluded(f.dialog->curve(), 9, true);
        f.wait();
        FV_CHECK(f.fit().result->points == 6 && f.curves()[0].series.excluded[9]);
        // Ctrl+click on the point under the mouse, as the plot says.
        emit f.plot()->pointHovered(0, 8);
        QMouseEvent press(QEvent::MouseButtonPress, QPointF(5, 5), QPointF(5, 5), Qt::LeftButton, Qt::LeftButton, Qt::ControlModifier);
        QApplication::sendEvent(f.plot()->canvas(), &press);
        f.wait();
        FV_CHECK(f.fit().result->points == 5);
        f.press<QToolButton>("Include All")->click();
        f.wait();
        FV_CHECK(f.fit().result->points == 7 && f.curves()[0].series.excluded.empty());
        f.press<QCheckBox>("Auto refit")->setChecked(false);
    });

    fv::test::run("a fit that cannot be done says why", [] {
        FitFixture f;
        f.choose("Formula");
        f.type("a*log(x - 5) + b");
        f.run();
        FV_CHECK(!f.fit().result && !f.fit().error.isEmpty() && f.says(f.fit().error) && f.curves().size() == 1);
    });

    fv::test::run("a curve that follows its panel is fitted again as it changes", [] {
        FitFixture f;
        double slope = 1.0;
        f.host->addSeries("cut", "Cut", "Cut lines", [&] { return series("Cut", {0, slope, 2 * slope, 3 * slope}); });
        f.tick(0);
        const int cut = f.panel->entries().front().key;
        f.dialog->showCurve(cut);
        f.press<QCheckBox>("Auto refit")->setChecked(true);
        f.run();
        FV_CHECK(f.dialog->curve() == cut && f.fit().result);
        FV_CHECK_NEAR(f.fit().result->value("b"), 1.0, 1e-9);
        slope = 4.0;
        f.host->notifySeriesChanged("cut");
        settle();
        f.wait();
        FV_CHECK_NEAR(f.fit().result->value("b"), 4.0, 1e-9);
        f.panel->setExcluded(cut, 1, true);   // its points come and go
        FV_CHECK(f.curves()[0].series.excluded.empty());

        // A copy keeps the fit as it is.
        f.list()->clearSelection();
        f.item(0)->setSelected(true);
        f.button("Keep Copy")->click();
        slope = 7.0;
        f.host->notifySeriesChanged("cut");
        settle();
        f.wait();
        FV_CHECK_NEAR(f.panel->entries()[0].fits[0].result->value("b"), 7.0, 1e-9);
        FV_CHECK_NEAR(f.panel->entries()[1].fits[0].result->value("b"), 4.0, 1e-9);
        f.host->removeSeries("cut");   // the window goes on to another curve
        settle();
        FV_CHECK(f.dialog->curve() != cut && f.panel->entry(f.dialog->curve()));
        f.press<QCheckBox>("Auto refit")->setChecked(false);
    });

    return fv::test::report();
}
