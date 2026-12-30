#pragma once
// The Fit dialog (docs/DESIGN.md §7, "Histogram fitting"): opened from the
// Histogram panel's Fit… button, one per panel, not modal. It fits the
// panel's histogram as it changes, with one or more named fits, such as one
// for each peak. Of the one chosen: the model and statistic, the range
// (typed, picked with two clicks or dragged), each parameter's start value,
// bounds and whether it is fixed, its own plot with the residuals, and the
// results to copy or export. The panel keeps the settings and the result.

#include "fv/core/Fit.h"
#include "fv/core/Table.h"
#include "fv/core/io/TableWriter.h"
#include "fv/ui/FitWidgets.h"
#include "fv/ui/PlotRange.h"
#include "fv/ui/SeriesPlot.h"
#include "fv/ui/plugin/PluginHost.h"

#include <QColor>
#include <QDialog>
#include <QString>

#include <vector>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QToolButton;
class QwtPlotMarker;

namespace fv::ui {
class CurveList;
}

namespace fv::plugins::histogram {

class Panel;

/// `text` as a CSV field, quoted if it has to be; as it is with another separator.
/// Puts it on the clipboard as tab-separated text, under its notes.
void copyTable(const fv::io::TableEntry& table);
/// "D/ndf" (Poisson) or "χ²/ndf".
QString fitStatisticLabel(fv::FitStatistic statistic);
/// One line: the free parameters with errors, then the statistic per ndf.
QString fitSummary(const fv::FitResult& result);
/// The fitted curve as counts per bin of `binWidth`, sampled across
/// [low, high]; empty without a range.
fv::Series fitSeries(const fv::FitResult& result, const std::vector<double>& values, double low, double high,
                     double binWidth);
/// How a fit's curve is drawn over the counts.
fv::ui::PlotCurve fitCurve(fv::Series series, const QColor& colour, Qt::PenStyle pen = Qt::SolidLine);
/// A fit's name at the top of its curve.
struct FitLabel {
    QString name;
    QColor color;
    double x = 0.0, y = 0.0;
};
FitLabel fitLabel(const fv::ui::PlotCurve& curve, const QString& name);
/// Replaces those on a plot, which owns them.
void setFitLabels(QwtPlot& plot, std::vector<QwtPlotMarker*>& shown, const std::vector<FitLabel>& labels);
inline const QColor kCountColour(0, 220, 255);
inline const QColor kFitColour(255, 80, 80);
/// The expected count of the bin [a, b], as the fit computes it.
double fitExpected(const std::string& model, const std::vector<double>& values, double a, double b,
                   bool integrate);

class FitDialog : public QDialog {
    Q_OBJECT

public:
    explicit FitDialog(Panel& panel, QWidget* parent = nullptr);
    /// The results, and the bins with their models, for the export dialog;
    /// none without a result.
    std::vector<fv::ui::PluginHost::ExportItem> exports();

private:
    void syncControls();      ///< from the panel's fit settings
    void readControls();      ///< into the panel's fit settings
    void syncFits();          ///< the list
    void updateResults();     ///< result columns, text and curves
    void updatePlot();        ///< bins, start curve, fit, residuals
    void guess();
    void useResults();
    void clearParameters();
    void rangeFromLevels();
    void copy();
    std::shared_ptr<fv::MemoryTable> resultsTable() const;   ///< null without a result
    std::shared_ptr<fv::MemoryTable> binsTable() const;
    fv::Metadata notes() const;
    void openExport();

    Panel& panel_;
    bool syncing_ = false;

    fv::ui::CurveList* list_ = nullptr;
    QToolButton* remove_ = nullptr;
    std::vector<QwtPlotMarker*> labels_;

    QComboBox* model_ = nullptr;
    QComboBox* statistic_ = nullptr;
    QCheckBox* integrate_ = nullptr;
    QCheckBox* autoRefit_ = nullptr;
    QCheckBox* log_ = nullptr;
    QLineEdit* low_ = nullptr;
    QLineEdit* high_ = nullptr;
    QToolButton* pick_ = nullptr;
    fv::ui::FitParameterTable* table_ = nullptr;
    QPlainTextEdit* results_ = nullptr;
    QLabel* status_ = nullptr;

    fv::ui::SeriesPlot* plot_ = nullptr;
    fv::ui::ResidualPlot* residualPlot_ = nullptr;
    fv::ui::RangeOverlay* overlay_ = nullptr;
};

} // namespace fv::plugins::histogram
