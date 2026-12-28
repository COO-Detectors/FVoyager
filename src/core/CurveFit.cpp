#include "fv/core/CurveFit.h"

#include "fv/core/Error.h"
#include "fv/core/Formula.h"

#include <ceres/ceres.h>

#include <Eigen/Dense>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

namespace fv {

namespace {

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
constexpr std::size_t kNone = static_cast<std::size_t>(-1);
constexpr double kTiny = 1e-300;
/// Points further off than this many errors count for less in a robust fit.
constexpr double kRobustFrom = 2.0;
/// Start values are compared on about this many of the points.
constexpr std::size_t kStartPoints = 5000;

// --- Models -------------------------------------------------------------------

struct Extent {
    double low = 0.0, high = 0.0;
    double span() const { return high > low ? high - low : std::max(std::abs(high), 1.0); }
};

Extent extent(const std::vector<double>& v) {
    const auto [lo, hi] = std::minmax_element(v.begin(), v.end());
    return {*lo, *hi};
}

double median(std::vector<double> v) {
    const auto mid = v.begin() + static_cast<std::ptrdiff_t>(v.size() / 2);
    std::nth_element(v.begin(), mid, v.end());
    return *mid;
}

/// A peak or a dip: its centre where y is furthest from its median either
/// way, for a range of widths.
std::vector<CurveModel::Values> peakStarts(const char* centre, const char* width, const std::vector<double>& x,
                                           const std::vector<double>& y) {
    const auto [lo, hi] = std::minmax_element(y.begin(), y.end());
    std::vector<CurveModel::Values> out;
    for (const auto at : {hi, lo})
        for (const double part : {0.003, 0.01, 0.03, 0.1, 0.3})
            out.push_back({{centre, x[static_cast<std::size_t>(at - y.begin())]}, {width, part * extent(x).span()}});
    return out;
}

std::vector<CurveModel> makeModels() {
    const auto free = [](const char* name, const char* label, const char* description) {
        return CurveParameter{name, label, description, std::nullopt, std::nullopt};
    };
    const auto positive = [](const char* name, const char* label, const char* description) {
        return CurveParameter{name, label, description, kTiny, std::nullopt};
    };
    const auto fwhm = [](const char* width, double factor) {
        return [width, factor](const CurveModel::Values& v) {
            return std::vector<std::pair<std::string, double>>{{"FWHM", factor * v.at(width)}};
        };
    };
    const double sigmas = 2.0 * std::sqrt(2.0 * std::numbers::ln2);

    std::vector<CurveModel> m;
    m.push_back({"line", "Straight line", "A constant and a slope", "a + b*x",
                 {free("a", "a", "Value at x = 0"), free("b", "b", "Slope")}, {}, {}});
    m.push_back({"quadratic", "Quadratic", "A polynomial of degree 2", "a + b*x + c*x**2",
                 {free("a", "a", "Value at x = 0"), free("b", "b", "Slope at x = 0"), free("c", "c", "Curvature / 2")},
                 {}, {}});
    m.push_back({"cubic", "Cubic", "A polynomial of degree 3", "a + b*x + c*x**2 + d*x**3",
                 {free("a", "a", "Value at x = 0"), free("b", "b", "Slope at x = 0"), free("c", "c", "Of x²"),
                  free("d", "d", "Of x³")},
                 {}, {}});
    m.push_back({"exponential", "Exponential", "Decay (τ > 0) or growth (τ < 0) from or to a level", "a*exp(-x/tau) + b",
                 {free("a", "a", "Height above the level at x = 0"), free("tau", "τ", "x over which it falls by e"),
                  free("b", "b", "The level")},
                 [](const std::vector<double>& x, const std::vector<double>&) {
                     std::vector<CurveModel::Values> out;
                     for (const double part : {0.03, 0.1, 0.3, 1.0, 3.0})
                         for (const double sign : {1.0, -1.0}) out.push_back({{"tau", sign * part * extent(x).span()}});
                     return out;
                 },
                 {}});
    m.push_back({"power", "Power law", "A straight line on logarithmic axes; x above 0", "a*x**n",
                 {free("a", "a", "Value at x = 1"), free("n", "n", "The power")},
                 [](const std::vector<double>&, const std::vector<double>&) {
                     std::vector<CurveModel::Values> out;
                     for (const double n : {-3.0, -2.0, -1.0, -0.5, 0.5, 1.0, 2.0, 3.0}) out.push_back({{"n", n}});
                     return out;
                 },
                 {}});
    m.push_back({"gauss", "Gaussian on a background", "A peak or a dip", "a*exp(-0.5*((x - mu)/sigma)**2) + b",
                 {free("a", "a", "Height above the background"), free("mu", "μ", "Centre"),
                  positive("sigma", "σ", "Standard deviation"), free("b", "b", "The background")},
                 [](const std::vector<double>& x, const std::vector<double>& y) { return peakStarts("mu", "sigma", x, y); },
                 fwhm("sigma", sigmas)});
    m.push_back({"lorentz", "Lorentzian on a background", "A peak or a dip with wide wings",
                 "a/(1 + ((x - x0)/gamma)**2) + b",
                 {free("a", "a", "Height above the background"), free("x0", "x₀", "Centre"),
                  positive("gamma", "γ", "Half width at half maximum"), free("b", "b", "The background")},
                 [](const std::vector<double>& x, const std::vector<double>& y) { return peakStarts("x0", "gamma", x, y); },
                 fwhm("gamma", 2.0)});
    m.push_back({"edge", "Blurred edge", "A step blurred by a Gaussian, e.g. the image of a knife edge",
                 "a*erf((x - mu)/(sqrt(2)*sigma))/2 + b",
                 {free("a", "a", "Height of the step"), free("mu", "μ", "Where it is"),
                  positive("sigma", "σ", "Standard deviation of the blur"), free("b", "b", "Value half way up")},
                 [](const std::vector<double>& x, const std::vector<double>&) {
                     const Extent e = extent(x);
                     std::vector<CurveModel::Values> out;
                     for (int k = 1; k < 20; ++k)
                         for (const double part : {0.01, 0.05, 0.2})
                             out.push_back({{"mu", e.low + 0.05 * k * e.span()}, {"sigma", part * e.span()}});
                     return out;
                 },
                 fwhm("sigma", sigmas)});
    return m;
}

// --- The points and the function at them --------------------------------------

/// One series' points, and the model's formula with where each of its names
/// comes from. A joint fit of several series would hold one for each, over
/// the same parameters.
struct Part {
    std::vector<double> x, y, sigmaY, sigmaX;   // sigmaX: empty if not known
    math::Formula formula;
    std::vector<std::size_t> source;   // per name in the formula: the parameter, or kNone for x
    mutable std::vector<double> slots;
    double step = 0.0;                 // in x, for the slope

    Part(const CurveModel& model) : formula(model.formula) {
        for (const std::string& name : formula.names()) {
            std::size_t from = kNone;
            for (std::size_t i = 0; i < model.parameters.size(); ++i)
                if (name != "x" && model.parameters[i].name == name) from = i;
            if (from == kNone && name != "x")
                throw InvalidInput("fit: the model has no parameter \"" + name + "\" of its formula");
            source.push_back(from);
        }
        slots.resize(source.size());
    }

    double value(const double* p, double at) {
        for (std::size_t i = 0; i < source.size(); ++i) slots[i] = source[i] == kNone ? at : p[source[i]];
        return formula(slots.data());
    }
    /// The error of point i as one of y.
    double error(const double* p, std::size_t i, double here) {
        if (sigmaX.empty() || sigmaX[i] == 0.0) return sigmaY[i];
        double up = value(p, x[i] + step), down = value(p, x[i] - step), width = 2.0 * step;
        if (!std::isfinite(up)) up = here, width = step;       // the end of where it is defined
        if (!std::isfinite(down)) down = here, width = step;
        return std::hypot(sigmaY[i], (up - down) / width * sigmaX[i]);
    }
    /// (y − model) / error at every point; false if one is not finite.
    bool residuals(const double* p, double* out) {
        for (std::size_t i = 0; i < x.size(); ++i) {
            const double here = value(p, x[i]);
            out[i] = (y[i] - here) / error(p, i, here);
            if (!std::isfinite(out[i])) return false;
        }
        return true;
    }
};

struct Bound {
    double lower = -std::numeric_limits<double>::infinity();
    double upper = std::numeric_limits<double>::infinity();
    bool holds(double v) const { return v > lower && v < upper; }
    /// `v`, or a value inside if it is not.
    double inside(double v) const {
        if (holds(v)) return v;
        if (std::isfinite(lower) && std::isfinite(upper)) return 0.5 * (lower + upper);
        if (v <= lower) return lower + std::max(1e-6, std::abs(lower) * 1e-3);
        return upper - std::max(1e-6, std::abs(upper) * 1e-3);
    }
};

/// How far each residual is from the curve, for a robust fit (soft L1):
/// nearly r² within `from`, growing as |r| beyond.
double softened(double r, double from) {
    const double s = r * r / (from * from);
    return s < 1e-12 ? r : std::copysign(from * std::sqrt(2.0 * (std::sqrt(1.0 + s) - 1.0)), r);
}

/// The parameters are fitted in units of `scale`, each about the change that
/// matters, as Ceres' tolerances and the steps of the derivatives need.
class Cost final : public ceres::CostFunction {
public:
    Cost(Part& part, std::vector<double> scale, std::vector<Bound> bounds, double robustFrom)
        : part_(part), scale_(std::move(scale)), bounds_(std::move(bounds)), from_(robustFrom) {
        set_num_residuals(static_cast<int>(part.x.size()));
        mutable_parameter_block_sizes()->push_back(static_cast<int>(scale_.size()));
    }

    bool Evaluate(double const* const* q, double* residuals, double** jacobians) const override {
        const std::size_t np = scale_.size(), n = part_.x.size();
        std::vector<double> p(np);
        for (std::size_t j = 0; j < np; ++j) p[j] = q[0][j] * scale_[j];
        if (!at(p, residuals)) return false;
        if (!jacobians || !jacobians[0]) return true;
        std::vector<double> up(n), down(n);
        for (std::size_t j = 0; j < np; ++j) {
            // Central differences; one-sided at a bound or the edge of where
            // the function is defined.
            const double h = std::max(6e-6, 1e-8 * std::abs(q[0][j])) * scale_[j], centre = p[j];
            double high = centre + h, low = centre - h;
            p[j] = high;
            if (!bounds_[j].holds(high) || !at(p, up.data())) std::copy_n(residuals, n, up.data()), high = centre;
            p[j] = low;
            if (!bounds_[j].holds(low) || !at(p, down.data())) std::copy_n(residuals, n, down.data()), low = centre;
            p[j] = centre;
            if (!(high > low)) return false;
            for (std::size_t i = 0; i < n; ++i) jacobians[0][i * np + j] = (up[i] - down[i]) / (high - low) * scale_[j];
        }
        return true;
    }

private:
    bool at(const std::vector<double>& p, double* out) const {
        if (!part_.residuals(p.data(), out)) return false;
        if (from_ > 0.0)
            for (std::size_t i = 0; i < part_.x.size(); ++i) out[i] = softened(out[i], from_);
        return true;
    }

    Part& part_;
    std::vector<double> scale_;
    std::vector<Bound> bounds_;
    double from_;
};

// --- Start values --------------------------------------------------------------

std::vector<double> valuesOf(Part& part, const std::vector<double>& p) {
    std::vector<double> v(part.x.size());
    for (std::size_t i = 0; i < v.size(); ++i) v[i] = part.value(p.data(), part.x[i]);
    return v;
}

/// Which of `wanted` the model is linear in, all of them together: no
/// product of two, e.g. a and c of a*exp(-x/b) + c. `about` is where it is
/// tried.
std::vector<std::size_t> linearIn(Part& part, const std::vector<double>& about, const std::vector<std::size_t>& wanted) {
    const std::vector<double> base = valuesOf(part, about);
    const auto moved = [&](std::initializer_list<std::size_t> which) {
        std::vector<double> p = about;
        for (const std::size_t j : which) p[j] += 1.0;
        return valuesOf(part, p);
    };
    std::vector<std::size_t> linear;
    std::map<std::size_t, std::vector<double>> once;
    for (const std::size_t j : wanted) {
        once[j] = moved({j});
        bool ok = true;
        std::vector<std::size_t> with = linear;
        with.push_back(j);
        for (const std::size_t k : with) {
            const std::vector<double> both = moved({j, k});
            for (std::size_t i = 0; ok && i < base.size(); ++i) {
                const double second = both[i] - once[j][i] - once[k][i] + base[i];
                const double size = std::abs(both[i]) + std::abs(once[j][i]) + std::abs(once[k][i]) + std::abs(base[i]);
                ok = std::isfinite(second) && std::abs(second) <= 1e-12 * size;
            }
            if (!ok) break;
        }
        if (ok) linear.push_back(j);
    }
    return linear;
}

/// Sets the parameters `linear` to their best values for the others'.
void solveLinear(Part& part, std::vector<double>& p, const std::vector<std::size_t>& linear, const std::vector<Bound>& bounds) {
    if (linear.empty()) return;
    for (const std::size_t j : linear) p[j] = 0.0;
    const std::vector<double> base = valuesOf(part, p);
    const auto n = static_cast<Eigen::Index>(base.size()), m = static_cast<Eigen::Index>(linear.size());
    Eigen::MatrixXd a(n, m);
    Eigen::VectorXd b(n);
    for (Eigen::Index i = 0; i < n; ++i) {
        const auto k = static_cast<std::size_t>(i);
        // A point known only by its x has no weight here yet.
        const double sigma = part.sigmaY[k] > 0.0 ? part.sigmaY[k] : 1.0;
        b(i) = (part.y[k] - base[k]) / sigma;
    }
    for (Eigen::Index c = 0; c < m; ++c) {
        std::vector<double> q = p;
        q[linear[static_cast<std::size_t>(c)]] = 1.0;
        const std::vector<double> v = valuesOf(part, q);
        for (Eigen::Index i = 0; i < n; ++i) {
            const auto k = static_cast<std::size_t>(i);
            a(i, c) = (v[k] - base[k]) / (part.sigmaY[k] > 0.0 ? part.sigmaY[k] : 1.0);
        }
    }
    if (!a.allFinite() || !b.allFinite()) return;
    const Eigen::VectorXd size = a.colwise().norm().transpose().cwiseMax(kTiny);
    const Eigen::VectorXd found = (a * size.cwiseInverse().asDiagonal()).colPivHouseholderQr().solve(b);
    for (Eigen::Index c = 0; c < m; ++c) {
        const std::size_t j = linear[static_cast<std::size_t>(c)];
        p[j] = bounds[j].inside(found(c) / size(c));
    }
}

/// For each parameter, a change of it that moves the curve by a part of the
/// points' range, however large the parameter itself is.
double naturalScale(Part& part, const std::vector<double>& at, std::size_t j, double range) {
    const std::vector<double> base = valuesOf(part, at);
    double h = 1.0;
    std::vector<double> p = at;
    double last = 0.0;
    for (int tries = 0; tries < 300; ++tries) {
        p[j] = at[j] + h;
        const std::vector<double> v = valuesOf(part, p);
        double change = 0.0;
        for (std::size_t i = 0; i < v.size(); ++i) change = std::max(change, std::abs(v[i] - base[i]) / range);
        if (std::isfinite(change) && change >= 1e-2 && change <= 1.0) return h;
        const double next = std::isfinite(change) && change < 1e-2 ? 10.0 : 0.1;
        if (last != 0.0 && next != last) return h;   // it jumps from too little to too much
        last = next;
        h *= next;
        if (h > 1e150 || h < 1e-150) break;
    }
    return std::max(std::abs(at[j]), 1.0);   // it changes nothing
}

} // namespace

const std::vector<CurveModel>& curveModels() {
    static const std::vector<CurveModel> models = makeModels();
    return models;
}

CurveModel curveModel(std::string_view text) {
    for (const CurveModel& m : curveModels())
        if (m.id == text) return m;
    CurveModel model;
    model.name = model.formula = std::string(text);
    const math::Formula formula(text);
    for (const std::string& name : formula.names())
        if (name != "x") model.parameters.push_back({name, name, {}, std::nullopt, std::nullopt});
    return model;
}

double CurveFitResult::value(const std::string& name) const {
    for (std::size_t i = 0; i < model.parameters.size(); ++i)
        if (model.parameters[i].name == name) return values[i];
    return kNaN;
}

double CurveFitResult::error(const std::string& name) const {
    for (std::size_t i = 0; i < model.parameters.size(); ++i)
        if (model.parameters[i].name == name) return errors[i];
    return kNaN;
}

std::vector<double> curveValues(const CurveModel& model, const std::vector<double>& values, const std::vector<double>& x) {
    if (values.size() != model.parameters.size())
        throw std::invalid_argument("fit: wrong number of values for \"" + model.name + "\"");
    Part part(model);
    part.x = x;
    return valuesOf(part, values);
}

CurveResiduals curveResiduals(const Series& series, const CurveFitResult& fit) {
    Part part(fit.model);
    CurveResiduals out;
    const bool knownX = fit.errorsKnown && !series.xError.empty();
    for (std::size_t i = 0; i < series.size(); ++i) {
        const double x = series.at(i), y = series.values[i];
        if (!std::isfinite(x) || !std::isfinite(y) || x < fit.low || x > fit.high) continue;
        if (!series.excluded.empty() && series.excluded[i]) continue;
        out.point.push_back(i);
        part.x.push_back(x);
        part.y.push_back(y);
        part.sigmaY.push_back(fit.errorsKnown ? series.error[i] : 1.0);
        if (knownX) part.sigmaX.push_back(series.xError[i]);
    }
    part.step = 1e-5 * (part.x.empty() ? 1.0 : extent(part.x).span());
    for (std::size_t i = 0; i < part.x.size(); ++i) {
        const double here = part.value(fit.values.data(), part.x[i]);
        out.model.push_back(here);
        out.residual.push_back((part.y[i] - here) / part.error(fit.values.data(), i, here));
    }
    return out;
}

CurveFitResult fitCurve(const Series& series, const CurveModel& model, const CurveFitOptions& options) {
    series.check();
    const std::size_t np = model.parameters.size();
    if (np == 0) throw InvalidInput("fit: the formula has nothing to fit: every name in it but x is a parameter");
    for (const auto& [name, spec] : options.parameters) {
        if (std::none_of(model.parameters.begin(), model.parameters.end(), [&](const CurveParameter& p) { return p.name == name; }))
            throw InvalidInput("fit: " + model.name + " has no parameter \"" + name + "\"");
        if (spec.value && !std::isfinite(*spec.value)) throw InvalidInput("fit: the value of \"" + name + "\" is not finite");
        if (spec.fixed && !spec.value) throw InvalidInput("fit: fixed \"" + name + "\" needs a value");
    }

    // The points.
    Part part(model);
    const bool some = options.high > options.low;
    const bool knownX = !series.xError.empty();
    CurveFitResult result;
    result.model = model;
    result.errorsKnown = !series.error.empty();
    if (knownX && !result.errorsKnown) throw InvalidInput("fit: errors of x need errors of y as well");
    for (std::size_t i = 0; i < series.size(); ++i) {
        const double x = series.at(i), y = series.values[i];
        if (!std::isfinite(x) || !std::isfinite(y)) continue;
        if (some && (x < options.low || x > options.high)) continue;
        if (!series.excluded.empty() && series.excluded[i]) continue;
        const double ey = result.errorsKnown ? series.error[i] : 1.0, ex = knownX ? series.xError[i] : 0.0;
        if (!(ey >= 0.0) || !(ex >= 0.0) || !(ey + ex > 0.0) || !std::isfinite(ey + ex))
            throw InvalidInput("fit: the errors of point " + std::to_string(i + 1) + " are not above 0");
        part.x.push_back(x);
        part.y.push_back(y);
        part.sigmaY.push_back(ey);
        if (knownX) part.sigmaX.push_back(ex);
    }
    std::size_t freeCount = 0;
    std::vector<Bound> bounds(np);
    result.fixed.assign(np, false);
    result.start.assign(np, 1.0);
    std::vector<std::size_t> unset;
    for (std::size_t j = 0; j < np; ++j) {
        const CurveParameter& p = model.parameters[j];
        const auto it = options.parameters.find(p.name);
        const FitParameterSpec spec = it == options.parameters.end() ? FitParameterSpec{} : it->second;
        if (const std::optional<double> v = spec.lower ? spec.lower : p.lower) bounds[j].lower = *v;
        if (const std::optional<double> v = spec.upper ? spec.upper : p.upper) bounds[j].upper = *v;
        if (!(bounds[j].lower < bounds[j].upper)) throw InvalidInput("fit: the bounds of \"" + p.name + "\" are empty");
        result.fixed[j] = spec.fixed;
        if (!spec.fixed) ++freeCount;
        if (spec.value) result.start[j] = spec.fixed ? *spec.value : bounds[j].inside(*spec.value);
        else result.start[j] = bounds[j].inside(1.0), unset.push_back(j);
    }
    result.points = part.x.size();
    if (part.x.empty()) throw InvalidInput("fit: no points to fit" + std::string(some ? " in the range" : ""));
    if (part.x.size() < freeCount)
        throw InvalidInput("fit: " + std::to_string(freeCount) + " parameters need at least as many points; there are " +
                           std::to_string(part.x.size()));
    const Extent across = extent(part.x), up = extent(part.y);
    result.low = across.low;
    result.high = across.high;
    result.ndf = static_cast<int>(part.x.size() - freeCount);
    part.step = 1e-5 * across.span();
    const double range = up.span();
    if (!result.errorsKnown) std::fill(part.sigmaY.begin(), part.sigmaY.end(), range);   // the same for all: any will do

    // Start values: the best of the model's suggestions, with the parameters
    // it is linear in solved for.
    std::vector<double> scratch(part.x.size());
    const auto cost = [&](Part& of, const std::vector<double>& p) {
        if (!of.residuals(p.data(), scratch.data())) return std::numeric_limits<double>::infinity();
        std::fill(scratch.begin() + static_cast<std::ptrdiff_t>(of.x.size()), scratch.end(), 0.0);
        double sum = 0.0;
        for (const double r : scratch) sum += options.robust ? std::abs(r) : r * r;
        return sum;
    };
    if (!unset.empty()) {
        std::vector<CurveModel::Values> tries;
        if (model.starts) tries = model.starts(part.x, part.y);
        if (tries.empty()) tries.emplace_back();
        Part sample(model);
        sample.step = part.step;
        const std::size_t every = std::max<std::size_t>(1, part.x.size() / kStartPoints);
        for (std::size_t i = 0; i < part.x.size(); i += every) {
            sample.x.push_back(part.x[i]);
            sample.y.push_back(part.y[i]);
            sample.sigmaY.push_back(part.sigmaY[i]);
            if (knownX) sample.sigmaX.push_back(part.sigmaX[i]);
        }
        std::vector<double> best = result.start;
        double lowest = std::numeric_limits<double>::infinity();
        for (const CurveModel::Values& suggestion : tries) {
            std::vector<double> p = result.start;
            for (const std::size_t j : unset)
                if (const auto it = suggestion.find(model.parameters[j].name); it != suggestion.end())
                    p[j] = bounds[j].inside(it->second);
            solveLinear(sample, p, linearIn(sample, p, unset), bounds);
            if (const double c = cost(sample, p); c < lowest) {
                lowest = c;
                best = p;
            }
        }
        result.start = best;
    }
    if (!std::isfinite(cost(part, result.start)))
        throw InvalidInput("fit: the function has no finite value at some of the points for the start values; "
                           "give others, or a range of x where it is defined");

    if (options.maxIterations <= 0) {
        result.values = result.start;
        result.errors.assign(np, kNaN);
        result.covariance.assign(np * np, kNaN);
        result.chiSquare = result.scatter = kNaN;
        return result;
    }

    std::vector<double> scale(np), q(np);
    for (std::size_t j = 0; j < np; ++j) {
        scale[j] = naturalScale(part, result.start, j, range);
        q[j] = result.start[j] / scale[j];
    }
    std::vector<int> held;
    for (std::size_t j = 0; j < np; ++j)
        if (result.fixed[j]) held.push_back(static_cast<int>(j));

    const auto parameters = [&] {
        std::vector<double> p(np);
        for (std::size_t j = 0; j < np; ++j) p[j] = result.fixed[j] ? result.start[j] : q[j] * scale[j];
        return p;
    };
    const auto solve = [&](double robustFrom) {
        ceres::Problem problem;
        problem.AddResidualBlock(new Cost(part, scale, bounds, robustFrom), nullptr, q.data());
        if (!held.empty()) problem.SetManifold(q.data(), new ceres::SubsetManifold(static_cast<int>(np), held));
        for (std::size_t j = 0; j < np; ++j) {
            if (result.fixed[j]) continue;
            if (std::isfinite(bounds[j].lower)) problem.SetParameterLowerBound(q.data(), static_cast<int>(j), bounds[j].lower / scale[j]);
            if (std::isfinite(bounds[j].upper)) problem.SetParameterUpperBound(q.data(), static_cast<int>(j), bounds[j].upper / scale[j]);
        }
        ceres::Solver::Options o;
        o.linear_solver_type = ceres::DENSE_QR;
        o.max_num_iterations = options.maxIterations;
        o.function_tolerance = 1e-12;
        o.parameter_tolerance = 1e-11;
        o.gradient_tolerance = 1e-14;
        o.logging_type = ceres::SILENT;
        ceres::Solver::Summary summary;
        ceres::Solve(o, &problem, &summary);
        result.iterations += summary.num_successful_steps + summary.num_unsuccessful_steps;
        result.converged = summary.termination_type == ceres::CONVERGENCE;
        result.message = result.converged ? std::string()
                         : summary.termination_type == ceres::NO_CONVERGENCE
                             ? "stopped after " + std::to_string(result.iterations) + " iterations"
                             : summary.message;
    };
    // The points' scatter about the curve in units of their errors, whatever
    // a few far ones do.
    const auto typical = [&] {
        part.residuals(parameters().data(), scratch.data());
        std::vector<double> size;
        for (const double r : scratch) size.push_back(std::abs(r));
        return std::max(1.4826 * median(size), 1e-12);
    };
    double from = 0.0;
    if (freeCount == 0) {
        result.converged = true;
    } else if (!options.robust) {
        solve(0.0);
    } else if (result.errorsKnown) {
        solve(from = kRobustFrom);
    } else {
        for (int round = 0; round < 5; ++round) solve(from = kRobustFrom * typical());
    }
    result.values = parameters();

    // How well it fits.
    double sum = 0.0;
    std::vector<double> residual(part.x.size());
    if (!part.residuals(result.values.data(), residual.data())) {
        result.converged = false;
        result.message = "the function has no finite value there";
        result.errors.assign(np, kNaN);
        result.covariance.assign(np * np, kNaN);
        result.chiSquare = result.scatter = kNaN;
        return result;
    }
    double square = 0.0;
    for (std::size_t i = 0; i < part.x.size(); ++i) {
        sum += residual[i] * residual[i];
        const double off = part.y[i] - part.value(result.values.data(), part.x[i]);
        square += off * off;
    }
    const double nan = result.ndf > 0 ? 1.0 : kNaN;   // no scatter to be had from a curve through every point
    result.chiSquare = result.errorsKnown ? sum : kNaN;
    result.scatter = nan * std::sqrt(square / std::max(result.ndf, 1));

    // Errors: the inverse of JᵀJ, J's columns brought to one length so that
    // parameters of any size can be told from undetermined ones.
    result.errors.assign(np, 0.0);
    result.covariance.assign(np * np, 0.0);
    if (freeCount > 0) {
        const auto n = static_cast<Eigen::Index>(part.x.size());
        std::vector<double> flat(part.x.size() * np);
        double* jacobian = flat.data();
        const double* at = q.data();
        bool known = Cost(part, scale, bounds, 0.0).Evaluate(&at, scratch.data(), &jacobian);
        Eigen::MatrixXd j(n, static_cast<Eigen::Index>(freeCount));
        std::vector<std::size_t> column;
        for (std::size_t k = 0; k < np; ++k)
            if (!result.fixed[k]) column.push_back(k);
        double weight = 0.0;
        for (Eigen::Index i = 0; i < n; ++i) {
            // A robust fit's far points count for less here too.
            const double r = from > 0.0 ? residual[static_cast<std::size_t>(i)] / from : 0.0;
            const double w = 1.0 / std::sqrt(1.0 + r * r);
            weight += w * residual[static_cast<std::size_t>(i)] * residual[static_cast<std::size_t>(i)];
            for (std::size_t c = 0; c < column.size(); ++c)
                j(i, static_cast<Eigen::Index>(c)) = std::sqrt(w) * flat[static_cast<std::size_t>(i) * np + column[c]];
        }
        known = known && j.allFinite();
        const Eigen::VectorXd size = j.colwise().norm().transpose();
        std::vector<bool> loose(column.size(), !known);
        Eigen::MatrixXd inverse = Eigen::MatrixXd::Zero(j.cols(), j.cols());
        if (known) {
            const Eigen::VectorXd unit = size.unaryExpr([](double s) { return s > 0.0 ? 1.0 / s : 0.0; });
            const Eigen::MatrixXd scaled = j * unit.asDiagonal();
#if EIGEN_VERSION_AT_LEAST(3, 4, 90)
            const Eigen::JacobiSVD<Eigen::MatrixXd, Eigen::ComputeThinV> svd(scaled);
#else
            const Eigen::JacobiSVD<Eigen::MatrixXd> svd(scaled, Eigen::ComputeThinV);
#endif
            const Eigen::VectorXd& s = svd.singularValues();
            for (Eigen::Index k = 0; k < s.size(); ++k) {
                const Eigen::VectorXd v = svd.matrixV().col(k);
                if (s(k) > 1e-9 * s(0) && s(0) > 0.0) {
                    inverse += v * v.transpose() / (s(k) * s(k));
                } else {   // any amount of this combination fits as well
                    for (std::size_t c = 0; c < column.size(); ++c)
                        if (std::abs(v(static_cast<Eigen::Index>(c))) > 1e-3) loose[c] = true;
                }
            }
            inverse = unit.asDiagonal() * inverse * unit.asDiagonal();
        }
        const double spread = result.errorsKnown ? 1.0 : nan * weight / std::max(result.ndf, 1);
        std::string undetermined;
        for (std::size_t c = 0; c < column.size(); ++c) {
            if (loose[c]) undetermined += (undetermined.empty() ? "" : ", ") + model.parameters[column[c]].name;
            for (std::size_t d = 0; d < column.size(); ++d)
                result.covariance[column[c] * np + column[d]] =
                    loose[c] || loose[d] ? kNaN
                                         : spread * scale[column[c]] * scale[column[d]] *
                                               inverse(static_cast<Eigen::Index>(c), static_cast<Eigen::Index>(d));
        }
        for (const std::size_t k : column) result.errors[k] = std::sqrt(result.covariance[k * np + k]);
        if (!undetermined.empty() && result.converged)
            result.message = "the points do not determine " + undetermined;
    }

    if (model.derived) {
        const auto derivedAt = [&](const std::vector<double>& p) {
            CurveModel::Values v;
            for (std::size_t k = 0; k < np; ++k) v[model.parameters[k].name] = p[k];
            return model.derived(v);
        };
        const auto here = derivedAt(result.values);
        std::vector<std::vector<double>> slope(here.size(), std::vector<double>(np, 0.0));
        for (std::size_t k = 0; k < np; ++k) {
            if (result.fixed[k]) continue;
            std::vector<double> p = result.values;
            const double h = 1e-5 * scale[k];
            p[k] += h;
            const auto there = derivedAt(p);
            for (std::size_t d = 0; d < here.size(); ++d) slope[d][k] = (there[d].second - here[d].second) / h;
        }
        for (std::size_t d = 0; d < here.size(); ++d) {
            double variance = 0.0;
            for (std::size_t a = 0; a < np; ++a)
                for (std::size_t b = 0; b < np; ++b)
                    if (slope[d][a] != 0.0 && slope[d][b] != 0.0)
                        variance += slope[d][a] * slope[d][b] * result.covariance[a * np + b];
            result.derived.push_back({here[d].first, here[d].second, std::sqrt(variance)});
        }
    }
    return result;
}

} // namespace fv
