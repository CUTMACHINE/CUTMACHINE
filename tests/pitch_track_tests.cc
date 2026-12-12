// RT5 -- docs/roadmap/RETOURS-2026-12.md. The pitch of a voice (YIN,
// PitchTrack.h) and the end of a sentence (SentenceEnd.h), on synthetic
// signals: harmonic voices of a man and of a woman from 80 to 400 Hz, held,
// falling and rising, a noise that has no pitch, and the verdict the pitch
// and the rush's alignment give together. No FFmpeg, no disk.

#include "PitchTrack.h"
#include "SentenceEnd.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

#include "TestSupport.h"

namespace {

constexpr double kPi = 3.14159265358979323846;

// A voice-like tone: a harmonic series (the k-th partial at 1/k, up to
// 4 kHz) whose pitch glides exponentially from `startHz` to `endHz` over
// `seconds`, at `amplitude` peak, over a deterministic noise floor at
// `noise` peak.
std::vector<float> Voice(int32_t rate, double seconds, double startHz,
                         double endHz, double amplitude = 0.3,
                         double noise = 0.001) {
    const int64_t count = static_cast<int64_t>(std::llround(seconds * rate));
    std::vector<float> samples(static_cast<size_t>(count));
    double phase = 0.0;
    uint32_t state = 2463534242u;
    for (int64_t index = 0; index < count; ++index) {
        const double time = static_cast<double>(index) / rate;
        const double hz = startHz * std::pow(endHz / startHz, time / seconds);
        phase += 2.0 * kPi * hz / rate;
        double value = 0.0;
        for (int harmonic = 1; harmonic * hz < 4000.0 && harmonic <= 30;
             ++harmonic) {
            value += std::sin(harmonic * phase) / harmonic;
        }
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        const double hiss = (static_cast<double>(state) / 4294967296.0) - 0.5;
        samples[static_cast<size_t>(index)] =
            static_cast<float>((amplitude * 0.55 * value) + (noise * hiss));
    }
    return samples;
}

std::vector<float> Noise(int32_t rate, double seconds, double amplitude) {
    return Voice(rate, seconds, 100.0, 100.0, 0.0, amplitude);
}

std::vector<PitchFrame> Track(const std::vector<float>& mono, int32_t rate) {
    std::vector<PitchFrame> frames;
    std::string error;
    Check(TrackPitch(mono, rate, 0, static_cast<int64_t>(mono.size()),
                     PitchTrackSettings{}, frames, error),
          "tracked: " + error);
    return frames;
}

double VoicedShare(const std::vector<PitchFrame>& frames) {
    if (frames.empty()) {
        return 0.0;
    }
    const auto voiced =
        std::count_if(frames.begin(), frames.end(),
                      [](const PitchFrame& frame) { return frame.voiced; });
    return static_cast<double>(voiced) / static_cast<double>(frames.size());
}

double MedianHz(const std::vector<PitchFrame>& frames) {
    std::vector<double> values;
    for (const PitchFrame& frame : frames) {
        if (frame.voiced) {
            values.push_back(frame.hz);
        }
    }
    if (values.empty()) {
        return 0.0;
    }
    std::sort(values.begin(), values.end());
    return values[values.size() / 2];
}

SentenceEndMeasure Contour(const std::vector<float>& mono, int32_t rate) {
    SentenceEndMeasure measure;
    ClassifyPitchContour(Track(mono, rate), rate, PitchTrackSettings{},
                         SentenceEndThresholds{}, measure);
    return measure;
}

// Interleaved stereo of a mono signal.
std::vector<float> Stereo(const std::vector<float>& mono) {
    std::vector<float> samples;
    samples.reserve(mono.size() * 2);
    for (const float value : mono) {
        samples.push_back(value);
        samples.push_back(value);
    }
    return samples;
}

}  // namespace

int main() {
    Test("a held pitch, a man's and a woman's, at two sample rates", [] {
        for (const int32_t rate : {16000, 48000}) {
            for (const double hz : {80.0, 120.0, 200.0, 250.0, 400.0}) {
                const std::vector<PitchFrame> frames =
                    Track(Voice(rate, 0.5, hz, hz), rate);
                const double median = MedianHz(frames);
                Check(VoicedShare(frames) > 0.9,
                      std::to_string(hz) + " Hz at " + std::to_string(rate) +
                          ": voiced (" + std::to_string(VoicedShare(frames)) +
                          ")");
                Check(std::fabs(median - hz) / hz < 0.015,
                      std::to_string(hz) + " Hz at " + std::to_string(rate) +
                          " read as " + std::to_string(median));
            }
        }
    });

    Test("a noise and a silence have no pitch", [] {
        for (const int32_t rate : {16000, 48000}) {
            Check(VoicedShare(Track(Noise(rate, 0.5, 0.2), rate)) == 0.0,
                  "a loud noise is unvoiced at " + std::to_string(rate));
            Check(VoicedShare(Track(Noise(rate, 0.5, 0.0), rate)) == 0.0,
                  "a silence is unvoiced at " + std::to_string(rate));
        }
        // A voice far under the noise floor of the level gate.
        Check(VoicedShare(Track(Voice(48000, 0.5, 200, 200, 0.0005, 0.0),
                                48000)) == 0.0,
              "a voice at -70 dBFS is under the level gate");
    });

    Test("the frames cover the stretch asked, whole windows only", [] {
        const std::vector<float> mono = Voice(48000, 0.5, 200, 200);
        std::vector<PitchFrame> frames;
        std::string error;
        Check(TrackPitch(mono, 48000, 4800, 9600, PitchTrackSettings{}, frames,
                         error) &&
                  frames.size() == 10 && frames.front().centre == 4800 &&
                  frames.back().centre == 9120,
              "ten frames, 10 ms apart, from the first sample asked");
        Check(TrackPitch(mono, 48000, 0, 480, PitchTrackSettings{}, frames,
                         error) &&
                  frames.size() < 4,
              "a frame whose window would leave the signal is not made");
        PitchTrackSettings wrong;
        wrong.minimum_hz = 600;
        Check(!TrackPitch(mono, 48000, 0, 4800, wrong, frames, error),
              "a range upside down is refused");
        Check(!TrackPitch(mono, 4000, 0, 400, PitchTrackSettings{}, frames,
                          error),
              "4 kHz is refused");
    });

    Test("falling, flat and rising glides", [] {
        // -5 semitones over 0.5 s: the last 300 ms fall by about 3.
        SentenceEndMeasure falling =
            Contour(Voice(48000, 0.5, 220, 165), 48000);
        Check(falling.contour == PitchContour::Falling &&
                  falling.change_cents < -250 && falling.change_cents > -350,
              "220 -> 165 Hz falls (" + std::to_string(falling.change_cents) +
                  " cents)");
        Check(falling.start_hz > falling.end_hz && falling.end_hz > 160 &&
                  falling.end_hz < 175,
              "the fitted line ends near 165 Hz (" +
                  std::to_string(falling.end_hz) + ")");
        SentenceEndMeasure flat = Contour(Voice(48000, 0.5, 180, 180), 48000);
        Check(flat.contour == PitchContour::Flat &&
                  std::llabs(flat.change_cents) < 30,
              "a held 180 Hz is flat (" + std::to_string(flat.change_cents) +
                  " cents)");
        SentenceEndMeasure rising = Contour(Voice(48000, 0.5, 150, 200), 48000);
        Check(rising.contour == PitchContour::Rising &&
                  rising.change_cents > 250 && rising.change_cents < 350,
              "150 -> 200 Hz rises (" + std::to_string(rising.change_cents) +
                  " cents)");
        // A man's voice falling to the bottom of his range, a woman's rising.
        SentenceEndMeasure man = Contour(Voice(16000, 0.4, 120, 85), 16000);
        Check(man.contour == PitchContour::Falling,
              "120 -> 85 Hz falls (" + std::to_string(man.change_cents) +
                  " cents)");
        SentenceEndMeasure woman = Contour(Voice(16000, 0.4, 280, 380), 16000);
        Check(woman.contour == PitchContour::Rising,
              "280 -> 380 Hz rises (" + std::to_string(woman.change_cents) +
                  " cents)");
        // One semitone over the stretch is still flat.
        SentenceEndMeasure slight = Contour(
            Voice(48000, 0.5, 200, 200 * std::pow(2.0, -1.5 / 12.0)), 48000);
        Check(slight.contour == PitchContour::Flat,
              "a semitone and a half over 0.5 s is flat (" +
                  std::to_string(slight.change_cents) + " cents)");
    });

    Test("an octave error is folded back, too little voice is no contour", [] {
        std::vector<PitchFrame> frames;
        for (int index = 0; index < 20; ++index) {
            PitchFrame frame;
            frame.centre = int64_t{480} * index;
            frame.voiced = true;
            frame.hz = 200.0 - (2.0 * index);
            frames.push_back(frame);
        }
        frames[10].hz *= 2.0;
        frames[14].hz /= 2.0;
        SentenceEndMeasure measure;
        ClassifyPitchContour(frames, 48000, PitchTrackSettings{},
                             SentenceEndThresholds{}, measure);
        Check(measure.contour == PitchContour::Falling &&
                  measure.voiced_milliseconds == 200,
              "two octave errors folded, the fall kept (" +
                  std::to_string(measure.change_cents) + " cents)");
        frames.resize(4);
        ClassifyPitchContour(frames, 48000, PitchTrackSettings{},
                             SentenceEndThresholds{}, measure);
        Check(measure.contour == PitchContour::Unknown &&
                  measure.contour_unknown.find("40 ms") != std::string::npos,
              "40 ms of voice give no contour: " + measure.contour_unknown);
        ClassifyPitchContour({}, 48000, PitchTrackSettings{},
                             SentenceEndThresholds{}, measure);
        Check(measure.contour == PitchContour::Unknown,
              "no voiced frame, no contour");
    });

    Test("what follows the word in its rush", [] {
        SentenceEndWord word;
        int64_t gap = -1;
        const SentenceEndThresholds thresholds;
        Check(ClassifySentenceFollow(word, thresholds, gap) ==
                      SentenceFollow::RushEnds &&
                  gap == 0,
              "no next word: the rush ends");
        word.has_next = true;
        word.gap_after = {1, 25};
        Check(ClassifySentenceFollow(word, thresholds, gap) ==
                      SentenceFollow::Chained &&
                  gap == 40,
              "one frame later: chained");
        word.gap_after = {4, 25};
        Check(ClassifySentenceFollow(word, thresholds, gap) ==
                      SentenceFollow::Short &&
                  gap == 160,
              "160 ms: short");
        word.gap_after = {7, 25};
        Check(ClassifySentenceFollow(word, thresholds, gap) ==
                      SentenceFollow::Pause &&
                  gap == 280,
              "280 ms: a pause");
    });

    Test("the verdict, from the pitch and what follows", [] {
        using C = PitchContour;
        using F = SentenceFollow;
        using V = SentenceEndVerdict;
        Check(JudgeSentenceEnd(C::Falling, F::Pause, false) == V::Closed &&
                  JudgeSentenceEnd(C::Falling, F::RushEnds, false) == V::Closed,
              "a fall, then a pause or the rush's end: closed");
        Check(
            JudgeSentenceEnd(C::Flat, F::Chained, false) == V::Suspended &&
                JudgeSentenceEnd(C::Unknown, F::Chained, false) ==
                    V::Suspended &&
                JudgeSentenceEnd(C::Rising, F::Pause, false) == V::Suspended &&
                JudgeSentenceEnd(C::Falling, F::Pause, true) == V::Suspended,
            "chained on, a rise, or a word cut: suspended");
        Check(JudgeSentenceEnd(C::Falling, F::Chained, false) == V::Unknown &&
                  JudgeSentenceEnd(C::Flat, F::Pause, false) == V::Unknown &&
                  JudgeSentenceEnd(C::Falling, F::Short, false) == V::Unknown &&
                  JudgeSentenceEnd(C::Unknown, F::Pause, false) == V::Unknown,
              "a fall chained on, a flat pitch, a short gap: unknown");
    });

    Test("a sentence end measured on a rendered window", [] {
        // A 2 s window from 1 s on the timeline: room noise, and the word
        // over [1.4 s, 1.9 s) of the timeline.
        const auto window = [](double startHz, double endHz) {
            std::vector<float> mono = Noise(48000, 2.0, 0.002);
            const std::vector<float> word =
                Voice(48000, 0.5, startHz, endHz, 0.3, 0.0);
            for (size_t index = 0; index < word.size(); ++index) {
                mono[(48000 * 4 / 10) + index] += word[index];
            }
            return Stereo(mono);
        };
        SentenceEndWord word;
        word.text = "phrase";
        word.timeline_start = {35, 25};
        word.timeline_end = {475, 250};
        word.has_next = true;
        word.next_text = "alors";
        word.gap_after = {16, 25};
        SentenceEndMeasure measure;
        std::string error;
        const SentenceEndThresholds thresholds;
        Check(MeasureSentenceEnd(window(220, 160), 48000, {25, 25}, word,
                                 thresholds, measure, error),
              "measured: " + error);
        Check(measure.contour == PitchContour::Falling &&
                  measure.follow == SentenceFollow::Pause &&
                  measure.verdict == SentenceEndVerdict::Closed,
              "a fall and 640 ms of pause: closed (" + measure.finding + ")");
        Check(measure.finding.find("falls by") != std::string::npos &&
                  measure.finding.find("pauses 640 ms") != std::string::npos,
              "the finding gives the numbers");
        word.gap_after = {1, 25};
        MeasureSentenceEnd(window(220, 160), 48000, {25, 25}, word, thresholds,
                           measure, error);
        Check(measure.verdict == SentenceEndVerdict::Unknown,
              "the same fall chained on: unknown (" + measure.finding + ")");
        MeasureSentenceEnd(window(180, 182), 48000, {25, 25}, word, thresholds,
                           measure, error);
        Check(measure.contour == PitchContour::Flat &&
                  measure.verdict == SentenceEndVerdict::Suspended,
              "a held pitch chained on: suspended (" + measure.finding + ")");
        word.gap_after = {16, 25};
        MeasureSentenceEnd(window(160, 230), 48000, {25, 25}, word, thresholds,
                           measure, error);
        Check(measure.contour == PitchContour::Rising &&
                  measure.verdict == SentenceEndVerdict::Suspended,
              "a rise before a pause: suspended (" + measure.finding + ")");
        // The window's noise alone where the word should be.
        word.timeline_start = {25, 25};
        word.timeline_end = {30, 25};
        MeasureSentenceEnd(window(220, 160), 48000, {25, 25}, word, thresholds,
                           measure, error);
        Check(measure.contour == PitchContour::Unknown &&
                  measure.verdict == SentenceEndVerdict::Unknown,
              "a stretch of room: no contour (" + measure.finding + ")");
        word.timeline_start = {10, 25};
        word.timeline_end = {20, 25};
        MeasureSentenceEnd(window(220, 160), 48000, {25, 25}, word, thresholds,
                           measure, error);
        Check(measure.contour_unknown.find("outside") != std::string::npos,
              "a word before the window: said so");
        const std::string text = SentenceEndValue(measure).Dump();
        Check(text.find("\"verdict\":\"unknown\"") != std::string::npos &&
                  text.find("\"next_word\":\"alors\"") != std::string::npos,
              "serialized: " + text);
        Check(!MeasureSentenceEnd(window(220, 160), 0, {25, 25}, word,
                                  thresholds, measure, error),
              "a window without a sample rate is refused");
    });

    if (failures == 0) {
        std::cout << "All pitch track tests passed\n";
    }
    return failures == 0 ? 0 : 1;
}
