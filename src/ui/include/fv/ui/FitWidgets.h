#pragma once
// What the windows that fit functions share (docs/DESIGN.md §12, "Fitting y
// against x"): the table of a function's parameters, the plot of residuals
// below the data's, and how results are written.

#include "fv/core/Fit.h"
#include "fv/ui/SeriesPlot.h"
#include "fv/ui/export.h"

#include <QString>
#include <QTableWidget>
#include <qwt_scale_map.h>

#include <functional>
#include <limits>
#include <map>
#include <optional>
#include <string>
#include <vector>

class QLineEdit;

namespace fv::ui {

/// "4.123 ± 0.031": the value to the error's second significant figure.
FV_UI_EXPORT QString fitValueText(double value, double error);
/// A number typed in, always with a decimal point; none if it is not one.
FV_UI_EXPORT std::optional<double> parseFitNumber(const QString& text);
/// Lets only such numbers be typed in, from `least` up.
FV_UI_EXPORT void takeNumbersOnly(QLineEdit* edit, double least = -std::numeric_limits<double>::infinity());
/// As such a number: empty if it is not finite.
FV_UI_EXPORT QString fitNumberText(double value);

/// The parameters of a function: start value, whether it is fixed, bounds,
/// and the fit's result and error.
class FV_UI_EXPORT FitParameterTable : public QTableWidget {
    Q_OBJECT

public:
    struct Parameter {
        std::string name;
        std::string label;
        std::string description;
        std::optional<double> lower;   ///< the function's own bounds
        std::optional<double> upper;
        friend bool operator==(const Parameter&, const Parameter&) = default;
    };
    using Specs = std::map<std::string, fv::FitParameterSpec>;   ///< by parameter name
    enum Column { Name, Start, Fixed, Lower, Upper, Value, Error, Columns };

    explicit FitParameterTable(QWidget* parent = nullptr);

    /// The rows; what is typed in them stays if they are the same as before.
    void setParameters(std::vector<Parameter> parameters);
    void setSpecs(const Specs& specs);
    /// Of the parameters that something is set for. A bound or a start value
    /// that is not a number counts as empty.
    Specs specs() const;
    /// Fills in start values, by row; not of fixed parameters unless `fixedToo`.
    void setStarts(const std::vector<double>& values, bool fixedToo);
    /// The result columns, by row; empty vectors clear them.
    void setResults(const std::vector<double>& values, const std::vector<double>& errors, const std::vector<bool>& fixed);

    /// The value to hold a parameter at when it is fixed without a start
    /// value, by row; not finite: it cannot be fixed.
    std::function<double(std::size_t row)> valueToFix;

signals:
    /// The user changed something in it. The setters do not emit it.
    void edited();

private:
    void changed(QTableWidgetItem* item);

    std::vector<Parameter> parameters_;
};

/// Residuals against the same x axis as the plot of the data above it, which
/// it follows. It has its own vertical navigation: the wheel or a right-drag
/// zooms, a left-drag scrolls, a double-click goes back to the automatic
/// scale, symmetric about 0.
class FV_UI_EXPORT ResidualPlot : public SeriesPlot {
    Q_OBJECT

public:
    explicit ResidualPlot(SeriesPlot* above, QWidget* parent = nullptr);

    /// `least`: the automatic scale goes at least this far each way.
    /// Scaled to the curves with `scalesAxes`, or to all if none has it.
    /// `lines`: shows dotted lines at ±2, for residuals in units of their error.
    void setResiduals(std::vector<PlotCurve> curves, double least, bool lines);
    /// Across, the plot above's: that one leaves room at its ends for the
    /// labels of its axis, which this one does not show.
    QwtScaleMap canvasMap(QwtAxisId axis) const override;
    /// Takes over the x axis above; for when its curves have changed.
    void follow();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void setRange(double low, double high);   // by the user
    void setAutomatic();

    SeriesPlot* above_;
    QWidget* canvas_;   // its own; asking the plot is not safe while it is destroyed
    std::vector<QwtPlotItem*> lines_;
    double limit_ = 1.0;
    bool zoomed_ = false;
    Qt::MouseButton button_ = Qt::NoButton;   // dragging with it
    double press_ = 0.0;                      // pixel y where the drag began
    double low_ = 0.0, high_ = 0.0;           // the range when it began
    QwtScaleMap map_;                         // the y map when it began
};

} // namespace fv::ui
