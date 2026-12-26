#pragma once

// Requests that failed for a reason nobody foresaw (Error::INTERNAL): a bug,
// here or in the server asked. Told to one handler, which may report it
// (fv::reporting); fvcore itself sends nothing anywhere.

#include "fv/core/export.h"

#include <functional>
#include <string>

namespace fv::remote {

struct InternalError {
    std::string exception;   ///< the exception's class, as the program that threw it names it
    std::string message;     ///< may name files
    std::string request;     ///< the request's name in the .proto ("open_file")
    std::string version;     ///< of the program where it happened
};

/// Called on whichever thread the error turns up. Replaces the handler
/// before; {} for none.
FV_CORE_EXPORT void setInternalErrorHandler(std::function<void(const InternalError&)> handler);
/// Calls the handler, if there is one.
FV_CORE_EXPORT void notifyInternalError(const InternalError& error);

} // namespace fv::remote
