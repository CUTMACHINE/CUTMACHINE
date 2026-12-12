#include "TimelineCheck.h"

#include "ClipAnimation.h"
#include "ClipEnabled.h"
#include "ClipFraming.h"
#include "ClipSpeed.h"
#include "CutReview.h"
#include "Export.h"
#include "FfmpegPipe.h"
#include "Generation.h"
#include "MotionClip.h"
#include "MotionComposition.h"
#include "MotionDocument.h"
#include "MotionFrameRenderer.h"
#include "SequenceFormat.h"
#include "ShotPrint.h"
#include "Timeline.h"
#include "TimelineAudioReport.h"
#include "TimelineStats.h"
#include "TransitionRender.h"

extern "C" {
#include <libavutil/pixdesc.h>
}

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <deque>
#include <exception>
#include <filesystem>
#include <limits>
#include <map>
#include <regex>
#include <set>
#include <utility>

namespace {

using mcp_json::Value;

Value TimeValue(const RationalTime& time) {
    Value value = Value::MakeObject();
    value.Set("value", Value::MakeInt(time.value));
    value.Set("rate", Value::MakeInt(time.rate));
    return value;
}

Value FractionValue(int32_t num, int32_t den) {
    Value value = Value::MakeObject();
    value.Set("num", Value::MakeInt(num));
    value.Set("den", Value::MakeInt(den));
    return value;
}

bool ReadPolicyTime(const Value& field, const std::string& key,
                    RationalTime& out, std::string& error) {
    const std::string path = "policy." + key;
    if (!field.IsObject()) {
        error = "'" + path + "' must be an object with 'value' and 'rate'";
        return false;
    }
    for (const auto& entry : field.AsObject()) {
        if (entry.first != "value" && entry.first != "rate") {
            error = "'" + path + "' has unknown key '" + entry.first + "'";
            return false;
        }
    }
    const Value* value = field.Find("value");
    const Value* rate = field.Find("rate");
    int64_t valueNumber = 0;
    int64_t rateNumber = 0;
    if (value == nullptr || rate == nullptr || !value->IsNumber() ||
        !rate->IsNumber() || !value->AsInt64(valueNumber) ||
        !rate->AsInt64(rateNumber)) {
        error = "'" + path + "' requires exact integers 'value' and 'rate'";
        return false;
    }
    if (rateNumber <= 0 || rateNumber > std::numeric_limits<int32_t>::max()) {
        error = "'" + path + ".rate' must be a positive 32-bit integer";
        return false;
    }
    if (valueNumber < 0) {
        error = "'" + path + "' must not be negative";
        return false;
    }
    out = RationalTime{valueNumber, static_cast<int32_t>(rateNumber)};
    return true;
}

const char* StatusName(TimelineCheckStatus status) {
    switch (status) {
        case TimelineCheckStatus::Passed:
            return "passed";
        case TimelineCheckStatus::Failed:
            return "failed";
        case TimelineCheckStatus::NotRun:
            return "not_run";
    }
    return "not_run";
}

const char* EndingName(EndingFrame frame) {
    switch (frame) {
        case EndingFrame::Picture:
            return "picture";
        case EndingFrame::Black:
            return "black";
        case EndingFrame::Fading:
            return "fading";
    }
    return "picture";
}

// One frame at the end of the film and what made it so: the dip that
// covers it, or the clip whose opacity lets the black through. Both empty
// for a frame with nothing on it.
struct EndingState {
    EndingFrame kind = EndingFrame::Black;
    Ulid transition_id;
    Ulid clip_id;
    // A picture drawn by a motion clip: the document does not see inside
    // its composition, so only the file can say whether it is black.
    bool motion = false;
};

// The visible video tracks, the one on top first.
std::vector<const DocumentTrack*> VisibleVideoTracksTopFirst(
    const Document& document) {
    std::vector<const DocumentTrack*> tracks;
    for (const DocumentTrack& track : document.sequence.tracks) {
        if (track.kind == "video" && track.visible) {
            tracks.push_back(&track);
        }
    }
    // The export composites in ascending index: the highest is on top.
    std::stable_sort(tracks.begin(), tracks.end(),
                     [](const DocumentTrack* left, const DocumentTrack* right) {
                         return left->index > right->index;
                     });
    return tracks;
}

// A clip's opacity at a frame of the sequence, its keys sampled.
bool ClipOpacityAtFrame(const DocumentClip& clip, int64_t frame,
                        const MediaRate& rate, EffectParamValue& opacity,
                        std::string& error) {
    opacity = clip.opacity;
    if (!ClipAnimates(clip, ClipAnimatedParameter::Opacity)) {
        return true;
    }
    const int64_t local =
        frame - clip.timeline_in.to_frames(rate.num, rate.den);
    ClipSampledParameters sampled;
    if (!SampleClipParameters(clip, local, rate, sampled, error)) {
        return false;
    }
    opacity = sampled.opacity;
    return true;
}

bool ClassifyEnding(const Document& document, int64_t first, int64_t count,
                    std::vector<EndingState>& states, std::string& error) {
    states.clear();
    const MediaRate rate = document.sequence.frame_rate;
    if (rate.num <= 0 || rate.den <= 0) {
        error = "invalid sequence frame rate";
        return false;
    }
    const std::vector<const DocumentTrack*> tracks =
        VisibleVideoTracksTopFirst(document);
    try {
        const Timeline timeline(document);
        for (int64_t frame = first; frame < first + count; ++frame) {
            const RationalTime position{frame * rate.den, rate.num};
            EndingState state;
            // A clip partly transparent over the tracks below it: the
            // frame is a picture if one of them shows one, a fade to the
            // composite's black otherwise. A clip at zero lets them through
            // entirely, and is the cause when nothing is under it.
            const DocumentClip* fadingOver = nullptr;
            const DocumentClip* transparent = nullptr;
            for (const DocumentTrack* track : tracks) {
                const std::vector<ResolvedLayer> layers =
                    timeline.ResolveTrackLayers(track->id, position);
                if (layers.empty()) {
                    continue;
                }
                const std::optional<ResolvedColorVeil> veil =
                    timeline.ResolveTrackColorVeil(track->id, position);
                if (veil && veil->alpha.num != 0) {
                    // A dip through another colour ends on that colour,
                    // not on black.
                    if (!(veil->color == TransitionColor{0, 0, 0})) {
                        state.kind = EndingFrame::Picture;
                    } else {
                        state.kind = veil->alpha.num == veil->alpha.den
                                         ? EndingFrame::Black
                                         : EndingFrame::Fading;
                        state.transition_id = veil->transition_id;
                    }
                    break;
                }
                // A dissolve shows two pictures.
                if (layers.size() > 1) {
                    state.kind = EndingFrame::Picture;
                    break;
                }
                const DocumentClip* clip =
                    document.FindClip(layers.front().frame.clip_id);
                EffectParamValue opacity{1, 1};
                if (clip != nullptr &&
                    !ClipOpacityAtFrame(*clip, frame, rate, opacity, error)) {
                    return false;
                }
                if (opacity.den > 0 && opacity.num <= 0) {
                    if (transparent == nullptr) {
                        transparent = clip;
                    }
                    continue;
                }
                if (opacity.den > 0 && opacity.num < opacity.den) {
                    if (fadingOver == nullptr) {
                        fadingOver = clip;
                    }
                    continue;
                }
                state.kind = EndingFrame::Picture;
                state.motion = clip != nullptr && IsMotionClip(*clip);
                break;
            }
            if (fadingOver != nullptr && state.kind != EndingFrame::Picture) {
                state.kind = EndingFrame::Fading;
                state.transition_id.clear();
                state.clip_id = fadingOver->id;
            } else if (transparent != nullptr &&
                       state.kind == EndingFrame::Black &&
                       state.transition_id.empty()) {
                state.clip_id = transparent->id;
            }
            states.push_back(std::move(state));
        }
    } catch (const std::exception& exception) {
        error = exception.what();
        return false;
    }
    return true;
}

// The film's length in whole sequence frames, as the export and
// verify_export count it.
bool FilmFrames(const Document& document, int64_t& frames, std::string& error) {
    const MediaRate rate = document.sequence.frame_rate;
    if (rate.num <= 0 || rate.den <= 0) {
        error = "invalid sequence frame rate";
        return false;
    }
    try {
        const RationalTime duration = Timeline(document).Duration();
        const __int128 numerator =
            static_cast<__int128>(duration.value) * rate.num;
        const __int128 denominator =
            static_cast<__int128>(duration.rate) * rate.den;
        if (numerator % denominator != 0) {
            error = "timeline duration must contain whole sequence frames";
            return false;
        }
        frames = static_cast<int64_t>(numerator / denominator);
    } catch (const std::exception& exception) {
        error = exception.what();
        return false;
    }
    return true;
}

bool PolicyChangesDefault(const TimelinePolicy& policy) {
    const TimelinePolicy standard;
    return policy.duration_min || policy.duration_max ||
           policy.final_black != standard.final_black ||
           policy.jump_cuts != standard.jump_cuts || policy.final_window ||
           !policy.kit_name.empty() || policy.loudness_target_lufs ||
           policy.true_peak_max_dbtp != standard.true_peak_max_dbtp ||
           !policy.aspect_ratio.empty() || policy.cuts_in_words ||
           policy.ending_air_min || policy.final_speech_min ||
           policy.suspended_ending || policy.shot_min ||
           policy.repeated_shots || policy.uncovered_edges ||
           static_cast<int64_t>(policy.minimum_contrast_num) *
                   standard.minimum_contrast_den !=
               static_cast<int64_t>(standard.minimum_contrast_num) *
                   policy.minimum_contrast_den;
}

TimelineCheckResult LinksCheck(const Document& document) {
    TimelineCheckResult result;
    result.name = "links";
    // Off screen, an angle or a disabled clip plays no picture; a disabled
    // sound plays nothing (ClipEnabled.h).
    const std::set<Ulid> hidden = OffScreenClipIds(document.sequence);
    bool solo = false;
    for (const DocumentTrack& track : document.sequence.tracks) {
        if (track.kind == "audio" && track.solo) {
            solo = true;
        }
    }
    int64_t pairs = 0;
    Value unlinked = Value::MakeArray();
    for (const DocumentTrack& videoTrack : document.sequence.tracks) {
        if (videoTrack.kind != "video" || !videoTrack.visible) {
            continue;
        }
        for (const DocumentClip& video : videoTrack.clips) {
            if (IsMotionClip(video) || video.source_id.empty() ||
                hidden.count(video.id) != 0) {
                continue;
            }
            const RationalTime videoEnd = video.timeline_in.add(video.duration);
            for (const DocumentTrack& audioTrack : document.sequence.tracks) {
                if (audioTrack.kind != "audio" || audioTrack.muted ||
                    (solo && !audioTrack.solo)) {
                    continue;
                }
                for (const DocumentClip& audio : audioTrack.clips) {
                    if (audio.source_id != video.source_id ||
                        !ClipIsHeard(audio)) {
                        continue;
                    }
                    const RationalTime audioEnd =
                        audio.timeline_in.add(audio.duration);
                    if (!(audio.timeline_in < videoEnd &&
                          video.timeline_in < audioEnd)) {
                        continue;
                    }
                    ++pairs;
                    if (!video.link_group_id.empty() &&
                        video.link_group_id == audio.link_group_id) {
                        continue;
                    }
                    Value pair = Value::MakeObject();
                    pair.Set("video_clip_id", Value::MakeString(video.id));
                    pair.Set("audio_clip_id", Value::MakeString(audio.id));
                    // TimelineStats' drift: zero when the two read their
                    // source at one offset, linked or not.
                    pair.Set("drift",
                             TimeValue(video.source_in.sub(video.timeline_in)
                                           .sub(audio.source_in.sub(
                                               audio.timeline_in))));
                    unlinked.Push(std::move(pair));
                }
            }
        }
    }
    result.evidence.Set("pairs", Value::MakeInt(pairs));
    const int64_t count = static_cast<int64_t>(unlinked.AsArray().size());
    result.evidence.Set("unlinked", std::move(unlinked));
    if (count > 0) {
        result.status = TimelineCheckStatus::Failed;
        result.reason =
            std::to_string(count) +
            " picture and sound pair(s) of one source play together "
            "without being linked: set_clip_link links them";
    }
    return result;
}

TimelineCheckResult SyncCheck(const TimelineStats& stats) {
    TimelineCheckResult result;
    result.name = "sync";
    result.evidence.Set("linked_pairs", Value::MakeInt(stats.linked_pairs));
    Value drifts = Value::MakeArray();
    for (const TimelineStats::SyncDrift& drift : stats.out_of_sync) {
        Value entry = Value::MakeObject();
        entry.Set("video_clip_id", Value::MakeString(drift.video_clip_id));
        entry.Set("audio_clip_id", Value::MakeString(drift.audio_clip_id));
        entry.Set("drift", TimeValue(drift.drift));
        drifts.Push(std::move(entry));
    }
    result.evidence.Set("out_of_sync", std::move(drifts));
    if (!stats.out_of_sync.empty()) {
        result.status = TimelineCheckStatus::Failed;
        result.reason = std::to_string(stats.out_of_sync.size()) +
                        " linked pair(s) read their source at different "
                        "offsets";
    }
    return result;
}

TimelineCheckResult DurationCheck(const TimelinePolicy& policy,
                                  const RationalTime& duration) {
    TimelineCheckResult result;
    result.name = "duration";
    result.evidence.Set("duration", TimeValue(duration));
    if (policy.duration_min) {
        result.evidence.Set("minimum", TimeValue(*policy.duration_min));
    }
    if (policy.duration_max) {
        result.evidence.Set("maximum", TimeValue(*policy.duration_max));
    }
    if (!policy.duration_min && !policy.duration_max) {
        result.status = TimelineCheckStatus::NotRun;
        result.reason = "the policy sets no duration_min or duration_max";
    } else if (policy.duration_min && duration < *policy.duration_min) {
        result.status = TimelineCheckStatus::Failed;
        result.reason = "the timeline is shorter than duration_min";
    } else if (policy.duration_max && duration > *policy.duration_max) {
        result.status = TimelineCheckStatus::Failed;
        result.reason = "the timeline is longer than duration_max";
    }
    return result;
}

// A level to a tenth, the meter's resolution: "-14.2".
Value LevelValue(double level) {
    char text[32];
    const long tenths = std::lround(level * 10.0);
    std::snprintf(text, sizeof(text), "%s%ld.%ld", tenths < 0 ? "-" : "",
                  std::labs(tenths) / 10, std::labs(tenths) % 10);
    return Value::MakeRawNumber(text);
}

// PA2 -- the delivered file's loudness against the policy's target.
TimelineCheckResult LoudnessCheck(const TimelinePolicy& policy,
                                  const TimelineFileMeasures* file) {
    TimelineCheckResult result;
    result.name = "loudness";
    result.evidence.Set("target_lufs",
                        Value::MakeInt(*policy.loudness_target_lufs));
    result.evidence.Set("tolerance_lu", LevelValue(kLoudnessToleranceLu));
    result.evidence.Set("true_peak_max_dbtp",
                        Value::MakeInt(policy.true_peak_max_dbtp));
    if (file == nullptr) {
        result.status = TimelineCheckStatus::NotRun;
        result.reason = "no delivered file was measured";
        return result;
    }
    if (!file->loudness_measured) {
        result.status = TimelineCheckStatus::NotRun;
        result.reason = file->loudness_error.empty()
                            ? "the file's loudness was not measured"
                            : file->loudness_error;
        return result;
    }
    if (file->integrated_lufs)
        result.evidence.Set("integrated_lufs",
                            LevelValue(*file->integrated_lufs));
    if (file->true_peak_dbfs)
        result.evidence.Set("true_peak_dbtp",
                            LevelValue(*file->true_peak_dbfs));
    if (!file->integrated_lufs) {
        result.status = TimelineCheckStatus::Failed;
        result.reason = "the delivered file is silent";
    } else if (std::fabs(*file->integrated_lufs -
                         *policy.loudness_target_lufs) >
               kLoudnessToleranceLu + 1e-9) {
        result.status = TimelineCheckStatus::Failed;
        result.reason =
            *file->integrated_lufs < *policy.loudness_target_lufs
                ? "the delivered file is quieter than loudness_target"
                : "the delivered file is louder than loudness_target";
    } else if (file->true_peak_dbfs &&
               *file->true_peak_dbfs > policy.true_peak_max_dbtp + 1e-9) {
        result.status = TimelineCheckStatus::Failed;
        result.reason = "the delivered file peaks above true_peak_max";
    }
    return result;
}

// PA11 -- the sequence's shape against the policy's.
TimelineCheckResult FormatCheck(const Document& document,
                                const TimelinePolicy& policy) {
    TimelineCheckResult result;
    result.name = "format";
    result.evidence.Set("aspect_ratio", Value::MakeString(policy.aspect_ratio));
    result.evidence.Set("width", Value::MakeInt(document.sequence.width));
    result.evidence.Set("height", Value::MakeInt(document.sequence.height));
    int64_t width = 0;
    int64_t height = 0;
    std::string ignored;
    // ParseTimelinePolicy has already refused a ratio that does not parse.
    if (!generation::ParseAspectRatio(policy.aspect_ratio, width, height,
                                      ignored) ||
        document.sequence.width * height != document.sequence.height * width) {
        result.status = TimelineCheckStatus::Failed;
        result.reason = "the sequence is not " + policy.aspect_ratio;
    }
    return result;
}

// Consecutive frames of one kind and one cause, as [from, until).
Value EndingRuns(const std::vector<EndingState>& states, int64_t first) {
    Value runs = Value::MakeArray();
    size_t index = 0;
    while (index < states.size()) {
        const EndingState& state = states[index];
        size_t end = index + 1;
        while (end < states.size() && states[end].kind == state.kind &&
               states[end].transition_id == state.transition_id &&
               states[end].clip_id == state.clip_id) {
            ++end;
        }
        if (state.kind != EndingFrame::Picture) {
            Value run = Value::MakeObject();
            run.Set("from_frame",
                    Value::MakeInt(first + static_cast<int64_t>(index)));
            run.Set("until_frame",
                    Value::MakeInt(first + static_cast<int64_t>(end)));
            run.Set("kind", Value::MakeString(EndingName(state.kind)));
            if (!state.transition_id.empty()) {
                run.Set("cause", Value::MakeString("dip_to_color"));
                run.Set("transition_id",
                        Value::MakeString(state.transition_id));
            } else if (!state.clip_id.empty()) {
                run.Set("cause", Value::MakeString("clip_opacity"));
                run.Set("clip_id", Value::MakeString(state.clip_id));
            } else {
                run.Set("cause", Value::MakeString("nothing_on_screen"));
            }
            runs.Push(std::move(run));
        }
        index = end;
    }
    return runs;
}

bool FinalBlackCheck(const Document& document, const TimelinePolicy& policy,
                     const TimelineFileMeasures* file,
                     TimelineCheckResult& result, std::string& error) {
    result = TimelineCheckResult{};
    result.name = "final_black";
    int64_t window = 0;
    if (!FinalWindowFrames(document.sequence, policy, window, error)) {
        return false;
    }
    int64_t frames = 0;
    std::string durationError;
    if (!FilmFrames(document, frames, durationError)) {
        result.status = TimelineCheckStatus::NotRun;
        result.reason = durationError;
        return true;
    }
    if (frames == 0) {
        result.status = TimelineCheckStatus::NotRun;
        result.reason = "the timeline is empty";
        return true;
    }
    const int64_t first = std::max<int64_t>(0, frames - window);
    std::vector<EndingState> states;
    if (!ClassifyEnding(document, first, frames - first, states, error)) {
        return false;
    }
    result.evidence.Set("from_frame", Value::MakeInt(first));
    result.evidence.Set("until_frame", Value::MakeInt(frames));
    Value runs = EndingRuns(states, first);
    const bool documentBlack = !runs.AsArray().empty();
    result.evidence.Set("document", std::move(runs));
    const int64_t motionFrames =
        std::count_if(states.begin(), states.end(),
                      [](const EndingState& state) { return state.motion; });
    if (motionFrames > 0) {
        result.evidence.Set("motion_frames", Value::MakeInt(motionFrames));
    }

    bool fileBlack = false;
    if (file != nullptr) {
        // The file's last frames, aligned on the film's last frame.
        const int64_t measured =
            static_cast<int64_t>(file->final_frames_black.size());
        Value fileRuns = Value::MakeArray();
        int64_t index = 0;
        while (index < measured) {
            if (!file->final_frames_black[static_cast<size_t>(index)]) {
                ++index;
                continue;
            }
            int64_t end = index + 1;
            while (end < measured &&
                   file->final_frames_black[static_cast<size_t>(end)]) {
                ++end;
            }
            Value run = Value::MakeObject();
            run.Set("from_frame", Value::MakeInt(frames - measured + index));
            run.Set("until_frame", Value::MakeInt(frames - measured + end));
            fileRuns.Push(std::move(run));
            index = end;
        }
        fileBlack = !fileRuns.AsArray().empty();
        result.evidence.Set("file_frames", Value::MakeInt(measured));
        result.evidence.Set("file", std::move(fileRuns));
    }
    if (policy.final_black == FinalBlackRule::Allowed) {
        return true;
    }
    if (documentBlack || fileBlack) {
        result.status = TimelineCheckStatus::Failed;
        result.reason =
            documentBlack
                ? "the end of the film goes to black, which the policy forbids"
                : "the delivered file shows black frames at its end, which "
                  "the policy forbids";
    }
    return true;
}

TimelineCheckResult CaptionContrastCheck(
    const TimelinePolicy& policy, const TimelineFileMeasures* file,
    const TimelineContentMeasures* content) {
    TimelineCheckResult result;
    result.name = "caption_contrast";
    result.evidence.Set("minimum_contrast",
                        FractionValue(policy.minimum_contrast_num,
                                      policy.minimum_contrast_den));
    // RT4 -- docs/roadmap/RETOURS-2026-12.md. The delivered file when there
    // is one, which holds the encoding too; else the cartons measured on the
    // timeline, before any export.
    const bool onTimeline =
        file == nullptr && content != nullptr &&
        (content->legibility_measured || !content->legibility_error.empty());
    if (file == nullptr && !onTimeline) {
        result.status = TimelineCheckStatus::NotRun;
        result.reason =
            "the cartons were measured neither on the timeline nor on a "
            "delivered file";
        return result;
    }
    result.evidence.Set("measured_on",
                        Value::MakeString(onTimeline ? "timeline" : "file"));
    const std::string& legibilityError =
        onTimeline ? content->legibility_error : file->legibility_error;
    if (!legibilityError.empty()) {
        result.status = TimelineCheckStatus::NotRun;
        result.reason = legibilityError;
        return result;
    }
    const std::vector<CaptionLegibility>& legibility =
        onTimeline ? content->legibility : file->legibility;
    const double minimum = static_cast<double>(policy.minimum_contrast_num) /
                           static_cast<double>(policy.minimum_contrast_den);
    Value below = Value::MakeArray();
    for (const CaptionLegibility& carton : legibility) {
        if (!CaptionLegibilityBelowMinimum(carton, minimum)) {
            continue;
        }
        Value item = Value::MakeObject();
        item.Set("clip_id", Value::MakeString(carton.clip_id));
        item.Set("text", Value::MakeString(carton.text));
        item.Set("frame", Value::MakeInt(carton.frame));
        // Measurements, not document time: two decimals, as
        // check_caption_legibility reports them.
        item.Set("contrast_median",
                 Value::MakeDouble(std::round(carton.contrast_median * 100.0) /
                                   100.0));
        item.Set(
            "contrast_low",
            Value::MakeDouble(std::round(carton.contrast_low * 100.0) / 100.0));
        // PA4 -- a carton can fall on its lit word alone: say so.
        if (carton.highlighted)
            item.Set("highlight_contrast_median",
                     Value::MakeDouble(
                         std::round(carton.highlight_contrast_median * 100.0) /
                         100.0));
        below.Push(std::move(item));
    }
    const int64_t count = static_cast<int64_t>(below.AsArray().size());
    result.evidence.Set(
        "cartons", Value::MakeInt(static_cast<int64_t>(legibility.size())));
    result.evidence.Set("below_minimum", std::move(below));
    if (count > 0) {
        result.status = TimelineCheckStatus::Failed;
        result.reason = std::to_string(count) +
                        " carton(s) under the minimum contrast: "
                        "update_caption_style gives them an outline or a box";
    }
    return result;
}

// DEC6 -- docs/roadmap/MOTION-BIBLIOTHEQUE-2026-10.md. What a motion
// clip draws with: the fonts of its texts and every colour its author
// wrote or bound -- styles, text ranges, repeat cycles, keyframes, gradient
// stops, filter and outline colours -- resolved for this instance, and the
// defaults the evaluator falls back on (a text with no colour is black, a
// path with no fill is filled black, a text with no family is system-ui).
// Read from the composition as written, not from evaluated frames: a fade
// from one charter colour to another passes through colours the charter
// does not list, and those are no choice of anyone's.
struct MotionUse {
    std::string node;
    std::string property;
    std::string value;
};

class MotionPaletteReader {
public:
    MotionPaletteReader(const MotionComposition& composition,
                        const Value& instance)
        : composition_(composition) {
        for (const MotionPropDefinition& prop : composition.props) {
            props_[prop.name] = prop.default_value;
        }
        if (instance.IsObject()) {
            for (const auto& [name, value] : instance.AsObject()) {
                props_[name] = value;
            }
        }
    }

    void Read(std::vector<MotionUse>& fonts, std::vector<MotionUse>& colors,
              std::vector<std::string>& unread) {
        fonts_ = &fonts;
        colors_ = &colors;
        unread_ = &unread;
        Inherited inherited;
        Walk(composition_.root, "root", inherited);
    }

private:
    // What CSS and SVG pass down to the text and the paths below a node.
    struct Inherited {
        std::vector<std::string> font = {"system-ui"};
        std::vector<std::string> color = {"#000000"};
        std::vector<std::string> fill = {"black"};
        std::vector<std::string> stroke = {"none"};
    };

    static std::string KeyText(const Value& value) {
        if (value.IsString()) {
            return value.AsString();
        }
        if (value.IsBool()) {
            return value.AsBool() ? "true" : "false";
        }
        return value.Dump();
    }

    const Value* Lookup(const MotionValue& binding, const Value& key) const {
        const std::string text = KeyText(key);
        if (!binding.table.empty()) {
            for (const MotionTokenTable& table : composition_.tokens) {
                if (table.name != binding.table) {
                    continue;
                }
                for (const auto& [entry, value] : table.entries) {
                    if (entry == text) {
                        return &value;
                    }
                }
            }
            return nullptr;
        }
        for (const auto& [entry, value] : binding.inline_map) {
            if (entry == text) {
                return &value;
            }
        }
        return nullptr;
    }

    // Every value `binding` can take here: one, or one per element of the
    // enclosing repeat.
    std::vector<Value> Resolve(const MotionValue& binding) const {
        std::vector<Value> values;
        switch (binding.kind) {
            case MotionBindingKind::Literal:
                values.push_back(binding.literal);
                break;
            case MotionBindingKind::Prop:
            case MotionBindingKind::PropMap: {
                if (!binding.component.empty()) {
                    break;
                }
                const auto found = props_.find(binding.prop);
                if (found == props_.end()) {
                    break;
                }
                if (binding.kind == MotionBindingKind::Prop) {
                    values.push_back(found->second);
                } else if (const Value* mapped =
                               Lookup(binding, found->second)) {
                    values.push_back(*mapped);
                }
                break;
            }
            case MotionBindingKind::PropNotEmpty: {
                const auto found = props_.find(binding.prop);
                if (found != props_.end()) {
                    values.push_back(
                        Value::MakeBool(!(found->second.IsString() &&
                                          found->second.AsString().empty())));
                }
                break;
            }
            case MotionBindingKind::Item:
            case MotionBindingKind::ItemMap:
                if (items_.empty()) {
                    break;
                }
                for (const Value& item : items_.back()) {
                    if (binding.kind == MotionBindingKind::Item) {
                        values.push_back(item);
                    } else if (const Value* mapped = Lookup(binding, item)) {
                        values.push_back(*mapped);
                    }
                }
                break;
            default:
                break;
        }
        return values;
    }

    // The colours inside a gradient, a filter or a text outline.
    static std::vector<std::string> ColorsIn(const std::string& text) {
        static const std::regex kColor(
            R"(#[0-9a-fA-F]{3,8}\b|rgba?\([^)]*\)|\b(?:white|black)\b)");
        std::vector<std::string> colors;
        for (std::sregex_iterator match(text.begin(), text.end(), kColor), end;
             match != end; ++match) {
            colors.push_back(match->str());
        }
        return colors;
    }

    void AddColors(const std::string& node, const std::string& property,
                   MotionValueKind kind, const Value& value) {
        if (!value.IsString()) {
            return;
        }
        const std::string& text = value.AsString();
        if (kind == MotionValueKind::Color) {
            if (text != "none" && text != "currentColor") {
                colors_->push_back({node, property, text});
            }
            return;
        }
        for (const std::string& color : ColorsIn(text)) {
            colors_->push_back({node, property, color});
        }
    }

    static bool HasColors(const std::string& property, MotionValueKind& kind) {
        kind = MotionPropertyValueKind(property);
        if (property == "textStroke") {
            kind = MotionValueKind::Filter;  // A width and a colour.
            return true;
        }
        return kind == MotionValueKind::Color ||
               kind == MotionValueKind::Gradient ||
               kind == MotionValueKind::Filter;
    }

    // An inherited property is read where it is drawn: `color` on a text,
    // `fill` and `stroke` on a path; written on a box, it reaches them
    // through Inherited.
    static bool DrawnHere(const std::string& property, MotionNodeType type) {
        if (property == "color") {
            return type == MotionNodeType::Text;
        }
        if (property == "fill" || property == "stroke") {
            return type == MotionNodeType::Path;
        }
        return true;
    }

    void ReadStyle(
        const std::string& node, MotionNodeType type,
        const std::vector<std::pair<std::string, MotionValue>>& style) {
        for (const auto& [property, binding] : style) {
            MotionValueKind kind;
            if (property == "fontFamily" || !DrawnHere(property, type) ||
                !HasColors(property, kind)) {
                continue;
            }
            for (const Value& value : Resolve(binding)) {
                AddColors(node, property, kind, value);
            }
        }
    }

    // What a node's own style gives `property` for its descendants: its
    // resolved values, or nothing when it does not set it.
    std::vector<std::string> Own(const MotionNode& node,
                                 const std::string& property) const {
        std::vector<std::string> own;
        for (const auto& [name, binding] : node.style) {
            if (name != property) {
                continue;
            }
            for (const Value& value : Resolve(binding)) {
                if (value.IsString()) {
                    own.push_back(value.AsString());
                }
            }
        }
        return own;
    }

    bool Animates(const MotionNode& node, const std::string& property) const {
        return std::any_of(
            node.animate.begin(), node.animate.end(),
            [&](const auto& entry) { return entry.first == property; });
    }

    void Walk(const MotionNode& node, const std::string& path,
              Inherited inherited) {
        const std::string name = node.id.empty() ? path : node.id;
        // A node this instance hides draws nothing.
        if (node.visible) {
            const std::vector<Value> shown = Resolve(*node.visible);
            if (!shown.empty() &&
                std::none_of(shown.begin(), shown.end(), [](const Value& v) {
                    return !v.IsBool() || v.AsBool();
                })) {
                return;
            }
        }
        if (std::vector<std::string> font = Own(node, "fontFamily");
            !font.empty()) {
            inherited.font = font;
        }
        ReadStyle(name, node.type, node.style);
        for (const MotionTextRange& range : node.ranges) {
            ReadStyle(name, MotionNodeType::Text, range.style);
        }
        for (const auto& [property, values] : node.cycle) {
            MotionValueKind kind;
            if (!HasColors(property, kind)) {
                continue;
            }
            for (const MotionValue& binding : values) {
                for (const Value& value : Resolve(binding)) {
                    AddColors(name, property, kind, value);
                }
            }
        }
        for (const auto& [property, animation] : node.animate) {
            MotionValueKind kind;
            if (!HasColors(property, kind)) {
                continue;
            }
            for (size_t index = 0; index < animation.values.size(); ++index) {
                const auto bound = std::find_if(
                    animation.bound_values.begin(),
                    animation.bound_values.end(),
                    [&](const auto& entry) { return entry.first == index; });
                if (bound == animation.bound_values.end()) {
                    AddColors(name, property, kind, animation.values[index]);
                    continue;
                }
                for (const Value& value : Resolve(bound->second)) {
                    AddColors(name, property, kind, value);
                }
            }
        }
        // The text colour and the SVG paint reach the descendants that do
        // not set their own; what nobody sets is the evaluator's default.
        // A value that only an animation gives is read on the animation.
        const auto inherit = [&](const char* property,
                                 std::vector<std::string>& passed,
                                 MotionNodeType drawn) {
            std::vector<std::string> own = Own(node, property);
            const bool set = !own.empty() || Animates(node, property);
            if (node.type == drawn && !set) {
                for (const std::string& value : passed) {
                    if (value != "none" && value != "currentColor") {
                        colors_->push_back({name, property, value});
                    }
                }
            }
            if (set) {
                passed = std::move(own);
            }
        };
        inherit("color", inherited.color, MotionNodeType::Text);
        inherit("fill", inherited.fill, MotionNodeType::Path);
        inherit("stroke", inherited.stroke, MotionNodeType::Path);
        if (node.type == MotionNodeType::Text) {
            for (const std::string& font : inherited.font) {
                fonts_->push_back({name, "fontFamily", font});
            }
        }
        if (node.type == MotionNodeType::Composition) {
            unread_->push_back(name +
                               ": an instance of another composition, "
                               "checked where it is placed itself");
        }
        bool repeat = false;
        if (node.type == MotionNodeType::Repeat && node.each) {
            std::vector<Value> elements;
            for (const Value& list : Resolve(*node.each)) {
                if (list.IsArray()) {
                    for (const Value& element : list.AsArray()) {
                        elements.push_back(element);
                    }
                }
            }
            items_.push_back(std::move(elements));
            repeat = true;
        }
        for (size_t index = 0; index < node.children.size(); ++index) {
            Walk(node.children[index], path + "." + std::to_string(index),
                 inherited);
        }
        if (repeat) {
            items_.pop_back();
        }
    }

    const MotionComposition& composition_;
    std::map<std::string, Value> props_;
    std::vector<std::vector<Value>> items_;
    std::vector<MotionUse>* fonts_ = nullptr;
    std::vector<MotionUse>* colors_ = nullptr;
    std::vector<std::string>* unread_ = nullptr;
};

std::string Lowercase(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(),
                   [](unsigned char c) { return std::tolower(c); });
    return text;
}

// A caption colour (FFmpeg's syntax) as "#rrggbb"; empty when transparent
// or unreadable.
std::string CaptionColorKey(const std::string& text) {
    std::array<uint8_t, 4> rgba{};
    if (!ParseCaptionColor(text, rgba) || rgba[3] == 0) {
        return std::string();
    }
    char key[8];
    std::snprintf(key, sizeof key, "#%02x%02x%02x", rgba[0], rgba[1], rgba[2]);
    return key;
}

TimelineCheckResult CharterCheck(const Document& document,
                                 const TimelinePolicy& policy) {
    TimelineCheckResult result;
    result.name = "charter";
    if (!policy.kit) {
        result.status = TimelineCheckStatus::NotRun;
        result.reason =
            "the policy names no kit: give policy.kit, a brand's charter of "
            "the library (list_motion_templates kits)";
        return result;
    }
    const MotionKitInfo& kit = *policy.kit;
    const std::vector<std::string> colors = MotionKitColors(kit);
    const std::vector<std::string> fonts = MotionKitFonts(kit);
    std::set<std::string> allowedColors(colors.begin(), colors.end());
    std::set<std::string> allowedFonts;
    for (const std::string& font : fonts) {
        allowedFonts.insert(Lowercase(font));
    }
    Value kitEntry = Value::MakeObject();
    kitEntry.Set("name", Value::MakeString(kit.name));
    if (kit.version > 0) {
        kitEntry.Set("version", Value::MakeInt(kit.version));
    }
    Value colorList = Value::MakeArray();
    for (const std::string& color : colors) {
        colorList.Push(Value::MakeString(color));
    }
    Value fontList = Value::MakeArray();
    for (const std::string& font : fonts) {
        fontList.Push(Value::MakeString(font));
    }
    kitEntry.Set("colors", std::move(colorList));
    kitEntry.Set("fonts", std::move(fontList));
    result.evidence.Set("kit", std::move(kitEntry));

    // A value outside the charter, once per place it is written: a caption
    // style however many cartons use it, a motion clip's node and property.
    Value outside = Value::MakeArray();
    const auto colorOutside = [&](const std::string& key) {
        return !key.empty() && allowedColors.count(key) == 0;
    };
    const auto fontOutside = [&](const std::string& font) {
        return allowedFonts.count(Lowercase(font)) == 0;
    };

    // Caption styles, in the order the sequence lists them, with the
    // cartons the export burns that use each: a visible caption track's
    // clips with a text. A carton without a style is drawn in a new
    // style's defaults (Export.cc), and judged as such, style_id empty.
    std::map<Ulid, std::vector<Ulid>> cartons;
    for (const DocumentTrack& track : document.sequence.tracks) {
        if (track.kind != "caption" || !track.visible) {
            continue;
        }
        for (const DocumentClip& clip : track.clips) {
            // A disabled carton is not burned (ClipEnabled.h).
            if (!clip.caption_text.empty() &&
                ClipIsSeen(document.sequence, clip)) {
                cartons[clip.caption_group_id].push_back(clip.id);
            }
        }
    }
    std::vector<CaptionStyle> styles = document.sequence.caption_styles;
    if (cartons.count(Ulid()) != 0) {
        CaptionStyle unstyled;
        unstyled.id = Ulid();
        styles.push_back(unstyled);
    }
    int64_t stylesRead = 0;
    for (const CaptionStyle& style : styles) {
        const auto used = cartons.find(style.id);
        if (used == cartons.end()) {
            continue;
        }
        ++stylesRead;
        const auto finding = [&](const char* setting,
                                 const std::string& value) {
            Value item = Value::MakeObject();
            item.Set("in", Value::MakeString("caption_style"));
            item.Set("style_id", Value::MakeString(style.id));
            item.Set("setting", Value::MakeString(setting));
            item.Set("value", Value::MakeString(value));
            item.Set("cartons",
                     Value::MakeInt(static_cast<int64_t>(used->second.size())));
            item.Set("first_clip_id", Value::MakeString(used->second.front()));
            outside.Push(std::move(item));
        };
        const std::string family = CaptionFontName(style);
        if (fontOutside(family)) {
            finding("font_family", family);
        }
        const std::pair<const char*, const std::string*> painted[] = {
            {"color", &style.color},
            {"outline_color",
             style.outline_width > 0 ? &style.outline_color : nullptr},
            {"shadow_color",
             style.shadow_offset > 0 ? &style.shadow_color : nullptr},
            {"background_color", style.background_color.empty()
                                     ? nullptr
                                     : &style.background_color},
        };
        for (const auto& [setting, value] : painted) {
            if (value != nullptr && colorOutside(CaptionColorKey(*value))) {
                finding(setting, *value);
            }
        }
    }

    // Motion clips of visible picture tracks.
    int64_t motionRead = 0;
    Value unread = Value::MakeArray();
    for (const DocumentTrack& track : document.sequence.tracks) {
        if (track.kind != "video" || !track.visible) {
            continue;
        }
        for (const DocumentClip& clip : track.clips) {
            if (!IsMotionClip(clip)) {
                continue;
            }
            const DocumentComposition* stored =
                document.FindComposition(clip.composition_id);
            MotionComposition composition;
            MotionError parseError;
            if (stored == nullptr ||
                !ParseMotionComposition(stored->definition, composition,
                                        parseError)) {
                unread.Push(Value::MakeString(
                    clip.id + ": its composition could not be read"));
                continue;
            }
            ++motionRead;
            std::vector<MotionUse> usedFonts;
            std::vector<MotionUse> usedColors;
            std::vector<std::string> notRead;
            MotionPaletteReader(composition, clip.motion_props)
                .Read(usedFonts, usedColors, notRead);
            std::set<std::string> said;
            const auto finding = [&](const MotionUse& use) {
                if (!said.insert(use.node + '\n' + use.property + '\n' +
                                 use.value)
                         .second) {
                    return;
                }
                Value item = Value::MakeObject();
                item.Set("in", Value::MakeString("motion"));
                item.Set("clip_id", Value::MakeString(clip.id));
                item.Set("composition_id",
                         Value::MakeString(clip.composition_id));
                item.Set("node", Value::MakeString(use.node));
                item.Set("property", Value::MakeString(use.property));
                item.Set("value", Value::MakeString(use.value));
                outside.Push(std::move(item));
            };
            for (const MotionUse& use : usedFonts) {
                if (fontOutside(use.value)) {
                    finding(use);
                }
            }
            for (const MotionUse& use : usedColors) {
                if (colorOutside(MotionColorKey(use.value))) {
                    finding(use);
                }
            }
            for (const std::string& note : notRead) {
                unread.Push(Value::MakeString(clip.id + " " + note));
            }
        }
    }
    result.evidence.Set("caption_styles", Value::MakeInt(stylesRead));
    result.evidence.Set("motion_clips", Value::MakeInt(motionRead));
    // Each value outside the charter once, with how many places write it:
    // a film that fills a grid with one off-charter blue names it in five
    // hundred nodes, and the question is one colour.
    std::vector<std::pair<std::string, int64_t>> values;
    for (const Value& item : outside.AsArray()) {
        const Value* found = item.Find("value");
        const std::string value = found != nullptr && found->IsString()
                                      ? found->AsString()
                                      : std::string();
        const auto known = std::find_if(
            values.begin(), values.end(),
            [&](const auto& entry) { return entry.first == value; });
        if (known == values.end()) {
            values.emplace_back(value, 1);
        } else {
            ++known->second;
        }
    }
    Value summary = Value::MakeArray();
    for (const auto& [value, places] : values) {
        Value entry = Value::MakeObject();
        entry.Set("value", Value::MakeString(value));
        entry.Set("places", Value::MakeInt(places));
        summary.Push(std::move(entry));
    }
    result.evidence.Set("outside_values", std::move(summary));
    const int64_t count = static_cast<int64_t>(outside.AsArray().size());
    result.evidence.Set("outside", std::move(outside));
    if (!unread.AsArray().empty()) {
        result.evidence.Set("not_read", std::move(unread));
    }
    if (count > 0) {
        result.status = TimelineCheckStatus::Failed;
        result.reason = std::to_string(values.size()) +
                        " font(s) or colour(s) outside the charter '" +
                        kit.name + "', in " + std::to_string(count) +
                        " place(s): update_caption_style, or the props of "
                        "the motion (set_props), bring them back to it";
    }
    return result;
}

bool SameFraction(const EffectParamValue& left, const EffectParamValue& right) {
    return static_cast<int64_t>(left.num) * right.den ==
           static_cast<int64_t>(right.num) * left.den;
}

// Two clips that frame their picture alike and hold it there. A punch-in,
// a reframe or a moving framing on either side changes the shot, which is
// how an editor breaks a jump without a cutaway (the author's Resolve pass of
// 30 October 2026: seven films of eleven).
bool SameStillFraming(const DocumentClip& left, const DocumentClip& right) {
    for (const DocumentClip* clip : {&left, &right}) {
        for (const ClipAnimatedParameter parameter :
             {ClipAnimatedParameter::FramingScale,
              ClipAnimatedParameter::FramingPositionX,
              ClipAnimatedParameter::FramingPositionY}) {
            if (ClipAnimates(*clip, parameter)) {
                return false;
            }
        }
    }
    const ClipFraming& a = left.framing;
    const ClipFraming& b = right.framing;
    return a.mode == b.mode && SameFraction(a.scale, b.scale) &&
           SameFraction(a.position_x, b.position_x) &&
           SameFraction(a.position_y, b.position_y) &&
           SameFraction(a.crop_left, b.crop_left) &&
           SameFraction(a.crop_right, b.crop_right) &&
           SameFraction(a.crop_top, b.crop_top) &&
           SameFraction(a.crop_bottom, b.crop_bottom);
}

// The picture alone on one frame of the film: its clip, its track and the
// frame of its source it shows.
struct SolePicture {
    Ulid clip_id;
    Ulid track_id;
    int64_t source_frame = 0;
};

// The clip whose picture alone makes this frame of the film, composed as
// the export composes it; empty when a dip, a dissolve or a clip at part
// opacity mixes pictures there, or when nothing is on screen. A motion clip
// is drawn over what lies under it, so the search goes on below it.
bool SolePictureAt(const Document& document, const Timeline& timeline,
                   const std::vector<const DocumentTrack*>& tracks,
                   int64_t frame, SolePicture& picture, std::string& error) {
    picture = SolePicture{};
    const MediaRate rate = document.sequence.frame_rate;
    const RationalTime position{frame * rate.den, rate.num};
    for (const DocumentTrack* track : tracks) {
        const std::vector<ResolvedLayer> layers =
            timeline.ResolveTrackLayers(track->id, position);
        if (layers.empty()) {
            continue;
        }
        const std::optional<ResolvedColorVeil> veil =
            timeline.ResolveTrackColorVeil(track->id, position);
        if ((veil && veil->alpha.num != 0) || layers.size() > 1) {
            return true;
        }
        const DocumentClip* clip =
            document.FindClip(layers.front().frame.clip_id);
        if (clip == nullptr) {
            return true;
        }
        if (IsMotionClip(*clip)) {
            continue;
        }
        EffectParamValue opacity{1, 1};
        if (!ClipOpacityAtFrame(*clip, frame, rate, opacity, error)) {
            return false;
        }
        if (opacity.den > 0 && opacity.num <= 0) {
            continue;
        }
        if (opacity.den > 0 && opacity.num < opacity.den) {
            return true;
        }
        picture.clip_id = clip->id;
        picture.track_id = track->id;
        picture.source_frame = layers.front().frame.source_frame;
        return true;
    }
    return true;
}

bool SolePictureClip(const Document& document, const Timeline& timeline,
                     const std::vector<const DocumentTrack*>& tracks,
                     int64_t frame, Ulid& clipId, std::string& error) {
    SolePicture picture;
    if (!SolePictureAt(document, timeline, tracks, frame, picture, error)) {
        clipId.clear();
        return false;
    }
    clipId = picture.clip_id;
    return true;
}

bool JumpCutsCheck(const Document& document, const TimelinePolicy& policy,
                   std::vector<TimelineJumpCut>& jumps,
                   TimelineCheckResult& result, std::string& error) {
    jumps.clear();
    result = TimelineCheckResult{};
    result.name = "jump_cuts";
    // The cuts review_cuts reviews, so that both name the same junctions.
    std::vector<TimelineJunction> junctions;
    int64_t offGrid = 0;
    if (!ListTimelineJunctions(document, junctions, offGrid, error)) {
        return false;
    }
    const std::vector<const DocumentTrack*> tracks =
        VisibleVideoTracksTopFirst(document);
    try {
        const Timeline timeline(document);
        for (const TimelineJunction& junction : junctions) {
            if (!junction.picture) {
                continue;
            }
            for (const TimelineJunctionCut& cut : junction.cuts) {
                if (cut.track_kind != "video" || cut.continuous ||
                    cut.outgoing_source_id != cut.incoming_source_id) {
                    continue;
                }
                const DocumentClip* outgoing =
                    document.FindClip(cut.outgoing_clip_id);
                const DocumentClip* incoming =
                    document.FindClip(cut.incoming_clip_id);
                if (outgoing == nullptr || incoming == nullptr ||
                    IsMotionClip(*outgoing) ||
                    !SameStillFraming(*outgoing, *incoming)) {
                    continue;
                }
                Ulid before;
                Ulid after;
                if (!SolePictureClip(document, timeline, tracks,
                                     junction.frame - 1, before, error) ||
                    !SolePictureClip(document, timeline, tracks, junction.frame,
                                     after, error)) {
                    return false;
                }
                if (before == outgoing->id && after == incoming->id) {
                    jumps.push_back({junction.frame, incoming->timeline_in,
                                     cut.track_id, outgoing->id, incoming->id,
                                     outgoing->source_id});
                }
            }
        }
    } catch (const std::exception& exception) {
        error = exception.what();
        return false;
    }
    result.evidence.Set("count",
                        Value::MakeInt(static_cast<int64_t>(jumps.size())));
    if (offGrid > 0) {
        result.evidence.Set("off_grid", Value::MakeInt(offGrid));
    }
    if (policy.jump_cuts == JumpCutRule::Allowed) {
        result.status = TimelineCheckStatus::NotRun;
        result.reason =
            "the policy allows jump cuts: they are listed under jump_cuts, "
            "judged by none";
    } else if (!jumps.empty()) {
        result.status = TimelineCheckStatus::Failed;
        result.reason = std::to_string(jumps.size()) +
                        " cut(s) inside one rush show the same framing on "
                        "both sides, with nothing over them";
    }
    return true;
}

// GF1 to GF5 -- docs/roadmap/GARDE-FOUS-2026-11.md.

// A stretch of `frames` sequence frames lasts at least `minimum`, exactly.
bool FramesLastAtLeast(int64_t frames, const MediaRate& rate,
                       const RationalTime& minimum) {
    return static_cast<__int128>(frames) * rate.den * minimum.rate >=
           static_cast<__int128>(minimum.value) * rate.num;
}

// The fewest whole sequence frames that last at least `minimum`.
int64_t MinimumFrames(const MediaRate& rate, const RationalTime& minimum) {
    const __int128 numerator = static_cast<__int128>(minimum.value) * rate.num;
    const __int128 denominator = static_cast<__int128>(minimum.rate) * rate.den;
    return static_cast<int64_t>((numerator + denominator - 1) / denominator);
}

const char* RuleName(FindingRule rule) {
    return rule == FindingRule::Forbidden ? "forbidden" : "allowed";
}

void AddUncheckedSources(const TimelineContentMeasures& content,
                         TimelineCheckResult& result) {
    if (content.unreadable_word_sources.empty()) return;
    Value unchecked = Value::MakeArray();
    for (const auto& [sourceId, reason] : content.unreadable_word_sources) {
        Value item = Value::MakeObject();
        item.Set("source_id", Value::MakeString(sourceId));
        item.Set("reason", Value::MakeString(reason));
        unchecked.Push(std::move(item));
    }
    result.evidence.Set("unchecked_sources", std::move(unchecked));
}

// GF1 to GF3 -- a partial reading can prove a cut but cannot certify that
// none exists, or identify the film's last words.
std::string WordsUnavailable(const TimelineContentMeasures* content,
                             bool requireComplete = true) {
    if (content == nullptr || !content->words_measured) {
        return "the words of the montage were not read: the check needs "
               "the project's transcripts and alignments";
    }
    const bool any =
        std::any_of(content->words.begin(), content->words.end(),
                    [](const TimelineClipWords& clip) { return clip.checked; });
    if (!any) {
        return "no audio clip of the montage has a transcript to check "
               "(transcribe_media, then align_words)";
    }
    if (requireComplete) {
        const auto unchecked = std::count_if(
            content->words.begin(), content->words.end(),
            [](const TimelineClipWords& clip) { return !clip.checked; });
        if (unchecked > 0) {
            return "the words of " + std::to_string(unchecked) +
                   " audible audio clip(s) could not be read: "
                   "the montage's words are incomplete";
        }
    }
    return std::string();
}

TimelineCheckResult CutsInWordsCheck(const TimelinePolicy& policy,
                                     const TimelineContentMeasures* content) {
    TimelineCheckResult result;
    result.name = "cuts_in_words";
    result.evidence.Set("rule",
                        Value::MakeString(RuleName(*policy.cuts_in_words)));
    if (content != nullptr) {
        AddUncheckedSources(*content, result);
    }
    const std::string unavailable = WordsUnavailable(content, false);
    if (!unavailable.empty()) {
        result.status = TimelineCheckStatus::NotRun;
        result.reason = unavailable;
        return result;
    }
    Value cuts = Value::MakeArray();
    int64_t count = 0;
    for (const TimelineClipWords& clip : content->words) {
        if (!clip.checked || clip.words.empty()) continue;
        for (const bool head : {true, false}) {
            if (head ? !clip.head_cut : !clip.tail_cut) continue;
            const TimelineWord& word =
                head ? clip.words.front() : clip.words.back();
            Value item = Value::MakeObject();
            item.Set("clip_id", Value::MakeString(clip.clip_id));
            item.Set("track_id", Value::MakeString(clip.track_id));
            item.Set("edge", Value::MakeString(head ? "head" : "tail"));
            item.Set("frame", Value::MakeInt(head ? clip.timeline_in_frame
                                                  : clip.timeline_end_frame));
            item.Set("word", Value::MakeString(word.text));
            cuts.Push(std::move(item));
            ++count;
        }
    }
    result.evidence.Set("count", Value::MakeInt(count));
    result.evidence.Set("cuts", std::move(cuts));
    if (*policy.cuts_in_words == FindingRule::Allowed) {
        result.status = TimelineCheckStatus::NotRun;
        result.reason =
            "the policy allows cuts into words: they are listed, judged by "
            "none";
    } else if (count > 0) {
        result.status = TimelineCheckStatus::Failed;
        result.reason = std::to_string(count) +
                        " clip edge(s) start or end inside a word whose "
                        "voice the dropped frames carry";
    } else if (const std::string incomplete = WordsUnavailable(content);
               !incomplete.empty()) {
        result.status = TimelineCheckStatus::NotRun;
        result.reason = incomplete;
    }
    return result;
}

// The last word the film lets the listener hear: the sequence frame after
// its end, the word and its clip.
struct LastHeardWord {
    bool found = false;
    int64_t end_frame = 0;
    std::string text;
    Ulid clip_id;
};

bool FindLastHeardWord(const Document& document,
                       const TimelineContentMeasures& content,
                       LastHeardWord& last, std::string& error) try {
    last = LastHeardWord{};
    const MediaRate rate = document.sequence.frame_rate;
    for (const TimelineClipWords& clip : content.words) {
        if (!clip.checked) continue;
        const DocumentClip* documentClip = document.FindClip(clip.clip_id);
        const DocumentSource* source = document.FindSource(clip.source_id);
        if (documentClip == nullptr || source == nullptr ||
            source->rate.num <= 0 || source->rate.den <= 0) {
            continue;
        }
        for (const TimelineWord& word : clip.words) {
            if (!word.voiced) continue;
            // As TimelineWords places a word's start: the clip's in plus the
            // word's offset into its source range, its end held to the clip.
            const int64_t sourceEnd =
                std::min(word.end_frame, clip.source_end_frame);
            const RationalTime wordEnd{sourceEnd * source->rate.den,
                                       source->rate.num};
            const RationalTime offset = UnscaleBySpeed(
                wordEnd.sub(documentClip->source_in), documentClip->speed);
            if (offset.value < 0) continue;
            const RationalTime instant = documentClip->timeline_in.add(offset);
            const __int128 numerator =
                static_cast<__int128>(instant.value) * rate.num;
            const __int128 denominator =
                static_cast<__int128>(instant.rate) * rate.den;
            int64_t frame = static_cast<int64_t>((numerator + denominator - 1) /
                                                 denominator);
            frame = std::min(frame, clip.timeline_end_frame);
            if (!last.found || frame > last.end_frame) {
                last.found = true;
                last.end_frame = frame;
                last.text = word.text;
                last.clip_id = clip.clip_id;
            }
        }
    }
    return true;
} catch (const std::exception& exception) {
    error = exception.what();
    return false;
}

bool EndingAirCheck(const Document& document, const TimelinePolicy& policy,
                    const TimelineContentMeasures* content,
                    TimelineCheckResult& result, std::string& error) {
    result = TimelineCheckResult{};
    result.name = "ending_air";
    const MediaRate rate = document.sequence.frame_rate;
    result.evidence.Set("minimum_frames", Value::MakeInt(MinimumFrames(
                                              rate, *policy.ending_air_min)));
    if (content != nullptr) {
        AddUncheckedSources(*content, result);
    }
    const std::string unavailable = WordsUnavailable(content);
    if (!unavailable.empty()) {
        result.status = TimelineCheckStatus::NotRun;
        result.reason = unavailable;
        return true;
    }
    LastHeardWord last;
    if (!FindLastHeardWord(document, *content, last, error)) return false;
    if (!last.found) {
        result.status = TimelineCheckStatus::NotRun;
        result.reason = "no word of the montage is heard";
        return true;
    }
    int64_t frames = 0;
    if (!FilmFrames(document, frames, error)) return false;
    const int64_t air = std::max<int64_t>(0, frames - last.end_frame);
    result.evidence.Set("air_frames", Value::MakeInt(air));
    Value word = Value::MakeObject();
    word.Set("text", Value::MakeString(last.text));
    word.Set("clip_id", Value::MakeString(last.clip_id));
    word.Set("end_frame", Value::MakeInt(last.end_frame));
    result.evidence.Set("last_word", std::move(word));
    if (!FramesLastAtLeast(air, rate, *policy.ending_air_min)) {
        result.status = TimelineCheckStatus::Failed;
        result.reason =
            "the film ends " + std::to_string(air) +
            " frame(s) after its last word, under the policy's " +
            std::to_string(MinimumFrames(rate, *policy.ending_air_min));
    }
    return true;
}

TimelineCheckResult FinalSpeechCheck(const Document& document,
                                     const TimelinePolicy& policy,
                                     const TimelineContentMeasures* content) {
    TimelineCheckResult result;
    result.name = "final_speech";
    const MediaRate rate = document.sequence.frame_rate;
    result.evidence.Set("minimum_frames", Value::MakeInt(MinimumFrames(
                                              rate, *policy.final_speech_min)));
    if (content != nullptr) {
        AddUncheckedSources(*content, result);
    }
    const std::string unavailable = WordsUnavailable(content);
    if (!unavailable.empty()) {
        result.status = TimelineCheckStatus::NotRun;
        result.reason = unavailable;
        return result;
    }
    const TimelineClipWords* last = nullptr;
    for (const TimelineClipWords& clip : content->words) {
        if (!clip.checked) continue;
        const bool heard =
            std::any_of(clip.words.begin(), clip.words.end(),
                        [](const TimelineWord& word) { return word.voiced; });
        if (!heard) continue;
        if (last == nullptr ||
            clip.timeline_end_frame > last->timeline_end_frame ||
            (clip.timeline_end_frame == last->timeline_end_frame &&
             clip.timeline_in_frame > last->timeline_in_frame)) {
            last = &clip;
        }
    }
    if (last == nullptr) {
        result.status = TimelineCheckStatus::NotRun;
        result.reason = "no word of the montage is heard";
        return result;
    }
    const int64_t frames = last->timeline_end_frame - last->timeline_in_frame;
    std::string text;
    for (const TimelineWord& word : last->words) {
        if (!text.empty()) text += ' ';
        text += word.text;
    }
    Value clip = Value::MakeObject();
    clip.Set("clip_id", Value::MakeString(last->clip_id));
    clip.Set("track_id", Value::MakeString(last->track_id));
    clip.Set("first_frame", Value::MakeInt(last->timeline_in_frame));
    clip.Set("frames", Value::MakeInt(frames));
    clip.Set("text", Value::MakeString(text));
    result.evidence.Set("last_speech", std::move(clip));
    if (!FramesLastAtLeast(frames, rate, *policy.final_speech_min)) {
        result.status = TimelineCheckStatus::Failed;
        result.reason =
            "the last clip that plays a word lasts " + std::to_string(frames) +
            " frame(s), under the policy's " +
            std::to_string(MinimumFrames(rate, *policy.final_speech_min));
    }
    return result;
}

// RT5 -- docs/roadmap/RETOURS-2026-12.md. The film's last sentence, as the
// pitch of its last word and the rush that follows it read it.
TimelineCheckResult SuspendedEndingCheck(
    FindingRule rule, const TimelineContentMeasures* content) {
    TimelineCheckResult result;
    result.name = "suspended_ending";
    result.evidence.Set("rule", Value::MakeString(RuleName(rule)));
    if (content != nullptr) {
        AddUncheckedSources(*content, result);
    }
    const std::string unavailable = WordsUnavailable(content);
    if (!unavailable.empty()) {
        result.status = TimelineCheckStatus::NotRun;
        result.reason = unavailable;
        return result;
    }
    if (!content->sentence_end_measured) {
        result.status = TimelineCheckStatus::NotRun;
        result.reason =
            content->sentence_end_error.empty()
                ? "the end of the film's last word was not measured"
                : "the end of the film's last word was not measured: " +
                      content->sentence_end_error;
        return result;
    }
    const SentenceEndMeasure& measure = content->sentence_end;
    result.evidence.Set("sentence_end", SentenceEndValue(measure));
    result.evidence.Set("thresholds",
                        SentenceEndThresholdsValue(SentenceEndThresholds{}));
    if (rule == FindingRule::Allowed) {
        result.status = TimelineCheckStatus::NotRun;
        result.reason =
            "the policy allows a film to end in mid-sentence: the measure is "
            "listed, judged by none";
    } else if (measure.verdict == SentenceEndVerdict::Suspended) {
        result.status = TimelineCheckStatus::Failed;
        result.reason = "the film's last word \"" + measure.word.text +
                        "\" ends a sentence the measures read as going on: " +
                        measure.finding;
    } else if (measure.verdict == SentenceEndVerdict::Unknown) {
        result.status = TimelineCheckStatus::NotRun;
        result.reason =
            "the measures do not settle whether the film's last sentence "
            "ends -- listen to it (review_cuts lists it): " +
            measure.finding;
    }
    return result;
}

Value ShotValue(const TimelineVisibleShot& shot) {
    Value item = Value::MakeObject();
    item.Set("clip_id", Value::MakeString(shot.clip_id));
    item.Set("track_id", Value::MakeString(shot.track_id));
    item.Set("source_id", Value::MakeString(shot.source_id));
    item.Set("first_frame", Value::MakeInt(shot.first_frame));
    item.Set("frames", Value::MakeInt(shot.end_frame - shot.first_frame));
    item.Set("cutaway", Value::MakeBool(!shot.linked));
    return item;
}

bool ShortShotsCheck(const Document& document, const TimelinePolicy& policy,
                     TimelineCheckResult& result, std::string& error) {
    result = TimelineCheckResult{};
    result.name = "short_shots";
    const MediaRate rate = document.sequence.frame_rate;
    result.evidence.Set("minimum_frames",
                        Value::MakeInt(MinimumFrames(rate, *policy.shot_min)));
    std::vector<TimelineVisibleShot> shots;
    if (!ListVisibleShots(document, shots, error)) return false;
    Value found = Value::MakeArray();
    int64_t count = 0;
    for (const TimelineVisibleShot& shot : shots) {
        if (FramesLastAtLeast(shot.end_frame - shot.first_frame, rate,
                              *policy.shot_min)) {
            continue;
        }
        found.Push(ShotValue(shot));
        ++count;
    }
    result.evidence.Set("count", Value::MakeInt(count));
    result.evidence.Set("shots", std::move(found));
    if (count > 0) {
        result.status = TimelineCheckStatus::Failed;
        result.reason = std::to_string(count) +
                        " picture(s) stay on screen for fewer frames than "
                        "the policy's " +
                        std::to_string(MinimumFrames(rate, *policy.shot_min));
    }
    return true;
}

bool RepeatedShotsCheck(const Document& document, const TimelinePolicy& policy,
                        const TimelineContentMeasures* content,
                        TimelineCheckResult& result, std::string& error) {
    result = TimelineCheckResult{};
    result.name = "repeated_shots";
    result.evidence.Set("rule",
                        Value::MakeString(RuleName(*policy.repeated_shots)));
    const bool printed = content != nullptr && content->shots_measured &&
                         content->prints.size() == content->shots.size();
    std::vector<TimelineVisibleShot> listed;
    if (!printed && !ListVisibleShots(document, listed, error)) return false;
    const std::vector<TimelineVisibleShot>& shots =
        printed ? content->shots : listed;
    if (printed) {
        result.evidence.Set("printer", Value::MakeString(content->printer));
        result.evidence.Set("look_alike_distance",
                            Value::MakeDouble(kLookAlikeShotDistance));
    }
    Value pairs = Value::MakeArray();
    int64_t count = 0;
    for (size_t first = 0; first < shots.size(); ++first) {
        for (size_t second = first + 1; second < shots.size(); ++second) {
            const TimelineVisibleShot& a = shots[first];
            const TimelineVisibleShot& b = shots[second];
            // One clip seen again after a cutaway is the interview coming
            // back, and two shots with their own sound are the interview's
            // own takes: what repeats is a cutaway.
            if (a.clip_id == b.clip_id || (a.linked && b.linked)) continue;
            const double distance =
                printed ? ShotPrintDistance(content->prints[first],
                                            content->prints[second])
                        : -1.0;
            const bool sameRush = a.source_id == b.source_id;
            const bool lookAlike =
                distance >= 0.0 && distance < kLookAlikeShotDistance;
            if (!sameRush && !lookAlike) continue;
            Value item = Value::MakeObject();
            item.Set("reason",
                     Value::MakeString(sameRush ? "same_rush" : "look_alike"));
            if (distance >= 0.0) {
                item.Set("distance",
                         Value::MakeDouble(std::round(distance * 1000) / 1000));
            }
            item.Set("first", ShotValue(a));
            item.Set("second", ShotValue(b));
            pairs.Push(std::move(item));
            ++count;
        }
    }
    result.evidence.Set("count", Value::MakeInt(count));
    result.evidence.Set("pairs", std::move(pairs));
    // Each cutaway with the other shot it looks most like, under the
    // threshold or not: what a near miss is, and what the threshold was
    // measured from.
    if (printed) {
        Value nearest = Value::MakeArray();
        for (size_t index = 0; index < shots.size(); ++index) {
            if (shots[index].linked) continue;
            double best = -1.0;
            size_t other = index;
            for (size_t candidate = 0; candidate < shots.size(); ++candidate) {
                if (shots[candidate].clip_id == shots[index].clip_id) continue;
                const double distance = ShotPrintDistance(
                    content->prints[index], content->prints[candidate]);
                if (distance >= 0.0 && (best < 0.0 || distance < best)) {
                    best = distance;
                    other = candidate;
                }
            }
            if (best < 0.0) continue;
            Value item = Value::MakeObject();
            item.Set("clip_id", Value::MakeString(shots[index].clip_id));
            item.Set("first_frame", Value::MakeInt(shots[index].first_frame));
            item.Set("nearest_clip_id",
                     Value::MakeString(shots[other].clip_id));
            item.Set("nearest_first_frame",
                     Value::MakeInt(shots[other].first_frame));
            item.Set("distance",
                     Value::MakeDouble(std::round(best * 1000) / 1000));
            nearest.Push(std::move(item));
        }
        result.evidence.Set("nearest", std::move(nearest));
    }
    const std::string unprinted =
        printed ? std::string()
                : (content != nullptr && !content->shots_error.empty()
                       ? content->shots_error
                       : std::string("the shots' pictures were not printed"));
    if (!unprinted.empty()) {
        result.evidence.Set("not_printed", Value::MakeString(unprinted));
    }
    if (*policy.repeated_shots == FindingRule::Allowed) {
        result.status = TimelineCheckStatus::NotRun;
        result.reason =
            "the policy allows repeated shots: they are listed, judged by "
            "none";
    } else if (count > 0) {
        result.status = TimelineCheckStatus::Failed;
        result.reason = std::to_string(count) +
                        " pair(s) of shots, one of them a cutaway, show the "
                        "same rush or the same picture";
    } else if (!unprinted.empty()) {
        // No rush is used twice, and whether two rushes look alike could
        // not be read: not a pass.
        result.status = TimelineCheckStatus::NotRun;
        result.reason =
            "no cutaway reuses a rush; look-alike rushes were "
            "not compared: " +
            unprinted;
    }
    return true;
}

// GF8 -- whether a media's pixels carry an alpha channel, by the pixel
// format the probe read: a PNG or a ProRes 4444 graphic is composited
// with it, so its rectangle does not hide what lies under it.
bool MediaHasAlpha(const Document& document, const DocumentClip& clip) {
    const LibraryMedia* media = document.FindLibraryMedia(clip.source_id);
    if (media == nullptr || media->pixel_format.empty()) return false;
    const AVPixelFormat format = av_get_pix_fmt(media->pixel_format.c_str());
    const AVPixFmtDescriptor* descriptor = av_pix_fmt_desc_get(format);
    return descriptor != nullptr &&
           (descriptor->flags & AV_PIX_FMT_FLAG_ALPHA) != 0;
}

// GF8 -- a stretch of the film where part of the frame is bare, under
// `clip_id`: the lowest picture on screen there, outside whose rectangle
// the composite's black shows.
struct BareStretch {
    Ulid clip_id;
    Ulid track_id;
    int64_t first_frame = 0;
    int64_t end_frame = 0;
    // The deepest band left wholly bare along each edge, in sequence pixels
    // (zero when the bare part does not run the whole edge).
    int64_t left = 0;
    int64_t top = 0;
    int64_t right = 0;
    int64_t bottom = 0;
    // The box around every bare pixel of the stretch.
    int64_t box_left = 0;
    int64_t box_top = 0;
    int64_t box_right = 0;
    int64_t box_bottom = 0;
    // The clip's pixels are not all drawn: a mask (PA8) or an alpha channel.
    bool masked = false;
    bool alpha = false;
};

struct DrawnRect {
    int64_t left = 0;
    int64_t top = 0;
    int64_t right = 0;
    int64_t bottom = 0;
};

// What the union of `rects` leaves bare of a `width` x `height` frame: the
// bare box, and the bands wholly bare along each edge. Exact on the grid
// the rectangles' own edges cut the frame into. False when nothing is bare.
bool BareRegion(const std::vector<DrawnRect>& rects, int64_t width,
                int64_t height, BareStretch& region) {
    std::vector<int64_t> xs = {0, width};
    std::vector<int64_t> ys = {0, height};
    for (const DrawnRect& rect : rects) {
        xs.push_back(std::clamp<int64_t>(rect.left, 0, width));
        xs.push_back(std::clamp<int64_t>(rect.right, 0, width));
        ys.push_back(std::clamp<int64_t>(rect.top, 0, height));
        ys.push_back(std::clamp<int64_t>(rect.bottom, 0, height));
    }
    for (std::vector<int64_t>* axis : {&xs, &ys}) {
        std::sort(axis->begin(), axis->end());
        axis->erase(std::unique(axis->begin(), axis->end()), axis->end());
    }
    const size_t columns = xs.size() - 1;
    const size_t rows = ys.size() - 1;
    std::vector<bool> bare(columns * rows, false);
    bool any = false;
    region.box_left = width;
    region.box_top = height;
    region.box_right = 0;
    region.box_bottom = 0;
    for (size_t column = 0; column < columns; ++column) {
        for (size_t row = 0; row < rows; ++row) {
            const int64_t x = xs[column];
            const int64_t y = ys[row];
            const bool covered = std::any_of(
                rects.begin(), rects.end(), [&](const DrawnRect& rect) {
                    return rect.left <= x && x < rect.right && rect.top <= y &&
                           y < rect.bottom;
                });
            if (covered) continue;
            bare[column * rows + row] = true;
            any = true;
            region.box_left = std::min(region.box_left, x);
            region.box_top = std::min(region.box_top, y);
            region.box_right = std::max(region.box_right, xs[column + 1]);
            region.box_bottom = std::max(region.box_bottom, ys[row + 1]);
        }
    }
    if (!any) return false;
    const auto columnBare = [&](size_t column) {
        for (size_t row = 0; row < rows; ++row)
            if (!bare[column * rows + row]) return false;
        return true;
    };
    const auto rowBare = [&](size_t row) {
        for (size_t column = 0; column < columns; ++column)
            if (!bare[column * rows + row]) return false;
        return true;
    };
    region.left = region.right = region.top = region.bottom = 0;
    for (size_t column = 0; column < columns && columnBare(column); ++column)
        region.left = xs[column + 1];
    for (size_t column = columns; column > 0 && columnBare(column - 1);
         --column)
        region.right = width - xs[column - 1];
    for (size_t row = 0; row < rows && rowBare(row); ++row)
        region.top = ys[row + 1];
    for (size_t row = rows; row > 0 && rowBare(row - 1); --row)
        region.bottom = height - ys[row - 1];
    return true;
}

// GF8 -- docs/roadmap/GARDE-FOUS-2026-11.md. Every frame is read, each
// clip's framing sampled at it, so an animated reframe that drifts past
// the picture's reach is caught at the frames it does. A frame is bare
// when a picture is on screen and the union of the rectangles drawn
// opaque leaves part of the frame to the composite's black.
//
// What hides what lies under its rectangle: a media clip without an alpha
// channel or a mask, at full opacity, or one of the clips of a dissolve
// (together they draw at full strength). A motion clip hides nothing and
// is not a picture here (its composition may be transparent anywhere); a
// clip at part opacity outside a dissolve is a fade: it hides nothing and
// is not judged itself, the tracks under it are. A graphic with alpha or a
// masked clip hides nothing either, but is a picture on screen. A colour
// dip veils the clip's rectangle only (Renderer.mm), so it changes no
// rectangle. The bare part is named under the lowest picture on screen:
// the black lies outside its rectangle, and what is drawn over it may only
// shrink that. A frame where a clip cannot be measured is not judged.
bool UncoveredEdgesCheck(const Document& document, const TimelinePolicy& policy,
                         TimelineCheckResult& result, std::string& error) {
    result = TimelineCheckResult{};
    result.name = "uncovered_edges";
    result.evidence.Set("rule",
                        Value::MakeString(RuleName(*policy.uncovered_edges)));
    int64_t frames = 0;
    if (!FilmFrames(document, frames, error)) return false;
    const MediaRate rate = document.sequence.frame_rate;
    const int64_t width = document.sequence.width;
    const int64_t height = document.sequence.height;
    const std::vector<const DocumentTrack*> tracks =
        VisibleVideoTracksTopFirst(document);
    std::vector<BareStretch> stretches;
    std::set<Ulid> unmeasured;
    std::string unmeasuredReason;
    int64_t unmeasuredFrames = 0;
    try {
        const Timeline timeline(document);
        for (int64_t frame = 0; frame < frames; ++frame) {
            const RationalTime position{frame * rate.den, rate.num};
            std::vector<DrawnRect> opaque;
            const DocumentClip* lowest = nullptr;
            const DocumentTrack* lowestTrack = nullptr;
            bool undecided = false;
            for (const DocumentTrack* track : tracks) {
                const std::vector<ResolvedLayer> layers =
                    timeline.ResolveTrackLayers(track->id, position);
                const bool dissolve = layers.size() > 1;
                for (const ResolvedLayer& layer : layers) {
                    const DocumentClip* clip =
                        document.FindClip(layer.frame.clip_id);
                    if (clip == nullptr || IsMotionClip(*clip)) continue;
                    EffectParamValue opacity{1, 1};
                    if (!ClipOpacityAtFrame(*clip, frame, rate, opacity,
                                            error)) {
                        return false;
                    }
                    if (opacity.den <= 0 || opacity.num <= 0) continue;
                    const bool full = opacity.num >= opacity.den;
                    if (!full && !dissolve) continue;
                    ClipSampledParameters sampled;
                    sampled.framing = clip->framing;
                    const int64_t local =
                        frame - clip->timeline_in.to_frames(rate.num, rate.den);
                    std::string reason;
                    int64_t sourceWidth = 0;
                    int64_t sourceHeight = 0;
                    ClipFramingGeometry geometry;
                    if ((ClipHasAnimation(*clip) &&
                         !SampleClipParameters(*clip, local, rate, sampled,
                                               reason)) ||
                        !ClipDisplayedSize(document, *clip, sourceWidth,
                                           sourceHeight, reason) ||
                        !ResolveClipFraming(sampled.framing, sourceWidth,
                                            sourceHeight, width, height,
                                            geometry, reason)) {
                        if (unmeasured.insert(clip->id).second &&
                            unmeasuredReason.empty())
                            unmeasuredReason = reason;
                        undecided = true;
                        break;
                    }
                    lowest = clip;
                    lowestTrack = track;
                    if (ClipHasMask(*clip) || MediaHasAlpha(document, *clip))
                        continue;
                    opaque.push_back({geometry.x, geometry.y,
                                      geometry.x + geometry.width,
                                      geometry.y + geometry.height});
                }
                if (undecided) break;
            }
            if (undecided) {
                ++unmeasuredFrames;
                continue;
            }
            if (lowest == nullptr) continue;
            BareStretch region;
            if (!BareRegion(opaque, width, height, region)) continue;
            if (stretches.empty() || stretches.back().clip_id != lowest->id ||
                stretches.back().end_frame != frame) {
                BareStretch stretch = region;
                stretch.clip_id = lowest->id;
                stretch.track_id = lowestTrack->id;
                stretch.first_frame = frame;
                stretch.masked = ClipHasMask(*lowest);
                stretch.alpha = MediaHasAlpha(document, *lowest);
                stretches.push_back(stretch);
            }
            BareStretch& stretch = stretches.back();
            stretch.end_frame = frame + 1;
            stretch.left = std::max(stretch.left, region.left);
            stretch.top = std::max(stretch.top, region.top);
            stretch.right = std::max(stretch.right, region.right);
            stretch.bottom = std::max(stretch.bottom, region.bottom);
            stretch.box_left = std::min(stretch.box_left, region.box_left);
            stretch.box_top = std::min(stretch.box_top, region.box_top);
            stretch.box_right = std::max(stretch.box_right, region.box_right);
            stretch.box_bottom =
                std::max(stretch.box_bottom, region.box_bottom);
        }
    } catch (const std::exception& exception) {
        error = exception.what();
        return false;
    }
    Value found = Value::MakeArray();
    int64_t bareFrames = 0;
    std::set<Ulid> clips;
    for (const BareStretch& stretch : stretches) {
        Value item = Value::MakeObject();
        item.Set("clip_id", Value::MakeString(stretch.clip_id));
        item.Set("track_id", Value::MakeString(stretch.track_id));
        item.Set("first_frame", Value::MakeInt(stretch.first_frame));
        item.Set("frames",
                 Value::MakeInt(stretch.end_frame - stretch.first_frame));
        Value edges = Value::MakeObject();
        edges.Set("left", Value::MakeInt(stretch.left));
        edges.Set("top", Value::MakeInt(stretch.top));
        edges.Set("right", Value::MakeInt(stretch.right));
        edges.Set("bottom", Value::MakeInt(stretch.bottom));
        item.Set("uncovered", std::move(edges));
        Value box = Value::MakeObject();
        box.Set("x", Value::MakeInt(stretch.box_left));
        box.Set("y", Value::MakeInt(stretch.box_top));
        box.Set("width", Value::MakeInt(stretch.box_right - stretch.box_left));
        box.Set("height", Value::MakeInt(stretch.box_bottom - stretch.box_top));
        item.Set("bare_box", std::move(box));
        if (stretch.masked) item.Set("masked", Value::MakeBool(true));
        if (stretch.alpha) item.Set("alpha", Value::MakeBool(true));
        found.Push(std::move(item));
        bareFrames += stretch.end_frame - stretch.first_frame;
        clips.insert(stretch.clip_id);
    }
    result.evidence.Set("frames", Value::MakeInt(bareFrames));
    result.evidence.Set("stretches", std::move(found));
    if (!unmeasured.empty()) {
        Value names = Value::MakeArray();
        for (const Ulid& id : unmeasured) names.Push(Value::MakeString(id));
        result.evidence.Set("not_measured", std::move(names));
        result.evidence.Set("unmeasured_frames",
                            Value::MakeInt(unmeasuredFrames));
    }
    if (*policy.uncovered_edges == FindingRule::Allowed) {
        result.reason =
            "the policy allows bare edges: they are listed, judged by none";
    } else if (bareFrames > 0) {
        result.status = TimelineCheckStatus::Failed;
        result.reason =
            std::to_string(bareFrames) +
            " frame(s) leave part of the frame bare, under " +
            std::to_string(clips.size()) +
            " clip(s), the lowest picture on screen: its framing "
            "(set_clip_framing: fill, a position within the picture's "
            "reach), its mask, or a picture under it covers them";
    } else if (unmeasuredFrames > 0) {
        // Nothing bare among the frames read, and the others could not be
        // judged: not a pass.
        result.status = TimelineCheckStatus::NotRun;
        result.reason = std::to_string(unmeasuredFrames) +
                        " frame(s) could not be judged, a clip on them "
                        "unmeasured: " +
                        unmeasuredReason;
    }
    return true;
}

}  // namespace

// RT2 -- docs/roadmap/RETOURS-2026-12.md. The cutaway checks (see
// PolicyReadsShotQuality in the header): their policy keys, their echo in
// the report and their verdicts, kept together.
namespace {

bool IsCutawayPolicyKey(const std::string& key) {
    return key == "cutaway_min" || key == "unsteady_cutaways" ||
           key == "opening_cutaway";
}

bool ParseCutawayPolicy(const Value& value, TimelinePolicy& policy,
                        std::string& error) {
    if (const Value* field = value.Find("cutaway_min")) {
        RationalTime time;
        if (!ReadPolicyTime(*field, "cutaway_min", time, error)) return false;
        if (time.value == 0) {
            error = "'policy.cutaway_min' must be longer than zero";
            return false;
        }
        policy.cutaway_min = time;
    }
    for (const char* key : {"unsteady_cutaways", "opening_cutaway"}) {
        const Value* rule = value.Find(key);
        if (rule == nullptr) continue;
        FindingRule parsed = FindingRule::Allowed;
        if (rule->IsString() && rule->AsString() == "forbidden") {
            parsed = FindingRule::Forbidden;
        } else if (!(rule->IsString() && rule->AsString() == "allowed")) {
            error = std::string("'policy.") + key +
                    "' must be \"forbidden\" or \"allowed\"";
            return false;
        }
        if (std::string(key) == "unsteady_cutaways") {
            policy.unsteady_cutaways = parsed;
        } else {
            policy.opening_cutaway = parsed;
        }
    }
    // A policy that asks for one of them is not the default one.
    if (value.Find("name") == nullptr &&
        (policy.cutaway_min || policy.unsteady_cutaways ||
         policy.opening_cutaway))
        policy.name = "custom";
    return true;
}

void SerializeCutawayPolicy(const TimelinePolicy& policy, Value& out) {
    if (policy.cutaway_min)
        out.Set("cutaway_min", TimeValue(*policy.cutaway_min));
    if (policy.unsteady_cutaways)
        out.Set("unsteady_cutaways",
                Value::MakeString(RuleName(*policy.unsteady_cutaways)));
    if (policy.opening_cutaway)
        out.Set("opening_cutaway",
                Value::MakeString(RuleName(*policy.opening_cutaway)));
}

TimelineCheckResult ShortCutawaysCheck(
    const Document& document, const TimelinePolicy& policy,
    const std::vector<TimelineVisibleShot>& shots) {
    TimelineCheckResult result;
    result.name = "short_cutaways";
    const MediaRate rate = document.sequence.frame_rate;
    const int64_t minimum = MinimumFrames(rate, *policy.cutaway_min);
    result.evidence.Set("minimum_frames", Value::MakeInt(minimum));
    Value found = Value::MakeArray();
    int64_t cutaways = 0;
    int64_t count = 0;
    for (const TimelineVisibleShot& shot : shots) {
        if (shot.linked) continue;
        ++cutaways;
        if (FramesLastAtLeast(shot.end_frame - shot.first_frame, rate,
                              *policy.cutaway_min))
            continue;
        found.Push(ShotValue(shot));
        ++count;
    }
    result.evidence.Set("cutaways", Value::MakeInt(cutaways));
    result.evidence.Set("count", Value::MakeInt(count));
    result.evidence.Set("shots", std::move(found));
    if (count > 0) {
        result.status = TimelineCheckStatus::Failed;
        result.reason = std::to_string(count) + " cutaway(s) of " +
                        std::to_string(cutaways) +
                        " stay on screen for fewer frames than the "
                        "policy's " +
                        std::to_string(minimum);
    }
    return result;
}

TimelineCheckResult OpeningCutawayCheck(
    const TimelinePolicy& policy,
    const std::vector<TimelineVisibleShot>& shots) {
    TimelineCheckResult result;
    result.name = "opening_cutaway";
    result.evidence.Set("rule",
                        Value::MakeString(RuleName(*policy.opening_cutaway)));
    // A film of motion clips alone opens on no rush, and so on no cutaway.
    if (shots.empty()) return result;
    const TimelineVisibleShot& first = shots.front();
    result.evidence.Set("first_shot", ShotValue(first));
    if (first.linked) return result;
    if (*policy.opening_cutaway == FindingRule::Allowed) {
        result.status = TimelineCheckStatus::NotRun;
        result.reason =
            "the policy allows a film to open on a cutaway: the first shot "
            "is listed, judged by none";
        return result;
    }
    result.status = TimelineCheckStatus::Failed;
    result.reason = "the film opens on a cutaway (clip '" + first.clip_id +
                    "'), not on a picture played with its own sound";
    return result;
}

// The source frames a stretch of a shot shows, from the lowest to the
// highest: read back through the timeline at its two ends, so that speed
// and freezes are the export's.
struct CutawaySourceStretch {
    int64_t first = 0;
    int64_t last = 0;
};

bool CutawayStretch(const Document& document, const Timeline& timeline,
                    const std::vector<const DocumentTrack*>& tracks,
                    int64_t firstFrame, int64_t lastFrame,
                    CutawaySourceStretch& stretch, std::string& error) {
    SolePicture start;
    SolePicture end;
    if (!SolePictureAt(document, timeline, tracks, firstFrame, start, error) ||
        !SolePictureAt(document, timeline, tracks, lastFrame, end, error))
        return false;
    stretch.first = std::min(start.source_frame, end.source_frame);
    stretch.last = std::max(start.source_frame, end.source_frame);
    return true;
}

Value SourceRangeValue(const Ulid& mediaId, const RationalTime& in,
                       const RationalTime& end) {
    Value range = Value::MakeObject();
    range.Set("media_id", Value::MakeString(mediaId));
    range.Set("source_in", TimeValue(in));
    range.Set("duration", TimeValue(end.sub(in)));
    return range;
}

bool UnsteadyCutawaysCheck(const Document& document,
                           const TimelinePolicy& policy,
                           const TimelineContentMeasures* content,
                           const std::vector<TimelineVisibleShot>& shots,
                           TimelineCheckResult& result, std::string& error) {
    result = TimelineCheckResult{};
    result.name = "unsteady_cutaways";
    const StableWindowSettings settings;
    result.evidence.Set("rule",
                        Value::MakeString(RuleName(*policy.unsteady_cutaways)));
    result.evidence.Set("edge", TimeValue(kCutawayEdge));
    Value limits = Value::MakeObject();
    limits.Set("max_speed", Value::MakeInt(settings.maximum_speed));
    limits.Set("max_zoom_per_mille",
               Value::MakeInt(settings.maximum_zoom_per_mille));
    limits.Set("min_sharpness_percent",
               Value::MakeInt(settings.minimum_sharpness_percent));
    limits.Set("min_duration_ms",
               Value::MakeInt(settings.minimum_duration_milliseconds));
    result.evidence.Set("stable_window_limits", std::move(limits));
    if (content == nullptr || !content->shot_quality_read) {
        result.status = TimelineCheckStatus::NotRun;
        result.reason = "the shot quality caches were not read";
        return true;
    }
    const MediaRate rate = document.sequence.frame_rate;
    const int64_t edgeFrames =
        std::max<int64_t>(1, MinimumFrames(rate, kCutawayEdge));
    const std::vector<const DocumentTrack*> tracks =
        VisibleVideoTracksTopFirst(document);
    // Each source's windows once, or why there are none to read.
    std::map<Ulid, std::vector<StableWindow>> windows;
    std::map<Ulid, std::string> unusable;
    const auto windowsOf =
        [&](const Ulid& sourceId) -> const std::vector<StableWindow>* {
        if (const auto known = windows.find(sourceId); known != windows.end())
            return &known->second;
        if (unusable.count(sourceId) != 0) return nullptr;
        const auto report = content->shot_quality.find(sourceId);
        if (report == content->shot_quality.end()) {
            const auto missing = content->shot_quality_missing.find(sourceId);
            unusable[sourceId] = missing != content->shot_quality_missing.end()
                                     ? missing->second
                                     : "no shot quality analysis";
            return nullptr;
        }
        const LibraryMedia* media = document.FindLibraryMedia(sourceId);
        int32_t width = 0;
        int32_t height = 0;
        std::string detail;
        std::vector<StableWindow> found;
        if (media == nullptr || !DisplayDimensions(*media, width, height)) {
            unusable[sourceId] = "the media has no displayable video";
            return nullptr;
        }
        if (!ListStableWindows(report->second, media->rate, width, height,
                               settings, found, detail)) {
            unusable[sourceId] = detail;
            return nullptr;
        }
        return &(windows[sourceId] = std::move(found));
    };
    Value judged = Value::MakeArray();
    Value toAnalyze = Value::MakeArray();
    int64_t unsteady = 0;
    int64_t unmeasured = 0;
    try {
        const Timeline timeline(document);
        for (const TimelineVisibleShot& shot : shots) {
            if (shot.linked) continue;
            const DocumentSource* source = document.FindSource(shot.source_id);
            if (source == nullptr || source->rate.num <= 0 ||
                source->rate.den <= 0)
                continue;
            const auto at = [&](int64_t frame) {
                return RationalTime{frame * source->rate.den, source->rate.num};
            };
            CutawaySourceStretch whole;
            CutawaySourceStretch entry;
            CutawaySourceStretch exit;
            const int64_t last = shot.end_frame - 1;
            if (!CutawayStretch(document, timeline, tracks, shot.first_frame,
                                last, whole, error) ||
                !CutawayStretch(
                    document, timeline, tracks, shot.first_frame,
                    std::min(shot.first_frame + edgeFrames, shot.end_frame) - 1,
                    entry, error) ||
                !CutawayStretch(
                    document, timeline, tracks,
                    std::max(shot.end_frame - edgeFrames, shot.first_frame),
                    last, exit, error))
                return false;
            std::string why;
            const auto judge = [&](const CutawaySourceStretch& stretch) {
                // One source frame held: nothing in it moves.
                if (stretch.first == stretch.last) return std::string("held");
                const std::vector<StableWindow>* found =
                    windowsOf(shot.source_id);
                if (found == nullptr) {
                    why = unusable[shot.source_id];
                    return std::string("unmeasured");
                }
                const RationalTime in = at(stretch.first);
                const RationalTime end = at(stretch.last + 1);
                const ShotQualityReport& report =
                    content->shot_quality.at(shot.source_id);
                const ShotQualitySpan span = ShotQualityGridSpan(
                    in, end, report.samples_per_second,
                    ShotQualityLastSample(report, source->duration));
                if (!ShotQualityCovers(report, span.first, span.end)) {
                    why = "outside what the analysis of ranges measured";
                    return std::string("unmeasured");
                }
                for (const StableWindow& window : *found) {
                    if (window.start <= in && end <= window.end)
                        return std::string("steady");
                }
                return std::string("unsteady");
            };
            const std::string entryVerdict = judge(entry);
            const std::string exitVerdict = judge(exit);
            const RationalTime wholeIn = at(whole.first);
            const RationalTime wholeEnd = at(whole.last + 1);
            Value item = ShotValue(shot);
            item.Set("source_in", TimeValue(wholeIn));
            item.Set("source_duration", TimeValue(wholeEnd.sub(wholeIn)));
            item.Set("entry", Value::MakeString(entryVerdict));
            item.Set("exit", Value::MakeString(exitVerdict));
            if (entryVerdict == "unsteady" || exitVerdict == "unsteady") {
                ++unsteady;
                // The window closest to the shot, to slip it into: the one
                // the source range overlaps most, else the nearest.
                const std::vector<StableWindow>* found =
                    windowsOf(shot.source_id);
                const StableWindow* best = nullptr;
                RationalTime bestScore;
                bool bestOverlaps = false;
                static const std::vector<StableWindow> kNone;
                for (const StableWindow& window :
                     found != nullptr ? *found : kNone) {
                    const RationalTime lo =
                        window.start < wholeIn ? wholeIn : window.start;
                    const RationalTime hi =
                        wholeEnd < window.end ? wholeEnd : window.end;
                    const bool overlaps = lo < hi;
                    const RationalTime score = overlaps ? hi.sub(lo)
                                               : window.end <= wholeIn
                                                   ? wholeIn.sub(window.end)
                                                   : window.start.sub(wholeEnd);
                    if (best == nullptr || (overlaps && !bestOverlaps) ||
                        (overlaps == bestOverlaps &&
                         (overlaps ? bestScore < score : score < bestScore))) {
                        best = &window;
                        bestScore = score;
                        bestOverlaps = overlaps;
                    }
                }
                if (best != nullptr) {
                    item.Set("nearest_window",
                             SourceRangeValue(shot.source_id, best->start,
                                              best->end));
                }
            }
            if (entryVerdict == "unmeasured" || exitVerdict == "unmeasured") {
                ++unmeasured;
                item.Set("unmeasured_reason", Value::MakeString(why));
                toAnalyze.Push(
                    SourceRangeValue(shot.source_id, wholeIn, wholeEnd));
            }
            judged.Push(std::move(item));
        }
    } catch (const std::exception& exception) {
        error = exception.what();
        return false;
    }
    result.evidence.Set("count", Value::MakeInt(unsteady));
    result.evidence.Set("unmeasured", Value::MakeInt(unmeasured));
    result.evidence.Set("cutaways", std::move(judged));
    result.evidence.Set("to_analyze", std::move(toAnalyze));
    const std::string measureHint =
        std::to_string(unmeasured) +
        " cutaway(s) not measured: run analyze_shot_quality with the "
        "ranges under to_analyze, or with this timeline's timeline_id";
    if (*policy.unsteady_cutaways == FindingRule::Allowed) {
        result.status = TimelineCheckStatus::NotRun;
        result.reason =
            "the policy allows unsteady cutaways: they are listed, judged by "
            "none";
    } else if (unsteady > 0) {
        result.status = TimelineCheckStatus::Failed;
        result.reason = std::to_string(unsteady) +
                        " cutaway(s) come in or go out outside a stable "
                        "window" +
                        (unmeasured > 0 ? "; " + measureHint : std::string());
    } else if (unmeasured > 0) {
        result.status = TimelineCheckStatus::NotRun;
        result.reason = measureHint;
    }
    return true;
}

// Every cutaway check the policy names, on one listing of the shots.
bool AddCutawayChecks(const Document& document, const TimelinePolicy& policy,
                      const TimelineContentMeasures* content,
                      TimelineCheckReport& report, std::string& error) {
    if (!policy.cutaway_min && !policy.unsteady_cutaways &&
        !policy.opening_cutaway)
        return true;
    std::vector<TimelineVisibleShot> shots;
    if (!ListVisibleShots(document, shots, error)) return false;
    if (policy.cutaway_min)
        report.checks.push_back(ShortCutawaysCheck(document, policy, shots));
    if (policy.unsteady_cutaways) {
        TimelineCheckResult unsteady;
        if (!UnsteadyCutawaysCheck(document, policy, content, shots, unsteady,
                                   error))
            return false;
        report.checks.push_back(std::move(unsteady));
    }
    if (policy.opening_cutaway)
        report.checks.push_back(OpeningCutawayCheck(policy, shots));
    return true;
}

}  // namespace

bool ParseTimelinePolicy(const Value& value, TimelinePolicy& policy,
                         std::string& error) {
    policy = TimelinePolicy{};
    error.clear();
    if (!value.IsObject()) {
        error = "'policy' must be a JSON object";
        return false;
    }
    static const std::vector<std::string> kKeys = {"name",
                                                   "duration_min",
                                                   "duration_max",
                                                   "final_black",
                                                   "final_window",
                                                   "minimum_contrast",
                                                   "kit",
                                                   "jump_cuts",
                                                   "loudness_target",
                                                   "true_peak_max",
                                                   "aspect_ratio",
                                                   "cuts_in_words",
                                                   "ending_air_min",
                                                   "final_speech_min",
                                                   "suspended_ending",
                                                   "shot_min",
                                                   "repeated_shots",
                                                   "uncovered_edges"};
    for (const auto& entry : value.AsObject()) {
        if (std::find(kKeys.begin(), kKeys.end(), entry.first) == kKeys.end() &&
            !IsCutawayPolicyKey(entry.first)) {
            error = "'policy' has unknown key '" + entry.first + "'";
            return false;
        }
    }
    bool named = false;
    if (const Value* name = value.Find("name")) {
        if (!name->IsString() || name->AsString().empty() ||
            name->AsString().size() > 64) {
            error = "'policy.name' must be a string of 1 to 64 bytes";
            return false;
        }
        policy.name = name->AsString();
        named = true;
    }
    for (const char* key : {"duration_min", "duration_max", "final_window"}) {
        const Value* field = value.Find(key);
        if (field == nullptr) {
            continue;
        }
        RationalTime time;
        if (!ReadPolicyTime(*field, key, time, error)) {
            return false;
        }
        if (std::string(key) == "duration_min") {
            policy.duration_min = time;
        } else if (std::string(key) == "duration_max") {
            policy.duration_max = time;
        } else {
            policy.final_window = time;
        }
    }
    if (policy.duration_min && policy.duration_max &&
        *policy.duration_min > *policy.duration_max) {
        error = "'policy.duration_min' is longer than 'policy.duration_max'";
        return false;
    }
    if (policy.final_window && policy.final_window->value == 0) {
        error = "'policy.final_window' must be longer than zero";
        return false;
    }
    if (const Value* rule = value.Find("final_black")) {
        if (rule->IsString() && rule->AsString() == "forbidden") {
            policy.final_black = FinalBlackRule::Forbidden;
        } else if (rule->IsString() && rule->AsString() == "allowed") {
            policy.final_black = FinalBlackRule::Allowed;
        } else {
            error = "'policy.final_black' must be \"forbidden\" or \"allowed\"";
            return false;
        }
    }
    if (const Value* rule = value.Find("jump_cuts")) {
        if (rule->IsString() && rule->AsString() == "forbidden") {
            policy.jump_cuts = JumpCutRule::Forbidden;
        } else if (rule->IsString() && rule->AsString() == "allowed") {
            policy.jump_cuts = JumpCutRule::Allowed;
        } else {
            error = "'policy.jump_cuts' must be \"forbidden\" or \"allowed\"";
            return false;
        }
    }
    // GF1, GF5, GF8 -- a check named is listed; "forbidden" judges it.
    for (const char* key :
         {"cuts_in_words", "repeated_shots", "uncovered_edges"}) {
        const Value* rule = value.Find(key);
        if (rule == nullptr) continue;
        FindingRule parsed = FindingRule::Allowed;
        if (rule->IsString() && rule->AsString() == "forbidden") {
            parsed = FindingRule::Forbidden;
        } else if (!(rule->IsString() && rule->AsString() == "allowed")) {
            error = std::string("'policy.") + key +
                    "' must be \"forbidden\" or \"allowed\"";
            return false;
        }
        if (std::string(key) == "cuts_in_words") {
            policy.cuts_in_words = parsed;
        } else if (std::string(key) == "repeated_shots") {
            policy.repeated_shots = parsed;
        } else {
            policy.uncovered_edges = parsed;
        }
    }
    // GF2 to GF4 -- minimums: a time longer than zero.
    for (const char* key : {"ending_air_min", "final_speech_min", "shot_min"}) {
        const Value* field = value.Find(key);
        if (field == nullptr) continue;
        RationalTime time;
        if (!ReadPolicyTime(*field, key, time, error)) return false;
        if (time.value == 0) {
            error =
                std::string("'policy.") + key + "' must be longer than zero";
            return false;
        }
        if (std::string(key) == "ending_air_min") {
            policy.ending_air_min = time;
        } else if (std::string(key) == "final_speech_min") {
            policy.final_speech_min = time;
        } else {
            policy.shot_min = time;
        }
    }
    // RT5 -- the film's last sentence: "forbidden" judges it.
    if (const Value* rule = value.Find("suspended_ending")) {
        if (rule->IsString() && rule->AsString() == "forbidden") {
            policy.suspended_ending = FindingRule::Forbidden;
        } else if (rule->IsString() && rule->AsString() == "allowed") {
            policy.suspended_ending = FindingRule::Allowed;
        } else {
            error =
                "'policy.suspended_ending' must be \"forbidden\" or "
                "\"allowed\"";
            return false;
        }
    }
    if (const Value* contrast = value.Find("minimum_contrast")) {
        const Value* num =
            contrast->IsObject() ? contrast->Find("num") : nullptr;
        const Value* den =
            contrast->IsObject() ? contrast->Find("den") : nullptr;
        int64_t numValue = 0;
        int64_t denValue = 0;
        if (num == nullptr || den == nullptr ||
            contrast->AsObject().size() != 2 || !num->IsNumber() ||
            !den->IsNumber() || !num->AsInt64(numValue) ||
            !den->AsInt64(denValue)) {
            error = "'policy.minimum_contrast' must be {\"num\",\"den\"}";
            return false;
        }
        // The bounds of check_caption_legibility: a WCAG ratio lies
        // between 1 and 21.
        if (denValue <= 0 || denValue > 1000 || numValue < denValue ||
            numValue > 21 * denValue) {
            error = "'policy.minimum_contrast' must lie between 1 and 21";
            return false;
        }
        policy.minimum_contrast_num = static_cast<int32_t>(numValue);
        policy.minimum_contrast_den = static_cast<int32_t>(denValue);
    }
    if (const Value* kit = value.Find("kit")) {
        if (!kit->IsString() || !IsMotionPieceName(kit->AsString())) {
            error =
                "'policy.kit' must be the name of a charter of the library: "
                "letters, digits, '-' and '_'";
            return false;
        }
        policy.kit_name = kit->AsString();
    }
    // PA2 -- whole LUFS and whole dBTP: the meter reads to a tenth, and a
    // target is a round number in every delivery specification.
    if (const Value* target = value.Find("loudness_target")) {
        int64_t lufs = 0;
        if (!target->IsNumber() || !target->AsInt64(lufs) || lufs < -40 ||
            lufs > -5) {
            error =
                "'policy.loudness_target' must be a whole number of "
                "LUFS from -40 to -5";
            return false;
        }
        policy.loudness_target_lufs = static_cast<int32_t>(lufs);
    }
    if (const Value* peak = value.Find("true_peak_max")) {
        int64_t dbtp = 0;
        if (!peak->IsNumber() || !peak->AsInt64(dbtp) || dbtp < -20 ||
            dbtp > 0) {
            error =
                "'policy.true_peak_max' must be a whole number of dBTP "
                "from -20 to 0";
            return false;
        }
        if (!policy.loudness_target_lufs) {
            error =
                "'policy.true_peak_max' is judged with the loudness: "
                "set 'policy.loudness_target' too";
            return false;
        }
        policy.true_peak_max_dbtp = static_cast<int32_t>(dbtp);
    }
    // PA11 -- the shape a delivery asks for.
    if (const Value* aspect = value.Find("aspect_ratio")) {
        int64_t width = 0;
        int64_t height = 0;
        std::string detail;
        if (!aspect->IsString() ||
            !generation::ParseAspectRatio(aspect->AsString(), width, height,
                                          detail)) {
            error =
                "'policy.aspect_ratio' must be two whole numbers, as "
                "\"9:16\"";
            return false;
        }
        policy.aspect_ratio = aspect->AsString();
    }
    // RT2 -- docs/roadmap/RETOURS-2026-12.md.
    if (!ParseCutawayPolicy(value, policy, error)) return false;
    if (!named && PolicyChangesDefault(policy)) {
        policy.name = "custom";
    }
    return true;
}

bool PolicyReadsWords(const TimelinePolicy& policy) {
    return policy.cuts_in_words || policy.ending_air_min ||
           policy.final_speech_min || policy.suspended_ending;
}

bool PolicyReadsSentenceEnd(const TimelinePolicy& policy) {
    return policy.suspended_ending.has_value();
}

bool PolicyReadsShots(const TimelinePolicy& policy) {
    return policy.repeated_shots.has_value();
}

// RT2 -- docs/roadmap/RETOURS-2026-12.md.
bool PolicyReadsShotQuality(const TimelinePolicy& policy) {
    return policy.unsteady_cutaways.has_value();
}

void ReadTimelineShotQuality(const Document& document,
                             const TimelineShotQualityReader& read,
                             TimelineContentMeasures& measures) {
    measures.shot_quality.clear();
    measures.shot_quality_missing.clear();
    for (const DocumentTrack& track : document.sequence.tracks) {
        if (track.kind != "video") continue;
        for (const DocumentClip& clip : track.clips) {
            if (IsMotionClip(clip) || clip.source_id.empty() ||
                measures.shot_quality.count(clip.source_id) != 0 ||
                measures.shot_quality_missing.count(clip.source_id) != 0)
                continue;
            ShotQualityReport report;
            const ShotQualityCacheRead cache = read(clip.source_id, report);
            if (cache.state == ShotQualityCacheState::Loaded) {
                measures.shot_quality.emplace(clip.source_id,
                                              std::move(report));
            } else {
                measures.shot_quality_missing[clip.source_id] =
                    cache.state == ShotQualityCacheState::Absent
                        ? "no shot quality analysis"
                        : "the shot quality cache cannot be read by this "
                          "build: " +
                              cache.detail;
            }
        }
    }
    measures.shot_quality_read = true;
}

bool ListVisibleShots(const Document& document,
                      std::vector<TimelineVisibleShot>& shots,
                      std::string& error) {
    shots.clear();
    int64_t frames = 0;
    if (!FilmFrames(document, frames, error)) return false;
    // A clip is an interview's when its link group holds a sound: a
    // picture played with its own voice.
    std::set<Ulid> voicedGroups;
    for (const DocumentTrack& track : document.sequence.tracks) {
        if (track.kind != "audio") continue;
        for (const DocumentClip& clip : track.clips) {
            if (!clip.link_group_id.empty())
                voicedGroups.insert(clip.link_group_id);
        }
    }
    const std::vector<const DocumentTrack*> tracks =
        VisibleVideoTracksTopFirst(document);
    try {
        const Timeline timeline(document);
        for (int64_t frame = 0; frame < frames; ++frame) {
            SolePicture picture;
            if (!SolePictureAt(document, timeline, tracks, frame, picture,
                               error)) {
                return false;
            }
            if (picture.clip_id.empty()) continue;
            if (!shots.empty() && shots.back().clip_id == picture.clip_id &&
                shots.back().end_frame == frame) {
                shots.back().end_frame = frame + 1;
                continue;
            }
            const DocumentClip* clip = document.FindClip(picture.clip_id);
            TimelineVisibleShot shot;
            shot.clip_id = picture.clip_id;
            shot.track_id = picture.track_id;
            shot.source_id = clip != nullptr ? clip->source_id : Ulid();
            shot.first_frame = frame;
            shot.end_frame = frame + 1;
            shot.linked = clip != nullptr && !clip->link_group_id.empty() &&
                          voicedGroups.count(clip->link_group_id) > 0;
            shots.push_back(std::move(shot));
        }
        // The frame each shot is printed from: its middle, read back
        // through the timeline so that speed and framing are the export's.
        for (TimelineVisibleShot& shot : shots) {
            const int64_t middle =
                shot.first_frame + (shot.end_frame - shot.first_frame) / 2;
            SolePicture picture;
            if (!SolePictureAt(document, timeline, tracks, middle, picture,
                               error)) {
                return false;
            }
            const DocumentSource* source = document.FindSource(shot.source_id);
            if (source == nullptr || source->rate.num <= 0 ||
                source->rate.den <= 0) {
                continue;
            }
            shot.middle_source_time = RationalTime{
                picture.source_frame * source->rate.den, source->rate.num};
        }
    } catch (const std::exception& exception) {
        error = exception.what();
        return false;
    }
    return true;
}

bool MeasureTimelineShots(const Document& document,
                          const ShotFrameRenderer& render,
                          TimelineContentMeasures& measures,
                          std::string& error) {
    measures.shots_measured = false;
    measures.shots_error.clear();
    measures.printer.clear();
    measures.prints.clear();
    if (!ListVisibleShots(document, measures.shots, error)) return false;
    const ShotPrinter printer = CurrentShotPrinter();
    if (printer == nullptr) {
        measures.shots_error =
            "this process has no shot printer (Vision's feature print, on "
            "macOS): the shots' pictures could not be compared";
        return true;
    }
    for (const TimelineVisibleShot& shot : measures.shots) {
        std::string encoded;
        std::string detail;
        if (!render(shot, encoded, detail)) {
            measures.shots_error = "the frame of clip '" + shot.clip_id +
                                   "' could not be rendered: " + detail;
            measures.prints.clear();
            return true;
        }
        std::vector<float> print;
        std::string name;
        if (!printer(encoded, print, name, detail)) {
            measures.shots_error = "the shot of clip '" + shot.clip_id +
                                   "' was not printed: " + detail;
            measures.prints.clear();
            return true;
        }
        measures.printer = name;
        measures.prints.push_back(std::move(print));
    }
    measures.shots_measured = true;
    return true;
}

void MeasureTimelineMotionWeights(const Document& document,
                                  const std::filesystem::path& mediaDirectory,
                                  TimelineContentMeasures& measures) {
    measures.motion_weights_measured = false;
    measures.motion_weights.clear();
    measures.motion_weights_error.clear();
    std::vector<const DocumentClip*> clips;
    for (const DocumentTrack& track : document.sequence.tracks) {
        if (track.kind != "video" || !track.visible) {
            continue;
        }
        for (const DocumentClip& clip : track.clips) {
            if (IsMotionClip(clip) && clip.enabled) {
                clips.push_back(&clip);
            }
        }
    }
    if (clips.empty()) {
        measures.motion_weights_measured = true;
        return;
    }
    const MotionFrameRenderer render = CurrentMotionFrameRenderer();
    if (render == nullptr) {
        measures.motion_weights_error =
            std::string(
                "this process has no motion renderer (Core Text) to "
                "draw the motion clips' texts with: ") +
            kMotionRendererHolder;
        return;
    }
    const MediaRate rate = document.sequence.frame_rate;
    std::string unread;
    const auto note = [&](const std::string& text) {
        unread += (unread.empty() ? "" : "; ") + text;
    };
    for (const DocumentClip* clip : clips) {
        const DocumentComposition* stored =
            document.FindComposition(clip->composition_id);
        MotionComposition composition;
        MotionFrameRequest request;
        MotionError error;
        if (stored == nullptr) {
            note(clip->id + ": its composition is not in the project");
            continue;
        }
        if (!ParseDocumentComposition(*stored, composition, error) ||
            !MotionReachFor(document, stored->id, request.reach, error)) {
            note(clip->id + ": " + error.code + ": " + error.message);
            continue;
        }
        // Each frame itself, never its shutter's instants: the same texts.
        composition.motion_blur_samples = 0;
        request.composition = &composition;
        request.props = clip->motion_props;
        request.media_directory = mediaDirectory.string();
        request.raster = false;
        std::set<int64_t> frames;
        try {
            const int64_t count = static_cast<int64_t>(
                (static_cast<__int128>(clip->duration.value) * rate.num) /
                (static_cast<__int128>(clip->duration.rate) * rate.den));
            for (const int64_t frame :
                 MotionClipFrames(composition, clip->source_in, count, rate)) {
                frames.insert(frame);
            }
        } catch (const std::exception& exception) {
            note(clip->id + ": " + exception.what());
            continue;
        }
        std::vector<MotionWeightSubstitution> found;
        for (const int64_t frame : frames) {
            request.frame = frame;
            MotionFrameImage image;
            if (!render(request, image, error)) {
                note(clip->id + ", composition frame " + std::to_string(frame) +
                     ": " + error.code + ": " + error.message);
                break;
            }
            CollectMotionWeightSubstitutions(image.evaluated, found);
        }
        for (MotionWeightSubstitution& text : found) {
            measures.motion_weights.push_back(
                {clip->id, stored->id, std::move(text)});
        }
    }
    measures.motion_weights_measured = true;
    measures.motion_weights_error = unread;
}

void MeasureTimelineCaptions(const Document& document,
                             const std::filesystem::path& projectDirectory,
                             const std::string& ffmpegPath,
                             TimelineContentMeasures& measures,
                             const TimelineFramesFollow& follow) {
    measures.legibility.clear();
    measures.legibility_error.clear();
    std::string error;
    measures.legibility_measured =
        CheckCaptionLegibilityOnTimeline(document, projectDirectory, ffmpegPath,
                                         measures.legibility, error, follow);
    if (!measures.legibility_measured) {
        measures.legibility.clear();
        measures.legibility_error =
            error.empty() ? "the cartons could not be measured on the timeline"
                          : error;
    }
}

bool TimelineCheckReport::Passed() const {
    return std::none_of(checks.begin(), checks.end(),
                        [](const TimelineCheckResult& check) {
                            return check.status == TimelineCheckStatus::Failed;
                        });
}

bool TimelineCheckReport::Complete() const {
    if (checks.empty()) return false;
    return std::none_of(
        checks.begin(), checks.end(), [&](const TimelineCheckResult& check) {
            if (check.status != TimelineCheckStatus::NotRun) return false;
            if (check.name == "duration")
                return policy.duration_min || policy.duration_max;
            if (check.name == "charter")
                return policy.kit.has_value() || !policy.kit_name.empty();
            if (check.name == "jump_cuts")
                return policy.jump_cuts == JumpCutRule::Forbidden;
            if (check.name == "final_black")
                return policy.final_black == FinalBlackRule::Forbidden;
            if (check.name == "cuts_in_words")
                return policy.cuts_in_words == FindingRule::Forbidden;
            if (check.name == "suspended_ending")
                return policy.suspended_ending == FindingRule::Forbidden;
            if (check.name == "repeated_shots")
                return policy.repeated_shots == FindingRule::Forbidden;
            if (check.name == "uncovered_edges")
                return policy.uncovered_edges == FindingRule::Forbidden;
            // RT2 -- docs/roadmap/RETOURS-2026-12.md.
            if (check.name == "unsteady_cutaways")
                return policy.unsteady_cutaways == FindingRule::Forbidden;
            if (check.name == "opening_cutaway")
                return policy.opening_cutaway == FindingRule::Forbidden;
            return true;
        });
}

bool FinalWindowFrames(const DocumentSequence& sequence,
                       const TimelinePolicy& policy, int64_t& frames,
                       std::string& error) {
    const MediaRate rate = sequence.frame_rate;
    if (rate.num <= 0 || rate.den <= 0) {
        error = "invalid sequence frame rate";
        return false;
    }
    if (!policy.final_window) {
        // One second, rounded up to whole frames.
        frames = (static_cast<int64_t>(rate.num) + rate.den - 1) / rate.den;
        return true;
    }
    const __int128 numerator =
        static_cast<__int128>(policy.final_window->value) * rate.num;
    const __int128 denominator =
        static_cast<__int128>(policy.final_window->rate) * rate.den;
    if (numerator % denominator != 0) {
        error =
            "'policy.final_window' must be a whole number of sequence frames";
        return false;
    }
    frames = static_cast<int64_t>(numerator / denominator);
    return true;
}

bool ClassifyEndingFrames(const Document& document, int64_t first,
                          int64_t count, std::vector<EndingFrame>& frames,
                          std::string& error) {
    std::vector<EndingState> states;
    if (!ClassifyEnding(document, first, count, states, error)) {
        return false;
    }
    frames.clear();
    for (const EndingState& state : states) {
        frames.push_back(state.kind);
    }
    return true;
}

bool CheckTimeline(const Document& document, const TimelinePolicy& policy,
                   const TimelineFileMeasures* file,
                   TimelineCheckReport& report, std::string& error,
                   const TimelineContentMeasures* content) {
    report = TimelineCheckReport{};
    error.clear();
    report.policy = policy;
    report.timeline_id = document.sequence.id;
    report.file_measured = file != nullptr;
    TimelineStats stats;
    if (!CalculateTimelineStats(document, stats, error)) {
        return false;
    }
    report.duration = stats.duration;
    try {
        report.checks.push_back(LinksCheck(document));
    } catch (const std::exception& exception) {
        error = exception.what();
        return false;
    }
    report.checks.push_back(SyncCheck(stats));
    report.checks.push_back(DurationCheck(policy, stats.duration));
    if (file != nullptr) {
        TimelineCheckResult delivery;
        delivery.name = "delivery_format";
        delivery.evidence = DeliveryFormatJson(file->delivery);
        if (!file->delivery.measured) {
            delivery.status = TimelineCheckStatus::NotRun;
            delivery.reason =
                "the delivered streams and presentation times "
                "were not measured";
        } else if (!file->delivery.Conforms()) {
            delivery.status = TimelineCheckStatus::Failed;
            delivery.reason =
                "the delivered file does not match the "
                "timeline's format, timing or required audio";
        }
        report.checks.push_back(std::move(delivery));
    }
    TimelineCheckResult finalBlack;
    if (!FinalBlackCheck(document, policy, file, finalBlack, error)) {
        return false;
    }
    report.checks.push_back(std::move(finalBlack));
    report.checks.push_back(CaptionContrastCheck(policy, file, content));
    if (!policy.kit_name.empty() &&
        (!policy.kit || policy.kit->name != policy.kit_name)) {
        error = "the policy names kit '" + policy.kit_name +
                "' and it was not looked up in the library";
        return false;
    }
    report.checks.push_back(CharterCheck(document, policy));
    TimelineCheckResult jumpCuts;
    if (!JumpCutsCheck(document, policy, report.jump_cuts, jumpCuts, error)) {
        return false;
    }
    report.checks.push_back(std::move(jumpCuts));
    // PA2, PA11 -- listed only when the policy asks: a report whose policy
    // names neither keeps the seven checks it always had.
    if (policy.loudness_target_lufs)
        report.checks.push_back(LoudnessCheck(policy, file));
    if (!policy.aspect_ratio.empty())
        report.checks.push_back(FormatCheck(document, policy));
    // GF1 to GF5 -- listed only when the policy names them too.
    if (policy.cuts_in_words)
        report.checks.push_back(CutsInWordsCheck(policy, content));
    if (policy.ending_air_min) {
        TimelineCheckResult ending;
        if (!EndingAirCheck(document, policy, content, ending, error))
            return false;
        report.checks.push_back(std::move(ending));
    }
    if (policy.final_speech_min)
        report.checks.push_back(FinalSpeechCheck(document, policy, content));
    if (policy.suspended_ending)
        report.checks.push_back(
            SuspendedEndingCheck(*policy.suspended_ending, content));
    if (policy.shot_min) {
        TimelineCheckResult shortShots;
        if (!ShortShotsCheck(document, policy, shortShots, error)) return false;
        report.checks.push_back(std::move(shortShots));
    }
    if (policy.repeated_shots) {
        TimelineCheckResult repeated;
        if (!RepeatedShotsCheck(document, policy, content, repeated, error))
            return false;
        report.checks.push_back(std::move(repeated));
    }
    if (policy.uncovered_edges) {
        TimelineCheckResult bare;
        if (!UncoveredEdgesCheck(document, policy, bare, error)) return false;
        report.checks.push_back(std::move(bare));
    }
    // RT2 -- docs/roadmap/RETOURS-2026-12.md. Listed only when named too.
    if (!AddCutawayChecks(document, policy, content, report, error))
        return false;
    // DEC36 -- what the agent's report must name, read from the document.
    // Out of lot (29 October 2026) -- and the clips taken out of the film
    // by set_clip_enabled: a generated shot that is disabled plays no
    // generated picture, and is listed as disabled instead.
    for (const DocumentTrack& track : document.sequence.tracks) {
        for (const DocumentClip& clip : track.clips) {
            if (!clip.enabled) {
                report.disabled.push_back(
                    {clip.id, track.id, clip.timeline_in, clip.duration});
                continue;
            }
            if (!ClipPlaysGeneratedMedia(document, clip)) {
                continue;
            }
            report.generated.push_back(
                {clip.id, track.id, clip.source_id, clip.timeline_in,
                 clip.duration,
                 document.FindLibraryMedia(clip.source_id)->generation});
        }
    }
    // MW8 -- listed as measured, judged by none; a film with motion clips
    // whose texts were not measured says so.
    if (content != nullptr && content->motion_weights_measured) {
        report.motion_weights_measured = true;
        report.motion_weights = content->motion_weights;
        report.motion_weights_error = content->motion_weights_error;
    } else {
        const bool motion = std::any_of(
            document.sequence.tracks.begin(), document.sequence.tracks.end(),
            [](const DocumentTrack& track) {
                return track.kind == "video" && track.visible &&
                       std::any_of(track.clips.begin(), track.clips.end(),
                                   [](const DocumentClip& clip) {
                                       return IsMotionClip(clip) &&
                                              clip.enabled;
                                   });
            });
        if (motion) {
            report.motion_weights_error =
                content != nullptr && !content->motion_weights_error.empty()
                    ? content->motion_weights_error
                    : "the motion clips' texts were not measured by this "
                      "caller";
        }
    }
    return true;
}

bool GreyFrameIsBlack(const uint8_t* pixels, size_t count) {
    if (count == 0) {
        return false;
    }
    // blackdetect's pixel_black_th (0.10 of full scale) and
    // picture_black_ratio_th (0.98).
    size_t black = 0;
    for (size_t index = 0; index < count; ++index) {
        if (pixels[index] <= 25) {
            ++black;
        }
    }
    return black * 50 >= count * 49;
}

bool MeasureDeliveredFile(const Document& document,
                          const TimelinePolicy& policy, const std::string& path,
                          const std::string& ffmpegPath,
                          TimelineFileMeasures& measures, std::string& error,
                          const std::filesystem::path& projectDirectory) {
    measures = TimelineFileMeasures{};
    error.clear();
    std::error_code filesystemError;
    if (!std::filesystem::is_regular_file(path, filesystemError)) {
        error = "exported file does not exist: " + path;
        return false;
    }
    if (!InspectDeliveryFormat(document, projectDirectory, path,
                               measures.delivery, error))
        return false;
    int64_t window = 0;
    if (!FinalWindowFrames(document.sequence, policy, window, error)) {
        return false;
    }
    const MediaRate rate = document.sequence.frame_rate;
    const int32_t width = document.sequence.width;
    const int32_t height = document.sequence.height;
    if (width <= 0 || height <= 0) {
        error = "invalid sequence format";
        return false;
    }
    // Small and grey, as verify_export reads a file: the ratio of black
    // pixels survives an area average.
    const int32_t thumbnailWidth = 160;
    const int32_t thumbnailHeight = std::max<int32_t>(
        2, static_cast<int32_t>(
               (static_cast<int64_t>(thumbnailWidth) * height / width) &
               ~int64_t{1}));
    const size_t frameBytes = static_cast<size_t>(thumbnailWidth) *
                              static_cast<size_t>(thumbnailHeight);
    // Whole seconds before the end, one more than the window holds: the
    // seek only has to start early enough, the frames kept are counted back
    // from the last one the file decodes.
    const int64_t seconds = (window * rate.den + rate.num - 1) / rate.num + 1;
    std::deque<bool> tail;
    if (!ReadFfmpegRawFrames(
            {ffmpegPath,
             "-hide_banner",
             "-loglevel",
             "error",
             "-nostdin",
             "-sseof",
             "-" + std::to_string(seconds),
             "-i",
             path,
             "-map",
             "0:v:0",
             "-an",
             "-sn",
             "-fps_mode",
             "passthrough",
             "-vf",
             "scale=" + std::to_string(thumbnailWidth) + ':' +
                 std::to_string(thumbnailHeight) + ":flags=area,format=gray",
             "-f",
             "rawvideo",
             "-pix_fmt",
             "gray",
             "pipe:1"},
            frameBytes,
            [&](const uint8_t* pixels) {
                tail.push_back(GreyFrameIsBlack(pixels, frameBytes));
                if (static_cast<int64_t>(tail.size()) > window) {
                    tail.pop_front();
                }
            },
            error)) {
        return false;
    }
    measures.final_frames_black.assign(tail.begin(), tail.end());
    // The cartons are located by the caption renderer; a process without
    // one leaves this check unrun, not the others.
    std::string legibilityError;
    if (!CheckCaptionLegibility(document, path, ffmpegPath, measures.legibility,
                                legibilityError)) {
        measures.legibility.clear();
        measures.legibility_error = legibilityError.empty()
                                        ? "the cartons could not be measured"
                                        : legibilityError;
    }
    // PA2 -- one more decode of the sound, paid only by a policy that
    // judges it.
    if (policy.loudness_target_lufs) {
        FileLoudness loudness;
        std::string loudnessError;
        if (MeasureFileLoudness(path, ffmpegPath, loudness, loudnessError)) {
            measures.loudness_measured = true;
            measures.integrated_lufs = loudness.integrated_lufs;
            measures.true_peak_dbfs = loudness.true_peak_dbfs;
        } else {
            measures.loudness_error = loudnessError;
        }
    }
    return true;
}

std::string SerializeTimelineCheck(const TimelineCheckReport& report) {
    Value root = Value::MakeObject();
    Value policy = Value::MakeObject();
    policy.Set("name", Value::MakeString(report.policy.name));
    if (report.policy.duration_min) {
        policy.Set("duration_min", TimeValue(*report.policy.duration_min));
    }
    if (report.policy.duration_max) {
        policy.Set("duration_max", TimeValue(*report.policy.duration_max));
    }
    policy.Set(
        "final_black",
        Value::MakeString(report.policy.final_black == FinalBlackRule::Forbidden
                              ? "forbidden"
                              : "allowed"));
    policy.Set("jump_cuts", Value::MakeString(report.policy.jump_cuts ==
                                                      JumpCutRule::Forbidden
                                                  ? "forbidden"
                                                  : "allowed"));
    if (report.policy.final_window) {
        policy.Set("final_window", TimeValue(*report.policy.final_window));
    }
    policy.Set("minimum_contrast",
               FractionValue(report.policy.minimum_contrast_num,
                             report.policy.minimum_contrast_den));
    if (!report.policy.kit_name.empty()) {
        policy.Set("kit", Value::MakeString(report.policy.kit_name));
    }
    if (report.policy.loudness_target_lufs) {
        policy.Set("loudness_target",
                   Value::MakeInt(*report.policy.loudness_target_lufs));
        policy.Set("true_peak_max",
                   Value::MakeInt(report.policy.true_peak_max_dbtp));
    }
    if (!report.policy.aspect_ratio.empty()) {
        policy.Set("aspect_ratio",
                   Value::MakeString(report.policy.aspect_ratio));
    }
    if (report.policy.cuts_in_words) {
        policy.Set("cuts_in_words",
                   Value::MakeString(RuleName(*report.policy.cuts_in_words)));
    }
    if (report.policy.ending_air_min) {
        policy.Set("ending_air_min", TimeValue(*report.policy.ending_air_min));
    }
    if (report.policy.final_speech_min) {
        policy.Set("final_speech_min",
                   TimeValue(*report.policy.final_speech_min));
    }
    if (report.policy.suspended_ending) {
        policy.Set(
            "suspended_ending",
            Value::MakeString(RuleName(*report.policy.suspended_ending)));
    }
    if (report.policy.shot_min) {
        policy.Set("shot_min", TimeValue(*report.policy.shot_min));
    }
    if (report.policy.repeated_shots) {
        policy.Set("repeated_shots",
                   Value::MakeString(RuleName(*report.policy.repeated_shots)));
    }
    if (report.policy.uncovered_edges) {
        policy.Set("uncovered_edges",
                   Value::MakeString(RuleName(*report.policy.uncovered_edges)));
    }
    // RT2 -- docs/roadmap/RETOURS-2026-12.md.
    SerializeCutawayPolicy(report.policy, policy);
    root.Set("policy", std::move(policy));
    root.Set("timeline_id", Value::MakeString(report.timeline_id));
    root.Set("duration", TimeValue(report.duration));
    root.Set("file_measured", Value::MakeBool(report.file_measured));
    root.Set("passed", Value::MakeBool(report.Passed()));
    Value failed = Value::MakeArray();
    Value notRun = Value::MakeArray();
    Value checks = Value::MakeArray();
    for (const TimelineCheckResult& check : report.checks) {
        if (check.status == TimelineCheckStatus::Failed) {
            failed.Push(Value::MakeString(check.name));
        }
        if (check.status == TimelineCheckStatus::NotRun) {
            notRun.Push(Value::MakeString(check.name));
        }
        Value entry = Value::MakeObject();
        entry.Set("name", Value::MakeString(check.name));
        entry.Set("status", Value::MakeString(StatusName(check.status)));
        if (!check.reason.empty()) {
            entry.Set("reason", Value::MakeString(check.reason));
        }
        for (const auto& [key, value] : check.evidence.AsObject()) {
            entry.Set(key, value);
        }
        checks.Push(std::move(entry));
    }
    root.Set("failed", std::move(failed));
    root.Set("not_run", std::move(notRun));
    root.Set("checks", std::move(checks));
    root.Set("complete", Value::MakeBool(report.Complete()));
    root.Set("verdict", Value::MakeString(!report.Passed()    ? "failed"
                                          : report.Complete() ? "passed"
                                                              : "incomplete"));
    // DEC36 -- always present, an empty list when nothing was generated, so
    // that "no generated shot" is a reading and not an absence.
    Value generated = Value::MakeArray();
    for (const TimelineGeneratedClip& clip : report.generated) {
        Value entry = Value::MakeObject();
        entry.Set("clip_id", Value::MakeString(clip.clip_id));
        entry.Set("track_id", Value::MakeString(clip.track_id));
        entry.Set("media_id", Value::MakeString(clip.media_id));
        entry.Set("timeline_in", TimeValue(clip.timeline_in));
        entry.Set("duration", TimeValue(clip.duration));
        entry.Set("service", Value::MakeString(clip.generation.service));
        entry.Set("model", Value::MakeString(clip.generation.model));
        entry.Set("kind", Value::MakeString(clip.generation.kind));
        entry.Set("created_at", Value::MakeString(clip.generation.created_at));
        generated.Push(std::move(entry));
    }
    root.Set("generated", std::move(generated));
    // Out of lot -- always present too: "nothing disabled" is a reading.
    Value disabled = Value::MakeArray();
    for (const TimelineDisabledClip& clip : report.disabled) {
        Value entry = Value::MakeObject();
        entry.Set("clip_id", Value::MakeString(clip.clip_id));
        entry.Set("track_id", Value::MakeString(clip.track_id));
        entry.Set("timeline_in", TimeValue(clip.timeline_in));
        entry.Set("duration", TimeValue(clip.duration));
        disabled.Push(std::move(entry));
    }
    root.Set("disabled", std::move(disabled));
    // Always present too, whatever the policy: "no jump cut" is a reading.
    Value jumpCuts = Value::MakeArray();
    for (const TimelineJumpCut& jump : report.jump_cuts) {
        Value entry = Value::MakeObject();
        entry.Set("frame", Value::MakeInt(jump.frame));
        entry.Set("timeline_in", TimeValue(jump.timeline_in));
        entry.Set("track_id", Value::MakeString(jump.track_id));
        entry.Set("outgoing_clip_id", Value::MakeString(jump.outgoing_clip_id));
        entry.Set("incoming_clip_id", Value::MakeString(jump.incoming_clip_id));
        entry.Set("source_id", Value::MakeString(jump.source_id));
        jumpCuts.Push(std::move(entry));
    }
    root.Set("jump_cuts", std::move(jumpCuts));
    // MW8 -- present once measured, an empty list when every text is drawn
    // at the weight it asks. Not measured, or not wholly, it says what was
    // not, and only when the film has motion clips to measure.
    if (report.motion_weights_measured) {
        Value weights = Value::MakeArray();
        for (const TimelineMotionWeight& weight : report.motion_weights) {
            Value list = MotionWeightSubstitutionsValue({weight.text});
            Value entry = Value::MakeObject();
            entry.Set("clip_id", Value::MakeString(weight.clip_id));
            entry.Set("composition_id",
                      Value::MakeString(weight.composition_id));
            for (const auto& [key, value] : list.AsArray().front().AsObject()) {
                entry.Set(key, value);
            }
            weights.Push(std::move(entry));
        }
        root.Set("motion_weights_substituted", std::move(weights));
    }
    if (!report.motion_weights_error.empty()) {
        root.Set("motion_weights_unmeasured",
                 Value::MakeString(report.motion_weights_error));
    }
    return root.Dump();
}
