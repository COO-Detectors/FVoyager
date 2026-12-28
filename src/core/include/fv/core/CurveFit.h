#pragma once
// Fitting a function y(x) to measured points (docs/DESIGN.md §12, "Fitting y
// against x"): table columns, profiles, photon transfer curves. The function
// is a formula: a ready-made model's, one typed in, or a plugin's. No GUI.

#include "fv/core/Fit.h"
#include "fv/core/Series.h"
#include "fv/core/export.h"

#include <cstddef>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace fv {

struct FV_CORE_EXPORT CurveParameter {
    std::string name;          ///< as in the formula, e.g. "sigma"
    std::string label;         ///< e.g. "σ"
    std::string description;   ///< for tooltips
    std::optional<double> lower;   ///< the model's own bounds, used unless others are given
    std::optional<double> upper;
};

/// A function to fit.
struct FV_CORE_EXPORT CurveModel {
    std::string id;            ///< e.g. "line"; empty for a formula typed in
    std::string name;          ///< e.g. "Straight line"
    std::string description;
    /// In `x` and the parameters (Formula.h), e.g. "a + b*x".
    std::string formula;
    std::vector<CurveParameter> parameters;   ///< every name in the formula but x

    using Values = std::map<std::string, double>;
    /// Start values worth trying, by parameter, for these points (finite, in
    /// no order). Only for parameters the formula is not linear in: the
    /// others follow from them. The best one is used. Unset: 1 for each.
    std::function<std::vector<Values>(const std::vector<double>& x, const std::vector<double>& y)> starts;
    /// Values that follow from the parameters', e.g. {"FWHM", …}; always the
    /// same ones in the same order. Unset: none.
    std::function<std::vector<std::pair<std::string, double>>(const Values&)> derived;
};

/// The ready-made models, in menu order.
FV_CORE_EXPORT const std::vector<CurveModel>& curveModels();
/// The ready-made model with this id, else `text` as a formula. Throws
/// math::MathError if it is neither.
FV_CORE_EXPORT CurveModel curveModel(std::string_view text);

struct CurveFitOptions {
    /// Only points with x in [low, high]; every one if high is not above low.
    double low = 0.0;
    double high = 0.0;
    /// By name. Parameters without a value are guessed.
    std::map<std::string, FitParameterSpec> parameters;
    /// Let points far from the curve count for less.
    bool robust = false;
    /// 0: only finds the start values, which are then the result's values;
    /// their errors are not known.
    int maxIterations = 200;
};

struct FV_CORE_EXPORT CurveFitResult {
    struct Derived {
        std::string name;
        double value = 0.0;
        double error = 0.0;   ///< from the covariance; NaN if not known
    };
    CurveModel model;
    std::vector<double> start;         ///< the values the fit started from
    std::vector<double> values;        ///< per parameter of the model
    std::vector<double> errors;        ///< 1σ; 0 for fixed ones, NaN if the points do not determine it
    std::vector<double> covariance;    ///< parameters², row-major; NaN likewise
    std::vector<bool> fixed;
    /// Whether the points had errors. If not, those of the parameters come
    /// from the points' scatter about the curve, which takes the model to be
    /// right: then χ² says nothing.
    bool errorsKnown = false;
    double chiSquare = 0.0;            ///< Σ (distance / error)²; NaN unless errorsKnown
    double scatter = 0.0;              ///< the points' standard deviation about the curve, in y's unit
    int ndf = 0;                       ///< points − free parameters
    std::size_t points = 0;            ///< fitted: in range, finite, not excluded
    double low = 0.0, high = 0.0;      ///< x of the first and last of them
    int iterations = 0;
    bool converged = false;
    std::string message;               ///< why it did not converge, or what the points do not determine
    std::vector<Derived> derived;

    double value(const std::string& name) const;   ///< NaN if there is none
    double error(const std::string& name) const;
};

/// Fits the model to the series' points by least squares, each weighted by
/// its errors: those of y, with those of x turned into y's by the curve's
/// slope there. Throws InvalidInput if it cannot be tried: too few points,
/// an unknown parameter, bad bounds, errors that are not above 0. A fit that
/// does not converge still returns, saying so.
FV_CORE_EXPORT CurveFitResult fitCurve(const Series& series, const CurveModel& model,
                                       const CurveFitOptions& options = {});

/// How far the points a fit used are from its curve.
struct FV_CORE_EXPORT CurveResiduals {
    std::vector<std::size_t> point;    ///< which of the series' points
    std::vector<double> model;         ///< the curve there
    /// y − model, in units of the point's error if the fit knew them.
    std::vector<double> residual;
};
FV_CORE_EXPORT CurveResiduals curveResiduals(const Series& series, const CurveFitResult& fit);

/// The model at each x, for drawing.
FV_CORE_EXPORT std::vector<double> curveValues(const CurveModel& model, const std::vector<double>& values,
                                               const std::vector<double>& x);

} // namespace fv
