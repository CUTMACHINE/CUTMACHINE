#pragma once

#include "Document.h"
#include "MediaTaskManager.h"

#include <filesystem>
#include <string>

struct ProxySettings {
    int32_t max_width = 1280;
    // Empty: the binary FfmpegBinary.h resolves (PRD1).
    std::string ffmpeg_path;
};

// DC3 -- docs/roadmap/DECOUPAGE-2026-10.md. The rushes « Générer
// automatiquement les proxies » transcodes when it is checked
// (docs/reference/chutiers.md): wider than 1920 px, HEVC/H.265 or AV1. One
// rule for an import and a relink, which the window wrote three times.
bool WantsAutomaticProxy(const LibraryMedia& media);

// Generates a silent, intraframe ProRes Proxy while retaining the source
// cadence. Output replacement is atomic and partial files are removed.
bool GenerateMediaProxy(const std::string& inputPath,
                        const std::string& outputPath,
                        const RationalTime& duration,
                        const ProxySettings& settings,
                        MediaTaskContext& context, std::string& error);

// #338 -- derived cache location; legacy document paths are deliberately
// ignored.
std::filesystem::path MediaProxyPath(const std::filesystem::path& base,
                                     const Ulid& mediaId);
bool MediaProxyAvailable(const std::filesystem::path& base,
                         const Ulid& mediaId);
