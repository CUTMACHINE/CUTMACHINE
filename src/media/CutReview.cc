#include "CutReview.h"

#include "ClipEnabled.h"
#include "ClipSpeed.h"
#include "Json.h"
#include "ShotQuality.h"
#include "Timeline.h"
#include "TimelineCheck.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <map>
#include <set>
#include <sstream>

namespace {

using mcp_json::Value;

// Whole frames of `time` at `rate`, or false: a junction between two frames
// of the sequence has no frame to be reviewed at.
bool WholeFrames(const RationalTime& time, const MediaRate& rate,
                 int64_t& frames) {
    const __int128 numerator = static_cast<__int128>(time.value) * rate.num;
    const __int128 denominator = static_cast<__int128>(time.rate) * rate.den;
    if (denominator == 0 || numerator % denominator != 0) return false;
    const __int128 value = numerator / denominator;
    if (value > std::numeric_limits<int64_t>::max() ||
        value < std::numeric_limits<int64_t>::min())
        return false;
    frames = static_cast<int64_t>(value);
    return true;
}

RationalTime FrameTime(int64_t frame, const MediaRate& rate) {
    return {frame * rate.den, rate.num};
}

// The sample nearest to the start of `frame`, the rounding the export's
// `atrim` uses, as CutInspection.cc reads the same window.
int64_t SampleAt(int64_t frame, const MediaRate& rate, int32_t sampleRate) {
    const __int128 numerator =
        static_cast<__int128>(frame) * rate.den * sampleRate;
    const __int128 denominator = rate.num;
    return static_cast<int64_t>((numerator + (denominator / 2)) / denominator);
}

int64_t Dbfs(double amplitude) {
    if (!(amplitude > 0.0)) return kCutInspectionSilenceDbfs;
    const double level = 20.0 * std::log10(amplitude);
    if (level <= static_cast<double>(kCutInspectionSilenceDbfs))
        return kCutInspectionSilenceDbfs;
    return static_cast<int64_t>(std::lround(level));
}

// MS5 -- on one channel of interleaved stereo, the largest step between
// consecutive samples within kCutReviewStepReachSamples of `cut`, against
// the median step of the busier side, [begin, cut) or [cut, end), in
// tenths. A step is |x[i] - x[i-1]|. The busier side, because a sound
// faded in after a digital silence would otherwise be measured against
// the silence; the median is floored at one sixteen-bit step all the same.
int64_t StepRatioTenths(const std::vector<float>& samples, int32_t channel,
                        int64_t cut, int64_t begin, int64_t end) {
    const auto step = [&](int64_t index) {
        return std::fabs(
            static_cast<double>(samples[(static_cast<size_t>(index) * 2) +
                                        static_cast<size_t>(channel)]) -
            samples[(static_cast<size_t>(index - 1) * 2) +
                    static_cast<size_t>(channel)]);
    };
    double jump = 0.0;
    for (int64_t index = cut - kCutReviewStepReachSamples;
         index <= cut + kCutReviewStepReachSamples; ++index) {
        jump = std::max(jump, step(index));
    }
    const auto median = [&](int64_t from, int64_t to) {
        std::vector<double> steps;
        steps.reserve(static_cast<size_t>(to - from));
        for (int64_t index = from; index < to; ++index) {
            steps.push_back(step(index));
        }
        const auto middle =
            steps.begin() + static_cast<std::ptrdiff_t>(steps.size() / 2);
        std::nth_element(steps.begin(), middle, steps.end());
        return *middle;
    };
    const double typical =
        std::max({median(begin, cut), median(cut, end), 1.0 / 32768.0});
    return static_cast<int64_t>(std::lround(10.0 * jump / typical));
}

// RMS over the stereo frames [begin, end) of interleaved samples.
int64_t RmsDbfs(const std::vector<float>& samples, int64_t begin, int64_t end) {
    if (end <= begin) return kCutInspectionSilenceDbfs;
    double sum = 0.0;
    for (int64_t index = begin * 2; index < end * 2; ++index) {
        const double sample = samples[static_cast<size_t>(index)];
        sum += sample * sample;
    }
    return Dbfs(std::sqrt(sum / static_cast<double>((end - begin) * 2)));
}

bool UnitSpeed(const DocumentClip& clip) {
    return clip.speed.den != 0 && clip.speed.num == clip.speed.den &&
           clip.speed_ramp.empty();
}

// "3.2 %" from thousandths.
std::string Percent(int64_t perMille) {
    std::ostringstream text;
    text << (perMille / 10) << '.' << (std::llabs(perMille) % 10) << " %";
    return text.str();
}

// "23.4" from tenths, never negative.
std::string Tenths(int64_t tenths) {
    return std::to_string(tenths / 10) + '.' + std::to_string(tenths % 10);
}

std::string Level(int64_t dbfs) {
    if (dbfs <= kCutInspectionSilenceDbfs) return "digital silence";
    return std::to_string(dbfs) + " dBFS";
}

Value TimeValue(const RationalTime& time) {
    Value value = Value::MakeObject();
    value.Set("value", Value::MakeInt(time.value));
    value.Set("rate", Value::MakeInt(time.rate));
    return value;
}

Value Optional(const std::optional<int64_t>& value) {
    return value ? Value::MakeInt(*value) : Value::MakeNull();
}

// RT1 -- the picture of every junction's band and measures, as one setting.
CutInspectionRenderSettings ReviewRenderSettings(
    const Document& document, const CutReviewRequest& request,
    const std::vector<int64_t>& bandFrames) {
    CutInspectionRenderSettings settings;
    settings.cell_dimension = kCutReviewCellDimension;
    settings.cut_band = true;
    settings.strip_frames = bandFrames;
    settings.band_width =
        CutBandWidth(document.sequence.width, document.sequence.height,
                     kCutReviewCellDimension, request.images_per_side,
                     request.images_per_side);
    settings.analysis_dimension = kCutReviewAnalysisDimension;
    settings.keep_samples = true;
    return settings;
}

// RT1, RT5 -- docs/roadmap/RETOURS-2026-12.md. A word the film lets the
// listener hear: its clip, and the stretch of the timeline it plays over.
struct HeardWord {
    const TimelineClipWords* clip = nullptr;
    const DocumentClip* document_clip = nullptr;
    const TimelineWord* word = nullptr;
    MediaRate rate{25, 1};
    RationalTime start{0, 1};
    RationalTime end{0, 1};
};

RationalTime SourceFrameTime(int64_t frame, const MediaRate& rate) {
    return {frame * rate.den, rate.num};
}

// The stretch of the timeline the film plays `word` of `clip` over, exact:
// the word held to the clip's source range, mapped by its constant speed
// (as TimelineWords places a word). False when the clip holds none of it.
bool WordOnTimeline(const DocumentClip& clip, const MediaRate& rate,
                    const TimelineWord& word, RationalTime& start,
                    RationalTime& end) {
    const RationalTime sourceEnd = ClipSourceEnd(clip);
    RationalTime from = SourceFrameTime(word.start_frame, rate);
    RationalTime to = SourceFrameTime(word.end_frame, rate);
    if (from < clip.source_in) from = clip.source_in;
    if (to > sourceEnd) to = sourceEnd;
    if (to <= from) return false;
    start = clip.timeline_in.add(
        UnscaleBySpeed(from.sub(clip.source_in), clip.speed));
    end = clip.timeline_in.add(
        UnscaleBySpeed(to.sub(clip.source_in), clip.speed));
    return true;
}

const TimelineClipWords* FindClipWords(const CutReviewWords& words,
                                       const Ulid& clipId) {
    for (const TimelineClipWords& clip : words.clips)
        if (clip.clip_id == clipId) return &clip;
    return nullptr;
}

// A clip's words with what places them: its document clip and the rate of
// its source's alignment. False for a clip whose words were not read.
bool PlacedClip(const Document& document, const CutReviewWords& words,
                const TimelineClipWords& clip, const DocumentClip*& placed,
                MediaRate& rate) {
    if (!clip.checked) return false;
    placed = document.FindClip(clip.clip_id);
    const auto source = words.sources.find(clip.source_id);
    if (placed == nullptr || source == words.sources.end()) return false;
    rate = source->second.transcript.source_rate;
    return rate.num > 0 && rate.den > 0;
}

// The first and the last word the film lets the listener hear, by their
// place on the timeline: the earliest start, the latest end (the first
// clip read wins a tie, tracks in index order).
bool FindHeardEdges(const Document& document, const CutReviewWords& words,
                    HeardWord& first, HeardWord& last, std::string& error) try {
    first = HeardWord{};
    last = HeardWord{};
    for (const TimelineClipWords& clip : words.clips) {
        const DocumentClip* placed = nullptr;
        MediaRate rate;
        if (!PlacedClip(document, words, clip, placed, rate)) continue;
        for (const TimelineWord& word : clip.words) {
            if (!word.voiced) continue;
            HeardWord heard{&clip, placed, &word, rate};
            if (!WordOnTimeline(*placed, rate, word, heard.start, heard.end))
                continue;
            if (first.word == nullptr || heard.start < first.start)
                first = heard;
            if (last.word == nullptr || heard.end > last.end) last = heard;
        }
    }
    if (first.word == nullptr) {
        error = "no word of the montage is heard";
        return false;
    }
    return true;
} catch (const std::exception& exception) {
    error = exception.what();
    return false;
}

// RT5 -- the word whose end SentenceEnd.h measures, and what follows it in
// its rush's alignment.
SentenceEndWord MakeSentenceEndWord(const CutReviewWords& words,
                                    const HeardWord& heard) {
    SentenceEndWord word;
    word.text = heard.word->text;
    word.clip_id = heard.clip->clip_id;
    word.source_id = heard.clip->source_id;
    word.timeline_start = heard.start;
    word.timeline_end = heard.end;
    word.word_cut = SourceFrameTime(heard.word->end_frame, heard.rate) >
                    ClipSourceEnd(*heard.document_clip);
    const auto found = words.sources.find(heard.clip->source_id);
    if (found == words.sources.end()) return word;
    const TimelineWordSource& source = found->second;
    const size_t index = heard.word->index;
    if (index < source.boundaries.size() &&
        source.boundaries[index].index == index) {
        const WordBoundary& boundary = source.boundaries[index];
        word.has_next = boundary.has_next;
        if (boundary.has_next && index + 1 < source.transcript.words.size())
            word.next_text = source.transcript.words[index + 1].text;
        word.gap_after = SourceFrameTime(
            std::max<int64_t>(0, boundary.gap_after_frames), heard.rate);
    }
    return word;
}

// The last word heard of a clip: its last voiced word the clip plays.
bool LastHeardWordOf(const Document& document, const CutReviewWords& words,
                     const TimelineClipWords& clip, HeardWord& heard) {
    heard = HeardWord{};
    const DocumentClip* placed = nullptr;
    MediaRate rate;
    if (!PlacedClip(document, words, clip, placed, rate)) return false;
    for (auto word = clip.words.rbegin(); word != clip.words.rend(); ++word) {
        if (!word->voiced) continue;
        HeardWord candidate{&clip, placed, &*word, rate};
        if (WordOnTimeline(*placed, rate, *word, candidate.start,
                           candidate.end)) {
            heard = candidate;
            return true;
        }
    }
    return false;
}

// The level, whole dBFS, of the rush's speech envelope over [from, to) of
// its own time: the windows it touches, as one RMS. False when none of
// them lies in the envelope.
bool EnvelopeLevel(const SpeechOnsetReport& envelope, const RationalTime& from,
                   const RationalTime& to, int64_t& dbfs) {
    const int64_t perSecond = envelope.windows_per_second;
    if (perSecond <= 0 || from.rate <= 0 || to.rate <= 0) return false;
    const auto window = [&](const RationalTime& time, bool up) {
        const __int128 numerator =
            static_cast<__int128>(time.value) * perSecond;
        __int128 index = numerator / time.rate;
        if (up && index * time.rate < numerator) ++index;
        if (!up && numerator < 0 && index * time.rate != numerator) --index;
        return static_cast<int64_t>(index);
    };
    const int64_t count = static_cast<int64_t>(envelope.levels.size());
    const int64_t first = std::max<int64_t>(0, window(from, false));
    const int64_t end = std::min(count, window(to, true));
    if (end <= first) return false;
    double sum = 0.0;
    for (int64_t index = first; index < end; ++index) {
        const double level =
            static_cast<double>(envelope.levels[static_cast<size_t>(index)]) /
            static_cast<double>(kSpeechLevelScale);
        sum += level * level;
    }
    dbfs = Dbfs(std::sqrt(sum / static_cast<double>(end - first)));
    return true;
}

std::string Frames(int64_t count) {
    return std::to_string(count) + (count == 1 ? " frame" : " frames");
}

std::string Quoted(const std::string& text) { return "\"" + text + "\""; }

// RT1 -- one speech edge, measured against its rush (no rendering).
void MeasureSpeechEdge(const CutReviewWords& words, const HeardWord& heard,
                       bool head, int64_t sideFrames, int64_t filmFrames,
                       const CutReviewThresholds& thresholds,
                       SpeechEdgeReview& edge) {
    edge = SpeechEdgeReview{};
    const TimelineClipWords& clip = *heard.clip;
    const DocumentClip& placed = *heard.document_clip;
    const TimelineWord& word = *heard.word;
    edge.edge = head ? "head" : "tail";
    edge.frame = head ? clip.timeline_in_frame : clip.timeline_end_frame;
    edge.clip_id = clip.clip_id;
    edge.track_id = clip.track_id;
    edge.source_id = clip.source_id;
    edge.word = word.text;
    const RationalTime sourceEnd = ClipSourceEnd(placed);
    if (head) {
        if (SourceFrameTime(word.start_frame, heard.rate) < placed.source_in)
            edge.word_cut_frames =
                std::max<int64_t>(1, clip.source_in_frame - word.start_frame);
        else
            edge.air_frames = word.start_frame - clip.source_in_frame;
    } else {
        if (SourceFrameTime(word.end_frame, heard.rate) > sourceEnd)
            edge.word_cut_frames =
                std::max<int64_t>(1, word.end_frame - clip.source_end_frame);
        else
            edge.air_frames = clip.source_end_frame - word.end_frame;
    }
    // What the cut took out of the rush, read on its envelope: the 30 ms
    // that touch the cut on the far side, against the rush's floor.
    const TimelineWordSource& source = words.sources.at(clip.source_id);
    const RationalTime span{kCutReviewEdgeMilliseconds, 1000};
    int64_t beyond = 0;
    if (!source.has_envelope) {
        edge.beyond_unavailable =
            "the rush has no speech envelope (analyze_speech_onset)";
    } else if (head && placed.source_in.value <= 0) {
        edge.beyond_unavailable =
            "the clip starts at its rush's first instant: nothing was cut "
            "before it";
    } else if (!EnvelopeLevel(source.envelope,
                              head ? placed.source_in.sub(span) : sourceEnd,
                              head ? placed.source_in : sourceEnd.add(span),
                              beyond)) {
        edge.beyond_unavailable =
            head ? "the rush's envelope does not reach the clip's in"
                 : "the clip ends at its rush's last instant: nothing was cut "
                   "after it";
    } else {
        edge.beyond_dbfs = beyond;
        edge.floor_dbfs =
            Dbfs(static_cast<double>(source.envelope.noise_floor) /
                 static_cast<double>(kSpeechLevelScale));
        edge.voice_beyond =
            beyond >= thresholds.edge_minimum_dbfs &&
            beyond - *edge.floor_dbfs >= thresholds.edge_over_ambience_db;
    }
    edge.first_frame = std::max<int64_t>(0, edge.frame - sideFrames);
    edge.end_frame = filmFrames > 0
                         ? std::min(filmFrames, edge.frame + sideFrames)
                         : edge.frame + sideFrames;
}

// RT1, RT5, RT6 -- an edge's alerts and reasons to listen, from its
// measures.
void JudgeSpeechEdge(SpeechEdgeReview& edge) {
    edge.alerts.clear();
    edge.listen.clear();
    const bool head = edge.edge == "head";
    const std::string which = std::string("the film's ") +
                              (head ? "first" : "last") + " word " +
                              Quoted(edge.word);
    const bool aligned = edge.word_cut_frames > 0;
    const std::string alignedPart =
        Frames(edge.word_cut_frames) + " of it lie " +
        (head ? "before the clip's in" : "after the clip's out") +
        " in the rush's alignment";
    const std::string beyondPart =
        edge.beyond_dbfs && edge.floor_dbfs
            ? "the " + std::to_string(kCutReviewEdgeMilliseconds) +
                  " ms of the rush just " +
                  (head ? "before the in" : "after the out") + " stand " +
                  std::to_string(*edge.beyond_dbfs - *edge.floor_dbfs) +
                  " dB over its floor (" + Level(*edge.beyond_dbfs) + ")"
            : std::string();
    if (aligned || edge.voice_beyond) {
        std::string finding = which + ": ";
        if (aligned) finding += alignedPart;
        if (aligned && edge.voice_beyond) finding += ", and ";
        if (edge.voice_beyond) finding += beyondPart;
        // The alignment names the word cut; the envelope alone only hears
        // a voice go on past the cut.
        finding += aligned ? ": the word is cut into"
                           : ": the voice goes on past the cut";
        edge.alerts.push_back({"edge_word_cut", finding});
    }
    if (edge.sentence_end &&
        edge.sentence_end->verdict == SentenceEndVerdict::Suspended) {
        edge.alerts.push_back(
            {"sentence_suspended",
             "the film ends in mid-sentence by the measures: " +
                 edge.sentence_end->finding});
    }
    // Only one of the two measures of a cut word says so.
    const bool beyondRead = edge.beyond_dbfs.has_value();
    if (aligned && !edge.voice_beyond) {
        edge.listen.push_back(
            {"word_cut_possible",
             which + ": " + alignedPart +
                 (beyondRead ? ", but the rush is at its floor there: an "
                               "aligner's bound that errs, or a quiet edge "
                               "of the word cut?"
                             : ", and no envelope of the rush confirms it")});
    } else if (edge.voice_beyond && !aligned) {
        edge.listen.push_back(
            {"word_cut_possible",
             which + " is whole in the alignment, but " + beyondPart +
                 ": a neighbour word, a breath, or the word's own edge?"});
    }
    if (!aligned && edge.air_frames &&
        *edge.air_frames < kCutReviewCloseWordFrames) {
        edge.listen.push_back(
            {"word_boundary_close",
             "the cut lies " + Frames(*edge.air_frames) + " from " + which +
                 " in the rush: set to the frame, which only an ear can "
                 "confirm"});
    }
    if (edge.sentence_end &&
        edge.sentence_end->verdict == SentenceEndVerdict::Unknown) {
        edge.listen.push_back(
            {"sentence_end_unknown", edge.sentence_end->finding});
    }
}

// RT5, RT6 -- the words at a junction where the sound cuts: the sentence
// end of the outgoing side, and a word cut that only one measure sees.
void ReviewJunctionWords(const Document& document, const CutReviewWords& words,
                         const CutReviewRequest& request,
                         const CutInspectionResult& result,
                         JunctionReview& review) {
    const TimelineJunction& junction = review.junction;
    if (!junction.sound || junction.sound_continuous) return;
    const auto possible = [&](const TimelineClipWords* clip, bool head) {
        const DocumentClip* placed = nullptr;
        MediaRate rate;
        if (clip == nullptr || clip->words.empty() || !clip->has_envelope ||
            !PlacedClip(document, words, *clip, placed, rate))
            return;
        const TimelineWord& word =
            head ? clip->words.front() : clip->words.back();
        const bool straddles =
            head ? SourceFrameTime(word.start_frame, rate) < placed->source_in
                 : SourceFrameTime(word.end_frame, rate) >
                       ClipSourceEnd(*placed);
        const bool voiced = head ? clip->head_cut : clip->tail_cut;
        const bool loud = head ? clip->head_in_voice : clip->tail_in_voice;
        const std::string where =
            head ? "the incoming clip's in" : "the outgoing clip's out";
        if (straddles && !voiced) {
            review.listen.push_back(
                {"word_cut_possible",
                 "the alignment puts part of " + Quoted(word.text) +
                     " beyond " + where +
                     ", but the rush holds no voice in the frames cut "
                     "(cuts_in_words stays silent): an aligner's bound "
                     "that errs, or a quiet edge of the word cut?"});
        } else if (loud && !straddles) {
            review.listen.push_back(
                {"word_cut_possible",
                 "the rush is at its speech level on both sides of " + where +
                     " though no word of the alignment crosses it: the "
                     "voice of " +
                     Quoted(word.text) + " or of its neighbour cut?"});
        }
    };
    for (const TimelineJunctionCut& cut : junction.cuts) {
        if (cut.track_kind != "audio" || cut.continuous) continue;
        const TimelineClipWords* outgoing =
            FindClipWords(words, cut.outgoing_clip_id);
        const TimelineClipWords* incoming =
            FindClipWords(words, cut.incoming_clip_id);
        possible(outgoing, false);
        possible(incoming, true);
        HeardWord last;
        if (review.sentence_end || outgoing == nullptr ||
            !LastHeardWordOf(document, words, *outgoing, last))
            continue;
        SentenceEndWord word = MakeSentenceEndWord(words, last);
        // The incoming clip reads on from the next word of the same rush:
        // the cut takes a pause out of the sentence.
        word.next_in_film =
            word.has_next && incoming != nullptr &&
            incoming->source_id == outgoing->source_id &&
            !incoming->words.empty() &&
            incoming->words.front().index == last.word->index + 1;
        SentenceEndMeasure measure;
        std::string detail;
        if (!MeasureSentenceEnd(
                result.samples, result.audio.sample_rate,
                FrameTime(review.plan.first, document.sequence.frame_rate),
                word, request.sentence_end, measure, detail)) {
            review.sentence_end_unavailable = detail;
            continue;
        }
        review.sentence_end = std::move(measure);
    }
    if (!review.sentence_end && review.sentence_end_unavailable.empty())
        review.sentence_end_unavailable =
            "no word of the outgoing side is heard";
    for (const CutReviewAlert& alert : review.alerts) {
        if (alert.kind == "voice_jump")
            review.listen.push_back({"voice_jump", alert.finding});
    }
    if (review.sentence_end &&
        review.sentence_end->verdict == SentenceEndVerdict::Unknown &&
        !review.sentence_end->word.next_in_film)
        review.listen.push_back(
            {"sentence_end_unknown", review.sentence_end->finding});
}

// RT5 -- the window around the film's last word heard, rendered as a
// junction's at the frame after the word's end.
bool RenderLastWordWindow(const Document& document, const HeardWord& last,
                          const CutReviewRequest& request,
                          const CutInspectionRenderer& render,
                          CutInspectionPlan& plan, CutInspectionResult& result,
                          std::string& error) {
    const MediaRate rate = document.sequence.frame_rate;
    const __int128 numerator = static_cast<__int128>(last.end.value) * rate.num;
    const __int128 denominator =
        static_cast<__int128>(last.end.rate) * rate.den;
    TimelineJunction at;
    at.frame =
        static_cast<int64_t>((numerator + denominator - 1) / denominator);
    const std::string where = "the window of the film's last word at frame " +
                              std::to_string(at.frame) + ": ";
    std::vector<int64_t> bandFrames;
    if (!PlanJunctionReview(document, at, request, plan, bandFrames, error)) {
        error = where + error;
        return false;
    }
    if (!render(plan, ReviewRenderSettings(document, request, bandFrames),
                result, error)) {
        error = where + error;
        return false;
    }
    return true;
}

int ListenRank(const std::string& kind) {
    if (kind == "word_cut_possible") return 0;
    if (kind == "sentence_end_unknown") return 1;
    if (kind == "voice_jump") return 2;
    if (kind == "word_boundary_close") return 3;
    return 4;
}

Value AlertsValue(const std::vector<CutReviewAlert>& alerts,
                  std::map<std::string, int64_t>& counts) {
    Value value = Value::MakeArray();
    for (const CutReviewAlert& alert : alerts) {
        Value entry = Value::MakeObject();
        entry.Set("kind", Value::MakeString(alert.kind));
        entry.Set("finding", Value::MakeString(alert.finding));
        value.Push(std::move(entry));
        ++counts[alert.kind];
    }
    return value;
}

Value SpeechEdgeValue(const SpeechEdgeReview& edge, const MediaRate& rate,
                      std::map<std::string, int64_t>& counts) {
    Value item = Value::MakeObject();
    item.Set("edge", Value::MakeString(edge.edge));
    item.Set("frame", Value::MakeInt(edge.frame));
    item.Set("position", TimeValue(FrameTime(edge.frame, rate)));
    item.Set("clip_id", Value::MakeString(edge.clip_id));
    item.Set("track_id", Value::MakeString(edge.track_id));
    item.Set("source_id", Value::MakeString(edge.source_id));
    item.Set("word", Value::MakeString(edge.word));
    item.Set("word_cut_frames", Value::MakeInt(edge.word_cut_frames));
    item.Set("air_frames", Optional(edge.air_frames));
    Value beyond = Value::MakeObject();
    beyond.Set("dbfs", Optional(edge.beyond_dbfs));
    beyond.Set("floor_dbfs", Optional(edge.floor_dbfs));
    beyond.Set("voice", Value::MakeBool(edge.voice_beyond));
    if (!edge.beyond_unavailable.empty())
        beyond.Set("unavailable", Value::MakeString(edge.beyond_unavailable));
    item.Set("rush_beyond_cut", std::move(beyond));
    if (edge.sentence_end)
        item.Set("sentence_end", SentenceEndValue(*edge.sentence_end));
    Value excerpt = Value::MakeObject();
    excerpt.Set("first_frame", Value::MakeInt(edge.first_frame));
    excerpt.Set("end_frame", Value::MakeInt(edge.end_frame));
    item.Set("excerpt", std::move(excerpt));
    item.Set("alerts", AlertsValue(edge.alerts, counts));
    return item;
}

}  // namespace

bool ListReviewJunctions(const Document& document,
                         std::vector<TimelineJunction>& junctions,
                         int64_t& offGrid, std::string& error) {
    if (!ListTimelineJunctions(document, junctions, offGrid, error))
        return false;
    std::vector<TimelineVisibleShot> shots;
    if (!ListVisibleShots(document, shots, error)) return false;
    std::map<int64_t, TimelineJunction> byFrame;
    for (TimelineJunction& junction : junctions)
        byFrame[junction.frame] = std::move(junction);
    junctions.clear();
    try {
        for (size_t index = 1; index < shots.size(); ++index) {
            const TimelineVisibleShot& outgoing = shots[index - 1];
            const TimelineVisibleShot& incoming = shots[index];
            if (outgoing.end_frame != incoming.first_frame) continue;
            TimelineJunction& junction = byFrame[incoming.first_frame];
            junction.frame = incoming.first_frame;
            const bool known = std::any_of(
                junction.cuts.begin(), junction.cuts.end(),
                [&](const TimelineJunctionCut& cut) {
                    return cut.track_kind == "video" &&
                           cut.outgoing_clip_id == outgoing.clip_id &&
                           cut.incoming_clip_id == incoming.clip_id;
                });
            if (known) continue;
            const DocumentClip* before = document.FindClip(outgoing.clip_id);
            const DocumentClip* after = document.FindClip(incoming.clip_id);
            TimelineJunctionCut cut;
            cut.track_id = incoming.track_id;
            cut.track_kind = "shown";
            cut.outgoing_track_id = outgoing.track_id;
            cut.outgoing_clip_id = outgoing.clip_id;
            cut.incoming_clip_id = incoming.clip_id;
            cut.outgoing_source_id = outgoing.source_id;
            cut.incoming_source_id = incoming.source_id;
            // One rush read on across two tracks: the picture goes on.
            cut.continuous = before != nullptr && after != nullptr &&
                             outgoing.source_id == incoming.source_id &&
                             UnitSpeed(*before) && UnitSpeed(*after) &&
                             before->source_in.sub(before->timeline_in) ==
                                 after->source_in.sub(after->timeline_in);
            junction.cuts.push_back(std::move(cut));
        }
    } catch (const std::exception& exception) {
        error = exception.what();
        return false;
    }
    for (auto& [frame, junction] : byFrame) {
        bool pictureContinuous = true;
        bool soundContinuous = true;
        junction.picture = false;
        junction.sound = false;
        for (const TimelineJunctionCut& cut : junction.cuts) {
            if (cut.track_kind == "audio") {
                junction.sound = true;
                soundContinuous = soundContinuous && cut.continuous;
            } else {
                junction.picture = true;
                pictureContinuous = pictureContinuous && cut.continuous;
            }
        }
        junction.picture_continuous = junction.picture && pictureContinuous;
        junction.sound_continuous = junction.sound && soundContinuous;
        junctions.push_back(std::move(junction));
    }
    return true;
}

bool ReviewSpeechEdges(const Document& document, const CutReviewWords& words,
                       const CutReviewRequest& request, SpeechEdgeReview& head,
                       SpeechEdgeReview& tail, std::string& error) try {
    error.clear();
    const MediaRate rate = document.sequence.frame_rate;
    if (rate.num <= 0 || rate.den <= 0) {
        error = "the timeline has no frame rate";
        return false;
    }
    HeardWord first;
    HeardWord last;
    if (!FindHeardEdges(document, words, first, last, error)) return false;
    int64_t side = 0;
    if (!WholeFrames(request.side, rate, side)) side = 0;
    int64_t film = 0;
    if (!WholeFrames(Timeline(document).Duration(), rate, film)) film = 0;
    MeasureSpeechEdge(words, first, true, side, film, request.thresholds, head);
    MeasureSpeechEdge(words, last, false, side, film, request.thresholds, tail);
    JudgeSpeechEdge(head);
    JudgeSpeechEdge(tail);
    return true;
} catch (const std::exception& exception) {
    error = exception.what();
    return false;
}

void BuildCutReviewListen(const CutReviewReport& report,
                          std::vector<CutReviewListenItem>& items,
                          int64_t& omitted) {
    items.clear();
    omitted = 0;
    std::map<int64_t, CutReviewListenItem> byFrame;
    const auto add = [&](int64_t frame, const std::string& place, int64_t first,
                         int64_t end,
                         const std::vector<CutReviewListenReason>& reasons) {
        if (reasons.empty()) return;
        const bool fresh = byFrame.count(frame) == 0;
        CutReviewListenItem& item = byFrame[frame];
        item.frame = frame;
        item.first_frame = fresh ? first : std::min(item.first_frame, first);
        item.end_frame = fresh ? end : std::max(item.end_frame, end);
        if (std::find(item.places.begin(), item.places.end(), place) ==
            item.places.end())
            item.places.push_back(place);
        for (const CutReviewListenReason& reason : reasons) {
            const bool seen =
                std::any_of(item.reasons.begin(), item.reasons.end(),
                            [&](const CutReviewListenReason& known) {
                                return known.kind == reason.kind;
                            });
            if (!seen) item.reasons.push_back(reason);
        }
    };
    if (report.head)
        add(report.head->frame, "film_head", report.head->first_frame,
            report.head->end_frame, report.head->listen);
    if (report.tail)
        add(report.tail->frame, "film_tail", report.tail->first_frame,
            report.tail->end_frame, report.tail->listen);
    for (const JunctionReview& review : report.reviews)
        add(review.junction.frame, "junction", review.plan.first,
            review.plan.end, review.listen);
    const auto best = [](const CutReviewListenItem& item) {
        int rank = 4;
        for (const CutReviewListenReason& reason : item.reasons)
            rank = std::min(rank, ListenRank(reason.kind));
        return rank;
    };
    // The film's speech edges first: what is heard first and last.
    const auto edge = [](const CutReviewListenItem& item) {
        const bool atEdge = std::any_of(
            item.places.begin(), item.places.end(),
            [](const std::string& place) { return place != "junction"; });
        return atEdge ? 0 : 1;
    };
    for (auto& [frame, item] : byFrame) {
        std::stable_sort(item.reasons.begin(), item.reasons.end(),
                         [](const CutReviewListenReason& left,
                            const CutReviewListenReason& right) {
                             return ListenRank(left.kind) <
                                    ListenRank(right.kind);
                         });
        items.push_back(std::move(item));
    }
    std::stable_sort(
        items.begin(), items.end(),
        [&](const CutReviewListenItem& left, const CutReviewListenItem& right) {
            if (edge(left) != edge(right)) return edge(left) < edge(right);
            if (best(left) != best(right)) return best(left) < best(right);
            return left.frame < right.frame;
        });
    if (static_cast<int64_t>(items.size()) > kCutReviewMaxListen) {
        omitted = static_cast<int64_t>(items.size()) - kCutReviewMaxListen;
        items.resize(kCutReviewMaxListen);
    }
}

bool MeasureFilmSentenceEnd(const Document& document,
                            const CutReviewWords& words,
                            const CutInspectionRenderer& render,
                            const SentenceEndThresholds& thresholds,
                            SentenceEndMeasure& measure, std::string& error) {
    measure = SentenceEndMeasure{};
    error.clear();
    if (!words.measured) {
        error = "the words of the montage were not read";
        return false;
    }
    if (!render) {
        error = "nothing can render the window of the film's last word here";
        return false;
    }
    HeardWord first;
    HeardWord last;
    if (!FindHeardEdges(document, words, first, last, error)) return false;
    CutReviewRequest request;
    request.sentence_end = thresholds;
    CutInspectionPlan plan;
    CutInspectionResult result;
    if (!RenderLastWordWindow(document, last, request, render, plan, result,
                              error))
        return false;
    return MeasureSentenceEnd(
        result.samples, result.audio.sample_rate,
        FrameTime(plan.first, document.sequence.frame_rate),
        MakeSentenceEndWord(words, last), thresholds, measure, error);
}

bool ListTimelineJunctions(const Document& document,
                           std::vector<TimelineJunction>& junctions,
                           int64_t& offGrid, std::string& error) {
    junctions.clear();
    offGrid = 0;
    error.clear();
    const MediaRate rate = document.sequence.frame_rate;
    if (rate.num <= 0 || rate.den <= 0) {
        error = "the timeline has no frame rate";
        return false;
    }
    const bool hasSolo = std::any_of(
        document.sequence.tracks.begin(), document.sequence.tracks.end(),
        [](const DocumentTrack& track) {
            return track.kind == "audio" && track.solo;
        });
    std::map<int64_t, TimelineJunction> byFrame;
    for (const DocumentTrack& track : document.sequence.tracks) {
        const bool video = track.kind == "video" && track.visible;
        const bool audio =
            track.kind == "audio" && !track.muted && (!hasSolo || track.solo);
        if (!video && !audio) continue;
        std::vector<const DocumentClip*> clips;
        // A disabled clip, neither seen nor heard, makes no cut of the film
        // (ClipEnabled.h).
        for (const DocumentClip& clip : track.clips)
            if (ClipIsHeard(clip)) clips.push_back(&clip);
        std::sort(clips.begin(), clips.end(),
                  [](const DocumentClip* left, const DocumentClip* right) {
                      return left->timeline_in < right->timeline_in;
                  });
        for (size_t index = 1; index < clips.size(); ++index) {
            const DocumentClip& outgoing = *clips[index - 1];
            const DocumentClip& incoming = *clips[index];
            const RationalTime edge =
                outgoing.timeline_in.add(outgoing.duration);
            if (edge != incoming.timeline_in) continue;
            int64_t frame = 0;
            if (!WholeFrames(edge, rate, frame)) {
                ++offGrid;
                continue;
            }
            TimelineJunctionCut cut;
            cut.track_id = track.id;
            cut.track_kind = track.kind;
            cut.outgoing_clip_id = outgoing.id;
            cut.incoming_clip_id = incoming.id;
            cut.outgoing_source_id = outgoing.composition_id.empty()
                                         ? outgoing.source_id
                                         : outgoing.composition_id;
            cut.incoming_source_id = incoming.composition_id.empty()
                                         ? incoming.source_id
                                         : incoming.composition_id;
            cut.continuous =
                cut.outgoing_source_id == cut.incoming_source_id &&
                UnitSpeed(outgoing) && UnitSpeed(incoming) &&
                outgoing.source_in.add(outgoing.duration) == incoming.source_in;
            TimelineJunction& junction = byFrame[frame];
            junction.frame = frame;
            junction.cuts.push_back(std::move(cut));
        }
    }
    for (auto& [frame, junction] : byFrame) {
        bool pictureContinuous = true;
        bool soundContinuous = true;
        for (const TimelineJunctionCut& cut : junction.cuts) {
            if (cut.track_kind == "video") {
                junction.picture = true;
                pictureContinuous = pictureContinuous && cut.continuous;
            } else {
                junction.sound = true;
                soundContinuous = soundContinuous && cut.continuous;
            }
        }
        junction.picture_continuous = junction.picture && pictureContinuous;
        junction.sound_continuous = junction.sound && soundContinuous;
        junctions.push_back(std::move(junction));
    }
    return true;
}

std::vector<int64_t> CutBandFrames(int64_t first, int64_t cut, int64_t end,
                                   int32_t perSide) {
    std::set<int64_t> frames;
    const auto spread = [&](int64_t from, int64_t to, bool towardsEnd) {
        // [from, to] inclusive; the frame at the cut's side always in.
        if (to < from || perSide <= 0) return;
        const int64_t span = to - from;
        const int64_t count = std::min<int64_t>(perSide, span + 1);
        for (int64_t index = 0; index < count; ++index) {
            const int64_t step = count == 1 ? 0 : (index * span) / (count - 1);
            frames.insert(towardsEnd ? to - step : from + step);
        }
    };
    spread(first, cut - 1, true);
    spread(cut, end - 1, false);
    return {frames.begin(), frames.end()};
}

bool PlanJunctionReview(const Document& document,
                        const TimelineJunction& junction,
                        const CutReviewRequest& request,
                        CutInspectionPlan& plan,
                        std::vector<int64_t>& bandFrames, std::string& error) {
    bandFrames.clear();
    CutInspectionRequest inspection;
    inspection.position =
        FrameTime(junction.frame, document.sequence.frame_rate);
    inspection.before = request.side;
    inspection.after = request.side;
    inspection.images = kCutInspectionMinImages;
    if (!PlanCutInspection(document, inspection, plan, error)) return false;
    bandFrames =
        CutBandFrames(plan.first, plan.cut, plan.end, request.images_per_side);
    std::set<int64_t> shown(bandFrames.begin(), bandFrames.end());
    for (int64_t frame = plan.cut - 2; frame <= plan.cut + 1; ++frame) {
        if (frame >= plan.first && frame < plan.end) shown.insert(frame);
    }
    plan.shown.assign(shown.begin(), shown.end());
    return true;
}

bool MeasureJunctionSound(const std::vector<float>& samples, int32_t sampleRate,
                          const CutInspectionPlan& plan,
                          JunctionSoundMeasures& measures, std::string& error) {
    measures = JunctionSoundMeasures{};
    error.clear();
    if (sampleRate <= 0) {
        error = "the window's sound has no sample rate";
        return false;
    }
    const int64_t origin = SampleAt(plan.first, plan.rate, sampleRate);
    const int64_t cut = SampleAt(plan.cut, plan.rate, sampleRate) - origin;
    const int64_t end = SampleAt(plan.end, plan.rate, sampleRate) - origin;
    if (static_cast<int64_t>(samples.size()) < end * 2) {
        error = "the window's sound holds " +
                std::to_string(samples.size() / 2) + " samples, " +
                std::to_string(end) + " expected";
        return false;
    }
    const int64_t window =
        (static_cast<int64_t>(sampleRate) * kCutReviewLevelWindowMilliseconds) /
        1000;
    const int64_t minimum =
        (static_cast<int64_t>(sampleRate) * kCutReviewMinimumSideMilliseconds) /
        1000;
    const int64_t edge =
        (static_cast<int64_t>(sampleRate) * kCutReviewEdgeMilliseconds) / 1000;
    // Windows counted outward from the cut, so both sides read the same
    // grid whatever the window's length.
    const auto side = [&](bool before, std::optional<int64_t>& ambience,
                          std::optional<int64_t>& voice) {
        const int64_t length = before ? cut : end - cut;
        if (length < minimum || window <= 0) return;
        std::vector<int64_t> levels;
        for (int64_t offset = 0; offset + window <= length; offset += window) {
            const int64_t begin = before ? cut - offset - window : cut + offset;
            levels.push_back(RmsDbfs(samples, begin, begin + window));
        }
        if (levels.empty()) return;
        ambience = ShotQualityPercentile(levels, kCutReviewAmbiencePercentile);
        voice = ShotQualityPercentile(levels, kCutReviewVoicePercentile);
    };
    side(true, measures.ambience_before_dbfs, measures.voice_before_dbfs);
    side(false, measures.ambience_after_dbfs, measures.voice_after_dbfs);
    if (cut > 0)
        measures.edge_before_dbfs =
            RmsDbfs(samples, std::max<int64_t>(0, cut - edge), cut);
    if (cut < end)
        measures.edge_after_dbfs =
            RmsDbfs(samples, cut, std::min(end, cut + edge));
    // MS5 -- the step needs the reach on both sides of the cut, and a sample
    // before the first step it reads.
    const int64_t context =
        (static_cast<int64_t>(sampleRate) * kCutReviewStepContextMilliseconds) /
        1000;
    if (cut - kCutReviewStepReachSamples >= 1 &&
        cut + kCutReviewStepReachSamples < end) {
        const int64_t begin = std::max<int64_t>(1, cut - context);
        const int64_t stop = std::min(end, cut + context);
        measures.step_ratio_tenths =
            std::max(StepRatioTenths(samples, 0, cut, begin, stop),
                     StepRatioTenths(samples, 1, cut, begin, stop));
    }
    measures.measured = true;
    return true;
}

bool MeasureJunctionPicture(const std::vector<std::vector<uint8_t>>& planes,
                            int32_t width, int32_t height,
                            const CutInspectionPlan& plan,
                            JunctionPictureMeasures& measures,
                            std::string& error) {
    measures = JunctionPictureMeasures{};
    error.clear();
    const size_t size =
        static_cast<size_t>(std::max(width, 0)) * std::max(height, 0);
    if (planes.size() != plan.shown.size() || size == 0) {
        error = "the measured planes do not match the frames of the window";
        return false;
    }
    for (const std::vector<uint8_t>& plane : planes) {
        if (plane.size() != size) {
            error = "a measured plane is not " + std::to_string(width) + "x" +
                    std::to_string(height);
            return false;
        }
    }
    const auto plane = [&](int64_t frame) -> const uint8_t* {
        const auto found =
            std::find(plan.shown.begin(), plan.shown.end(), frame);
        if (found == plan.shown.end()) return nullptr;
        return planes[static_cast<size_t>(found - plan.shown.begin())].data();
    };
    // Thousandths of full scale, from ShotQuality's millionths.
    const auto perMille = [](int64_t metric) {
        return metric / (kShotQualityMetricScale / 1000);
    };
    const uint8_t* beforeBefore = plane(plan.cut - 2);
    const uint8_t* before = plane(plan.cut - 1);
    const uint8_t* at = plane(plan.cut);
    const uint8_t* afterAt = plane(plan.cut + 1);
    if (before != nullptr && at != nullptr) {
        measures.difference_per_mille =
            perMille(FrameMotionMetric(before, at, width, height));
        measures.histogram_per_mille =
            perMille(FrameHistogramDistanceMetric(before, at, width, height));
    }
    if (beforeBefore != nullptr && before != nullptr)
        measures.motion_before_per_mille =
            perMille(FrameMotionMetric(beforeBefore, before, width, height));
    if (at != nullptr && afterAt != nullptr)
        measures.motion_after_per_mille =
            perMille(FrameMotionMetric(at, afterAt, width, height));
    measures.measured = true;
    return true;
}

void JudgeJunction(const CutReviewThresholds& thresholds,
                   JunctionReview& review) {
    review.alerts.clear();
    const TimelineJunction& junction = review.junction;
    const JunctionSoundMeasures& sound = review.sound;
    if (junction.sound && !junction.sound_continuous && sound.measured) {
        if (sound.ambience_before_dbfs && sound.ambience_after_dbfs) {
            const int64_t jump = std::llabs(*sound.ambience_after_dbfs -
                                            *sound.ambience_before_dbfs);
            if (jump >= thresholds.ambience_jump_db) {
                review.alerts.push_back(
                    {"ambience_jump",
                     "the ambience jumps by " + std::to_string(jump) +
                         " dB across the cut (" +
                         Level(*sound.ambience_before_dbfs) + " before, " +
                         Level(*sound.ambience_after_dbfs) + " after)"});
            }
        }
        const auto voiced = [&](const std::optional<int64_t>& voice,
                                const std::optional<int64_t>& ambience) {
            return voice && ambience &&
                   *voice - *ambience >= thresholds.voice_over_ambience_db;
        };
        if (voiced(sound.voice_before_dbfs, sound.ambience_before_dbfs) &&
            voiced(sound.voice_after_dbfs, sound.ambience_after_dbfs)) {
            const int64_t jump =
                std::llabs(*sound.voice_after_dbfs - *sound.voice_before_dbfs);
            if (jump >= thresholds.voice_jump_db) {
                review.alerts.push_back(
                    {"voice_jump",
                     "the voice jumps by " + std::to_string(jump) +
                         " dB across the cut (" +
                         Level(*sound.voice_before_dbfs) + " before, " +
                         Level(*sound.voice_after_dbfs) + " after)"});
            }
        }
        const auto live = [&](const std::optional<int64_t>& edge,
                              const std::optional<int64_t>& ambience) {
            return edge && ambience && *edge >= thresholds.edge_minimum_dbfs &&
                   *edge - *ambience >= thresholds.edge_over_ambience_db;
        };
        const bool liveBefore =
            live(sound.edge_before_dbfs, sound.ambience_before_dbfs);
        const bool liveAfter =
            live(sound.edge_after_dbfs, sound.ambience_after_dbfs);
        if (liveBefore || liveAfter) {
            std::string finding = "the cut falls inside a sound:";
            if (liveBefore) {
                finding += " the last " +
                           std::to_string(kCutReviewEdgeMilliseconds) +
                           " ms before it stand " +
                           std::to_string(*sound.edge_before_dbfs -
                                          *sound.ambience_before_dbfs) +
                           " dB over the ambience";
            }
            if (liveAfter) {
                finding += std::string(liveBefore ? ";" : "") + " the first " +
                           std::to_string(kCutReviewEdgeMilliseconds) +
                           " ms after it stand " +
                           std::to_string(*sound.edge_after_dbfs -
                                          *sound.ambience_after_dbfs) +
                           " dB over the ambience";
            }
            finding += " (a word, a breath or a note cut short?)";
            review.alerts.push_back({"sound_cut_live", finding});
        }
        if (sound.step_ratio_tenths &&
            *sound.step_ratio_tenths >= thresholds.click_step_ratio * 10) {
            review.alerts.push_back(
                {"click",
                 "the sound steps at the cut: its largest sample "
                 "step there is " +
                     Tenths(*sound.step_ratio_tenths) +
                     " times the median step of the " +
                     std::to_string(kCutReviewStepContextMilliseconds) +
                     " ms on its busier side (a click?)"});
        }
    }
    for (const CutInspectionWord& word : review.words_across) {
        review.alerts.push_back(
            {"word_crosses_cut",
             "the cut runs through the word \"" + word.text + "\""});
    }
    const JunctionPictureMeasures& picture = review.picture;
    if (junction.picture && !junction.picture_continuous && picture.measured) {
        if (picture.difference_per_mille && picture.histogram_per_mille &&
            *picture.difference_per_mille <=
                thresholds.jump_cut_difference_per_mille &&
            *picture.histogram_per_mille <=
                thresholds.jump_cut_histogram_per_mille) {
            bool sameSource = false;
            for (const TimelineJunctionCut& cut : junction.cuts) {
                // RT1 -- a cut shown between two tracks counts too.
                if (cut.track_kind != "audio" && !cut.continuous &&
                    cut.outgoing_source_id == cut.incoming_source_id)
                    sameSource = true;
            }
            review.alerts.push_back(
                {"jump_cut", "the frames on either side of the cut differ by " +
                                 Percent(*picture.difference_per_mille) +
                                 " (luma histogram " +
                                 Percent(*picture.histogram_per_mille) +
                                 "): one framing on both sides, a jump cut" +
                                 (sameSource ? ", from the same rush" : "")});
        }
        if (picture.motion_before_per_mille && picture.motion_after_per_mille &&
            picture.histogram_per_mille &&
            *picture.motion_before_per_mille >= thresholds.moving_per_mille &&
            *picture.motion_after_per_mille <= thresholds.still_per_mille &&
            *picture.histogram_per_mille <=
                thresholds.same_scene_histogram_per_mille) {
            review.alerts.push_back(
                {"motion_interrupted",
                 "a movement stops dead at the cut: the two frames before it "
                 "differ by " +
                     Percent(*picture.motion_before_per_mille) +
                     ", the two after it by " +
                     Percent(*picture.motion_after_per_mille)});
        }
    }
}

bool ReviewCuts(const Document& document, const CutReviewRequest& request,
                const CutInspectionRenderer& render, CutReviewReport& report,
                std::vector<std::string>& bandJpegs, std::string& error,
                const CutReviewWords* words) {
    report = CutReviewReport{};
    bandJpegs.clear();
    error.clear();
    if (request.images_per_side < 1 ||
        request.images_per_side > kCutReviewMaxImagesPerSide) {
        error = "images_per_side must be between 1 and " +
                std::to_string(kCutReviewMaxImagesPerSide);
        return false;
    }
    if (request.max_bands < 0 || request.max_bands > kCutReviewMaxBands) {
        error = "max_bands must be between 0 and " +
                std::to_string(kCutReviewMaxBands);
        return false;
    }
    if (!render) {
        error = "nothing can render the junctions' windows here";
        return false;
    }
    report.timeline_id = document.sequence.id;
    report.rate = document.sequence.frame_rate;
    report.thresholds = request.thresholds;
    report.sentence_end_thresholds = request.sentence_end;
    std::vector<TimelineJunction> all;
    // RT1 -- with the cuts the picture shows between two tracks.
    if (!ListReviewJunctions(document, all, report.off_grid, error))
        return false;
    report.junctions_total = static_cast<int64_t>(all.size());
    // RT1 -- the film's speech edges, placed by the words.
    SpeechEdgeReview head;
    SpeechEdgeReview tail;
    bool edges = false;
    if (words == nullptr || !words->measured) {
        report.words_unavailable =
            "the words of the montage were not read: the film's speech "
            "edges and the sentence ends need the project's transcripts "
            "and alignments";
    } else {
        report.words_measured = true;
        report.unreadable_word_sources = words->unreadable;
        std::string detail;
        edges =
            ReviewSpeechEdges(document, *words, request, head, tail, detail);
        if (!edges) report.words_unavailable = detail;
    }
    bool wantHead = false;
    bool wantTail = false;
    std::vector<TimelineJunction> selected;
    if (request.frames.empty()) {
        wantHead = edges;
        wantTail = edges;
        for (const TimelineJunction& junction : all) {
            if (static_cast<int32_t>(selected.size()) < kCutReviewMaxJunctions)
                selected.push_back(junction);
            else
                report.not_reviewed.push_back(junction.frame);
        }
    } else {
        std::set<int64_t> asked(request.frames.begin(), request.frames.end());
        if (static_cast<int32_t>(asked.size()) > kCutReviewMaxJunctions) {
            error = "at most " + std::to_string(kCutReviewMaxJunctions) +
                    " junctions per review";
            return false;
        }
        for (const int64_t frame : asked) {
            const auto found = std::find_if(
                all.begin(), all.end(), [&](const TimelineJunction& junction) {
                    return junction.frame == frame;
                });
            const bool atHead = edges && frame == head.frame;
            const bool atTail = edges && frame == tail.frame;
            wantHead = wantHead || atHead;
            wantTail = wantTail || atTail;
            if (found == all.end() && !atHead && !atTail) {
                error =
                    "no clip of a visible video track or an audible audio "
                    "track meets the next one at frame " +
                    std::to_string(frame) +
                    ", and the picture passes there from no shot to another, "
                    "nor does the film's first or last word heard start or "
                    "end its clip there: there is no junction there";
                return false;
            }
            if (found != all.end()) selected.push_back(*found);
        }
    }

    const MediaRate rate = document.sequence.frame_rate;
    std::vector<std::string> jpegs;
    for (const TimelineJunction& junction : selected) {
        JunctionReview review;
        review.junction = junction;
        std::vector<int64_t> bandFrames;
        const std::string where =
            "junction at frame " + std::to_string(junction.frame) + ": ";
        if (!PlanJunctionReview(document, junction, request, review.plan,
                                bandFrames, error)) {
            error = where + error;
            return false;
        }
        const CutInspectionRenderSettings settings =
            ReviewRenderSettings(document, request, bandFrames);
        CutInspectionResult result;
        if (!render(review.plan, settings, result, error)) {
            error = "the window of the " + where + error;
            return false;
        }
        if (!MeasureJunctionSound(result.samples, result.audio.sample_rate,
                                  review.plan, review.sound, error) ||
            !MeasureJunctionPicture(
                result.analysis_planes, result.analysis_width,
                result.analysis_height, review.plan, review.picture, error)) {
            error = where + error;
            return false;
        }
        const RationalTime cutTime = FrameTime(junction.frame, rate);
        for (const CutInspectionWord& word : result.words.expected) {
            if (word.crosses_cut && word.timeline_in < cutTime &&
                cutTime < word.timeline_in.add(word.duration))
                review.words_across.push_back(word);
        }
        review.words_unavailable = result.words.expected_unavailable;
        JudgeJunction(request.thresholds, review);
        // RT5, RT6 -- the sentence end of the outgoing side, and what the
        // measures leave to an ear.
        if (report.words_measured) {
            ReviewJunctionWords(document, *words, request, result, review);
        } else {
            for (const CutReviewAlert& alert : review.alerts)
                if (alert.kind == "voice_jump")
                    review.listen.push_back({"voice_jump", alert.finding});
        }
        report.reviews.push_back(std::move(review));
        jpegs.push_back(std::move(result.jpeg));
    }
    if (wantHead) report.head = head;
    if (wantTail) {
        // RT5 -- the film's last word, in a window of its own around its
        // end: a clip that ends long after it would leave it out of the
        // tail's junction window.
        HeardWord first;
        HeardWord last;
        CutInspectionPlan plan;
        CutInspectionResult result;
        if (!FindHeardEdges(document, *words, first, last, error) ||
            !RenderLastWordWindow(document, last, request, render, plan, result,
                                  error))
            return false;
        SentenceEndMeasure measure;
        if (!MeasureSentenceEnd(result.samples, result.audio.sample_rate,
                                FrameTime(plan.first, rate),
                                MakeSentenceEndWord(*words, last),
                                request.sentence_end, measure, error)) {
            // The window's own sound: the machine's, as a render that fails.
            error = "the window of the film's last word: " + error;
            return false;
        }
        tail.sentence_end = std::move(measure);
        JudgeSpeechEdge(tail);
        report.tail = tail;
    }
    BuildCutReviewListen(report, report.listen, report.listen_omitted);

    // The bands: the junctions with alerts first, then the others, each
    // group in timeline order; shown in timeline order.
    std::vector<size_t> chosen;
    for (int pass = 0; pass < 2; ++pass) {
        for (size_t index = 0; index < report.reviews.size(); ++index) {
            if (static_cast<int32_t>(chosen.size()) >= request.max_bands) break;
            const bool flagged = !report.reviews[index].alerts.empty();
            if (flagged == (pass == 0)) chosen.push_back(index);
        }
    }
    std::sort(chosen.begin(), chosen.end());
    for (const size_t index : chosen) {
        report.reviews[index].band = static_cast<int32_t>(report.bands.size());
        report.bands.push_back(report.reviews[index].junction.frame);
        bandJpegs.push_back(std::move(jpegs[index]));
    }
    return true;
}

std::string SerializeCutReview(const CutReviewReport& report) {
    Value root = Value::MakeObject();
    root.Set("timeline_id", Value::MakeString(report.timeline_id));
    Value rate = Value::MakeObject();
    rate.Set("num", Value::MakeInt(report.rate.num));
    rate.Set("den", Value::MakeInt(report.rate.den));
    root.Set("rate", std::move(rate));
    root.Set("note", Value::MakeString(
                         "Alerts are measures crossing a declared threshold, "
                         "to examine: none says the cut is wrong, and no "
                         "alert does not say it is right."));
    const CutReviewThresholds& t = report.thresholds;
    Value thresholds = Value::MakeObject();
    thresholds.Set("ambience_jump_db", Value::MakeInt(t.ambience_jump_db));
    thresholds.Set("voice_jump_db", Value::MakeInt(t.voice_jump_db));
    thresholds.Set("voice_over_ambience_db",
                   Value::MakeInt(t.voice_over_ambience_db));
    thresholds.Set("edge_over_ambience_db",
                   Value::MakeInt(t.edge_over_ambience_db));
    thresholds.Set("edge_minimum_dbfs", Value::MakeInt(t.edge_minimum_dbfs));
    thresholds.Set("click_step_ratio", Value::MakeInt(t.click_step_ratio));
    thresholds.Set("jump_cut_difference_per_mille",
                   Value::MakeInt(t.jump_cut_difference_per_mille));
    thresholds.Set("jump_cut_histogram_per_mille",
                   Value::MakeInt(t.jump_cut_histogram_per_mille));
    thresholds.Set("moving_per_mille", Value::MakeInt(t.moving_per_mille));
    thresholds.Set("still_per_mille", Value::MakeInt(t.still_per_mille));
    thresholds.Set("same_scene_histogram_per_mille",
                   Value::MakeInt(t.same_scene_histogram_per_mille));
    root.Set("thresholds", std::move(thresholds));
    root.Set("junctions_total", Value::MakeInt(report.junctions_total));
    root.Set("reviewed",
             Value::MakeInt(static_cast<int64_t>(report.reviews.size())));
    std::map<std::string, int64_t> counts;
    int64_t flagged = 0;
    Value junctions = Value::MakeArray();
    for (const JunctionReview& review : report.reviews) {
        const TimelineJunction& junction = review.junction;
        Value item = Value::MakeObject();
        item.Set("frame", Value::MakeInt(junction.frame));
        item.Set("position", TimeValue(FrameTime(junction.frame, report.rate)));
        Value cuts = Value::MakeArray();
        for (const TimelineJunctionCut& cut : junction.cuts) {
            Value entry = Value::MakeObject();
            entry.Set("track_id", Value::MakeString(cut.track_id));
            entry.Set("kind", Value::MakeString(cut.track_kind));
            entry.Set("outgoing_clip_id",
                      Value::MakeString(cut.outgoing_clip_id));
            entry.Set("incoming_clip_id",
                      Value::MakeString(cut.incoming_clip_id));
            entry.Set("same_source", Value::MakeBool(cut.outgoing_source_id ==
                                                     cut.incoming_source_id));
            entry.Set("continuous", Value::MakeBool(cut.continuous));
            if (cut.track_kind == "shown")
                entry.Set("outgoing_track_id",
                          Value::MakeString(cut.outgoing_track_id));
            cuts.Push(std::move(entry));
        }
        item.Set("cuts", std::move(cuts));
        Value window = Value::MakeObject();
        window.Set("first_frame", Value::MakeInt(review.plan.first));
        window.Set("end_frame", Value::MakeInt(review.plan.end));
        item.Set("window", std::move(window));
        Value sound = Value::MakeObject();
        sound.Set("ambience_before_dbfs",
                  Optional(review.sound.ambience_before_dbfs));
        sound.Set("ambience_after_dbfs",
                  Optional(review.sound.ambience_after_dbfs));
        sound.Set("voice_before_dbfs",
                  Optional(review.sound.voice_before_dbfs));
        sound.Set("voice_after_dbfs", Optional(review.sound.voice_after_dbfs));
        sound.Set("edge_before_dbfs", Optional(review.sound.edge_before_dbfs));
        sound.Set("edge_after_dbfs", Optional(review.sound.edge_after_dbfs));
        sound.Set("step_ratio",
                  review.sound.step_ratio_tenths
                      ? Value::MakeDouble(static_cast<double>(
                                              *review.sound.step_ratio_tenths) /
                                          10.0)
                      : Value::MakeNull());
        item.Set("sound", std::move(sound));
        Value picture = Value::MakeObject();
        picture.Set("difference_per_mille",
                    Optional(review.picture.difference_per_mille));
        picture.Set("histogram_per_mille",
                    Optional(review.picture.histogram_per_mille));
        picture.Set("motion_before_per_mille",
                    Optional(review.picture.motion_before_per_mille));
        picture.Set("motion_after_per_mille",
                    Optional(review.picture.motion_after_per_mille));
        item.Set("picture", std::move(picture));
        Value words = Value::MakeArray();
        for (const CutInspectionWord& word : review.words_across) {
            Value entry = Value::MakeObject();
            entry.Set("text", Value::MakeString(word.text));
            entry.Set("timeline_in", TimeValue(word.timeline_in));
            entry.Set("duration", TimeValue(word.duration));
            words.Push(std::move(entry));
        }
        item.Set("words_across", std::move(words));
        if (!review.words_unavailable.empty())
            item.Set("words_unavailable",
                     Value::MakeString(review.words_unavailable));
        Value alerts = Value::MakeArray();
        for (const CutReviewAlert& alert : review.alerts) {
            Value entry = Value::MakeObject();
            entry.Set("kind", Value::MakeString(alert.kind));
            entry.Set("finding", Value::MakeString(alert.finding));
            alerts.Push(std::move(entry));
            ++counts[alert.kind];
        }
        if (!review.alerts.empty()) ++flagged;
        item.Set("alerts", std::move(alerts));
        item.Set("band", review.band ? Value::MakeInt(*review.band)
                                     : Value::MakeNull());
        if (review.sentence_end) {
            item.Set("sentence_end", SentenceEndValue(*review.sentence_end));
        } else if (!review.sentence_end_unavailable.empty()) {
            item.Set("sentence_end_unavailable",
                     Value::MakeString(review.sentence_end_unavailable));
        }
        junctions.Push(std::move(item));
    }
    // RT1, RT5 -- the film's speech edges.
    Value edges = Value::MakeObject();
    edges.Set("measured", Value::MakeBool(report.head || report.tail));
    if (!report.words_unavailable.empty())
        edges.Set("unavailable", Value::MakeString(report.words_unavailable));
    if (!report.unreadable_word_sources.empty()) {
        Value unchecked = Value::MakeArray();
        for (const auto& [sourceId, reason] : report.unreadable_word_sources) {
            Value entry = Value::MakeObject();
            entry.Set("source_id", Value::MakeString(sourceId));
            entry.Set("reason", Value::MakeString(reason));
            unchecked.Push(std::move(entry));
        }
        edges.Set("unchecked_sources", std::move(unchecked));
    }
    edges.Set("head", report.head
                          ? SpeechEdgeValue(*report.head, report.rate, counts)
                          : Value::MakeNull());
    edges.Set("tail", report.tail
                          ? SpeechEdgeValue(*report.tail, report.rate, counts)
                          : Value::MakeNull());
    root.Set("speech_edges", std::move(edges));
    root.Set("sentence_end_thresholds",
             SentenceEndThresholdsValue(report.sentence_end_thresholds));
    root.Set("with_alerts", Value::MakeInt(flagged));
    Value byKind = Value::MakeObject();
    for (const auto& [kind, count] : counts)
        byKind.Set(kind, Value::MakeInt(count));
    root.Set("alerts_by_kind", std::move(byKind));
    root.Set("junctions", std::move(junctions));
    Value bands = Value::MakeArray();
    for (const int64_t frame : report.bands) bands.Push(Value::MakeInt(frame));
    root.Set("bands", std::move(bands));
    root.Set("bands_layout",
             Value::MakeString(
                 "one band per junction, top to bottom: the frames before "
                 "the cut, a red bar, the frames from the cut; under them the "
                 "window's mix as a waveform, the cut in red, a grey tick "
                 "where each picture sits"));
    Value notReviewed = Value::MakeArray();
    for (const int64_t frame : report.not_reviewed)
        notReviewed.Push(Value::MakeInt(frame));
    root.Set("not_reviewed", std::move(notReviewed));
    root.Set("off_grid", Value::MakeInt(report.off_grid));
    // RT6 -- what the measures do not settle, for an ear.
    Value listen = Value::MakeArray();
    for (const CutReviewListenItem& entry : report.listen) {
        Value item = Value::MakeObject();
        item.Set("frame", Value::MakeInt(entry.frame));
        item.Set("position", TimeValue(FrameTime(entry.frame, report.rate)));
        Value places = Value::MakeArray();
        for (const std::string& place : entry.places)
            places.Push(Value::MakeString(place));
        item.Set("places", std::move(places));
        Value excerpt = Value::MakeObject();
        excerpt.Set("first_frame", Value::MakeInt(entry.first_frame));
        excerpt.Set("end_frame", Value::MakeInt(entry.end_frame));
        item.Set("excerpt", std::move(excerpt));
        Value reasons = Value::MakeArray();
        for (const CutReviewListenReason& reason : entry.reasons) {
            Value value = Value::MakeObject();
            value.Set("kind", Value::MakeString(reason.kind));
            value.Set("detail", Value::MakeString(reason.detail));
            reasons.Push(std::move(value));
        }
        item.Set("reasons", std::move(reasons));
        listen.Push(std::move(item));
    }
    root.Set("listen", std::move(listen));
    root.Set("listen_omitted", Value::MakeInt(report.listen_omitted));
    root.Set("listen_note",
             Value::MakeString(
                 "What the measures do not settle, the film's speech edges "
                 "first, then by reason (word_cut_possible, "
                 "sentence_end_unknown, voice_jump, word_boundary_close), at "
                 "most " +
                 std::to_string(kCutReviewMaxListen) +
                 ": a person listens to each excerpt. No measure here "
                 "hears."));
    return root.Dump();
}
