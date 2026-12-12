#include "CutMeasure.h"

#include "BeatDetection.h"
#include "FfmpegPipe.h"
#include "Json.h"
#include "SourceGrid.h"
#include "TempoGrid.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
}

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <map>
#include <numeric>
#include <sstream>

using mcp_json::Value;

namespace {

Value TimeValue(const RationalTime& time) {
    Value value = Value::MakeObject();
    value.Set("value", Value::MakeInt(time.value));
    value.Set("rate", Value::MakeInt(time.rate));
    return value;
}

Value RateValue(const MediaRate& rate) {
    Value value = Value::MakeObject();
    value.Set("num", Value::MakeInt(rate.num));
    value.Set("den", Value::MakeInt(rate.den));
    return value;
}

// |a - b| <= tolerance, exactly.
bool Within(const RationalTime& a, const RationalTime& b,
            const RationalTime& tolerance) {
    const __int128 left =
        static_cast<__int128>(a.value) * b.rate * tolerance.rate -
        static_cast<__int128>(b.value) * a.rate * tolerance.rate;
    const __int128 right =
        static_cast<__int128>(tolerance.value) * a.rate * b.rate;
    return (left < 0 ? -left : left) <= right;
}

long double Seconds(const RationalTime& time) {
    return static_cast<long double>(time.value) / time.rate;
}

// A time of the stream's time base, from the first picture.
RationalTime StreamTime(int64_t pts, int64_t origin, const MediaRate& base) {
    return RationalTime(
        static_cast<int64_t>(static_cast<__int128>(pts - origin) * base.num),
        base.den);
}

// The time of frame `frame` on a grid of `rate` frames per second.
RationalTime GridTime(int64_t frame, const MediaRate& rate) {
    // frame * den / num seconds: `frame * den` ticks of 1/num s.
    return RationalTime(frame * rate.den, rate.num);
}

int64_t Gcd(int64_t a, int64_t b) {
    a = a < 0 ? -a : a;
    b = b < 0 ? -b : b;
    while (b != 0) {
        const int64_t t = a % b;
        a = b;
        b = t;
    }
    return a == 0 ? 1 : a;
}

Value RatioValue(__int128 numerator, __int128 denominator) {
    Value value = Value::MakeObject();
    if (denominator == 0 || numerator > INT64_MAX || denominator > INT64_MAX) {
        value.Set("numerator", Value::MakeInt(0));
        value.Set("denominator", Value::MakeInt(1));
        return value;
    }
    const int64_t n = static_cast<int64_t>(numerator);
    const int64_t d = static_cast<int64_t>(denominator);
    const int64_t g = Gcd(n, d);
    value.Set("numerator", Value::MakeInt(n / g));
    value.Set("denominator", Value::MakeInt(d / g));
    return value;
}

// The share of [from, to] that lies within `tolerance` of a mark, per mille:
// how often a cut placed anywhere would land on one.
int64_t CoveredPermille(const std::vector<RationalTime>& marks,
                        const RationalTime& tolerance, long double from,
                        long double to) {
    if (!(to > from)) return 0;
    const long double half = Seconds(tolerance);
    long double covered = 0.0L, reach = from;
    for (const RationalTime& mark : marks) {
        const long double begin = std::max(from, Seconds(mark) - half);
        const long double end = std::min(to, Seconds(mark) + half);
        if (end <= reach) continue;
        covered += end - std::max(begin, reach);
        reach = end;
    }
    return static_cast<int64_t>(std::llround(covered / (to - from) * 1000.0L));
}

const char* const kNotSeen[] = {
    "a whip pan, a zoom, a spin or a shake that hides a cut is not named: it "
    "reads as a cut or an effect",
    "a jump cut that skips fewer than five frames of the same take is "
    "mostly not seen, and one of a moving subject may not be",
    "light that changes on one shot can read as a cut when it washes the "
    "picture out or lights only part of it (a flash or a light leak on old "
    "film)",
    "a fast camera move inside one shot (the camera swung round, a tilt out "
    "of the dark) or something passing in front of the lens can read as a "
    "slide, a wipe, a fade or a blur"};

}  // namespace

CutsOnMarks CountCutsOnMarks(const std::vector<RationalTime>& cuts,
                             const std::vector<RationalTime>& marks,
                             const RationalTime& tolerance) {
    CutsOnMarks result;
    result.cuts = static_cast<int64_t>(cuts.size());
    for (const RationalTime& cut : cuts) {
        const auto after = std::lower_bound(marks.begin(), marks.end(), cut);
        bool on = false;
        if (after != marks.end() && Within(cut, *after, tolerance)) on = true;
        if (after != marks.begin() && Within(cut, *(after - 1), tolerance))
            on = true;
        result.on_marks += on;
    }
    return result;
}

bool ReadVideoTimestamps(const std::string& path, VideoTimestamps& output,
                         std::string& error) {
    output = VideoTimestamps{};
    av_log_set_level(AV_LOG_ERROR);
    AVFormatContext* format = nullptr;
    if (avformat_open_input(&format, path.c_str(), nullptr, nullptr) < 0) {
        error = "unable to open " + path;
        return false;
    }
    if (avformat_find_stream_info(format, nullptr) < 0) {
        avformat_close_input(&format);
        error = "unable to read the streams of " + path;
        return false;
    }
    // The first video stream that is not a cover picture: FFmpeg's 0:V:0,
    // the one DecodeShotFrameTrack reads.
    int video = -1, audio = -1;
    for (unsigned index = 0; index < format->nb_streams; ++index) {
        const AVStream* stream = format->streams[index];
        const AVMediaType type = stream->codecpar->codec_type;
        if (type == AVMEDIA_TYPE_VIDEO && video < 0 &&
            !(stream->disposition & AV_DISPOSITION_ATTACHED_PIC))
            video = static_cast<int>(index);
        if (type == AVMEDIA_TYPE_AUDIO && audio < 0)
            audio = static_cast<int>(index);
    }
    if (video < 0) {
        avformat_close_input(&format);
        error = "no video stream in " + path;
        return false;
    }
    const AVRational base = format->streams[video]->time_base;
    output.time_base = {base.num, base.den};
    // The sound's first decoded sample: its packets may start before it
    // (an encoder's priming samples, which the decoder drops and accounts
    // for in the frame's timestamp).
    AVCodecContext* decoder = nullptr;
    if (audio >= 0) {
        const AVCodec* codec =
            avcodec_find_decoder(format->streams[audio]->codecpar->codec_id);
        if (codec != nullptr) {
            decoder = avcodec_alloc_context3(codec);
            if (decoder == nullptr ||
                avcodec_parameters_to_context(
                    decoder, format->streams[audio]->codecpar) < 0 ||
                avcodec_open2(decoder, codec, nullptr) < 0) {
                avcodec_free_context(&decoder);
            }
        }
    }
    AVPacket* packet = av_packet_alloc();
    AVFrame* frame = av_frame_alloc();
    bool audioFound = false;
    int64_t audioPts = 0;
    while (packet != nullptr && av_read_frame(format, packet) >= 0) {
        if (packet->stream_index == video &&
            !(packet->flags & AV_PKT_FLAG_DISCARD)) {
            output.pts.push_back(packet->pts != AV_NOPTS_VALUE ? packet->pts
                                                               : packet->dts);
        } else if (packet->stream_index == audio && decoder != nullptr &&
                   !audioFound && frame != nullptr) {
            if (avcodec_send_packet(decoder, packet) >= 0 &&
                avcodec_receive_frame(decoder, frame) >= 0) {
                const int64_t pts = frame->best_effort_timestamp;
                if (pts != AV_NOPTS_VALUE) {
                    audioFound = true;
                    audioPts = pts;
                }
            }
        }
        av_packet_unref(packet);
    }
    av_frame_free(&frame);
    av_packet_free(&packet);
    if (audioFound && !output.pts.empty()) {
        const AVRational audioBase = format->streams[audio]->time_base;
        const int64_t first =
            *std::min_element(output.pts.begin(), output.pts.end());
        // first sample time - first picture time, exactly, on the
        // smallest rate both are exact on
        const __int128 commonRate = std::lcm<int64_t>(base.den, audioBase.den);
        if (commonRate <= INT32_MAX) {
            const __int128 audioValue = static_cast<__int128>(audioPts) *
                                        audioBase.num *
                                        (commonRate / audioBase.den);
            const __int128 videoValue = static_cast<__int128>(first) *
                                        base.num * (commonRate / base.den);
            output.audio_offset =
                RationalTime(static_cast<int64_t>(audioValue - videoValue),
                             static_cast<int32_t>(commonRate));
        }
        output.has_audio = true;
    } else if (audio >= 0) {
        output.has_audio = true;
    }
    avcodec_free_context(&decoder);
    avformat_close_input(&format);
    // Packets come in decoding order; pictures are shown in timestamp order.
    std::sort(output.pts.begin(), output.pts.end());
    return true;
}

bool DecodeShotFrameTrack(const CutMeasureMedia& media,
                          const std::string& ffmpegPath,
                          MediaTaskContext& context, ShotFrameTrack& track,
                          std::string& error) {
    track = ShotFrameTrack{};
    if (media.rate.num <= 0 || media.rate.den <= 0) {
        error = "the media has no frame rate";
        return false;
    }
    ShotThumbnailSize(media.width, media.height, track.width, track.height);
    track.frames_per_second =
        static_cast<double>(media.rate.num) / media.rate.den;
    const size_t frameBytes =
        static_cast<size_t>(track.width) * track.height * 3;
    const long double expected = std::max<long double>(
        1.0L, Seconds(media.duration) * track.frames_per_second);
    // Every decoded picture, passed through (no `fps`, no duplicate frame
    // filling a hole of a variable-rate file), at the thumbnail size. The
    // scale converts to RGB after reducing, as the original's decode did.
    return ReadFfmpegRawFrames(
        {ffmpegPath,
         "-hide_banner",
         "-loglevel",
         "error",
         "-nostdin",
         "-i",
         media.path,
         "-map",
         "0:V:0",
         "-an",
         "-sn",
         "-fps_mode",
         "passthrough",
         "-vf",
         "scale=" + std::to_string(track.width) + ":" +
             std::to_string(track.height) + ":flags=area",
         "-f",
         "rawvideo",
         "-pix_fmt",
         "rgb24",
         "pipe:1"},
        frameBytes,
        [&](const uint8_t* pixels) {
            AppendShotFrame(track, pixels);
            if (track.frames() % 25 == 0)
                context.SetProgress(
                    std::min(0.8L, 0.8L * track.frames() / expected),
                    std::to_string(track.frames()) + " images");
        },
        error);
}

bool MeasureCuts(const std::string& mediaId, const CutMeasureMedia& media,
                 const std::string& beatsCachePath,
                 const CutMeasureSettings& settings, MediaTaskContext& context,
                 std::string& report, std::string& error) {
    VideoTimestamps stamps;
    if (!ReadVideoTimestamps(media.path, stamps, error)) return false;
    ShotFrameTrack track;
    if (!DecodeShotFrameTrack(media, settings.ffmpeg_path, context, track,
                              error))
        return false;
    const int64_t n = track.frames();
    if (n == 0) {
        error = "no picture decoded from " + media.path;
        return false;
    }
    const std::vector<DetectedShot> shots =
        DetectShots(track, settings.detection);

    // Times: the stream's own when there is one per decoded picture, the
    // counting grid otherwise (and said so).
    const bool fromStream = static_cast<int64_t>(stamps.pts.size()) == n;
    const int64_t origin = fromStream ? stamps.pts.front() : 0;
    const auto timeOf = [&](int64_t frame) -> RationalTime {
        if (fromStream && frame < n)
            return StreamTime(stamps.pts[frame], origin, stamps.time_base);
        if (fromStream) {
            // past the last picture: one counting step after it
            const RationalTime last =
                StreamTime(stamps.pts[n - 1], origin, stamps.time_base);
            return last.add(
                RationalTime(media.rate.den * (frame - n + 1), media.rate.num));
        }
        return GridTime(frame, media.rate);
    };
    const auto gridFrameOf = [&](int64_t frame) -> int64_t {
        if (!fromStream || frame >= n) return frame;
        return SourceGridStep(stamps.pts[frame], origin, stamps.time_base,
                              media.rate);
    };
    const RationalTime total = timeOf(n);

    Value root = Value::MakeObject();
    root.Set("media_id", Value::MakeString(mediaId));
    root.Set("version", Value::MakeInt(kCutMeasureVersion));
    root.Set("frames", Value::MakeInt(n));
    root.Set("rate", RateValue(media.rate));
    root.Set("timestamps", Value::MakeString(fromStream ? "stream" : "grid"));
    root.Set("duration", TimeValue(total));

    Value list = Value::MakeArray();
    std::map<std::string, int64_t> kinds;
    std::vector<RationalTime> lengths;
    std::vector<RationalTime> cutTimes;
    for (const DetectedShot& shot : shots) {
        Value item = Value::MakeObject();
        const RationalTime start = timeOf(shot.first_frame);
        const RationalTime end = timeOf(shot.end_frame);
        const RationalTime length = end.sub(start);
        lengths.push_back(length);
        item.Set("first_frame", Value::MakeInt(shot.first_frame));
        item.Set("end_frame", Value::MakeInt(shot.end_frame));
        item.Set("source_frame", Value::MakeInt(gridFrameOf(shot.first_frame)));
        item.Set("start", TimeValue(start));
        item.Set("duration", TimeValue(length));
        if (shot.transition.kind != ShotTransitionKind::Start) {
            const std::string kind =
                ShotTransitionKindName(shot.transition.kind);
            ++kinds[kind];
            cutTimes.push_back(start);
            Value transition = Value::MakeObject();
            transition.Set("kind", Value::MakeString(kind));
            const int64_t first = std::max<int64_t>(
                0, std::min(shot.transition.first_frame, shot.first_frame - 1));
            const int64_t last =
                std::max(shot.transition.last_frame, shot.first_frame);
            transition.Set("first_frame", Value::MakeInt(first));
            transition.Set("last_frame", Value::MakeInt(last));
            // From the last picture of the old shot to the first that is
            // wholly the new one: one frame for a cut.
            transition.Set("duration",
                           TimeValue(timeOf(last).sub(timeOf(first))));
            if (!shot.transition.via.empty())
                transition.Set("via", Value::MakeString(shot.transition.via));
            if (!shot.transition.direction.empty())
                transition.Set("direction",
                               Value::MakeString(shot.transition.direction));
            if (!shot.transition.mode.empty())
                transition.Set("mode", Value::MakeString(shot.transition.mode));
            transition.Set(
                "strength_permille",
                Value::MakeInt(std::llround(
                    std::clamp(shot.boundary_strength, 0.0, 1.0) * 1000.0)));
            item.Set("transition", std::move(transition));
        }
        if (!shot.still_changes.empty()) {
            Value changes = Value::MakeArray();
            for (int64_t frame : shot.still_changes)
                changes.Push(Value::MakeInt(frame));
            item.Set("still_changes", std::move(changes));
        }
        list.Push(std::move(item));
    }
    root.Set("shots", std::move(list));
    const int64_t cuts = static_cast<int64_t>(shots.size()) - 1;
    root.Set("cuts", Value::MakeInt(cuts));
    Value kindCounts = Value::MakeObject();
    for (const auto& [kind, count] : kinds)
        kindCounts.Set(kind, Value::MakeInt(count));
    root.Set("transitions", std::move(kindCounts));
    root.Set(
        "cuts_per_minute",
        RatioValue(static_cast<__int128>(cuts) * 60 * total.rate, total.value));

    // Shot lengths: the five nearest-rank quantiles, exact, and a count per
    // band of a doubling width.
    std::vector<RationalTime> sorted = lengths;
    std::sort(sorted.begin(), sorted.end());
    Value spread = Value::MakeObject();
    const auto rank = [&](int64_t percent) {
        const int64_t count = static_cast<int64_t>(sorted.size());
        const int64_t index =
            std::clamp<int64_t>((percent * count + 99) / 100 - 1, 0, count - 1);
        return sorted[index];
    };
    spread.Set("shortest", TimeValue(sorted.front()));
    spread.Set("quartile_1", TimeValue(rank(25)));
    spread.Set("median", TimeValue(rank(50)));
    spread.Set("quartile_3", TimeValue(rank(75)));
    spread.Set("longest", TimeValue(sorted.back()));
    Value bands = Value::MakeArray();
    const RationalTime limits[] = {{1, 2}, {1, 1}, {2, 1}, {4, 1}, {8, 1}};
    size_t cursor = 0;
    for (const RationalTime& limit : limits) {
        int64_t count = 0;
        while (cursor < sorted.size() && sorted[cursor] < limit) {
            ++count;
            ++cursor;
        }
        Value band = Value::MakeObject();
        band.Set("shorter_than", TimeValue(limit));
        band.Set("shots", Value::MakeInt(count));
        bands.Push(std::move(band));
    }
    Value rest = Value::MakeObject();
    rest.Set("shorter_than", Value::MakeNull());
    rest.Set("shots",
             Value::MakeInt(static_cast<int64_t>(sorted.size() - cursor)));
    bands.Push(std::move(rest));
    spread.Set("bands", std::move(bands));
    root.Set("shot_lengths", std::move(spread));

    // The music: the cuts against the attacks of the sound and, when a
    // tempo grid fits, against its beats.
    Value music = Value::MakeObject();
    const RationalTime tolerance(
        media.rate.den * settings.beat_tolerance_frames, media.rate.num);
    if (!media.has_audio && !stamps.has_audio) {
        music.Set("status", Value::MakeString("no_sound"));
    } else {
        std::string beatsError;
        BeatDetectionResult beats;
        bool loaded = false;
        if (std::filesystem::exists(beatsCachePath))
            loaded = LoadAudioBeats(beatsCachePath, beats, beatsError);
        if (!loaded) {
            context.SetProgress(0.85, "analyse musicale");
            BeatDetectionSettings beatSettings;
            beatSettings.ffmpeg_path = settings.ffmpeg_path;
            loaded =
                DetectAudioBeats(media.path, beatsCachePath, media.duration,
                                 beatSettings, context, beatsError) &&
                LoadAudioBeats(beatsCachePath, beats, beatsError);
        }
        if (!loaded) {
            music.Set("status", Value::MakeString("unreadable"));
            music.Set("detail", Value::MakeString(beatsError));
        } else {
            music.Set("status", Value::MakeString("measured"));
            music.Set("tolerance", TimeValue(tolerance));
            // The cuts in the sound's time: its first sample is time zero.
            std::vector<RationalTime> soundCuts;
            for (const RationalTime& cut : cutTimes)
                soundCuts.push_back(cut.sub(stamps.audio_offset));
            std::vector<RationalTime> onsets;
            for (const AudioOnset& onset : beats.onsets)
                onsets.push_back(onset.time);
            std::sort(onsets.begin(), onsets.end());
            music.Set("onsets",
                      Value::MakeInt(static_cast<int64_t>(onsets.size())));
            const long double soundEnd =
                Seconds(total) - Seconds(stamps.audio_offset);
            CutsOnMarks onAttacks =
                CountCutsOnMarks(soundCuts, onsets, tolerance);
            onAttacks.chance_permille =
                CoveredPermille(onsets, tolerance, 0.0L, soundEnd);
            Value attacks = Value::MakeObject();
            attacks.Set("cuts", Value::MakeInt(onAttacks.cuts));
            attacks.Set("on_attack", Value::MakeInt(onAttacks.on_marks));
            attacks.Set("chance_permille",
                        Value::MakeInt(onAttacks.chance_permille));
            music.Set("cuts_on_attacks", std::move(attacks));

            const RationalTime soundLength(
                static_cast<int64_t>(std::llround(soundEnd * 1000.0L)), 1000);
            const TempoGrid grid =
                FitTempoGrid(beats.onsets, RationalTime(0, 1),
                             std::max(soundLength, RationalTime(1, 1000)),
                             TempoGridSettings{}, TempoBarSettings{});
            Value tempo = Value::MakeObject();
            tempo.Set("status",
                      Value::MakeString(TempoGridStatusName(grid.status)));
            if (!grid.refusal.empty())
                tempo.Set("refusal", Value::MakeString(grid.refusal));
            if (grid.status == TempoGridStatus::Fitted &&
                grid.period_samples > 0 && grid.sample_rate > 0 &&
                grid.first_index <= grid.last_index) {
                tempo.Set("bpm", Value::MakeDouble(grid.bpm()));
                tempo.Set("period_samples",
                          Value::MakeInt(grid.period_samples));
                tempo.Set("sample_rate", Value::MakeInt(grid.sample_rate));
                std::vector<RationalTime> beatTimes;
                for (int64_t index = grid.first_index; index <= grid.last_index;
                     ++index)
                    beatTimes.push_back(RationalTime(
                        grid.phase_samples + index * grid.period_samples,
                        grid.sample_rate));
                // Only the cuts inside the stretch the grid covers: outside
                // it there is no beat to land on.
                std::vector<RationalTime> covered;
                const RationalTime firstBeat = beatTimes.front();
                const RationalTime lastBeat = beatTimes.back();
                for (const RationalTime& cut : soundCuts)
                    if (Within(cut, firstBeat, tolerance) ||
                        Within(cut, lastBeat, tolerance) ||
                        (firstBeat < cut && cut < lastBeat))
                        covered.push_back(cut);
                CutsOnMarks onBeats =
                    CountCutsOnMarks(covered, beatTimes, tolerance);
                onBeats.chance_permille =
                    CoveredPermille(beatTimes, tolerance, Seconds(firstBeat),
                                    Seconds(lastBeat));
                Value onGrid = Value::MakeObject();
                onGrid.Set("cuts", Value::MakeInt(onBeats.cuts));
                onGrid.Set("on_beat", Value::MakeInt(onBeats.on_marks));
                onGrid.Set("chance_permille",
                           Value::MakeInt(onBeats.chance_permille));
                tempo.Set("cuts_on_beats", std::move(onGrid));
            }
            music.Set("tempo", std::move(tempo));
        }
    }
    root.Set("music", std::move(music));
    Value notSeen = Value::MakeArray();
    for (const char* text : kNotSeen) notSeen.Push(Value::MakeString(text));
    root.Set("not_seen", std::move(notSeen));
    context.SetProgress(1.0, "");
    report = root.Dump();
    return true;
}

std::string CutMeasureCacheContents(const std::string& report,
                                    int64_t fileSize) {
    return "{\"version\":" + std::to_string(kCutMeasureVersion) +
           ",\"file_size\":" + std::to_string(fileSize) +
           ",\"report\":" + report + "}\n";
}

bool ReadCutMeasureCache(const std::string& path, int64_t fileSize,
                         std::string& report) {
    std::ifstream input(path, std::ios::binary);
    if (!input) return false;
    std::stringstream buffer;
    buffer << input.rdbuf();
    Value root;
    std::string error;
    if (!Value::Parse(buffer.str(), root, error) || !root.IsObject())
        return false;
    int64_t version = 0, size = -1;
    const Value* versionValue = root.Find("version");
    const Value* sizeValue = root.Find("file_size");
    const Value* reportValue = root.Find("report");
    if (versionValue == nullptr || !versionValue->AsInt64(version) ||
        version != kCutMeasureVersion || sizeValue == nullptr ||
        !sizeValue->AsInt64(size) || size != fileSize ||
        reportValue == nullptr || !reportValue->IsObject())
        return false;
    report = reportValue->Dump();
    return true;
}
