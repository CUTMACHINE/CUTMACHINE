#include "TimelineTranscription.h"

#include "AudioMixFilters.h"
#include "ClipEnabled.h"
#include "ClipSpeed.h"
#include "Export.h"
#include "MotionDocument.h"
#include "Timeline.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <iomanip>
#include <locale>
#include <mutex>
#include <set>
#include <sstream>
#include <stdexcept>

// B7 -- this lifetime belongs to the plan, never to a project or cache.
struct TimelineAudioResources {
    std::filesystem::path directory;
    std::vector<ExportMotionAsset> motion;
    std::mutex mutex;
    bool ready = false;
    ~TimelineAudioResources() {
        std::error_code ignored;
        if (!directory.empty()) std::filesystem::remove_all(directory, ignored);
    }
};

namespace {

constexpr int kWhisperSampleRate = 16000;

std::string Decimal(const RationalTime& time) {
    return audio_mix::Seconds(time);
}

std::filesystem::path ResolveMediaPath(const std::filesystem::path& base,
                                       const DocumentSource& source) {
    std::filesystem::path result(source.path);
    if (result.is_relative()) result = base / result;
    return std::filesystem::absolute(result).lexically_normal();
}

void HashByte(uint64_t& state, unsigned char byte) {
    state ^= byte;
    state *= 1099511628211ULL;
}

void HashText(uint64_t& state, const std::string& text) {
    for (const unsigned char byte : text) HashByte(state, byte);
    HashByte(state, 0xff);
}

void HashTime(uint64_t& state, const RationalTime& time) {
    HashText(state, std::to_string(time.value));
    HashText(state, std::to_string(time.rate));
}

void HashFile(uint64_t& fingerprint, const std::filesystem::path& path) {
    HashText(fingerprint, path.string());
    std::error_code sizeError;
    const auto bytes = std::filesystem::file_size(path, sizeError);
    HashText(fingerprint,
             sizeError ? "unavailable-size" : std::to_string(bytes));
    std::error_code timeError;
    const auto modified = std::filesystem::last_write_time(path, timeError);
    if (timeError) {
        HashText(fingerprint, "unavailable-time");
    } else {
        // libc++ uses a 128-bit file clock. Split seconds and the
        // subsecond part without narrowing its complete timestamp.
        const auto sinceEpoch = modified.time_since_epoch();
        const auto seconds =
            std::chrono::duration_cast<std::chrono::seconds>(sinceEpoch);
        const auto fraction =
            std::chrono::duration_cast<std::chrono::nanoseconds>(sinceEpoch -
                                                                 seconds);
        HashText(fingerprint, std::to_string(seconds.count()));
        HashText(fingerprint, std::to_string(fraction.count()));
    }
}

struct AudioInput {
    const DocumentTrack* track = nullptr;
    const DocumentClip* clip = nullptr;
    const DocumentSource* source = nullptr;
    // EF2 -- its edges, cross fades included (AudioMixFilters.h).
    audio_mix::ClipAudioEdges edges;
    bool motion = false;
    size_t asset_index = 0;
};

}  // namespace

std::filesystem::path TimelineTranscriptCachePath(
    const std::filesystem::path& cacheDirectory, const Ulid& timelineId,
    bool verbatim, WhisperDecodingProfile profile) {
    const std::string suffix =
        profile == WhisperDecodingProfile::Default
            ? ""
            : "." + std::string(WhisperDecodingProfileName(profile));
    return cacheDirectory / "timeline-transcripts" /
           (timelineId + suffix + (verbatim ? ".verbatim.json" : ".json"));
}

bool BuildTimelineAudioPlan(const Document& document,
                            const std::filesystem::path& projectPath,
                            TimelineAudioPlan& plan, std::string& error,
                            bool allowEmpty) {
    plan = {};
    error.clear();
    try {
        plan.duration = Timeline(document).Duration();
    } catch (const std::exception& exception) {
        error = exception.what();
        return false;
    }
    if (plan.duration.value <= 0) {
        error = "cannot transcribe an empty timeline";
        return false;
    }

    std::vector<const DocumentTrack*> tracks;
    for (const DocumentTrack& track : document.sequence.tracks)
        if (track.kind == "audio") tracks.push_back(&track);
    std::stable_sort(tracks.begin(), tracks.end(),
                     [](const DocumentTrack* left, const DocumentTrack* right) {
                         return left->index < right->index;
                     });
    uint64_t fingerprint = 1469598103934665603ULL;
    // B7 -- caches made before source identity was included cannot prove
    // which recording they transcribed after a relink or a replacement.
    HashText(fingerprint, "timeline-audio-v4");
    HashText(fingerprint, document.sequence.id);
    HashTime(fingerprint, plan.duration);
    const std::filesystem::path base =
        std::filesystem::absolute(projectPath).parent_path();
    std::vector<AudioInput> inputs;
    std::set<Ulid> fingerprintedSources;
    for (const DocumentTrack* track : tracks) {
        HashText(fingerprint, track->id);
        HashText(fingerprint, track->muted ? "muted" : "audible");
        HashText(fingerprint, track->solo ? "solo" : "not-solo");
        if (!AudioTrackIsHeard(document.sequence, *track)) {
            continue;
        }
        std::vector<const DocumentClip*> clips;
        // A disabled clip is not in the mix the export writes
        // (ClipEnabled.h), so it is not in the one transcribed either.
        for (const DocumentClip& clip : track->clips)
            if (ClipIsHeard(clip)) clips.push_back(&clip);
        std::stable_sort(
            clips.begin(), clips.end(),
            [](const DocumentClip* left, const DocumentClip* right) {
                if (left->timeline_in != right->timeline_in)
                    return left->timeline_in < right->timeline_in;
                return left->id < right->id;
            });
        for (const DocumentClip* clip : clips) {
            const DocumentSource* source = document.FindSource(clip->source_id);
            if (source == nullptr) {
                error = "audio clip references an unknown source";
                return false;
            }
            const LibraryMedia* media = document.FindLibraryMedia(source->id);
            if (media != nullptr && media->metadata_complete &&
                !media->has_audio) {
                continue;
            }
            HashText(fingerprint, clip->id);
            HashText(fingerprint, clip->source_id);
            if (fingerprintedSources.insert(source->id).second) {
                const auto path = ResolveMediaPath(base, *source);
                HashText(fingerprint, path.string());
                HashText(fingerprint, std::to_string(source->rate.num));
                HashText(fingerprint, std::to_string(source->rate.den));
                HashTime(fingerprint, source->duration);
                // A file can be replaced without changing its stored path.
                // Size and modification time are local cache invalidators;
                // planning still works with offline sources for inspection.
                HashFile(fingerprint, path);
            }
            HashTime(fingerprint, clip->source_in);
            HashTime(fingerprint, clip->duration);
            HashTime(fingerprint, clip->timeline_in);
            HashText(fingerprint, std::to_string(clip->audio_gain_db.num));
            HashText(fingerprint, std::to_string(clip->audio_gain_db.den));
            HashTime(fingerprint, clip->audio_fade_in);
            HashTime(fingerprint, clip->audio_fade_out);
            // R3 -- a shot slowed after a transcription is a different mix.
            HashText(fingerprint, std::to_string(clip->speed.num));
            HashText(fingerprint, std::to_string(clip->speed.den));
            // EF2 -- the same edges the export gives the clip. Hashed only
            // when a cross fade moves them, or an equal power fade bends
            // them (issue #398), so a transcript made before cross fades
            // existed keeps its identity.
            audio_mix::ClipAudioEdges edges;
            if (!audio_mix::ResolveClipAudioEdges(document, *clip, track->id,
                                                  edges, error))
                return false;
            if (edges.equal_power_in || edges.equal_power_out) {
                HashText(fingerprint, "cross-fade");
                HashTime(fingerprint, edges.lead);
                HashTime(fingerprint, edges.tail);
                HashTime(fingerprint, edges.fade_in);
                HashTime(fingerprint, edges.fade_out);
            }
            AudioInput input{track, clip, source};
            input.edges = edges;
            inputs.push_back(input);
        }
    }
    // REM2, B7 -- motion clips contribute their composition's own mix,
    // independently of solo on ordinary audio tracks, as delivery does.
    for (const DocumentTrack& track : document.sequence.tracks) {
        if (track.kind != "video" || !track.visible) continue;
        for (const DocumentClip& clip : track.clips) {
            if (!IsMotionClip(clip) || !ClipIsSeen(document.sequence, clip))
                continue;
            const auto* composition =
                document.FindComposition(clip.composition_id);
            if (composition == nullptr) {
                error = "motion audio clip references an unknown composition";
                return false;
            }
            ExportMotionAsset asset;
            asset.composition = *composition;
            asset.props = clip.motion_props;
            asset.media_directory = base.string();
            MotionError failure;
            if (!MotionReachFor(document, composition->id, asset.reach,
                                failure)) {
                error = failure.code + ": " + failure.message;
                return false;
            }
            std::string voices;
            if (!Exporter::PlanMotionAudioAsset(asset, clip.source_in,
                                                clip.duration, error, &voices))
                return false;
            if (!asset.audio) continue;
            HashText(fingerprint, clip.id);
            HashText(fingerprint, composition->definition.Dump());
            HashText(fingerprint, clip.motion_props.Dump());
            HashText(fingerprint, MotionReachKey(document, composition->id));
            HashTime(fingerprint, clip.source_in);
            HashTime(fingerprint, clip.duration);
            HashTime(fingerprint, clip.timeline_in);
            HashText(fingerprint, std::to_string(clip.audio_gain_db.num));
            HashText(fingerprint, std::to_string(clip.audio_gain_db.den));
            HashTime(fingerprint, clip.audio_fade_in);
            HashTime(fingerprint, clip.audio_fade_out);
            // The description resolves bound src/media and nested instances;
            // fingerprint exactly the files that can sound, including a
            // direct src outside the project's media library.
            mcp_json::Value described;
            if (!mcp_json::Value::Parse(voices, described, error)) return false;
            for (const auto& voice : described.Find("voices")->AsArray()) {
                std::filesystem::path file;
                if (const auto* media = voice.Find("media")) {
                    file = asset.reach.media_paths.at(media->AsString());
                } else {
                    file = voice.Find("src")->AsString();
                }
                if (file.is_relative()) file = base / file;
                HashFile(fingerprint,
                         std::filesystem::absolute(file).lexically_normal());
            }
            if (!plan.resources) {
                plan.resources = std::make_shared<TimelineAudioResources>();
                plan.resources->directory =
                    std::filesystem::temp_directory_path() /
                    ("cutmachine-timeline-audio-" + GenerateUlid());
            }
            asset.audio_path =
                (plan.resources->directory / (clip.id + ".wav")).string();
            AudioInput input{&track, &clip, nullptr};
            input.edges = audio_mix::ClipOwnAudioEdges(clip);
            input.motion = true;
            input.asset_index = plan.resources->motion.size();
            plan.resources->motion.push_back(std::move(asset));
            inputs.push_back(std::move(input));
            plan.motion_clips.push_back(clip.id);
        }
    }
    if (inputs.empty()) {
        if (allowEmpty) return true;
        error = "timeline contains no audible audio clips";
        return false;
    }

    std::ostringstream identity;
    identity << "timeline:" << document.sequence.id << ':' << std::hex
             << std::setw(16) << std::setfill('0') << fingerprint;
    plan.cache_identity = identity.str();
    plan.audio_clips = inputs.size();

    std::vector<std::string> arguments = {"-hide_banner", "-loglevel", "error",
                                          "-nostdin"};
    // EF2 -- a cross fade's handles: Document::Validate keeps it off a
    // retimed clip, so they add to the source span one for one.
    const auto sourceSpan = [](const AudioInput& input) {
        return ClipSourceSpan(*input.clip)
            .add(input.edges.lead)
            .add(input.edges.tail);
    };
    for (const AudioInput& input : inputs) {
        if (input.motion) {
            arguments.insert(
                arguments.end(),
                {"-i", plan.resources->motion[input.asset_index].audio_path});
            continue;
        }
        arguments.push_back("-ss");
        arguments.push_back(
            Decimal(input.clip->source_in.sub(input.edges.lead)));
        arguments.push_back("-t");
        // R3 -- docs/roadmap/REEL-2026-09.md. IA1's rule is that this
        // decode hears what the export writes, so it reads the same source
        // span and stretches it the same way (Export.cc).
        arguments.push_back(Decimal(sourceSpan(input)));
        arguments.push_back("-i");
        arguments.push_back(ResolveMediaPath(base, *input.source).string());
    }

    std::ostringstream graph;
    graph.imbue(std::locale::classic());
    for (size_t index = 0; index < inputs.size(); ++index) {
        const DocumentClip& clip = *inputs[index].clip;
        const audio_mix::ClipAudioEdges& edges = inputs[index].edges;
        const RationalTime start = clip.timeline_in.sub(edges.lead);
        const __int128 numerator =
            static_cast<__int128>(start.value) * audio_mix::kSampleRate;
        const __int128 denominator = start.rate;
        const int64_t delay =
            static_cast<int64_t>((numerator + denominator / 2) / denominator);
        graph << '[' << index << ":a:0]";
        if (!inputs[index].motion)
            graph << "atrim=duration=" << Decimal(sourceSpan(inputs[index]))
                  << ",asetpts=PTS-STARTPTS" << SpeedAtempoChain(clip.speed)
                  << ',';
        graph << "aresample=" << audio_mix::kSampleRate
              << ",aformat=sample_fmts=fltp:channel_layouts=stereo";
        audio_mix::AppendClipEnvelope(graph, clip, edges);
        graph << ",adelay=" << delay << "S:all=1[a" << index << "];";
    }
    for (size_t index = 0; index < inputs.size(); ++index)
        graph << "[a" << index << ']';
    // Match the default export's stereo mix and limiting before the final
    // mono/16 kHz conversion Whisper needs; limiting after downmixing would
    // change the balance of a loud channel against a quiet one.
    audio_mix::AppendMixedOutput(graph, inputs.size(), plan.duration);
    plan.input_arguments = arguments;
    plan.filter_graph = graph.str();
    arguments.insert(
        arguments.end(),
        {"-filter_complex", graph.str(), "-map", "[audio]", "-ac", "1", "-ar",
         std::to_string(kWhisperSampleRate), "-f", "f32le", "pipe:1"});
    plan.ffmpeg_arguments = std::move(arguments);
    return true;
}

bool PrepareTimelineAudio(const TimelineAudioPlan& plan, std::string& error) {
    if (!plan.resources) return true;
    auto& resources = *plan.resources;
    std::lock_guard<std::mutex> guard(resources.mutex);
    if (resources.ready) return true;
    std::error_code status;
    std::filesystem::create_directories(resources.directory, status);
    if (status) {
        error = "unable to prepare motion sound: " + status.message();
        return false;
    }
    for (const auto& asset : resources.motion) {
        if (!Exporter::RenderMotionAudioAsset(asset, error)) {
            std::error_code ignored;
            std::filesystem::remove_all(resources.directory, ignored);
            return false;
        }
    }
    resources.ready = true;
    return true;
}

bool TranscribeTimelineAudio(const Document& document,
                             const std::filesystem::path& projectPath,
                             const std::filesystem::path& cachePath,
                             const WhisperSettings& settings,
                             MediaTaskContext& context, Transcript& transcript,
                             bool& cacheHit, std::string& error) {
    cacheHit = false;
    if (!ValidateWhisperDecodingRequest(settings.decoding_profile,
                                        settings.language, settings.verbatim,
                                        error))
        return false;
    TimelineAudioPlan plan;
    if (!BuildTimelineAudioPlan(document, projectPath, plan, error))
        return false;
    Transcript cached;
    std::string cacheError;
    if (LoadAudioTranscript(cachePath.string(), cached, cacheError) &&
        TranscriptCacheMatches(cached, plan.cache_identity, settings)) {
        transcript = std::move(cached);
        cacheHit = true;
        return true;
    }

    if (!PrepareTimelineAudio(plan, error)) return false;
    std::vector<float> samples;
    if (!DecodeFfmpegAudioToPcm16k(settings.ffmpeg_path, plan.ffmpeg_arguments,
                                   context, samples, error)) {
        return false;
    }
    if (!GenerateAudioTranscriptFromPcm(
            samples, cachePath.string(), plan.cache_identity,
            document.sequence.frame_rate, settings, context, error)) {
        return false;
    }
    if (!LoadAudioTranscript(cachePath.string(), transcript, error))
        return false;
    cacheHit = false;
    return true;
}
