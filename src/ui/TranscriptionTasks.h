#pragma once

// DC3 -- docs/roadmap/DECOUPAGE-2026-10.md. What the window's « Transcrire »
// actions decide before and after their Whisper tasks, none of which needs
// AppKit: which rushes a timeline transcription reads, whether a rush's
// cached transcript answers the request, what an ended task does to its
// timeline batch, the subtitle track S1 built from the transcripts, and the
// counted lines of the media panel. It was written in the window's
// transcription handlers, twice for the cues and the mute and solo rule,
// and the window test never runs them (relevé du 18 novembre 2026); it is
// plain C++, and tests/transcription_tasks_tests.cc runs it. The window
// keeps the task books (AppState, PendingMediaTasks.h), the tasks
// themselves and the lines it shows.

#include "Document.h"
#include "MediaTaskManager.h"
#include "Operations.h"
#include "PendingMediaTasks.h"
#include "Subtitles.h"
#include "Transcription.h"
#include "Ulid.h"

#include <cstddef>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace ui::transcription_tasks {

// The rushes « Transcrire la timeline » reads: every clip heard on an audio
// track (AudioTrackIsHeard, ClipIsHeard: mute, solo, a disabled clip) whose
// media has a sound.
std::set<Ulid> HeardTimelineMedia(const Document& document);

// Whether one of `media` already has a transcription in `pending`.
bool AnyTranscriptionOf(const std::map<Ulid, PendingTranscription>& pending,
                        const std::set<Ulid>& media);

// A rush's transcript file under the project's folder:
// `<folder>/.cutmachine/transcripts/<media>.json`.
std::filesystem::path TranscriptPath(const std::filesystem::path& projectPath,
                                     const Ulid& mediaId);

// The cached transcript of `mediaId` when it answers `known` exactly
// (TranscriptCacheMatches), or nullopt. With no known settings there is no
// answer here: the decoding profile is part of the cache's identity, and
// when only reading the weights tells it, the task does, then reuses the
// cache that matches.
std::optional<std::filesystem::path> MatchingCachedTranscript(
    const std::filesystem::path& projectPath, const Ulid& mediaId,
    const WhisperSettings* known);

// A transcription task that ended, taken out of the book. One that belongs
// to a timeline transcription leaves its batch, whose error becomes « timeline
// transcription cancelled » or the task's own error, and true is returned:
// the batch says the outcome once all its tasks have ended. False for a
// rush transcribed alone, or a batch already gone: the caller says it.
bool SettleBatchTask(std::map<Ulid, PendingTimelineTranscription>& timelines,
                     const PendingTranscription& pending, const Ulid& taskId,
                     MediaTaskState state, const std::string& error);

// What stops a subtitle track from being made.
enum class SubtitleTrackRefusal {
    None,
    // No word falls in a clip of the timeline.
    NoCue,
    // Two cues overlap: one track S1 cannot hold them.
    Overlap,
};

// The subtitle track S1 made from transcripts: its cues in timeline order,
// and, unless refused, the track added above every other one.
struct SubtitleTrackPlan {
    SubtitleTrackRefusal refusal = SubtitleTrackRefusal::None;
    std::vector<SubtitleCue> cues;
    std::optional<AddTrackOperation> operation;
};

// The subtitle track that holds `cues`, added above every track of the
// sequence: S1 from a transcription, or a SubRip file imported
// (WindowCommands.h).
AddTrackOperation SubtitleTrackAbove(const Document& document,
                                     const std::vector<SubtitleCue>& cues);

// From one rush's transcript, the cues of its clips on the video tracks
// (« Transcrire avec Whisper… » on a rush of the browser).
SubtitleTrackPlan SubtitleTrackOfMedia(const Document& document,
                                       const Transcript& transcript,
                                       const Ulid& mediaId);

// From a timeline transcription's transcripts, keyed by media, the cues of
// the clips heard on its audio tracks.
SubtitleTrackPlan SubtitleTrackOfTimeline(
    const Document& document, const std::map<Ulid, Transcript>& transcripts);

// « Transcription de la timeline · 2 sources… »
std::string TimelineTranscriptionStartLine(size_t sources);

// « Transcript prêt · 3 sous-titres ajoutés sur S1 »
std::string MediaSubtitlesLine(size_t cues);

// « Timeline transcrite · 3 sous-titres sur S1 »
std::string TimelineSubtitlesLine(size_t cues);

}  // namespace ui::transcription_tasks
