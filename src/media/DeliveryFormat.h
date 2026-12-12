#pragma once

// FIABILITE-2026-10 -- matching frame n's pixels says nothing about when
// that frame plays, its displayed size, or whether the mix was delivered.
// These measurements are shared by verify_export and check_timeline.

#include "Document.h"

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

struct DeliveryFormat {
    bool measured = false;
    int32_t width = 0;
    int32_t height = 0;
    MediaRate pixel_aspect_ratio{1, 1};
    MediaRate frame_rate;
    MediaRate time_base;
    int64_t frames = 0;
    int64_t timestamp_errors = 0;
    int64_t missing_timestamps = 0;
    std::optional<int64_t> first_bad_frame;
    std::optional<RationalTime> video_duration;
    bool audio_expected = false;
    bool has_audio = false;
    std::vector<std::string> issues;

    bool Conforms() const { return measured && issues.empty(); }
};

// Presentation times are compared with exact integer arithmetic. A muxer
// may quantize to its stream time base: half a tick is the stated tolerance.
// No frame may move by a whole frame or silently inherit another cadence.
bool InspectDeliveryFormat(const Document& document,
                           const std::filesystem::path& projectDirectory,
                           const std::string& path, DeliveryFormat& report,
                           std::string& error);

mcp_json::Value DeliveryFormatJson(const DeliveryFormat& report);
