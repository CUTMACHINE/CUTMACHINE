#pragma once

// DC3 -- docs/roadmap/DECOUPAGE-2026-10.md, step 4. What three of the
// window's commands decide, none of which needs AppKit: « Collecter le
// projet et ses médias… » (the package's name, the summary once collected),
// « Importer des sous-titres… » (the SubRip file read into a track above
// every other one) and « Supprimer les pistes vides » (which tracks, as one
// step). The window test never runs them (relevé du 18 novembre 2026); they
// were written in the window's handlers. This is plain C++, and
// tests/window_commands_tests.cc runs it. The window keeps the panels, the
// sheets and the lines it shows.

#include "Document.h"
#include "Operations.h"
#include "ProjectStorage.h"
#include "Subtitles.h"
#include "Ulid.h"

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace ui::window_commands {

// « Portrait.cutmachine-project »: the name the save panel proposes for the
// collected package.
std::string CollectedPackageName(const std::string& projectName);

// What the sheet says once a project is collected: « 3 médias · 1.25 Go
// copiés », the destination, and, when journals were copied as they were
// (FI12), that undoing there can bring back a file of the source.
std::string CollectionSummary(const PortableProjectResult& result,
                              const std::string& destination);

// A SubRip file read for « Importer des sous-titres… »: its cues, and the
// track that holds them, added above every track of the sequence.
struct SubtitleImport {
    std::vector<SubtitleCue> cues;
    AddTrackOperation operation;
};

// False with LoadSrt's error when the file does not read.
bool PlanSubtitleImport(const Document& document, const std::string& path,
                        SubtitleImport& plan, std::string& error);

// « 3 sous-titres importés »
std::string SubtitlesImportedLine(size_t cues);

// The tracks of the sequence that hold no clip, in the sequence's order.
std::vector<Ulid> EmptyTrackIds(const Document& document);

// « Supprimer les pistes vides » as one edit: one RemoveTrack per empty
// track, in a single batch, so that one Cmd+Z puts them all back. Nullopt
// when no track is empty.
std::optional<BatchOperation> RemoveEmptyTracksEdit(const Document& document);

// « 2 pistes vides supprimées »
std::string EmptyTracksRemovedLine(size_t tracks);

}  // namespace ui::window_commands
