#include "TranscriptionTasks.h"

#include "ClipEnabled.h"

#include <algorithm>

namespace ui::transcription_tasks {

namespace {

const char* Plural(size_t count) { return count == 1 ? "" : "s"; }

// The cues in timeline order, refused when none or when two overlap, and
// the track that holds them added above every track of the sequence.
SubtitleTrackPlan PlanOf(const Document& document,
                         std::vector<SubtitleCue> cues) {
    std::stable_sort(cues.begin(), cues.end(),
                     [](const SubtitleCue& left, const SubtitleCue& right) {
                         return left.timeline_in < right.timeline_in;
                     });
    SubtitleTrackPlan plan;
    plan.cues = std::move(cues);
    if (plan.cues.empty()) {
        plan.refusal = SubtitleTrackRefusal::NoCue;
        return plan;
    }
    for (size_t index = 1; index < plan.cues.size(); ++index) {
        const SubtitleCue& previous = plan.cues[index - 1];
        if (plan.cues[index].timeline_in <
            previous.timeline_in.add(previous.duration)) {
            plan.refusal = SubtitleTrackRefusal::Overlap;
            return plan;
        }
    }
    plan.operation = SubtitleTrackAbove(document, plan.cues);
    return plan;
}

}  // namespace

AddTrackOperation SubtitleTrackAbove(const Document& document,
                                     const std::vector<SubtitleCue>& cues) {
    int32_t trackIndex = 0;
    for (const DocumentTrack& track : document.sequence.tracks)
        trackIndex = std::max(trackIndex, track.index + 1);
    return BuildSubtitleTrackEdit(cues, trackIndex);
}

std::set<Ulid> HeardTimelineMedia(const Document& document) {
    std::set<Ulid> media;
    for (const DocumentTrack& track : document.sequence.tracks) {
        if (!AudioTrackIsHeard(document.sequence, track)) continue;
        for (const DocumentClip& clip : track.clips) {
            if (!ClipIsHeard(clip)) continue;
            const LibraryMedia* found =
                document.FindLibraryMedia(clip.source_id);
            if (found != nullptr && found->has_audio)
                media.insert(clip.source_id);
        }
    }
    return media;
}

bool AnyTranscriptionOf(const std::map<Ulid, PendingTranscription>& pending,
                        const std::set<Ulid>& media) {
    return std::any_of(pending.begin(), pending.end(), [&](const auto& item) {
        return media.count(item.second.media_id) != 0;
    });
}

std::filesystem::path TranscriptPath(const std::filesystem::path& projectPath,
                                     const Ulid& mediaId) {
    return projectPath.parent_path() / ".cutmachine" / "transcripts" /
           (mediaId + ".json");
}

std::optional<std::filesystem::path> MatchingCachedTranscript(
    const std::filesystem::path& projectPath, const Ulid& mediaId,
    const WhisperSettings* known) {
    if (known == nullptr) return std::nullopt;
    const std::filesystem::path path = TranscriptPath(projectPath, mediaId);
    Transcript cached;
    std::string error;
    if (LoadAudioTranscript(path.string(), cached, error) &&
        TranscriptCacheMatches(cached, mediaId, *known))
        return path;
    return std::nullopt;
}

bool SettleBatchTask(std::map<Ulid, PendingTimelineTranscription>& timelines,
                     const PendingTranscription& pending, const Ulid& taskId,
                     MediaTaskState state, const std::string& error) {
    if (pending.batch_id.empty()) return false;
    const auto batch = timelines.find(pending.batch_id);
    // A batch already gone takes nothing more, and says nothing either: the
    // task belonged to it.
    if (batch == timelines.end()) return true;
    batch->second.task_ids.erase(taskId);
    if (state == MediaTaskState::Cancelled)
        batch->second.error = "timeline transcription cancelled";
    else if (state != MediaTaskState::Succeeded)
        batch->second.error = error;
    return true;
}

SubtitleTrackPlan SubtitleTrackOfMedia(const Document& document,
                                       const Transcript& transcript,
                                       const Ulid& mediaId) {
    std::vector<SubtitleCue> cues;
    for (const DocumentTrack& track : document.sequence.tracks) {
        if (track.kind != "video") continue;
        for (const DocumentClip& clip : track.clips) {
            if (clip.source_id != mediaId) continue;
            std::vector<SubtitleCue> clipCues;
            std::string ignored;
            if (SubtitleCuesForClip(transcript, clip, clipCues, ignored))
                cues.insert(cues.end(), clipCues.begin(), clipCues.end());
        }
    }
    return PlanOf(document, std::move(cues));
}

SubtitleTrackPlan SubtitleTrackOfTimeline(
    const Document& document, const std::map<Ulid, Transcript>& transcripts) {
    std::vector<SubtitleCue> cues;
    for (const DocumentTrack& track : document.sequence.tracks) {
        if (!AudioTrackIsHeard(document.sequence, track)) continue;
        for (const DocumentClip& clip : track.clips) {
            if (!ClipIsHeard(clip)) continue;
            const auto transcript = transcripts.find(clip.source_id);
            if (transcript == transcripts.end()) continue;
            std::vector<SubtitleCue> clipCues;
            std::string ignored;
            if (SubtitleCuesForClip(transcript->second, clip, clipCues,
                                    ignored))
                cues.insert(cues.end(), clipCues.begin(), clipCues.end());
        }
    }
    return PlanOf(document, std::move(cues));
}

std::string TimelineTranscriptionStartLine(size_t sources) {
    return "Transcription de la timeline · " + std::to_string(sources) +
           " source" + Plural(sources) + "…";
}

std::string MediaSubtitlesLine(size_t cues) {
    return "Transcript prêt · " + std::to_string(cues) + " sous-titre" +
           Plural(cues) + " ajouté" + Plural(cues) + " sur S1";
}

std::string TimelineSubtitlesLine(size_t cues) {
    return "Timeline transcrite · " + std::to_string(cues) + " sous-titre" +
           Plural(cues) + " sur S1";
}

}  // namespace ui::transcription_tasks
