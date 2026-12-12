#include "WindowCommands.h"

#include "TranscriptionTasks.h"

#include <cstdio>

namespace ui::window_commands {

namespace {

const char* Plural(size_t count) { return count == 1 ? "" : "s"; }

}  // namespace

std::string CollectedPackageName(const std::string& projectName) {
    return projectName + ".cutmachine-project";
}

std::string CollectionSummary(const PortableProjectResult& result,
                              const std::string& destination) {
    // Two decimals and a point, as the sheet always wrote them
    // (`stringWithFormat:` is not localized; nothing sets a C locale).
    char gigabytes[64];
    std::snprintf(gigabytes, sizeof gigabytes, "%.2f",
                  static_cast<double>(result.media_bytes) / 1000000000.0);
    std::string summary = std::to_string(result.media_count) + " média" +
                          Plural(result.media_count) + " · " + gigabytes +
                          " Go copiés\n" + destination;
    // FI12 -- docs/roadmap/FIABILITE-2026-10.md. A journal whose rewrite
    // could not be proven is copied as it was: undoing there can reach the
    // source's files, and the person is told.
    const size_t verbatim = result.verbatim_histories.size();
    if (verbatim != 0)
        summary += "\n" + std::to_string(verbatim) + " historique" +
                   Plural(verbatim) + " copié" + Plural(verbatim) +
                   " tel quel : y annuler peut ramener un fichier du projet "
                   "source.";
    return summary;
}

bool PlanSubtitleImport(const Document& document, const std::string& path,
                        SubtitleImport& plan, std::string& error) {
    plan = {};
    if (!LoadSrt(path, plan.cues, error)) return false;
    plan.operation =
        transcription_tasks::SubtitleTrackAbove(document, plan.cues);
    return true;
}

std::string SubtitlesImportedLine(size_t cues) {
    return std::to_string(cues) + " sous-titre" + Plural(cues) + " importé" +
           Plural(cues);
}

std::vector<Ulid> EmptyTrackIds(const Document& document) {
    std::vector<Ulid> empty;
    for (const DocumentTrack& track : document.sequence.tracks)
        if (track.clips.empty()) empty.push_back(track.id);
    return empty;
}

std::optional<BatchOperation> RemoveEmptyTracksEdit(const Document& document) {
    const std::vector<Ulid> empty = EmptyTrackIds(document);
    if (empty.empty()) return std::nullopt;
    BatchOperation batch;
    batch.label = "Supprimer les pistes vides";
    for (const Ulid& trackId : empty)
        batch.operations.push_back(RemoveTrackOperation{trackId});
    return batch;
}

std::string EmptyTracksRemovedLine(size_t tracks) {
    return std::to_string(tracks) + " piste" + Plural(tracks) + " vide" +
           Plural(tracks) + " supprimée" + Plural(tracks);
}

}  // namespace ui::window_commands
