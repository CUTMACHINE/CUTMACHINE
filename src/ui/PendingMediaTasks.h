#pragma once

// DC3 -- docs/roadmap/DECOUPAGE-2026-10.md. The window's book of the media
// tasks it runs in the background (MediaTaskManager.h), each keyed by its
// task's ULID, and what a relink does to it: a task derived from a rush's
// old file is forgotten and cancelled before it lands on the new one. This
// was written out four times in each of the window's two relink handlers,
// which the window test never runs; it is plain C++ and
// tests/pending_media_tasks_tests.cc runs it. The window keeps the maps
// (AppState) and cancels what these functions hand back.

#include "EffectsLibrary.h"
#include "MediaRelink.h"
#include "Stabilization.h"
#include "Ulid.h"

#include <cstddef>
#include <filesystem>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

struct PendingProxy {
    Ulid media_id;
    std::filesystem::path absolute_path;
};

struct PendingWaveform {
    Ulid media_id;
    std::filesystem::path absolute_path;
};

struct PendingThumbnail {
    Ulid media_id;
    std::filesystem::path absolute_path;
};

struct PendingTranscription {
    Ulid media_id;
    Ulid timeline_id;
    Ulid batch_id;
    std::filesystem::path absolute_path;
    // AL4 -- « Transcrire les hésitations (français)… »: a failure is shown
    // as the refusal it is.
    bool hesitations = false;
};

// IE5 -- docs/roadmap/INSPECTEUR-2026-11.md. An effect of the Effets tab
// whose analysis runs in the background (EffectsLibrary.h, DropAnalysis):
// the effect, the timeline and clip it was dropped on, and, for the
// stabilisation, the motion the task reads into. The edit is built when the
// task ends, on the document as it is then (EditAfterAnalysis).
struct PendingEffectAnalysis {
    std::string effect_id;
    Ulid timeline_id;
    Ulid clip_id;
    // What the task reads, as the clip was at the drop: the edit is refused
    // if the clip no longer shows it.
    ui::effects::AnalysedSource source;
    std::shared_ptr<std::vector<StabilizationSample>> motion;
};

struct PendingTimelineTranscription {
    Ulid timeline_id;
    std::set<Ulid> task_ids;
    std::map<Ulid, std::filesystem::path> transcript_paths;
    std::string error;
    bool hesitations = false;
};

namespace ui::media_tasks {

// What a timeline transcription says when one of its rushes is relinked
// while it runs: it will not complete.
inline constexpr const char* kRelinkedDuringTranscription =
    "source relinked during timeline transcription";

// Forgets the tasks of `pending` (a proxy, waveform or thumbnail book)
// derived from one of `media`, and returns their ids, in the book's order,
// for the caller to cancel.
template <typename Pending>
std::vector<Ulid> ForgetTasksOfMedia(std::map<Ulid, Pending>& pending,
                                     const std::set<Ulid>& media) {
    std::vector<Ulid> forgotten;
    for (auto task = pending.begin(); task != pending.end();) {
        if (media.count(task->second.media_id) != 0) {
            forgotten.push_back(task->first);
            task = pending.erase(task);
        } else {
            ++task;
        }
    }
    return forgotten;
}

// The same for transcriptions. One that belongs to a timeline transcription
// also leaves its batch, which records kRelinkedDuringTranscription.
std::vector<Ulid> ForgetTranscriptionsOfMedia(
    std::map<Ulid, PendingTranscription>& pending,
    std::map<Ulid, PendingTimelineTranscription>& timelines,
    const std::set<Ulid>& media);

// « Recherche de 2 médias offline… »: the media panel's line while a folder
// is searched.
std::string BatchRelinkSearchLine(size_t offline);

// The line once the search has been applied: « 2 médias reconnectés · 1
// introuvable · 0 ambigus · 0 incompatibles » (a count other than one takes
// the plural, as the window always wrote it), or « Aucun média reconnecté
// · … » when nothing was. `audioReady` false says the sound could not be
// reopened on the relinked files.
std::string BatchRelinkSummary(size_t relinked, const BatchRelinkResult& result,
                               bool audioReady);

}  // namespace ui::media_tasks
