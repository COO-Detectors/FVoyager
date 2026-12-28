#include "fv/ui/plugin/LatestTask.h"

#include <QCoreApplication>
#include <QThread>

#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <utility>

namespace fv::ui {

namespace {

// Jobs outlive their LatestTask, but must not outlive the program's static
// data, which is destroyed after the application object.
struct Running {
    std::mutex mutex;
    std::condition_variable none;
    int jobs = 0;
};

Running& running() {
    static auto* r = new Running;   // never destroyed: a job may outlast the wait
    return *r;
}

/// As the application object goes. Bounded, as a job may be waiting for a
/// server that does not answer.
void waitForJobs() {
    Running& r = running();
    std::unique_lock lock(r.mutex);
    r.none.wait_for(lock, std::chrono::seconds(5), [&r] { return r.jobs == 0; });
}

void jobStarts() {
    static std::once_flag once;
    std::call_once(once, [] { qAddPostRoutine(waitForJobs); });
    Running& r = running();
    const std::lock_guard lock(r.mutex);
    ++r.jobs;
}

void jobEnds() {
    Running& r = running();
    const std::lock_guard lock(r.mutex);
    if (--r.jobs == 0) r.none.notify_all();
}

} // namespace

LatestTask::LatestTask(QObject* parent) : QObject(parent) {}

LatestTask::~LatestTask() = default;

void LatestTask::run(Job job) {
    const bool wasBusy = busy();
    ++generation_;
    waiting_ = std::move(job);
    if (!running_) startNext();
    if (!wasBusy) emit busyChanged(true);
}

void LatestTask::cancel() {
    cancelled_ = generation_;
    const bool wasBusy = busy();
    waiting_ = nullptr;
    if (wasBusy && !busy()) emit busyChanged(false);
}

void LatestTask::startNext() {
    if (!waiting_) return;
    Job job = std::move(waiting_);
    waiting_ = nullptr;
    running_ = true;
    const std::uint64_t generation = generation_;
    auto apply = std::make_shared<std::function<void()>>();
    // Not parented: it outlives this object if need be, and deletes itself.
    QThread* thread = QThread::create([job = std::move(job), apply] {
        try {
            *apply = job();
        } catch (...) {
        }
        jobEnds();
    });
    connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    connect(thread, &QThread::finished, this, [this, apply, generation] {
        running_ = false;
        if (generation > cancelled_ && *apply) (*apply)();
        startNext();
        if (!busy()) emit busyChanged(false);
    });
    jobStarts();
    thread->start();
}

} // namespace fv::ui
