#pragma once

// DC3 -- docs/roadmap/DECOUPAGE-2026-10.md. What relinking a rush takes
// besides the operation that records it (RelinkProjectMediaOperation):
// reading the file picked, finding the files of a whole folder, and the
// caches the old file leaves behind. It was written inside the window's two
// relink handlers, which the window test never runs (measured on 18
// November 2026), and needs no AppKit: tests/media_relink_tests.cc runs it.

#include "Document.h"
#include "Relink.h"

#include <cstddef>
#include <filesystem>
#include <string>
#include <vector>

class MediaTaskContext;

// LIEN1, COLOR-T -- docs/roadmap/IMPORT-2026-10.md. Reads `file` (absolute,
// links resolved) as the new file of the rush `mediaId`. What the file says
// about itself comes from the probe; the entry keeps its ULID, stores
// `storedPath` (StoredMediaPath of the file as it was picked, links kept)
// and takes the filename of `file`; how the project reads its picture stays
// what `snapshot` has for the rush. False with the probe's reason when the
// file cannot be read. Whether the file may replace the rush is
// ValidateRelinkCandidate's to say, after this.
bool ReadRelinkReplacement(const Document& snapshot, const Ulid& mediaId,
                           const std::filesystem::path& file,
                           const std::string& storedPath,
                           LibraryMedia& replacement, std::string& error);

// What a search for offline rushes in a folder found.
struct BatchRelinkResult {
    std::vector<RelinkReplacement> replacements;
    // No file of the rush's name.
    size_t unmatched = 0;
    // Several: none is chosen at random.
    size_t ambiguous = 0;
    // One, unreadable or refused by ValidateRelinkCandidate.
    size_t incompatible = 0;
    // Why the last incompatible file was turned down.
    std::string last_error;
};

// « Reconnecter les médias offline… » (docs/reference/chutiers.md). Searches
// `folder` and everything under it for the file of each rush of
// `offlineIds`, by its filename without regard to (ASCII) case, passing
// over volume litter and system folders (Ingest.h). A rush whose name is
// found once is read (ReadRelinkReplacement, stored against
// `projectDirectory`) and validated against `snapshot`; `result` counts the
// others. A rush `snapshot` does not have is skipped. Reports its progress
// to `context`. False only when the folder cannot be scanned or the task is
// cancelled, `error` saying which.
bool SearchRelinkFolder(const Document& snapshot,
                        const std::vector<Ulid>& offlineIds,
                        const std::filesystem::path& folder,
                        const std::filesystem::path& projectDirectory,
                        MediaTaskContext& context, BatchRelinkResult& result,
                        std::string& error);

// The files derived from a rush's old file that relinking it makes stale,
// in the package `projectDirectory`: its proxy (a cache since #338,
// MediaProxyPath), waveform, thumbnail, transcript, forced alignments and
// speech/image measurements. Lists files and directories, whether they exist
// or not; remove directories recursively without following symbolic links.
std::vector<std::filesystem::path> StaleRelinkCaches(
    const std::filesystem::path& projectDirectory, const Ulid& mediaId);
