#pragma once

// RC1 -- docs/roadmap/RACCORDS-2026-10.md. The engine watches and listens
// to every junction of a montage, for an agent that can do neither.
//
// WHY THIS FILE EXISTS. An agent perceives a montage by stills (read_frame,
// the sheets), by numbers, and by one window at a time (inspect_cut). It
// never sees the film run and never hears it: Claude takes neither sound
// nor video. What a viewer notices at a cut lives in time -- an ambience
// that jumps, a breath or a word cut short, two shots of one framing that
// jump, a movement that stops dead -- and nothing measured it over a whole
// montage. verify_export proves the delivery is the timeline; it says
// nothing of how the timeline is received.
//
// WHAT IS MEASURED, AND ON WHAT. Each junction is rendered by inspect_cut's
// own window render (CutInspectionRender.h: the export's graph, without
// loss), so what is measured is what the film shows and says there, every
// layer, grade, gain and fade included:
//
//   sound    over the mix, on either side of the cut: the ambience (a low
//            percentile of 10 ms levels, the room the viewer hears between
//            words), the voice (a high percentile), and the 30 ms that touch
//            the cut, against that side's ambience.
//   words    the words of the project's transcripts that the cut runs
//            through (TimelineTranscriptSpan::straddles_cut).
//   picture  the last frame before the cut against the first after it (mean
//            absolute difference and luma histogram distance, ShotQuality's
//            metrics), and the motion between the two frames on either side.
//
// WHAT IT IS NOT. Every signal has a declared threshold, and crossing one
// raises an ALERT TO EXAMINE, never a verdict on the montage (PHILOSOPHY.md
// principle 12: the engine judges the correct; whether a jump cut or a hard
// cut in the room tone is right is the author's). The thresholds below are
// first values, set from what the measures mean, and calibrated only on
// synthetic media: RACCORDS-2026-10 says what remains to measure on films.
//
// This header is portable: listing the junctions, planning their windows,
// the measures and the alerts. Rendering goes through a function the caller
// gives (a backend's InspectCut, or RenderCutInspection directly).
//
// RT1, RT5, RT6 -- docs/roadmap/RETOURS-2026-12.md. Thirty notes on the
// first cuts of a series of interviews found what the review did not see:
// a cutaway laid over the interview between two gaps had no junction (its
// entry and its exit are cuts the picture shows), the film's first and last
// spoken edges had none either (the first word clipped by two frames, two
// films cut in mid-sentence), nothing said whether a sentence ends where the
// voice stops (SentenceEnd.h), and an agent left four level jumps "to the
// ear" without anyone listening. So the review now joins every two shots
// the picture shows in turn (ListReviewJunctions), measures the film's
// speech edges against the rush, measures the sentence end on the outgoing
// side of every sound cut and at the film's last word, and ends with the
// short list of what its measures do not settle, for a person to listen to.

#include "CutInspection.h"
#include "CutInspectionRender.h"
#include "Document.h"
#include "SentenceEnd.h"
#include "TimelineWords.h"

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

// Bounds of a review.
inline constexpr int32_t kCutReviewMaxJunctions = 60;
inline constexpr int32_t kCutReviewMaxImagesPerSide = 4;
inline constexpr int32_t kCutReviewMaxBands = 12;
// Longest side of each picture of a band, and of the planes measured.
inline constexpr int32_t kCutReviewCellDimension = 240;
inline constexpr int32_t kCutReviewAnalysisDimension = 160;
// The sound measures: 10 ms windows, the percentiles of them that read the
// ambience and the voice, the stretch that touches the cut, and the least
// of a side worth a percentile.
inline constexpr int64_t kCutReviewLevelWindowMilliseconds = 10;
inline constexpr int32_t kCutReviewAmbiencePercentile = 10;
inline constexpr int32_t kCutReviewVoicePercentile = 90;
inline constexpr int64_t kCutReviewEdgeMilliseconds = 30;
inline constexpr int64_t kCutReviewMinimumSideMilliseconds = 300;
// MS5 -- docs/roadmap/MESURE-2026-11.md. The sample step at the cut: the
// largest step between two consecutive samples within this many samples of
// the cut, against the median step over this many milliseconds on the
// busier side of the cut. AGENT-2026-09 A46 measured it on an export
// with a bench script, and found a click at nearly every cut; the review
// now measures it on every junction, so that an agent hears a click
// without the bench.
inline constexpr int64_t kCutReviewStepReachSamples = 3;
inline constexpr int64_t kCutReviewStepContextMilliseconds = 20;

struct CutReviewThresholds {
    // The ambience of one side differs from the other's by at least this.
    // Two takes of one room usually sit within a few dB of each other; a
    // change of room, of microphone or of noise reduction is heard.
    int64_t ambience_jump_db = 6;
    // The voice of one side differs from the other's by at least this, when
    // both sides hold a voice (voice_over_ambience_db over their ambience).
    int64_t voice_jump_db = 6;
    int64_t voice_over_ambience_db = 10;
    // The 30 ms on one side of the cut stand this far over that side's
    // ambience, and are audible (at least edge_minimum_dbfs): the cut
    // falls inside a sound -- a word, a breath, a note -- not in the room.
    int64_t edge_over_ambience_db = 12;
    int64_t edge_minimum_dbfs = -50;
    // MS5 -- the cut steps at least this many times the median step of its
    // busier side: a click. A46 found 32 cuts of 37 stepping 8 to 80 times,
    // heard; since then every edge without a fade of its own has 3 ms of one
    // (AudioMixFilters.h), and a cut steps well under 1.
    int64_t click_step_ratio = 8;
    // Pictures, in thousandths of full scale. Two frames across the cut
    // closer than these are one framing: a jump cut.
    int64_t jump_cut_difference_per_mille = 80;
    int64_t jump_cut_histogram_per_mille = 150;
    // A side moves when its two frames differ by at least moving; it is
    // still under still. A movement interrupted stops dead at a cut between
    // two frames of one scene (histogram distance under same_scene).
    int64_t moving_per_mille = 30;
    int64_t still_per_mille = 8;
    int64_t same_scene_histogram_per_mille = 250;
};

// One track that cuts at a junction.
struct TimelineJunctionCut {
    Ulid track_id;
    // "video" or "audio": two clips that touch on that track. RT1: "shown",
    // a cut the composed picture shows from one shot to the next where no
    // track cuts -- a cutaway over the interview entering or leaving
    // against a gap of its own track. `track_id` is then the incoming
    // shot's track, `outgoing_track_id` the outgoing shot's.
    std::string track_kind;
    Ulid outgoing_track_id;
    Ulid outgoing_clip_id;
    Ulid incoming_clip_id;
    // Media ids, or composition ids for motion clips.
    Ulid outgoing_source_id;
    Ulid incoming_source_id;
    // The incoming clip reads its source on from the very frame the
    // outgoing one stopped at, both at speed 1: a cut nobody can see or hear
    // (a through edit). Its measures are given and raise no alert.
    bool continuous = false;
};

// A frame of the timeline where at least one visible video track or one
// audible audio track passes from a clip to the clip that touches it.
struct TimelineJunction {
    int64_t frame = 0;
    std::vector<TimelineJunctionCut> cuts;
    bool picture = false;
    bool sound = false;
    // Every cut of that kind here is continuous.
    bool picture_continuous = false;
    bool sound_continuous = false;
};

// The junctions of the document's timeline, ascending. A clip after a gap
// starts no junction (analyze_timeline_audio and check_timeline report
// gaps). A junction off the frame grid of the sequence is left out and
// counted in `offGrid`. Refuses a timeline without a frame rate.
bool ListTimelineJunctions(const Document& document,
                           std::vector<TimelineJunction>& junctions,
                           int64_t& offGrid, std::string& error);

// RT1 -- the junctions review_cuts reviews: ListTimelineJunctions', and a
// "shown" cut at every frame where the film's picture passes from one shot
// to the next (ListVisibleShots, TimelineCheck.h: the image composed as the
// export composes it) without a video track cutting between those two
// clips there. A junction that cut only the sound gains the picture there;
// every other junction keeps what ListTimelineJunctions gives it. Two shots
// with frames between them (a dissolve, a dip, black) make no junction.
bool ListReviewJunctions(const Document& document,
                         std::vector<TimelineJunction>& junctions,
                         int64_t& offGrid, std::string& error);

// RT1, RT5 -- the montage's words, read beside the document by the caller
// that reads the project's caches (the MCP server, the command line), as
// check_timeline's TimelineContentMeasures are: the sources loaded once
// (LoadTimelineWordSources) and ResolveTimelineWords over them.
struct CutReviewWords {
    bool measured = false;
    std::map<Ulid, TimelineWordSource> sources;
    std::vector<TimelineClipWords> clips;
    // The sources of audible clips whose words could not be read, and why.
    std::vector<std::pair<Ulid, std::string>> unreadable;
};

// RT6 -- a reason to listen: what the measures could not settle there.
//   word_cut_possible     the alignment and the rush's level disagree on
//                         whether a word is cut into at that edge;
//   sentence_end_unknown  RT5's verdict is unknown;
//   voice_jump            the voice jumps in level across the cut, with a
//                         voice on both sides (the alert of that name);
//   word_boundary_close   a film's speech edge lies less than
//                         kCutReviewCloseWordFrames from its word.
struct CutReviewListenReason {
    std::string kind;
    std::string detail;
};

struct CutReviewRequest {
    // The junctions to review, by their frame on the timeline; each must be
    // one. Empty: every junction, the first kCutReviewMaxJunctions of them.
    std::vector<int64_t> frames;
    // Montage rendered on either side of each cut: whole frames, at most
    // kCutInspectionMaxSideSeconds.
    RationalTime side{1, 1};
    // Pictures of each band on either side of the cut, the frame just
    // before and the frame at the cut among them.
    int32_t images_per_side = 3;
    // Bands in the picture: the junctions with alerts first, in timeline
    // order, then the others.
    int32_t max_bands = 6;
    CutReviewThresholds thresholds;
    // RT5 -- the sentence end's thresholds (SentenceEnd.h).
    SentenceEndThresholds sentence_end;
};

// The frames a band shows on either side of a cut, ascending: `perSide`
// frames spread over [first, cut) ending at cut - 1, and over [cut, end)
// starting at cut. Fewer when the window holds fewer.
std::vector<int64_t> CutBandFrames(int64_t first, int64_t cut, int64_t end,
                                   int32_t perSide);

// The window of one junction: PlanCutInspection's, with `shown` the band's
// frames and the four the picture measures read (cut - 2 to cut + 1).
bool PlanJunctionReview(const Document& document,
                        const TimelineJunction& junction,
                        const CutReviewRequest& request,
                        CutInspectionPlan& plan,
                        std::vector<int64_t>& bandFrames, std::string& error);

struct JunctionSoundMeasures {
    bool measured = false;
    std::optional<int64_t> ambience_before_dbfs;
    std::optional<int64_t> ambience_after_dbfs;
    std::optional<int64_t> voice_before_dbfs;
    std::optional<int64_t> voice_after_dbfs;
    std::optional<int64_t> edge_before_dbfs;
    std::optional<int64_t> edge_after_dbfs;
    // MS5 -- the step at the cut against the median step of its busier
    // side, in tenths, on the channel where it is largest; absent when the
    // window holds too little on either side of the cut.
    std::optional<int64_t> step_ratio_tenths;
};

struct JunctionPictureMeasures {
    bool measured = false;
    // Frame cut - 1 against frame cut.
    std::optional<int64_t> difference_per_mille;
    std::optional<int64_t> histogram_per_mille;
    // Frame cut - 2 against cut - 1, and cut against cut + 1.
    std::optional<int64_t> motion_before_per_mille;
    std::optional<int64_t> motion_after_per_mille;
};

// `samples` is the window's mix, interleaved stereo float from the window's
// first frame (CutInspectionResult::samples). A side shorter than
// kCutReviewMinimumSideMilliseconds has no ambience or voice. The median
// step is floored at one sixteen-bit step, so that a cut between two
// digital silences has a finite ratio.
bool MeasureJunctionSound(const std::vector<float>& samples, int32_t sampleRate,
                          const CutInspectionPlan& plan,
                          JunctionSoundMeasures& measures, std::string& error);

// `planes` are grey planes of every frame of `plan.shown`, in its order.
bool MeasureJunctionPicture(const std::vector<std::vector<uint8_t>>& planes,
                            int32_t width, int32_t height,
                            const CutInspectionPlan& plan,
                            JunctionPictureMeasures& measures,
                            std::string& error);

struct CutReviewAlert {
    // ambience_jump, voice_jump, sound_cut_live, click, word_crosses_cut,
    // jump_cut, motion_interrupted; at a film's speech edge (RT1, RT5),
    // edge_word_cut and sentence_suspended.
    std::string kind;
    // What was measured, in one sentence.
    std::string finding;
};

struct JunctionReview {
    TimelineJunction junction;
    CutInspectionPlan plan;
    JunctionSoundMeasures sound;
    JunctionPictureMeasures picture;
    // The words the cut runs through, from the project's transcripts.
    std::vector<CutInspectionWord> words_across;
    // Why no word could be read, when the project has no transcript.
    std::string words_unavailable;
    std::vector<CutReviewAlert> alerts;
    // Its band's place in the picture, from 0; absent when it is not there.
    std::optional<int32_t> band;
    // RT5 -- at a junction where the sound cuts: the sentence end of the
    // last word heard on the outgoing side, or why it was not measured.
    std::optional<SentenceEndMeasure> sentence_end;
    std::string sentence_end_unavailable;
    // RT6 -- what the measures do not settle here.
    std::vector<CutReviewListenReason> listen;
};

// RT1 -- the cut of the montage's first word's clip at its in (the film's
// "head"), or of its last word's clip at its out ("tail"), measured against
// the rush: what the cut took out of it.
//
// A word is cut into when the alignment puts part of it beyond the cut
// (`word_cut_frames`), or when the rush's level just beyond the cut stands
// over its floor as the review's sound_cut_live reads an edge
// (`voice_beyond`, the thresholds of CutReviewThresholds): either raises
// edge_word_cut. When only one of the two says so, the edge is also one to
// listen to (word_cut_possible).
struct SpeechEdgeReview {
    // "head" or "tail".
    std::string edge;
    // The sequence frame of the cut: the clip's in, or the frame after its
    // last.
    int64_t frame = 0;
    Ulid clip_id;
    Ulid track_id;
    Ulid source_id;
    // The film's first, or last, word heard.
    std::string word;
    // Frames of the rush's grid the alignment puts of that word beyond the
    // cut; 0 when the clip holds it whole.
    int64_t word_cut_frames = 0;
    // Frames of the rush's grid between the cut and the word, on the side
    // the film keeps, when the word is whole.
    std::optional<int64_t> air_frames;
    // The rush beyond the cut (its speech envelope, SpeechOnset.h): the
    // level of its kCutReviewEdgeMilliseconds touching the cut, and the
    // rush's own floor; absent with the reason when it cannot be read.
    std::optional<int64_t> beyond_dbfs;
    std::optional<int64_t> floor_dbfs;
    bool voice_beyond = false;
    std::string beyond_unavailable;
    // RT5 -- at the tail: the sentence end of the film's last word.
    std::optional<SentenceEndMeasure> sentence_end;
    // The stretch a person listens to: the side of the review either side.
    int64_t first_frame = 0;
    int64_t end_frame = 0;
    std::vector<CutReviewAlert> alerts;
    std::vector<CutReviewListenReason> listen;
};

// RT6 -- one place of the film to listen to, and why.
struct CutReviewListenItem {
    // Where to set the marker.
    int64_t frame = 0;
    // "film_head", "film_tail" and "junction", as many as meet there.
    std::vector<std::string> places;
    // The stretch to play, [first_frame, end_frame).
    int64_t first_frame = 0;
    int64_t end_frame = 0;
    std::vector<CutReviewListenReason> reasons;
};

// RT6 -- the list's bound: a dozen excerpts, what a person listens to
// instead of the whole film.
inline constexpr int32_t kCutReviewMaxListen = 12;
// RT1, RT6 -- a speech edge this close to its word, in frames of the rush,
// is set to the frame: the aligner's own bounds err by about as much
// (docs/roadmap/MESURE-2026-11.md MS2), and an agent cannot hear which side
// of it the voice starts.
inline constexpr int64_t kCutReviewCloseWordFrames = 2;

// The alerts the measures raise against the thresholds. Sound alerts only
// for a junction where sound cuts, picture alerts only where picture cuts,
// neither for a continuous cut; a word the cut runs through always.
void JudgeJunction(const CutReviewThresholds& thresholds,
                   JunctionReview& review);

struct CutReviewReport {
    Ulid timeline_id;
    MediaRate rate{25, 1};
    CutReviewThresholds thresholds;
    int64_t junctions_total = 0;
    int64_t off_grid = 0;
    std::vector<JunctionReview> reviews;
    // Junctions left out by the kCutReviewMaxJunctions bound.
    std::vector<int64_t> not_reviewed;
    // Frames of the junctions whose bands the picture holds, top to bottom.
    std::vector<int64_t> bands;
    // RT1, RT5 -- the words, and the film's speech edges they place.
    SentenceEndThresholds sentence_end_thresholds;
    bool words_measured = false;
    // Why the edges and the sentence ends were not measured.
    std::string words_unavailable;
    std::vector<std::pair<Ulid, std::string>> unreadable_word_sources;
    std::optional<SpeechEdgeReview> head;
    std::optional<SpeechEdgeReview> tail;
    // RT6 -- what to listen to, sorted and bounded (BuildCutReviewListen).
    std::vector<CutReviewListenItem> listen;
    int64_t listen_omitted = 0;
};

using CutInspectionRenderer = std::function<bool(
    const CutInspectionPlan&, const CutInspectionRenderSettings&,
    CutInspectionResult&, std::string&)>;

// Renders, measures and judges each junction asked for, and keeps the band
// pictures the report names in `bands`, in that order (one JPEG each, all
// of one width, for StackInspectionPictures).
//
// RT1, RT5, RT6 -- with `words`, also the film's speech edges and the
// sentence ends, and the list to listen to. The edges are reviewed with
// every junction, or when a frame asked for is one of them; the tail's
// sentence end renders one more window, around the film's last word.
// Without `words` the report says why none of that was measured.
bool ReviewCuts(const Document& document, const CutReviewRequest& request,
                const CutInspectionRenderer& render, CutReviewReport& report,
                std::vector<std::string>& bandJpegs, std::string& error,
                const CutReviewWords* words = nullptr);

// RT1 -- the film's speech edges, measured against the rush without
// rendering anything: the clip of the first word heard at its in, the clip
// of the last word heard at its out (TimelineWord::voiced). False with
// `error` when no word of the montage is heard, or when exact time fails.
bool ReviewSpeechEdges(const Document& document, const CutReviewWords& words,
                       const CutReviewRequest& request, SpeechEdgeReview& head,
                       SpeechEdgeReview& tail, std::string& error);

// RT6 -- the reasons of the report's edges and junctions, one item per
// frame (the places that meet there merged, each reason kind once), the
// film's speech edges first, then by the most pressing reason
// (word_cut_possible, sentence_end_unknown, voice_jump,
// word_boundary_close), then in timeline order; the first
// kCutReviewMaxListen kept, the rest counted in `omitted`.
void BuildCutReviewListen(const CutReviewReport& report,
                          std::vector<CutReviewListenItem>& items,
                          int64_t& omitted);

// RT5 -- the sentence end at the film's last word heard, its window
// rendered around the word's end as a junction's is: what check_timeline's
// suspended_ending judges. False with why when no word is heard or the
// window does not render.
bool MeasureFilmSentenceEnd(const Document& document,
                            const CutReviewWords& words,
                            const CutInspectionRenderer& render,
                            const SentenceEndThresholds& thresholds,
                            SentenceEndMeasure& measure, std::string& error);

// The report as the agent reads it.
std::string SerializeCutReview(const CutReviewReport& report);
