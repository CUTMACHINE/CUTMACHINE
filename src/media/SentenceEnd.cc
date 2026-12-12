#include "SentenceEnd.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <sstream>

namespace {

using mcp_json::Value;

// The sample nearest to `time`, the rounding the export's atrim uses.
int64_t SampleOf(const RationalTime& time, int32_t sampleRate) {
    const __int128 numerator = static_cast<__int128>(time.value) * sampleRate;
    const __int128 denominator = time.rate;
    if (denominator <= 0) {
        return 0;
    }
    const __int128 half = denominator / 2;
    return static_cast<int64_t>(numerator >= 0
                                    ? (numerator + half) / denominator
                                    : -((-numerator + half) / denominator));
}

// "3.2" from cents, unsigned.
std::string Semitones(int64_t cents) {
    const int64_t magnitude = std::llabs(cents);
    std::ostringstream text;
    text << (magnitude / 100) << '.' << ((magnitude % 100) / 10);
    return text.str();
}

Value TimeValue(const RationalTime& time) {
    Value value = Value::MakeObject();
    value.Set("value", Value::MakeInt(time.value));
    value.Set("rate", Value::MakeInt(time.rate));
    return value;
}

std::string Quoted(const std::string& text) { return "\"" + text + "\""; }

std::string Finding(const SentenceEndMeasure& measure) {
    const SentenceEndWord& word = measure.word;
    std::string text;
    switch (measure.contour) {
        case PitchContour::Falling:
        case PitchContour::Rising:
            text =
                std::string("the pitch ") +
                (measure.contour == PitchContour::Falling ? "falls" : "rises") +
                " by " + Semitones(measure.change_cents) +
                " semitones over the last " +
                std::to_string(measure.voiced_milliseconds) + " ms voiced of " +
                Quoted(word.text) + " (" + std::to_string(measure.start_hz) +
                " -> " + std::to_string(measure.end_hz) + " Hz)";
            break;
        case PitchContour::Flat:
            text = std::string("the pitch moves by ") +
                   (measure.change_cents < 0 ? "-" : "+") +
                   Semitones(measure.change_cents) +
                   " semitones only over the last " +
                   std::to_string(measure.voiced_milliseconds) +
                   " ms voiced of " + Quoted(word.text) + " (" +
                   std::to_string(measure.start_hz) + " -> " +
                   std::to_string(measure.end_hz) + " Hz)";
            break;
        case PitchContour::Unknown:
            text = "the pitch of " + Quoted(word.text) +
                   " gives no contour: " + measure.contour_unknown;
            break;
    }
    text += "; ";
    if (word.word_cut) {
        text += "the clip stops inside the word";
    } else {
        switch (measure.follow) {
            case SentenceFollow::RushEnds:
                text += "the word is the last of its rush";
                break;
            case SentenceFollow::Chained:
                text += "the rush chains " + Quoted(word.next_text) + " on " +
                        std::to_string(measure.gap_milliseconds) + " ms later";
                break;
            case SentenceFollow::Short:
                text += "the rush leaves " +
                        std::to_string(measure.gap_milliseconds) +
                        " ms before " + Quoted(word.next_text);
                break;
            case SentenceFollow::Pause:
                text += "the rush pauses " +
                        std::to_string(measure.gap_milliseconds) +
                        " ms before " + Quoted(word.next_text);
                break;
        }
        if (word.next_in_film) {
            text += ", which the film plays next";
        }
    }
    switch (measure.verdict) {
        case SentenceEndVerdict::Closed:
            text += ": the measures read a sentence that closes";
            break;
        case SentenceEndVerdict::Suspended:
            text += ": the measures read a sentence that goes on";
            break;
        case SentenceEndVerdict::Unknown:
            text += ": the measures do not settle whether the sentence ends";
            break;
    }
    return text;
}

}  // namespace

const char* PitchContourName(PitchContour contour) {
    switch (contour) {
        case PitchContour::Falling:
            return "falling";
        case PitchContour::Flat:
            return "flat";
        case PitchContour::Rising:
            return "rising";
        case PitchContour::Unknown:
            break;
    }
    return "unknown";
}

const char* SentenceFollowName(SentenceFollow follow) {
    switch (follow) {
        case SentenceFollow::Pause:
            return "pause";
        case SentenceFollow::Short:
            return "short";
        case SentenceFollow::Chained:
            return "chained";
        case SentenceFollow::RushEnds:
            break;
    }
    return "rush_ends";
}

const char* SentenceEndVerdictName(SentenceEndVerdict verdict) {
    switch (verdict) {
        case SentenceEndVerdict::Closed:
            return "closed";
        case SentenceEndVerdict::Suspended:
            return "suspended";
        case SentenceEndVerdict::Unknown:
            break;
    }
    return "unknown";
}

PitchContour ClassifyPitchContour(const std::vector<PitchFrame>& frames,
                                  int32_t sampleRate,
                                  const PitchTrackSettings& settings,
                                  const SentenceEndThresholds& thresholds,
                                  SentenceEndMeasure& measure) {
    measure.contour = PitchContour::Unknown;
    measure.contour_unknown.clear();
    measure.voiced_milliseconds = 0;
    measure.start_hz = 0;
    measure.end_hz = 0;
    measure.change_cents = 0;
    std::vector<const PitchFrame*> voiced;
    for (const PitchFrame& frame : frames) {
        if (frame.voiced && frame.hz > 0.0) {
            voiced.push_back(&frame);
        }
    }
    if (voiced.empty() || sampleRate <= 0) {
        measure.contour_unknown =
            "no frame of the word is voiced (a creak, a whisper, a voiceless "
            "ending, or a sound over the voice)";
        return measure.contour;
    }
    // The last stretch of voice.
    const int64_t reach =
        (static_cast<int64_t>(sampleRate) * thresholds.analysis_milliseconds) /
        1000;
    const int64_t last = voiced.back()->centre;
    std::vector<const PitchFrame*> stretch;
    for (const PitchFrame* frame : voiced) {
        if (frame->centre >= last - reach) {
            stretch.push_back(frame);
        }
    }
    // An octave error -- YIN taking twice or half the period -- folded back
    // towards the stretch's median, or dropped when folding does not bring
    // it within four semitones of it.
    std::vector<double> sorted;
    sorted.reserve(stretch.size());
    for (const PitchFrame* frame : stretch) {
        sorted.push_back(frame->hz);
    }
    std::sort(sorted.begin(), sorted.end());
    const double median = sorted[(sorted.size() - 1) / 2];
    constexpr double kOctaveSuspect = 1.6;
    constexpr double kFoldedWithin = 1.26;  // four semitones
    std::vector<std::pair<int64_t, double>> points;
    for (const PitchFrame* frame : stretch) {
        double hz = frame->hz;
        const double ratio = hz / median;
        if (ratio > kOctaveSuspect || ratio < 1.0 / kOctaveSuspect) {
            hz = ratio > 1.0 ? hz / 2.0 : hz * 2.0;
            const double folded = hz / median;
            if (folded > kFoldedWithin || folded < 1.0 / kFoldedWithin) {
                continue;
            }
        }
        points.emplace_back(frame->centre, hz);
    }
    const int64_t hop = settings.hop_milliseconds;
    measure.voiced_milliseconds = static_cast<int64_t>(points.size()) * hop;
    if (points.size() < 2 ||
        measure.voiced_milliseconds < thresholds.minimum_voiced_milliseconds) {
        measure.contour_unknown =
            "only " + std::to_string(measure.voiced_milliseconds) +
            " ms of the word are voiced, under the " +
            std::to_string(thresholds.minimum_voiced_milliseconds) +
            " ms a contour needs";
        return measure.contour;
    }
    // A straight line through the cents (re 100 Hz) against seconds.
    double sumX = 0.0;
    double sumY = 0.0;
    for (const auto& [centre, hz] : points) {
        sumX += static_cast<double>(centre) / sampleRate;
        sumY += 1200.0 * std::log2(hz / 100.0);
    }
    const double count = static_cast<double>(points.size());
    const double meanX = sumX / count;
    const double meanY = sumY / count;
    double covariance = 0.0;
    double variance = 0.0;
    for (const auto& [centre, hz] : points) {
        const double x = (static_cast<double>(centre) / sampleRate) - meanX;
        covariance += x * ((1200.0 * std::log2(hz / 100.0)) - meanY);
        variance += x * x;
    }
    const double slope = variance > 0.0 ? covariance / variance : 0.0;
    const double firstX =
        (static_cast<double>(points.front().first) / sampleRate) - meanX;
    const double lastX =
        (static_cast<double>(points.back().first) / sampleRate) - meanX;
    const double startCents = meanY + (slope * firstX);
    const double endCents = meanY + (slope * lastX);
    measure.change_cents = std::llround(endCents - startCents);
    measure.start_hz = std::llround(100.0 * std::exp2(startCents / 1200.0));
    measure.end_hz = std::llround(100.0 * std::exp2(endCents / 1200.0));
    if (measure.change_cents <= thresholds.falling_cents) {
        measure.contour = PitchContour::Falling;
    } else if (measure.change_cents >= thresholds.rising_cents) {
        measure.contour = PitchContour::Rising;
    } else {
        measure.contour = PitchContour::Flat;
    }
    return measure.contour;
}

SentenceFollow ClassifySentenceFollow(const SentenceEndWord& word,
                                      const SentenceEndThresholds& thresholds,
                                      int64_t& gapMilliseconds) {
    gapMilliseconds = 0;
    if (!word.has_next) {
        return SentenceFollow::RushEnds;
    }
    if (word.gap_after.rate > 0 && word.gap_after.value > 0) {
        gapMilliseconds = static_cast<int64_t>(
            (static_cast<__int128>(word.gap_after.value) * 1000) /
            word.gap_after.rate);
    }
    if (gapMilliseconds < thresholds.chained_milliseconds) {
        return SentenceFollow::Chained;
    }
    if (gapMilliseconds >= thresholds.pause_milliseconds) {
        return SentenceFollow::Pause;
    }
    return SentenceFollow::Short;
}

SentenceEndVerdict JudgeSentenceEnd(PitchContour contour, SentenceFollow follow,
                                    bool wordCut) {
    if (wordCut) {
        return SentenceEndVerdict::Suspended;
    }
    if (follow == SentenceFollow::Chained) {
        // The alignment says the voice goes on; a fall says it does not.
        return contour == PitchContour::Falling ? SentenceEndVerdict::Unknown
                                                : SentenceEndVerdict::Suspended;
    }
    if (contour == PitchContour::Rising) {
        return SentenceEndVerdict::Suspended;
    }
    if (contour == PitchContour::Falling &&
        (follow == SentenceFollow::Pause ||
         follow == SentenceFollow::RushEnds)) {
        return SentenceEndVerdict::Closed;
    }
    return SentenceEndVerdict::Unknown;
}

bool MeasureSentenceEnd(const std::vector<float>& samples, int32_t sampleRate,
                        const RationalTime& windowStart,
                        const SentenceEndWord& word,
                        const SentenceEndThresholds& thresholds,
                        SentenceEndMeasure& measure, std::string& error) {
    measure = SentenceEndMeasure{};
    measure.word = word;
    error.clear();
    if (sampleRate <= 0) {
        error = "the window's sound has no sample rate";
        return false;
    }
    measure.follow =
        ClassifySentenceFollow(word, thresholds, measure.gap_milliseconds);
    const int64_t total = static_cast<int64_t>(samples.size() / 2);
    const int64_t origin = SampleOf(windowStart, sampleRate);
    int64_t from = SampleOf(word.timeline_start, sampleRate) - origin;
    int64_t to = SampleOf(word.timeline_end, sampleRate) - origin;
    if (to <= 0 || from >= total || to <= from) {
        measure.contour_unknown = "the word lies outside the rendered window";
    } else {
        from = std::max<int64_t>(from, 0);
        to = std::min(to, total);
        // Twice the stretch analysed, back from the word's end: enough to
        // find its last voiced frames under a voiceless ending.
        const int64_t search = (static_cast<int64_t>(sampleRate) * 2 *
                                thresholds.analysis_milliseconds) /
                               1000;
        from = std::max(from, to - search);
        std::vector<float> mono(static_cast<size_t>(total));
        for (int64_t index = 0; index < total; ++index) {
            mono[static_cast<size_t>(index)] =
                0.5f * (samples[static_cast<size_t>(index * 2)] +
                        samples[static_cast<size_t>((index * 2) + 1)]);
        }
        // Frames read the word only: none reaches past its end into what
        // the cut lets in, nor before its start into the word before.
        const PitchTrackSettings settings;
        const int64_t half = PitchFrameSpan(sampleRate, settings) / 2;
        std::vector<PitchFrame> frames;
        if (!TrackPitch(mono, sampleRate, from + half, to - half + 1, settings,
                        frames, error)) {
            return false;
        }
        ClassifyPitchContour(frames, sampleRate, settings, thresholds, measure);
    }
    measure.verdict =
        JudgeSentenceEnd(measure.contour, measure.follow, word.word_cut);
    measure.finding = Finding(measure);
    return true;
}

Value SentenceEndValue(const SentenceEndMeasure& measure) {
    const SentenceEndWord& word = measure.word;
    Value root = Value::MakeObject();
    root.Set("word", Value::MakeString(word.text));
    root.Set("clip_id", Value::MakeString(word.clip_id));
    root.Set("source_id", Value::MakeString(word.source_id));
    root.Set("timeline_start", TimeValue(word.timeline_start));
    root.Set("timeline_end", TimeValue(word.timeline_end));
    root.Set("word_cut", Value::MakeBool(word.word_cut));
    Value pitch = Value::MakeObject();
    pitch.Set("contour", Value::MakeString(PitchContourName(measure.contour)));
    if (measure.contour == PitchContour::Unknown) {
        pitch.Set("unknown", Value::MakeString(measure.contour_unknown));
    } else {
        pitch.Set("voiced_ms", Value::MakeInt(measure.voiced_milliseconds));
        pitch.Set("start_hz", Value::MakeInt(measure.start_hz));
        pitch.Set("end_hz", Value::MakeInt(measure.end_hz));
        pitch.Set("change_cents", Value::MakeInt(measure.change_cents));
    }
    root.Set("pitch", std::move(pitch));
    Value follow = Value::MakeObject();
    follow.Set("kind", Value::MakeString(SentenceFollowName(measure.follow)));
    follow.Set("next_word", word.has_next ? Value::MakeString(word.next_text)
                                          : Value::MakeNull());
    follow.Set("gap_ms", word.has_next
                             ? Value::MakeInt(measure.gap_milliseconds)
                             : Value::MakeNull());
    follow.Set("next_in_film", Value::MakeBool(word.next_in_film));
    root.Set("follow", std::move(follow));
    root.Set("verdict",
             Value::MakeString(SentenceEndVerdictName(measure.verdict)));
    root.Set("finding", Value::MakeString(measure.finding));
    return root;
}

Value SentenceEndThresholdsValue(const SentenceEndThresholds& thresholds) {
    Value value = Value::MakeObject();
    value.Set("falling_cents", Value::MakeInt(thresholds.falling_cents));
    value.Set("rising_cents", Value::MakeInt(thresholds.rising_cents));
    value.Set("analysis_ms", Value::MakeInt(thresholds.analysis_milliseconds));
    value.Set("minimum_voiced_ms",
              Value::MakeInt(thresholds.minimum_voiced_milliseconds));
    value.Set("chained_ms", Value::MakeInt(thresholds.chained_milliseconds));
    value.Set("pause_ms", Value::MakeInt(thresholds.pause_milliseconds));
    return value;
}
