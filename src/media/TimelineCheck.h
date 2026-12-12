#pragma once

#include "DeliveryFormat.h"

// OR4 -- docs/roadmap/DONNEES-2026-10.md. A montage checked against a
// policy, by the engine, without editing it.
//
// WHY THIS FILE EXISTS. The checks a delivery needs -- picture and sound
// linked, in sync, a duration inside bounds, no black at the end, cartons
// that can be read -- lived in the Python of the LangGraph pilot (v3, commit
// 1f60686), outside the engine. When the pilot was removed on 6 October,
// neither MCP direct nor the Agent panel had them: each run re-derived them
// from timeline_stats by hand, and "aucun fondu au noir final" was a line of
// the brief that nothing measured. Here they are one call, the same for the
// command line and the MCP server, with a policy that has a name so a report
// says what it was judged against.
//
// WHAT IS JUDGED, AND ON WHAT.
//
//   links            the document. Picture and sound of one source that
//                    play over the same stretch of the timeline belong to
//                    one link group; a pair that does not is named, with
//                    the offset between them.
//   sync             the document, through CalculateTimelineStats: every
//                    linked pair reads its source at the same offset.
//   duration         the document, against the policy's bounds. Not run
//                    when the policy sets none.
//   final_black      the document, frame by frame over the end of the film,
//                    composed as the export composes it (from the highest
//                    visible video track down, the first that shows a
//                    layer wins): a frame with nothing on it is the
//                    composite's black, a black dip at full strength is
//                    black, a black dip on its way or a clip fading over
//                    nothing is a fade. A motion clip counts as a picture:
//                    the document does not see inside its composition, and
//                    the report counts those frames (motion_frames). With
//                    the delivered file, its pixels over the same frames
//                    too, with the defaults of FFmpeg's blackdetect, which
//                    is how the bench measured it -- the only judge of a
//                    composition that ends dark (teaser v7: its last two).
//   caption_contrast the delivered file when given, by
//                    CheckCaptionLegibility. RT4 --
//                    docs/roadmap/RETOURS-2026-12.md: without it, the
//                    timeline, by CheckCaptionLegibilityOnTimeline (each
//                    carton's frame rendered by the export's graph, without
//                    loss), measured by the caller as the words and the
//                    prints are; `measured_on` says which. Not run with
//                    neither.
//   charter          the document, against the brand's charter the policy
//                    names (DEC6 --
//                    docs/roadmap/MOTION-BIBLIOTHEQUE-2026-10.md, MB4): the
//                    font and the colours of every caption style a visible
//                    carton uses, and the fonts and the colours every motion
//                    clip on a visible track writes or binds -- its palette as
//                    the author wrote it, keyframes and gradient stops
//                    included, never the mixes an interpolation passes through.
//                    A value the charter does not allow is named with where it
//                    is. The document is what the file was exported from
//                    (verify_export proves the file equals it); the file's
//                    pixels are not read: an HLG delivery or a grade moves
//                    them. Not run when the policy names no kit.
//   jump_cuts        the document. A cut inside one rush -- the same
//                    source on both sides, not a through edit, the same
//                    still framing -- that the film shows as it is: on
//                    the frame before the cut and the frame at it, the
//                    composite is that track's two clips and nothing else
//                    (no cutaway over it, no dissolve, no dip, no clip at
//                    part opacity). A reframe on either side breaks it, an
//                    animated framing included. A motion clip is drawn over
//                    the cut, not instead of it: a title or a logo does
//                    not hide a jump. Always listed under `jump_cuts`;
//                    judged only when the policy forbids them, since a jump
//                    cut can be the author's choice (principle 12).
//
// GF1 to GF5 -- docs/roadmap/GARDE-FOUS-2026-11.md. Five more, listed
// only when the policy asks for them (a report that names none keeps the
// checks it always had), from the defects the bench's films monté en un
// coup left on 17 and 27 November 2026 and that no check counted:
//
//   cuts_in_words    the words of the montage's sound (TimelineWords.h):
//                    a clip that starts or ends inside a word its frames
//                    carry the voice of, as list_timeline_words counts it.
//                    Five on one film of the 27th.
//   ending_air       the words: from the end of the last word heard to the
//                    end of the film, at least the policy's minimum. Every
//                    film of the 27th ended on the last syllable.
//   final_speech     the words: the last clip that plays a word lasts at
//                    least the policy's minimum. Three films ended on a
//                    fragment of half a second (13 or 14 frames).
//   short_shots      the document: a picture alone on screen for less
//                    than the policy's minimum, between two others -- a
//                    flash of the interview between two cutaways (4 frames
//                    on the 17th), or a cutaway too short to be seen.
//   repeated_shots   the shots' pictures (ShotPrint.h): two shots, one of
//                    them a cutaway, that show the same picture -- the same
//                    rush, or two rushes whose prints lie closer than
//                    kLookAlikeShotDistance. The author, 27 November: "il faut
//                    pas qu'il y ait des plans qui se répètent".
//
// GF8 -- the same lot, from a delivery of 2 December 2026: eight timelines
// declined from a 9:16 into 1:1 and 16:9, where a horizontal position of
// 39/100 on a filled 1:1 left one column of black that no check counted
// (the reach is 7/18), found only by reading list_clip_framing clip by
// clip on the timeline the window showed.
//
//   uncovered_edges  the document: every frame where a picture is on
//                    screen and the union of the rectangles drawn opaque
//                    (ClipFraming.h, each clip's framing sampled at that
//                    frame) leaves part of the frame black. Opaque: a media
//                    clip at full opacity without an alpha channel or a
//                    mask, or the clips of a dissolve together. Listed by
//                    stretch under the lowest picture on screen, with the
//                    bands wholly bare along each edge and the box around
//                    the bare part. A frame where a clip cannot be measured
//                    is not judged.
//
// RT5 -- docs/roadmap/RETOURS-2026-12.md: two films of a series of
// interviews ended on a whole last word in mid-sentence ("laisse-la finir
// sa phrase"). Listed only when the policy names it, beside ending_air and
// final_speech:
//
//   suspended_ending the film's last word heard, its window rendered as
//                    review_cuts renders one (MeasureFilmSentenceEnd,
//                    CutReview.h): the pitch over its last voiced stretch
//                    and what follows it in the rush (SentenceEnd.h).
//                    Fails on `suspended`; `unknown` is not run, for an
//                    ear to settle.
//
// The words and the prints are measured beside the document, by the caller
// that can read the project's caches and render a frame (the MCP server,
// the command line), and handed in as TimelineContentMeasures; a check
// whose measure is missing is not run, with the reason.
//
// A check that is not run says why; it is never counted as passed. The
// report passes when no check fails.
//
// Out of lot -- the author, 31 October 2026, on the bench against Descript: the
// interview run left 19 jump cuts bare in 57 s, and nothing the agent read
// counted them. review_cuts flags a jump it renders, one band at a time;
// this counts every one on the document, so a delivery can be judged on it.
//
// DEC36 -- docs/roadmap/GENERATIF-2026-10.md. Beside the checks, and judged
// by none of them, the report lists the clips that play a generated media
// (`generated`), so that the agent's report names each one from what the
// engine read rather than from what the agent remembers generating. A
// generated shot is no fault: the person asked for it. It is a line of the
// report, never a verdict.
//
// MOTION-WEB-2026-10 MW8 -- ROADMAP.md. Beside them too, and judged by none,
// the texts of the film's motion clips drawn at another weight than they ask
// (`motion_weights_substituted`): a family without the face asked draws the
// nearest it has (MW7), and a label made to fit its box in a Light can wrap
// in the Medium that stands in for it. Every frame each clip shows is
// evaluated with the fonts this process has, as the export draws it, by the
// caller (MeasureTimelineMotionWeights); what could not be is said
// (`motion_weights_unmeasured`), never read as nothing substituted.

#include "CaptionGeneration.h"
#include "Document.h"
#include "Json.h"
#include "MotionEvaluate.h"
#include "MotionKit.h"
#include "RationalTime.h"
#include "SentenceEnd.h"
#include "ShotQuality.h"
#include "TimelineWords.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

enum class FinalBlackRule {
    // The brief of 6 October: no fade to black, no black at the end.
    Forbidden,
    Allowed,
};

enum class JumpCutRule {
    // Listed, judged by none: the default, since a film may want them.
    Allowed,
    // The interview's rule since 31 October 2026: every cut inside one rush
    // is covered or reframed, or the delivery says why it is not.
    Forbidden,
};

// GF1, GF5 -- the rule of a check the policy names: judged when forbidden,
// listed with its findings and judged by none when allowed.
enum class FindingRule {
    Allowed,
    Forbidden,
};

struct TimelinePolicy {
    // Said in the report. "default" is the policy below, unchanged.
    std::string name = "default";
    std::optional<RationalTime> duration_min;
    std::optional<RationalTime> duration_max;
    FinalBlackRule final_black = FinalBlackRule::Forbidden;
    JumpCutRule jump_cuts = JumpCutRule::Allowed;
    // The end of the film the final-black check reads. Absent: one second,
    // rounded up to whole frames of the sequence (25 at 25 i/s, 30 at
    // 30000/1001), the bench's "dernière seconde". Given: a whole number of
    // frames, or refused.
    std::optional<RationalTime> final_window;
    // Exact, as check_caption_legibility reads it: 3/1 by default.
    int32_t minimum_contrast_num = 3;
    int32_t minimum_contrast_den = 1;
    // DEC6 -- the brand's charter, by its name in the library (`kit`).
    // ParseTimelinePolicy reads the name only; the caller that knows where
    // the library is (the MCP server, the command line) looks it up into
    // `kit` before CheckTimeline, which refuses a name left unresolved.
    // The charter is a judge, like the rest of the policy: the document
    // keeps the values a style or a piece was given, never the charter
    // (principle 1: a project reopened elsewhere renders the same film).
    std::string kit_name;
    std::optional<MotionKitInfo> kit;
    // PA2, PA11 -- docs/roadmap/PARITE-2026-11.md. What a delivery is asked
    // for beyond its cut. The loudness of the delivered file, in whole LUFS:
    // judged on the file only, as a broadcast meter reads it, within one
    // loudness unit of the target (kLoudnessToleranceLu, Export.h) and with
    // its true peak at or under `true_peak_max_dbtp`. Absent: not judged,
    // and the check is not listed.
    std::optional<int32_t> loudness_target_lufs;
    int32_t true_peak_max_dbtp = -1;
    // The frame's shape, "9:16": judged on the sequence. Empty: not judged,
    // and the check is not listed.
    std::string aspect_ratio;
    // GF1 to GF5 -- docs/roadmap/GARDE-FOUS-2026-11.md. Absent: the check
    // is not listed. The three times are minimums, exact, judged in whole
    // sequence frames: a stretch passes when its frames last at least that.
    std::optional<FindingRule> cuts_in_words;
    std::optional<RationalTime> ending_air_min;
    std::optional<RationalTime> final_speech_min;
    // RT5 -- a film whose last sentence the measures read as going on.
    // Absent: the check is not listed.
    std::optional<FindingRule> suspended_ending;
    std::optional<RationalTime> shot_min;
    std::optional<FindingRule> repeated_shots;
    // GF8 -- a picture on screen with an edge of the frame left bare.
    // Absent: the check is not listed.
    std::optional<FindingRule> uncovered_edges;
    // RT2 -- docs/roadmap/RETOURS-2026-12.md. The cutaways (see
    // PolicyReadsShotQuality). Absent: the check is not listed.
    std::optional<RationalTime> cutaway_min;
    std::optional<FindingRule> unsteady_cutaways;
    std::optional<FindingRule> opening_cutaway;
};

// GF5 -- two shots whose prints lie closer than this show the same picture.
// Measured on 27 November 2026 on the engine's own captures of the bench's
// films (revision 2 of Vision's print, see GARDE-FOUS-2026-11 GF5): the
// close-ups the author saw repeated sat under it, the other pairs with a
// cutaway over it. Two films: a threshold to revisit as films are judged.
inline constexpr double kLookAlikeShotDistance = 0.55;

// The policy an agent passes, as JSON: every key optional, unknown keys
// refused by name. Times are {"value","rate"}, the contrast {"num","den"},
// final_black "forbidden" or "allowed", kit the name of a charter of the
// library (DEC6). GF1 to GF5, GF8: cuts_in_words, repeated_shots and
// uncovered_edges "forbidden" or "allowed", ending_air_min, final_speech_min
// and shot_min times longer than zero. RT5: suspended_ending "forbidden" or
// "allowed". Without "name", a policy that changes anything is called
// "custom".
bool ParseTimelinePolicy(const mcp_json::Value& value, TimelinePolicy& policy,
                         std::string& error);

// What one frame at the end of the film shows.
enum class EndingFrame {
    Picture,
    // Nothing on it, or a black dip at full strength.
    Black,
    // On its way to black: a black dip not yet full, or the top clip's
    // opacity below one with nothing under it.
    Fading,
};

// Measured on the delivered file. Absent when no file was given.
struct TimelineFileMeasures {
    // The last frames of the file, oldest first, as many as the window
    // holds (fewer if the file is shorter): black or not.
    std::vector<bool> final_frames_black;
    std::vector<CaptionLegibility> legibility;
    // Why the cartons could not be measured (a process without the caption
    // renderer, for one); empty when they were.
    std::string legibility_error;
    // PA2 -- the file's loudness, read only when the policy sets a target.
    // Absent for a silent file; `loudness_error` says why it could not be
    // read at all.
    bool loudness_measured = false;
    std::optional<double> integrated_lufs;
    std::optional<double> true_peak_dbfs;
    std::string loudness_error;
    DeliveryFormat delivery;
};

// GF4, GF5 -- a stretch of the film where one clip's picture alone is on
// screen, as the export composes it (from the highest visible video track
// down; a motion clip drawn over it does not break it, a dissolve, a dip or
// a clip at part opacity does). Consecutive frames of one clip make one
// shot; the same clip seen again after a cutaway makes another.
struct TimelineVisibleShot {
    Ulid clip_id;
    Ulid track_id;
    Ulid source_id;
    // Sequence frames, the end exclusive.
    int64_t first_frame = 0;
    int64_t end_frame = 0;
    // The clip belongs to a link group: a picture played with its own
    // sound, an interview's. A shot that does not is a cutaway.
    bool linked = false;
    // The source time the shot's middle frame reads, in the source's own
    // time domain: what is rendered to print it.
    RationalTime middle_source_time;
};

// MW8 -- a text of a motion clip drawn at another weight than it asks; its
// frames are the composition's.
struct TimelineMotionWeight {
    Ulid clip_id;
    Ulid composition_id;
    MotionWeightSubstitution text;
};

// GF1 to GF5 -- what the montage plays, measured beside the document by the
// caller that reads the project (see the check descriptions above).
struct TimelineContentMeasures {
    // ResolveTimelineWords over the audible clips. An unchecked clip makes
    // a word check incomplete; a cut already proved still fails GF1.
    bool words_measured = false;
    std::vector<TimelineClipWords> words;
    // The sources of audio clips whose words could not be read, and why.
    std::vector<std::pair<Ulid, std::string>> unreadable_word_sources;
    // ListVisibleShots, and one print per shot in the same order.
    bool shots_measured = false;
    std::string shots_error;
    std::string printer;
    std::vector<TimelineVisibleShot> shots;
    std::vector<std::vector<float>> prints;
    // RT4 -- docs/roadmap/RETOURS-2026-12.md. The cartons measured on the
    // timeline (MeasureTimelineCaptions), for a check given no file; a
    // delivered file, when given, is judged instead. `legibility_error`
    // says why they could not be measured.
    bool legibility_measured = false;
    std::vector<CaptionLegibility> legibility;
    std::string legibility_error;
    // RT5 -- the sentence end at the film's last word heard
    // (MeasureFilmSentenceEnd), or why it was not measured.
    bool sentence_end_measured = false;
    std::string sentence_end_error;
    SentenceEndMeasure sentence_end;
    // RT2 -- docs/roadmap/RETOURS-2026-12.md. The shot quality caches of the
    // film's picture sources (ReadTimelineShotQuality): each loaded, or why
    // it is not.
    bool shot_quality_read = false;
    std::map<Ulid, ShotQualityReport> shot_quality;
    std::map<Ulid, std::string> shot_quality_missing;
    // MW8 -- the texts of the motion clips drawn at another weight than
    // asked (MeasureTimelineMotionWeights), in the order of the tracks, then
    // of the timeline. `motion_weights_error` names what was not measured:
    // every clip when false, the clips that did not evaluate when true.
    bool motion_weights_measured = false;
    std::vector<TimelineMotionWeight> motion_weights;
    std::string motion_weights_error;
};

// Whether a policy names a check that reads the words, or the prints: the
// caller measures them only then.
bool PolicyReadsWords(const TimelinePolicy& policy);
bool PolicyReadsShots(const TimelinePolicy& policy);
// RT5 -- whether it names suspended_ending: the caller renders the window
// of the film's last word (it reads the words too).
bool PolicyReadsSentenceEnd(const TimelinePolicy& policy);

// RT2 -- docs/roadmap/RETOURS-2026-12.md. Three checks on the cutaways --
// the shots played without their own sound (TimelineVisibleShot::linked
// false) -- from a review of the first versions of a series of interviews:
// cutaways too short to be read, cutaways that shake, films that open on
// one. Listed only when the policy names them.
//
//   short_cutaways     the document (policy key cutaway_min): a cutaway alone
//                      on screen for fewer frames than the minimum, as
//                      short_shots counts frames. shot_min judges every
//                      picture between two others with one minimum; a
//                      cutaway is read, a face between two of them only
//                      glimpsed, and the review lengthened cutaways of 1.8,
//                      2.3 and 3.4 s to 3.3, 3.9 and 5.4 s.
//   unsteady_cutaways  the shot quality caches: the first and the last
//                      kCutawayEdge of each cutaway, in its source, each
//                      inside a stable window as list_stable_windows finds
//                      them with its default limits. The edges, not the
//                      whole shot: a move that is meant -- a pan, a follow
//                      -- shows on the picture and is the author's, while a
//                      cutaway that comes in or goes out on a jolt reads as
//                      a mistake whatever the shot does in between. An edge
//                      that holds one source frame (a still, a freeze) is
//                      steady. An edge whose source has no cache, or lies
//                      outside what an analysis of ranges measured, is
//                      unmeasured: never a failure, the check is then not
//                      run, and to_analyze names the ranges to measure
//                      (analyze_shot_quality's ranges, or its timeline_id).
//   opening_cutaway    the document: the film's first shot is not a
//                      cutaway -- an interview opens on the person.
//
// short_cutaways and opening_cutaway read the document only;
// unsteady_cutaways reads the caches the caller hands in.
bool PolicyReadsShotQuality(const TimelinePolicy& policy);
inline constexpr RationalTime kCutawayEdge{1, 2};
// How a caller reads one source's cache: the backend's
// ReadSourceShotQuality, or ReadShotQualityCache on the package.
using TimelineShotQualityReader = std::function<ShotQualityCacheRead(
    const Ulid& sourceId, ShotQualityReport& report)>;
// Reads the cache of every source a media clip of the film's video tracks
// plays, once each, and marks the caches read.
void ReadTimelineShotQuality(const Document& document,
                             const TimelineShotQualityReader& read,
                             TimelineContentMeasures& measures);

// The film's visible shots, in time order (see TimelineVisibleShot).
bool ListVisibleShots(const Document& document,
                      std::vector<TimelineVisibleShot>& shots,
                      std::string& error);

// Renders a shot's middle frame, as the encoded picture the printer reads.
using ShotFrameRenderer = std::function<bool(
    const TimelineVisibleShot& shot, std::string& encoded, std::string& error)>;

// Lists the film's shots and prints each one with CurrentShotPrinter.
// Without a printer, or when a frame cannot be rendered, `shots_measured`
// stays false and `shots_error` says why: the check is then not run. False
// only for a document the shots cannot be listed from.
bool MeasureTimelineShots(const Document& document,
                          const ShotFrameRenderer& render,
                          TimelineContentMeasures& measures,
                          std::string& error);

// MW8 -- every composition frame each enabled motion clip of a visible video
// track shows, evaluated with the real fonts and no raster (the renderer
// CurrentMotionFrameRenderer installs), and the texts drawn at another
// weight than asked. Never refuses: a process without a renderer leaves
// `motion_weights_measured` false, a clip that does not evaluate (a family
// missing, a media offline) is named in `motion_weights_error`. Relative
// sources resolve in `mediaDirectory`, the package's folder.
void MeasureTimelineMotionWeights(const Document& document,
                                  const std::filesystem::path& mediaDirectory,
                                  TimelineContentMeasures& measures);

// RT4 -- the cartons measured on the timeline, as check_caption_legibility
// measures them without a file. Never refuses: cartons that cannot be
// measured (no caption renderer, a frame that does not render, a project
// never saved) leave `legibility_measured` false and `legibility_error`
// saying why, and caption_contrast is then not run. `projectDirectory` is
// the package's folder; `ffmpegPath` empty, the binary FfmpegBinary.h
// resolves. `follow` as for CheckCaptionLegibilityOnTimeline (#423).
void MeasureTimelineCaptions(const Document& document,
                             const std::filesystem::path& projectDirectory,
                             const std::string& ffmpegPath,
                             TimelineContentMeasures& measures,
                             const TimelineFramesFollow& follow = {});

enum class TimelineCheckStatus { Passed, Failed, NotRun };

struct TimelineCheckResult {
    // links, sync, duration, final_black, caption_contrast, charter,
    // jump_cuts; and, when the policy asks for them, loudness, format,
    // cuts_in_words, ending_air, final_speech, suspended_ending,
    // short_shots, repeated_shots and uncovered_edges.
    std::string name;
    TimelineCheckStatus status = TimelineCheckStatus::Passed;
    // Why a check did not run, or what failed, in one sentence.
    std::string reason;
    // The findings and measures behind the verdict, as they are reported.
    mcp_json::Value evidence = mcp_json::Value::MakeObject();
};

// DEC36 -- a clip of the timeline whose media a generation service made
// (ClipPlaysGeneratedMedia), with what its provenance says.
struct TimelineGeneratedClip {
    Ulid clip_id;
    Ulid track_id;
    Ulid media_id;
    RationalTime timeline_in;
    RationalTime duration;
    MediaGeneration generation;
};

// Out of lot -- the author, 29 October 2026. A clip of the timeline taken out
// of the film by set_clip_enabled: on its track, neither seen nor heard
// (ClipEnabled.h). Listed beside the checks and judged by none of them, so
// that a delivery says which shots it leaves out rather than the agent
// remembering.
struct TimelineDisabledClip {
    Ulid clip_id;
    Ulid track_id;
    RationalTime timeline_in;
    RationalTime duration;
};

// A cut the film shows as a jump: see jump_cuts above.
struct TimelineJumpCut {
    // The frame of the timeline the incoming clip starts at, and that
    // instant exactly.
    int64_t frame = 0;
    RationalTime timeline_in;
    Ulid track_id;
    Ulid outgoing_clip_id;
    Ulid incoming_clip_id;
    Ulid source_id;
};

struct TimelineCheckReport {
    TimelinePolicy policy;
    Ulid timeline_id;
    RationalTime duration;
    bool file_measured = false;
    std::vector<TimelineCheckResult> checks;
    // DEC36 -- in the order of the tracks, then of the timeline.
    std::vector<TimelineGeneratedClip> generated;
    // In the order of the tracks, then of the timeline.
    std::vector<TimelineDisabledClip> disabled;
    // Ascending, whatever the policy says of them.
    std::vector<TimelineJumpCut> jump_cuts;
    // MW8 -- from TimelineContentMeasures, as measured.
    bool motion_weights_measured = false;
    std::vector<TimelineMotionWeight> motion_weights;
    std::string motion_weights_error;

    bool Passed() const;
    // GF1-GF5 -- every required check ran, including failed ones. Optional
    // rules not requested, or explicitly allowed, do not block completeness.
    bool Complete() const;
};

// How many frames the final-black check reads (see final_window).
bool FinalWindowFrames(const DocumentSequence& sequence,
                       const TimelinePolicy& policy, int64_t& frames,
                       std::string& error);

// The frames [first, first + count) of the film, as the export composes
// them. Exposed for its tests: the check reads it over the final window.
bool ClassifyEndingFrames(const Document& document, int64_t first,
                          int64_t count, std::vector<EndingFrame>& frames,
                          std::string& error);

// The verdict. `file` is null when no delivered file was measured;
// `content` null when neither the words, the prints nor the cartons on the
// timeline were (GF1 to GF5, RT4).
bool CheckTimeline(const Document& document, const TimelinePolicy& policy,
                   const TimelineFileMeasures* file,
                   TimelineCheckReport& report, std::string& error,
                   const TimelineContentMeasures* content = nullptr);

// Reads the delivered file: its last frames (FFmpeg, decoded small and in
// grey) and the legibility of its cartons. `ffmpegPath` empty: the binary
// FfmpegBinary.h resolves.
bool MeasureDeliveredFile(const Document& document,
                          const TimelinePolicy& policy, const std::string& path,
                          const std::string& ffmpegPath,
                          TimelineFileMeasures& measures, std::string& error,
                          const std::filesystem::path& projectDirectory = {});

// A frame of grey pixels is black for FFmpeg's blackdetect, at its
// defaults: 98 % of its pixels at or under a tenth of full scale.
bool GreyFrameIsBlack(const uint8_t* pixels, size_t count);

// Canonical JSON, shared by the command line and the MCP server.
std::string SerializeTimelineCheck(const TimelineCheckReport& report);
