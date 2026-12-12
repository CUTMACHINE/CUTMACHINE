#pragma once

// RT5 -- docs/roadmap/RETOURS-2026-12.md. Whether the sentence ends where
// the montage stops a voice: on the last word kept before a cut of the
// sound, and on the last word the film lets the listener hear.
//
// WHY THIS FILE EXISTS. On a series of interviews edited by agents, two
// films were cut in mid-sentence ("laisse-la finir sa phrase"): the last
// word was whole -- the word bounds and cuts_in_words were right -- but
// the voice stayed up, and the rush went on. On a second version another
// ending was left "to decide": its intonation did not say whether the last
// words closed the sentence or opened the next. Nothing measured either.
//
// WHAT IS MEASURED. Two things a listener uses, neither of them heard:
//
//   pitch    over the last voiced stretch of the word, as the film plays it
//            (PitchTrack.h): falling, flat or rising, by the change of a
//            straight line fitted through the voiced frames, in cents.
//   follow   what comes after the word in its rush, from the alignment: the
//            next word and the time between the two. A word chained on
//            without a pause says the sentence goes on.
//
// THE VERDICT. `closed` when the pitch falls and the rush pauses (or ends);
// `suspended` when the rush chains the next word on (unless the pitch
// falls), when the pitch rises, or when the clip stops inside the word;
// `unknown` for the rest -- a flat pitch, a fall chained on, too little
// voice to track. The rule follows the description of French intonation
// most cited: a declarative sentence ends on a fall to the bottom of the
// speaker's range (Delattre 1966, "finalite"; Di Cristo 1998; Rossi 1999),
// a group that goes on ends level or rising ("continuation mineure",
// "continuation majeure"). A rise also ends a question, which an interview
// answer seldom does: that case reads `suspended`, and the listener decides.
//
// WHAT IT IS NOT. A measure, not an ear: it says what the pitch and the
// alignment read, never that a sentence sounds finished. Its thresholds are
// first values set from that literature, not yet from a film: they are
// validated by the author's ear on the series' films (RETOURS-2026-12 RT5), and
// a threshold that changes changes here, with its test.

#include "Json.h"
#include "PitchTrack.h"
#include "RationalTime.h"
#include "Ulid.h"

#include <cstdint>
#include <string>
#include <vector>

struct SentenceEndThresholds {
    // The pitch change over the stretch, in cents (a hundredth of a
    // semitone): falling at or under `falling_cents`, rising at or over
    // `rising_cents`, flat between. Two semitones: above the smallest
    // interval listeners tell apart in intonation (about one to one and a
    // half), under the three that make a clearly prominent movement ('t Hart,
    // Collier and Cohen 1990). A declarative fall spans more.
    int64_t falling_cents = -200;
    int64_t rising_cents = 200;
    // The stretch measured: the last voiced 300 ms of the word, where its
    // last syllable carries the final contour (a French syllable lasts 150
    // to 250 ms, lengthened at the end of a group).
    int64_t analysis_milliseconds = 300;
    // Less voice than this tracks no contour.
    int64_t minimum_voiced_milliseconds = 60;
    // The time from the word to the next word of the rush: chained under
    // `chained_milliseconds` (the closure of a stop or a glide, no pause),
    // a pause at or over `pause_milliseconds` (the 200 to 250 ms from
    // which silent pauses of spontaneous speech are counted: Goldman-Eisler
    // 1968; Campione and Veronis 2002), short between.
    int64_t chained_milliseconds = 120;
    int64_t pause_milliseconds = 250;
};

enum class PitchContour : uint8_t { Unknown, Falling, Flat, Rising };
enum class SentenceFollow : uint8_t { Pause, Short, Chained, RushEnds };
enum class SentenceEndVerdict : uint8_t { Unknown, Closed, Suspended };

const char* PitchContourName(PitchContour contour);
const char* SentenceFollowName(SentenceFollow follow);
const char* SentenceEndVerdictName(SentenceEndVerdict verdict);

// The word whose end is measured: where the film plays it, and what follows
// it in its rush.
struct SentenceEndWord {
    std::string text;
    Ulid clip_id;
    Ulid source_id;
    // The stretch of the timeline the film plays the word over, exact: its
    // start held to the clip's in, its end to the clip's end.
    RationalTime timeline_start{0, 1};
    RationalTime timeline_end{0, 1};
    // The clip stops inside the word: its aligned end lies past the clip's
    // out.
    bool word_cut = false;
    // The next word of the rush's alignment, and the time from this word's
    // end to its start. Without a next word, the word is the rush's last.
    bool has_next = false;
    std::string next_text;
    RationalTime gap_after{0, 1};
    // The film plays that next word right after the cut: the incoming clip
    // reads on from it. The cut takes a pause out of a sentence; it does not
    // end one.
    bool next_in_film = false;
};

struct SentenceEndMeasure {
    SentenceEndWord word;
    PitchContour contour = PitchContour::Unknown;
    // Why the pitch gives no contour, when it gives none.
    std::string contour_unknown;
    int64_t voiced_milliseconds = 0;
    // The fitted line at the stretch's first and last voiced frames.
    int64_t start_hz = 0;
    int64_t end_hz = 0;
    int64_t change_cents = 0;
    SentenceFollow follow = SentenceFollow::RushEnds;
    // From the word's end to the next word's start, floored; 0 without one.
    int64_t gap_milliseconds = 0;
    SentenceEndVerdict verdict = SentenceEndVerdict::Unknown;
    // What was measured, in one sentence.
    std::string finding;
};

// The contour of a word's pitch frames (TrackPitch over the word, centres in
// samples at `sampleRate`): the voiced frames of its last
// `analysis_milliseconds`, an octave error folded back towards their median
// (or dropped), a straight line through their semitones.
PitchContour ClassifyPitchContour(const std::vector<PitchFrame>& frames,
                                  int32_t sampleRate,
                                  const PitchTrackSettings& settings,
                                  const SentenceEndThresholds& thresholds,
                                  SentenceEndMeasure& measure);

SentenceFollow ClassifySentenceFollow(const SentenceEndWord& word,
                                      const SentenceEndThresholds& thresholds,
                                      int64_t& gapMilliseconds);

SentenceEndVerdict JudgeSentenceEnd(PitchContour contour, SentenceFollow follow,
                                    bool wordCut);

// Measures and judges `word` on a rendered window: `samples` interleaved
// stereo float at `sampleRate`, from the window's first instant
// `windowStart` on the timeline (CutInspectionResult::samples). A word
// that ends before the window has no contour; refuses a window without a
// sample rate.
bool MeasureSentenceEnd(const std::vector<float>& samples, int32_t sampleRate,
                        const RationalTime& windowStart,
                        const SentenceEndWord& word,
                        const SentenceEndThresholds& thresholds,
                        SentenceEndMeasure& measure, std::string& error);

// As review_cuts and check_timeline report it.
mcp_json::Value SentenceEndValue(const SentenceEndMeasure& measure);
mcp_json::Value SentenceEndThresholdsValue(
    const SentenceEndThresholds& thresholds);
