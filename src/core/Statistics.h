#pragma once

// Statistics on values in memory, shared inside fvcore. Not installed.

#include "fv/core/Analysis.h"

#include <algorithm>
#include <cstddef>
#include <utility>
#include <vector>

namespace fv::detail {

/// Median of [first, last), which must not be empty and hold no NaN: the
/// mean of the middle two for an even count. Reorders the values.
template <typename Iterator>
double medianInPlace(Iterator first, Iterator last) {
    const auto count = last - first;
    const Iterator mid = first + count / 2;
    std::nth_element(first, mid, last);
    const double upper = *mid;
    return count % 2 != 0 ? upper : 0.5 * (upper + *std::max_element(first, mid));
}

/// Sets the range of `h`, which holds the lowest and highest value, as
/// `spec` asks, and widens it to whole bins. How many bins; `values` (all or
/// a sample) choose them.
inline std::size_t chooseRange(FrameHistogram& h, const std::vector<double>& values, const HistogramSpec& spec) {
    if (spec.low) h.low = *spec.low;
    if (spec.high) h.high = *spec.high;
    if (h.low > h.high) std::swap(h.low, h.high);
    if (h.low == h.high) {   // constant data: one bin around the value
        h.low -= 0.5;
        h.high += 0.5;
    }
    const Binning b = chooseBinning(values, h.low, h.high, spec.bins);
    h.low = b.low;   // integer and width bins may extend the range to whole bins
    h.high = b.high;
    h.widened = b.widened;
    return b.bins;
}

} // namespace fv::detail
