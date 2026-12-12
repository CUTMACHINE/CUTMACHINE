#include "DeliveryFormat.h"

#include "Timeline.h"
#include "TimelineTranscription.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
}

#include <algorithm>
#include <cerrno>
#include <limits>
#include <memory>

namespace {

void Issue(DeliveryFormat& report, const std::string& issue) {
    if (std::find(report.issues.begin(), report.issues.end(), issue) ==
        report.issues.end()) {
        report.issues.push_back(issue);
    }
}

bool OnGrid(int64_t ticks, AVRational base, int64_t frame, MediaRate rate,
            int toleranceHalfTicks = 1) {
    const __int128 actual = static_cast<__int128>(ticks) * base.num * rate.num;
    const __int128 expected =
        static_cast<__int128>(frame) * rate.den * base.den;
    const __int128 delta =
        actual >= expected ? actual - expected : expected - actual;
    return delta * 2 <= static_cast<__int128>(base.num) * rate.num *
                            toleranceHalfTicks &&
           delta * 2 < static_cast<__int128>(rate.den) * base.den;
}

using mcp_json::Value;

Value Rate(MediaRate rate) {
    Value value = Value::MakeObject();
    value.Set("num", Value::MakeInt(rate.num));
    value.Set("den", Value::MakeInt(rate.den));
    return value;
}

}  // namespace

bool InspectDeliveryFormat(const Document& document,
                           const std::filesystem::path& projectDirectory,
                           const std::string& path, DeliveryFormat& report,
                           std::string& error) {
    report = {};
    error.clear();
    const MediaRate rate = document.sequence.frame_rate;
    if (rate.num <= 0 || rate.den <= 0) {
        error = "invalid delivery frame rate";
        return false;
    }
    int64_t expectedFrames = 0;
    try {
        const RationalTime duration = Timeline(document).Duration();
        const __int128 numerator =
            static_cast<__int128>(duration.value) * rate.num;
        const __int128 denominator =
            static_cast<__int128>(duration.rate) * rate.den;
        if (numerator <= 0 || numerator % denominator != 0 ||
            numerator / denominator > std::numeric_limits<int64_t>::max()) {
            error = "delivery duration must contain whole sequence frames";
            return false;
        }
        expectedFrames = static_cast<int64_t>(numerator / denominator);
    } catch (const std::exception& exception) {
        error = exception.what();
        return false;
    }
    TimelineAudioPlan audio;
    if (!BuildTimelineAudioPlan(document,
                                projectDirectory / "project.cutmachine.json",
                                audio, error, true)) {
        return false;
    }
    report.audio_expected = audio.audio_clips > 0;

    AVFormatContext* opened = nullptr;
    if (avformat_open_input(&opened, path.c_str(), nullptr, nullptr) < 0) {
        error = "cannot open delivered file: " + path;
        return false;
    }
    const auto close = [](AVFormatContext* value) {
        avformat_close_input(&value);
    };
    const std::unique_ptr<AVFormatContext, decltype(close)> format(opened,
                                                                   close);
    if (avformat_find_stream_info(opened, nullptr) < 0) {
        error = "cannot read delivered streams: " + path;
        return false;
    }
    const int video =
        av_find_best_stream(opened, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    const int audioStream =
        av_find_best_stream(opened, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
    report.has_audio = audioStream >= 0;
    report.measured = true;
    // Movie duration may be rounded to a millisecond by the container.
    // It includes audio tails that do not add any decoded video frames.
    if (opened->duration != AV_NOPTS_VALUE &&
        !OnGrid(opened->duration, {1, AV_TIME_BASE}, expectedFrames, rate,
                2000)) {
        Issue(report, "container_duration");
    }
    if (report.audio_expected && !report.has_audio) {
        Issue(report, "audio_missing");
    }
    if (video < 0) {
        Issue(report, "video_missing");
        return true;
    }
    const AVStream* stream = opened->streams[video];
    const AVRational base = stream->time_base;
    if (base.num <= 0 || base.den <= 0) {
        error = "delivered video has no usable time base";
        return false;
    }
    report.width = stream->codecpar->width;
    report.height = stream->codecpar->height;
    report.time_base = {base.num, base.den};
    if (static_cast<__int128>(base.num) * rate.num >
        static_cast<__int128>(base.den) * rate.den) {
        Issue(report, "time_base_precision");
    }
    const AVRational declared = stream->avg_frame_rate.num > 0
                                    ? stream->avg_frame_rate
                                    : stream->r_frame_rate;
    report.frame_rate = {declared.num, declared.den};
    if (report.width != document.sequence.width ||
        report.height != document.sequence.height) {
        Issue(report, "dimensions");
    }
    const AVRational aspect = stream->sample_aspect_ratio.num > 0
                                  ? stream->sample_aspect_ratio
                                  : stream->codecpar->sample_aspect_ratio;
    if (aspect.num > 0 && aspect.den > 0) {
        report.pixel_aspect_ratio = {aspect.num, aspect.den};
    }
    if (aspect.num > 0 && aspect.den > 0 && aspect.num != aspect.den) {
        Issue(report, "pixel_aspect_ratio");
    }
    if (stream->duration != AV_NOPTS_VALUE) {
        const __int128 value =
            static_cast<__int128>(stream->duration) * base.num;
        if (value >= 0 && value <= std::numeric_limits<int64_t>::max()) {
            report.video_duration =
                RationalTime{static_cast<int64_t>(value), base.den};
        }
        if (!OnGrid(stream->duration, base, expectedFrames, rate)) {
            Issue(report, "duration");
        }
    }
    const AVCodec* decoder = avcodec_find_decoder(stream->codecpar->codec_id);
    AVCodecContext* allocated =
        (decoder != nullptr) ? avcodec_alloc_context3(decoder) : nullptr;
    const auto freeCodec = [](AVCodecContext* value) {
        avcodec_free_context(&value);
    };
    const std::unique_ptr<AVCodecContext, decltype(freeCodec)> codec(allocated,
                                                                     freeCodec);
    if (allocated != nullptr) {
        allocated->pkt_timebase = base;
    }
    if ((allocated == nullptr) ||
        avcodec_parameters_to_context(allocated, stream->codecpar) < 0 ||
        avcodec_open2(allocated, decoder, nullptr) < 0) {
        error = "cannot decode delivered video: " + path;
        return false;
    }
    const auto freeFrame = [](AVFrame* value) { av_frame_free(&value); };
    const auto freePacket = [](AVPacket* value) { av_packet_free(&value); };
    const std::unique_ptr<AVFrame, decltype(freeFrame)> frame(av_frame_alloc(),
                                                              freeFrame);
    const std::unique_ptr<AVPacket, decltype(freePacket)> packet(
        av_packet_alloc(), freePacket);
    if (!frame || !packet) {
        error = "cannot allocate delivery decoder";
        return false;
    }
    const auto receive = [&]() {
        int status = 0;
        while ((status = avcodec_receive_frame(allocated, frame.get())) >= 0) {
            const int64_t pts = frame->best_effort_timestamp;
            if (pts == AV_NOPTS_VALUE) {
                ++report.missing_timestamps;
            } else if (!OnGrid(pts, base, report.frames, rate)) {
                ++report.timestamp_errors;
                if (!report.first_bad_frame) {
                    report.first_bad_frame = report.frames;
                }
            }
            // An interval may subtract two independently quantized PTS:
            // its error is bounded by one tick, not half a tick.
            if (frame->duration > 0 &&
                !OnGrid(frame->duration, base, 1, rate, 2)) {
                Issue(report, "frame_duration");
            }
            ++report.frames;
            av_frame_unref(frame.get());
        }
        return status == AVERROR(EAGAIN) || status == AVERROR_EOF;
    };
    int status = 0;
    bool decoded = true;
    bool audioPayload = false;
    while ((status = av_read_frame(opened, packet.get())) >= 0) {
        if (packet->stream_index == audioStream && packet->size > 0) {
            audioPayload = true;
        }
        if (packet->stream_index == video &&
            (avcodec_send_packet(allocated, packet.get()) < 0 || !receive())) {
            decoded = false;
            break;
        }
        av_packet_unref(packet.get());
    }
    if (!decoded || status != AVERROR_EOF ||
        avcodec_send_packet(allocated, nullptr) < 0 || !receive()) {
        Issue(report, "video_decode");
    }
    if (report.frames != expectedFrames) {
        Issue(report, "frame_count");
    }
    if (report.timestamp_errors > 0) {
        Issue(report, "presentation_times");
    }
    if (report.missing_timestamps > 0) {
        Issue(report, "missing_timestamps");
    }
    if (report.audio_expected && report.has_audio && !audioPayload) {
        Issue(report, "audio_empty");
    }
    return true;
}

Value DeliveryFormatJson(const DeliveryFormat& report) {
    Value value = Value::MakeObject();
    value.Set("measured", Value::MakeBool(report.measured));
    value.Set("conforms", Value::MakeBool(report.Conforms()));
    value.Set("width", Value::MakeInt(report.width));
    value.Set("height", Value::MakeInt(report.height));
    value.Set("pixel_aspect_ratio", Rate(report.pixel_aspect_ratio));
    value.Set("frame_rate", Rate(report.frame_rate));
    value.Set("time_base", Rate(report.time_base));
    value.Set("frames", Value::MakeInt(report.frames));
    value.Set("timestamp_errors", Value::MakeInt(report.timestamp_errors));
    value.Set("missing_timestamps", Value::MakeInt(report.missing_timestamps));
    if (report.first_bad_frame) {
        value.Set("first_bad_frame", Value::MakeInt(*report.first_bad_frame));
    }
    if (report.video_duration) {
        Value duration = Value::MakeObject();
        duration.Set("value", Value::MakeInt(report.video_duration->value));
        duration.Set("rate", Value::MakeInt(report.video_duration->rate));
        value.Set("video_duration", std::move(duration));
    }
    value.Set("audio_expected", Value::MakeBool(report.audio_expected));
    value.Set("has_audio", Value::MakeBool(report.has_audio));
    value.Set("audio_content_compared", Value::MakeBool(false));
    Value issues = Value::MakeArray();
    for (const std::string& issue : report.issues) {
        issues.Push(Value::MakeString(issue));
    }
    value.Set("issues", std::move(issues));
    return value;
}
