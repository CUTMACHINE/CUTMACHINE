#pragma once

#include "Ulid.h"

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

enum class MediaTaskKind {
    Probe,
    Thumbnail,
    Waveform,
    Proxy,
    Relink,
    Beat,
    Transcription,
    ShotQuality,
    SpeechOnset,
    // R8 -- its own kind rather than
    // ShotQuality's: the two decode the same rushes for different
    // questions, and the task bar names what it is waiting for.
    IsolatedFrames,
    // AX2 -- MFA aligning words to the rushes.
    WordAlignment,
    // PRD16 -- ROADMAP.md. FFmpeg encoding one file of an export: a timeline,
    // an entry of a batch, or a motion composition rendered alone.
    Export,
    // SYNCHRO-2026-10 SY1 -- two rushes' sound decoded and lined up.
    AudioOffset,
    // PA3 -- a rush's sound read by the
    // speaker embedding model: who speaks when.
    SpeakerDiarization,
    // FC6 -- FILMCRAFT-2026-10. A voice's rush decoded, its speech ranges
    // and the ducking proposed under it.
    Ducking,
    // GN6a -- GENERATIF-2026-10. The local model saying a voice-over
    // (VoiceOver.h): a minute or more of computing per take.
    VoiceOver,
    // PA15 -- PARITE-2026-11. Vision cutting out the people of a media,
    // frame by frame (PersonMatte.h).
    PersonMatte,
    // IE5 -- INSPECTEUR-2026-11. The movement between every frame of a clip
    // and the next, read for « Stabilisation » dropped from the Effets tab
    // (Stabilization.h, SampleClipMotion).
    Stabilization,
    // REFERENCE-2026-11 RF3. Every picture of a film decoded small, to find
    // where it cuts (CutMeasure.h).
    CutMeasure,
    // #423 -- a check of a montage that renders its frames for minutes
    // (check_timeline, check_caption_legibility), run in the background.
    Check
};
enum class MediaTaskState { Queued, Running, Succeeded, Failed, Cancelled };

struct MediaTaskSnapshot {
    Ulid id;
    MediaTaskKind kind = MediaTaskKind::Probe;
    MediaTaskState state = MediaTaskState::Queued;
    std::string label;
    std::string detail;
    double progress = 0.0;
    std::string error;
};

const char* MediaTaskKindName(MediaTaskKind kind);
const char* MediaTaskStateName(MediaTaskState state);

// RT3 -- on a series of 210 rushes 4K, a
// picture analysis of every rush held the word alignment and the
// transcription queued behind it, and was cancelled twice. Speech work --
// a transcription, a word alignment, the speech onsets, the voices of a
// rush -- is what every edit of an interview waits for; a picture analysis
// of many media is what can wait. So a queued picture analysis starts only
// once no other kind of task is queued, and a running one lets the speech
// tasks queued meanwhile run between two of its media
// (RunQueuedSpeechTasks). Every other kind keeps the order it came in:
// probes, thumbnails, exports and speech among themselves.
bool MediaTaskKindIsSpeech(MediaTaskKind kind);
// The picture analyses that make way between two media: shot quality,
// isolated frames, cut measures, person mattes.
bool MediaTaskKindYieldsToSpeech(MediaTaskKind kind);

class MediaTaskContext {
public:
    bool Cancelled() const;
    void SetProgress(double progress, std::string detail = {});
    // PRD16 -- ROADMAP.md. The flag Cancelled() reads, for work that hands
    // it on to code polling an atomic itself: Exporter::Run kills FFmpeg and
    // removes its partial file the moment it turns true. Lives as long as
    // the task.
    const std::atomic_bool* CancelFlag() const { return cancelled_.get(); }
    // #423 -- the same task's context, whose progress is also told to
    // `also`: what RunMediaTaskAndWait hands the work when its caller is
    // watched (MediaTaskWatch). Same flag, so the task is still the one its
    // manager knows (RunQueuedSpeechTasks).
    MediaTaskContext AlsoTelling(
        std::function<void(double, const std::string&)> also) const;

private:
    friend class MediaTaskManager;
    MediaTaskContext(std::shared_ptr<std::atomic_bool> cancelled,
                     std::function<void(double, std::string)> progress);
    std::shared_ptr<std::atomic_bool> cancelled_;
    std::function<void(double, std::string)> progress_;
};

class MediaTaskManager {
public:
    using Work = std::function<bool(MediaTaskContext&, std::string&)>;
    using Completion = std::function<void(const MediaTaskSnapshot&)>;

    explicit MediaTaskManager(size_t concurrency = 1);
    ~MediaTaskManager();
    MediaTaskManager(const MediaTaskManager&) = delete;
    MediaTaskManager& operator=(const MediaTaskManager&) = delete;

    // RT3 -- a queued picture analysis (MediaTaskKindYieldsToSpeech) starts
    // after every queued task of another kind; otherwise, the queue keeps
    // the order tasks came in.
    Ulid Enqueue(MediaTaskKind kind, std::string label, Work work,
                 Completion completion = {});
    bool Cancel(const Ulid& id);

    // RT3 -- runs, on the calling thread
    // and before returning, the speech tasks queued at this moment, in their
    // order, each to its end -- its completion included, as a worker runs
    // it. Called by a task's own work between two of its media, never
    // inside one: `current` is that work's context, whose task stays
    // Running, its detail saying it waits, while the others run. Tasks still
    // run one at a time on this thread -- the calling task is suspended,
    // not run beside them -- so whatever they write stays serialized. Does
    // nothing from a speech task's own work, once the manager is stopping,
    // or from outside a task of this manager. Returns how many ran.
    size_t RunQueuedSpeechTasks(const MediaTaskContext& current);
    void CancelAll();
    std::vector<MediaTaskSnapshot> Snapshot() const;
    bool WaitForIdle(int timeoutMilliseconds);

    // PERF-2026-09. Finished tasks used to be kept forever, and Snapshot()
    // copies every one of them -- four std::strings apiece -- under the same
    // mutex the workers take to report progress. The editor polls it on
    // every display tick, so importing a few hundred rushes turned an idle
    // window into a permanent 60 Hz copy of the whole session's history,
    // slowing the workers down alongside. Only the most recent finished
    // tasks are kept now; the oldest are dropped as new ones finish.
    //
    // The bound is generous on purpose: the editor reconciles finished tasks
    // against its own pending lists once per display tick, so a task would
    // have to be pushed out by this many newer *finished* tasks inside a
    // single tick to be missed -- which two worker threads doing FFmpeg work
    // cannot do.
    static constexpr size_t kRetainedFinishedTasks = 256;

private:
    struct Task;
    void WorkerLoop();
    // RT3 -- the next task to run, taken out of the queue: the first queued
    // that is not a picture analysis, else the first queued; with
    // `speechOnly`, the first speech task queued. Null when there is none.
    std::shared_ptr<Task> TakeNextLocked(bool speechOnly);
    // Runs one task taken out of the queue to its end; `lock` is held on
    // entry and on return, released while the work and the completion run.
    void RunTask(const std::shared_ptr<Task>& task,
                 std::unique_lock<std::mutex>& lock);
    bool IdleLocked() const;
    void PruneFinishedLocked();

    mutable std::mutex mutex_;
    std::condition_variable condition_;
    std::condition_variable idleCondition_;
    std::map<Ulid, std::shared_ptr<Task>> tasks_;
    std::vector<Ulid> queue_;
    std::vector<std::thread> workers_;
    bool stopping_ = false;
};

// CHAT-PARITE -- ROADMAP.md F2.4 and P7. The CLI and the MCP server run a
// transcription on a manager of their own and wait for it; the chat panel
// has to wait too, since a tool call answers with its result, but on the
// editor's manager: the transcription it starts then shows in the task bar
// and is cancelled there, like the one the Media menu starts, and the main
// thread never waits on Whisper.
constexpr int kMediaTaskWaitLimitMilliseconds = 24 * 60 * 60 * 1000;

// Runs `work` as one task of `manager` and blocks the calling thread until
// that task -- and only it; the manager's other tasks keep running -- has
// finished. Returns its final snapshot. Past `timeoutMilliseconds` the task
// is cancelled and still waited for, because a task's work usually refers
// to the caller's stack; the snapshot then reads Cancelled, with the error
// "timed out". Must not be called from one of `manager`'s own workers.
//
// `enqueued`, when given, receives the task's id as soon as it is queued,
// before the wait: the caller can then cancel that task, and only it, from
// another thread (visual QA of 19 September 2026: a transcription the chat
// started could not be stopped from the chat).
//
// #423 -- when the calling thread is watched (MediaTaskWatch), the task is
// cancelled within a twentieth of a second once the watch's flag turns
// true, and still waited for; the snapshot then reads Cancelled, without
// an error, as after a cancellation from the task bar. Each progress the
// work reports is told to the watch too.
MediaTaskSnapshot RunMediaTaskAndWait(
    MediaTaskManager& manager, MediaTaskKind kind, std::string label,
    MediaTaskManager::Work work,
    int timeoutMilliseconds = kMediaTaskWaitLimitMilliseconds,
    const std::function<void(const Ulid&)>& enqueued = {});

// Where a command runs its long media work. Empty means a private manager
// the command waits on; the app passes one that waits on its own.
using MediaTaskRunner = std::function<MediaTaskSnapshot(
    MediaTaskKind, std::string, MediaTaskManager::Work)>;

// #423 -- what a thread waiting on media work follows besides that work:
// a flag whose turning true cancels it, and where its progress is told as
// well. The MCP server sets one around a tools/call whose client can
// cancel it (ScopedMcpRequest, McpRequest.h): the export, transcription or
// check a direct call waits on then stops with the client's cancellation,
// and reports its progress to the client, wherever it runs -- on a manager
// of the command's own or on the window's, where the task bar shows it.
struct MediaTaskWatch {
    const std::atomic_bool* cancel = nullptr;
    // Called from the thread that runs the work.
    std::function<void(double progress, const std::string& detail)> progress;
};

// The watch set for the calling thread; nullptr when none is. A thread
// does not inherit it: the work waited on runs elsewhere, unwatched.
const MediaTaskWatch* CurrentMediaTaskWatch();

// Sets the calling thread's watch for its own lifetime.
class ScopedMediaTaskWatch {
public:
    explicit ScopedMediaTaskWatch(MediaTaskWatch watch);
    ~ScopedMediaTaskWatch();
    ScopedMediaTaskWatch(const ScopedMediaTaskWatch&) = delete;
    ScopedMediaTaskWatch& operator=(const ScopedMediaTaskWatch&) = delete;

private:
    MediaTaskWatch watch_;
    const MediaTaskWatch* previous_;
};

// #423 -- where work runs that a caller was handed no runner for: `runner`
// itself when there is one; with none, on a manager of its own that the
// caller waits on, when the calling thread is watched, so that the watch
// reaches the work (RunMediaTaskAndWait); empty otherwise, and the caller
// runs the work in place, unfollowed, as it always did. Call it, and the
// runner it returns, on the thread whose watch counts.
MediaTaskRunner WatchedMediaTaskRunner(const MediaTaskRunner& runner);
