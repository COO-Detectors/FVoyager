#include "fv/ui/plugin/LatestTask.h"

#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QThread>

#include <chrono>
#include <memory>
#include <mutex>
#include <set>
#include <utility>

namespace fv::ui {

namespace {

// Jobs outlive their LatestTask, but must not outlive the program's static
// data, which is destroyed after the application object.
struct Running {
    std::mutex mutex;
    std::set<QThread*> threads;   ///< not deleted yet
};

Running& running() {
    static auto* r = new Running;   // never destroyed: a job may outlast the wait
    return *r;
}

/// As the application object goes. Bounded, as a job may be waiting for a
/// server that does not answer. The threads' deleteLater() needs an event
/// loop, so they are deleted here.
void waitForJobs() {
    std::set<QThread*> threads;
    {
        const std::lock_guard lock(running().mutex);
        threads.swap(running().threads);
    }
    const QDeadlineTimer deadline(std::chrono::seconds(5));
    for (QThread* thread : threads)
        if (thread->wait(deadline)) delete thread;
}

/// Before the thread starts.
void follow(QThread* thread) {
    static std::once_flag once;
    std::call_once(once, [] { qAddPostRoutine(waitForJobs); });
    const std::lock_guard lock(running().mutex);
    running().threads.insert(thread);
    QObject::connect(thread, &QObject::destroyed, [thread] {
        const std::lock_guard destroyed(running().mutex);
        running().threads.erase(thread);
    });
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
    });
    connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    connect(thread, &QThread::finished, this, [this, apply, generation] {
        running_ = false;
        if (generation > cancelled_ && *apply) (*apply)();
        startNext();
        if (!busy()) emit busyChanged(false);
    });
    follow(thread);
    thread->start();
}

} // namespace fv::ui
