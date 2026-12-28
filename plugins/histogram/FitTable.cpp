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

#include <cmath>
#include <limits>

namespace fv::plugins::histogram {

namespace {

constexpr int kKeyRole = Qt::UserRole;
constexpr int kNumberRole = Qt::UserRole + 1;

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
    table_->setToolTip(tr("Select a row to select its histogram in the panel; click a heading to sort"));
    status_ = new QLabel;
    status_->setWordWrap(true);
    auto* model = new QPushButton(tr("Fit Settings…"));
    model->setToolTip(tr("Choose the model, range and parameters, for one histogram and for all"));
    auto* again = new QPushButton(tr("Fit Again"));
    auto* copy = new QPushButton(tr("Copy"));
    copy->setToolTip(tr("Copy the table as tab-separated text"));
    auto* save = new QPushButton(tr("Export…"));
    save->setToolTip(tr("Save the table as CSV"));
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
        if (item) panel_.select(item->data(kKeyRole).toString());
    });
    connect(model, &QPushButton::clicked, &panel_, &Panel::openFitDialog);
    connect(again, &QPushButton::clicked, &panel_, &Panel::openFitTable);
    connect(copy, &QPushButton::clicked, this, [this] { QApplication::clipboard()->setText(text('\t')); });
    connect(save, &QPushButton::clicked, this, [this] {
        fv::ui::saveCsv(this, tr("Export Fits"), QStringLiteral("histogram-fits.csv"), text(','));
    });
    connect(close, &QPushButton::clicked, this, &QDialog::close);
}

void FitTable::fill() {
    const QSignalBlocker blocker(table_);
    const fv::FitModelInfo* info = fv::findFitModel(panel_.fitSettings().model);
    // The derived values are the same for every fit of a model.
    std::vector<std::string> derived;
    for (const ListedFit& f : panel_.fits())
        if (f.fit && derived.empty())
            for (const auto& [name, value] : f.fit->derived) derived.push_back(name);

    QStringList headings{tr("Histogram"), tr("Pixels")};
    for (std::size_t i = 0; info && i < info->parameters.size(); ++i)
        headings << QString::fromStdString(info->parameters[i].label);
    for (const std::string& name : derived) headings << QString::fromStdString(name);
    headings << fitStatisticLabel(panel_.fitSettings().statistic) << tr("Note")
             << tr("Measured On");   // last: a file name is long, and would push the results out of sight

    const int selected = table_->currentRow();
    const QString key = selected >= 0 && table_->item(selected, 0) ? table_->item(selected, 0)->data(kKeyRole).toString() : QString();
    const bool same = table_->columnCount() == headings.size();
    table_->setSortingEnabled(false);   // while rows are filled
    table_->clearContents();
    table_->setColumnCount(static_cast<int>(headings.size()));
    table_->setHorizontalHeaderLabels(headings);
    table_->setRowCount(static_cast<int>(panel_.fits().size()));
    int row = 0, failed = 0;
    for (const ListedFit& f : panel_.fits()) {
        auto* name = new QTableWidgetItem(f.area);
        name->setData(kKeyRole, f.key);
        table_->setItem(row, 0, name);
        table_->setItem(row, 1, new NumberItem(QString::number(f.total), static_cast<double>(f.total)));
        int column = 2;
        const std::size_t parameters = info ? info->parameters.size() : 0;
        for (std::size_t i = 0; i < parameters; ++i, ++column) {
            const double value = f.fit && i < f.fit->values.size() ? f.fit->values[i] : std::nan("");
            QString text = f.fit ? fv::ui::fitValueText(value, f.fit->errors[i]) : QStringLiteral("—");
            if (f.fit && f.fit->fixed[i]) text += tr(" (fixed)");
            table_->setItem(row, column, new NumberItem(text, value));
        }
        for (const std::string& wanted : derived) {
            double value = std::nan("");
            if (f.fit)
                for (const auto& [n, v] : f.fit->derived)
                    if (n == wanted) value = v;
            table_->setItem(row, column++, new NumberItem(fv::ui::fitValueText(value, 0.0), value));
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
        if (table_->item(i, 0)->data(kKeyRole).toString() == key) table_->selectRow(i);

    QString text = info ? QString::fromStdString(info->name) : QString();
    if (const auto& range = panel_.fitSettings().range)
        text += tr(", fitted from %1 to %2").arg(QString::number(range->first, 'g', 6), QString::number(range->second, 'g', 6));
    else text += tr(", fitted to every bin");
    if (failed > 0) text += tr("; %1 without a good fit").arg(failed);
    if (panel_.fitsStale()) text += tr(" (out of date: something changed since)");
    status_->setText(text);
}

QString FitTable::text(QChar separator) const {
    const auto quoted = [separator](QString s) {
        if (separator == ',' && (s.contains(',') || s.contains('"'))) s = '"' + s.replace('"', QStringLiteral("\"\"")) + '"';
        return s;
    };
    const auto number = [](double v) { return std::isfinite(v) ? QString::number(v, 'g', 17) : QString(); };
    QString out;
    QTextStream s(&out);
    const fv::FitModelInfo* info = fv::findFitModel(panel_.fitSettings().model);
    if (!info) return out;
    const fv::FitResult* any = nullptr;
    for (const ListedFit& f : panel_.fits())
        if (f.fit) any = &*f.fit;
    s << "# model " << QString::fromStdString(info->id) << ", statistic "
      << fv::fitStatisticName(panel_.fitSettings().statistic) << "\n";
    s << "source" << separator << "target" << separator << "total";
    for (const fv::FitParameterInfo& p : info->parameters)
        s << separator << QString::fromStdString(p.name) << separator << QString::fromStdString(p.name) << "_error";
    if (any)
        for (const auto& [name, value] : any->derived) s << separator << quoted(QString::fromStdString(name));
    s << separator << "statistic" << separator << "ndf" << separator << "low" << separator << "high" << separator << "note\n";
    for (const ListedFit& f : panel_.fits()) {
        s << quoted(f.source) << separator << quoted(f.target) << separator << f.total;
        for (std::size_t i = 0; i < info->parameters.size(); ++i)
            s << separator << (f.fit ? number(f.fit->values[i]) : QString()) << separator
              << (f.fit ? number(f.fit->errors[i]) : QString());
        if (any)
            for (std::size_t i = 0; i < any->derived.size(); ++i)
                s << separator << (f.fit && i < f.fit->derived.size() ? number(f.fit->derived[i].second) : QString());
        if (f.fit)
            s << separator << number(f.fit->statisticValue) << separator << f.fit->ndf << separator << number(f.fit->low)
              << separator << number(f.fit->high);
        else s << separator << separator << separator << separator;
        s << separator << quoted(f.fit && !f.fit->converged ? QStringLiteral("did not converge") : f.error) << "\n";
    }
    return out;
}

} // namespace fv::plugins::histogram
