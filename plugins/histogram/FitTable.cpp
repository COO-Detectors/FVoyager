#include "FitTable.h"

#include "FitDialog.h"
#include "Histogram.h"

#include "fv/ui/SeriesPlot.h"

#include <QApplication>
#include <QClipboard>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTableWidget>
#include <QTextStream>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <limits>
#include <string>
#include <vector>

namespace fv::plugins::histogram {

namespace {

constexpr int kKeyRole = Qt::UserRole;
constexpr int kNumberRole = Qt::UserRole + 1;
constexpr int kFitRole = Qt::UserRole + 2;

/// Sorts by its number, those without one last.
class NumberItem : public QTableWidgetItem {
public:
    NumberItem(const QString& text, double number) : QTableWidgetItem(text) {
        setData(kNumberRole, std::isfinite(number) ? number : std::numeric_limits<double>::max());
        setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
    }
    bool operator<(const QTableWidgetItem& other) const override {
        return data(kNumberRole).toDouble() < other.data(kNumberRole).toDouble();
    }
};

/// The columns for every fit's model: each parameter and derived value once,
/// so that fits of different models line up where they can.
struct Columns {
    std::vector<fv::FitParameterInfo> parameters;
    std::vector<std::string> derived;
};

Columns columnsOf(const Panel& panel) {
    Columns out;
    for (const Fit& f : panel.namedFits())
        if (const fv::FitModelInfo* info = fv::findFitModel(f.settings.model))
            for (const fv::FitParameterInfo& p : info->parameters)
                if (std::none_of(out.parameters.begin(), out.parameters.end(),
                                 [&](const fv::FitParameterInfo& q) { return q.name == p.name; }))
                    out.parameters.push_back(p);
    for (const ListedFit& f : panel.fits())
        if (f.fit)
            for (const auto& [name, value] : f.fit->derived)
                if (std::find(out.derived.begin(), out.derived.end(), name) == out.derived.end()) out.derived.push_back(name);
    return out;
}

/// The place of a parameter in a result; its size: it has none.
std::size_t indexOf(const fv::FitResult& r, const std::string& name) {
    return static_cast<std::size_t>(std::find(r.names.begin(), r.names.end(), name) - r.names.begin());
}

double derivedOf(const ListedFit& f, const std::string& wanted) {
    if (f.fit)
        for (const auto& [name, value] : f.fit->derived)
            if (name == wanted) return value;
    return std::nan("");
}

QString statisticHeading(const Panel& panel) {
    const auto& fits = panel.namedFits();
    const bool mixed = std::any_of(fits.begin(), fits.end(), [&](const Fit& f) {
        return f.settings.statistic != fits.front().settings.statistic;
    });
    return mixed ? FitTable::tr("Stat./ndf") : fitStatisticLabel(fits.front().settings.statistic);
}

double perNdf(const fv::FitResult& r) { return r.ndf > 0 ? r.statisticValue / r.ndf : r.statisticValue; }

} // namespace

FitTable::FitTable(Panel& panel, QWidget* parent) : QDialog(parent), panel_(panel) {
    setWindowTitle(tr("Fits of All Histograms"));
    table_ = new QTableWidget;
    table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    table_->setSelectionMode(QAbstractItemView::SingleSelection);
    table_->setSortingEnabled(true);
    table_->horizontalHeader()->setSortIndicator(-1, Qt::AscendingOrder);   // the list's order until one is clicked
    table_->verticalHeader()->hide();
    table_->setToolTip(tr("Select a row to select its histogram and fit in the panel; click a heading to sort"));
    status_ = new QLabel;
    status_->setWordWrap(true);
    auto* model = new QPushButton(tr("Fit Settings…"));
    model->setToolTip(tr("Choose the model, range and parameters, for each fit"));
    auto* again = new QPushButton(tr("Fit Again"));
    auto* copy = new QPushButton(tr("Copy"));
    copy->setToolTip(tr("Copy the table as tab-separated text"));
    auto* save = new QPushButton(tr("Export…"));
    save->setToolTip(tr("Save the table as CSV, FITS, HDF5 or NumPy"));
    auto* close = new QPushButton(tr("Close"));
    for (QPushButton* b : {model, again, copy, save, close}) b->setAutoDefault(false);

    auto* buttons = new QHBoxLayout;
    buttons->addWidget(model);
    buttons->addWidget(again);
    buttons->addStretch(1);
    buttons->addWidget(copy);
    buttons->addWidget(save);
    buttons->addWidget(close);
    auto* layout = new QVBoxLayout(this);
    layout->addWidget(table_, 1);
    layout->addWidget(status_);
    layout->addLayout(buttons);
    resize(720, 420);

    connect(&panel_, &Panel::fitsChanged, this, &FitTable::fill);
    connect(table_, &QTableWidget::itemSelectionChanged, this, [this] {
        const QTableWidgetItem* item = table_->item(table_->currentRow(), 0);
        if (!item) return;
        const int fit = item->data(kFitRole).toInt();   // selecting may fill the table again
        panel_.select(item->data(kKeyRole).toString());
        panel_.chooseFit(fit);
    });
    connect(model, &QPushButton::clicked, &panel_, &Panel::openFitDialog);
    connect(again, &QPushButton::clicked, &panel_, &Panel::openFitTable);
    connect(copy, &QPushButton::clicked, this, [this] { copyTable({"", table(), {}, exportItem().notes, false}); });
    connect(save, &QPushButton::clicked, this, [this] { panel_.openExport(this, {QStringLiteral("allfits")}); });
    connect(close, &QPushButton::clicked, this, &QDialog::close);
}

void FitTable::fill() {
    const QSignalBlocker blocker(table_);
    const Columns columns = columnsOf(panel_);
    const bool several = panel_.namedFits().size() > 1;
    QStringList headings{tr("Histogram"), tr("Pixels")};
    if (several) headings << tr("Fit");
    for (const fv::FitParameterInfo& p : columns.parameters) headings << QString::fromStdString(p.label);
    for (const std::string& name : columns.derived) headings << QString::fromStdString(name);
    headings << statisticHeading(panel_) << tr("Note")
             << tr("Measured On");   // last: a file name is long, and would push the results out of sight

    const int selected = table_->currentRow();
    const QTableWidgetItem* before = selected >= 0 ? table_->item(selected, 0) : nullptr;
    const QString key = before ? before->data(kKeyRole).toString() : QString();
    const int fitKey = before ? before->data(kFitRole).toInt() : -1;
    QStringList old;
    for (int i = 0; i < table_->columnCount(); ++i)
        if (const auto* item = table_->horizontalHeaderItem(i)) old << item->text();
    const bool same = old == headings;
    table_->setSortingEnabled(false);   // while rows are filled
    table_->clearContents();
    table_->setColumnCount(static_cast<int>(headings.size()));
    table_->setHorizontalHeaderLabels(headings);
    table_->setRowCount(static_cast<int>(panel_.fits().size()));
    int row = 0, failed = 0;
    for (const ListedFit& f : panel_.fits()) {
        auto* name = new QTableWidgetItem(f.area);
        name->setData(kKeyRole, f.key);
        name->setData(kFitRole, f.fitKey);
        table_->setItem(row, 0, name);
        table_->setItem(row, 1, new NumberItem(QString::number(f.total), static_cast<double>(f.total)));
        int column = 2;
        if (several) table_->setItem(row, column++, new QTableWidgetItem(f.name));
        for (const fv::FitParameterInfo& p : columns.parameters) {
            const std::size_t i = f.fit ? indexOf(*f.fit, p.name) : 0;
            const bool has = f.fit && i < f.fit->values.size();
            const double value = has ? f.fit->values[i] : std::nan("");
            QString text = has ? fv::ui::fitValueText(value, f.fit->errors[i]) : f.fit ? QString() : QStringLiteral("—");
            if (has && f.fit->fixed[i]) text += tr(" (fixed)");
            table_->setItem(row, column++, new NumberItem(text, value));
        }
        for (const std::string& derived : columns.derived) {
            const double value = derivedOf(f, derived);
            const QString text = f.fit && std::isnan(value) ? QString() : fv::ui::fitValueText(value, 0.0);
            table_->setItem(row, column++, new NumberItem(text, value));
        }
        const double ratio = f.fit ? perNdf(*f.fit) : std::nan("");
        table_->setItem(row, column++, new NumberItem(f.fit ? QString::number(ratio, 'f', 3) : QStringLiteral("—"), ratio));
        QString note = f.error;
        if (f.fit && !f.fit->converged) note = tr("did not converge");
        if (!note.isEmpty()) ++failed;
        table_->setItem(row, column++, new QTableWidgetItem(note));
        table_->setItem(row, column, new QTableWidgetItem(f.target));
        ++row;
    }
    table_->setSortingEnabled(true);
    if (!same) table_->resizeColumnsToContents();
    for (int i = 0; i < table_->rowCount(); ++i)
        if (table_->item(i, 0)->data(kKeyRole).toString() == key && table_->item(i, 0)->data(kFitRole).toInt() == fitKey)
            table_->selectRow(i);

    QStringList fits;
    for (const Fit& f : panel_.namedFits()) {
        const fv::FitModelInfo* info = fv::findFitModel(f.settings.model);
        QString fit = info ? QString::fromStdString(info->name) : QString();
        if (several) fit = tr("%1: %2").arg(f.name, fit);
        if (const auto& range = f.settings.range)
            fit += tr(", fitted from %1 to %2").arg(QString::number(range->first, 'g', 6), QString::number(range->second, 'g', 6));
        else fit += tr(", fitted to every bin");
        fits << fit;
    }
    QString text = fits.join('\n');
    if (failed > 0) text += tr("; %1 without a good fit").arg(failed);
    if (panel_.fitsStale()) text += tr(" (out of date: something changed since)");
    status_->setText(text);
}

std::shared_ptr<fv::MemoryTable> FitTable::table() const {
    const Columns columns = columnsOf(panel_);
    const std::vector<ListedFit>& fits = panel_.fits();
    auto out = std::make_shared<fv::MemoryTable>("fits");
    const auto text = [&](const char* name, const auto& of) {
        std::vector<std::string> v;
        for (const ListedFit& f : fits) v.push_back(of(f).toStdString());
        out->addColumn(name, std::move(v));
    };
    using Number = std::optional<double>;
    const auto number = [&](const std::string& name, const auto& of) {
        std::vector<Number> v;
        for (const ListedFit& f : fits) {
            const Number n = of(f);
            v.push_back(n && std::isfinite(*n) ? n : std::nullopt);
        }
        std::string unique = name;
        for (int n = 2; out->findColumn(unique); ++n) unique = name + "_" + std::to_string(n);
        out->addNumbers(unique, v);
    };
    text("source", [](const ListedFit& f) { return f.source; });
    text("target", [](const ListedFit& f) { return f.target; });
    number("total", [](const ListedFit& f) { return Number(static_cast<double>(f.total)); });
    text("fit", [](const ListedFit& f) { return f.name; });
    for (const fv::FitParameterInfo& p : columns.parameters) {
        const auto value = [&p](const std::vector<double> fv::FitResult::*which) {
            return [&p, which](const ListedFit& f) {
                const std::size_t i = f.fit ? indexOf(*f.fit, p.name) : 0;
                return f.fit && i < f.fit->values.size() ? Number(((*f.fit).*which)[i]) : Number();
            };
        };
        number(p.name, value(&fv::FitResult::values));
        number(p.name + "_error", value(&fv::FitResult::errors));
    }
    for (const std::string& name : columns.derived) number(name, [&](const ListedFit& f) { return Number(derivedOf(f, name)); });
    number("statistic", [](const ListedFit& f) { return f.fit ? Number(f.fit->statisticValue) : Number(); });
    number("ndf", [](const ListedFit& f) { return f.fit ? Number(static_cast<double>(f.fit->ndf)) : Number(); });
    number("low", [](const ListedFit& f) { return f.fit ? Number(f.fit->low) : Number(); });
    number("high", [](const ListedFit& f) { return f.fit ? Number(f.fit->high) : Number(); });
    text("note", [](const ListedFit& f) { return f.fit && !f.fit->converged ? QStringLiteral("did not converge") : f.error; });
    return out;
}

fv::ui::PluginHost::ExportItem FitTable::exportItem() const {
    fv::Metadata notes;
    for (const Fit& f : panel_.namedFits())
        notes.append({"COMMENT", "", "fit " + f.name.toStdString() + ": model " + f.settings.model + ", statistic " +
                                         fv::fitStatisticName(f.settings.statistic)});
    return {QStringLiteral("allfits"), tr("Fits of all histograms"), [this] { return table(); }, notes, {}, false,
            QStringLiteral("histogram-fits")};
}

} // namespace fv::plugins::histogram
