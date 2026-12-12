// DC3 -- docs/roadmap/DECOUPAGE-2026-10.md. What the window's « Transcrire »
// actions decide around their Whisper tasks (TranscriptionTasks.h): the
// rushes a timeline transcription reads under mute and solo, a cached
// transcript reused only for the exact request, an ended task's effect on
// its timeline batch, the subtitle track S1 and its refusals, and the media
// panel's counted lines. Until DC3 they were written in the window's
// transcription handlers, which the window test never runs. Portable: no
// AppKit, no FFmpeg, no Whisper.

#include "TranscriptionTasks.h"

#include <filesystem>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

#include "TestSupport.h"

namespace {

const Ulid kVoice = "01K50000000000000000000001";
const Ulid kRecorder = "01K50000000000000000000002";
const Ulid kSilent = "01K50000000000000000000003";
const Ulid kV1 = "01K50000000000000000000010";
const Ulid kV2 = "01K50000000000000000000011";
const Ulid kA1 = "01K50000000000000000000012";
const Ulid kA2 = "01K50000000000000000000013";

LibraryMedia Media(const Ulid& id, bool audio) {
    LibraryMedia media;
    media.id = id;
    media.path = id + ".mov";
    media.filename = id + ".mov";
    media.has_video = true;
    media.has_audio = audio;
    media.rate = {25, 1};
    media.duration = {1000, 25};
    return media;
}

DocumentClip Clip(const std::string& id, const Ulid& media, int64_t at,
                  int64_t sourceIn, int64_t frames) {
    DocumentClip clip;
    clip.id = id;
    clip.source_id = media;
    clip.source_in = {sourceIn, 25};
    clip.duration = {frames, 25};
    clip.timeline_in = {at, 25};
    return clip;
}

// The voice on V1 and A1, twice; the recorder on A2 under the first shot;
// a silent rush on A1 after them.
Document TranscriptionDocument() {
    Document document;
    document.sequence.frame_rate = {25, 1};
    for (const LibraryMedia& media :
         {Media(kVoice, true), Media(kRecorder, true), Media(kSilent, false)}) {
        document.library.push_back(media);
        document.sources.push_back(
            {media.id, media.path, media.rate, media.duration});
    }
    DocumentTrack v1{kV1, "video", 0, {}};
    v1.clips = {Clip("01K5000000000000000000V001", kVoice, 0, 0, 100),
                Clip("01K5000000000000000000V002", kVoice, 100, 200, 100)};
    DocumentTrack a1{kA1, "audio", 1, {}};
    a1.clips = {Clip("01K5000000000000000000A001", kVoice, 0, 0, 100),
                Clip("01K5000000000000000000A002", kVoice, 100, 200, 100),
                Clip("01K5000000000000000000A003", kSilent, 200, 0, 50)};
    DocumentTrack a2{kA2, "audio", 2, {}};
    a2.clips = {Clip("01K5000000000000000000A004", kRecorder, 0, 0, 100)};
    document.sequence.tracks = {v1, a1, a2};
    return document;
}

DocumentTrack& Track(Document& document, const Ulid& id) {
    for (DocumentTrack& track : document.sequence.tracks)
        if (track.id == id) return track;
    throw std::runtime_error("no track " + id);
}

// Words every 20 frames over the rush's first 300 frames, each 10 long.
Transcript Words(const Ulid& media) {
    Transcript transcript;
    transcript.media_id = media;
    transcript.whisper_model = "ggml-base.bin";
    transcript.language = "fr";
    transcript.source_rate = {25, 1};
    for (int64_t start = 0; start < 300; start += 20)
        transcript.words.push_back(
            {"mot" + std::to_string(start), {start, 25}, {start + 10, 25}});
    return transcript;
}

}  // namespace

int main() {
    using namespace ui::transcription_tasks;

    Test("the rushes read are the ones heard, under mute and solo", [] {
        Document document = TranscriptionDocument();
        Check(HeardTimelineMedia(document) == std::set<Ulid>{kVoice, kRecorder},
              "the voice and the recorder; the silent rush has no sound");
        Track(document, kA2).muted = true;
        Check(HeardTimelineMedia(document) == std::set<Ulid>{kVoice},
              "A2 muted: the voice alone");
        Track(document, kA2).muted = false;
        Track(document, kA2).solo = true;
        Check(HeardTimelineMedia(document) == std::set<Ulid>{kRecorder},
              "A2 solo: the recorder alone");
        Track(document, kA2).muted = true;
        Check(HeardTimelineMedia(document).empty(),
              "A2 solo and muted: it still silences A1, as the mix does");
        Track(document, kA2) = DocumentTrack{kA2, "audio", 2, {}};
        for (DocumentClip& clip : Track(document, kA1).clips)
            clip.enabled = false;
        Check(HeardTimelineMedia(document).empty(),
              "A1's clips disabled, A2 empty: nothing is heard");
        Track(document, kV1).solo = true;
        for (DocumentClip& clip : Track(document, kA1).clips)
            clip.enabled = true;
        Check(HeardTimelineMedia(document) == std::set<Ulid>{kVoice},
              "a solo video track does not solo the sound");
    });

    Test("a rush already transcribing is found", [] {
        const std::map<Ulid, PendingTranscription> pending{
            {"T1", {kRecorder, "", "", "/r.json", false}}};
        Check(AnyTranscriptionOf(pending, {kVoice, kRecorder}) &&
                  !AnyTranscriptionOf(pending, {kVoice}) &&
                  !AnyTranscriptionOf({}, {kVoice}),
              "the recorder is, the voice is not");
    });

    Test("a cached transcript is reused for the exact request only", [] {
        const std::filesystem::path folder =
            std::filesystem::temp_directory_path() /
            ("cutmachine-transcription-tasks-" + GenerateUlid());
        const std::filesystem::path project = folder / "film.cutmachine";
        Check(TranscriptPath(project, kVoice) ==
                  folder / ".cutmachine" / "transcripts" / (kVoice + ".json"),
              "the transcript sits in the project folder's .cutmachine");
        WhisperSettings known;
        known.whisper_model_path = "/models/ggml-base.bin";
        known.language = "fr";
        Check(!MatchingCachedTranscript(project, kVoice, &known),
              "no file, no cache");
        std::filesystem::create_directories(
            TranscriptPath(project, kVoice).parent_path());
        std::string error;
        Check(SaveAudioTranscript(TranscriptPath(project, kVoice).string(),
                                  Words(kVoice), error),
              "the transcript is saved: " + error);
        const auto cached = MatchingCachedTranscript(project, kVoice, &known);
        Check(cached && *cached == TranscriptPath(project, kVoice),
              "the same model and language: reused");
        Check(!MatchingCachedTranscript(project, kVoice, nullptr),
              "settings not known: the task decides, not this");
        WhisperSettings verbatim = known;
        verbatim.verbatim = true;
        Check(!MatchingCachedTranscript(project, kVoice, &verbatim),
              "the verbatim reading is another cache");
        WhisperSettings english = known;
        english.language = "en";
        Check(!MatchingCachedTranscript(project, kVoice, &english),
              "another language is another cache");
        std::filesystem::remove_all(folder);
    });

    Test("an ended task leaves its batch and gives it its outcome", [] {
        std::map<Ulid, PendingTimelineTranscription> timelines;
        PendingTimelineTranscription batch;
        batch.task_ids = {"T1", "T2", "T3"};
        timelines.emplace("B", batch);
        const PendingTranscription alone{kVoice, "", "", "/v.json", false};
        Check(!SettleBatchTask(timelines, alone, "T0",
                               MediaTaskState::Succeeded, ""),
              "a rush transcribed alone is the caller's to say");
        const PendingTranscription first{kVoice, "", "B", "/v.json", false};
        Check(SettleBatchTask(timelines, first, "T1", MediaTaskState::Succeeded,
                              "ignored") &&
                  timelines.at("B").task_ids == std::set<Ulid>{"T2", "T3"} &&
                  timelines.at("B").error.empty(),
              "a success leaves the batch, with no error");
        Check(SettleBatchTask(timelines, first, "T2", MediaTaskState::Failed,
                              "no weights") &&
                  timelines.at("B").error == "no weights",
              "a failure gives the batch its error");
        Check(SettleBatchTask(timelines, first, "T3", MediaTaskState::Cancelled,
                              "") &&
                  timelines.at("B").task_ids.empty() &&
                  timelines.at("B").error == "timeline transcription cancelled",
              "a cancel says so, and the batch has no task left");
        timelines.clear();
        Check(SettleBatchTask(timelines, first, "T4", MediaTaskState::Failed,
                              "late"),
              "a batch already gone takes the task, and says nothing");
    });

    Test("one rush's subtitles: its shots on the video tracks", [] {
        Document document = TranscriptionDocument();
        SubtitleTrackPlan plan =
            SubtitleTrackOfMedia(document, Words(kVoice), kVoice);
        Check(plan.refusal == SubtitleTrackRefusal::None && plan.operation &&
                  !plan.cues.empty(),
              "the two shots give cues and a track");
        bool ordered = true;
        for (size_t index = 1; index < plan.cues.size(); ++index)
            ordered = ordered && !(plan.cues[index].timeline_in <
                                   plan.cues[index - 1].timeline_in);
        Check(ordered &&
                  plan.cues.front().timeline_in < RationalTime(100, 25) &&
                  RationalTime(100, 25) <= plan.cues.back().timeline_in,
              "in timeline order, from both shots");
        Check(plan.operation->kind == "caption" && plan.operation->index == 3 &&
                  plan.operation->clips.size() == plan.cues.size(),
              "a caption track above every track, one clip per cue");
        Check(SubtitleTrackOfMedia(document, Words(kRecorder), kRecorder)
                      .refusal == SubtitleTrackRefusal::NoCue,
              "the recorder has no shot on a video track: no cue");
        DocumentTrack v2{kV2, "video", 4, {}};
        v2.clips = {Clip("01K5000000000000000000V003", kVoice, 50, 0, 100)};
        document.sequence.tracks.push_back(v2);
        plan = SubtitleTrackOfMedia(document, Words(kVoice), kVoice);
        Check(plan.refusal == SubtitleTrackRefusal::Overlap && !plan.operation,
              "the rush twice at once, on V1 and V2: one track cannot hold "
              "it");
    });

    Test("the timeline's subtitles: its heard clips on the audio tracks", [] {
        Document document = TranscriptionDocument();
        const std::map<Ulid, Transcript> both{{kVoice, Words(kVoice)},
                                              {kRecorder, Words(kRecorder)}};
        Check(SubtitleTrackOfTimeline(document, both).refusal ==
                  SubtitleTrackRefusal::Overlap,
              "the voice and the recorder speak at once: refused");
        Track(document, kA2).muted = true;
        const SubtitleTrackPlan plan = SubtitleTrackOfTimeline(document, both);
        Check(plan.refusal == SubtitleTrackRefusal::None && plan.operation &&
                  plan.operation->index == 3,
              "A2 muted: the voice alone makes the track");
        Check(SubtitleTrackOfTimeline(document, {}).refusal ==
                  SubtitleTrackRefusal::NoCue,
              "no transcript: no cue");
    });

    Test("the media panel's lines count as the window wrote them", [] {
        Check(TimelineTranscriptionStartLine(1) ==
                      "Transcription de la timeline · 1 source…" &&
                  TimelineTranscriptionStartLine(2) ==
                      "Transcription de la timeline · 2 sources…",
              "the start of a timeline transcription");
        Check(MediaSubtitlesLine(1) ==
                      "Transcript prêt · 1 sous-titre ajouté sur S1" &&
                  MediaSubtitlesLine(3) ==
                      "Transcript prêt · 3 sous-titres ajoutés sur S1",
              "a rush's subtitles");
        Check(TimelineSubtitlesLine(1) ==
                      "Timeline transcrite · 1 sous-titre sur S1" &&
                  TimelineSubtitlesLine(0) ==
                      "Timeline transcrite · 0 sous-titres sur S1",
              "the timeline's subtitles, zero in the plural");
    });

    if (failures != 0) {
        std::cerr << failures << " transcription task check(s) failed\n";
        return 1;
    }
    std::cout << "all transcription task tests passed\n";
    return 0;
}
