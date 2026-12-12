#include "PendingMediaTasks.h"

namespace ui::media_tasks {

namespace {

// French plurals of the media panel: « 1 introuvable », « 2 introuvables ».
std::string Counted(size_t count, const std::string& word) {
    return std::to_string(count) + " " + word + (count == 1 ? "" : "s");
}

}  // namespace

std::vector<Ulid> ForgetTranscriptionsOfMedia(
    std::map<Ulid, PendingTranscription>& pending,
    std::map<Ulid, PendingTimelineTranscription>& timelines,
    const std::set<Ulid>& media) {
    std::vector<Ulid> forgotten;
    for (auto task = pending.begin(); task != pending.end();) {
        if (media.count(task->second.media_id) == 0) {
            ++task;
            continue;
        }
        forgotten.push_back(task->first);
        const Ulid& batchId = task->second.batch_id;
        if (!batchId.empty()) {
            const auto batch = timelines.find(batchId);
            if (batch != timelines.end()) {
                batch->second.task_ids.erase(task->first);
                batch->second.error = kRelinkedDuringTranscription;
            }
        }
        task = pending.erase(task);
    }
    return forgotten;
}

std::string BatchRelinkSearchLine(size_t offline) {
    return "Recherche de " + Counted(offline, "média") + " offline…";
}

std::string BatchRelinkSummary(size_t relinked, const BatchRelinkResult& result,
                               bool audioReady) {
    const std::string others = Counted(result.unmatched, "introuvable") +
                               " · " + Counted(result.ambiguous, "ambigu") +
                               " · " +
                               Counted(result.incompatible, "incompatible");
    if (relinked == 0) return "Aucun média reconnecté · " + others;
    return Counted(relinked, "média") + " reconnecté" +
           (relinked == 1 ? "" : "s") + " · " + others +
           (audioReady ? "" : " · audio indisponible");
}

}  // namespace ui::media_tasks
