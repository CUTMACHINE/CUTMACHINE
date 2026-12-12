// RC1 -- docs/roadmap/RACCORDS-2026-10.md. The portable half of a review of
// the junctions: which junctions a timeline holds, the frames of a band,
// the sound and picture measures on synthetic samples and planes, the alerts
// each threshold raises, and the review's loop with a renderer that renders
// nothing. No FFmpeg, no disk.
//
// RT1, RT5, RT6 -- docs/roadmap/RETOURS-2026-12.md. The cuts the picture
// shows between two tracks, the film's speech edges against the rush, the
// sentence ends on a synthetic voice, and the list to listen to.

#include "CutReview.h"
#include "WordBoundaries.h"

#include <cmath>
#include <cstdint>
#include <functional>
#include <iostream>
#include <string>
#include <vector>

#include "TestSupport.h"

namespace {

// This suite's own named test, which TestSupport.h's Test would otherwise
// take the place of for a lambda; kept, with its output.
void Case(const std::string& name, const std::function<void()>& body) {
    const int before = failures;
    body();
    std::cout << (failures == before ? "PASS: " : "FAIL: ") << name << '\n';
}

const Ulid kRushA = "01K9R000000000000000000001";
const Ulid kRushB = "01K9R000000000000000000002";

DocumentClip Clip(const Ulid& id, const Ulid& source, int64_t in,
                  int64_t length, int64_t at) {
    DocumentClip clip;
    clip.id = id;
    clip.source_id = source;
    clip.source_in = {in, 25};
    clip.duration = {length, 25};
    clip.timeline_in = {at, 25};
    clip.include_audio = false;
    return clip;
}

// V1: A [0,50) from rush A, B [50,100) from rush B, C [100,150) from rush B
// jumping 50 frames ahead, D [150,175) reading on from C. A1 the same cuts,
// except that its third clip starts after a gap. A hidden V2 and a muted A2
// cut too, and must not count.
Document Montage() {
    Document document;
    document.sequence.id = "01K9R00000000000000000000S";
    document.sequence.width = 320;
    document.sequence.height = 180;
    document.sequence.frame_rate = {25, 1};
    document.sources = {{kRushA, "a.mov", {25, 1}, {500, 25}},
                        {kRushB, "b.mov", {25, 1}, {500, 25}}};
    DocumentTrack video{"01K9R0000000000000000000T0", "video", 0, {}};
    video.clips = {Clip("01K9R00000000000000000000A", kRushA, 0, 50, 0),
                   Clip("01K9R00000000000000000000B", kRushB, 0, 50, 50),
                   Clip("01K9R00000000000000000000C", kRushB, 100, 50, 100),
                   Clip("01K9R00000000000000000000D", kRushB, 150, 25, 150)};
    DocumentTrack audio{"01K9R0000000000000000000T1", "audio", 1, {}};
    audio.clips = {Clip("01K9R00000000000000000001A", kRushA, 0, 50, 0),
                   Clip("01K9R00000000000000000001B", kRushB, 0, 50, 50),
                   Clip("01K9R00000000000000000001C", kRushB, 100, 40, 110)};
    DocumentTrack hidden{"01K9R0000000000000000000T2", "video", 2, {}};
    hidden.visible = false;
    hidden.clips = {Clip("01K9R00000000000000000002A", kRushA, 0, 10, 0),
                    Clip("01K9R00000000000000000002B", kRushA, 20, 10, 10)};
    DocumentTrack muted{"01K9R0000000000000000000T3", "audio", 3, {}};
    muted.muted = true;
    muted.clips = {Clip("01K9R00000000000000000003A", kRushA, 0, 10, 0),
                   Clip("01K9R00000000000000000003B", kRushA, 20, 10, 10)};
    document.sequence.tracks = {video, audio, hidden, muted};
    return document;
}

// Interleaved stereo: `seconds` of a deterministic noise at `amplitude`,
// plus a 440 Hz tone at `tone` over [toneFrom, toneTo) seconds.
std::vector<float> Sound(double seconds, double amplitude,
                         double afterAmplitude, double cutSeconds,
                         double tone = 0.0, double toneFrom = 0.0,
                         double toneTo = 0.0) {
    const int64_t count = static_cast<int64_t>(std::llround(seconds * 48000));
    std::vector<float> samples;
    samples.reserve(static_cast<size_t>(count) * 2);
    uint32_t state = 12345;
    for (int64_t index = 0; index < count; ++index) {
        const double time = static_cast<double>(index) / 48000.0;
        state = (state * 1664525u) + 1013904223u;
        const double noise =
            (static_cast<double>(state >> 8) / 8388608.0) - 1.0;
        double value =
            noise * (time < cutSeconds ? amplitude : afterAmplitude) * 1.7;
        if (time >= toneFrom && time < toneTo)
            value += tone * std::sin(2.0 * 3.14159265358979 * 440.0 * time);
        samples.push_back(static_cast<float>(value));
        samples.push_back(static_cast<float>(value));
    }
    return samples;
}

// A 2 s window, cut at its middle, at 25 fps.
CutInspectionPlan Window() {
    CutInspectionPlan plan;
    plan.rate = {25, 1};
    plan.first = 25;
    plan.cut = 50;
    plan.end = 75;
    plan.shown = {48, 49, 50, 51};
    return plan;
}

// A 64x36 plane: a diagonal gradient shifted by `shift` pixels, with a
// block of `block` grey.
std::vector<uint8_t> Plane(int32_t shift, uint8_t block = 0,
                           int32_t blockLeft = 0) {
    std::vector<uint8_t> plane(64 * 36);
    for (int32_t y = 0; y < 36; ++y) {
        for (int32_t x = 0; x < 64; ++x) {
            plane[static_cast<size_t>((y * 64) + x)] =
                static_cast<uint8_t>(((x + shift) * 3 + y * 2) % 256);
        }
    }
    if (block != 0) {
        for (int32_t y = 8; y < 28; ++y)
            for (int32_t x = blockLeft; x < blockLeft + 16 && x < 64; ++x)
                plane[static_cast<size_t>((y * 64) + x)] = block;
    }
    return plane;
}

TimelineJunction SoundAndPicture() {
    TimelineJunction junction;
    junction.frame = 50;
    junction.picture = true;
    junction.sound = true;
    TimelineJunctionCut video;
    video.track_kind = "video";
    video.outgoing_source_id = kRushA;
    video.incoming_source_id = kRushB;
    TimelineJunctionCut audio = video;
    audio.track_kind = "audio";
    junction.cuts = {video, audio};
    return junction;
}

bool HasAlert(const JunctionReview& review, const std::string& kind) {
    for (const CutReviewAlert& alert : review.alerts)
        if (alert.kind == kind) return true;
    return false;
}

// RT1 -- V1: the interview I [0,100) from rush A. V2 above it: cutaways C
// [30,60) and D [80,90) from rush B, and E [92,96) reading rush A on from
// I's own frames. A1: the interview's sound, cut at 80. Only 80 is a
// junction of a track; the picture changes shot at 30, 60, 80, 90, 92, 96.
const Ulid kInterviewClip = "01K9R00000000000000000010A";
const Ulid kCutawayC = "01K9R00000000000000000010C";
const Ulid kCutawayD = "01K9R00000000000000000010D";
const Ulid kCutawayE = "01K9R00000000000000000010E";
const Ulid kInterviewTrack = "01K9R0000000000000000001T0";
const Ulid kCutawayTrack = "01K9R0000000000000000001T2";

Document Cutaways() {
    Document document;
    document.sequence.id = "01K9R00000000000000000000S";
    document.sequence.width = 320;
    document.sequence.height = 180;
    document.sequence.frame_rate = {25, 1};
    document.sources = {{kRushA, "a.mov", {25, 1}, {500, 25}},
                        {kRushB, "b.mov", {25, 1}, {500, 25}}};
    DocumentTrack interview{kInterviewTrack, "video", 0, {}};
    interview.clips = {Clip(kInterviewClip, kRushA, 0, 100, 0)};
    DocumentTrack sound{"01K9R0000000000000000001T1", "audio", 1, {}};
    sound.clips = {Clip("01K9R00000000000000000011A", kRushA, 0, 80, 0),
                   Clip("01K9R00000000000000000011B", kRushA, 120, 20, 80)};
    DocumentTrack cutaways{kCutawayTrack, "video", 2, {}};
    cutaways.clips = {Clip(kCutawayC, kRushB, 0, 30, 30),
                      Clip(kCutawayD, kRushB, 100, 10, 80),
                      Clip(kCutawayE, kRushA, 92, 4, 92)};
    document.sequence.tracks = {interview, sound, cutaways};
    return document;
}

const TimelineJunctionCut* ShownCut(const TimelineJunction& junction) {
    for (const TimelineJunctionCut& cut : junction.cuts)
        if (cut.track_kind == "shown") return &cut;
    return nullptr;
}

// RT1, RT5 -- rush A's alignment and envelope: words w1 [100,110), w2
// [112,125), w3 [125,140), w4 [160,175) and, by default, w5 [176,190);
// voice at -20 dBFS on every word, the room at -60 between them.
constexpr int64_t kVoiceLevel = 100000;
constexpr int64_t kRoomLevel = 1000;

TimelineWordSource RushWords(int64_t fifthStart = 176, int64_t fifthEnd = 190) {
    const std::vector<std::pair<int64_t, int64_t>> frames = {
        {100, 110}, {112, 125}, {125, 140}, {160, 175}, {fifthStart, fifthEnd}};
    TimelineWordSource source;
    source.transcript.media_id = kRushA;
    source.transcript.source_rate = {25, 1};
    source.transcript.word_timing = "nemo";
    source.has_envelope = true;
    SpeechOnsetReport& envelope = source.envelope;
    envelope.media_id = kRushA;
    envelope.windows_per_second = 50;
    envelope.decode_sample_rate = 16000;
    envelope.speech_level = kVoiceLevel;
    envelope.noise_floor = kRoomLevel;
    envelope.levels.assign(1000, kRoomLevel);
    int index = 0;
    for (const auto& [start, end] : frames) {
        TranscriptWord word;
        word.text = "w" + std::to_string(++index);
        word.start = {start, 25};
        word.end = {end, 25};
        source.transcript.words.push_back(word);
        for (int64_t frame = start; frame < end; ++frame) {
            envelope.levels[static_cast<size_t>(frame) * 2] = kVoiceLevel;
            envelope.levels[static_cast<size_t>(frame) * 2 + 1] = kVoiceLevel;
        }
    }
    std::string error;
    Check(ResolveWordBoundaries(source.transcript, &source.envelope,
                                SpeechOnsetThresholds{}, WordBoundaryRules{},
                                source.boundaries, error),
          "the rush's word bounds resolve: " + error);
    return source;
}

// RT1, RT5 -- V1 one picture [0,54) of rush A; A1: H reads rush A from 102
// for 38 frames (w1 cut into at its in, w2 and w3 whole), T from 160 for 16
// (w4 whole, one frame before its out, the voice of w5 right after it).
Document Speech() {
    Document document;
    document.sequence.id = "01K9R00000000000000000000S";
    document.sequence.width = 320;
    document.sequence.height = 180;
    document.sequence.frame_rate = {25, 1};
    document.sources = {{kRushA, "a.mov", {25, 1}, {500, 25}}};
    DocumentTrack picture{"01K9R0000000000000000002T0", "video", 0, {}};
    picture.clips = {Clip("01K9R00000000000000000020V", kRushA, 102, 54, 0)};
    DocumentTrack sound{"01K9R0000000000000000002T1", "audio", 1, {}};
    sound.clips = {Clip("01K9R00000000000000000020H", kRushA, 102, 38, 0),
                   Clip("01K9R00000000000000000020T", kRushA, 160, 16, 38)};
    document.sequence.tracks = {picture, sound};
    return document;
}

CutReviewWords SpeechWords(const Document& document,
                           const TimelineWordSource& source) {
    CutReviewWords words;
    words.measured = true;
    words.sources[kRushA] = source;
    std::string error;
    Check(ResolveTimelineWords(document, words.sources, words.clips, error),
          "the montage's words resolve: " + error);
    return words;
}

// A voice held at `hz` over the whole window, 48 kHz stereo, with the
// planes a review measures: what a render of the speech montage gives.
CutInspectionRenderer VoiceRenderer(int& calls, double hz = 150.0) {
    return [&calls, hz](const CutInspectionPlan& plan,
                        const CutInspectionRenderSettings&,
                        CutInspectionResult& result, std::string&) {
        ++calls;
        const int64_t count = (plan.end - plan.first) * 48000 / 25;
        result.samples.assign(static_cast<size_t>(count) * 2, 0.0F);
        double phase = 0.0;
        for (int64_t index = 0; index < count; ++index) {
            phase += 2.0 * 3.14159265358979 * hz / 48000.0;
            double value = 0.0;
            for (int harmonic = 1; harmonic <= 12; ++harmonic)
                value += std::sin(harmonic * phase) / harmonic;
            const auto sample = static_cast<float>(0.15 * value);
            result.samples[static_cast<size_t>(index) * 2] = sample;
            result.samples[static_cast<size_t>(index) * 2 + 1] = sample;
        }
        result.audio.sample_rate = 48000;
        result.analysis_width = 64;
        result.analysis_height = 36;
        result.analysis_planes.assign(plan.shown.size(), Plane(0));
        result.words.expected_unavailable = "no transcript";
        result.jpeg = "band-" + std::to_string(plan.cut);
        return true;
    };
}

bool HasReason(const std::vector<CutReviewListenReason>& reasons,
               const std::string& kind) {
    for (const CutReviewListenReason& reason : reasons)
        if (reason.kind == kind) return true;
    return false;
}

bool HasEdgeAlert(const SpeechEdgeReview& edge, const std::string& kind,
                  const std::string& part = "") {
    for (const CutReviewAlert& alert : edge.alerts)
        if (alert.kind == kind &&
            (part.empty() || alert.finding.find(part) != std::string::npos))
            return true;
    return false;
}

}  // namespace

int main() {
    Case("the junctions of a timeline, and only them", [] {
        std::vector<TimelineJunction> junctions;
        int64_t offGrid = -1;
        std::string error;
        Check(ListTimelineJunctions(Montage(), junctions, offGrid, error),
              "listed: " + error);
        Check(junctions.size() == 3, "three junctions: 50, 100, 150 (" +
                                         std::to_string(junctions.size()) +
                                         ")");
        if (junctions.size() != 3) return;
        Check(junctions[0].frame == 50 && junctions[0].picture &&
                  junctions[0].sound && junctions[0].cuts.size() == 2,
              "frame 50: picture and sound cut there");
        Check(!junctions[0].cuts[0].continuous &&
                  junctions[0].cuts[0].outgoing_source_id == kRushA,
              "frame 50: two rushes, not continuous");
        Check(junctions[1].frame == 100 && junctions[1].picture &&
                  !junctions[1].sound,
              "frame 100: the sound's next clip starts after a gap");
        Check(!junctions[1].cuts[0].continuous &&
                  junctions[1].cuts[0].outgoing_source_id ==
                      junctions[1].cuts[0].incoming_source_id,
              "frame 100: one rush, a jump in it");
        Check(junctions[2].frame == 150 && junctions[2].picture_continuous,
              "frame 150: D reads on from C, a through edit");
        Check(offGrid == 0, "nothing off the grid");

        Document offset = Montage();
        offset.sequence.tracks[1].clips[1].duration = {2001, 1000};
        offset.sequence.tracks[1].clips.pop_back();
        offset.sequence.tracks[1].clips.push_back(
            Clip("01K9R00000000000000000001E", kRushB, 0, 10, 0));
        offset.sequence.tracks[1].clips.back().timeline_in = {4001, 1000};
        Check(ListTimelineJunctions(offset, junctions, offGrid, error) &&
                  offGrid == 1,
              "a junction between two frames is counted, not reviewed");
    });

    Case("the frames of a band", [] {
        const std::vector<int64_t> frames = CutBandFrames(25, 50, 75, 3);
        Check(frames == std::vector<int64_t>({25, 37, 49, 50, 62, 74}),
              "three on either side, the two around the cut among them");
        Check(CutBandFrames(48, 50, 75, 3) ==
                  std::vector<int64_t>({48, 49, 50, 62, 74}),
              "two frames before the cut: two pictures before it");
        Check(CutBandFrames(25, 50, 75, 1) == std::vector<int64_t>({49, 50}),
              "one on either side: the two around the cut");
    });

    Case("a review's window keeps the band and the measured frames", [] {
        const Document document = Montage();
        std::vector<TimelineJunction> junctions;
        int64_t offGrid = 0;
        std::string error;
        ListTimelineJunctions(document, junctions, offGrid, error);
        CutReviewRequest request;
        CutInspectionPlan plan;
        std::vector<int64_t> band;
        Check(PlanJunctionReview(document, junctions[0], request, plan, band,
                                 error),
              "planned: " + error);
        Check(plan.first == 25 && plan.cut == 50 && plan.end == 75,
              "one second on either side");
        Check(plan.shown ==
                  std::vector<int64_t>({25, 37, 48, 49, 50, 51, 62, 74}),
              "the band and cut - 2 .. cut + 1");
        request.side = {1, 50};
        Check(!PlanJunctionReview(document, junctions[0], request, plan, band,
                                  error),
              "a side between two frames is refused");
    });

    Case("an ambience that jumps", [] {
        // -50 dBFS of noise, then -30.
        const std::vector<float> samples = Sound(2.0, 0.00316, 0.0316, 1.0);
        JunctionSoundMeasures sound;
        std::string error;
        Check(MeasureJunctionSound(samples, 48000, Window(), sound, error),
              "measured: " + error);
        Check(
            sound.ambience_before_dbfs && sound.ambience_after_dbfs &&
                *sound.ambience_after_dbfs - *sound.ambience_before_dbfs >=
                    18 &&
                *sound.ambience_after_dbfs - *sound.ambience_before_dbfs <= 22,
            "the ambience rises by about 20 dB (" +
                std::to_string(sound.ambience_before_dbfs.value_or(0)) +
                " -> " + std::to_string(sound.ambience_after_dbfs.value_or(0)) +
                ")");
        JunctionReview review;
        review.junction = SoundAndPicture();
        review.sound = sound;
        JudgeJunction(CutReviewThresholds{}, review);
        Check(HasAlert(review, "ambience_jump"), "ambience_jump raised");
        Check(!HasAlert(review, "voice_jump"),
              "no voice on either side: no voice_jump");
        Check(!HasAlert(review, "sound_cut_live"),
              "the cut falls in the room on both sides");
        Check(review.alerts.size() == 1 && review.alerts[0].finding.find(
                                               "jumps by") != std::string::npos,
              "the finding says by how much");

        // The same room on both sides: nothing.
        JunctionSoundMeasures same;
        MeasureJunctionSound(Sound(2.0, 0.00316, 0.00316, 1.0), 48000, Window(),
                             same, error);
        review.sound = same;
        JudgeJunction(CutReviewThresholds{}, review);
        Check(review.alerts.empty(), "one room: no alert");
        // A threshold is a declared value: under it, nothing.
        review.sound = sound;
        CutReviewThresholds lenient;
        lenient.ambience_jump_db = 25;
        JudgeJunction(lenient, review);
        Check(review.alerts.empty(), "a 25 dB threshold lets 20 dB pass");
    });

    Case("a sound cut live, and a voice that jumps", [] {
        // Room at -50 dBFS on both sides; a tone at -9 dBFS crossing the cut
        // from 0.6 s to 1.3 s: both edges sit in it.
        const std::vector<float> samples =
            Sound(2.0, 0.00316, 0.00316, 1.0, 0.5, 0.6, 1.3);
        JunctionSoundMeasures sound;
        std::string error;
        MeasureJunctionSound(samples, 48000, Window(), sound, error);
        JunctionReview review;
        review.junction = SoundAndPicture();
        review.sound = sound;
        JudgeJunction(CutReviewThresholds{}, review);
        Check(HasAlert(review, "sound_cut_live"),
              "the tone runs through the cut: sound_cut_live (edges " +
                  std::to_string(sound.edge_before_dbfs.value_or(0)) + ", " +
                  std::to_string(sound.edge_after_dbfs.value_or(0)) + ")");
        Check(!HasAlert(review, "ambience_jump"), "one room either side");
        Check(!HasAlert(review, "voice_jump"),
              "one tone either side: no voice jump");

        // The tone stops 100 ms before the cut and another, 10 dB louder,
        // starts 100 ms after it: the voice jumps, the cut is in the room.
        std::vector<float> two =
            Sound(2.0, 0.00316, 0.00316, 1.0, 0.1, 0.4, 0.9);
        const std::vector<float> loud =
            Sound(2.0, 0.0, 0.0, 1.0, 0.316, 1.1, 1.6);
        for (size_t index = 0; index < two.size(); ++index)
            two[index] += loud[index];
        MeasureJunctionSound(two, 48000, Window(), sound, error);
        review.sound = sound;
        JudgeJunction(CutReviewThresholds{}, review);
        Check(HasAlert(review, "voice_jump"),
              "a voice 10 dB louder after the cut: voice_jump (" +
                  std::to_string(sound.voice_before_dbfs.value_or(0)) + " -> " +
                  std::to_string(sound.voice_after_dbfs.value_or(0)) + ")");
        Check(!HasAlert(review, "sound_cut_live"),
              "the cut itself falls in the room");

        // A through edit raises nothing, whatever it measures.
        review.junction.sound_continuous = true;
        review.junction.picture = false;
        review.sound = sound;
        JudgeJunction(CutReviewThresholds{}, review);
        Check(review.alerts.empty(), "a continuous cut raises no alert");
    });

    // MS5 -- a 440 Hz tone at -10 dBFS over a room at -50 that changes phase
    // by a quarter turn at the cut: the sound steps from 0 to the tone's
    // crest, a click. The 3 ms edge fades of the mix (AudioMixFilters.h)
    // take the step out.
    Case("a click at the cut, and the edge fades that take it out", [] {
        const auto tone = [](bool faded) {
            std::vector<float> samples = Sound(2.0, 0.00316, 0.00316, 1.0);
            const int64_t cut = 48000;
            const int64_t fade = 144;  // 3 ms
            for (int64_t index = 0; index < 96000; ++index) {
                const double time = static_cast<double>(index) / 48000.0;
                const double phase = index < cut ? 0.0 : 3.14159265358979 / 2;
                double value =
                    0.3 *
                    std::sin((2.0 * 3.14159265358979 * 440.0 * time) + phase);
                if (faded) {
                    const int64_t distance =
                        index < cut ? cut - 1 - index : index - cut;
                    if (distance < fade)
                        value *= static_cast<double>(distance) / fade;
                }
                for (size_t channel = 0; channel < 2; ++channel)
                    samples[static_cast<size_t>(index) * 2 + channel] +=
                        static_cast<float>(value);
            }
            return samples;
        };
        JunctionSoundMeasures sound;
        std::string error;
        Check(MeasureJunctionSound(tone(false), 48000, Window(), sound, error),
              "measured: " + error);
        Check(sound.step_ratio_tenths && *sound.step_ratio_tenths >= 150,
              "the tone steps to its crest: over 15 times the median step (" +
                  std::to_string(sound.step_ratio_tenths.value_or(-1)) +
                  " tenths)");
        JunctionReview review;
        review.junction = SoundAndPicture();
        review.sound = sound;
        JudgeJunction(CutReviewThresholds{}, review);
        bool said = false;
        for (const CutReviewAlert& alert : review.alerts)
            if (alert.kind == "click")
                said = alert.finding.find(
                           "times the median step of the 20 "
                           "ms on its busier side") != std::string::npos;
        Check(said, "click raised, saying by how much");
        CutReviewThresholds lenient;
        lenient.click_step_ratio = 40;
        JudgeJunction(lenient, review);
        Check(!HasAlert(review, "click"), "a ratio of 40 lets it pass");
        review.junction.sound_continuous = true;
        review.junction.picture = false;
        JudgeJunction(CutReviewThresholds{}, review);
        Check(review.alerts.empty(), "a through edit raises no click");

        Check(MeasureJunctionSound(tone(true), 48000, Window(), sound, error),
              "measured: " + error);
        Check(sound.step_ratio_tenths && *sound.step_ratio_tenths < 10,
              "faded over 3 ms, the cut steps less than the tone does (" +
                  std::to_string(sound.step_ratio_tenths.value_or(-1)) +
                  " tenths)");
        review.junction = SoundAndPicture();
        review.sound = sound;
        JudgeJunction(CutReviewThresholds{}, review);
        Check(!HasAlert(review, "click"), "faded: no click");
    });

    Case("a cut from digital silence, and a cut at the window's edge", [] {
        // Silence, then the tone from its crest: a step, finite.
        std::vector<float> samples(96000 * 2, 0.0F);
        for (int64_t index = 48000; index < 96000; ++index) {
            const double time = static_cast<double>(index) / 48000.0;
            const float value = static_cast<float>(
                0.3 * std::cos(2.0 * 3.14159265358979 * 440.0 * time));
            samples[static_cast<size_t>(index) * 2] = value;
            samples[static_cast<size_t>(index) * 2 + 1] = value;
        }
        JunctionSoundMeasures sound;
        std::string error;
        Check(MeasureJunctionSound(samples, 48000, Window(), sound, error) &&
                  sound.step_ratio_tenths && *sound.step_ratio_tenths >= 80,
              "from silence to the crest: a click (" +
                  std::to_string(sound.step_ratio_tenths.value_or(-1)) +
                  " tenths)");
        // The same tone faded in over 3 ms, as the mix fades every edge: the
        // silence before it does not make it a click.
        for (int64_t index = 48000; index < 48000 + 144; ++index)
            for (size_t channel = 0; channel < 2; ++channel)
                samples[static_cast<size_t>(index) * 2 + channel] *=
                    static_cast<float>(index - 48000) / 144.0F;
        Check(MeasureJunctionSound(samples, 48000, Window(), sound, error) &&
                  sound.step_ratio_tenths && *sound.step_ratio_tenths < 10,
              "faded in after silence: no click (" +
                  std::to_string(sound.step_ratio_tenths.value_or(-1)) +
                  " tenths)");
        // Digital silence on both sides steps by nothing.
        const std::vector<float> silence(96000 * 2, 0.0F);
        Check(MeasureJunctionSound(silence, 48000, Window(), sound, error) &&
                  sound.step_ratio_tenths && *sound.step_ratio_tenths == 0,
              "silence on both sides: a ratio of 0");
        // A cut on the window's first frame has no sample before it.
        CutInspectionPlan plan = Window();
        plan.first = 50;
        Check(MeasureJunctionSound(Sound(1.0, 0.01, 0.01, 0.0), 48000, plan,
                                   sound, error) &&
                  !sound.step_ratio_tenths,
              "nothing before the cut: no step");
    });

    Case("a side too short has no ambience", [] {
        CutInspectionPlan plan = Window();
        plan.first = 45;
        JunctionSoundMeasures sound;
        std::string error;
        Check(MeasureJunctionSound(Sound(1.2, 0.01, 0.01, 0.2), 48000, plan,
                                   sound, error),
              "measured: " + error);
        Check(!sound.ambience_before_dbfs && sound.ambience_after_dbfs &&
                  sound.edge_before_dbfs,
              "200 ms before the cut: an edge, no ambience");
        Check(!MeasureJunctionSound(Sound(0.5, 0.01, 0.01, 0.2), 48000,
                                    Window(), sound, error),
              "a mix shorter than the window is refused");
    });

    Case("a jump cut, two shots, and a movement interrupted", [] {
        CutInspectionPlan plan = Window();
        JunctionPictureMeasures picture;
        std::string error;
        // One framing: a block moves a little across the cut.
        const std::vector<std::vector<uint8_t>> jump = {
            Plane(0, 200, 10), Plane(0, 200, 10), Plane(0, 200, 13),
            Plane(0, 200, 13)};
        Check(MeasureJunctionPicture(jump, 64, 36, plan, picture, error),
              "measured: " + error);
        JunctionReview review;
        review.junction = SoundAndPicture();
        review.junction.sound = false;
        review.picture = picture;
        JudgeJunction(CutReviewThresholds{}, review);
        Check(HasAlert(review, "jump_cut"),
              "one framing: jump_cut (difference " +
                  std::to_string(picture.difference_per_mille.value_or(-1)) +
                  ", histogram " +
                  std::to_string(picture.histogram_per_mille.value_or(-1)) +
                  ")");
        Check(!HasAlert(review, "motion_interrupted"),
              "still on both sides: no movement to interrupt");

        // Two shots: a gradient, then its negative.
        std::vector<uint8_t> negative = Plane(0);
        for (uint8_t& value : negative)
            value = static_cast<uint8_t>(255 - value);
        const std::vector<std::vector<uint8_t>> shots = {Plane(0), Plane(0),
                                                         negative, negative};
        MeasureJunctionPicture(shots, 64, 36, plan, picture, error);
        review.picture = picture;
        JudgeJunction(CutReviewThresholds{}, review);
        Check(review.alerts.empty(),
              "two shots: no alert (difference " +
                  std::to_string(picture.difference_per_mille.value_or(-1)) +
                  ")");

        // The gradient pans before the cut and stands still after it.
        const std::vector<std::vector<uint8_t>> pan = {Plane(0), Plane(6),
                                                       Plane(12), Plane(12)};
        MeasureJunctionPicture(pan, 64, 36, plan, picture, error);
        review.picture = picture;
        JudgeJunction(CutReviewThresholds{}, review);
        Check(HasAlert(review, "motion_interrupted"),
              "a pan that stops dead: motion_interrupted (before " +
                  std::to_string(picture.motion_before_per_mille.value_or(-1)) +
                  ", after " +
                  std::to_string(picture.motion_after_per_mille.value_or(-1)) +
                  ")");

        Check(!MeasureJunctionPicture({Plane(0)}, 64, 36, plan, picture, error),
              "planes that do not match the window are refused");
    });

    Case("the review's loop, bands first for the alerts", [] {
        const Document document = Montage();
        int calls = 0;
        // Junction 50 jumps in ambience; 100 and 150 render the same room.
        const CutInspectionRenderer render =
            [&](const CutInspectionPlan& plan,
                const CutInspectionRenderSettings& settings,
                CutInspectionResult& result, std::string&) {
                ++calls;
                Check(settings.cut_band && settings.keep_samples &&
                          settings.analysis_dimension > 0 &&
                          settings.strip_frames.size() == 6,
                      "the review asks for a band, the mix and the planes");
                const double seconds =
                    static_cast<double>(plan.end - plan.first) / 25.0;
                const double cut =
                    static_cast<double>(plan.cut - plan.first) / 25.0;
                result.samples = Sound(seconds, 0.00316,
                                       plan.cut == 50 ? 0.0316 : 0.00316, cut);
                result.audio.sample_rate = 48000;
                result.analysis_width = 64;
                result.analysis_height = 36;
                for (size_t index = 0; index < plan.shown.size(); ++index) {
                    std::vector<uint8_t> plane = Plane(0);
                    if (plan.shown[index] >= plan.cut)
                        for (uint8_t& value : plane)
                            value = static_cast<uint8_t>(255 - value);
                    result.analysis_planes.push_back(plane);
                }
                result.words.expected_unavailable = "no transcript";
                result.jpeg = "band-" + std::to_string(plan.cut);
                return true;
            };
        CutReviewRequest request;
        request.max_bands = 2;
        CutReviewReport report;
        std::vector<std::string> bands;
        std::string error;
        Check(ReviewCuts(document, request, render, report, bands, error),
              "reviewed: " + error);
        Check(calls == 3 && report.reviews.size() == 3 &&
                  report.junctions_total == 3,
              "three junctions, three windows");
        Check(report.bands == std::vector<int64_t>({50, 100}) &&
                  bands == std::vector<std::string>({"band-50", "band-100"}),
              "the junction with an alert first, then the next, in order");
        Check(report.reviews.size() == 3 && report.reviews[0].band == 0 &&
                  report.reviews[2].band == std::nullopt,
              "each junction names its band");
        Check(report.reviews.size() == 3 &&
                  HasAlert(report.reviews[0], "ambience_jump") &&
                  report.reviews[1].alerts.empty() &&
                  report.reviews[2].alerts.empty(),
              "only the junction at 50 is flagged");
        const std::string text = SerializeCutReview(report);
        Check(text.find("\"with_alerts\":1") != std::string::npos &&
                  text.find("\"ambience_jump\":1") != std::string::npos &&
                  text.find("\"thresholds\"") != std::string::npos,
              "the report counts the alerts and declares its thresholds");

        request = CutReviewRequest{};
        request.frames = {100};
        Check(ReviewCuts(document, request, render, report, bands, error) &&
                  report.reviews.size() == 1,
              "a junction named by its frame: " + error);
        request.frames = {60};
        Check(!ReviewCuts(document, request, render, report, bands, error) &&
                  error.find("no junction") != std::string::npos,
              "a frame without a junction is refused by name");
        request = CutReviewRequest{};
        request.images_per_side = 5;
        Check(!ReviewCuts(document, request, render, report, bands, error),
              "five pictures a side are refused");
    });

    Case("RT1: the cuts the picture shows between two tracks", [] {
        const Document document = Cutaways();
        std::vector<TimelineJunction> tracks;
        int64_t offGrid = 0;
        std::string error;
        Check(
            ListTimelineJunctions(document, tracks, offGrid, error) &&
                tracks.size() == 1 && tracks[0].frame == 80 &&
                !tracks[0].picture,
            "the tracks alone meet only at 80, the sound's cut: check_timeline"
            "'s jump_cuts reads the same list as before");
        std::vector<TimelineJunction> junctions;
        Check(ListReviewJunctions(document, junctions, offGrid, error),
              "listed: " + error);
        std::vector<int64_t> frames;
        for (const TimelineJunction& junction : junctions)
            frames.push_back(junction.frame);
        Check(frames == std::vector<int64_t>({30, 60, 80, 90, 92, 96}),
              "every change of shot is a junction");
        if (junctions.size() != 6) return;
        const TimelineJunctionCut* entry = ShownCut(junctions[0]);
        Check(entry != nullptr && junctions[0].picture && !junctions[0].sound &&
                  !junctions[0].picture_continuous &&
                  entry->outgoing_clip_id == kInterviewClip &&
                  entry->incoming_clip_id == kCutawayC &&
                  entry->track_id == kCutawayTrack &&
                  entry->outgoing_track_id == kInterviewTrack &&
                  !entry->continuous,
              "30: the interview gives way to the cutaway over a gap of V2");
        const TimelineJunctionCut* back = ShownCut(junctions[1]);
        Check(back != nullptr && back->outgoing_clip_id == kCutawayC &&
                  back->incoming_clip_id == kInterviewClip &&
                  back->track_id == kInterviewTrack &&
                  back->outgoing_track_id == kCutawayTrack,
              "60: the interview comes back");
        Check(junctions[2].sound && junctions[2].picture &&
                  junctions[2].cuts.size() == 2 &&
                  junctions[2].cuts[0].track_kind == "audio" &&
                  ShownCut(junctions[2]) != nullptr &&
                  ShownCut(junctions[2])->incoming_clip_id == kCutawayD,
              "80: the sound's cut gains the picture's, under the cutaway");
        Check(
            junctions[4].picture_continuous && junctions[5].picture_continuous,
            "92 and 96: E reads rush A on from the interview's frames");
    });

    Case("RT1: a cutaway's entry is reviewed like any junction", [] {
        const Document document = Cutaways();
        int calls = 0;
        const CutInspectionRenderer render = VoiceRenderer(calls);
        CutReviewRequest request;
        request.frames = {30};
        CutReviewReport report;
        std::vector<std::string> bands;
        std::string error;
        Check(ReviewCuts(document, request, render, report, bands, error) &&
                  report.reviews.size() == 1 && report.junctions_total == 6,
              "frame 30 is a junction now: " + error);
        Check(report.reviews.size() == 1 &&
                  HasAlert(report.reviews[0], "jump_cut"),
              "one picture on both sides of the fake render: the shown cut "
              "is measured with the picture measures");
        Check(!report.words_measured && !report.words_unavailable.empty() &&
                  !report.head && !report.tail,
              "without words, the report says why there are no edges");
        const std::string text = SerializeCutReview(report);
        Check(text.find(R"("kind":"shown")") != std::string::npos &&
                  text.find(R"("outgoing_track_id":")" + kInterviewTrack) !=
                      std::string::npos,
              "a shown cut names both tracks: " + text.substr(0, 400));
        request.frames = {40};
        Check(!ReviewCuts(document, request, render, report, bands, error) &&
                  error.find("no junction") != std::string::npos,
              "inside a shot, still no junction");
    });

    Case("RT1, RT5, RT6: the film's speech edges against the rush", [] {
        const Document document = Speech();
        const CutReviewWords words = SpeechWords(document, RushWords());
        int calls = 0;
        const CutInspectionRenderer render = VoiceRenderer(calls);
        CutReviewRequest request;
        CutReviewReport report;
        std::vector<std::string> bands;
        std::string error;
        Check(
            ReviewCuts(document, request, render, report, bands, error, &words),
            "reviewed: " + error);
        Check(calls == 2 && report.reviews.size() == 1 &&
                  report.reviews[0].junction.frame == 38,
              "one junction, and one more window around the last word");
        Check(report.words_measured && report.head && report.tail,
              "both edges measured");
        if (!report.head || !report.tail || report.reviews.size() != 1) return;
        const SpeechEdgeReview& head = *report.head;
        Check(head.frame == 0 && head.word == "w1" &&
                  head.word_cut_frames == 2 && !head.air_frames &&
                  head.voice_beyond && head.beyond_dbfs == -20 &&
                  head.floor_dbfs == -60,
              "head: two frames of w1 before the in, voice in the rush there");
        Check(HasEdgeAlert(head, "edge_word_cut", "the word is cut into") &&
                  head.listen.empty(),
              "head: both measures agree, an alert, nothing left to an ear");
        const SpeechEdgeReview& tail = *report.tail;
        Check(tail.frame == 54 && tail.word == "w4" &&
                  tail.word_cut_frames == 0 && tail.air_frames == 1 &&
                  tail.voice_beyond,
              "tail: w4 whole, one frame before the out, w5's voice beyond");
        Check(HasEdgeAlert(tail, "edge_word_cut", "goes on past the cut") &&
                  HasReason(tail.listen, "word_cut_possible") &&
                  HasReason(tail.listen, "word_boundary_close"),
              "tail: the envelope alone hears a voice go on; set to the "
              "frame");
        Check(tail.sentence_end &&
                  tail.sentence_end->follow == SentenceFollow::Chained &&
                  tail.sentence_end->word.next_text == "w5" &&
                  tail.sentence_end->gap_milliseconds == 40 &&
                  tail.sentence_end->contour == PitchContour::Flat &&
                  tail.sentence_end->verdict == SentenceEndVerdict::Suspended &&
                  HasEdgeAlert(tail, "sentence_suspended"),
              "tail: a level voice and w5 chained on 40 ms later: the film "
              "ends in mid-sentence by the measures");
        const JunctionReview& junction = report.reviews[0];
        Check(junction.sentence_end &&
                  junction.sentence_end->word.text == "w3" &&
                  junction.sentence_end->word.next_in_film &&
                  junction.sentence_end->follow == SentenceFollow::Pause &&
                  junction.listen.empty(),
              "38: w3 then w4 as in the rush, a pause taken out: nothing to "
              "listen to");
        Check(report.listen.size() == 1 && report.listen_omitted == 0 &&
                  report.listen[0].frame == 54 &&
                  report.listen[0].places ==
                      std::vector<std::string>({"film_tail"}) &&
                  report.listen[0].reasons.size() == 2 &&
                  report.listen[0].reasons[0].kind == "word_cut_possible" &&
                  report.listen[0].reasons[1].kind == "word_boundary_close",
              "the list holds the tail, its reasons by rank");
        const std::string text = SerializeCutReview(report);
        Check(text.find(R"("speech_edges":{"measured":true)") !=
                      std::string::npos &&
                  text.find(R"("edge_word_cut":2)") != std::string::npos &&
                  text.find(R"("sentence_suspended":1)") != std::string::npos &&
                  text.find(R"("verdict":"suspended")") != std::string::npos &&
                  text.find(R"("listen":[{"frame":54)") != std::string::npos,
              "the report carries the edges, the sentence ends and the "
              "list");

        request.frames = {0};
        calls = 0;
        Check(
            ReviewCuts(document, request, render, report, bands, error,
                       &words) &&
                calls == 0 && report.reviews.empty() && report.head &&
                !report.tail,
            "frame 0 asks for the head alone, which renders nothing: " + error);
        request.frames = {54};
        Check(ReviewCuts(document, request, render, report, bands, error,
                         &words) &&
                  calls == 1 && report.tail && !report.head,
              "frame 54 asks for the tail: one window, its last word's");
        request.frames = {13};
        Check(!ReviewCuts(document, request, render, report, bands, error,
                          &words) &&
                  error.find("no junction") != std::string::npos,
              "a frame that is neither a junction nor an edge is refused");
    });

    Case("RT5, RT6: a level voice before a pause is left to an ear", [] {
        const Document document = Speech();
        // w5 now starts 600 ms after w4: the rush pauses there.
        const CutReviewWords words = SpeechWords(document, RushWords(191, 200));
        int calls = 0;
        CutReviewRequest request;
        request.frames = {54};
        CutReviewReport report;
        std::vector<std::string> bands;
        std::string error;
        Check(ReviewCuts(document, request, VoiceRenderer(calls), report, bands,
                         error, &words) &&
                  report.tail,
              "reviewed: " + error);
        if (!report.tail) return;
        const SpeechEdgeReview& tail = *report.tail;
        Check(!tail.voice_beyond && tail.alerts.empty() && tail.sentence_end &&
                  tail.sentence_end->follow == SentenceFollow::Pause &&
                  tail.sentence_end->verdict == SentenceEndVerdict::Unknown,
              "the room after the out, a pause, a level voice: no alert, no "
              "verdict");
        Check(HasReason(tail.listen, "sentence_end_unknown") &&
                  HasReason(tail.listen, "word_boundary_close") &&
                  !HasReason(tail.listen, "word_cut_possible") &&
                  report.listen.size() == 1 &&
                  report.listen[0].reasons[0].kind == "sentence_end_unknown",
              "the tail is listed for its sentence end and its tight out");

        SentenceEndMeasure measure;
        Check(MeasureFilmSentenceEnd(document, words, VoiceRenderer(calls),
                                     SentenceEndThresholds{}, measure, error) &&
                  measure.word.text == "w4" &&
                  measure.verdict == SentenceEndVerdict::Unknown,
              "check_timeline's measure reads the same last word: " + error);
        CutReviewWords unread;
        Check(
            !MeasureFilmSentenceEnd(document, unread, VoiceRenderer(calls),
                                    SentenceEndThresholds{}, measure, error) &&
                error.find("not read") != std::string::npos,
            "no words, no measure");
        Check(!MeasureFilmSentenceEnd(document, words, CutInspectionRenderer{},
                                      SentenceEndThresholds{}, measure, error),
              "nothing to render, no measure");
    });

    Case("RT6: the list is short, sorted and merged", [] {
        CutReviewReport report;
        SpeechEdgeReview tail;
        tail.frame = 500;
        tail.first_frame = 475;
        tail.end_frame = 500;
        tail.listen = {{"word_boundary_close", "tight"}};
        report.tail = tail;
        // Fourteen junctions, one reason each; the one at 500 meets the tail.
        const char* kinds[] = {"voice_jump", "word_cut_possible",
                               "sentence_end_unknown", "word_boundary_close"};
        for (int index = 0; index < 14; ++index) {
            JunctionReview review;
            review.junction.frame = index == 13 ? 500 : (index + 1) * 35;
            review.plan.first = review.junction.frame - 25;
            review.plan.end = review.junction.frame + 25;
            review.listen = {{kinds[index % 4], "why"}};
            if (index == 13)
                review.listen = {{"voice_jump", "why"},
                                 {"voice_jump", "twice"}};
            report.reviews.push_back(review);
        }
        std::vector<CutReviewListenItem> items;
        int64_t omitted = 0;
        BuildCutReviewListen(report, items, omitted);
        Check(items.size() == 12 && omitted == 2,
              "fourteen places, twelve listed, two counted");
        if (items.size() != 12) return;
        Check(items[0].frame == 500 &&
                  items[0].places ==
                      std::vector<std::string>({"film_tail", "junction"}) &&
                  items[0].first_frame == 475 && items[0].end_frame == 525 &&
                  items[0].reasons.size() == 2 &&
                  items[0].reasons[0].kind == "voice_jump" &&
                  items[0].reasons[1].kind == "word_boundary_close",
              "the tail first, merged with its junction, each kind once");
        Check(items[1].frame == 70 && items[2].frame == 210 &&
                  items[1].reasons[0].kind == "word_cut_possible",
              "then the possible word cuts, in timeline order");
        bool ordered = true;
        for (size_t index = 2; index < items.size(); ++index) {
            const int left =
                items[index - 1].reasons[0].kind == items[index].reasons[0].kind
                    ? 0
                    : 1;
            if (left == 0 && items[index - 1].frame >= items[index].frame)
                ordered = false;
        }
        Check(ordered, "within one reason, in timeline order");
        std::vector<CutReviewListenItem> again;
        BuildCutReviewListen(report, again, omitted);
        bool same = again.size() == items.size();
        for (size_t index = 0; same && index < items.size(); ++index)
            same = again[index].frame == items[index].frame;
        Check(same, "the same report gives the same list");
    });

    if (failures == 0) std::cout << "All cut review tests passed\n";
    return failures == 0 ? 0 : 1;
}
