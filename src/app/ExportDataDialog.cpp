#include "ExportDataDialog.h"

#include "fv/core/Error.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QProgressDialog>
#include <QPushButton>
#include <QRegularExpression>
#include <QSettings>
#include <QSignalBlocker>
#include <QSplitter>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <exception>
#include <set>
#include <utility>

namespace fv::app {

namespace {

const char* const kFormatKey = "export/tableFormat";
const char* const kNotesKey = "export/tableNotes";

QString str(const std::string& s) { return QString::fromStdString(s); }

QString formatLabel(const io::TableFormat& f) {
    QStringList endings;
    for (const std::string& e : f.endings) endings << QStringLiteral(".") + str(e);
    return str(f.name) + QStringLiteral(" (") + endings.front() + QLatin1Char(')');
}

} // namespace

ExportDataDialog::ExportDataDialog(std::vector<ui::PluginHost::ExportGroup> groups, const QString& id, const QStringList& keys,
                                   QString directory, QWidget* parent)
    : QDialog(parent), directory_(std::move(directory)) {
    setWindowTitle(tr("Export Data"));
    tree_ = new QTreeWidget;
    tree_->setHeaderHidden(true);
    tree_->setToolTip(tr("Tick what to save; select one to choose its columns"));
    columns_ = new QListWidget;
    about_ = new QLabel;
    about_->setWordWrap(true);
    all_ = new QPushButton(tr("All"));
    all_->setToolTip(tr("Save every column of this table"));
    none_ = new QPushButton(tr("None"));
    format_ = new QComboBox;
    for (const io::TableFormat& f : io::tableFormats()) format_->addItem(formatLabel(f), str(f.id));
    format_->setItemData(format_->findData(QStringLiteral("ecsv")), tr("CSV with units and types, read by astropy's Table.read()"),
                         Qt::ToolTipRole);
    format_->setCurrentIndex(std::max(0, format_->findData(QSettings().value(kFormatKey, QStringLiteral("csv")))));
    notes_ = new QCheckBox(tr("Notes at the top, in lines starting with #"));
    notes_->setToolTip(tr("Where the data are from, for tables that say so. Some programs cannot read such lines.\n"
                          "ECSV, FITS and HDF5 have a place for them and always get them"));
    notes_->setChecked(QSettings().value(kNotesKey, true).toBool());
    problem_ = new QLabel;
    problem_->setWordWrap(true);

    offered_.reserve(groups.size());
    for (const auto& g : groups)
        for (const auto& item : g.items) offered_.push_back({g.id, item, nullptr, nullptr, {}, {}});
    QTreeWidgetItem* selected = nullptr;
    std::size_t next = 0;
    for (const auto& g : groups) {
        auto* heading = new QTreeWidgetItem(tree_, {g.section});
        heading->setFlags(Qt::ItemIsEnabled);
        for (std::size_t i = 0; i < g.items.size(); ++i, ++next) {
            auto* row = new QTreeWidgetItem(heading, {g.items[i].name});
            const bool ticked = g.id == id && (keys.isEmpty() ? i == 0 : keys.contains(g.items[i].key));
            row->setCheckState(0, ticked ? Qt::Checked : Qt::Unchecked);
            row->setData(0, Qt::UserRole, static_cast<qulonglong>(next));
            offered_[next].row = row;
            if (ticked && !selected) selected = row;
        }
    }
    tree_->expandAll();

    auto* right = new QWidget;
    auto* side = new QVBoxLayout(right);
    side->setContentsMargins(0, 0, 0, 0);
    side->addWidget(about_);
    side->addWidget(columns_, 1);
    auto* ticks = new QHBoxLayout;
    ticks->addWidget(new QLabel(tr("Columns:")));
    ticks->addWidget(all_);
    ticks->addWidget(none_);
    ticks->addStretch(1);
    side->addLayout(ticks);
    auto* splitter = new QSplitter;
    splitter->addWidget(tree_);
    splitter->addWidget(right);
    splitter->setStretchFactor(0, 1);
    splitter->setStretchFactor(1, 1);
    auto* options = new QHBoxLayout;
    options->addWidget(new QLabel(tr("Format:")));
    options->addWidget(format_);
    options->addWidget(notes_);
    options->addStretch(1);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel);
    save_ = buttons->addButton(tr("Save As…"), QDialogButtonBox::AcceptRole);
    save_->setDefault(true);
    auto* layout = new QVBoxLayout(this);
    layout->addWidget(splitter, 1);
    layout->addLayout(options);
    layout->addWidget(problem_);
    layout->addWidget(buttons);
    resize(620, 420);

    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(buttons, &QDialogButtonBox::accepted, this, &ExportDataDialog::choosePath);
    connect(tree_, &QTreeWidget::currentItemChanged, this, &ExportDataDialog::showColumns);
    connect(tree_, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem* row) {
        if (row->checkState(0) == Qt::Checked && row != tree_->currentItem()) tree_->setCurrentItem(row);
        update();
    });
    connect(columns_, &QListWidget::itemChanged, this, [this](QListWidgetItem* row) {
        Offered* o = current();
        if (filling_ || !o) return;
        o->ticked[static_cast<std::size_t>(columns_->row(row))] = row->checkState() == Qt::Checked;
        update();
    });
    connect(all_, &QPushButton::clicked, this, [this] { tickColumns(true); });
    connect(none_, &QPushButton::clicked, this, [this] { tickColumns(false); });
    connect(format_, &QComboBox::currentIndexChanged, this, &ExportDataDialog::showColumns);
    if (!selected && !offered_.empty()) selected = offered_.front().row;
    tree_->setCurrentItem(selected);
    showColumns();
}

void ExportDataDialog::load(Offered& o) {
    if (o.table || !o.problem.isEmpty()) return;
    try {
        o.table = o.item.table ? o.item.table() : nullptr;
        if (!o.table) o.problem = tr("%1: there is nothing to save any more").arg(o.item.name);
    } catch (const std::exception& e) {
        o.problem = o.item.name + QStringLiteral(": ") + QString::fromLocal8Bit(e.what());
    }
    if (!o.table) return;
    o.ticked.assign(o.table->columns().size(), o.item.columns.empty());
    for (const std::size_t c : o.item.columns)
        if (c < o.ticked.size()) o.ticked[c] = true;
}

ExportDataDialog::Offered* ExportDataDialog::current() {
    for (Offered& o : offered_)
        if (o.row == tree_->currentItem()) return &o;
    return nullptr;
}

std::vector<ExportDataDialog::Offered*> ExportDataDialog::chosen() {
    std::vector<Offered*> out;
    for (Offered& o : offered_)
        if (o.row->checkState(0) == Qt::Checked) out.push_back(&o);
    return out;
}

const io::TableFormat& ExportDataDialog::format() const {
    return *io::findTableFormat(format_->currentData().toString().toStdString());
}

void ExportDataDialog::showColumns() {
    filling_ = true;
    columns_->clear();
    about_->clear();
    Offered* o = current();
    if (o) load(*o);
    if (o && o->table) {
        about_->setText(tr("%1: %L2 rows").arg(o->item.name).arg(static_cast<qulonglong>(o->table->rowCount())));
        const std::vector<fv::TableColumn>& all = o->table->columns();
        for (std::size_t c = 0; c < all.size(); ++c) {
            auto* row = new QListWidgetItem(str(all[c].unit.empty() ? all[c].name : all[c].name + " [" + all[c].unit + "]"), columns_);
            const auto why = io::whyNotSaved(all[c], format());
            if (why) row->setToolTip(str(*why));
            row->setFlags(why ? Qt::ItemIsUserCheckable : Qt::ItemIsUserCheckable | Qt::ItemIsEnabled | Qt::ItemIsSelectable);
            row->setCheckState(!why && o->ticked[c] ? Qt::Checked : Qt::Unchecked);
        }
    } else if (o) {
        about_->setText(o->problem);
    }
    filling_ = false;
    all_->setEnabled(columns_->count() > 0);
    none_->setEnabled(columns_->count() > 0);
    update();
}

void ExportDataDialog::tickColumns(bool on) {
    if (Offered* o = current()) o->ticked.assign(o->ticked.size(), on);
    showColumns();
}

void ExportDataDialog::update() {
    const std::vector<Offered*> ticked = chosen();
    notes_->setVisible(format().id == "csv" || format().id == "tsv");
    QString problem;
    if (offered_.empty()) problem = tr("There is nothing to export: draw a cut line or an ROI, or open a table.");
    else if (ticked.empty()) problem = tr("Tick what to save.");
    else if (ticked.size() > 1 && !format().several)
        problem = tr("%1 holds one table per file: tick only one, or choose FITS or HDF5.").arg(str(format().name));
    for (Offered* o : ticked) {
        load(*o);
        if (!problem.isEmpty()) break;
        if (!o->table) {
            problem = o->problem;
            continue;
        }
        bool any = false;
        const auto& all = o->table->columns();
        for (std::size_t c = 0; c < all.size(); ++c) any = any || (o->ticked[c] && !io::whyNotSaved(all[c], format()));
        if (!any) problem = tr("%1: tick a column to save.").arg(o->item.name);
    }
    problem_->setText(problem);
    problem_->setVisible(!problem.isEmpty());
    save_->setEnabled(problem.isEmpty());
}

bool ExportDataDialog::save(const QString& path) {
    if (refusal_)
        if (const QString why = refusal_(path); !why.isEmpty()) throw fv::InvalidInput(why.toStdString());
    std::vector<io::TableEntry> tables;
    for (Offered* o : chosen()) {
        load(*o);
        if (!o->table) throw fv::InvalidInput(o->problem.toStdString());
        io::TableEntry entry{o->item.name.toStdString(), o->table, {}, o->item.notes, o->item.unitsInNames};
        const auto& all = o->table->columns();
        const auto take = [&](std::size_t c) {
            if (c < all.size() && o->ticked[c] && !io::whyNotSaved(all[c], format())) entry.columns.push_back(c);
        };
        // In the order the panel shows them, then what was ticked besides.
        std::set<std::size_t> placed(o->item.columns.begin(), o->item.columns.end());
        for (const std::size_t c : o->item.columns) take(c);
        for (std::size_t c = 0; c < all.size(); ++c)
            if (!placed.contains(c)) take(c);
        if (entry.columns.empty()) throw fv::InvalidInput(tr("%1: no column to save").arg(o->item.name).toStdString());
        tables.push_back(std::move(entry));
    }
    QProgressDialog progress(tr("Saving %1…").arg(QFileInfo(path).fileName()), tr("Cancel"), 0, 1000, this);
    progress.setWindowTitle(windowTitle());
    progress.setWindowModality(Qt::WindowModal);
    progress.setMinimumDuration(500);
    const bool done = io::writeTables(QFile::encodeName(path).toStdString(), format(), tables,
                                      {.notesInText = notes_->isChecked(), .progress = [&](double part) {
                                           progress.setValue(static_cast<int>(999.0 * part));
                                           return !progress.wasCanceled();
                                       }});
    progress.setValue(1000);
    if (!done) return false;
    saved_ = path;
    directory_ = QFileInfo(path).absolutePath();
    QSettings().setValue(kFormatKey, str(format().id));
    if (notes_->isVisibleTo(this)) QSettings().setValue(kNotesKey, notes_->isChecked());
    return true;
}

void ExportDataDialog::choosePath() {
    const std::vector<Offered*> ticked = chosen();
    if (ticked.empty()) return;
    const ui::PluginHost::ExportItem& first = ticked.front()->item;
    QString name = first.fileName.isEmpty() ? first.name : first.fileName;
    name.replace(QRegularExpression(QStringLiteral("[^\\w.-]+"), QRegularExpression::UseUnicodePropertiesOption), QStringLiteral("_"));
    QStringList patterns;
    for (const std::string& e : format().endings) patterns << QStringLiteral("*.") + str(e);
    const QString ending = str(format().endings.front());
    QFileDialog dialog(this, windowTitle(), directory_,
                       str(format().name) + QStringLiteral(" (") + patterns.join(QLatin1Char(' ')) + QLatin1Char(')'));
    dialog.setAcceptMode(QFileDialog::AcceptSave);
    dialog.setDefaultSuffix(ending);
    dialog.selectFile(name + QLatin1Char('.') + ending);
    if (dialog.exec() != QDialog::Accepted) return;
    try {
        if (save(dialog.selectedFiles().front())) accept();
    } catch (const std::exception& e) {
        QMessageBox::warning(this, windowTitle(), QString::fromUtf8(e.what()));
    }
}

} // namespace fv::app
