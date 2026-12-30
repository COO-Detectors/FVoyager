#pragma once
// The Fit window of the Plot panel (docs/DESIGN.md §12, "Fitting y against
// x"): one per panel, not modal. It shows one of the panel's curves with the
// models fitted to it over one another, their residuals, and for the one
// chosen the function, the range, the parameters and the results. The panel
// keeps the fits, with the curve they are of.

#include "fv/ui/SeriesPlot.h"
#include "fv/ui/plugin/PluginHost.h"
#include "fv/ui/plugin/PluginSettings.h"

#include <QDialog>
#include <QString>

#include <functional>
#include <map>
#include <optional>
#include <utility>
#include <vector>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QToolButton;

namespace fv::ui {
class CurveList;
class ExpressionEdit;
class FitParameterTable;
class LatestTask;
class RangeOverlay;
class ResidualPlot;
}

namespace fv::plugins::plot {

class Panel;
struct Entry;
struct Fit;
struct FitSettings;

class FitDialog : public QDialog {
    Q_OBJECT

public:
    FitDialog(Panel& panel, fv::ui::PluginSettings store, QWidget* parent = nullptr);
    /// The results of the curve's fits, and the points of the chosen one, for
    /// the export dialog; none without a result.
    std::vector<fv::ui::PluginHost::ExportItem> exports();

    /// Shows this curve of the panel's, with a first fit to set up if it has
    /// none, and chooses this fit of it if there is one.
    void showCurve(int key, int fit = -1);
    int curve() const { return curve_; }
    int fit() const { return fit_; }   ///< the chosen one; -1: none

protected:
    /// Ctrl+click on a point of the plot leaves it out, or takes it in again.
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    const Entry* entry() const;
    const Fit* current() const;
    void sync();            ///< everything, from the panel
    void syncCurves();
    void syncFits();
    void syncFunction();
    void showResults();
    void updatePlots();
    void updateStart();     ///< the curve at the start values, in the background
    void chooseFit(int key);
    void modelChosen();
    void formulaEdited();
    void change(FitSettings settings);
    /// Changes the chosen fit's settings, if there is one.
    void edit(const std::function<void(FitSettings&)>& changes);
    void readRange();
    void saveFormula();
    void forgetFormula();
    void storeFormulas();
    QString text(QChar separator) const;
    std::shared_ptr<fv::MemoryTable> resultsTable() const;
    std::shared_ptr<fv::MemoryTable> pointsTable() const;

    Panel& panel_;
    fv::ui::PluginSettings store_;
    int curve_ = -1;
    int fit_ = -1;
    bool syncing_ = false;
    QString formulaError_;            // of what is typed; the fit then still has the last good one
    std::map<QString, QString> saved_;   // formulas by name

    // At the start values of the chosen fit, and the values themselves.
    fv::Series startLine_;
    std::vector<double> guess_;       // as if none were given but the fixed ones
    QString startError_;
    fv::ui::LatestTask* starter_ = nullptr;
    qsizetype hovered_ = -1;          // the point of the curve under the mouse

    QComboBox* curves_ = nullptr;
    fv::ui::CurveList* list_ = nullptr;
    QToolButton* remove_ = nullptr;
    QToolButton* color_ = nullptr;
    QComboBox* model_ = nullptr;
    QToolButton* save_ = nullptr;
    QToolButton* forget_ = nullptr;
    fv::ui::ExpressionEdit* formula_ = nullptr;
    QCheckBox* robust_ = nullptr;
    QCheckBox* autoRefit_ = nullptr;
    QLineEdit* low_ = nullptr;
    QLineEdit* high_ = nullptr;
    QToolButton* pick_ = nullptr;
    QToolButton* includeAll_ = nullptr;
    QCheckBox* logX_ = nullptr;
    QCheckBox* logY_ = nullptr;
    fv::ui::FitParameterTable* table_ = nullptr;
    QToolButton* guessButton_ = nullptr;
    QToolButton* use_ = nullptr;
    QToolButton* reset_ = nullptr;
    QPlainTextEdit* results_ = nullptr;
    QLabel* status_ = nullptr;
    QPushButton* run_ = nullptr;
    QPushButton* copy_ = nullptr;
    QPushButton* export_ = nullptr;
    fv::ui::SeriesPlot* plot_ = nullptr;
    fv::ui::ResidualPlot* residuals_ = nullptr;
    fv::ui::RangeOverlay* overlay_ = nullptr;
};

/// The model's name: a ready-made one's, or the formula.
QString modelName(const std::string& model);
/// The name of the function drawn: the result's, else the one to be fitted.
QString fitName(const Fit& fit);
/// "a = 1.20 ± 0.03, b = …; χ²/ndf = 1.1", or the scatter where the points
/// have no errors.
QString fitSummary(const Fit& fit);

} // namespace fv::plugins::plot
