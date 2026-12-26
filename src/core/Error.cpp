#include "fv/core/Error.h"

namespace fv {

ErrorKind::~ErrorKind() = default;
Failure::~Failure() = default;
InvalidInput::~InvalidInput() = default;

bool isReportable(const std::exception& error) noexcept {
    const auto* kind = dynamic_cast<const ErrorKind*>(&error);
    return kind == nullptr || kind->reportable();
}

} // namespace fv
