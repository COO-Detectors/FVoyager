#pragma once
// Helpers shared by the HDF5 reader and writer (private to fvcore).

#include "fv/core/io/Hdf5File.h"

#include <hdf5.h>

#include <algorithm>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace fv::io::detail {

constexpr hid_t kInvalid = -1;

/// The HDF5 library as distributions build it is not thread-safe (not even
/// for different files), and files are now read on worker threads: every
/// call into it holds this lock (taken by QuietErrors, which starts each
/// entry point, and by Id when closing).
inline std::recursive_mutex& hdf5Mutex() {
    static std::recursive_mutex m;
    return m;
}

/// Owns an HDF5 identifier and closes it on scope exit.
class Id {
public:
    using Closer = herr_t (*)(hid_t);
    Id() = default;
    Id(hid_t id, Closer close) : id_(id), close_(close) {}
    Id(Id&& other) noexcept : id_(std::exchange(other.id_, kInvalid)), close_(other.close_) {}
    Id& operator=(Id&& other) noexcept {
        if (this != &other) {
            reset();
            id_ = std::exchange(other.id_, kInvalid);
            close_ = other.close_;
        }
        return *this;
    }
    Id(const Id&) = delete;
    Id& operator=(const Id&) = delete;
    ~Id() { reset(); }

    hid_t get() const { return id_; }
    bool valid() const { return id_ >= 0; }
    void reset() {
        if (id_ >= 0 && close_) {
            const std::lock_guard<std::recursive_mutex> lock(hdf5Mutex());
            close_(id_);
        }
        id_ = kInvalid;
    }

private:
    hid_t id_ = kInvalid;
    Closer close_ = nullptr;
};

/// Silences HDF5's automatic printing of error stacks while it lives (the
/// errors become exception messages instead), restoring the previous handler.
class QuietErrors {
public:
    QuietErrors() : lock_(hdf5Mutex()) {
        H5Eget_auto2(H5E_DEFAULT, &func_, &data_);
        H5Eset_auto2(H5E_DEFAULT, nullptr, nullptr);
    }
    ~QuietErrors() { H5Eset_auto2(H5E_DEFAULT, func_, data_); }
    QuietErrors(const QuietErrors&) = delete;
    QuietErrors& operator=(const QuietErrors&) = delete;

private:
    std::lock_guard<std::recursive_mutex> lock_;   // first: held until the handler is restored
    H5E_auto2_t func_ = nullptr;
    void* data_ = nullptr;
};

inline herr_t collectError(unsigned /*n*/, const H5E_error2_t* error, void* data) {
    auto* lines = static_cast<std::vector<std::string>*>(data);
    if (error && error->desc && *error->desc) {
        std::string line = error->desc;
        if (std::find(lines->begin(), lines->end(), line) == lines->end()) lines->push_back(std::move(line));
    }
    return 0;
}

/// Throws Hdf5Error: `context` plus the messages on HDF5's error stack.
[[noreturn]] inline void fail(const std::string& context) {
    std::vector<std::string> lines;
    H5Ewalk2(H5E_DEFAULT, H5E_WALK_DOWNWARD, collectError, &lines);
    H5Eclear2(H5E_DEFAULT);
    std::string message = context;
    for (const std::string& line : lines) message += "\n  " + line;
    if (message.find("filter") != std::string::npos)
        message += "\nThe data may use a compression filter (e.g. Blosc, LZ4, bitshuffle) that this HDF5 "
                   "library lacks; install the filter plugin and set HDF5_PLUGIN_PATH to its folder.";
    throw Hdf5Error(message);
}

inline Id checked(hid_t id, Id::Closer close, const std::string& context) {
    if (id < 0) fail(context);
    return Id(id, close);
}

inline void checked(herr_t status, const std::string& context) {
    if (status < 0) fail(context);
}

} // namespace fv::io::detail
