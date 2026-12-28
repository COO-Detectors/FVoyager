// Fitting y against x (fv/core/CurveFit.h) and formulas of numbers
// (fv/core/Formula.h): known answers, exact and from closed forms.
#include "testing.h"

#include "fv/core/CurveFit.h"
#include "fv/core/Error.h"
#include "fv/core/Formula.h"
#include "fv/core/ImageMath.h"

#include <cmath>
#include <functional>
#include <random>
#include <string>
#include <vector>

using namespace fv;

namespace {

std::vector<double> steps(double from, double to, int n) {
    std::vector<double> x;
    for (int i = 0; i < n; ++i) x.push_back(from + (to - from) * i / (n - 1));
    return x;
}

Series points(const std::vector<double>& x, const std::function<double(double)>& f) {
    std::vector<double> y;
    for (const double at : x) y.push_back(f(at));
    Series s;
    s.position = Series::Points{x};
    s.values = y;
    return s;
}

/// The same numbers everywhere: only the engine is used, not a distribution.
struct Noise {
    std::mt19937_64 engine{7};
    double uniform() { return (static_cast<double>(engine() >> 11) + 0.5) / 9007199254740992.0; }
    double operator()() { return std::sqrt(-2.0 * std::log(uniform())) * std::cos(6.283185307179586 * uniform()); }
};

double formula(const std::string& text, const std::vector<double>& values = {}) {
    return math::Formula(text)(values.data());
}

template <typename E>
bool throws(const std::function<void()>& f, const std::string& says = {}) {
    try {
        f();
    } catch (const E& e) {
        return std::string(e.what()).find(says) != std::string::npos;
    }
    return false;
}

} // namespace

int main() {
    fv::test::run("formulas", [] {
        const math::Formula f("a + b*exp(-x/tau) + a");
        FV_CHECK((f.names() == std::vector<std::string>{"a", "b", "x", "tau"}));
        FV_CHECK_NEAR(formula("a + b*exp(-x/tau)", {1, 2, 3, 4}), 1 + 2 * std::exp(-0.75), 1e-15);
        FV_CHECK_NEAR(formula("-2**2 + 7 % 4 + 7 // 2"), 2, 1e-15);
        FV_CHECK_NEAR(formula("where(x > 1, 5, max(2, 3)) * pi", {0}), 9.42477796076938, 1e-12);
        for (const char* bad : {"mean(x)", "a.EXPTIME + x", "a['L1']", "a +", "f(x)", "x := 3", ""})
            FV_CHECK(throws<math::MathError>([&] { math::Formula{bad}; }));
    });

    fv::test::run("every model finds itself", [] {
        const std::map<std::string, std::vector<double>> truth{
            {"line", {-5, 0.02}},         {"quadratic", {3, 0.5, -1e-5}}, {"cubic", {3, 0.5, 1e-3, -1e-6}},
            {"exponential", {40, 120, 7}}, {"power", {3, -1.3}},           {"gauss", {-20, 612, 9, 100}},
            {"lorentz", {20, 300, 14, 5}}, {"edge", {50, 420, 12, 70}}};
        for (const CurveModel& m : curveModels()) {
            FV_CHECK(truth.count(m.id) == 1);
            const std::vector<double>& p = truth.at(m.id);
            const std::vector<double> x = steps(10, 1000, 200);
            Series s;
            s.position = Series::Points{x};
            s.values = curveValues(m, p, x);
            const CurveFitResult r = fitCurve(s, m);
            FV_CHECK(r.converged && r.message.empty());
            for (std::size_t i = 0; i < p.size(); ++i) {
                if (std::abs(r.values[i] - p[i]) > 1e-5 * std::abs(p[i]))
                    std::printf("  %s %s: %.10g, not %.10g\n", m.id.c_str(), m.parameters[i].name.c_str(), r.values[i], p[i]);
                FV_CHECK_NEAR(r.values[i], p[i], 1e-5 * std::abs(p[i]));
            }
            FV_CHECK(!r.errorsKnown && std::isnan(r.chiSquare) && r.scatter < 1e-4);
        }
        // Growth is an exponential too.
        const CurveFitResult r = fitCurve(points(steps(0, 10, 30), [](double x) { return 2 * std::exp(x / 3) - 1; }),
                                          curveModel("exponential"));
        FV_CHECK_NEAR(r.value("tau"), -3, 1e-6);
    });

    fv::test::run("a line's errors", [] {
        // Weighted least squares in closed form.
        const std::vector<double> x{1, 2, 4, 7, 11}, y{2.1, 3.9, 8.4, 13.8, 22.3}, e{0.1, 0.2, 0.3, 0.2, 0.5};
        double s = 0, sx = 0, sy = 0, sxx = 0, sxy = 0;
        for (std::size_t i = 0; i < x.size(); ++i) {
            const double w = 1 / (e[i] * e[i]);
            s += w, sx += w * x[i], sy += w * y[i], sxx += w * x[i] * x[i], sxy += w * x[i] * y[i];
        }
        const double d = s * sxx - sx * sx, b = (s * sxy - sx * sy) / d, a = (sxx * sy - sx * sxy) / d;
        double chi = 0;
        for (std::size_t i = 0; i < x.size(); ++i) chi += std::pow((y[i] - a - b * x[i]) / e[i], 2);
        Series p;
        p.position = Series::Points{x};
        p.values = y;
        p.error = e;
        const CurveFitResult r = fitCurve(p, curveModel("line"));
        FV_CHECK_NEAR(r.value("a"), a, 1e-9);
        FV_CHECK_NEAR(r.value("b"), b, 1e-9);
        FV_CHECK_NEAR(r.error("a"), std::sqrt(sxx / d), 1e-9);
        FV_CHECK_NEAR(r.error("b"), std::sqrt(s / d), 1e-9);
        FV_CHECK_NEAR(r.covariance[1], -sx / d, 1e-9);
        FV_CHECK_NEAR(r.chiSquare, chi, 1e-9);
        FV_CHECK(r.ndf == 3 && r.points == 5 && r.errorsKnown);
        // Equal errors, not given: scaled from the scatter.
        p.error = {};
        const CurveFitResult q = fitCurve(p, curveModel("line"));
        double ss = 0, mean = 5, xx = 0;
        for (std::size_t i = 0; i < x.size(); ++i) {
            ss += std::pow(y[i] - q.value("a") - q.value("b") * x[i], 2);
            xx += (x[i] - mean) * (x[i] - mean);
        }
        FV_CHECK_NEAR(q.scatter, std::sqrt(ss / 3), 1e-9);
        FV_CHECK_NEAR(q.error("b"), std::sqrt(ss / 3 / xx), 1e-9);
    });

    fv::test::run("errors in x as well", [] {
        // Pearson's data with York's weights: York (1966) and later papers
        // give a = 5.47991 ± 0.29497, b = -0.480533 ± 0.057985, χ² = 11.8664.
        const std::vector<double> x{0.0, 0.9, 1.8, 2.6, 3.3, 4.4, 5.2, 6.1, 6.5, 7.4};
        const std::vector<double> y{5.9, 5.4, 4.4, 4.6, 3.5, 3.7, 2.8, 2.8, 2.4, 1.5};
        const std::vector<double> wx{1000, 1000, 500, 800, 200, 80, 60, 20, 1.8, 1}, wy{1, 1.8, 4, 8, 20, 20, 70, 70, 100, 500};
        std::vector<double> ex, ey;
        for (std::size_t i = 0; i < x.size(); ++i) ex.push_back(1 / std::sqrt(wx[i])), ey.push_back(1 / std::sqrt(wy[i]));
        Series s;
        s.position = Series::Points{x};
        s.values = y;
        s.error = ey;
        s.xError = ex;
        const CurveFitResult r = fitCurve(s, curveModel("line"));
        FV_CHECK_NEAR(r.value("a"), 5.47991, 1e-4);
        FV_CHECK_NEAR(r.value("b"), -0.480533, 1e-5);
        FV_CHECK_NEAR(r.chiSquare, 11.8664, 1e-3);
        FV_CHECK_NEAR(r.error("a"), 0.295, 0.01);
        FV_CHECK_NEAR(r.error("b"), 0.058, 0.002);
        s.error = {};
        FV_CHECK(throws<InvalidInput>([&] { fitCurve(s, curveModel("line")); }, "errors of y"));
    });

    fv::test::run("a formula typed in", [] {
        // A photon transfer curve's shape (Astier et al. 2019): gain, noise
        // and the brighter-fatter coefficient, eleven orders of size apart.
        const CurveModel m = curveModel("expm1(2*a*g*x)/(2*g**2*a) + (n/g)**2");
        FV_CHECK(m.id.empty() && m.parameters.size() == 3);
        const auto truth = [](double x) { return std::expm1(2 * -2e-6 * 1.6 * x) / (2 * 1.6 * 1.6 * -2e-6) + 25.0 / 2.56; };
        CurveFitOptions o;
        o.parameters["a"].value = -1e-6;
        o.parameters["n"].value = 3;
        const CurveFitResult r = fitCurve(points(steps(20, 60000, 60), truth), m, o);
        FV_CHECK(r.converged && r.message.empty());
        FV_CHECK_NEAR(r.value("g"), 1.6, 1e-5);
        FV_CHECK_NEAR(r.value("a"), -2e-6, 1e-10);
        FV_CHECK_NEAR(r.value("n"), 5, 1e-3);
        // What it is linear in needs no start values, whatever its size.
        const CurveFitResult l = fitCurve(points(steps(0, 5, 20), [](double x) { return 3e9 * std::sin(x) + 2e-3 * x; }),
                                          curveModel("p*sin(x) + q*x"));
        FV_CHECK_NEAR(l.value("p"), 3e9, 1);
        FV_CHECK(throws<InvalidInput>([] { fitCurve(points({1, 2, 3}, [](double x) { return x; }), curveModel("2*x")); }, "nothing to fit"));
        FV_CHECK(throws<InvalidInput>([] { fitCurve(points({-1, 2, 3}, [](double x) { return x; }), curveModel("log(x) + a")); }, "finite"));
    });

    fv::test::run("range, exclusions, fixed and bounds", [] {
        Series s = points(steps(0, 100, 101), [](double x) { return x < 80 ? 1 + 2 * x : 500.0; });
        CurveFitOptions o;
        o.low = 0, o.high = 79.5;
        CurveFitResult r = fitCurve(s, curveModel("line"), o);
        FV_CHECK(r.points == 80 && r.high == 79);
        FV_CHECK_NEAR(r.value("b"), 2, 1e-9);
        s.excluded.assign(101, false);
        for (std::size_t i = 80; i < 101; ++i) s.excluded[i] = true;
        FV_CHECK_NEAR(fitCurve(s, curveModel("line")).value("a"), 1, 1e-9);
        o.parameters["a"].value = 0;
        o.parameters["a"].fixed = true;
        r = fitCurve(s, curveModel("line"), o);
        FV_CHECK(r.value("a") == 0 && r.error("a") == 0 && r.fixed[0] && r.ndf == 79);
        FV_CHECK(r.value("b") > 2);
        o.parameters.clear();
        o.parameters["b"].upper = 1.5;
        FV_CHECK_NEAR(fitCurve(s, curveModel("line"), o).value("b"), 1.5, 1e-6);
        o.parameters["nope"].value = 1;
        FV_CHECK(throws<InvalidInput>([&] { fitCurve(s, curveModel("line"), o); }, "nope"));
        FV_CHECK(throws<InvalidInput>([] { fitCurve(points({1, 2}, [](double x) { return x; }), curveModel("quadratic")); }, "at least"));
        s.error = std::vector<double>(101, 0.0);
        FV_CHECK(throws<InvalidInput>([&] { fitCurve(s, curveModel("line")); }, "above 0"));
    });

    fv::test::run("what the points do not determine", [] {
        const CurveFitResult r = fitCurve(points(steps(1, 10, 20), [](double x) { return 6 * x + 1; }), curveModel("a*b*x + c"));
        FV_CHECK(r.message == "the points do not determine a, b");
        FV_CHECK(std::isnan(r.error("a")) && std::isnan(r.error("b")) && std::isfinite(r.error("c")));
        FV_CHECK_NEAR(r.value("a") * r.value("b"), 6, 1e-6);
    });

    fv::test::run("noise and outliers", [] {
        Noise noise;
        std::vector<double> pulls;
        for (int k = 0; k < 200; ++k) {
            Series s = points(steps(0, 50, 60), [&](double x) { return 10 * std::exp(-0.5 * std::pow((x - 24) / 4, 2)) + 3 + 0.5 * noise(); });
            s.error = std::vector<double>(60, 0.5);
            const CurveFitResult r = fitCurve(s, curveModel("gauss"));
            FV_CHECK(r.converged);
            pulls.push_back((r.value("sigma") - 4) / r.error("sigma"));
            FV_CHECK_NEAR(r.derived[0].error, 2.3548 * r.error("sigma"), 1e-4);
        }
        double mean = 0, square = 0;
        for (const double p : pulls) mean += p / 200, square += p * p / 200;
        FV_CHECK(std::abs(mean) < 0.25 && std::sqrt(square) > 0.85 && std::sqrt(square) < 1.15);

        for (const bool known : {false, true}) {
            Series s = points(steps(0, 50, 100), [&](double x) { return 4 + 0.3 * x + 0.1 * noise(); });
            std::vector<double> y = s.values.vector();
            for (std::size_t i = 5; i < 100; i += 12) y[i] += 40;
            s.values = y;
            if (known) s.error = std::vector<double>(100, 0.1);
            CurveFitOptions o;
            const double plain = fitCurve(s, curveModel("line"), o).value("a");
            o.robust = true;
            const CurveFitResult r = fitCurve(s, curveModel("line"), o);
            FV_CHECK(std::abs(plain - 4) > 1);
            FV_CHECK_NEAR(r.value("a"), 4, 0.1);
            FV_CHECK_NEAR(r.value("b"), 0.3, 0.004);
        }
    });

    fv::test::run("start values alone, and residuals", [] {
        Series s = points({0, 1, 2, 3, 4}, [](double x) { return 1 + 2 * x; });
        s.error = std::vector<double>(5, 0.5);
        std::vector<double> y = s.values.vector();
        y[2] += 1;
        s.values = y;
        CurveFitOptions o;
        o.maxIterations = 0;
        o.parameters["b"].value = 3;
        const CurveFitResult start = fitCurve(s, curveModel("line"), o);
        FV_CHECK(start.value("b") == 3 && start.values == start.start && std::isnan(start.error("a")));

        CurveFitOptions all;
        for (const char* name : {"a", "b"}) all.parameters[name].fixed = true;
        all.parameters["a"].value = 1;
        all.parameters["b"].value = 2;
        all.low = 1;
        all.high = 3;
        s.xError = std::vector<double>(5, 0.25);
        const CurveResiduals r = curveResiduals(s, fitCurve(s, curveModel("line"), all));
        FV_CHECK(r.point == std::vector<std::size_t>({1, 2, 3}) && r.model == std::vector<double>({3, 5, 7}));
        FV_CHECK_NEAR(r.residual[0], 0, 1e-12);
        FV_CHECK_NEAR(r.residual[1], 1 / std::hypot(0.5, 2 * 0.25), 1e-6);
        s.error = s.xError = std::vector<double>{};
        s.excluded = {false, true, false, false, false};
        const CurveResiduals plain = curveResiduals(s, fitCurve(s, curveModel("line"), all));
        FV_CHECK(plain.point == std::vector<std::size_t>({2, 3}) && plain.residual == std::vector<double>({1, 0}));
    });

    return fv::test::report();
}
