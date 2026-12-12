#include "MediaTaskManager.h"

#include <algorithm>
#include <chrono>
#include <stdexcept>
#include <utility>

struct MediaTaskManager::Task {
    MediaTaskSnapshot snapshot;
    Work work;
    Completion completion;
    std::shared_ptr<std::atomic_bool> cancelled =
        std::make_shared<std::atomic_bool>(false);
};

const char* MediaTaskKindName(MediaTaskKind kind) {
    switch (kind) {
        case MediaTaskKind::Probe:
            return "Probe";
        case MediaTaskKind::Thumbnail:
            return "Thumbnail";
        case MediaTaskKind::Waveform:
            return "Waveform";
        case MediaTaskKind::Proxy:
            return "Proxy";
        case MediaTaskKind::Relink:
            return "Relink";
        case MediaTaskKind::Beat:
            return "Beat";
        case MediaTaskKind::Transcription:
            return "Transcription";
        case MediaTaskKind::ShotQuality:
            return "ShotQuality";
        case MediaTaskKind::SpeechOnset:
            return "SpeechOnset";
        case MediaTaskKind::IsolatedFrames:
            return "IsolatedFrames";
        case MediaTaskKind::WordAlignment:
            return "WordAlignment";
        case MediaTaskKind::Export:
            return "Export";
        case MediaTaskKind::AudioOffset:
            return "AudioOffset";
        case MediaTaskKind::SpeakerDiarization:
            return "SpeakerDiarization";
        case MediaTaskKind::Ducking:
            return "Ducking";
        case MediaTaskKind::VoiceOver:
            return "VoiceOver";
        case MediaTaskKind::PersonMatte:
            return "PersonMatte";
        case MediaTaskKind::Stabilization:
            return "Stabilization";
        case MediaTaskKind::CutMeasure:
            return "CutMeasure";
        case MediaTaskKind::Check:
            return "Check";
    }
    return "Probe";
}

bool MediaTaskKindIsSpeech(MediaTaskKind kind) {
    return kind == MediaTaskKind::Transcription ||
           kind == MediaTaskKind::WordAlignment ||
           kind == MediaTaskKind::SpeechOnset ||
           kind == MediaTaskKind::SpeakerDiarization;
}

bool MediaTaskKindYieldsToSpeech(MediaTaskKind kind) {
    return kind == MediaTaskKind::ShotQuality ||
           kind == MediaTaskKind::IsolatedFrames ||
           kind == MediaTaskKind::CutMeasure ||
           kind == MediaTaskKind::PersonMatte;
}

const char* MediaTaskStateName(MediaTaskState state) {
    switch (state) {
        case MediaTaskState::Queued:
            return "Queued";
        case MediaTaskState::Running:
            return "Running";
        case MediaTaskState::Succeeded:
            return "Succeeded";
        case MediaTaskState::Failed:
            return "Failed";
        case MediaTaskState::Cancelled:
            return "Cancelled";
    }
    return "Failed";
}

MediaTaskContext::MediaTaskContext(
    std::shared_ptr<std::atomic_bool> cancelled,
    std::function<void(double, std::string)> progress)
    : cancelled_(std::move(cancelled)), progress_(std::move(progress)) {}

bool MediaTaskContext::Cancelled() const { return cancelled_->load(); }

void MediaTaskContext::SetProgress(double progress, std::string detail) {
    progress_(std::clamp(progress, 0.0, 1.0), std::move(detail));
}

MediaTaskManager::MediaTaskManager(size_t concurrency) {
    if (concurrency == 0) throw std::invalid_argument("concurrency is zero");
    workers_.reserve(concurrency);
    for (size_t index = 0; index < concurrency; ++index)
        workers_.emplace_back([this] { WorkerLoop(); });
}

MediaTaskManager::~MediaTaskManager() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stopping_ = true;
        for (auto& task : tasks_) task.second->cancelled->store(true);
    }
    condition_.notify_all();
    for (std::thread& worker : workers_)
        if (worker.joinable()) worker.join();
}

Ulid MediaTaskManager::Enqueue(MediaTaskKind kind, std::string label, Work work,
                               Completion completion) {
    if (!work) throw std::invalid_argument("media task has no work");
    auto task = std::make_shared<Task>();
    task->snapshot.id = GenerateUlid();
    task->snapshot.kind = kind;
    task->snapshot.label = std::move(label);
    task->work = std::move(work);
    task->completion = std::move(completion);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (stopping_) throw std::runtime_error("media task manager stopped");
        tasks_.emplace(task->snapshot.id, task);
        queue_.push_back(task->snapshot.id);
    }
    condition_.notify_one();
    return task->snapshot.id;
}

bool MediaTaskManager::Cancel(const Ulid& id) {
    Completion completion;
    MediaTaskSnapshot completed;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto found = tasks_.find(id);
        if (found == tasks_.end()) return false;
        const std::shared_ptr<Task>& task = found->second;
        if (task->snapshot.state == MediaTaskState::Succeeded ||
            task->snapshot.state == MediaTaskState::Failed ||
            task->snapshot.state == MediaTaskState::Cancelled)
            return false;
        task->cancelled->store(true);
        if (task->snapshot.state == MediaTaskState::Queued) {
            task->snapshot.state = MediaTaskState::Cancelled;
            task->snapshot.detail = "Cancelled before start";
            queue_.erase(std::remove(queue_.begin(), queue_.end(), id),
                         queue_.end());
            completion = task->completion;
            completed = task->snapshot;
            PruneFinishedLocked();
            idleCondition_.notify_all();
        }
    }
    condition_.notify_all();
    if (completion) completion(completed);
    return true;
}

void MediaTaskManager::CancelAll() {
    std::vector<Ulid> ids;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (const auto& task : tasks_) ids.push_back(task.first);
    }
    for (const Ulid& id : ids) Cancel(id);
}

std::vector<MediaTaskSnapshot> MediaTaskManager::Snapshot() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<MediaTaskSnapshot> result;
    result.reserve(tasks_.size());
    for (const auto& task : tasks_) result.push_back(task.second->snapshot);
    return result;
}

namespace {

bool IsFinished(MediaTaskState state) {
    return state == MediaTaskState::Succeeded ||
           state == MediaTaskState::Failed ||
           state == MediaTaskState::Cancelled;
}

}  // namespace

// ULIDs sort by creation time, and so does the map that holds them, so the
// first finished task encountered is the oldest one.
void MediaTaskManager::PruneFinishedLocked() {
    size_t finished = 0;
    for (const auto& item : tasks_)
        if (IsFinished(item.second->snapshot.state)) ++finished;
    for (auto item = tasks_.begin();
         item != tasks_.end() && finished > kRetainedFinishedTasks;) {
        if (IsFinished(item->second->snapshot.state)) {
            item = tasks_.erase(item);
            --finished;
        } else {
            ++item;
        }
    }
}

bool MediaTaskManager::IdleLocked() const {
    return std::none_of(tasks_.begin(), tasks_.end(), [](const auto& item) {
        return item.second->snapshot.state == MediaTaskState::Queued ||
               item.second->snapshot.state == MediaTaskState::Running;
    });
}

bool MediaTaskManager::WaitForIdle(int timeoutMilliseconds) {
    std::unique_lock<std::mutex> lock(mutex_);
    return idleCondition_.wait_for(
        lock, std::chrono::milliseconds(std::max(0, timeoutMilliseconds)),
        [&] { return IdleLocked(); });
}

// RT3 -- docs/roadmap/RETOURS-2026-12.md.
std::shared_ptr<MediaTaskManager::Task> MediaTaskManager::TakeNextLocked(
    bool speechOnly) {
    const auto pick = [&](const std::function<bool(MediaTaskKind)>& accept) {
        return std::find_if(queue_.begin(), queue_.end(), [&](const Ulid& id) {
            return accept(tasks_.at(id)->snapshot.kind);
        });
    };
    auto chosen =
        speechOnly ? pick(MediaTaskKindIsSpeech) : pick([](MediaTaskKind kind) {
            return !MediaTaskKindYieldsToSpeech(kind);
        });
    if (chosen == queue_.end()) {
        if (speechOnly || queue_.empty()) return nullptr;
        chosen = queue_.begin();
    }
    std::shared_ptr<Task> task = tasks_.at(*chosen);
    queue_.erase(chosen);
    return task;
}

void MediaTaskManager::RunTask(const std::shared_ptr<Task>& task,
                               std::unique_lock<std::mutex>& lock) {
    if (task->cancelled->load()) {
        // CHAT-PARITE -- only the destructor leaves a cancelled task in the
        // queue. Its completion still runs, as for any other finished task:
        // a caller blocked in RunMediaTaskAndWait would otherwise wait
        // forever.
        task->snapshot.state = MediaTaskState::Cancelled;
        task->snapshot.detail = "Cancelled before start";
        const MediaTaskSnapshot completed = task->snapshot;
        const Completion completion = task->completion;
        PruneFinishedLocked();
        idleCondition_.notify_all();
        lock.unlock();
        if (completion) completion(completed);
        lock.lock();
        return;
    }
    task->snapshot.state = MediaTaskState::Running;
    task->snapshot.detail = "Starting";
    lock.unlock();

    MediaTaskContext context(
        task->cancelled, [this, task](double progress, std::string detail) {
            std::lock_guard<std::mutex> progressLock(mutex_);
            task->snapshot.progress = progress;
            task->snapshot.detail = std::move(detail);
        });
    std::string error;
    bool succeeded = false;
    try {
        succeeded = task->work(context, error);
    } catch (const std::exception& exception) {
        error = exception.what();
    } catch (...) {
        error = "unknown media task failure";
    }

    lock.lock();
    if (task->cancelled->load()) {
        task->snapshot.state = MediaTaskState::Cancelled;
        task->snapshot.detail = "Cancelled";
    } else if (succeeded) {
        task->snapshot.state = MediaTaskState::Succeeded;
        task->snapshot.progress = 1.0;
        task->snapshot.detail = "Complete";
    } else {
        task->snapshot.state = MediaTaskState::Failed;
        task->snapshot.error = error.empty() ? "task failed" : error;
        task->snapshot.detail = "Failed";
    }
    const MediaTaskSnapshot completed = task->snapshot;
    const Completion completion = task->completion;
    PruneFinishedLocked();
    idleCondition_.notify_all();
    lock.unlock();
    if (completion) completion(completed);
    lock.lock();
}

void MediaTaskManager::WorkerLoop() {
    std::unique_lock<std::mutex> lock(mutex_);
    while (true) {
        condition_.wait(lock, [&] { return stopping_ || !queue_.empty(); });
        if (stopping_ && queue_.empty()) return;
        const std::shared_ptr<Task> task = TakeNextLocked(false);
        if (task) RunTask(task, lock);
    }
}

size_t MediaTaskManager::RunQueuedSpeechTasks(const MediaTaskContext& current) {
    std::unique_lock<std::mutex> lock(mutex_);
    // The calling task: the one whose cancellation flag `current` reads.
    std::shared_ptr<Task> caller;
    for (const auto& entry : tasks_) {
        if (entry.second->cancelled.get() == current.CancelFlag()) {
            caller = entry.second;
            break;
        }
    }
    if (caller == nullptr || stopping_ ||
        caller->snapshot.state != MediaTaskState::Running ||
        MediaTaskKindIsSpeech(caller->snapshot.kind))
        return 0;
    const std::string detail = caller->snapshot.detail;
    size_t ran = 0;
    while (!stopping_ && !caller->cancelled->load()) {
        const std::shared_ptr<Task> next = TakeNextLocked(true);
        if (next == nullptr) break;
        caller->snapshot.detail = "En pause : " + next->snapshot.label;
        RunTask(next, lock);
        ++ran;
    }
    caller->snapshot.detail = detail;
    return ran;
}

MediaTaskSnapshot RunMediaTaskAndWait(
    MediaTaskManager& manager, MediaTaskKind kind, std::string label,
    MediaTaskManager::Work work, int timeoutMilliseconds,
    const std::function<void(const Ulid&)>& enqueued) {
    // The wait below lasts until the completion has run, but the manager
    // keeps a copy of that completion with the finished task long after this
    // returns: it must not point into a dead stack frame.
    struct Outcome {
        std::mutex mutex;
        std::condition_variable finished;
        bool done = false;
        MediaTaskSnapshot snapshot;
    };
    const auto outcome = std::make_shared<Outcome>();
    Ulid id;
    try {
        id = manager.Enqueue(
            kind, std::move(label), std::move(work),
            [outcome](const MediaTaskSnapshot& task) {
                std::lock_guard<std::mutex> lock(outcome->mutex);
                outcome->snapshot = task;
                outcome->done = true;
                outcome->finished.notify_all();
            });
    } catch (const std::exception& exception) {
        MediaTaskSnapshot refused;
        refused.kind = kind;
        refused.state = MediaTaskState::Failed;
        refused.error = exception.what();
        return refused;
    }
    if (enqueued) enqueued(id);
    std::unique_lock<std::mutex> lock(outcome->mutex);
    if (outcome->finished.wait_for(
            lock, std::chrono::milliseconds(std::max(0, timeoutMilliseconds)),
            [&] { return outcome->done; })) {
        return outcome->snapshot;
    }
    lock.unlock();
    manager.Cancel(id);
    lock.lock();
    outcome->finished.wait(lock, [&] { return outcome->done; });
    MediaTaskSnapshot timedOut = outcome->snapshot;
    if (timedOut.state == MediaTaskState::Cancelled) {
        timedOut.error = "timed out";
    }
    return timedOut;
}
