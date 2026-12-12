#pragma once

// The files of a project package, and how they are written durably: the
// journals' paths beside a project, the reading and the synchronized writing
// of a whole file, and the transaction that publishes several artifacts at
// once (SAVING_ROADMAP.md, S2 and S4).
//
// These used to live in Cli.cc, so that the storage of a project
// (ProjectStorage.cc, RunStepStorage.cc) and the importers included the
// command line's header to reach them: the model depended on
// one of its surfaces (PHILOSOPHY.md, principle 3). They depend on nothing
// above the edit log.

#include "EditLog.h"

#include <filesystem>
#include <functional>
#include <string>
#include <utility>
#include <vector>

std::string TimelineEditLogPathForProject(const std::string& projectPath,
                                          const std::string& timelineId);
std::string ProjectEditLogPathForProject(const std::string& projectPath);
// MOTIF6 -- docs/roadmap/MOTIF-2026-10.md. The project's journal as stored
// in its package, for list_motifs to read; a project never edited at the
// project level has none, and `log` is left empty.
bool LoadProjectEditLogIfAny(const std::string& projectPath,
                             ProjectEditLog& log, EditError& error,
                             std::string& message);

// A whole file read into `contents`.
bool ReadTextFile(const std::string& path, std::string& contents,
                  std::string& message);
// A whole file written and synchronized to storage (F_FULLFSYNC where the
// filesystem has it), not renamed into place: the caller decides that.
bool WriteDurableFile(const std::filesystem::path& path,
                      const std::string& contents, std::string& message);

// FI6 -- write and synchronize a new file beside its destination, then
// publish it without replacement, including on exFAT. Existing files and
// symbolic/hard links are refused; a failed write never truncates them.
// `alreadyExists`, when given, distinguishes that refusal from an I/O error.
bool PublishNewFile(const std::string& path, const std::string& contents,
                    std::string& message, bool* alreadyExists = nullptr);

// Transactional primitive for storage layouts that add package-local
// artifacts. All destinations must be regular files on the same filesystem.
bool CommitTextArtifacts(
    const std::vector<std::pair<std::string, std::string>>& artifacts,
    std::string& message);

// S2 -- SAVING_ROADMAP.md. Recovers an interrupted transaction rooted in
// directory and removes leftovers whose durable commit marker is already gone.
bool RecoverTextArtifactTransaction(const std::string& directory,
                                    std::string& message);

// Audit of 22 November 2026 (P1). Whether a transaction's marker is in
// `directory`: a save in progress, or one interrupted. Recovering it rolls
// the package back, which only the owner of the project's lock may do
// (ProjectStorage.cc). True when the marker cannot be inspected, so that
// the caller takes the careful path.
bool TextArtifactTransactionPending(const std::string& directory);

// Audit of 22 November 2026 (P2). The steps of a durable write a test can
// make fail, as the file system would, to check that a package is always
// one whole generation or the other: each synchronized write (a temporary,
// the marker, an autosave), each rename, each directory synchronization,
// and the removal of a commit's marker. The product installs no hook;
// tests/storage_fault_injection_tests.cc does.
enum class StorageStep { kWrite, kRename, kSyncDirectory, kRemoveMarker };
// Whether `step` on `path` may happen; false fails it with an error naming
// the injected fault.
using StorageFaultHook =
    std::function<bool(StorageStep step, const std::filesystem::path& path)>;
// Installs `hook` for the whole process, empty to remove it; returns the
// one it replaces. Not synchronized: install it before any storage runs.
StorageFaultHook SetStorageFaultHookForTesting(StorageFaultHook hook);

// S4 -- SAVING_ROADMAP.md. Project packages use this variant so removal of
// obsolete canonical files belongs to the generation being published.
bool CommitTextArtifactsAndRemove(
    const std::vector<std::pair<std::string, std::string>>& artifacts,
    const std::vector<std::string>& removals, std::string& message);
