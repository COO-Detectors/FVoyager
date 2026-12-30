// File > Export > Data...: what the panels offer (PluginHost::addExports), and
// the dialog that chooses tables, columns and format and writes them.
// Offscreen.

#include "ExportDataDialog.h"
#include "testing.h"

#include "fv/core/Error.h"
#include "fv/core/Table.h"
#include "fv/core/io/DataSource.h"
#include "fv/ui/ImageView.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QFile>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QSettings>
#include <QTemporaryDir>
#include <QTreeWidget>

#include <complex>
#include <memory>
#include <stdexcept>
#include <vector>

using namespace fv;
using fv::app::ExportDataDialog;
using fv::ui::PluginHost;

namespace {

std::shared_ptr<MemoryTable> profile() {
    auto t = std::make_shared<MemoryTable>("profile");
    t->addColumn("x", std::vector<double>{1, 2}, "px");
    t->addColumn("label", std::vector<std::string>{"a", "b"});
    t->addColumn("y", std::vector<double>{3, 4}, "ADU");
    return t;
}

Metadata notes() {
    Metadata m;
    m.append({"COMMENT", "", "from an image"});
    return m;
}

struct Fixture {
    ui::ImageView view;
    PluginHost host{&view, {}};
    int made = 0;

    Fixture() {
        QSettings().clear();
        host.addExports("lines", "Cut lines", [this] {
            const auto table = [this] {
                ++made;
                return profile();
            };
            return std::vector<PluginHost::ExportItem>{{"profiles", "Profiles", table, notes(), {}, true, "cutlines"},
                                                       {"turned", "Turned", [] { return profile(); }, {}, {2, 0}, false, {}}};
        });
        host.addExports("empty", "Nothing", [] { return std::vector<PluginHost::ExportItem>{}; });
        host.addExports("broken", "Broken", [] {
            return std::vector<PluginHost::ExportItem>{
                {"gone", "Gone", []() -> std::shared_ptr<TableReader> { throw std::runtime_error("the file is gone"); }, {}, {}, false, {}}};
        });
    }
};

struct Shown {
    QTemporaryDir dir;
    ExportDataDialog dialog;

    Shown(Fixture& f, const QString& id, const QStringList& keys = {}) : dialog(f.host.exports(), id, keys, dir.path()) {}
    QTreeWidgetItem* row(int group, int item) const {
        return dialog.findChild<QTreeWidget*>()->topLevelItem(group)->child(item);
    }
    QListWidget* columns() const { return dialog.findChild<QListWidget*>(); }
    QStringList ticked() const {
        QStringList out;
        for (int i = 0; i < columns()->count(); ++i)
            if (columns()->item(i)->checkState() == Qt::Checked) out << columns()->item(i)->text();
        return out;
    }
    QPushButton* button(const QString& text) const {
        for (auto* b : dialog.findChildren<QPushButton*>())
            if (b->text() == text) return b;
        throw std::runtime_error("no button " + text.toStdString());
    }
    bool canSave() const { return button(QStringLiteral("Save As…"))->isEnabled(); }
    bool says(const QString& text) const {
        for (auto* l : dialog.findChildren<QLabel*>())
            if (!l->isHidden() && l->text().contains(text)) return true;
        return false;
    }
    void format(const char* id) {
        auto* box = dialog.findChild<QComboBox*>();
        box->setCurrentIndex(box->findData(QString::fromLatin1(id)));
    }
    QString path(const char* name) const { return dir.filePath(QString::fromLatin1(name)); }
    QByteArray saved(const char* name) {
        FV_CHECK(dialog.save(path(name)));
        QFile file(path(name));
        FV_CHECK(file.open(QIODevice::ReadOnly));
        return file.readAll();
    }
};

void testOffered() {
    Fixture f;
    auto groups = f.host.exports();
    FV_CHECK(groups.size() == 2 && groups[0].id == "lines" && groups[0].items.size() == 2 && groups[1].section == "Broken");
    FV_CHECK(f.made == 0);   // made when looked at
    f.host.addExports("lines", "Lines", [] { return std::vector<PluginHost::ExportItem>(1); });   // replaces it
    groups = f.host.exports();
    FV_CHECK(groups.size() == 2 && groups[0].section == "Lines" && groups[0].items.size() == 1);
    f.host.removeExports("lines");
    f.host.removeExports("broken");
    FV_CHECK(f.host.exports().empty());

    Shown nothing(f, {});
    FV_CHECK(!nothing.canSave() && nothing.says("nothing to export"));
}

void testTicked() {
    Fixture f;
    Shown first(f, "lines");   // no key: its first
    FV_CHECK(first.row(0, 0)->checkState(0) == Qt::Checked && first.row(0, 1)->checkState(0) == Qt::Unchecked);
    FV_CHECK(first.canSave() && first.ticked() == QStringList({"x [px]", "label", "y [ADU]"}) && first.says("Profiles: 2 rows"));
    FV_CHECK(f.made == 1);
    Shown second(f, "lines", {"turned"});
    FV_CHECK(second.row(0, 0)->checkState(0) == Qt::Unchecked && second.row(0, 1)->checkState(0) == Qt::Checked);
    FV_CHECK(second.ticked() == QStringList({"x [px]", "y [ADU]"}));   // the columns the panel shows
    Shown none(f, {});
    FV_CHECK(!none.canSave() && none.says("Tick what to save"));
    none.row(1, 0)->setCheckState(0, Qt::Checked);
    FV_CHECK(!none.canSave() && none.says("the file is gone"));
}

void testText() {
    Fixture f;
    Shown s(f, "lines");
    FV_CHECK(s.saved("a.csv") == "# from an image\nx [px],label,y [ADU]\n1,a,3\n2,b,4\n");
    FV_CHECK(s.dialog.savedPath() == s.path("a.csv") && s.dialog.directory() == s.dir.path());
    s.dialog.findChild<QCheckBox*>()->setChecked(false);
    s.columns()->item(1)->setCheckState(Qt::Unchecked);
    FV_CHECK(s.saved("b.csv") == "x [px],y [ADU]\n1,3\n2,4\n");
    s.format("tsv");
    FV_CHECK(s.ticked().size() == 2);   // the choice of columns stays
    FV_CHECK(s.saved("c.tsv") == "x [px]\ty [ADU]\n1\t3\n2\t4\n");

    s.button("None")->click();
    FV_CHECK(!s.canSave() && s.says("tick a column"));
    FV_CHECK_THROWS(s.dialog.save(s.path("d.tsv")), InvalidInput);
    FV_CHECK(!QFile::exists(s.path("d.tsv")));
    s.button("All")->click();
    FV_CHECK(s.canSave() && s.ticked().size() == 3);

    // The format and the notes are remembered; the panel's order is kept.
    Shown again(f, "lines", {"turned"});
    FV_CHECK(again.dialog.findChild<QComboBox*>()->currentData() == "tsv" && !again.dialog.findChild<QCheckBox*>()->isChecked());
    FV_CHECK(again.saved("e.tsv") == "y\tx\n3\t1\n4\t2\n");
}

void testSeveral() {
    Fixture f;
    Shown s(f, "lines", {"profiles", "turned"});
    s.format("csv");
    FV_CHECK(!s.canSave() && s.says("one table per file"));
    s.format("fits");
    FV_CHECK(s.canSave() && s.dialog.findChild<QCheckBox*>()->isHidden());
    FV_CHECK(s.dialog.save(s.path("both.fits")));
    const auto file = io::openDataSource(s.path("both.fits").toStdString());
    int tables = 0;
    for (std::size_t i = 0; i < file->hdus().size(); ++i)
        if (file->hdus()[i].isTable()) {
            const auto t = file->openTable(static_cast<int>(i));
            ++tables;
            FV_CHECK(t->rowCount() == 2 && t->columns().size() == (tables == 1 ? 3u : 2u));
        }
    FV_CHECK(tables == 2);
}

void testRefusal() {
    Fixture f;
    Shown s(f, "lines");
    s.dialog.setRefusal([&](const QString& p) { return p == s.path("open.csv") ? QStringLiteral("it is open") : QString(); });
    FV_CHECK_THROWS(s.dialog.save(s.path("open.csv")), InvalidInput);
    FV_CHECK(!QFile::exists(s.path("open.csv")) && s.dialog.savedPath().isEmpty());
    FV_CHECK(s.dialog.save(s.path("other.csv")));
}

void testColumnsAFormatCannotHold() {
    Fixture f;
    f.host.addExports("lines", "Lines", [] {
        auto t = profile();
        TableColumn c;
        c.name = "z";
        c.type = ColumnType::Complex;
        t->addColumn(c, std::vector<std::complex<double>>{{1, 2}, {3, 4}});
        return std::vector<PluginHost::ExportItem>{{"p", "P", [t] { return t; }, {}, {}, false, {}}};
    });
    Shown s(f, "lines");
    for (const io::TableFormat& format : io::tableFormats()) {
        s.format(format.id.c_str());
        const auto columns = profile();
        TableColumn c;
        c.name = "z";
        c.type = ColumnType::Complex;
        const bool possible = !io::whyNotSaved(c, format);
        auto* row = s.columns()->item(3);
        FV_CHECK(((row->flags() & Qt::ItemIsEnabled) != 0) == possible && (row->checkState() == Qt::Checked) == possible);
        FV_CHECK(possible == row->toolTip().isEmpty());
    }
}

} // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    QTemporaryDir settings;
    QCoreApplication::setOrganizationName(QStringLiteral("fvoyager-tests"));
    QCoreApplication::setApplicationName(QStringLiteral("export"));
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
    fv::test::run("what is offered", testOffered);
    fv::test::run("what is ticked at first", testTicked);
    fv::test::run("columns, notes and text", testText);
    fv::test::run("several tables in a file", testSeveral);
    fv::test::run("files not to write over", testRefusal);
    fv::test::run("columns a format cannot hold", testColumnsAFormatCannotHold);
    return fv::test::report();
}
