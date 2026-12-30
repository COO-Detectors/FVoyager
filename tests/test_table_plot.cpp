// The Table panel: columns as series for the Plot panel and the dialog that
// picks them, and tables that plugins offer. Offscreen.

#include "testing.h"

#include "Table.h"

#include "fv/core/io/DataSource.h"
#include "fv/core/remote/RemoteApi.h"
#include "fv/ui/ImageView.h"
#include "fv/ui/plugin/PluginHost.h"

#include <QApplication>
#include <QComboBox>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QTableView>
#include <QTimer>
#include <QToolButton>
#include <fitsio.h>

#include <cmath>
#include <memory>
#include <optional>

using namespace fv;
using namespace fv::plugins::table;

namespace {

std::string writeTable(const QString& dir) {
    const std::string path = dir.toStdString() + "/ptc.fits";
    fitsfile* f = nullptr;
    int status = 0;
    fits_create_file(&f, path.c_str(), &status);
    const char* names[] = {"NAME", "MEAN", "VAR", "DMEAN", "DVAR", "VEC"};
    const char* forms[] = {"4A", "1D", "1D", "1E", "1E", "2D"};
    const char* units[] = {"", "ADU", "ADU2", "ADU", "ADU2", ""};
    fits_create_tbl(f, BINARY_TBL, 3, 6, const_cast<char**>(names), const_cast<char**>(forms), const_cast<char**>(units),
                    "PTC", &status);
    double mean[] = {500, 100, 9000}, var[] = {250, std::nan(""), 4000}, vec[6] = {};
    float dmean[] = {1, 2, 3}, dvar[] = {4, 5, 6};
    fits_write_col(f, TDOUBLE, 2, 1, 1, 3, mean, &status);
    fits_write_col(f, TDOUBLE, 3, 1, 1, 3, var, &status);
    fits_write_col(f, TFLOAT, 4, 1, 1, 3, dmean, &status);
    fits_write_col(f, TFLOAT, 5, 1, 1, 3, dvar, &status);
    fits_write_col(f, TDOUBLE, 6, 1, 1, 6, vec, &status);
    fits_close_file(f, &status);
    FV_CHECK(status == 0);
    return path;
}

std::shared_ptr<MemoryTable> events(std::vector<double> charge, const std::string& title = "Events") {
    auto t = std::make_shared<MemoryTable>(title);
    std::vector<std::int64_t> x(charge.size(), 7);
    t->addColumn("x", std::move(x), "px");
    t->addColumn("charge", std::move(charge), "e-");
    return t;
}

} // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);

    fv::test::run("columns as series", [] {
        QTemporaryDir dir;
        const auto file = io::openDataSource(writeTable(dir.path()));
        ui::ImageView view;
        ui::PluginHost::Backend backend;
        backend.file = [&] { return file.get(); };
        ui::PluginHost host(&view, backend);
        Panel panel(host);
        FV_CHECK_THROWS(panel.columnSeries({}), std::invalid_argument);
        FV_CHECK(panel.showEntry(1));

        Series s = panel.columnSeries({2, 1, 4, 3});
        s.check();
        FV_CHECK(s.title == "ptc.fits[1] PTC: VAR against MEAN" && s.x.label() == "MEAN [ADU]" && s.y.label() == "VAR [ADU2]");
        FV_CHECK(s.size() == 3 && s.at(0) == 500 && s.at(1) == 100 && s.values[2] == 4000 && std::isnan(s.values[1]));
        FV_CHECK(s.error[1] == 5 && s.xError[2] == 3 && !s.equalStep());

        s = panel.columnSeries({1, {}, {}, 3});   // rows have no error
        s.check();
        FV_CHECK(s.title == "ptc.fits[1] PTC: MEAN" && s.x.label() == "row" && s.at(0) == 1 && s.equalStep() == 1.0 && s.xError.empty());

        // The dialog, from the panel's button.
        std::optional<Series> sent;
        QObject::connect(&host, &ui::PluginHost::plotRequested, [&](const Series& p) { sent = p; });
        QTimer::singleShot(0, [] {
            auto* dialog = qobject_cast<PlotDialog*>(QApplication::activeModalWidget());
            FV_CHECK(dialog != nullptr);
            if (!dialog) return;
            const auto boxes = dialog->findChildren<QComboBox*>();
            FV_CHECK(boxes.size() == 4 && boxes[0]->count() == 4);   // not NAME or VEC
            FV_CHECK(boxes[0]->currentText() == "MEAN [ADU]" && !boxes[3]->isEnabled());
            boxes[0]->setCurrentIndex(boxes[0]->findText("VAR [ADU2]"));
            boxes[2]->setCurrentIndex(boxes[2]->findText("MEAN [ADU]"));
            FV_CHECK(boxes[3]->isEnabled());
            dialog->accept();
        });
        for (auto* b : panel.findChildren<QToolButton*>())
            if (b->text() == QStringLiteral("Plot…")) b->click();
        FV_CHECK(sent && sent->title == "ptc.fits[1] PTC: VAR against MEAN" && sent->error.empty());
    });

    fv::test::run("tables plugins offer", [] {
        QTemporaryDir dir;
        auto file = io::openDataSource(writeTable(dir.path()));
        ui::ImageView view;
        ui::PluginHost::Backend backend;
        backend.file = [&] { return file.get(); };
        ui::PluginHost host(&view, backend);
        FV_CHECK_THROWS(host.addTable("a", "A", nullptr), std::invalid_argument);
        FV_CHECK_THROWS(host.addTable("", "A", events({1})), std::invalid_argument);
        FV_CHECK(!host.showTable("cosmics:events"));

        Panel panel(host);
        auto* sources = panel.findChild<QComboBox*>("tableSource");
        auto* cells = panel.findChild<QTableView*>();
        const auto text = [&](int row, int column) { return cells->model()->index(row, column).data().toString(); };
        FV_CHECK(sources && sources->isHidden());
        FV_CHECK(panel.showEntry(1) && cells->model()->rowCount() == 3 && cells->model()->columnCount() == 6);

        // Offered: listed, but the file's table stays until it is picked.
        host.addTable("cosmics:events", "Cosmic rays", events({10, 20, 30, 40}));
        host.addTable("other", "", events({5}, "Other"));
        FV_CHECK(!sources->isHidden() && sources->count() == 3 && sources->currentIndex() == 0);
        FV_CHECK(sources->itemText(1) == "Cosmic rays: Events" && sources->itemText(2) == "Other");
        FV_CHECK(cells->model()->columnCount() == 6);
        FV_CHECK(!host.showTable("cosmics:events"));   // nobody is connected: the plugin does that
        sources->setCurrentIndex(1);
        emit sources->activated(1);
        FV_CHECK(cells->model()->rowCount() == 4 && cells->model()->columnCount() == 2 && text(3, 1) == "40");
        const Series s = panel.columnSeries({1, 0, {}, {}});
        FV_CHECK(s.title == "Events: charge against x" && s.y.label() == "charge [e-]" && s.values[2] == 30);

        // A new one under its id: shown at once, at the cell the user was at.
        cells->setCurrentIndex(cells->model()->index(2, 1));
        FV_CHECK(panel.series().values[0] == 10);
        host.addTable("cosmics:events", "Cosmic rays", events({11, 21, 31}));
        FV_CHECK(cells->model()->rowCount() == 3 && text(2, 1) == "31");
        FV_CHECK(cells->currentIndex().row() == 2 && cells->currentIndex().column() == 1);
        FV_CHECK(panel.series().values[0] == 11);
        host.addTable("other", "", events({6}, "Another"));   // not the one shown
        FV_CHECK(text(2, 1) == "31" && sources->itemText(2) == "Another" && sources->currentIndex() == 1);
        host.addTable("cosmics:events", "Cosmic rays", events({}));
        FV_CHECK(cells->model()->rowCount() == 0);
        host.addTable("cosmics:events", "Cosmic rays", events({12}));

        // For Python: the one shown, or by id, or by entry of the file.
        const auto names = [](const Panel::Source& p) { return p.reader->columns().front().name; };
        Panel::Source p = panel.resolve({});
        FV_CHECK(p.offered == "cosmics:events" && p.entry == -1 && names(p) == "x");
        QJsonObject info = panel.infoJson(p);
        FV_CHECK(info["source"] == "cosmics:events" && info["entry"] == -1 && info["file"] == "" && info["rows"] == 1);
        FV_CHECK(panel.resolve({{"source", "other"}}).reader->title() == "Another");
        p = panel.resolve({{"entry", 1}});
        FV_CHECK(p.offered.isEmpty() && p.entry == 1 && names(p) == "NAME" && panel.infoJson(p)["source"] == "");
        FV_CHECK_THROWS(panel.resolve({{"source", "none"}}), remote::RemoteError);
        FV_CHECK_THROWS(panel.resolve({{"source", "other"}, {"entry", 1}}), remote::RemoteError);
        const remote::PluginResult got = panel.get({{"source", "cosmics:events"}, {"columns", "charge"}});
        FV_CHECK(got.arrays.size() == 1 && got.arrays[0].name == "charge" && got.arrays[0].image.At(0).As<double>() == 12);
        const QJsonArray listed = panel.listJson()["tables"].toArray();
        FV_CHECK(listed.size() == 2 && listed[0]["id"] == "cosmics:events" && listed[0]["rows"] == 1 &&
                 listed[0]["columns"] == QJsonArray({"x", "charge"}) && listed[0]["section"] == "Cosmic rays");

        // To export: the one shown, with its columns as they are ordered,
        // and the others.
        const auto offered = [&] {
            QStringList out;
            for (const ui::PluginHost::ExportItem& i : panel.exports()) out << i.key + ": " + i.name;
            return out;
        };
        FV_CHECK(offered() == QStringList({"shown: Events", "other: Another"}));
        FV_CHECK(panel.exports()[0].columns == std::vector<std::size_t>({0, 1}));
        cells->horizontalHeader()->moveSection(1, 0);
        FV_CHECK(panel.exports()[0].columns == std::vector<std::size_t>({1, 0}));
        FV_CHECK(panel.exports()[1].table() == host.table("other"));
        cells->horizontalHeader()->moveSection(1, 0);

        // Taken away: back to the file's table.
        host.removeTable("cosmics:events");
        FV_CHECK(sources->count() == 2 && sources->currentIndex() == 0);
        FV_CHECK(cells->model()->columnCount() == 6 && panel.resolve({}).entry == 1);
        host.removeTable("cosmics:events");   // nothing to do

        // It outlives the file; the file's table does not.
        FV_CHECK(panel.showOffered("other") && !panel.showOffered("none"));
        file = nullptr;
        panel.fileChanged();
        FV_CHECK(text(0, 1) == "6");
        host.removeTable("other");
        FV_CHECK(sources->isHidden() && cells->model()->rowCount() == 0);
    });

    return fv::test::report();
}
