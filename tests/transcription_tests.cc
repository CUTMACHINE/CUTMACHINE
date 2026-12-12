#include "Document.h"
#include "EditLog.h"
#include "MediaTaskManager.h"
#include "MotionDocument.h"
#include "Operations.h"
#include "TimelineTranscription.h"
#include "Transcription.h"

#include <unistd.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "TestSupport.h"

namespace {

std::string Quote(const std::filesystem::path& path) {
    std::string result = "'";
    for (char character : path.string())
        result += character == '\'' ? "'\\''" : std::string(1, character);
    return result + "'";
}

// IA1 -- ROADMAP.md. Test the signal supplied to Whisper independently of
// inference, so an inaudible word cannot survive through a stale mix/cache.
Document TimelineAudioDocument(const std::string& mediaPath) {
    Document document;
    const Ulid sourceId = GenerateUlid();
    document.sequence.frame_rate = {25, 1};
    document.sources = {{sourceId, mediaPath, {25, 1}, {25, 25}}};
    document.sequence.tracks = {
        {GenerateUlid(),
         "audio",
         0,
         {{GenerateUlid(), sourceId, {0, 25}, {25, 25}, {10, 25}, true}}},
    };
    return document;
}

bool DecodeTimelineAudioForTest(const Document& document,
                                const std::filesystem::path& project,
                                const std::string& ffmpegPath,
                                std::vector<float>& samples,
                                std::string& error) {
    TimelineAudioPlan plan;
    if (!BuildTimelineAudioPlan(document, project, plan, error) ||
        !PrepareTimelineAudio(plan, error))
        return false;
    std::atomic_bool finished{false};
    bool decoded = false;
    bool idle = false;
    {
        MediaTaskManager manager;
        manager.Enqueue(MediaTaskKind::Transcription, "timeline PCM fixture",
                        [&](MediaTaskContext& context, std::string& taskError) {
                            decoded = DecodeFfmpegAudioToPcm16k(
                                ffmpegPath, plan.ffmpeg_arguments, context,
                                samples, taskError);
                            error = taskError;
                            finished.store(true);
                            return decoded;
                        });
        idle = manager.WaitForIdle(30000);
        if (!idle) manager.CancelAll();
        // Join before inspecting captured state, including on timeout.
    }
    if (!idle) error = "timeline PCM decode timed out";
    return idle && finished.load() && decoded;
}

double PcmRms(const std::vector<float>& samples, size_t begin, size_t end) {
    if (begin >= end || end > samples.size())
        throw std::out_of_range("PCM measurement exceeds decoded samples");
    double energy = 0.0;
    for (size_t index = begin; index < end; ++index)
        energy += static_cast<double>(samples[index]) * samples[index];
    return std::sqrt(energy / static_cast<double>(end - begin));
}

// A single video track holding one clip whose source is `sourceId`, spanning
// [0, duration) of a source with the given duration and rate. Mirrors
// edit_tests.cc's EditDocument() fixture convention.
Document WordDocument(const Ulid& sourceId, const RationalTime& sourceInStart,
                      const RationalTime& clipDuration) {
    Document document;
    document.sources = {
        {sourceId, "A.MP4", {25, 1}, {10000, 25}},
    };
    document.sequence.tracks = {
        {"01K30000000000000000000001",
         "video",
         0,
         {
             {"01K30000000000000000000002",
              sourceId,
              sourceInStart,
              clipDuration,
              {0, 25}},
             {"01K30000000000000000000003",
              sourceId,
              {0, 25},
              {50, 25},
              {clipDuration.value, clipDuration.rate}},
         }},
    };
    return document;
}

Transcript FiveWordTranscript(const Ulid& mediaId) {
    Transcript transcript;
    transcript.media_id = mediaId;
    transcript.whisper_model = "ggml-base.en.bin";
    transcript.source_rate = {25, 1};
    // Five words, each 20 frames long at 25fps, back-to-back starting at
    // frame 0: [0,20) [20,40) [40,60) [60,80) [80,100).
    for (int index = 0; index < 5; ++index) {
        transcript.words.push_back({"word" + std::to_string(index),
                                    RationalTime{index * 20, 25},
                                    RationalTime{index * 20 + 20, 25}});
    }
    return transcript;
}

bool Apply(EditLog& log, Document& document, Operation operation,
           const std::string& label) {
    EditError error = EditError::None;
    std::string message;
    const bool result =
        log.Apply(document, std::move(operation), error, message);
    Check(result,
          label + " failed with " + EditErrorName(error) + ": " + message);
    return result;
}

}  // namespace

int main() {
    Test("B7 plans the exact audible timeline and invalidates its cache", [] {
        Document document;
        document.sequence.id = "01K300000000000000000000D1";
        document.sequence.frame_rate = {25, 1};
        document.sources = {
            {"01K300000000000000000000D2", "Media/one.wav", {25, 1}, {100, 25}},
            {"01K300000000000000000000D3", "Media/two.wav", {25, 1}, {100, 25}},
        };
        document.sequence.tracks = {
            {"01K300000000000000000000D4",
             "audio",
             1,
             {{"01K300000000000000000000D5",
               "01K300000000000000000000D2",
               {10, 25},
               {25, 25},
               {0, 25}},
              {"01K300000000000000000000D6",
               "01K300000000000000000000D3",
               {5, 25},
               {10, 25},
               {30, 25}}}},
        };
        TimelineAudioPlan first;
        std::string error;
        const std::filesystem::path project =
            std::filesystem::temp_directory_path() /
            "B7.cutmachine-project/project.cutmachine.json";
        Check(BuildTimelineAudioPlan(document, project, first, error) &&
                  first.audio_clips == 2 &&
                  first.duration == RationalTime{40, 25} &&
                  first.ffmpeg_arguments.back() == "pipe:1" &&
                  first.cache_identity.find(document.sequence.id) !=
                      std::string::npos,
              "the audio plan preserves two source-bounded clips, their gap "
              "and a pipe-only output: " +
                  error);
        const auto graph =
            std::find(first.ffmpeg_arguments.begin(),
                      first.ffmpeg_arguments.end(), "-filter_complex");
        Check(graph != first.ffmpeg_arguments.end() &&
                  graph + 1 != first.ffmpeg_arguments.end() &&
                  (graph + 1)->find("adelay=57600S") != std::string::npos &&
                  (graph + 1)->find("amix=inputs=2") != std::string::npos,
              "the second clip is placed at frame 30 on the 48 kHz mix grid");

        const std::string originalIdentity = first.cache_identity;
        document.sequence.tracks[0].clips[0].duration = {24, 25};
        TimelineAudioPlan trimmed;
        Check(BuildTimelineAudioPlan(document, project, trimmed, error) &&
                  trimmed.cache_identity != originalIdentity,
              "changing an audible source bound invalidates the timeline "
              "transcript cache: " +
                  error);
        document.sequence.tracks[0].clips[0].duration = {25, 25};
        document.sequence.tracks[0].clips[1].timeline_in = {31, 25};
        TimelineAudioPlan moved;
        Check(BuildTimelineAudioPlan(document, project, moved, error) &&
                  moved.cache_identity != originalIdentity,
              "changing audible placement invalidates the timeline transcript "
              "cache: " +
                  error);
    });

    Test(
        "IA1 gain and each fade independently invalidate transcript cache", [] {
            Document document = TimelineAudioDocument("tone.wav");
            const std::filesystem::path project =
                std::filesystem::temp_directory_path() / "IA1-project.json";
            std::string error;
            TimelineAudioPlan original;
            const bool planned =
                BuildTimelineAudioPlan(document, project, original, error);
            Check(planned, "baseline audio plan builds: " + error);
            if (!planned) return;
            const auto checkIdentity = [&](bool changed,
                                           const std::string& label) {
                TimelineAudioPlan candidate;
                const bool built =
                    BuildTimelineAudioPlan(document, project, candidate, error);
                Check(built && (candidate.cache_identity !=
                                original.cache_identity) == changed,
                      label + ": " + error);
            };
            DocumentClip& clip = document.sequence.tracks[0].clips[0];
            clip.audio_gain_db = {-20, 1};
            checkIdentity(true, "gain alone invalidates the transcript");
            clip.audio_gain_db = {0, 1};
            checkIdentity(false, "restoring gain restores cache identity");
            clip.audio_fade_in = {1, 5};
            checkIdentity(true, "fade-in alone invalidates the transcript");
            clip.audio_fade_in = {0, 1};
            checkIdentity(false, "restoring fade-in restores cache identity");
            clip.audio_fade_out = {1, 5};
            checkIdentity(true, "fade-out alone invalidates the transcript");
            clip.audio_fade_out = {0, 1};
            checkIdentity(false, "restoring fade-out restores cache identity");
        });

    Test("B7: source identity invalidates the timeline transcript", [] {
        const auto root = std::filesystem::temp_directory_path() /
                          (GenerateUlid() + "-timeline-source-identity");
        std::filesystem::create_directories(root);
        const auto file = root / "voice.wav";
        std::ofstream(file) << "original audio";
        Document document = TimelineAudioDocument("voice.wav");
        const auto project = root / "project.json";
        TimelineAudioPlan original;
        std::string error;
        Check(BuildTimelineAudioPlan(document, project, original, error),
              "the original source is planned: " + error);
        const auto changed = [&](const std::string& label) {
            TimelineAudioPlan plan;
            Check(BuildTimelineAudioPlan(document, project, plan, error) &&
                      plan.cache_identity != original.cache_identity,
                  label + ": " + error);
        };
        document.sources[0].path = "replacement.wav";
        changed("relinking the same source ID invalidates its cached words");
        document.sources[0].path = "voice.wav";
        document.sources[0].rate = {50, 1};
        changed("a new source frame grid invalidates the cached words");
        document.sources[0].rate = {25, 1};
        document.sources[0].duration = {50, 25};
        changed("reprobing a new source duration invalidates the cached words");
        document.sources[0].duration = {25, 25};
        const auto stamp = std::filesystem::last_write_time(file);
        std::ofstream(file) << "replaced audio";
        std::filesystem::last_write_time(file, stamp + std::chrono::seconds(2));
        changed(
            "replacing bytes at the same path invalidates the cached words");
        std::ofstream(file) << "a longer replacement recording";
        std::filesystem::last_write_time(file, stamp);
        changed("a new file size invalidates even with a preserved timestamp");
        std::filesystem::remove_all(root);
    });

    Test(
        "B7: a relink cannot return the previous recording's cached words", [] {
            const auto root = std::filesystem::temp_directory_path() /
                              (GenerateUlid() + "-timeline-relink-cache");
            std::filesystem::create_directories(root);
            const auto project = root / "project.json";
            const auto cache = root / "transcript.json";
            Document document = TimelineAudioDocument("previous.wav");
            TimelineAudioPlan plan;
            std::string error;
            Check(BuildTimelineAudioPlan(document, project, plan, error),
                  "the original source is planned: " + error);
            WhisperSettings settings;
            settings.whisper_model_path = (root / "no-model.bin").string();
            settings.ffmpeg_path = (root / "no-ffmpeg").string();
            Transcript cached;
            cached.media_id = plan.cache_identity;
            cached.whisper_model = "no-model.bin";
            cached.source_rate = {25, 1};
            cached.words = {{"previous recording", {0, 25}, {10, 25}}};
            Check(SaveAudioTranscript(cache.string(), cached, error),
                  "the old transcript is cached: " + error);
            document.sources[0].path = "replacement.wav";
            bool hit = true;
            Transcript returned;
            MediaTaskManager manager;
            const auto result = RunMediaTaskAndWait(
                manager, MediaTaskKind::Transcription, "cache regression",
                [&](MediaTaskContext& context, std::string& detail) {
                    return TranscribeTimelineAudio(document, project, cache,
                                                   settings, context, returned,
                                                   hit, detail);
                });
            Check(
                result.state == MediaTaskState::Failed && !hit &&
                    returned.words.empty(),
                "the missing replacement decoder is refused, never a cache hit "
                "on the old recording");
            std::filesystem::remove_all(root);
        });

    Test("RoundToSourceFrame rounds outward and is exact on frame boundaries",
         [] {
             const MediaRate rate25{25, 1};
             // 37 centiseconds at 25fps = 9.25 frames: floor=9, ceil=10.
             const RationalTime midway{37, 100};
             Check(RoundToSourceFrame(midway, rate25, false) ==
                       (RationalTime{9, 25}),
                   "rounds down to the containing frame");
             Check(RoundToSourceFrame(midway, rate25, true) ==
                       (RationalTime{10, 25}),
                   "rounds up to the following frame");
             // Exactly on a frame boundary: both directions return it as-is,
             // no drift introduced by an unnecessary rounding.
             const RationalTime onBoundary{40, 100};  // 10 frames at 25fps
             Check(RoundToSourceFrame(onBoundary, rate25, false) ==
                       (RationalTime{10, 25}),
                   "exact boundary rounds down to itself");
             Check(RoundToSourceFrame(onBoundary, rate25, true) ==
                       (RationalTime{10, 25}),
                   "exact boundary rounds up to itself, not the next frame");
             // A fractional frame rate (NTSC-style 30000/1001) exercises the
             // to_frames(num, den) path, not just the common den=1 case.
             const MediaRate ntsc{30000, 1001};
             const RationalTime ntscTime{123, 100};
             const RationalTime down =
                 RoundToSourceFrame(ntscTime, ntsc, false);
             const RationalTime up = RoundToSourceFrame(ntscTime, ntsc, true);
             Check(down.rate == 30000 && up.rate == 30000,
                   "fractional frame rate output uses the frame numerator as "
                   "its RationalTime rate");
             Check(down <= ntscTime && up >= ntscTime,
                   "outward rounding never moves a boundary inward");
         });

    Test("ResolveWordRemoval turns word indices into exact source ranges", [] {
        const Ulid sourceId = "01K30000000000000000000009";
        const Transcript transcript = FiveWordTranscript(sourceId);
        DocumentClip clip;
        clip.id = "01K3000000000000000000000A";
        clip.source_id = sourceId;
        clip.source_in = {0, 25};
        clip.duration = {100, 25};

        RemoveWordsOperation operation;
        std::string error;
        const bool resolvedInterior = ResolveWordRemoval(
            clip, transcript, {{1, 2}}, {5, 25}, {}, operation, error);
        Check(resolvedInterior,
              "resolves a valid interior word range: " + error);
        Check(operation.clip_id == clip.id, "operation targets the right clip");
        Check(operation.ranges.size() == 1 &&
                  operation.ranges[0].source_start == (RationalTime{20, 25}) &&
                  operation.ranges[0].source_end == (RationalTime{60, 25}),
              "range spans word 1's start through word 2's end");
        Check(operation.gap_padding == (RationalTime{5, 25}),
              "gap padding is carried through unchanged");

        RemoveWordsOperation multi;
        const bool resolvedDisjoint = ResolveWordRemoval(
            clip, transcript, {{0, 0}, {3, 4}}, {0, 1}, {}, multi, error);
        Check(resolvedDisjoint, "resolves two disjoint word ranges: " + error);
        Check(multi.ranges.size() == 2 &&
                  multi.ranges[0].source_end <= multi.ranges[1].source_start,
              "resolved ranges stay in ascending, non-overlapping order");

        RemoveWordsOperation mismatch;
        Transcript wrongMedia = transcript;
        wrongMedia.media_id = "01K3000000000000000000000Z";
        Check(!ResolveWordRemoval(clip, wrongMedia, {{0, 0}}, {0, 1}, {},
                                  mismatch, error),
              "rejects a transcript for a different source");

        RemoveWordsOperation outOfBounds;
        Check(!ResolveWordRemoval(clip, transcript, {{4, 10}}, {0, 1}, {},
                                  outOfBounds, error),
              "rejects an out-of-bounds word index");

        RemoveWordsOperation unsorted;
        Check(!ResolveWordRemoval(clip, transcript, {{2, 3}, {0, 1}}, {0, 1},
                                  {}, unsorted, error),
              "rejects word ranges that are not sorted ascending");

        RemoveWordsOperation overlapping;
        Check(!ResolveWordRemoval(clip, transcript, {{0, 2}, {2, 3}}, {0, 1},
                                  {}, overlapping, error),
              "rejects word ranges that overlap on a shared word index");
    });

    Test(
        "LoadAudioTranscript accepts a well-formed cache and rejects a "
        "malformed one",
        [] {
            const std::filesystem::path root =
                std::filesystem::temp_directory_path() /
                (GenerateUlid() + "-transcript-cache");
            std::filesystem::create_directories(root);

            const std::filesystem::path good = root / "good.transcript";
            std::ofstream(good)
                << "{\"version\":1,\"media_id\":\"01K300000000000000000000AA\","
                   "\"whisper_model\":\"ggml-base.en.bin\","
                   "\"verbatim\":true,\"source_rate\":{"
                   "\"num\":25,\"den\":1},\"words\":["
                   "{\"text\":\"hi\",\"start\":{\"value\":0,\"rate\":25},"
                   "\"end\":{\"value\":10,\"rate\":25}},"
                   "{\"text\":\"there\",\"start\":{\"value\":10,\"rate\":25},"
                   "\"end\":{\"value\":25,\"rate\":25}}]}\n";
            Transcript parsed;
            std::string error;
            const bool loadedGood =
                LoadAudioTranscript(good.string(), parsed, error);
            Check(loadedGood, "loads a well-formed transcript cache: " + error);
            Check(parsed.words.size() == 2 && parsed.words[0].text == "hi" &&
                      parsed.source_rate.num == 25 && parsed.verbatim &&
                      parsed.language == "auto",
                  "parsed transcript matches the cache contents exactly");

            const std::filesystem::path rounded =
                root / "legacy-rounded.transcript";
            std::ofstream(rounded)
                << "{\"version\":1,\"media_id\":\"01K300000000000000000000AA\","
                   "\"whisper_model\":\"ggml-base.en.bin\",\"source_rate\":{"
                   "\"num\":25,\"den\":1},\"words\":["
                   "{\"text\":\"first\",\"start\":{\"value\":0,\"rate\":25},"
                   "\"end\":{\"value\":3,\"rate\":25}},"
                   "{\"text\":\"tiny\",\"start\":{\"value\":2,\"rate\":25},"
                   "\"end\":{\"value\":2,\"rate\":25}},"
                   "{\"text\":\"next\",\"start\":{\"value\":2,\"rate\":25},"
                   "\"end\":{\"value\":5,\"rate\":25}}]}\n";
            Transcript normalized;
            Check(LoadAudioTranscript(rounded.string(), normalized, error) &&
                      normalized.words.size() == 2 && !normalized.verbatim &&
                      normalized.words[0].end == RationalTime{3, 25} &&
                      normalized.words[1].start == RationalTime{3, 25} &&
                      normalized.words[1].text == "tiny next",
                  "normalizes legacy frame collisions without losing text: " +
                      error);

            const std::filesystem::path outOfOrder =
                root / "out-of-order.transcript";
            std::ofstream(outOfOrder)
                << "{\"version\":1,\"media_id\":\"01K300000000000000000000AA\","
                   "\"whisper_model\":\"ggml-base.en.bin\",\"source_rate\":{"
                   "\"num\":25,\"den\":1},\"words\":["
                   "{\"text\":\"hi\",\"start\":{\"value\":10,\"rate\":25},"
                   "\"end\":{\"value\":20,\"rate\":25}},"
                   "{\"text\":\"there\",\"start\":{\"value\":0,\"rate\":25},"
                   "\"end\":{\"value\":5,\"rate\":25}}]}\n";
            Transcript rejected;
            Check(!LoadAudioTranscript(outOfOrder.string(), rejected, error),
                  "rejects a cache whose words are not in chronological order");

            std::filesystem::remove_all(root);
        });

    // QC-2026-09 (A1) -- the alignment pass writes the transcript cache back,
    // so the write path and the marker on it have to survive a round trip. An
    // older cache has no marker and must still load, as unaligned.
    Test("SaveAudioTranscript round-trips the speech alignment marker", [] {
        const std::filesystem::path root =
            std::filesystem::temp_directory_path() /
            (GenerateUlid() + "-transcript-align");
        std::filesystem::create_directories(root);
        const std::filesystem::path path = root / "aligned.transcript";

        Transcript transcript;
        transcript.media_id = "01K300000000000000000000AA";
        transcript.whisper_model = "ggml-large-v3.bin";
        transcript.language = "fr";
        transcript.verbatim = true;
        transcript.speech_aligned = true;
        transcript.source_rate = {25, 1};
        transcript.words = {{"bonjour", {0, 25}, {10, 25}},
                            {"tout", {10, 25}, {14, 25}}};
        std::string error;
        Check(SaveAudioTranscript(path.string(), transcript, error),
              "the transcript cache is written: " + error);
        Transcript reloaded;
        Check(LoadAudioTranscript(path.string(), reloaded, error) &&
                  reloaded.speech_aligned && reloaded.verbatim &&
                  reloaded.language == "fr" && reloaded.words.size() == 2 &&
                  reloaded.words[1].text == "tout",
              "an aligned transcript reads back aligned: " + error);

        WhisperSettings matching;
        matching.whisper_model_path = "/models/ggml-large-v3.bin";
        matching.language = "fr";
        matching.verbatim = true;
        Check(TranscriptCacheMatches(reloaded, transcript.media_id, matching),
              "cache identity accepts the exact model, language and mode");
        matching.language = "en";
        Check(!TranscriptCacheMatches(reloaded, transcript.media_id, matching),
              "cache identity rejects a transcript from another language");

        transcript.speech_aligned = false;
        Check(SaveAudioTranscript(path.string(), transcript, error),
              "rewriting the same path succeeds: " + error);
        std::ifstream stored(path);
        std::ostringstream contents;
        contents << stored.rdbuf();
        Check(contents.str().find("speech_aligned") == std::string::npos,
              "an unaligned transcript keeps the bytes it had before the "
              "marker existed");
        Transcript legacy;
        Check(LoadAudioTranscript(path.string(), legacy, error) &&
                  !legacy.speech_aligned,
              "and reads back as not aligned: " + error);

        std::filesystem::remove_all(root);
    });

    // ITW9 -- docs/roadmap/ITW-2026-09.md. The language whisper detected is
    // what mfa_align.py aligns an "auto" transcript in: it has to survive
    // the cache, stay out of the cache identity, and leave the bytes of a
    // transcript without it untouched.
    Test("SaveAudioTranscript round-trips the detected language", [] {
        const std::filesystem::path root =
            std::filesystem::temp_directory_path() /
            (GenerateUlid() + "-transcript-language");
        std::filesystem::create_directories(root);
        const std::filesystem::path path = root / "detected.transcript";

        Transcript transcript;
        transcript.media_id = "01K300000000000000000000AB";
        transcript.whisper_model = "ggml-large-v3.bin";
        transcript.language = "auto";
        transcript.detected_language = "es";
        transcript.verbatim = true;
        transcript.source_rate = {25, 1};
        transcript.words = {{"hola", {0, 25}, {10, 25}}};
        std::string error;
        Check(SaveAudioTranscript(path.string(), transcript, error),
              "the transcript cache is written: " + error);
        Transcript reloaded;
        Check(LoadAudioTranscript(path.string(), reloaded, error) &&
                  reloaded.language == "auto" &&
                  reloaded.detected_language == "es" && reloaded.verbatim &&
                  reloaded.words.size() == 1,
              "the detected language reads back: " + error);

        WhisperSettings matching;
        matching.whisper_model_path = "/models/ggml-large-v3.bin";
        matching.language = "auto";
        matching.verbatim = true;
        Check(TranscriptCacheMatches(reloaded, transcript.media_id, matching),
              "the detected language is not part of the cache identity");

        transcript.detected_language.clear();
        Check(SaveAudioTranscript(path.string(), transcript, error),
              "rewriting the same path succeeds: " + error);
        std::ifstream stored(path);
        std::ostringstream contents;
        contents << stored.rdbuf();
        Check(contents.str().find("detected_language") == std::string::npos,
              "a transcript without a detection keeps the bytes it had "
              "before the field existed");
        Transcript legacy;
        Check(LoadAudioTranscript(path.string(), legacy, error) &&
                  legacy.detected_language.empty(),
              "and reads back without one: " + error);

        std::filesystem::remove_all(root);
    });

    Test("the detected language is the one most words were decoded in", [] {
        std::vector<std::pair<std::string, size_t>> counts;
        Check(MostSpokenLanguage(counts).empty(),
              "nothing decoded detects nothing");
        CountWordsInLanguage(counts, "en", 4);
        CountWordsInLanguage(counts, "fr", 3);
        CountWordsInLanguage(counts, "fr", 2);
        Check(MostSpokenLanguage(counts) == "fr",
              "a crew aside heard first loses to the speech that follows");
        CountWordsInLanguage(counts, "en", 1);
        Check(MostSpokenLanguage(counts) == "en",
              "a tie goes to the language heard first");
    });

    Test("B12 compares transcript words with measured speech groups", [] {
        Transcript transcript;
        transcript.media_id = "01K300000000000000000000AB";
        transcript.whisper_model = "ggml-large-v3.bin";
        transcript.language = "fr";
        transcript.source_rate = {25, 1};
        transcript.words = {
            {"Sous-titrage", {0, 25}, {5, 25}},
            {"Société", {5, 25}, {10, 25}},
            {"Radio-Canada", {10, 25}, {15, 25}},
        };
        SpeechOnsetReport envelope;
        envelope.media_id = transcript.media_id;
        envelope.windows_per_second = 50;
        envelope.decode_sample_rate = 16000;

        TranscriptSpeechAssessment assessment;
        std::string error;
        Check(AssessTranscriptAgainstSpeech(transcript, envelope, assessment,
                                            error) &&
                  assessment.word_count == 3 &&
                  assessment.measured_speech_duration == RationalTime{0, 50} &&
                  assessment.known_hallucination_phrase &&
                  assessment.likely_hallucinated,
              "words over no measured speech are flagged, with the known "
              "caption phrase as supporting evidence: " +
                  error);

        envelope.groups = {
            {{0, 50}, {25, 50}, -18, -10},
            {{50, 50}, {100, 50}, -16, -8},
        };
        Check(AssessTranscriptAgainstSpeech(transcript, envelope, assessment,
                                            error) &&
                  assessment.measured_speech_duration == RationalTime{75, 50} &&
                  assessment.known_hallucination_phrase &&
                  !assessment.likely_hallucinated &&
                  !assessment.likely_incomplete,
              "a known phrase carried by real measured speech is never "
              "blacklisted: " +
                  error);

        transcript.words.assign(6, TranscriptWord{"mot", {0, 25}, {1, 25}});
        envelope.groups = {{{0, 50}, {1600, 50}, -19, -11}};
        Check(
            AssessTranscriptAgainstSpeech(transcript, envelope, assessment,
                                          error) &&
                assessment.measured_speech_duration == RationalTime{1600, 50} &&
                assessment.word_count == 6 && assessment.likely_incomplete &&
                !assessment.likely_hallucinated,
            "six words over 32 seconds of measured speech reproduce the "
            "A9 incomplete-transcript signal: " +
                error);
        transcript.words.assign(85, TranscriptWord{"mot", {0, 25}, {1, 25}});
        Check(AssessTranscriptAgainstSpeech(transcript, envelope, assessment,
                                            error) &&
                  !assessment.likely_incomplete,
              "85 words over the same measured speech clear the sparse-text "
              "guard: " +
                  error);

        transcript.words = {
            {"Sous-titrage", {0, 25}, {5, 25}},
            {"Société", {5, 25}, {10, 25}},
            {"Radio-Canada", {10, 25}, {15, 25}},
        };
        envelope.groups.clear();
        Check(AssessTranscriptAgainstSpeech(transcript, envelope, assessment,
                                            error),
              "the unvoiced assessment succeeds: " + error);
        ApplyTranscriptSpeechAssessment(transcript, assessment);
        const std::filesystem::path root =
            std::filesystem::temp_directory_path() /
            (GenerateUlid() + "-transcript-speech-assessment");
        std::filesystem::create_directories(root);
        const std::filesystem::path path = root / "assessed.transcript";
        Check(SaveAudioTranscript(path.string(), transcript, error),
              "the assessed transcript cache is written: " + error);
        Transcript reloaded;
        Check(LoadAudioTranscript(path.string(), reloaded, error) &&
                  reloaded.speech_assessed &&
                  reloaded.measured_speech_duration == RationalTime{0, 50} &&
                  reloaded.likely_hallucinated &&
                  reloaded.known_hallucination_phrase,
              "the exact speech comparison and guard flags survive the "
              "cache round trip: " +
                  error);
        std::filesystem::remove_all(root);

        envelope.media_id = "01K300000000000000000000AC";
        Check(!AssessTranscriptAgainstSpeech(transcript, envelope, assessment,
                                             error),
              "a speech envelope for another source is refused");
    });

    // Transcript cache escapes -- docs/roadmap/DONNEES-2026-10.md. A cache
    // rewritten by another tool in ASCII (json.dumps' default) reads as the
    // engine's own UTF-8 cache, word for word; a broken escape is refused.
    Test("a transcript cache with escaped accents reads as UTF-8", [] {
        const std::filesystem::path root =
            std::filesystem::temp_directory_path() /
            (GenerateUlid() + "-transcript-unicode-escapes");
        std::filesystem::create_directories(root);
        const auto cacheWith = [](const std::vector<std::string>& texts) {
            std::string json =
                R"({"version":1,"media_id":"01K300000000000000000000AD",)"
                R"("whisper_model":"ggml-large-v3.bin","language":"fr",)"
                R"("source_rate":{"num":25,"den":1},"words":[)";
            for (size_t index = 0; index < texts.size(); ++index) {
                if (index > 0) {
                    json += ",";
                }
                json += R"({"text":")" + texts[index] +
                        R"(","start":{"value":)" + std::to_string(index * 5) +
                        R"(,"rate":25},"end":{"value":)" +
                        std::to_string(index * 5 + 5) + R"(,"rate":25}})";
            }
            return json + "]}";
        };
        const auto write = [&root](const std::string& name,
                                   const std::string& json) {
            const std::filesystem::path path = root / name;
            std::ofstream output(path, std::ios::binary);
            output << json;
            return path.string();
        };

        const std::vector<std::string> expected = {"Société",
                                                   "c\xE2\x80\x99"
                                                   "est",
                                                   "\xC3\x89t\xC3\xA9",
                                                   "\xF0\x9F\x8E\xAC"};
        std::string error;
        Transcript escaped;
        Check(LoadAudioTranscript(
                  write("escaped.transcript",
                        cacheWith({R"(Soci\u00e9t\u00e9)", R"(c\u2019est)",
                                   R"(\u00C9t\u00E9)", R"(\ud83c\udfac)"})),
                  escaped, error),
              "an ASCII-escaped cache is read: " + error);
        std::vector<std::string> read;
        read.reserve(escaped.words.size());
        for (const TranscriptWord& word : escaped.words) {
            read.push_back(word.text);
        }
        Check(read == expected,
              "two-, three- and four-byte characters and upper-case hex "
              "digits decode to their UTF-8 words, not to their low seven "
              "bits");

        Transcript others;
        Check(LoadAudioTranscript(write("others.transcript",
                                        cacheWith({R"(a\/b)", R"(c\bd\fe)"})),
                                  others, error) &&
                  others.words.size() == 2 && others.words[0].text == "a/b" &&
                  others.words[1].text == "c\bd\fe",
              "an escaped solidus, backspace and form feed are read: " + error);

        Transcript plain;
        Check(
            LoadAudioTranscript(write("plain.transcript", cacheWith(expected)),
                                plain, error) &&
                plain.words.size() == escaped.words.size(),
            "the same words written as UTF-8 are read: " + error);
        bool same = plain.words.size() == escaped.words.size();
        for (size_t index = 0; same && index < plain.words.size(); ++index) {
            same = plain.words[index].text == escaped.words[index].text &&
                   plain.words[index].start == escaped.words[index].start &&
                   plain.words[index].end == escaped.words[index].end;
        }
        Check(same, "the escaped cache reads exactly like the UTF-8 one");

        const std::string resaved = (root / "resaved.transcript").string();
        Transcript reloaded;
        Check(SaveAudioTranscript(resaved, escaped, error) &&
                  LoadAudioTranscript(resaved, reloaded, error) &&
                  reloaded.words.size() == expected.size() &&
                  reloaded.words[0].text == "Société" &&
                  reloaded.words[3].text == "\xF0\x9F\x8E\xAC",
              "saved again by the engine, the words round-trip: " + error);

        const auto refuses = [&](const std::string& text,
                                 const std::string& reason) {
            Transcript refused;
            const bool loaded = LoadAudioTranscript(
                write("broken.transcript", cacheWith({text})), refused, error);
            Check(!loaded && error.find(reason) != std::string::npos,
                  "a cache word '" + text + "' is refused (" + reason +
                      "), got: " + error);
        };
        refuses(R"(Soci\u00zzt)", "invalid unicode escape");
        refuses(R"(\ud83cx)", "unpaired high surrogate escape");
        refuses(R"(\udfac)", "unpaired low surrogate escape");
        refuses(R"(\ud83c\u0041)", "invalid low surrogate escape");
        refuses(R"(\u00e)", "invalid unicode escape");
        std::filesystem::remove_all(root);
    });

    Test("RemoveWordsOperation cuts a linked A/V pair in one reversible step",
         [] {
             // The shape a real interview has: one source, its picture on a
             // video track and its detached sound on an audio track, linked,
             // covering the same span, each followed by another clip.
             const Ulid sourceId = "01K30000000000000000000020";
             const Ulid linkGroup = "01K30000000000000000000021";
             Document document;
             document.sources = {{sourceId, "A.MP4", {25, 1}, {10000, 25}}};
             const auto pair = [&](const Ulid& trackId, const std::string& kind,
                                   int32_t index, const Ulid& firstId,
                                   const Ulid& secondId) {
                 DocumentTrack track;
                 track.id = trackId;
                 track.kind = kind;
                 track.index = index;
                 DocumentClip first{
                     firstId, sourceId, {0, 25}, {100, 25}, {0, 25}};
                 first.link_group_id = linkGroup;
                 DocumentClip second{
                     secondId, sourceId, {0, 25}, {50, 25}, {100, 25}};
                 track.clips = {first, second};
                 return track;
             };
             document.sequence.tracks = {
                 pair("01K30000000000000000000022", "video", 0,
                      "01K30000000000000000000023",
                      "01K30000000000000000000024"),
                 pair("01K30000000000000000000025", "audio", 1,
                      "01K30000000000000000000026",
                      "01K30000000000000000000027"),
             };
             const std::string before = document.SaveToString();

             EditLog log;
             RemoveWordsOperation remove{
                 "01K30000000000000000000026",  // aim at the sound
                 {{{20, 25}, {60, 25}}},
                 {0, 1},
                 {"01K30000000000000000000023"},  // take the picture with it
                 {},
                 {}};
             Check(Apply(log, document, remove, "clean a linked pair"),
                   "RemoveWords applies across a linked A/V pair");

             const DocumentTrack& video = document.sequence.tracks[0];
             const DocumentTrack& audio = document.sequence.tracks[1];
             Check(video.clips.size() == 3 && audio.clips.size() == 3,
                   "both tracks split into two fragments plus their next clip");
             // The whole point: picture and sound must still line up. Cutting
             // only the clip named would have left the video 40 frames longer
             // and every later frame out of sync with its own sound.
             for (size_t index = 0; index < 3; ++index) {
                 Check(video.clips[index].timeline_in ==
                           audio.clips[index].timeline_in,
                       "fragment " + std::to_string(index) +
                           " starts at the same timeline position on both "
                           "tracks");
                 Check(
                     video.clips[index].duration == audio.clips[index].duration,
                     "fragment " + std::to_string(index) +
                         " has the same duration on both tracks");
             }
             Check(video.clips[2].timeline_in == (RationalTime{60, 25}),
                   "downstream material closes up by the 40 removed frames on "
                   "both tracks at once");

             const std::string serialized =
                 SerializeOperation(log.AppliedEntries().back().op);
             Check(serialized.find("linked_clip_ids") != std::string::npos,
                   "the linked clips are part of the serialized operation");
             Operation parsedOperation = RemoveClipOperation{};
             EditError error = EditError::None;
             std::string message;
             Check(DeserializeOperation(serialized, parsedOperation, error,
                                        message) &&
                       SerializeOperation(parsedOperation) == serialized,
                   "a linked RemoveWords JSON round-trips exactly");

             Check(
                 log.Undo(document, error, message) &&
                     document.SaveToString() == before,
                 "undoing the pair cut restores both tracks byte-identically");
             Check(log.Redo(document, error, message),
                   "and it redoes from the recorded snapshot");
         });

    // SYNCHRO-2026-10 SY3 -- a recorder's sound linked under the camera's
    // picture, 59 259 samples into its own file: a word cut aimed at the
    // picture takes the camera's sound by the same source frames and the
    // recorder's by the same instants, in one operation that undoes to the
    // same bytes. Before SY3 the recorder was left whole, and the voice
    // left the mouth at the first cut.
    Test(
        "a word cut carries a linked sound of another source by the same "
        "instants",
        [] {
            Document document;
            document.sequence.id = "01K30000000000000000000S01";
            document.sequence.frame_rate = {25, 1};
            const Ulid camera = "01K30000000000000000000S02";
            const Ulid recorder = "01K30000000000000000000S03";
            document.sources = {
                {camera, "Media/camera.mov", {25, 1}, {250, 25}},
                {recorder, "Media/recorder.wav", {25, 1}, {250, 25}},
            };
            const Ulid group = "01K30000000000000000000S04";
            const RationalTime recorderIn{59259, 48000};
            DocumentClip picture{"01K30000000000000000000S05",
                                 camera,
                                 {0, 25},
                                 {100, 25},
                                 {0, 25}};
            DocumentClip cameraSound{"01K30000000000000000000S06",
                                     camera,
                                     {0, 25},
                                     {100, 25},
                                     {0, 25}};
            DocumentClip separate{"01K30000000000000000000S07",
                                  recorder,
                                  recorderIn,
                                  {100, 25},
                                  {0, 25}};
            picture.link_group_id = group;
            cameraSound.link_group_id = group;
            separate.link_group_id = group;
            // A shorter take of the recorder, linked too: it does not hold
            // the cut, so it is left alone, as a same-source member is.
            DocumentClip partial{"01K30000000000000000000S08",
                                 recorder,
                                 {200000, 48000},
                                 {20, 25},
                                 {100, 25}};
            partial.link_group_id = group;
            const auto trackOf = [](const Ulid& id, const std::string& kind,
                                    int32_t index,
                                    std::vector<DocumentClip> clips) {
                DocumentTrack track;
                track.id = id;
                track.kind = kind;
                track.index = index;
                track.clips = std::move(clips);
                return track;
            };
            document.sequence.tracks = {
                trackOf("01K30000000000000000000S09", "video", 0, {picture}),
                trackOf("01K30000000000000000000S10", "audio", 1,
                        {cameraSound}),
                trackOf("01K30000000000000000000S11", "audio", 2,
                        {separate, partial}),
            };
            const std::string before = document.SaveToString();

            RemoveWordsOperation remove;
            remove.clip_id = picture.id;
            remove.ranges = {{{20, 25}, {40, 25}}, {{60, 25}, {70, 25}}};
            AttachLinkedRemovals(document, picture, remove);
            Check(remove.linked_clip_ids == std::vector<Ulid>{cameraSound.id},
                  "the camera's own sound is cut by the same source frames");
            Check(remove.translated_links.size() == 1 &&
                      remove.translated_links[0].clip_id == separate.id &&
                      remove.translated_links[0].ranges[0].source_start ==
                          RationalTime{20, 25}.add(recorderIn) &&
                      remove.translated_links[0].ranges[1].source_end ==
                          RationalTime{70, 25}.add(recorderIn),
                  "the recorder's take is cut at the same instants, moved by "
                  "its phase; the shorter take is left alone");

            EditLog log;
            Check(Apply(log, document, remove, "cut over a separate sound"),
                  "the cut applies to picture, camera sound and recorder");
            const auto& tracks = document.sequence.tracks;
            std::vector<DocumentClip> recorderPieces;
            for (const DocumentClip& clip : tracks[2].clips) {
                if (clip.source_id == recorder && clip.id != partial.id) {
                    recorderPieces.push_back(clip);
                }
            }
            Check(tracks[0].clips.size() == 3 && tracks[1].clips.size() == 3 &&
                      recorderPieces.size() == 3,
                  "three pieces on every cut track");
            for (size_t index = 0; index < 3 && recorderPieces.size() == 3;
                 ++index) {
                const DocumentClip& image = tracks[0].clips[index];
                const DocumentClip& sound = recorderPieces[index];
                Check(image.timeline_in == sound.timeline_in &&
                          image.duration == sound.duration &&
                          sound.source_in == image.source_in.add(recorderIn),
                      "piece " + std::to_string(index) +
                          ": the recorder plays the same instant as the "
                          "picture, at the same place");
                Check(tracks[1].clips[index].timeline_in == image.timeline_in,
                      "piece " + std::to_string(index) +
                          ": the camera's sound stays under the picture");
            }

            const std::string serialized =
                SerializeOperation(log.AppliedEntries().back().op);
            Operation parsed = RemoveClipOperation{};
            EditError error = EditError::None;
            std::string message;
            Check(
                serialized.find("\"translated_links\"") != std::string::npos &&
                    DeserializeOperation(serialized, parsed, error, message) &&
                    SerializeOperation(parsed) == serialized,
                "the translated ranges are frozen in the journal and "
                "round-trip exactly");
            Check(log.Undo(document, error, message) &&
                      document.SaveToString() == before,
                  "undo restores the three tracks byte for byte");
            Check(log.Redo(document, error, message),
                  "and redo replays from the journal");

            RemoveWordsOperation plain;
            plain.clip_id = "01K30000000000000000000S12";
            plain.ranges = {{{20, 25}, {40, 25}}};
            Check(SerializeOperation(plain).find("translated_links") ==
                      std::string::npos,
                  "a cut with no separate sound keeps its old bytes");
        });

    // SY3 -- the edge trims take the nearest member of each track, whatever
    // its source: a recorder under the picture loses the same tail.
    Test("an edge trim carries a linked sound of another source", [] {
        Document document;
        document.sequence.id = "01K30000000000000000000T01";
        document.sequence.frame_rate = {25, 1};
        const Ulid camera = "01K30000000000000000000T02";
        const Ulid recorder = "01K30000000000000000000T03";
        document.sources = {
            {camera, "Media/camera.mov", {25, 1}, {250, 25}},
            {recorder, "Media/recorder.wav", {25, 1}, {250, 25}},
        };
        DocumentClip picture{
            "01K30000000000000000000T04", camera, {0, 25}, {100, 25}, {0, 25}};
        DocumentClip separate{"01K30000000000000000000T05",
                              recorder,
                              {59259, 48000},
                              {100, 25},
                              {0, 25}};
        picture.link_group_id = "01K30000000000000000000T06";
        separate.link_group_id = picture.link_group_id;
        DocumentTrack video;
        video.id = "01K30000000000000000000T07";
        video.kind = "video";
        video.clips = {picture};
        DocumentTrack audio;
        audio.id = "01K30000000000000000000T08";
        audio.kind = "audio";
        audio.index = 1;
        audio.clips = {separate};
        document.sequence.tracks = {video, audio};
        RippleTrimOperation trim;
        trim.clip_id = picture.id;
        trim.edge = TrimEdge::Tail;
        trim.delta = {-15, 25};
        trim.linked_clip_ids =
            LinkedEdgePartnerIds(document, picture, TrimEdge::Tail);
        EditLog log;
        Check(trim.linked_clip_ids == std::vector<Ulid>{separate.id} &&
                  Apply(log, document, trim, "trim over a separate sound") &&
                  document.sequence.tracks[0].clips[0].duration ==
                      document.sequence.tracks[1].clips[0].duration &&
                  document.sequence.tracks[1].clips[0].source_in ==
                      (RationalTime{59259, 48000}),
              "the recorder loses the same tail and keeps its phase");
    });

    Test(
        "RemoveWordsOperation refuses a linked clip that does not cover the "
        "cut, instead of cutting part of the pair",
        [] {
            const Ulid sourceId = "01K30000000000000000000030";
            Document document;
            document.sources = {{sourceId, "A.MP4", {25, 1}, {10000, 25}}};
            DocumentTrack video;
            video.id = "01K30000000000000000000031";
            video.kind = "video";
            video.index = 0;
            // Deliberately reads a different part of the source, so the ranges
            // resolved against the audio clip fall outside it.
            video.clips = {{"01K30000000000000000000032",
                            sourceId,
                            {500, 25},
                            {100, 25},
                            {0, 25}}};
            DocumentTrack audio;
            audio.id = "01K30000000000000000000033";
            audio.kind = "audio";
            audio.index = 1;
            audio.clips = {{"01K30000000000000000000034",
                            sourceId,
                            {0, 25},
                            {100, 25},
                            {0, 25}}};
            document.sequence.tracks = {video, audio};
            const std::string before = document.SaveToString();

            EditLog log;
            RemoveWordsOperation remove{"01K30000000000000000000034",
                                        {{{20, 25}, {60, 25}}},
                                        {0, 1},
                                        {"01K30000000000000000000032"},
                                        {},
                                        {}};
            EditError error = EditError::None;
            std::string message;
            Check(!log.Apply(document, remove, error, message),
                  "a linked clip outside the ranges is refused");
            Check(error == EditError::SourceOutOfBounds,
                  "and it is refused by name, not by a generic failure");
            Check(document.SaveToString() == before,
                  "the refusal leaves both tracks untouched: no half-applied "
                  "cut");
        });

    Test(
        "RemoveWordsOperation ripple-closes an interior cut with padding "
        "and is byte-exactly reversible",
        [] {
            const Ulid sourceId = "01K30000000000000000000010";
            Document document = WordDocument(sourceId, {0, 25}, {100, 25});
            const std::string before = document.SaveToString();
            const Ulid clipId = document.sequence.tracks[0].clips[0].id;
            const Ulid nextClipId = document.sequence.tracks[0].clips[1].id;

            EditLog log;
            RemoveWordsOperation remove{
                clipId,
                {{{20, 25}, {60, 25}}},  // remove the middle 40 frames
                {5, 25},                 // keep a 5-frame padding gap
                {},
                {}};
            Check(Apply(log, document, remove, "remove interior words"),
                  "RemoveWords applies");

            const DocumentTrack& track = document.sequence.tracks[0];
            Check(track.clips.size() == 3,
                  "the clip split into two kept fragments plus the "
                  "unaffected next clip");
            const DocumentClip& head = track.clips[0];
            const DocumentClip& tail = track.clips[1];
            Check(head.id == clipId,
                  "the first fragment keeps the original clip's identity");
            Check(head.timeline_in == (RationalTime{0, 25}) &&
                      head.duration == (RationalTime{20, 25}) &&
                      head.source_in == (RationalTime{0, 25}),
                  "head fragment covers the untouched source before the cut");
            Check(tail.timeline_in == (RationalTime{25, 25}),
                  "tail fragment starts after the head fragment plus the "
                  "5-frame padding gap (20 + 5)");
            Check(tail.duration == (RationalTime{40, 25}) &&
                      tail.source_in == (RationalTime{60, 25}),
                  "tail fragment covers the untouched source after the cut");
            Check(track.clips[2].id == nextClipId &&
                      track.clips[2].timeline_in == (RationalTime{65, 25}),
                  "the next clip ripples left by (removed 40) - (padding 5) "
                  "= 35 frames, from 100 to 65");

            const std::string serialized =
                SerializeOperation(log.AppliedEntries().back().op);
            Operation parsedOperation = RemoveClipOperation{};
            EditError error = EditError::None;
            std::string message;
            Check(DeserializeOperation(serialized, parsedOperation, error,
                                       message) &&
                      SerializeOperation(parsedOperation) == serialized,
                  "RemoveWords JSON round-trips exactly");

            Check(log.Undo(document, error, message) &&
                      document.SaveToString() == before,
                  "undo restores the document byte-identically");
            Check(log.Redo(document, error, message),
                  "redo re-applies from the exact recorded snapshot");
            const std::string afterRedo = document.SaveToString();
            Check(log.Undo(document, error, message) &&
                      document.SaveToString() == before,
                  "a second undo is still byte-identical to the original");
            Check(log.Redo(document, error, message) &&
                      document.SaveToString() == afterRedo,
                  "redo is deterministic across repeated undo/redo cycles");
        });

    Test(
        "RemoveWordsOperation removing the clip's head behaves like an "
        "ordinary head ripple trim",
        [] {
            const Ulid sourceId = "01K30000000000000000000011";
            Document document = WordDocument(sourceId, {0, 25}, {100, 25});
            const std::string before = document.SaveToString();
            const Ulid clipId = document.sequence.tracks[0].clips[0].id;

            EditLog log;
            RemoveWordsOperation remove{
                clipId, {{{0, 25}, {20, 25}}}, {0, 1}, {}, {}};
            Check(Apply(log, document, remove, "remove head words"),
                  "RemoveWords applies at the clip's head");
            const DocumentTrack& track = document.sequence.tracks[0];
            Check(track.clips.size() == 2,
                  "a head removal keeps one fragment, not two");
            Check(track.clips[0].id == clipId &&
                      track.clips[0].timeline_in == (RationalTime{0, 25}) &&
                      track.clips[0].source_in == (RationalTime{20, 25}) &&
                      track.clips[0].duration == (RationalTime{80, 25}),
                  "the clip's timeline position is unchanged, only its "
                  "source_in/duration shrink -- exactly a head ripple trim");
            Check(track.clips[1].timeline_in == (RationalTime{80, 25}),
                  "the next clip ripples left by the full 20 removed frames "
                  "(no padding at the clip's own head edge)");

            EditError error = EditError::None;
            std::string message;
            Check(log.Undo(document, error, message) &&
                      document.SaveToString() == before,
                  "undo restores the original document byte-identically");
        });

    Test(
        "RemoveWordsOperation removing the clip's entire content ripples "
        "like RemoveClip",
        [] {
            const Ulid sourceId = "01K30000000000000000000012";
            Document document = WordDocument(sourceId, {0, 25}, {100, 25});
            const Ulid clipId = document.sequence.tracks[0].clips[0].id;

            EditLog log;
            RemoveWordsOperation remove{
                clipId, {{{0, 25}, {100, 25}}}, {5, 25}, {}, {}};
            Check(Apply(log, document, remove, "remove the clip's full span"),
                  "RemoveWords applies across the clip's entire span");
            const DocumentTrack& track = document.sequence.tracks[0];
            Check(track.clips.size() == 1,
                  "the fully-removed clip disappears rather than leaving an "
                  "empty fragment");
            Check(track.clips[0].timeline_in == (RationalTime{0, 25}),
                  "the following clip ripples left to close the gap, with "
                  "no trailing padding once the clip itself is gone");
        });

    Test(
        "RemoveWordsOperation rejects out-of-order or out-of-bounds ranges "
        "without mutating the document",
        [] {
            const Ulid sourceId = "01K30000000000000000000013";
            Document document = WordDocument(sourceId, {0, 25}, {100, 25});
            const Ulid clipId = document.sequence.tracks[0].clips[0].id;
            const std::string before = document.SaveToString();

            EditLog log;
            EditError error = EditError::None;
            std::string message;
            RemoveWordsOperation overlapping{
                clipId,
                {{{0, 25}, {30, 25}}, {{20, 25}, {40, 25}}},
                {0, 1},
                {},
                {}};
            Check(!log.Apply(document, overlapping, error, message),
                  "overlapping ranges are rejected");
            Check(error == EditError::InvalidOperation,
                  "overlap is reported as InvalidOperation");
            Check(document.SaveToString() == before,
                  "a rejected RemoveWords leaves the document untouched");

            RemoveWordsOperation outOfBounds{
                clipId, {{{-10, 25}, {5, 25}}}, {0, 1}, {}, {}};
            Check(!log.Apply(document, outOfBounds, error, message),
                  "a range before the clip's source_in is rejected");
            Check(error == EditError::SourceOutOfBounds,
                  "out-of-bounds is reported as SourceOutOfBounds");
            Check(document.SaveToString() == before,
                  "the document is still untouched after the second "
                  "rejection");
            Check(log.AppliedCount() == 0,
                  "neither rejected operation reached the edit log");
        });

    const char* ffmpegPath = std::getenv("FFMPEG_EXECUTABLE_FOR_TESTS");
#ifdef FFMPEG_EXECUTABLE
    if (!ffmpegPath) ffmpegPath = FFMPEG_EXECUTABLE;
#endif
    if (ffmpegPath) {
        Test(
            "B7: motion sound is decoded, fingerprinted and released",
            [ffmpegPath] {
                const auto root = std::filesystem::temp_directory_path() /
                                  (GenerateUlid() + "-motion-timeline-audio");
                std::filesystem::create_directories(root);
                const auto source = root / "tone.wav";
                const auto project = root / "project.json";
                const std::string generate =
                    Quote(ffmpegPath) +
                    " -hide_banner -loglevel error -f lavfi -i "
                    "'sine=frequency=1000:sample_rate=48000:duration=1' "
                    "-c:a pcm_f32le -y " +
                    Quote(source);
                Check(std::system(generate.c_str()) == 0,
                      "generate motion audio");
                Document reference = TimelineAudioDocument(source.string());
                std::vector<float> ordinary;
                std::string error;
                Check(DecodeTimelineAudioForTest(reference, project, ffmpegPath,
                                                 ordinary, error),
                      "ordinary sound decodes: " + error);
                Document motion;
                mcp_json::Value definition;
                Check(
                    mcp_json::Value::Parse(
                        R"({"width":32,"height":32,"fps":25,"duration":25,)"
                        R"("props":{"volume":{"type":"number","default":0.5}},)"
                        R"("root":{"type":"audio","src":)" +
                            mcp_json::Value::MakeString(source.string())
                                .Dump() +
                            R"(,"style":{"volume":{"prop":"volume"}}}})",
                        definition, error),
                    "motion audio definition parses: " + error);
                DocumentComposition composition;
                composition.name = "Sound";
                composition.definition = WithDefinitionIdentities(definition);
                motion.compositions = {composition};
                DocumentClip clip;
                clip.source_id.clear();
                clip.composition_id = composition.id;
                clip.include_audio = false;
                clip.source_in = {0, 25};
                clip.duration = {25, 25};
                clip.timeline_in = {10, 25};
                DocumentTrack track;
                track.kind = "video";
                track.clips = {clip};
                motion.sequence.tracks = {track};
                Check(motion.Validate(error),
                      "motion-only timeline validates: " + error);
                TimelineAudioPlan plan;
                const bool planned =
                    BuildTimelineAudioPlan(motion, project, plan, error);
                Check(planned && plan.audio_clips == 1 &&
                          plan.motion_clips == std::vector<Ulid>{clip.id},
                      "motion alone is an audible input: " + error);
                if (!planned) {
                    std::filesystem::remove_all(root);
                    return;
                }
                const auto identity = plan.cache_identity;
                const std::filesystem::path temporary =
                    plan.input_arguments.back();
                Check(!std::filesystem::exists(temporary),
                      "planning renders no sound");
                Check(PrepareTimelineAudio(plan, error) &&
                          std::filesystem::exists(temporary),
                      "only preparation renders the motion WAV: " + error);
                std::vector<float> composed;
                Check(DecodeTimelineAudioForTest(motion, project, ffmpegPath,
                                                 composed, error),
                      "motion-only sound decodes: " + error);
                const double neutral = PcmRms(ordinary, 11200, 16000);
                const double half = PcmRms(composed, 11200, 16000);
                Check(neutral > 0.01 && std::abs(half / neutral - 0.5) < 0.02 &&
                          PcmRms(composed, 0, 6000) < 1e-7,
                      "Whisper hears the composed volume and placement, with "
                      "no picture renderer");
                auto changed = motion;
                changed.sequence.tracks[0].clips[0].motion_props =
                    mcp_json::Value::MakeObject();
                changed.sequence.tracks[0].clips[0].motion_props.Set(
                    "volume", mcp_json::Value::MakeInt(1));
                TimelineAudioPlan edited;
                Check(BuildTimelineAudioPlan(changed, project, edited, error) &&
                          edited.cache_identity != identity,
                      "editing composed volume invalidates the cached words");
                const auto stamp = std::filesystem::last_write_time(source);
                std::filesystem::last_write_time(
                    source, stamp + std::chrono::seconds(2));
                Check(BuildTimelineAudioPlan(motion, project, edited, error) &&
                          edited.cache_identity != identity,
                      "replacing a direct src also invalidates cached words");
                changed = motion;
                changed.sequence.tracks[0].visible = false;
                Check(!BuildTimelineAudioPlan(changed, project, edited, error),
                      "a hidden motion track contributes no sound");
                changed = motion;
                changed.sequence.tracks[0].clips[0].enabled = false;
                Check(!BuildTimelineAudioPlan(changed, project, edited, error),
                      "a disabled motion clip contributes no sound");
                TimelineAudioPlan shared = plan;
                plan = {};
                Check(std::filesystem::exists(temporary),
                      "a copied plan keeps its files");
                shared = {};
                Check(!std::filesystem::exists(temporary.parent_path()),
                      "the last plan releases its temporary sound directory");
                std::filesystem::remove_all(root);
            });

        Test(
            "IA1 transcription PCM follows clip gain, fades and mix limiter",
            [ffmpegPath] {
                const std::filesystem::path root =
                    std::filesystem::temp_directory_path() /
                    (GenerateUlid() + "-timeline-pcm");
                std::filesystem::create_directories(root);
                const std::filesystem::path source = root / "tone.wav";
                const std::filesystem::path project = root / "project.json";
                const std::string generate =
                    Quote(ffmpegPath) +
                    " -hide_banner -loglevel error -f lavfi -i "
                    "'sine=frequency=1000:sample_rate=48000:duration=1' "
                    "-c:a pcm_f32le -y " +
                    Quote(source);
                const bool generated = std::system(generate.c_str()) == 0;
                Check(generated, "generates the timeline PCM fixture");
                if (!generated) {
                    std::filesystem::remove_all(root);
                    return;
                }

                Document document = TimelineAudioDocument(source.string());
                std::vector<float> neutral;
                std::vector<float> processed;
                std::vector<float> limited;
                std::string error;
                bool decoded = DecodeTimelineAudioForTest(
                    document, project, ffmpegPath, neutral, error);
                Check(decoded, "neutral timeline PCM decodes: " + error);
                if (!decoded) {
                    std::filesystem::remove_all(root);
                    return;
                }
                DocumentClip& clip = document.sequence.tracks[0].clips[0];
                clip.audio_gain_db = {-20, 1};
                clip.audio_fade_in = {1, 5};
                clip.audio_fade_out = {1, 5};
                decoded = DecodeTimelineAudioForTest(
                    document, project, ffmpegPath, processed, error);
                Check(decoded, "processed timeline PCM decodes: " + error);
                if (!decoded) {
                    std::filesystem::remove_all(root);
                    return;
                }

                constexpr size_t kExpectedSamples = 22400;
                const bool correctLength = neutral.size() == kExpectedSamples &&
                                           processed.size() == kExpectedSamples;
                Check(correctLength,
                      "gain and fades preserve the exact 1.4 s timeline");
                if (correctLength) {
                    Check(PcmRms(processed, 0, 6000) < 1e-7,
                          "audio processing preserves the leading gap");
                    const double plateau = PcmRms(processed, 11200, 16000);
                    const double neutralPlateau = PcmRms(neutral, 11200, 16000);
                    Check(neutralPlateau > 0.01 &&
                              std::abs(plateau / neutralPlateau - 0.1) < 0.002,
                          "a -20 dB edit attenuates audible PCM by ten");
                    const double attack = PcmRms(processed, 7840, 8160);
                    const double release = PcmRms(processed, 20640, 20960);
                    Check(plateau > 0.0 &&
                              std::abs(attack / plateau - 0.5) < 0.03,
                          "fade-in attenuates the beginning of the clip");
                    Check(plateau > 0.0 &&
                              std::abs(release / plateau - 0.5) < 0.03,
                          "fade-out attenuates the end of the clip");
                }

                clip.audio_gain_db = {40, 1};
                clip.audio_fade_in = {0, 1};
                clip.audio_fade_out = {0, 1};
                decoded = DecodeTimelineAudioForTest(
                    document, project, ffmpegPath, limited, error);
                Check(decoded, "high-gain timeline PCM decodes: " + error);
                if (decoded && limited.size() == kExpectedSamples) {
                    double peak = 0.0;
                    for (size_t index = 11200; index < 16000; ++index) {
                        const double amplitude =
                            std::abs(static_cast<double>(limited[index]));
                        peak = std::max(peak, amplitude);
                    }
                    // The export limits each stereo channel before FFmpeg's
                    // final mono downmix sums them with equal-power weights.
                    const double expectedPeak = 0.668344 * std::sqrt(2.0);
                    Check(std::abs(peak - expectedPeak) < 0.01,
                          "Whisper receives the limited stereo delivery mix "
                          "after downmix; measured peak=" +
                              std::to_string(peak));
                } else {
                    Check(false, "limiting preserves the timeline duration");
                }
                std::filesystem::remove_all(root);
            });

        Test(
            "GenerateAudioTranscript decodes real audio locally, then "
            "fails cleanly on a local model path that does not resolve "
            "(no cloud fallback, no network access attempted)",
            [ffmpegPath] {
                const std::filesystem::path root =
                    std::filesystem::temp_directory_path() /
                    (GenerateUlid() + "-transcription-source");
                std::filesystem::create_directories(root);
                const std::filesystem::path source = root / "tone.wav";
                const std::filesystem::path cache =
                    root / "cache" / "tone.transcript";
                const std::string generate =
                    Quote(ffmpegPath) +
                    " -hide_banner -loglevel error -f lavfi -i "
                    "'sine=frequency=440:sample_rate=48000:duration=1' -y " +
                    Quote(source);
                Check(std::system(generate.c_str()) == 0,
                      "generates a synthetic audio fixture with FFmpeg");

                MediaTaskManager manager;
                WhisperSettings settings;
                settings.ffmpeg_path = ffmpegPath;
                settings.whisper_model_path =
                    (root / "no-such-model.bin").string();
                std::string capturedError;
                manager.Enqueue(
                    MediaTaskKind::Waveform, "transcription fixture",
                    [&](MediaTaskContext& context, std::string& error) {
                        const bool result = GenerateAudioTranscript(
                            source.string(), cache.string(), "01Kmedia",
                            {25, 1}, settings, context, error);
                        capturedError = error;
                        return result;
                    });
                Check(manager.WaitForIdle(30000),
                      "transcription task completes without hanging");
                const auto tasks = manager.Snapshot();
                Check(tasks.size() == 1 &&
                          tasks[0].state == MediaTaskState::Failed,
                      "the task fails (no real model is available in this "
                      "sandbox) rather than crashing or hanging");
                Check(capturedError.find("whisper.cpp model") !=
                          std::string::npos,
                      "failure is specifically local model load, proving "
                      "FFmpeg decode ran to completion first: " +
                          capturedError);
                Check(!std::filesystem::exists(cache),
                      "no partial transcript cache is left behind on "
                      "failure");
                std::filesystem::remove_all(root);
            });
    } else {
        std::cout << "SKIP: GenerateAudioTranscript FFmpeg smoke test (no "
                     "FFmpeg executable configured for this build)\n";
    }

    Test("FindDisfluencies isolates fillers and stutters", [] {
        const auto word = [](const std::string& text, int64_t start,
                             int64_t end) {
            return TranscriptWord{text, RationalTime{start, 25},
                                  RationalTime{end, 25}};
        };
        const std::vector<TranscriptWord> words = {
            word("Donc", 0, 1), word("euuuh", 1, 2),   word("on", 2, 3),
            word("on", 3, 4),   word("devrait", 4, 5), word("fermer", 5, 6),
            word("le", 6, 7),   word("portail", 7, 8),
        };
        const std::vector<Disfluency> found = FindDisfluencies(words);
        // AGENT-2026-09 A35 -- the opening "Donc" is listed as a marker.
        Check(found.size() == 3,
              "one marker, one filler and one stutter are found, and nothing "
              "else");
        if (found.size() == 3) {
            Check(found[0].kind == DisfluencyKind::Marker &&
                      found[0].range.start_word_index == 0,
                  "'Donc' is listed as a discourse marker");
            Check(found[1].kind == DisfluencyKind::Filler &&
                      found[1].range.start_word_index == 1 &&
                      found[1].range.end_word_index == 1,
                  "'euuuh' is folded onto 'euh' and reported as a filler");
            // The second "on" is the one that runs into "devrait", so the cut
            // has to land on the first.
            Check(found[2].kind == DisfluencyKind::Repetition &&
                      found[2].range.start_word_index == 2 &&
                      found[2].range.end_word_index == 2,
                  "a doubled word drops its first occurrence, not its last");
        }
        // Sorted and non-overlapping is ResolveWordRemoval's precondition,
        // so the detector owes it directly rather than by convention.
        for (size_t index = 1; index < found.size(); ++index)
            Check(found[index].range.start_word_index >
                      found[index - 1].range.end_word_index,
                  "detected ranges are sorted and non-overlapping");
    });

    // AGENT-2026-09 A35 -- discourse markers are listed as their own kind,
    // two-word ones whole.
    Test("FindDisfluencies lists discourse markers", [] {
        std::vector<TranscriptWord> words;
        int64_t frame = 0;
        for (const char* text : {"Donc", "en", "fait", "le", "thème", "en",
                                 "gros", "c'était", "donc", "simple"}) {
            TranscriptWord word;
            word.text = text;
            word.start = {frame, 25};
            word.end = {frame + 5, 25};
            frame += 6;
            words.push_back(word);
        }
        const std::vector<Disfluency> found = FindDisfluencies(words);
        Check(found.size() == 4,
              "four markers: " + std::to_string(found.size()));
        if (found.size() == 4) {
            Check(found[0].kind == DisfluencyKind::Marker &&
                      found[0].text == "Donc" &&
                      found[1].kind == DisfluencyKind::Marker &&
                      found[1].text == "en fait" &&
                      found[1].range.start_word_index == 1 &&
                      found[1].range.end_word_index == 2 &&
                      found[2].text == "en gros" && found[3].text == "donc",
                  "markers carry their word indices, a two-word one whole");
        }
    });

    Test("FindDisfluenciesInClip only names words the clip plays", [] {
        Transcript transcript;
        transcript.media_id = "01K300000000000000000000AA";
        transcript.source_rate = {25, 1};
        transcript.words = {
            {"euh", RationalTime{0, 25}, RationalTime{5, 25}},
            {"bonjour", RationalTime{5, 25}, RationalTime{25, 25}},
            {"euh", RationalTime{50, 25}, RationalTime{55, 25}},
        };
        DocumentClip clip;
        clip.id = "01K300000000000000000000AB";
        clip.source_id = transcript.media_id;
        clip.source_in = RationalTime{0, 25};
        clip.duration = RationalTime{30, 25};

        const std::vector<Disfluency> found =
            FindDisfluenciesInClip(clip, transcript);
        // The second "euh" is real, but it lives past this clip's out point:
        // ApplyOperation would refuse it, so proposing it would only produce
        // an error the caller has to guess its way out of.
        Check(found.size() == 1 && found[0].range.start_word_index == 0,
              "a disfluency outside the clip's source span is not proposed");

        // Indices stay those of the whole transcript -- that is the domain
        // ResolveWordRemoval looks them up in.
        RemoveWordsOperation operation;
        std::string error;
        Check(ResolveWordRemoval(clip, transcript, {found[0].range},
                                 RationalTime{0, 1}, {}, operation, error),
              "the proposed range resolves against the full transcript: " +
                  error);
    });

    Test("FindDisfluencies keeps real words that look like fillers", [] {
        const auto word = [](const std::string& text) {
            return TranscriptWord{text, RationalTime{0, 25},
                                  RationalTime{1, 25}};
        };
        // "eu" is what collapsing "euu" lands on, but it is also the past
        // participle of "avoir"; "bien" starts like "ben". Cutting either
        // would remove meaning, which is the failure this detector must not
        // have.
        const std::vector<TranscriptWord> words = {
            word("j'ai"), word("eu"), word("bien"), word("des"), word("des"),
        };
        const std::vector<Disfluency> found = FindDisfluencies(words);
        Check(found.size() == 1 &&
                  found[0].kind == DisfluencyKind::Repetition &&
                  found[0].range.start_word_index == 3,
              "only the doubled 'des' is reported; 'eu' and 'bien' survive");
    });

    Test("FindDisfluencies ignores punctuation glued to words", [] {
        const auto word = [](const std::string& text) {
            return TranscriptWord{text, RationalTime{0, 25},
                                  RationalTime{1, 25}};
        };
        // Whisper attaches punctuation to the preceding word and sometimes
        // emits two words in one token, so folding has to see through both.
        const std::vector<TranscriptWord> words = {
            word("partiel,"), word("Euh..."), word("c'\u00e9tait"),
            word("? Donc"),   word("donc"),   word("voil\u00e0"),
        };
        const std::vector<Disfluency> found = FindDisfluencies(words);
        // AGENT-2026-09 A35 -- the kept "donc" and "voilà" are markers.
        Check(found.size() == 4,
              "punctuation does not hide a filler or a repetition, and the "
              "markers are listed");
        if (found.size() == 4) {
            Check(found[0].kind == DisfluencyKind::Filler &&
                      found[0].range.start_word_index == 1,
                  "'Euh...' is recognised through its trailing punctuation");
            Check(found[1].kind == DisfluencyKind::Repetition &&
                      found[1].range.start_word_index == 3,
                  "'? Donc' and 'donc' are seen as the same repeated word");
            Check(found[2].kind == DisfluencyKind::Marker &&
                      found[2].range.start_word_index == 4 &&
                      found[3].kind == DisfluencyKind::Marker &&
                      found[3].range.start_word_index == 5,
                  "the kept 'donc' and 'voilà' are listed as markers");
        }
    });

    Test("the configured Whisper model resolves from the local settings", [] {
        const std::filesystem::path root =
            std::filesystem::temp_directory_path() /
            ("cutmachine-whisper-" + std::to_string(::getpid()));
        std::filesystem::create_directories(root);
        const std::filesystem::path envFile = root / ".env";
        const std::filesystem::path model = root / "ggml-test.bin";
        { std::ofstream(model) << "not a real model, but a real file"; }
        ::setenv("CUTMACHINE_ENV_FILE", envFile.string().c_str(), 1);
        ::unsetenv("CUTMACHINE_WHISPER_MODEL");

        // Nothing configured at all: the message has to name both the
        // variable and the file, or the user is told "no" with nowhere to go.
        std::string path;
        std::string reason;
        Check(!ResolveConfiguredWhisperModel(path, reason),
              "an unconfigured model is refused");
        Check(reason.find("CUTMACHINE_WHISPER_MODEL") != std::string::npos &&
                  reason.find(envFile.string()) != std::string::npos,
              "the refusal names the setting and the file to edit: " + reason);

        // Configured through the file.
        {
            std::ofstream(envFile)
                << "# commentaire\nCUTMACHINE_WHISPER_MODEL=" << model.string()
                << "\n";
        }
        path.clear();
        Check(ResolveConfiguredWhisperModel(path, reason) &&
                  path == model.string(),
              "a model configured in the local .env resolves: " + reason);

        // The real environment wins over the file, so a one-off override in
        // front of a command works without editing anything.
        const std::filesystem::path other = root / "ggml-other.bin";
        { std::ofstream(other) << "another real file"; }
        ::setenv("CUTMACHINE_WHISPER_MODEL", other.string().c_str(), 1);
        path.clear();
        Check(ResolveConfiguredWhisperModel(path, reason) &&
                  path == other.string(),
              "an exported variable overrides the file");

        // Configured but wrong: refused before any inference is attempted.
        ::setenv("CUTMACHINE_WHISPER_MODEL",
                 (root / "absent.bin").string().c_str(), 1);
        path.clear();
        Check(!ResolveConfiguredWhisperModel(path, reason),
              "a configured path that is not a file is refused");
        Check(reason.find("absent.bin") != std::string::npos,
              "the refusal names the offending path: " + reason);

        ::unsetenv("CUTMACHINE_WHISPER_MODEL");
        ::unsetenv("CUTMACHINE_ENV_FILE");
        std::error_code cleanup;
        std::filesystem::remove_all(root, cleanup);
    });

    // PRD40 -- ROADMAP.md. A run that looks worse does not take the place of
    // the cached transcript every agent of a series reads.
    Test("a worse transcription does not replace the cached one", [] {
        const auto made = [](size_t words, bool verbatim) {
            Transcript transcript;
            transcript.media_id = "01K300000000000000000000E1";
            transcript.verbatim = verbatim;
            transcript.source_rate = {25, 1};
            // Assessed against 29 s of measured speech, as the CLI does
            // before deciding; the flags are kept only for an assessed one.
            transcript.speech_assessed = true;
            transcript.measured_speech_duration = {29, 1};
            for (size_t index = 0; index < words; ++index) {
                TranscriptWord word;
                word.text = "mot";
                word.start = {static_cast<int64_t>(index) * 10, 25};
                word.end = {static_cast<int64_t>(index) * 10 + 5, 25};
                transcript.words.push_back(word);
            }
            return transcript;
        };
        const Transcript whole = made(80, false);
        Transcript incomplete = made(5, true);
        incomplete.likely_incomplete = true;
        const std::string reason =
            CachedTranscriptPreferredReason(whole, incomplete);
        Check(reason.find("likely_incomplete") != std::string::npos &&
                  reason.find("5 words") != std::string::npos &&
                  reason.find("80") != std::string::npos,
              "five words flagged likely_incomplete do not replace eighty, "
              "whatever the mode: " +
                  reason);
        Transcript hallucinated = made(90, false);
        hallucinated.likely_hallucinated = true;
        Check(!CachedTranscriptPreferredReason(whole, hallucinated).empty(),
              "nor does a transcription flagged likely_hallucinated");
        Check(!CachedTranscriptPreferredReason(whole, made(39, false)).empty(),
              "nor one of fewer than half the words, made the same way");
        Check(
            CachedTranscriptPreferredReason(whole, made(40, false)).empty() &&
                CachedTranscriptPreferredReason(whole, made(30, true)).empty(),
            "half the words, or another mode, replaces it");
        Transcript flaggedCache = made(80, false);
        flaggedCache.likely_incomplete = true;
        Check(
            CachedTranscriptPreferredReason(flaggedCache, incomplete).empty() &&
                CachedTranscriptPreferredReason(Transcript{}, incomplete)
                    .empty(),
            "a cache itself flagged, or empty, never stands in the way");

        // The cache file itself: kept, said, then replaced on request.
        const std::filesystem::path root =
            std::filesystem::temp_directory_path() /
            ("cutmachine-prd40-cache-" + std::to_string(::getpid()));
        std::filesystem::create_directories(root);
        const std::string cache = (root / "media.json").string();
        std::string error;
        Check(SaveAudioTranscript(cache, whole, error),
              "a whole transcript is cached: " + error);
        TranscriptionOutcome kept;
        Transcript read;
        Check(
            InstallTranscriptUnlessWorse(cache, incomplete, false, kept,
                                         error) &&
                kept.cache_kept && kept.cached_words == 80 &&
                !kept.cache_kept_reason.empty() &&
                LoadAudioTranscript(cache, read, error) &&
                read.words.size() == 80,
            "the incomplete run leaves the cached file, and says so: " + error);
        TranscriptionOutcome forced;
        Check(InstallTranscriptUnlessWorse(cache, incomplete, true, forced,
                                           error) &&
                  !forced.cache_kept &&
                  LoadAudioTranscript(cache, read, error) &&
                  read.words.size() == 5,
              "overwrite installs it regardless: " + error);
        TranscriptionOutcome better;
        Check(
            InstallTranscriptUnlessWorse(cache, whole, false, better, error) &&
                !better.cache_kept && LoadAudioTranscript(cache, read, error) &&
                read.words.size() == 80,
            "a whole run replaces a flagged cache: " + error);
        std::error_code cleanup;
        std::filesystem::remove_all(root, cleanup);
    });

    // ITW9 -- docs/roadmap/ITW-2026-09.md. A verbatim pass shaped like the
    // one the engine made of a take in English on 24 October 2026, at
    // 50 i/s -- the crew's lines at the head and tail, words stretched over
    // the speaker's sentence, and none of it -- with three hesitations
    // added; the plain pass of the same take, shortened. The times are the
    // take's, the words are invented. No model: both are written here.
    Test("a plain pass completes a verbatim one left incomplete", [] {
        const auto at = [](int64_t centis) {
            return RationalTime{centis, 100}.rescale(50);
        };
        const auto word = [&](const std::string& text, int64_t start,
                              int64_t end) {
            return TranscriptWord{text, at(start), at(end)};
        };
        Transcript verbatim;
        verbatim.media_id = "01K300000000000000000000F1";
        verbatim.whisper_model = "ggml-large-v3.bin";
        verbatim.detected_language = "en";
        verbatim.verbatim = true;
        verbatim.source_rate = {50, 1};
        verbatim.words = {
            word("so", 6, 30),
            word("it's", 30, 62),
            word("going...", 74, 212),
            // A hesitation where the plain pass heard nothing: kept.
            word("Euh,", 230, 270),
            // Stretched over the sentence: not a hesitation one can trust.
            word("OK,", 630, 848),
            // A hesitation held too long, and one over a plain word.
            word("uhhh", 1100, 1340),
            word("um", 400, 440),
            word("we go again from the top. Keep that pace.", 1256, 1538),
        };
        Transcript plain = verbatim;
        plain.verbatim = false;
        plain.detected_language = "en";
        plain.words = {
            word("And", 8, 42),        word("it's", 42, 82),
            word("rolling.", 82, 178), word("Each", 344, 394),
            word("dawn", 394, 460),    word("the", 460, 480),
            word("boats", 480, 492),   word("leave,", 492, 552),
            word("one", 584, 638),     word("by", 638, 660),
            word("one", 660, 760),     word("again.", 1036, 1092),
            word("Okay,", 1244, 1362), word("let's", 1362, 1402),
        };

        SpeechOnsetReport envelope;
        envelope.media_id = verbatim.media_id;
        envelope.windows_per_second = 50;
        envelope.decode_sample_rate = 16000;
        envelope.groups = {{{1, 50}, {82, 50}, -18, -10},
                           {{145, 50}, {554, 50}, -16, -8},
                           {{585, 50}, {744, 50}, -17, -9},
                           {{760, 50}, {1111, 50}, -17, -9}};
        TranscriptSpeechAssessment assessment;
        std::string error;
        Check(AssessTranscriptAgainstSpeech(verbatim, envelope, assessment,
                                            error) &&
                  assessment.likely_incomplete,
              "eight verbatim words over 20 s of measured speech are "
              "incomplete: " +
                  error);
        ApplyTranscriptSpeechAssessment(verbatim, assessment);

        size_t kept = 0;
        const Transcript merged =
            CompleteVerbatimWithPlainPass(verbatim, plain, kept);
        Check(kept == 1 && merged.words.size() == plain.words.size() + 1 &&
                  merged.plain_pass_words == plain.words.size() &&
                  merged.verbatim && merged.detected_language == "en" &&
                  !merged.speech_assessed && !merged.likely_incomplete,
              "the plain pass's words, one hesitation of the verbatim pass, "
              "still a verbatim transcript, assessed again by the caller");
        bool ordered = true;
        size_t euh = merged.words.size();
        for (size_t index = 0; index < merged.words.size(); ++index) {
            if (index > 0 &&
                merged.words[index].start < merged.words[index - 1].end)
                ordered = false;
            if (merged.words[index].text == "Euh,") euh = index;
        }
        Check(ordered && euh == 3,
              "the hesitation sits between 'rolling.' and 'Each', no word "
              "overlapping another");

        // What the transcription command does with it.
        Transcript taken = verbatim;
        TranscriptionOutcome outcome;
        Check(TakePlainPassOverIncompleteVerbatim(taken, plain, envelope,
                                                  outcome) &&
                  outcome.plain_pass_used && outcome.plain_pass_tried &&
                  outcome.verbatim_pass_words == 8 &&
                  outcome.plain_pass_words == 14 &&
                  outcome.kept_verbatim_words == 1 && outcome.speech_assessed &&
                  !outcome.likely_incomplete && taken.words.size() == 15 &&
                  taken.speech_assessed && !taken.likely_incomplete &&
                  taken.plain_pass_words == 14,
              "the completed transcript takes the verbatim one's place, "
              "assessed and no longer incomplete");

        Transcript left = verbatim;
        TranscriptionOutcome refused;
        Transcript poor = plain;
        poor.words.resize(5);
        Check(!TakePlainPassOverIncompleteVerbatim(left, poor, envelope,
                                                   refused) &&
                  refused.plain_pass_tried && !refused.plain_pass_used &&
                  !refused.plain_pass_detail.empty() &&
                  left.words.size() == verbatim.words.size() &&
                  left.plain_pass_words == 0,
              "a plain pass of no more words leaves the verbatim one, and "
              "says why: " +
                  refused.plain_pass_detail);
        SpeechOnsetReport silent = envelope;
        silent.groups.clear();
        TranscriptionOutcome invented;
        Check(!TakePlainPassOverIncompleteVerbatim(left, plain, silent,
                                                   invented) &&
                  invented.plain_pass_detail.find("likely_hallucinated") !=
                      std::string::npos,
              "nor does a plain pass over no measured speech");

        // The cache says it, and only then.
        const std::filesystem::path root =
            std::filesystem::temp_directory_path() /
            ("cutmachine-itw9-plain-" + std::to_string(::getpid()));
        std::filesystem::create_directories(root);
        const std::string cache = (root / "media.json").string();
        Transcript read;
        Check(SaveAudioTranscript(cache, taken, error) &&
                  LoadAudioTranscript(cache, read, error) &&
                  read.plain_pass_words == 14 && read.verbatim &&
                  read.words.size() == 15,
              "plain_pass_words survives the cache: " + error);
        std::ifstream written(cache);
        std::stringstream text;
        text << written.rdbuf();
        Check(text.str().find("\"verbatim\":true,\"plain_pass_words\":14,") !=
                  std::string::npos,
              "written right after verbatim: " + text.str().substr(0, 200));
        Check(SaveAudioTranscript(cache, plain, error) &&
                  LoadAudioTranscript(cache, read, error) &&
                  read.plain_pass_words == 0,
              "a transcript a plain pass did not complete writes nothing");
        std::ifstream bare(cache);
        std::stringstream bareText;
        bareText << bare.rdbuf();
        Check(bareText.str().find("plain_pass_words") == std::string::npos,
              "and keeps the bytes it always had");
        std::string mislabelled = text.str();
        mislabelled.replace(mislabelled.find("\"verbatim\":true"), 15,
                            "\"verbatim\":false");
        std::ofstream(cache, std::ios::trunc) << mislabelled;
        Check(!LoadAudioTranscript(cache, read, error),
              "a non-verbatim transcript with plain_pass_words is refused");
        std::error_code cleanup;
        std::filesystem::remove_all(root, cleanup);
    });

    Test("ellipses over speech are filled from a pass without them", [] {
        for (const char* ellipsis : {"...", "…", " ... ", "....", "……", ".."}) {
            Check(IsEllipsisOnlyWord(ellipsis),
                  std::string("'") + ellipsis + "' is an ellipsis");
        }
        for (const char* word : {".", "Et...", "a.b", "", " ", "voilà."}) {
            Check(!IsEllipsisOnlyWord(word),
                  std::string("'") + word + "' is not an ellipsis");
        }

        const auto at = [](int64_t centis) {
            return RationalTime{centis, 100}.rescale(50);
        };
        const auto word = [&](const std::string& text, int64_t start,
                              int64_t end) {
            return TranscriptWord{text, at(start), at(end)};
        };
        // A conference take as measured on 15 November 2026: whisper heard
        // the first word, then answered "..." over 14.5 s of voice.
        Transcript standing;
        standing.media_id = "01K300000000000000000000E1";
        standing.whisper_model = "ggml-large-v3.bin";
        standing.verbatim = true;
        standing.source_rate = {50, 1};
        standing.words = {
            word("Alors,", 100, 150),
            word("...", 150, 1600),
            word("merci.", 1600, 1650),
            // Over no measured speech: a sentence trailing off, left alone.
            word("...", 1700, 1720),
        };
        SpeechOnsetReport envelope;
        envelope.media_id = standing.media_id;
        envelope.windows_per_second = 50;
        envelope.decode_sample_rate = 16000;
        envelope.groups = {{{50, 50}, {500, 50}, -30, -20},
                           {{600, 50}, {800, 50}, -31, -21}};
        Check(EllipsisOverSpeech(standing, envelope) == RationalTime{1250, 100},
              "the first ellipsis covers 8.5 s and 4 s of the two speech "
              "groups, the second none");
        SpeechOnsetReport other = envelope;
        other.media_id = "01K300000000000000000000E2";
        Check(EllipsisOverSpeech(standing, other) == RationalTime{0, 100},
              "nothing is counted against another media's envelope");

        Transcript redo = standing;
        redo.words = {
            word("Alors,", 100, 150),
            // Its middle falls under the ellipsis, but it overlaps a kept
            // word: dropped.
            word("et", 140, 170),
            word("on", 170, 200),
            word("a", 200, 220),
            word("fait", 220, 260),
            word("un", 260, 300),
            word("décor", 300, 400),
            word("pour", 400, 450),
            word("le", 450, 480),
            word("film.", 480, 560),
            // Its middle is past the ellipsis: not taken.
            word("voilà", 1580, 1660),
        };
        Transcript filled = standing;
        filled.speech_assessed = true;
        filled.likely_incomplete = true;
        EllipsisRepair repair;
        Check(FillEllipsesFromPass(filled, redo, envelope, repair) &&
                  repair.spans == 1 && repair.filled == 1 &&
                  repair.refused == 0 && repair.words == 8 &&
                  filled.ellipsis_pass_words == 8 &&
                  filled.words.size() == 11 && !filled.speech_assessed &&
                  !filled.likely_incomplete,
              "eight words take the ellipsis' place, the trailing one stays, "
              "and the transcript is left to be assessed again");
        bool ordered = true;
        size_t ellipses = 0;
        for (size_t index = 0; index < filled.words.size(); ++index) {
            if (index > 0 &&
                filled.words[index].start < filled.words[index - 1].end)
                ordered = false;
            if (IsEllipsisOnlyWord(filled.words[index].text)) ++ellipses;
        }
        Check(ordered && ellipses == 1 && filled.words[1].text == "on" &&
                  filled.words[9].text == "merci.",
              "the words are in order, none overlapping another");

        Transcript credit = standing;
        Transcript credited = redo;
        credited.words = {word("Sous-titrage", 200, 600), word("ST'", 600, 700),
                          word("501", 700, 900)};
        Check(!FillEllipsesFromPass(credit, credited, envelope, repair) &&
                  repair.spans == 1 && repair.refused == 1 &&
                  credit.words.size() == standing.words.size() &&
                  credit.ellipsis_pass_words == 0,
              "a caption credit under the ellipsis is refused, and the "
              "ellipsis stays");
        Transcript looped = redo;
        looped.words.clear();
        for (int64_t start = 200; start < 1200; start += 200)
            looped.words.push_back(word("Merci.", start, start + 150));
        Transcript loop = standing;
        Check(!FillEllipsesFromPass(loop, looped, envelope, repair) &&
                  repair.refused == 1 &&
                  loop.words.size() == standing.words.size(),
              "so is a phrase repeated over it");
        Transcript thanked = redo;
        thanked.words = {word("Merci.", 600, 700)};
        Transcript sparse = standing;
        Check(!FillEllipsesFromPass(sparse, thanked, envelope, repair) &&
                  repair.refused == 1 &&
                  sparse.words.size() == standing.words.size(),
              "and one word over 12.5 s of voice, below the floor of "
              "likely_incomplete");
        Transcript empty = standing;
        Transcript silent = redo;
        silent.words = {word("Alors,", 100, 150)};
        Check(!FillEllipsesFromPass(empty, silent, envelope, repair) &&
                  repair.spans == 1 && repair.refused == 0 &&
                  repair.filled == 0,
              "a pass that decoded nothing under it leaves the ellipsis");
        Transcript mismatched = standing;
        Check(!FillEllipsesFromPass(mismatched, redo, other, repair) &&
                  repair.spans == 0,
              "nor is anything filled against another media's envelope");

        // "Sous-titrage" alone is a known credit now: large-v3 signs its
        // credits with other names than Radio-Canada's.
        Transcript creditWords = standing;
        creditWords.words = {word("Sous-titrage", 100, 400),
                             word("ST'", 400, 500), word("501", 500, 700)};
        TranscriptSpeechAssessment assessment;
        std::string error;
        Check(AssessTranscriptAgainstSpeech(creditWords, envelope, assessment,
                                            error) &&
                  assessment.known_hallucination_phrase &&
                  !assessment.likely_hallucinated,
              "'Sous-titrage ST' 501' is known, evidence only: " + error);

        // The cache says it, and only then.
        const std::filesystem::path root =
            std::filesystem::temp_directory_path() /
            ("cutmachine-itw9-ellipsis-" + std::to_string(::getpid()));
        std::filesystem::create_directories(root);
        const std::string cache = (root / "media.json").string();
        Transcript read;
        Check(SaveAudioTranscript(cache, filled, error) &&
                  LoadAudioTranscript(cache, read, error) &&
                  read.ellipsis_pass_words == 8 && read.words.size() == 11,
              "ellipsis_pass_words survives the cache: " + error);
        Check(SaveAudioTranscript(cache, standing, error) &&
                  LoadAudioTranscript(cache, read, error) &&
                  read.ellipsis_pass_words == 0,
              "a transcript nothing filled reads back without it");
        std::ifstream bare(cache);
        std::stringstream bareText;
        bareText << bare.rdbuf();
        Check(bareText.str().find("ellipsis_pass_words") == std::string::npos,
              "and keeps the bytes it always had");
        std::error_code cleanup;
        std::filesystem::remove_all(root, cleanup);
    });

    Test("hesitations are told apart in the verbatim pass's languages", [] {
        for (const char* hesitation : {"euh", "Euuuh,", "heu", "uh", "Um.",
                                       "umm", "eh", "Ah...", "mm", "erm"}) {
            Check(IsHesitationToken(hesitation),
                  std::string(hesitation) + " is a hesitation");
        }
        for (const char* other :
             {"and", "Eh bien", "um poco", "...", "", "嗯。", "OK,", "euro"}) {
            Check(!IsHesitationToken(other),
                  std::string(other) + " is not a hesitation");
        }
    });

    // AL4 -- old bytes and new provenance coexist without a cache hit across
    // policies; malformed requests fail before model loading or audio decode.
    Test("French hesitation decoding has explicit, bounded cache identity", [] {
        const auto profile = WhisperDecodingProfile::FrenchHesitationsV1;
        WhisperDecodingProfile parsed = WhisperDecodingProfile::Default;
        std::string error;
        Check(ParseWhisperDecodingProfile("fr-hesitations-v1", parsed, error) &&
                  parsed == profile,
              "the public profile name resolves");
        Check(!ParseWhisperDecodingProfile("fr-hesitations-v2", parsed, error),
              "an unknown policy cannot silently become default");
        Check(
            ValidateWhisperDecodingRequest(profile, "fr", true, error) &&
                !ValidateWhisperDecodingRequest(profile, "auto", true, error) &&
                !ValidateWhisperDecodingRequest(profile, "en", true, error) &&
                !ValidateWhisperDecodingRequest(profile, "fr", false, error),
            "the evaluated scope is explicit French verbatim");
        const auto root =
            std::filesystem::temp_directory_path() / GenerateUlid();
        const auto cache = root / "media.json";
        Transcript transcript;
        transcript.media_id = GenerateUlid();
        transcript.whisper_model = "ggml-large-v3.bin";
        transcript.language = "fr";
        transcript.verbatim = true;
        transcript.source_rate = {25, 1};
        transcript.words = {{"Euh,", {0, 25}, {5, 25}}};
        Check(SaveAudioTranscript(cache.string(), transcript, error),
              "legacy policy writes: " + error);
        const auto readBytes = [&] {
            std::ifstream input(cache);
            return std::string(std::istreambuf_iterator<char>(input), {});
        };
        const auto legacyBytes = readBytes();
        Check(legacyBytes.find("decoding_profile") == std::string::npos,
              "the default writes no extra metadata");
        Transcript loaded;
        Check(LoadAudioTranscript(cache.string(), loaded, error) &&
                  loaded.decoding_profile == WhisperDecodingProfile::Default,
              "absent metadata means the original decoder");
        WhisperSettings settings;
        settings.whisper_model_path = transcript.whisper_model;
        settings.language = "fr";
        settings.verbatim = true;
        settings.decoding_profile = profile;
        Check(!TranscriptCacheMatches(loaded, transcript.media_id, settings),
              "an old cache cannot satisfy the new profile");
        transcript.decoding_profile = profile;
        Check(SaveAudioTranscript(cache.string(), transcript, error) &&
                  LoadAudioTranscript(cache.string(), loaded, error) &&
                  loaded.decoding_profile == profile &&
                  TranscriptCacheMatches(loaded, transcript.media_id, settings),
              "new provenance survives a cache round-trip: " + error);
        const auto profileBytes = readBytes();
        Transcript plain = transcript;
        plain.verbatim = false;
        plain.decoding_profile = WhisperDecodingProfile::Default;
        plain.words = {{"bonjour", {10, 25}, {20, 25}}};
        size_t kept = 0;
        const auto completed =
            CompleteVerbatimWithPlainPass(transcript, plain, kept);
        Check(completed.decoding_profile == profile &&
                  completed.plain_pass_words == 1 && kept == 1 &&
                  completed.words.size() == 2,
              "a plain fallback preserves both decoder provenance and the "
              "filler");
        settings.decoding_profile = WhisperDecodingProfile::Default;
        Check(!TranscriptCacheMatches(loaded, transcript.media_id, settings),
              "the new profile cannot masquerade as the original decoder");
        loaded.decoding_profile = WhisperDecodingProfile::Default;
        Check(SaveAudioTranscript(cache.string(), loaded, error) &&
                  readBytes() == legacyBytes,
              "returning to the legacy policy restores its exact bytes");
        std::string unknown = profileBytes;
        unknown.replace(unknown.find("fr-hesitations-v1"), 17,
                        "unknown-profile");
        std::ofstream(cache) << unknown;
        Check(!LoadAudioTranscript(cache.string(), loaded, error),
              "unknown provenance is refused");
        transcript.language = "en";
        Check(!SaveAudioTranscript(cache.string(), transcript, error),
              "a cache writer cannot label English as this French profile");
        const auto timeline = GenerateUlid();
        Check(
            TimelineTranscriptCachePath(root, timeline, true) ==
                    root / "timeline-transcripts" /
                        (timeline + ".verbatim.json") &&
                TimelineTranscriptCachePath(root, timeline, true, profile) !=
                    TimelineTranscriptCachePath(root, timeline, true),
            "timeline policies have separate files, with the old path intact");
        // Verify the hash guard before allowing an arbitrary model to load.
        const auto fakeModel = root / "ggml-large-v3-hesitations-s075.bin";
        std::ofstream(fakeModel) << "not the evaluated weights";
        bool refusedModel = false;
        {
            MediaTaskManager manager;
            manager.Enqueue(
                MediaTaskKind::Transcription, "profile guard",
                [&](MediaTaskContext& context, std::string& taskError) {
                    refusedModel =
                        !ValidateWhisperDecodingModel(
                            profile, fakeModel.string(), context, taskError) &&
                        taskError.find("SHA-256") != std::string::npos;
                    return refusedModel;
                });
            Check(manager.WaitForIdle(30000), "model guard terminates");
        }
        Check(refusedModel,
              "a plausible filename cannot bypass model identity");
        std::filesystem::remove_all(root);
    });

    // AL4 -- decided on 15 November 2026: the profile is the normal use, on
    // weights of their own. A request that names none gets it for French
    // verbatim when the hesitations setting names the evaluated weights,
    // which a three-byte file stands for here (the SHA-256 of "abc" is the
    // FIPS 180-2 example).
    Test(
        "an unnamed decoding profile follows language, verbatim and weights",
        [] {
            const auto root =
                std::filesystem::temp_directory_path() / GenerateUlid();
            std::filesystem::create_directories(root);
            const auto model = root / "model.bin";
            const auto evaluatedPath = root / "evaluated.bin";
            const auto sameSize = root / "same-size.bin";
            const auto otherSize = root / "other-size.bin";
            std::ofstream(model, std::ios::binary) << "the model";
            std::ofstream(evaluatedPath, std::ios::binary) << "abc";
            std::ofstream(sameSize, std::ios::binary) << "abd";
            std::ofstream(otherSize, std::ios::binary) << "abcd";
            const ScopedEvaluatedWhisperModelForTesting evaluated(
                3,
                "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f200"
                "15ad");
            const auto hesitations =
                WhisperDecodingProfile::FrenchHesitationsV1;
            const auto original = WhisperDecodingProfile::Default;
            MediaTaskManager manager;
            // In a task, as every caller does: reading the weights can be
            // cancelled.
            const auto inTask =
                [&](const std::function<void(MediaTaskContext&)>& work) {
                    manager.Enqueue(
                        MediaTaskKind::Transcription, "profile",
                        [&](MediaTaskContext& context, std::string&) {
                            work(context);
                            return true;
                        });
                    Check(manager.WaitForIdle(30000),
                          "the resolution terminates");
                };
            const auto resolve = [&](const WhisperDecodingRequest& request,
                                     const std::string& language, bool verbatim,
                                     const std::filesystem::path& weights,
                                     WhisperDecodingChoice& choice,
                                     std::string& error) {
                bool resolved = false;
                inTask([&](MediaTaskContext& context) {
                    resolved = ResolveWhisperDecodingProfile(
                        request, language, verbatim, model.string(),
                        weights.empty() ? std::string() : weights.string(),
                        context, choice, error);
                });
                return resolved;
            };
            struct Case {
                WhisperDecodingRequest request;
                std::string language;
                bool verbatim;
                std::filesystem::path weights;
                WhisperDecodingProfile expected;
                bool implicit;
                std::filesystem::path runsOn;
                std::string what;
            };
            const std::size_t hashedBefore = WhisperModelDigestsComputed();
            for (const Case& item : std::vector<Case>{
                     {{},
                      "fr",
                      true,
                      evaluatedPath,
                      hesitations,
                      true,
                      evaluatedPath,
                      "French verbatim gets the profile on the evaluated "
                      "weights"},
                     {original, "fr", true, evaluatedPath, original, false,
                      model, "default named keeps the model, even then"},
                     {hesitations, "fr", true, evaluatedPath, hesitations,
                      false, evaluatedPath,
                      "the profile named runs on its weights"},
                     {hesitations,
                      "fr",
                      true,
                      {},
                      hesitations,
                      false,
                      model,
                      "without them, on the model, which loading checks"},
                     {hesitations, "fr", true, sameSize, hesitations, false,
                      model, "and with other weights set"},
                     {{},
                      "auto",
                      true,
                      evaluatedPath,
                      original,
                      true,
                      model,
                      "a detected language is not French"},
                     {{},
                      "en",
                      true,
                      evaluatedPath,
                      original,
                      true,
                      model,
                      "nor is English: the weights serve French only"},
                     {{},
                      "fr",
                      false,
                      evaluatedPath,
                      original,
                      true,
                      model,
                      "a plain transcription keeps the model"},
                     {{},
                      "fr",
                      true,
                      sameSize,
                      original,
                      true,
                      model,
                      "other weights of the same size are not used"},
                     {{},
                      "fr",
                      true,
                      otherSize,
                      original,
                      true,
                      model,
                      "nor weights of another size"},
                     {{},
                      "fr",
                      true,
                      {},
                      original,
                      true,
                      model,
                      "nor anything when the setting is unset"},
                     {{},
                      "fr",
                      true,
                      root / "absent.bin",
                      original,
                      true,
                      model,
                      "or names no file"}}) {
                WhisperDecodingChoice choice;
                std::string error;
                Check(resolve(item.request, item.language, item.verbatim,
                              item.weights, choice, error) &&
                          choice.profile == item.expected &&
                          choice.implicit == item.implicit &&
                          choice.model_path == item.runsOn.string(),
                      item.what + ": " + choice.model_path + " " + error);
            }
            Check(WhisperModelDigestsComputed() - hashedBefore == 2,
                  "only the two files of the evaluated size were read, once "
                  "each, and the model never");
            WhisperDecodingChoice choice;
            std::string error;
            Check(!resolve(hesitations, "en", true, evaluatedPath, choice,
                           error) &&
                      error.find("language=fr") != std::string::npos,
                  "the profile named outside its scope is still refused");

            // The digest is remembered by path, size and modification time.
            const std::size_t hashed = WhisperModelDigestsComputed();
            const auto known = KnownWhisperDecodingChoice(
                {}, "fr", true, model.string(), evaluatedPath.string());
            Check(known && known->profile == hesitations && known->implicit &&
                      known->model_path == evaluatedPath.string(),
                  "recognized weights are known without reading them again");
            Check(resolve({}, "fr", true, evaluatedPath, choice, error) &&
                      choice.profile == hesitations,
                  "a second transcription resolves the same: " + error);
            bool accepted = false;
            inTask([&](MediaTaskContext& context) {
                accepted = ValidateWhisperDecodingModel(
                    hesitations, evaluatedPath.string(), context, error);
            });
            Check(accepted, "the model check at loading accepts them");
            Check(WhisperModelDigestsComputed() == hashed,
                  "neither reads the weights again");
            Check(
                KnownWhisperDecodingModel(otherSize.string()) ==
                        std::optional<bool>(false) &&
                    !KnownWhisperDecodingModel((root / "absent.bin").string()),
                "another size is known unread, a missing file is not");
            std::filesystem::last_write_time(
                evaluatedPath, std::filesystem::last_write_time(evaluatedPath) +
                                   std::chrono::seconds(5));
            Check(!KnownWhisperDecodingChoice({}, "fr", true, model.string(),
                                              evaluatedPath.string()),
                  "a file modified since is no longer known");
            Check(resolve({}, "fr", true, evaluatedPath, choice, error) &&
                      choice.profile == hesitations &&
                      WhisperModelDigestsComputed() == hashed + 1,
                  "and is read once more");

            // The provenance the cache keeps is the profile and the
            // weights that ran.
            WhisperSettings configured;
            configured.whisper_model_path = model.string();
            configured.language = "fr";
            configured.verbatim = true;
            WhisperSettings settings = configured;
            bool settled = false;
            inTask([&](MediaTaskContext& context) {
                settled =
                    ResolveWhisperSettings({}, evaluatedPath.string(), context,
                                           settings, choice, error);
            });
            Check(
                settled && settings.decoding_profile == hesitations &&
                    settings.whisper_model_path == evaluatedPath.string() &&
                    choice.implicit,
                "the settings carry the profile and weights chosen: " + error);
            Transcript transcript;
            transcript.media_id = GenerateUlid();
            transcript.whisper_model = "evaluated.bin";
            transcript.language = "fr";
            transcript.verbatim = true;
            transcript.decoding_profile = settings.decoding_profile;
            transcript.source_rate = {25, 1};
            transcript.words = {{"Euh,", {0, 25}, {5, 25}}};
            const auto cache = root / "media.json";
            Transcript loaded;
            Check(
                SaveAudioTranscript(cache.string(), transcript, error) &&
                    LoadAudioTranscript(cache.string(), loaded, error) &&
                    loaded.decoding_profile == hesitations &&
                    TranscriptCacheMatches(loaded, transcript.media_id,
                                           settings),
                "a transcript chosen so is cached as the profile's: " + error);
            WhisperSettings onModel = configured;
            onModel.decoding_profile = hesitations;
            Check(
                !TranscriptCacheMatches(loaded, transcript.media_id, onModel) &&
                    !TranscriptCacheMatches(loaded, transcript.media_id,
                                            configured),
                "and answers neither the model with the profile nor "
                "default named");

            // ITW9 -- the passes made again keep the model and the original
            // decoder when they are plain, whatever the verbatim pass ran.
            const WhisperSettings plain = PlainFallbackSettings(configured);
            const WhisperSettings plainRedo =
                EllipsisRedoSettings(settings, configured, false);
            const WhisperSettings verbatimRedo =
                EllipsisRedoSettings(settings, configured, true);
            Check(!plain.verbatim && plain.decoding_profile == original &&
                      plain.whisper_model_path == model.string() &&
                      !plain.suppress_ellipsis,
                  "the plain fallback decodes as default, with the model");
            Check(!plainRedo.verbatim &&
                      plainRedo.decoding_profile == original &&
                      plainRedo.whisper_model_path == model.string() &&
                      plainRedo.suppress_ellipsis,
                  "the plain pass without ellipses too");
            Check(
                verbatimRedo.verbatim &&
                    verbatimRedo.decoding_profile == hesitations &&
                    verbatimRedo.whisper_model_path == evaluatedPath.string() &&
                    verbatimRedo.suppress_ellipsis,
                "the verbatim pass without ellipses decodes as the "
                "verbatim pass it repairs, on its weights");
            std::filesystem::remove_all(root);
        });

    if (failures > 0) {
        std::cerr << failures << " failure(s)\n";
        return 1;
    }
    std::cout << "All transcription tests passed\n";
    return 0;
}
