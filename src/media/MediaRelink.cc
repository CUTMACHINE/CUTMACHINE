#include "MediaRelink.h"

#include "Ingest.h"
#include "MediaTaskManager.h"
#include "Proxy.h"

#include <algorithm>
#include <cctype>
#include <map>
#include <system_error>
#include <utility>

namespace {

// The batch matches names byte for byte once ASCII letters are folded, as
// the window's handler did: an accented capital is not folded.
std::string FilenameKey(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(),
                   [](unsigned char character) {
                       return static_cast<char>(std::tolower(character));
                   });
    return value;
}

}  // namespace

bool ReadRelinkReplacement(const Document& snapshot, const Ulid& mediaId,
                           const std::filesystem::path& file,
                           const std::string& storedPath,
                           LibraryMedia& replacement, std::string& error) {
    replacement = LibraryMedia{};
    replacement.id = mediaId;
    replacement.path = storedPath;
    replacement.filename = file.filename().string();
    if (!ProbeMediaMetadata(file.string(), replacement, error)) return false;
    // COLOR-T -- the file moves; how its picture is read does not.
    if (const LibraryMedia* original = snapshot.FindLibraryMedia(mediaId))
        KeepMediaReading(*original, replacement);
    return true;
}

bool SearchRelinkFolder(const Document& snapshot,
                        const std::vector<Ulid>& offlineIds,
                        const std::filesystem::path& folder,
                        const std::filesystem::path& projectDirectory,
                        MediaTaskContext& context, BatchRelinkResult& result,
                        std::string& error) {
    std::map<std::string, std::vector<std::filesystem::path>> files;
    std::error_code scanError;
    std::filesystem::recursive_directory_iterator iterator(
        folder, std::filesystem::directory_options::skip_permission_denied,
        scanError),
        end;
    while (!scanError && iterator != end) {
        if (context.Cancelled()) {
            error = "batch relink cancelled";
            return false;
        }
        std::error_code fileError;
        if (IsVolumeSystemDirectory(iterator->path()))
            iterator.disable_recursion_pending();
        else if (iterator->is_regular_file(fileError) && !fileError &&
                 !IsVolumeLitter(iterator->path()))
            files[FilenameKey(iterator->path().filename().string())].push_back(
                iterator->path());
        iterator.increment(scanError);
    }
    if (scanError) {
        error = "unable to scan relink folder: " + scanError.message();
        return false;
    }
    for (size_t index = 0; index < offlineIds.size(); ++index) {
        if (context.Cancelled()) {
            error = "batch relink cancelled";
            return false;
        }
        const LibraryMedia* original =
            snapshot.FindLibraryMedia(offlineIds[index]);
        if (!original) continue;
        const auto found = files.find(FilenameKey(original->filename));
        if (found == files.end()) {
            ++result.unmatched;
        } else if (found->second.size() != 1) {
            ++result.ambiguous;
        } else {
            std::error_code canonicalError;
            const std::filesystem::path absolute =
                std::filesystem::weakly_canonical(found->second.front(),
                                                  canonicalError);
            if (canonicalError) {
                ++result.incompatible;
                result.last_error = canonicalError.message();
            } else {
                const std::string stored =
                    StoredMediaPath(found->second.front(), projectDirectory);
                LibraryMedia replacement;
                std::string probeError;
                if (!ReadRelinkReplacement(snapshot, original->id, absolute,
                                           stored, replacement, probeError) ||
                    !ValidateRelinkCandidate(snapshot, original->id,
                                             replacement, probeError)) {
                    ++result.incompatible;
                    result.last_error = probeError;
                } else {
                    result.replacements.push_back(
                        {original->id, std::move(replacement), stored});
                }
            }
        }
        context.SetProgress(static_cast<double>(index + 1) / offlineIds.size(),
                            original->filename);
    }
    return true;
}

std::vector<std::filesystem::path> StaleRelinkCaches(
    const std::filesystem::path& projectDirectory, const Ulid& mediaId) {
    return MediaDerivedCachePaths(projectDirectory, mediaId);
}
