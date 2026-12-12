// tests/storage_fault_injection_tests.cc -- storage failure coverage.
//
// Audit of 22 November 2026 (P2). This suite promised a fault injector it
// did not have: its first eight tests check invalid input, the session lock
// and byte-identical round trips, and no write, rename or fsync ever failed
// in them. The last three do inject faults, through
// SetStorageFaultHookForTesting (PackageFiles.h). A project commit that
// rewrites the project file, the manifest and a timeline, and creates a
// timeline and its journal, is made to fail at each of its steps in turn;
// then killed at each of them, in a child process holding the project's
// lock; and a reader runs while another process saves. Each time the
// package must load as one whole generation, the one before or the one
// after, never a mix (SAVING_ROADMAP.md S2). What this does not model: a
// power cut, which can lose a write the kernel had accepted; a killed
// process leaves every step it completed visible.

#include "EditLog.h"
#include "PackageFiles.h"
#include "Project.h"
#include "ProjectRecovery.h"
#include "ProjectStorage.h"
#include "Ulid.h"

#include <sys/wait.h>
#include <unistd.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "TestSupport.h"

namespace {

namespace fs = std::filesystem;

// -----------------------------------------------------------------------
// Répertoire temporaire (même pattern que project_recovery_tests.cc)
// -----------------------------------------------------------------------
class TemporaryDirectory {
public:
    TemporaryDirectory()
        : path_(fs::temp_directory_path() /
                ("cutmachine-fault-" + GenerateUlid())) {
        fs::create_directories(path_);
    }
    ~TemporaryDirectory() {
        std::error_code ignored;
        fs::remove_all(path_, ignored);
    }
    const fs::path& path() const { return path_; }

private:
    fs::path path_;
};

// -----------------------------------------------------------------------
// Helpers
// -----------------------------------------------------------------------

std::string ReadFile(const fs::path& path) {
    std::ifstream input(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(input),
            std::istreambuf_iterator<char>()};
}

Project MakeProject(const std::string& name) { return Project(name); }

// The two generations of a package. A: a project with one timeline. B, one
// transaction later: the project renamed, its timeline renamed, a second
// timeline added -- the project file, the manifest and a timeline
// rewritten, a timeline and journals created.
struct Generations {
    fs::path package;    // at A; each run works on a copy
    std::string before;  // A as LoadStoredProject reads it back
    std::string after;   // B, the same way
    Project next;
    std::map<std::string, EditLog> nextLogs;
};

const char* kProjectFile = "project.cutmachine.json";

std::string Loaded(const fs::path& package, std::string& error) {
    Project project;
    if (!LoadStoredProject((package / kProjectFile).string(), project, error,
                           false))
        return {};
    return project.SaveToString();
}

fs::path CopyOf(const fs::path& package, const fs::path& into) {
    const fs::path copy =
        into / ("run-" + GenerateUlid() + ".cutmachine-project");
    fs::copy(package, copy, fs::copy_options::recursive);
    return copy;
}

bool CommitNext(const Generations& generations, const fs::path& package,
                std::string& error) {
    return CommitStoredProjectAndLogs((package / kProjectFile).string(),
                                      generations.next, generations.nextLogs,
                                      ProjectEditLog{}, error);
}

Generations MakeGenerations(const fs::path& root) {
    Generations generations;
    std::string projectPath;
    std::string error;
    if (!CreatePortableProject((root / "A.cutmachine-project").string(),
                               Project("Avant"), projectPath, error))
        throw std::runtime_error("generation A: " + error);
    generations.package = fs::path(projectPath).parent_path();
    generations.before = Loaded(generations.package, error);
    Project next;
    if (!LoadStoredProject(projectPath, next, error, false))
        throw std::runtime_error("generation A loads: " + error);
    next.name = "Après";
    next.timelines.front().name = "Renommée";
    DocumentSequence vertical;
    vertical.id = GenerateUlid();
    vertical.name = "Verticale";
    vertical.width = 1080;
    vertical.height = 1920;
    next.timelines.push_back(vertical);
    for (const DocumentSequence& timeline : next.timelines)
        generations.nextLogs.emplace(timeline.id, EditLog{});
    generations.next = next;
    const fs::path reference = CopyOf(generations.package, root);
    if (!CommitNext(generations, reference, error))
        throw std::runtime_error("generation B: " + error);
    generations.after = Loaded(reference, error);
    if (generations.before.empty() || generations.after.empty() ||
        generations.before == generations.after)
        throw std::runtime_error("the two generations differ: " + error);
    return generations;
}

// How many hooked steps the commit from A to B takes.
size_t CountSteps(const Generations& generations, const fs::path& root) {
    const fs::path package = CopyOf(generations.package, root);
    size_t steps = 0;
    SetStorageFaultHookForTesting([&](StorageStep, const fs::path&) {
        ++steps;
        return true;
    });
    std::string error;
    const bool committed = CommitNext(generations, package, error);
    SetStorageFaultHookForTesting({});
    if (!committed) throw std::runtime_error("counting run: " + error);
    return steps;
}

std::string Generation(const Generations& generations,
                       const std::string& loaded) {
    if (loaded == generations.before) return "A";
    if (loaded == generations.after) return "B";
    return "neither";
}

void Touch(const fs::path& path) { std::ofstream(path).put('\n'); }

bool WaitFor(const fs::path& path) {
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(20);
    while (!fs::exists(path)) {
        if (std::chrono::steady_clock::now() > deadline) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return true;
}

}  // namespace

int main() {
    // ------------------------------------------------------------------
    // T1 : autosave failed => dernier autosave valide préservé
    //
    // Déjà couvert par project_recovery_tests.cc ("failed autosave does not
    // overwrite last valid recovery"), mais on le re-vérifie ici dans un
    // contexte d'intégration complet avec Project plutôt que Document.
    // ------------------------------------------------------------------
    Test("autosave invalide ne détruit pas le précédent autosave", [] {
        TemporaryDirectory dir;
        const fs::path projectPath = dir.path() / "edit.cut.json";

        Project valid = MakeProject("Production");
        std::string error;
        Check(valid.Save(projectPath.string(), error),
              "save initial project : " + error);

        // Premier autosave valide
        Check(
            ProjectRecovery::WriteAutosave(projectPath.string(), valid, error),
            "write first autosave : " + error);
        const std::string firstAutosave =
            ReadFile(ProjectRecovery::AutosavePath(projectPath.string()));

        // Tentative d'autosave avec un projet invalide
        Project invalid = MakeProject("Invalid");
        invalid.timelines.front().width = 0;
        Check(!ProjectRecovery::WriteAutosave(projectPath.string(), invalid,
                                              error),
              "autosave invalide doit échouer");

        // L'autosave précédent doit être inchangé
        const std::string afterFail =
            ReadFile(ProjectRecovery::AutosavePath(projectPath.string()));
        Check(afterFail == firstAutosave,
              "autosave précédent détruit par une tentative invalide");

        // Aucun fichier temporaire ne doit traîner
        size_t tmpCount = 0;
        for (const auto& entry : fs::directory_iterator(dir.path())) {
            if (entry.path().extension() == ".tmp") ++tmpCount;
        }
        Check(tmpCount == 0,
              std::to_string(tmpCount) +
                  " fichier(s) .tmp laissé(s) après autosave échoué");
    });

    // ------------------------------------------------------------------
    // T2 : sauvegarde ne corrompt pas le fichier de projet existant
    //      si le projet est invalide
    // ------------------------------------------------------------------
    Test("Save avec projet invalide ne corrompt pas le fichier existant", [] {
        TemporaryDirectory dir;
        const fs::path projectPath = dir.path() / "production.cut.json";

        Project valid = MakeProject("Saved version");
        std::string error;
        Check(valid.Save(projectPath.string(), error),
              "save initial : " + error);
        const std::string savedContent = ReadFile(projectPath);

        // Tentative de save avec projet invalide
        Project broken = MakeProject("Broken");
        broken.timelines.front().width = -1;
        const bool saveOk = broken.Save(projectPath.string(), error);
        if (!saveOk) {
            // Le fichier original doit être intact
            Check(ReadFile(projectPath) == savedContent,
                  "fichier de projet altéré par un Save échoué");
        }
        // Si le Save a réussi malgré le projet invalide, au moins le fichier
        // doit être parseable (pas de troncature)
        else {
            Project reloaded;
            std::string loadError;
            Check(Project::LoadFromString(ReadFile(projectPath), reloaded,
                                          loadError),
                  "fichier projet illisible après Save : " + loadError);
        }
    });

    // ------------------------------------------------------------------
    // T3 : écriture atomique -- le fichier intermédiaire .tmp ne persiste pas
    // ------------------------------------------------------------------
    Test("aucun fichier .tmp ne persiste après Save réussi", [] {
        TemporaryDirectory dir;
        const fs::path projectPath = dir.path() / "edit.cut.json";

        Project p = MakeProject("Clean");
        std::string error;
        Check(p.Save(projectPath.string(), error), "save project : " + error);

        // Sauvegarder plusieurs fois de suite
        for (int i = 0; i < 5; ++i) {
            p.name = "Clean v" + std::to_string(i);
            Check(p.Save(projectPath.string(), error),
                  "save #" + std::to_string(i) + " : " + error);
        }

        // Aucun .tmp ne doit subsister
        size_t tmpCount = 0;
        for (const auto& entry : fs::directory_iterator(dir.path()))
            if (entry.path().extension() == ".tmp") ++tmpCount;
        Check(tmpCount == 0,
              std::to_string(tmpCount) +
                  " fichier(s) .tmp subsistant après Save réussi");
    });

    // ------------------------------------------------------------------
    // T4 : récupération depuis un autosave plus récent
    // ------------------------------------------------------------------
    Test("recovery envelope préserve l'état complet", [] {
        TemporaryDirectory dir;
        const fs::path projectPath = dir.path() / "timeline.cut.json";

        Project saved = MakeProject("Saved");
        std::string error;
        Check(saved.Save(projectPath.string(), error),
              "save project : " + error);

        // Simuler du travail non sauvegardé
        Project working = saved;
        working.name = "Working (non sauvegardé)";

        // Logs par timeline
        std::map<std::string, EditLog> timelineLogs;
        for (const auto& tl : working.timelines)
            timelineLogs.emplace(tl.id, EditLog{});

        ProjectEditLog projectLog;

        Check(ProjectRecovery::WriteAutosave(projectPath.string(), working,
                                             timelineLogs, projectLog, error),
              "write recovery envelope : " + error);

        // S'assurer que l'autosave est plus récent
        const fs::path autosavePath =
            ProjectRecovery::AutosavePath(projectPath.string());
        const auto base = fs::file_time_type::clock::now();
        fs::last_write_time(projectPath, base - std::chrono::seconds(5));
        fs::last_write_time(autosavePath, base);

        const ProjectRecoveryInfo info =
            ProjectRecovery::Inspect(projectPath.string());
        Check(info.state == ProjectRecoveryState::Available,
              "recovery envelope doit être Available");
        Check(info.format == ProjectRecoveryFormat::Envelope,
              "format doit être Envelope");

        // Charger la récupération
        Project recovered;
        std::map<std::string, EditLog> recoveredLogs;
        ProjectEditLog recoveredProjectLog;
        Check(ProjectRecovery::LoadAutosave(projectPath.string(), recovered,
                                            recoveredLogs, recoveredProjectLog,
                                            error),
              "LoadAutosave envelope : " + error);

        Check(recovered.name == working.name,
              "nom du projet récupéré incorrect");
        Check(recoveredLogs.size() == timelineLogs.size(),
              "nombre de logs timeline incorrect");
    });

    // ------------------------------------------------------------------
    // T5 : verrou de session -- deux ouvertures simultanées rejetées
    // ------------------------------------------------------------------
    Test("verrou de session : double ouverture rejetée", [] {
        TemporaryDirectory dir;
        const fs::path projectPath = dir.path() / "session.cut.json";

        Project p = MakeProject("Session");
        std::string error;
        Check(p.Save(projectPath.string(), error), "save : " + error);

        // Acquérir le verrou
        ProjectSessionLock lock1;
        std::string owner;
        Check(lock1.Acquire(projectPath.string(), owner, error),
              "premier Acquire doit réussir : " + error);
        Check(lock1.Held(), "lock1 doit être tenu");

        // Tenter d'acquérir à nouveau
        ProjectSessionLock lock2;
        const bool secondOk = lock2.Acquire(projectPath.string(), owner, error);
        Check(!secondOk, "second Acquire doit échouer (projet déjà ouvert)");
        Check(!lock2.Held(), "lock2 ne doit pas être tenu");
        Check(!owner.empty(), "owner doit être renseigné dans le message");

        // Libérer le premier verrou
        lock1.Release();
        Check(!lock1.Held(), "lock1 libéré ne doit plus être tenu");

        // Maintenant le second doit pouvoir acquérir
        ProjectSessionLock lock3;
        Check(lock3.Acquire(projectPath.string(), owner, error),
              "Acquire après Release doit réussir : " + error);
        Check(lock3.Held(), "lock3 doit être tenu après le Release de lock1");
    });

    // ------------------------------------------------------------------
    // T6 : intégrité structurelle -- Save + Reload byte-identical
    // ------------------------------------------------------------------
    Test("Project Save + LoadFromString est byte-identical", [] {
        TemporaryDirectory dir;

        Project p = MakeProject("IntegrityCheck");
        // Ajouter quelques timelines et métadonnées
        for (int i = 0; i < 3; ++i) {
            std::string err;
            ProjectEditLog log;
            EditError editErr = EditError::None;
            log.Apply(
                p,
                ProjectOperation{AddProjectTimelineOperation{
                    "Timeline " + std::to_string(i), 1080, 1920, {25, 1}}},
                editErr, err);
        }

        const std::string serialized = p.SaveToString();
        Project loaded;
        std::string error;
        Check(Project::LoadFromString(serialized, loaded, error),
              "LoadFromString : " + error);

        const std::string reserialized = loaded.SaveToString();
        Check(reserialized == serialized,
              "Project Save/Load non idempotent (différence de bytes)");

        // Vérifier l'intégrité après rechargement
        Check(loaded.Validate(error), "projet rechargé invalide : " + error);
        Check(loaded.name == p.name, "nom perdu après rechargement");
        Check(loaded.timelines.size() == p.timelines.size(),
              "nombre de timelines perdu après rechargement");
    });

    // ------------------------------------------------------------------
    // T7 : autosave idempotent -- deux autosaves identiques => bytes égaux
    // ------------------------------------------------------------------
    Test("autosave équivalent est byte-identical (déterministe)", [] {
        TemporaryDirectory dir;
        const fs::path projectPath = dir.path() / "idem.cut.json";

        Project p = MakeProject("Deterministic");
        std::string error;
        Check(p.Save(projectPath.string(), error), "save : " + error);

        std::map<std::string, EditLog> logs;
        for (const auto& tl : p.timelines) logs.emplace(tl.id, EditLog{});
        ProjectEditLog projectLog;

        Check(ProjectRecovery::WriteAutosave(projectPath.string(), p, logs,
                                             projectLog, error),
              "first autosave : " + error);
        const std::string first =
            ReadFile(ProjectRecovery::AutosavePath(projectPath.string()));

        Check(ProjectRecovery::WriteAutosave(projectPath.string(), p, logs,
                                             projectLog, error),
              "second autosave : " + error);
        const std::string second =
            ReadFile(ProjectRecovery::AutosavePath(projectPath.string()));

        Check(first == second,
              "deux autosaves identiques produisent des bytes différents "
              "(non déterministe)");
    });

    // ------------------------------------------------------------------
    // T8 : autosave avec historique incomplet => rejeté, précédent
    // préservé
    // ------------------------------------------------------------------
    Test("autosave avec historique incomplet est rejeté", [] {
        TemporaryDirectory dir;
        const fs::path projectPath = dir.path() / "hist.cut.json";

        Project p = MakeProject("WithHistory");
        std::string error;

        // Ajouter une timeline supplémentaire
        ProjectEditLog plog;
        EditError editErr = EditError::None;
        plog.Apply(p,
                   ProjectOperation{AddProjectTimelineOperation{
                       "Extra", 1080, 1920, {25, 1}}},
                   editErr, error);
        Check(p.Save(projectPath.string(), error), "save : " + error);

        // Logs complets
        std::map<std::string, EditLog> completeLogs;
        for (const auto& tl : p.timelines)
            completeLogs.emplace(tl.id, EditLog{});
        Check(ProjectRecovery::WriteAutosave(projectPath.string(), p,
                                             completeLogs, plog, error),
              "write complet : " + error);
        const std::string validAutosave =
            ReadFile(ProjectRecovery::AutosavePath(projectPath.string()));

        // Logs incomplets (une timeline manquante)
        std::map<std::string, EditLog> incompleteLogs;
        // On n'ajoute qu'une seule timeline sur deux
        if (!p.timelines.empty())
            incompleteLogs.emplace(p.timelines.front().id, EditLog{});

        const bool rejected = !ProjectRecovery::WriteAutosave(
            projectPath.string(), p, incompleteLogs, plog, error);
        Check(rejected, "autosave avec historique incomplet doit être rejeté");

        if (rejected) {
            const std::string afterReject =
                ReadFile(ProjectRecovery::AutosavePath(projectPath.string()));
            Check(afterReject == validAutosave,
                  "autosave précédent détruit par le rejet");
        }
    });

    // ------------------------------------------------------------------
    // Audit of 22 November 2026 (P2) -- faults actually injected.
    // ------------------------------------------------------------------
    TemporaryDirectory faults;
    const Generations generations = MakeGenerations(faults.path());
    const size_t steps = CountSteps(generations, faults.path());

    Test("panne à chaque étape d'une sauvegarde : A ou B, jamais un mélange",
         [&] {
             Check(steps >= 10,
                   "the commit has its steps: " + std::to_string(steps));
             for (size_t failing = 0; failing < steps; ++failing) {
                 const fs::path package =
                     CopyOf(generations.package, faults.path());
                 size_t seen = 0;
                 SetStorageFaultHookForTesting(
                     [&](StorageStep, const fs::path&) {
                         return seen++ != failing;
                     });
                 std::string error;
                 const bool committed = CommitNext(generations, package, error);
                 SetStorageFaultHookForTesting({});
                 const std::string at = "step " + std::to_string(failing + 1) +
                                        " of " + std::to_string(steps);
                 const std::string loaded = Loaded(package, error);
                 Check(
                     Generation(generations, loaded) == (committed ? "B" : "A"),
                     at + ": a commit that " +
                         (committed ? "succeeded" : "failed") + " loads as " +
                         Generation(generations, loaded) + " " + error);
                 Check(!TextArtifactTransactionPending(package.string()),
                       at + ": no transaction marker is left");
             }
         });

    Test(
        "processus tué à chaque étape d'une sauvegarde : A ou B, jamais un "
        "mélange",
        [&] {
            for (size_t dying = 0; dying < steps; ++dying) {
                const fs::path package =
                    CopyOf(generations.package, faults.path());
                const pid_t child = fork();
                if (child == 0) {
                    ProjectSessionLock lock;
                    std::string owner;
                    std::string error;
                    if (!lock.Acquire((package / kProjectFile).string(), owner,
                                      error))
                        _exit(3);
                    size_t seen = 0;
                    SetStorageFaultHookForTesting(
                        [&](StorageStep, const fs::path&) {
                            if (seen++ == dying) _exit(0);
                            return true;
                        });
                    _exit(CommitNext(generations, package, error) ? 1 : 2);
                }
                int status = 0;
                waitpid(child, &status, 0);
                const std::string at = "killed before step " +
                                       std::to_string(dying + 1) + " of " +
                                       std::to_string(steps);
                Check(WIFEXITED(status) && WEXITSTATUS(status) == 0,
                      at + ": the writer died there");
                std::string error;
                const std::string loaded = Loaded(package, error);
                const std::string generation = Generation(generations, loaded);
                Check(
                    generation == "A" || generation == "B",
                    at + ": the next reader loads " + generation + " " + error);
                Check(!TextArtifactTransactionPending(package.string()),
                      at + ": and recovers the marker");
            }
        });

    Test("lecture pendant la sauvegarde d'un autre processus", [&] {
        // Paused before its marker (writing a temporary), the writer's
        // package still reads as A; paused after it (renaming), the reader
        // waits for the save to end and reads B.
        for (const bool afterMarker : {false, true}) {
            const fs::path package = CopyOf(generations.package, faults.path());
            const fs::path paused =
                faults.path() / ("paused-" + GenerateUlid());
            const fs::path go = faults.path() / ("go-" + GenerateUlid());
            const pid_t child = fork();
            if (child == 0) {
                ProjectSessionLock lock;
                std::string owner;
                std::string error;
                if (!lock.Acquire((package / kProjectFile).string(), owner,
                                  error))
                    _exit(3);
                bool once = false;
                SetStorageFaultHookForTesting([&](StorageStep step,
                                                  const fs::path& path) {
                    const bool here =
                        afterMarker
                            ? step == StorageStep::kRename &&
                                  path.filename() != ".cutmachine-transaction"
                            : step == StorageStep::kWrite;
                    if (here && !once) {
                        once = true;
                        Touch(paused);
                        if (!WaitFor(go)) _exit(4);
                    }
                    return true;
                });
                _exit(CommitNext(generations, package, error) ? 0 : 1);
            }
            const std::string label =
                afterMarker ? "after its marker" : "before its marker";
            Check(WaitFor(paused), label + ": the writer pauses");
            Check(
                afterMarker == TextArtifactTransactionPending(package.string()),
                label + ": the marker is " +
                    (afterMarker ? "there" : "not there yet"));
            std::string loaded;
            std::string error;
            if (!afterMarker) {
                // No marker: nothing to wait for, the reader reads now.
                loaded = Loaded(package, error);
                Touch(go);
            } else {
                // The reader waits for the marker to clear (two seconds at
                // most); the writer resumes while it does.
                std::thread reader([&] { loaded = Loaded(package, error); });
                std::this_thread::sleep_for(std::chrono::milliseconds(300));
                Touch(go);
                reader.join();
            }
            int status = 0;
            waitpid(child, &status, 0);
            Check(WIFEXITED(status) && WEXITSTATUS(status) == 0,
                  label + ": the writer's save succeeds");
            Check(Generation(generations, loaded) == (afterMarker ? "B" : "A"),
                  label + ": the reader loads " +
                      Generation(generations, loaded) + " " + error);
        }
    });

    if (failures != 0) {
        std::cerr << failures << " test(s) d'injection de pannes échoué(s)\n";
        return 1;
    }
    std::cout << "Tous les tests de robustesse de stockage passent\n";
    return 0;
}
