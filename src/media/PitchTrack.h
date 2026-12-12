#pragma once

// RT5 -- docs/roadmap/RETOURS-2026-12.md. The pitch of a voice, frame by
// frame, so that the engine can say whether a sentence falls to its end
// where the montage stops it (SentenceEnd.h).
//
// WHY THIS FILE EXISTS. An agent does not hear a voice rise or fall. On a
// series of interviews, two films ended on a last word that was whole while
// the voice stayed up -- the sentence went on in the rush -- and the person
// who signs the films had to say "laisse-la finir sa phrase". Nothing in the
// engine measured the pitch of a voice.
//
// WHAT IT MEASURES. YIN (A. de Cheveigne and H. Kawahara, "YIN, a
// fundamental frequency estimator for speech and music", JASA 111(4),
// 2002): the difference of a frame with itself shifted by every lag in the
// voice's range, normalised by its cumulative mean, the first dip under an
// absolute threshold taken as the period and refined by a parabola. No
// dependency and no model: the same samples give the same pitches.
//
// WHAT IT IS NOT. A period found in a signal, not what a listener hears.
// Creak at the end of a phrase, a breathy voice or a whisper read as
// unvoiced; music under the voice can lend it its own pitch. The caller
// says so beside every number it reports.
//
// Portable: no FFmpeg, no AppKit (tests/pitch_track_tests.cc).

#include <cstdint>
#include <string>
#include <vector>

struct PitchTrackSettings {
    // The range searched. 60 Hz lies under the lowest speaking voice of a
    // man, 500 Hz over the highest of a woman (speaking, not singing).
    int32_t minimum_hz = 60;
    int32_t maximum_hz = 500;
    // One estimate every hop.
    int32_t hop_milliseconds = 10;
    // YIN's absolute threshold: the first lag whose normalised difference
    // dips under it is the period. The paper's own value, 0.10, measured
    // on clean speech; 0.15 tolerates a little room noise.
    double threshold = 0.15;
    // A frame is voiced when the normalised difference at its period lies
    // at or under this -- a deterministic noise sits near 1 at every lag,
    // a voice well under 0.3 -- and when its level reaches
    // `minimum_level_dbfs`: silence has no period.
    double voicing_threshold = 0.35;
    int32_t minimum_level_dbfs = -60;
};

struct PitchFrame {
    // The sample at the centre of the frame, in the signal given.
    int64_t centre = 0;
    bool voiced = false;
    // The frequency of the period found, in Hz; 0 when unvoiced.
    double hz = 0.0;
    // The normalised difference at that period: 0 for a perfect period,
    // about 1 for noise.
    double aperiodicity = 1.0;
    // The frame's level, whole dBFS.
    int32_t level_dbfs = -120;
};

// The pitch of `mono` (samples at `sampleRate`, any rate from 8 kHz) over
// [first, end): one frame every hop, centred at first, first + hop...,
// those whose analysis window lies wholly inside the signal. A signal
// sampled at 32 kHz or more is first averaged down to about 16 kHz, which
// keeps every partial of the range searched. Refuses a range that is not
// 20 to 2000 Hz, a hop that is not 1 to 100 ms, and thresholds outside
// (0, 1].
bool TrackPitch(const std::vector<float>& mono, int32_t sampleRate,
                int64_t first, int64_t end, const PitchTrackSettings& settings,
                std::vector<PitchFrame>& frames, std::string& error);

// The number of samples an analysis frame spans at `sampleRate`, centred on
// its centre: what a caller must hold on either side of a stretch for its
// first and last frames to be measured.
int64_t PitchFrameSpan(int32_t sampleRate, const PitchTrackSettings& settings);
