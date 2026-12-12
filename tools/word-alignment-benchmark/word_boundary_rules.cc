// MS1 -- docs/roadmap/MESURE-2026-11.md. The engine's own word boundary
// rules (ResolveWordBoundaries, WordBoundaries.h) run on words and audio from
// outside a project, so that a bench can score them against a hand-checked
// reference without porting them: a port would measure the port.
//
// The envelope is built the way GenerateSpeechOnset builds it, from the same
// pure functions: 16 kHz mono signed 16-bit samples (decoded by the caller
// with GenerateSpeechOnset's FFmpeg arguments), one WindowRmsLevel per 20 ms
// window, a trailing partial window dropped, the speech level at the 90th
// percentile and the noise floor at the 5th.
//
// Usage: word_boundary_rules <samples.s16le> <rate_num> <rate_den> <words.tsv>
// where each line of words.tsv is
// "<first_frame>\t<end_frame>\t<aligned_first_frame>\t<text>" on the source's
// frame grid, the aligned first frame being the aligner's own start before
// the cache's frame policy moved it (MS2; the first frame when it did not).
// Prints the envelope's two levels on one line, then one tab-separated line per
// word: index, entry frame, exit frame, entry rule, exit rule, voiced (0 or 1).

#include "SpeechOnset.h"
#include "Transcription.h"
#include "WordBoundaries.h"

#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <iterator>
#include <sstream>
#include <string>
#include <vector>

namespace {

constexpr uint32_t kWindowsPerSecond = 50;
constexpr uint32_t kSampleRate = 16000;

bool ReadSamples(const std::string& path, std::vector<int16_t>& samples) {
    std::ifstream file(path, std::ios::binary);
    if (!file) return false;
    const std::vector<char> bytes((std::istreambuf_iterator<char>(file)),
                                  std::istreambuf_iterator<char>());
    samples.resize(bytes.size() / sizeof(int16_t));
    for (size_t index = 0; index < samples.size(); ++index) {
        const auto low = static_cast<uint8_t>(bytes[2 * index]);
        const auto high = static_cast<uint8_t>(bytes[2 * index + 1]);
        samples[index] = static_cast<int16_t>(low | (high << 8));
    }
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc != 5) {
        std::cerr << "usage: word_boundary_rules <samples.s16le> <rate_num> "
                     "<rate_den> <words.tsv>\n";
        return 2;
    }
    std::vector<int16_t> samples;
    if (!ReadSamples(argv[1], samples)) {
        std::cerr << "cannot read " << argv[1] << "\n";
        return 1;
    }
    const MediaRate rate{std::stoi(argv[2]), std::stoi(argv[3])};

    SpeechOnsetReport envelope;
    envelope.media_id = "bench";
    envelope.windows_per_second = kWindowsPerSecond;
    envelope.decode_sample_rate = kSampleRate;
    const size_t windowSamples = kSampleRate / kWindowsPerSecond;
    for (size_t offset = 0; offset + windowSamples <= samples.size();
         offset += windowSamples)
        envelope.levels.push_back(
            WindowRmsLevel(samples.data() + offset, windowSamples));
    if (envelope.levels.empty()) {
        std::cerr << "no analysis window in " << argv[1] << "\n";
        return 1;
    }
    envelope.speech_level = SpeechLevelPercentile(envelope.levels, 90);
    envelope.noise_floor = SpeechLevelPercentile(envelope.levels, 5);

    Transcript transcript;
    transcript.media_id = envelope.media_id;
    transcript.source_rate = rate;
    transcript.word_timing = "mfa";
    std::ifstream words(argv[4]);
    if (!words) {
        std::cerr << "cannot read " << argv[4] << "\n";
        return 1;
    }
    std::string line;
    while (std::getline(words, line)) {
        if (line.empty()) continue;
        std::istringstream fields(line);
        int64_t first = 0;
        int64_t end = 0;
        int64_t alignedFirst = 0;
        std::string text;
        fields >> first >> end >> alignedFirst;
        std::getline(fields >> std::ws, text);
        transcript.words.push_back({text,
                                    RationalTime{first * rate.den, rate.num},
                                    RationalTime{end * rate.den, rate.num}});
        if (alignedFirst < first)
            transcript.words.back().aligned_start =
                RationalTime{alignedFirst * rate.den, rate.num};
    }

    std::vector<WordBoundary> boundaries;
    std::string error;
    if (!ResolveWordBoundaries(transcript, &envelope, SpeechOnsetThresholds{},
                               WordBoundaryRules{}, boundaries, error)) {
        std::cerr << error << "\n";
        return 1;
    }
    std::printf("%lld\t%lld\n", static_cast<long long>(envelope.speech_level),
                static_cast<long long>(envelope.noise_floor));
    for (const WordBoundary& boundary : boundaries)
        std::printf("%zu\t%lld\t%lld\t%s\t%s\t%d\n", boundary.index,
                    static_cast<long long>(boundary.entry_frame),
                    static_cast<long long>(boundary.exit_frame),
                    boundary.entry_rule.c_str(), boundary.exit_rule.c_str(),
                    boundary.voiced ? 1 : 0);
    return 0;
}
