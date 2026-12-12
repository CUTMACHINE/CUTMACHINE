#pragma once

#include "Document.h"
#include "MediaTaskManager.h"
#include "Transcription.h"

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

// B7 -- ROADMAP.md. The exporter's audio filter graph is the authoritative
// description of what a timeline sounds like. This plan keeps the analogous
// decode route inspectable and lets transcription consume its PCM directly,
// never through a caller-visible movie or temporary project.
struct TimelineAudioResources;

struct TimelineAudioPlan {
    std::vector<std::string> ffmpeg_arguments;
    // ITW8 -- the same assembly, for a caller that needs another output
    // than Whisper's mono 16 kHz: every input option, and the graph whose
    // [audio] pad is the stereo 48 kHz mix after the export's limiter.
    std::vector<std::string> input_arguments;
    std::string filter_graph;
    RationalTime duration{0, 1};
    size_t audio_clips = 0;
    std::vector<Ulid> motion_clips;
    // Changes with an audible clip's bounds, placement, gain, fades, speed,
    // resolved source path, source rate/duration and file size/mtime. Stored
    // as Transcript::media_id alongside model and language; the mix version
    // also invalidates older decode pipelines.
    std::string cache_identity;
    // B7 -- lazily rendered motion sound. Copies share its private files;
    // the last owner removes them on success, failure or cancellation.
    std::shared_ptr<TimelineAudioResources> resources;
};

// ITW3 -- ROADMAP.md. One cache per reading: a verbatim transcription no
// longer overwrites the standard one, so the two readings a word check
// relies on can coexist. `cacheDirectory` is the project's `.cutmachine`.
std::filesystem::path TimelineTranscriptCachePath(
    const std::filesystem::path& cacheDirectory, const Ulid& timelineId,
    bool verbatim,
    WhisperDecodingProfile profile = WhisperDecodingProfile::Default);

// FIABILITE-2026-10 -- delivery inspection may ask whether any mix plays;
// allowEmpty returns a plan with zero audio_clips without transcribing it.
bool BuildTimelineAudioPlan(const Document& document,
                            const std::filesystem::path& projectPath,
                            TimelineAudioPlan& plan, std::string& error,
                            bool allowEmpty = false);

// B7 -- materialize only the motion sound inputs, without drawing video.
// Call before consuming either argument vector; a cache hit needs no files.
bool PrepareTimelineAudio(const TimelineAudioPlan& plan, std::string& error);

// Transcribes the audible audio arrangement, atomically caching the normal
// Transcript under `cachePath`. Cache identity includes the exact audio edit;
// settings include model, language and verbatim mode.
bool TranscribeTimelineAudio(const Document& document,
                             const std::filesystem::path& projectPath,
                             const std::filesystem::path& cachePath,
                             const WhisperSettings& settings,
                             MediaTaskContext& context, Transcript& transcript,
                             bool& cacheHit, std::string& error);
