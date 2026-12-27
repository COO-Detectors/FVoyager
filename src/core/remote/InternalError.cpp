#include "fv/core/remote/InternalError.h"

#include <memory>
#include <mutex>
#include <utility>

namespace fv::remote {

namespace {
using Handler = std::function<void(const InternalError&)>;
std::mutex mutex;
std::shared_ptr<const Handler> current;
} // namespace

void setInternalErrorHandler(Handler handler) {
    auto next = handler ? std::make_shared<const Handler>(std::move(handler)) : nullptr;
    const std::lock_guard lock(mutex);
    current = std::move(next);
}

void notifyInternalError(const InternalError& error) {
    std::shared_ptr<const Handler> handler;
    {
        const std::lock_guard lock(mutex);
        handler = current;
    }
    if (handler) (*handler)(error);
}

} // namespace fv::remote
