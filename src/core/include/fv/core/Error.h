#pragma once

// Which exceptions are bugs. Every exception type of FVoyager says so itself
// (reportable()); crash reporting and the remote API go by that, never by
// the message. Exceptions of other libraries, and the plain std ones, do not
// say, and count as bugs: throw one of these (or a type derived from them)
// for what can go wrong in ordinary use.

#include "fv/core/export.h"

#include <exception>
#include <stdexcept>

namespace fv {

/// What an exception type adds to say whether it is a bug.
class FV_CORE_EXPORT ErrorKind {
public:
    /// True if this is a bug in FVoyager, worth a report to its developers.
    virtual bool reportable() const noexcept = 0;

protected:
    ErrorKind() = default;
    ErrorKind(const ErrorKind&) = default;
    ErrorKind& operator=(const ErrorKind&) = default;
    virtual ~ErrorKind();
};

/// Something outside the program went wrong: an unreadable file, a full
/// disk, no memory for an image this large.
class FV_CORE_EXPORT Failure : public std::runtime_error, public ErrorKind {
public:
    using std::runtime_error::runtime_error;
    ~Failure() override;
    bool reportable() const noexcept override { return false; }
};

/// What was asked cannot be done: no such ROI, no pixels there, a bad setting.
class FV_CORE_EXPORT InvalidInput : public std::invalid_argument, public ErrorKind {
public:
    using std::invalid_argument::invalid_argument;
    ~InvalidInput() override;
    bool reportable() const noexcept override { return false; }
};

/// What the exception says of itself; true if it does not say.
FV_CORE_EXPORT bool isReportable(const std::exception& error) noexcept;

} // namespace fv
