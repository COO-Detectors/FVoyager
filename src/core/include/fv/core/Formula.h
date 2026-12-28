#pragma once
// A formula of numbers, such as `a + b*exp(-x/tau)`, written as Image Math's
// expressions are (docs/DESIGN.md §7) but without images: for functions
// typed in, e.g. to fit.

#include "fv/core/export.h"

#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace fv::math {

/// Not for sharing between threads: each makes its own.
class FV_CORE_EXPORT Formula {
public:
    /// Throws MathError (ImageMath.h), with the place, if it does not parse
    /// or needs an image (a header value, a layer, mean() and the like).
    explicit Formula(std::string_view text);
    ~Formula();
    Formula(Formula&&) noexcept;
    Formula& operator=(Formula&&) noexcept;

    /// The names in it other than functions and constants, by first use.
    const std::vector<std::string>& names() const;
    /// Its value for these values of the names, in names()' order.
    double operator()(const double* values);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace fv::math
