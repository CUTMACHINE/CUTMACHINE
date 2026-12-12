#pragma once

#include "Document.h"

#include <filesystem>
#include <string>
#include <vector>

struct RelinkReplacement {
    Ulid media_id;
    LibraryMedia media;
    std::string stored_path;
};

bool ValidateRelinkCandidate(const Document& document, const Ulid& mediaId,
                             const LibraryMedia& replacement,
                             std::string& error);

// #338 -- every cache keyed only by media ID becomes stale when its source
// changes. Storage and the window share this list; alignments are directories.
std::vector<std::filesystem::path> MediaDerivedCachePaths(
    const std::filesystem::path& projectDirectory, const Ulid& mediaId);
