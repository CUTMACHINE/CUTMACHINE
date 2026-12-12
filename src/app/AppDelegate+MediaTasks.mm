// STRUCTURE-2026-11 ST4 -- docs/roadmap/STRUCTURE-2026-11.md. The media
// library's work in the background (MediaTaskManager.h): imports and their
// probes, relinks, proxies, thumbnails, waveforms and transcriptions,
// asked from the window, then committed to the document when they finish.
// Moved out of main.mm unchanged.

#include "AppDelegatePrivate.h"
#include "TranscriptionTasks.h"
#include "WindowCommands.h"

namespace transcription_tasks = ui::transcription_tasks;

@implementation AppDelegate (MediaTasks)

- (void)relinkSelectedMedia:(id)sender {
    (void)sender;
    NSString* identifier = [self selectedMediaId];
    if (!identifier) return;
    const Ulid mediaId(identifier.UTF8String ?: "");
    const LibraryMedia* existing =
        self.state->document.FindLibraryMedia(mediaId);
    if (!existing) return;
    for (const auto& pending : self.state->pendingRelinks) {
        if (pending.second.media_id == mediaId) {
            self.binSummaryLabel.stringValue =
                @"Une reconnexion est déjà en cours pour ce média.";
            return;
        }
    }
    NSOpenPanel* panel = [NSOpenPanel openPanel];
    panel.title =
        [NSString stringWithFormat:@"Reconnecter %@",
                                   CMStringFromUtf8(existing->filename)];
    panel.prompt = @"Reconnecter";
    panel.allowsMultipleSelection = NO;
    panel.canChooseFiles = YES;
    panel.canChooseDirectories = NO;
    panel.resolvesAliases = YES;
    panel.allowedContentTypes = @[ UTTypeMovie ];
    if ([panel runModal] != NSModalResponseOK || !panel.URL) return;

    std::error_code pathError;
    const std::filesystem::path absolute = std::filesystem::weakly_canonical(
        std::filesystem::path(panel.URL.fileSystemRepresentation ?: ""),
        pathError);
    if (pathError) {
        self.binSummaryLabel.stringValue =
            [NSString stringWithFormat:@"Fichier inaccessible : %@",
                                       CMStringFromUtf8(pathError.message())];
        return;
    }
    const std::filesystem::path projectPath = std::filesystem::absolute(
        std::filesystem::path(self.documentPath.UTF8String ?: ""));
    const std::filesystem::path base = projectPath.parent_path();
    // LIEN1 -- docs/roadmap/IMPORT-2026-10.md. The file as it was picked,
    // links kept: a rush picked through a link beside the package keeps it.
    const std::string stored = StoredMediaPath(
        std::filesystem::path(panel.URL.fileSystemRepresentation ?: ""), base);
    auto result = std::make_shared<RelinkProbeResult>();
    const Document snapshot = self.state->document;
    const Ulid taskId = self.state->mediaTasks->Enqueue(
        MediaTaskKind::Relink, "Reconnexion " + existing->filename,
        [absolute, stored, mediaId, snapshot, result](MediaTaskContext& context,
                                                      std::string& taskError) {
            if (context.Cancelled()) {
                taskError = "relink cancelled";
                return false;
            }
            context.SetProgress(0.1, "Analyse du remplacement");
            // DC3 -- MediaRelink.h, with the batch's.
            if (!ReadRelinkReplacement(snapshot, mediaId, absolute, stored,
                                       result->media, taskError)) {
                result->error = taskError;
                return false;
            }
            if (context.Cancelled()) {
                taskError = "relink cancelled";
                return false;
            }
            context.SetProgress(0.8, "Vérification de compatibilité");
            if (!ValidateRelinkCandidate(snapshot, mediaId, result->media,
                                         taskError)) {
                result->error = taskError;
                return false;
            }
            context.SetProgress(1.0, "Remplacement compatible");
            return true;
        });
    self.state->pendingRelinks.emplace(
        taskId, PendingRelink{mediaId, absolute, stored, result});
    self.binSummaryLabel.stringValue =
        [NSString stringWithFormat:@"Vérification de %@…",
                                   CMStringFromUtf8(absolute.filename())];
    [self refreshMediaTaskStatus];
}

- (void)batchRelinkOfflineMedia:(id)sender {
    (void)sender;
    if (!self.state || self.state->offlineSourceIds.empty() ||
        !self.state->pendingBatchRelinks.empty())
        return;
    NSOpenPanel* panel = [NSOpenPanel openPanel];
    panel.title = @"Dossier contenant les médias originaux";
    panel.prompt = @"Rechercher et reconnecter";
    panel.allowsMultipleSelection = NO;
    panel.canChooseFiles = NO;
    panel.canChooseDirectories = YES;
    panel.resolvesAliases = YES;
    if ([panel runModal] != NSModalResponseOK || !panel.URL) return;

    std::error_code pathError;
    // LIEN1 -- docs/roadmap/IMPORT-2026-10.md. The folder as it was picked,
    // links kept: what the relinked rushes store (StoredMediaPath). A rush
    // found under a link beside the package keeps the link in its path.
    const std::filesystem::path folder =
        std::filesystem::absolute(
            std::filesystem::path(panel.URL.fileSystemRepresentation ?: ""),
            pathError)
            .lexically_normal();
    if (pathError) {
        self.binSummaryLabel.stringValue =
            [NSString stringWithFormat:@"Dossier inaccessible : %@",
                                       CMStringFromUtf8(pathError.message())];
        return;
    }
    const Document snapshot = self.state->document;
    const std::vector<Ulid> offlineIds(self.state->offlineSourceIds.begin(),
                                       self.state->offlineSourceIds.end());
    const std::filesystem::path projectPath = std::filesystem::absolute(
        std::filesystem::path(self.documentPath.UTF8String ?: ""));
    const std::filesystem::path base = projectPath.parent_path();
    auto result = std::make_shared<BatchRelinkResult>();
    const Ulid taskId = self.state->mediaTasks->Enqueue(
        MediaTaskKind::Relink,
        "Reconnexion du dossier " + folder.filename().string(),
        [folder, base, snapshot, offlineIds, result](MediaTaskContext& context,
                                                     std::string& taskError) {
            // DC3 -- docs/roadmap/DECOUPAGE-2026-10.md. The search is the
            // engine's (MediaRelink.h), tested without the window.
            return SearchRelinkFolder(snapshot, offlineIds, folder, base,
                                      context, *result, taskError);
        });
    self.state->pendingBatchRelinks.emplace(taskId, PendingBatchRelink{result});
    self.binSummaryLabel.stringValue = CMStringFromUtf8(
        ui::media_tasks::BatchRelinkSearchLine(offlineIds.size()));
    [self refreshMediaTaskStatus];
}

- (void)importMediaPressed:(id)sender {
    (void)sender;
    NSOpenPanel* panel = [NSOpenPanel openPanel];
    panel.title = @"Importer des rushes";
    panel.prompt = @"Importer";
    panel.allowsMultipleSelection = YES;
    panel.canChooseFiles = YES;
    panel.canChooseDirectories = YES;
    panel.resolvesAliases = YES;
    NSString* target =
        self.state->document.FindBin(self.selectedBinId.UTF8String ?: "")
            ? self.selectedBinId
            : @"";
    if ([panel runModal] == NSModalResponseOK)
        [self importMediaURLs:panel.URLs intoBin:target];
}

- (void)importSubtitlesPressed:(id)sender {
    (void)sender;
    NSOpenPanel* panel = [NSOpenPanel openPanel];
    panel.title = @"Importer des sous-titres SubRip";
    panel.prompt = @"Importer";
    panel.allowsMultipleSelection = NO;
    panel.canChooseFiles = YES;
    panel.canChooseDirectories = NO;
    panel.allowedContentTypes = @[ [UTType typeWithFilenameExtension:@"srt"] ];
    if ([panel runModal] != NSModalResponseOK || !panel.URL) return;

    // DC3 -- the file read and its track above every other one
    // (WindowCommands.h).
    ui::window_commands::SubtitleImport plan;
    std::string message;
    if (!ui::window_commands::PlanSubtitleImport(
            self.state->document, panel.URL.fileSystemRepresentation ?: "",
            plan, message)) {
        NSAlert* alert = [NSAlert new];
        alert.alertStyle = NSAlertStyleCritical;
        alert.messageText = @"Import SRT impossible";
        alert.informativeText =
            [NSString stringWithUTF8String:message.c_str()] ?: @"SRT invalide";
        [alert runModal];
        return;
    }
    EditError error = EditError::None;
    if (![self applyAndPersistTimelineOperation:Operation{
                                                    std::move(plan.operation)}
                                          error:error
                                        message:message]) {
        NSAlert* alert = [NSAlert new];
        alert.alertStyle = NSAlertStyleCritical;
        alert.messageText = @"Import SRT impossible";
        alert.informativeText = [NSString stringWithUTF8String:message.c_str()]
                                    ?: @"Erreur inconnue";
        [alert runModal];
        return;
    }
    [self refreshTimelineAfterEditFromPosition:self.state->requestedPosition];
    self.state->overlayDirty = true;
    self.infoLabel.stringValue = CMStringFromUtf8(
        ui::window_commands::SubtitlesImportedLine(plan.cues.size()));
}

- (BOOL)importMediaURLs:(NSArray<NSURL*>*)urls intoBin:(NSString*)binId {
    const std::string targetBin(binId.UTF8String ?: "");
    if (!targetBin.empty() && !self.state->document.FindBin(targetBin))
        return NO;

    std::vector<std::filesystem::path> candidates;
    for (NSURL* url in urls) {
        if (!url.isFileURL) continue;
        std::filesystem::path path(url.path.UTF8String ?: "");
        std::error_code error;
        if (std::filesystem::is_directory(path, error) && !error) {
            std::filesystem::recursive_directory_iterator iterator(
                path,
                std::filesystem::directory_options::skip_permission_denied,
                error),
                end;
            for (; !error && iterator != end; iterator.increment(error)) {
                if (IsVolumeSystemDirectory(iterator->path())) {
                    iterator.disable_recursion_pending();
                    continue;
                }
                if (iterator->is_regular_file(error) && !error &&
                    !IsVolumeLitter(iterator->path()))
                    candidates.push_back(iterator->path());
            }
        } else if (!error && std::filesystem::is_regular_file(path, error)) {
            candidates.push_back(path);
        }
    }
    std::sort(candidates.begin(), candidates.end());
    candidates.erase(std::unique(candidates.begin(), candidates.end()),
                     candidates.end());
    if (candidates.empty()) {
        self.binSummaryLabel.stringValue = @"Aucun fichier à importer.";
        return NO;
    }

    auto batch = std::make_shared<ProbedImportBatch>();
    batch->document_path = std::filesystem::absolute(
        std::filesystem::path(self.documentPath.UTF8String ?: ""));
    batch->target_bin = targetBin;
    // PRD7 -- docs/roadmap/PRODUIT-2026-10.md. The engine's ingest reads the
    // files (ProbeIngestFile: headers, then the audio level, which decodes
    // the sound), here on the task's thread. The library is read now, on the
    // main thread, for the files it already holds complete: nothing is
    // decoded for those. Cancelling is heard between two files, not inside
    // one measurement. F2.4 -- the same reading as an agent's ingest_media
    // (ProbeIngestFiles, McpLiveBackend.h).
    const std::set<std::string> complete = CompleteLibraryPaths(
        self.state->document, batch->document_path.parent_path());
    const Ulid taskId = self.state->mediaTasks->Enqueue(
        MediaTaskKind::Probe, IngestTaskLabel(candidates.size()),
        [batch, candidates, complete](MediaTaskContext& context,
                                      std::string& error) {
            if (ProbeIngestFiles(candidates, complete, batch->files,
                                 &context)) {
                return true;
            }
            error = "import cancelled";
            return false;
        });
    self.state->pendingImports[taskId] = std::move(batch);
    self.binSummaryLabel.stringValue =
        [NSString stringWithFormat:@"Analyse de %lu fichier%@ en arrière-plan…",
                                   (unsigned long)candidates.size(),
                                   candidates.size() == 1 ? @"" : @"s"];
    [self refreshMediaTaskStatus];
    return YES;
}

- (void)generateSelectedMediaProxy:(id)sender {
    (void)sender;
    NSString* identifier = [self selectedMediaId];
    [self enqueueProxyForMediaIdentifier:identifier];
}

- (void)transcribeSelectedMedia:(id)sender {
    (void)sender;
    [self transcribeSelectedMediaFrenchVerbatim:NO];
}

- (void)transcribeSelectedMediaHesitations:(id)sender {
    (void)sender;
    [self transcribeSelectedMediaFrenchVerbatim:YES];
}

// AL4 -- docs/roadmap/ALIGNEMENT-2026-11.md. « Transcrire avec Whisper… »
// names no profile and is neither French nor verbatim: `default`. « Transcrire
// les hésitations (français)… » asks for the euh: it names fr-hesitations-v1
// on the hesitations weights, and refuses with an alert without them, never
// a silent `default` (whisper_model_setting::HesitationsWeightsProblem).
- (void)transcribeSelectedMediaFrenchVerbatim:(BOOL)frenchVerbatim {
    NSString* identifier = [self selectedMediaId];
    if (!identifier || !self.state) return;
    if (frenchVerbatim && ![self hesitationsWeightsAllowed]) return;
    NSString* modelPath = [self transcriptionModelPath];
    if (!modelPath) return;
    WhisperSettings settings;
    settings.whisper_model_path = modelPath.UTF8String ?: "";
    if (frenchVerbatim) {
        settings.language = "fr";
        settings.verbatim = true;
    }
    [self enqueueTranscriptionForMediaIdentifier:identifier
                                        settings:settings
                                         batchId:Ulid()
                                      reuseCache:NO
                                     hesitations:frenchVerbatim];
}

- (void)transcribeTimeline:(id)sender {
    if ([self charterRefusesMontageCommand:sender]) return;
    [self transcribeTimelineFrenchVerbatim:NO];
}

- (void)transcribeTimelineHesitations:(id)sender {
    if ([self charterRefusesMontageCommand:sender]) return;
    [self transcribeTimelineFrenchVerbatim:YES];
}

- (void)transcribeTimelineFrenchVerbatim:(BOOL)frenchVerbatim {
    if (!self.state) return;
    if (frenchVerbatim && ![self hesitationsWeightsAllowed]) return;
    NSString* modelPath = [self transcriptionModelPath];
    if (!modelPath) return;

    const std::set<Ulid> mediaIds =
        transcription_tasks::HeardTimelineMedia(self.state->document);
    if (mediaIds.empty()) {
        self.binSummaryLabel.stringValue =
            @"La timeline ne contient aucune piste audio active.";
        return;
    }
    if (transcription_tasks::AnyTranscriptionOf(
            self.state->pendingTranscriptions, mediaIds)) {
        self.binSummaryLabel.stringValue =
            @"Une source de cette timeline est déjà en transcription.";
        return;
    }

    const Ulid batchId = GenerateUlid();
    PendingTimelineTranscription batch;
    batch.timeline_id = self.state->activeTimelineId;
    batch.hesitations = frenchVerbatim;
    const std::filesystem::path projectPath = std::filesystem::absolute(
        std::filesystem::path(self.documentPath.UTF8String ?: ""));
    WhisperSettings requestedSettings;
    requestedSettings.whisper_model_path = modelPath.UTF8String ?: "";
    if (frenchVerbatim) {
        requestedSettings.language = "fr";
        requestedSettings.verbatim = true;
    }
    // AL4 -- the profile is part of the cache identity. When only reading
    // the weights tells it, the main thread does not: each task does,
    // then reuses the cache that matches.
    const WhisperDecodingRequest request =
        frenchVerbatim ? WhisperDecodingRequest(
                             WhisperDecodingProfile::FrenchHesitationsV1)
                       : WhisperDecodingRequest();
    const std::optional<WhisperDecodingChoice> known =
        KnownWhisperDecodingChoice(request, requestedSettings.language,
                                   requestedSettings.verbatim,
                                   requestedSettings.whisper_model_path,
                                   ConfiguredWhisperHesitationsModel());
    WhisperSettings knownSettings = requestedSettings;
    if (known) {
        knownSettings.decoding_profile = known->profile;
        knownSettings.whisper_model_path = known->model_path;
    }
    for (const Ulid& mediaId : mediaIds) {
        if (const std::optional<std::filesystem::path> cachedPath =
                transcription_tasks::MatchingCachedTranscript(
                    projectPath, mediaId, known ? &knownSettings : nullptr)) {
            batch.transcript_paths.emplace(mediaId, *cachedPath);
            continue;
        }
        NSString* identifier = [NSString stringWithUTF8String:mediaId.c_str()];
        const Ulid taskId =
            [self enqueueTranscriptionForMediaIdentifier:identifier
                                                settings:requestedSettings
                                                 batchId:batchId
                                              reuseCache:!known
                                             hesitations:frenchVerbatim];
        if (taskId.empty()) {
            batch.error = "unable to enqueue every timeline source";
            break;
        }
        batch.task_ids.insert(taskId);
        batch.transcript_paths.emplace(
            mediaId,
            self.state->pendingTranscriptions.at(taskId).absolute_path);
    }
    if (batch.transcript_paths.empty()) {
        self.binSummaryLabel.stringValue =
            @"Impossible de démarrer la transcription de la timeline.";
        return;
    }
    const bool cachedOnly = batch.task_ids.empty();
    self.state->pendingTimelineTranscriptions.emplace(batchId,
                                                      std::move(batch));
    self.binSummaryLabel.stringValue =
        cachedOnly ? @"Transcripts en cache · création de S1…"
                   : CMStringFromUtf8(
                         transcription_tasks::TimelineTranscriptionStartLine(
                             mediaIds.size()));
}

- (Ulid)enqueueTranscriptionForMediaIdentifier:(NSString*)identifier
                                      settings:(const WhisperSettings&)settings
                                       batchId:(const Ulid&)batchId
                                    reuseCache:(BOOL)reuseCache
                                   hesitations:(BOOL)hesitations {
    if (!identifier || settings.whisper_model_path.empty() || !self.state)
        return {};
    const Ulid mediaId(identifier.UTF8String ?: "");
    const LibraryMedia* media = self.state->document.FindLibraryMedia(mediaId);
    const DocumentSource* source = self.state->document.FindSource(mediaId);
    if (!media || !source || !media->has_audio) return {};
    for (const auto& pending : self.state->pendingTranscriptions) {
        if (pending.second.media_id == mediaId) {
            self.binSummaryLabel.stringValue =
                @"Une transcription est déjà en cours pour ce média.";
            return {};
        }
    }

    const std::filesystem::path projectPath = std::filesystem::absolute(
        std::filesystem::path(self.documentPath.UTF8String ?: ""));
    const std::filesystem::path base = projectPath.parent_path();
    std::filesystem::path input(media->path);
    if (input.is_relative()) input = base / input;
    input = input.lexically_normal();
    const std::filesystem::path output =
        transcription_tasks::TranscriptPath(projectPath, mediaId);
    const bool reuse = reuseCache;
    const bool euh = hesitations;
    const whisper_model_setting::HesitationsFacts facts =
        whisper_model_setting::CurrentHesitationsFacts();
    const Ulid taskId = self.state->mediaTasks->Enqueue(
        MediaTaskKind::Transcription, "Whisper " + media->filename,
        [input, output, mediaId, rate = source->rate, settings, reuse, euh,
         facts](MediaTaskContext& context, std::string& taskError) {
            // AL4 -- off the main thread: recognizing the weights reads them.
            // The hesitations action runs on its weights or not at all.
            if (euh && !whisper_model_setting::HesitationsWeightsReady(
                           facts, context, taskError))
                return false;
            WhisperSettings resolved = settings;
            WhisperDecodingChoice choice;
            const WhisperDecodingRequest request =
                euh ? WhisperDecodingRequest(
                          WhisperDecodingProfile::FrenchHesitationsV1)
                    : WhisperDecodingRequest();
            if (!ResolveWhisperSettings(request, facts.path, context, resolved,
                                        choice, taskError))
                return false;
            Transcript cached;
            std::string cacheError;
            if (reuse &&
                LoadAudioTranscript(output.string(), cached, cacheError) &&
                TranscriptCacheMatches(cached, mediaId, resolved))
                return true;
            return GenerateAudioTranscript(input.string(), output.string(),
                                           mediaId, rate, resolved, context,
                                           taskError);
        });
    self.state->pendingTranscriptions.emplace(
        taskId, PendingTranscription{mediaId, self.state->activeTimelineId,
                                     batchId, output, hesitations == YES});
    self.binSummaryLabel.stringValue =
        [NSString stringWithFormat:@"Transcription de %@ en arrière-plan…",
                                   CMStringFromUtf8(media->filename)];
    [self refreshMediaTaskStatus];
    return taskId;
}

- (void)regenerateSelectedMediaThumbnail:(id)sender {
    (void)sender;
    NSString* identifier = [self selectedMediaId];
    if (!identifier) return;
    [self.mediaThumbnails removeObjectForKey:identifier];
    [self enqueueThumbnailForMediaIdentifier:identifier];
}

- (void)enqueueProxyForMediaIdentifier:(NSString*)identifier {
    if (!identifier) return;
    const Ulid mediaId(identifier.UTF8String ?: "");
    const LibraryMedia* media = self.state->document.FindLibraryMedia(mediaId);
    const DocumentSource* source = self.state->document.FindSource(mediaId);
    if (!media || !source) return;
    if (!media->has_video) {
        self.binSummaryLabel.stringValue =
            @"Ce média est audio seul · aucun proxy vidéo à générer.";
        return;
    }
    for (const auto& pending : self.state->pendingProxies) {
        if (pending.second.media_id == mediaId) {
            self.binSummaryLabel.stringValue = @"Un proxy est déjà en cours.";
            return;
        }
    }
    const std::filesystem::path projectPath = std::filesystem::absolute(
        std::filesystem::path(self.documentPath.UTF8String ?: ""));
    const std::filesystem::path base = projectPath.parent_path();
    std::filesystem::path input(media->path);
    if (input.is_relative()) input = base / input;
    input = input.lexically_normal();
    const std::filesystem::path output =
        base / ".cutmachine" / "proxies" / (mediaId + ".mov");
    ProxySettings settings;
    const Ulid taskId = self.state->mediaTasks->Enqueue(
        MediaTaskKind::Proxy, "Proxy " + media->filename,
        [input, output, duration = source->duration, settings](
            MediaTaskContext& context, std::string& taskError) {
            return GenerateMediaProxy(input.string(), output.string(), duration,
                                      settings, context, taskError);
        });
    self.state->pendingProxies.emplace(taskId, PendingProxy{mediaId, output});
    self.binSummaryLabel.stringValue =
        [NSString stringWithFormat:@"Génération du proxy de %@…",
                                   CMStringFromUtf8(media->filename)];
    [self refreshMediaTaskStatus];
}

- (void)removeSelectedMediaProxy:(id)sender {
    (void)sender;
    NSString* identifier = [self selectedMediaId];
    const Ulid mediaId(identifier.UTF8String ?: "");
    const LibraryMedia* media = self.state->document.FindLibraryMedia(mediaId);
    if (!media) return;
    for (const auto& pending : self.state->pendingProxies)
        if (pending.second.media_id == mediaId)
            self.state->mediaTasks->Cancel(pending.first);
    const std::filesystem::path projectPath = std::filesystem::absolute(
        std::filesystem::path(self.documentPath.UTF8String ?: ""));
    const std::filesystem::path base = projectPath.parent_path();
    const std::filesystem::path expected =
        base / ".cutmachine" / "proxies" / (mediaId + ".mov");
    // #338 -- deleting a derived cache never enters the edit history.
    std::error_code error;
    std::filesystem::remove(expected, error);
    if (error) {
        self.binSummaryLabel.stringValue = @"Suppression du proxy impossible.";
        return;
    }
    [self reloadDecodeWorkers];
    [self rebuildMediaList];
    self.binSummaryLabel.stringValue = @"Proxy supprimé · original actif";
}

// IE5 -- docs/roadmap/INSPECTEUR-2026-11.md. « Détourage » and
// « Stabilisation » read the rush before their edit exists: the matte of the
// people (PersonMatte.h, computed once per media and kept in the package,
// as analyze_person_matte does), or the movement between every frame of
// the clip (SampleClipMotion, as stabilize_clip does). The reading runs as
// a task of the bar, which says it and can cancel it; the edit is built
// when it ends, on the document as it is then (EffectsLibrary.h,
// EditAfterAnalysis). A matte already computed is not read again.
- (BOOL)startEffectAnalysis:(const ui::effects::DropEdit&)edit
                     effect:(const ui::effects::Effect&)effect
                     onClip:(const Ulid&)clipId {
    const DocumentClip* clip = self.state->document.FindClip(clipId);
    if (clip == nullptr || !self.state->mediaTasks) return NO;
    const std::filesystem::path package =
        std::filesystem::absolute(
            std::filesystem::path(self.documentPath.UTF8String ?: ""))
            .parent_path();
    // The matte is computed for the whole rush, into one file: a second
    // computation of the same rush would write that file at the same time
    // (two workers), so it waits for the first, after which the drop lays
    // the mask at once.
    const bool matte = edit.analysis == ui::effects::DropAnalysis::PersonMatte;
    for (const auto& pending : self.state->pendingEffectAnalyses) {
        if (pending.second.effect_id != effect.id) continue;
        if (pending.second.clip_id == clipId) {
            self.infoLabel.stringValue =
                [NSString stringWithFormat:@"%@ : déjà en cours sur ce plan",
                                           CMStringFromUtf8(effect.title)];
            return NO;
        }
        if (matte && pending.second.source.source_id == clip->source_id) {
            self.infoLabel.stringValue =
                [NSString stringWithFormat:@"%@ : déjà en cours sur ce rush, "
                                           @"redéposez-le quand il sera fini",
                                           CMStringFromUtf8(effect.title)];
            return NO;
        }
    }
    PendingEffectAnalysis pending;
    pending.effect_id = effect.id;
    pending.timeline_id = self.state->activeTimelineId;
    pending.clip_id = clipId;
    pending.source = ui::effects::AnalysedSourceOf(*clip);
    const Document snapshot = self.state->document;
    const LibraryMedia* media = snapshot.FindLibraryMedia(clip->source_id);
    const std::string name =
        media != nullptr ? media->filename : std::string("plan");
    Ulid taskId;
    if (edit.analysis == ui::effects::DropAnalysis::PersonMatte) {
        if (person_matte::CurrentSegmenter() == nullptr) {
            self.infoLabel.stringValue =
                @"Détourage impossible : Vision n’est pas disponible";
            return NO;
        }
        std::string path;
        person_matte::Info info;
        std::string missing;
        if (person_matte::MatteForMedia(snapshot, package.string(),
                                        clip->source_id, path, info, missing)) {
            // Computed already: the mask is laid now, as any drop.
            if (!edit.operation) return NO;
            EditError error = EditError::None;
            std::string message;
            Operation operation = *edit.operation;
            if (![self applyAndPersistTimelineOperation:std::move(operation)
                                                  error:error
                                                message:message]) {
                self.infoLabel.stringValue =
                    [NSString stringWithFormat:@"Détourage refusé : %@",
                                               CMStringFromUtf8(message)];
                return NO;
            }
            self.state->interaction->SelectClip(clipId);
            [self updateSelectionInfo];
            [self requestResolvedPosition:self.state->requestedPosition];
            self.infoLabel.stringValue = CMStringFromUtf8(edit.summary);
            self.state->overlayDirty = true;
            return YES;
        }
        const Ulid mediaId = clip->source_id;
        taskId = self.state->mediaTasks->Enqueue(
            MediaTaskKind::PersonMatte, "Détourage " + name,
            [snapshot, package, mediaId](MediaTaskContext& context,
                                         std::string& taskError) {
                person_matte::ComputeResult computed;
                return person_matte::Compute(
                    snapshot, package.string(), mediaId,
                    person_matte::kQualityAccurate, std::string(),
                    [&context](int64_t done, int64_t announced) {
                        if (announced > 0)
                            context.SetProgress(
                                std::min(1.0,
                                         static_cast<double>(done) / announced),
                                std::to_string(done) + "/" +
                                    std::to_string(announced));
                        return !context.Cancelled();
                    },
                    computed, taskError);
            });
    } else if (edit.analysis == ui::effects::DropAnalysis::Stabilization) {
        auto motion = std::make_shared<std::vector<StabilizationSample>>();
        pending.motion = motion;
        taskId = self.state->mediaTasks->Enqueue(
            MediaTaskKind::Stabilization, "Stabilisation " + name,
            [snapshot, package, clipId, motion](MediaTaskContext& context,
                                                std::string& taskError) {
                context.SetProgress(0.0, "Lecture du mouvement");
                const bool read = SampleClipMotion(
                    snapshot, package.string(), clipId, "", *motion, taskError);
                if (read && context.Cancelled()) {
                    taskError = "stabilisation cancelled";
                    return false;
                }
                return read;
            });
    } else {
        return NO;
    }
    self.state->pendingEffectAnalyses.emplace(taskId, std::move(pending));
    self.infoLabel.stringValue = CMStringFromUtf8(edit.summary + "…");
    [self refreshMediaTaskStatus];
    return YES;
}

- (void)processCompletedEffectAnalyses {
    if (!self.state || self.state->pendingEffectAnalyses.empty()) return;
    std::map<Ulid, MediaTaskSnapshot> byId;
    for (const MediaTaskSnapshot& task : self.state->mediaTasks->Snapshot())
        byId[task.id] = task;
    for (auto item = self.state->pendingEffectAnalyses.begin();
         item != self.state->pendingEffectAnalyses.end();) {
        const auto task = byId.find(item->first);
        if (task != byId.end() &&
            (task->second.state == MediaTaskState::Queued ||
             task->second.state == MediaTaskState::Running)) {
            ++item;
            continue;
        }
        const PendingEffectAnalysis pending = item->second;
        item = self.state->pendingEffectAnalyses.erase(item);
        const ui::effects::Effect* effect =
            ui::effects::FindEffect(pending.effect_id);
        if (effect == nullptr) continue;
        NSString* title = CMStringFromUtf8(effect->title);
        if (task == byId.end() ||
            task->second.state != MediaTaskState::Succeeded) {
            self.infoLabel.stringValue =
                task != byId.end() &&
                        task->second.state == MediaTaskState::Cancelled
                    ? [NSString stringWithFormat:@"%@ annulé", title]
                    : [NSString
                          stringWithFormat:@"%@ impossible : %@", title,
                                           CMStringFromUtf8(
                                               task != byId.end()
                                                   ? task->second.error
                                                   : std::string("tâche "
                                                                 "perdue"))];
            continue;
        }
        // The edit goes to the timeline it was asked on, and only while it
        // is the one the window shows: another one's document is not here.
        if (pending.timeline_id != self.state->activeTimelineId) {
            self.infoLabel.stringValue = [NSString
                stringWithFormat:@"%@ lu, mais sa timeline n’est plus "
                                 @"ouverte : redéposez l’effet",
                                 title];
            continue;
        }
        const std::vector<StabilizationSample> none;
        ui::effects::DropEdit edit = ui::effects::EditAfterAnalysis(
            self.state->document, *effect, pending.clip_id, pending.source,
            pending.motion ? *pending.motion : none);
        if (!edit.operation) {
            self.infoLabel.stringValue = CMStringFromUtf8(edit.refusal);
            continue;
        }
        EditError error = EditError::None;
        std::string message;
        if (![self applyAndPersistTimelineOperation:std::move(*edit.operation)
                                              error:error
                                            message:message]) {
            self.infoLabel.stringValue =
                [NSString stringWithFormat:@"%@ refusé : %@", title,
                                           CMStringFromUtf8(message)];
            continue;
        }
        [self
            refreshTimelineAfterEditFromPosition:self.state->requestedPosition];
        [self updateSelectionInfo];
        self.infoLabel.stringValue = CMStringFromUtf8(edit.summary);
        self.state->overlayDirty = true;
    }
}

- (void)refreshMediaTaskStatus {
    if (!self.state || !self.state->mediaTasks || !self.mediaTaskLabel) return;
    const std::vector<MediaTaskSnapshot> tasks =
        self.state->mediaTasks->Snapshot();
    // PRD37 -- ROADMAP.md. Which task, and what is said of it, in French,
    // by MediaPanelModel.h: the engine's English word for the state never
    // shows, and a task over leaves no bar behind.
    const MediaTaskSnapshot* shown = ui::media_panel::ShownMediaTask(tasks);
    const ui::media_panel::MediaTaskLine line =
        ui::media_panel::DescribeMediaTask(shown);
    self.displayedMediaTaskId =
        shown != nullptr ? [NSString stringWithUTF8String:shown->id.c_str()]
                         : nil;
    self.mediaTaskLabel.stringValue = CMStringFromUtf8(line.text);
    self.mediaTaskProgress.hidden = !line.shows_progress;
    self.mediaTaskProgress.doubleValue = line.progress * 100.0;
    self.mediaTaskCancelButton.enabled = line.cancellable;
}

- (void)cancelDisplayedMediaTask:(id)sender {
    (void)sender;
    if (!self.displayedMediaTaskId || !self.state->mediaTasks) return;
    self.state->mediaTasks->Cancel(self.displayedMediaTaskId.UTF8String ?: "");
    [self refreshMediaTaskStatus];
}

- (void)processCompletedMediaImports {
    if (!self.state || self.state->pendingImports.empty()) return;
    const std::vector<MediaTaskSnapshot> snapshots =
        self.state->mediaTasks->Snapshot();
    std::map<Ulid, MediaTaskSnapshot> byId;
    for (const MediaTaskSnapshot& task : snapshots) byId[task.id] = task;
    for (auto item = self.state->pendingImports.begin();
         item != self.state->pendingImports.end();) {
        const auto task = byId.find(item->first);
        if (task == byId.end() ||
            task->second.state == MediaTaskState::Queued ||
            task->second.state == MediaTaskState::Running) {
            ++item;
            continue;
        }
        if (task->second.state == MediaTaskState::Succeeded) {
            [self commitMediaImportBatch:item->second.get()];
        } else if (task->second.state == MediaTaskState::Cancelled) {
            self.binSummaryLabel.stringValue = @"Import média annulé.";
        } else {
            self.binSummaryLabel.stringValue = [NSString
                stringWithFormat:@"Import média échoué : %@",
                                 CMStringFromUtf8(task->second.error)];
        }
        item = self.state->pendingImports.erase(item);
    }
}

- (void)processCompletedMediaProxies {
    if (!self.state || self.state->pendingProxies.empty()) return;
    const std::vector<MediaTaskSnapshot> snapshots =
        self.state->mediaTasks->Snapshot();
    std::map<Ulid, MediaTaskSnapshot> byId;
    for (const MediaTaskSnapshot& task : snapshots) byId[task.id] = task;
    bool reload = false;
    for (auto item = self.state->pendingProxies.begin();
         item != self.state->pendingProxies.end();) {
        const auto task = byId.find(item->first);
        if (task == byId.end() ||
            task->second.state == MediaTaskState::Queued ||
            task->second.state == MediaTaskState::Running) {
            ++item;
            continue;
        }
        if (task->second.state == MediaTaskState::Succeeded) {
            const LibraryMedia* media =
                self.state->document.FindLibraryMedia(item->second.media_id);
            if (media) {
                // #338 -- generation already published the cache atomically.
                self.binSummaryLabel.stringValue = [NSString
                    stringWithFormat:@"Proxy prêt · %@",
                                     CMStringFromUtf8(media->filename)];
                reload = true;
            }
        } else if (task->second.state == MediaTaskState::Cancelled) {
            self.binSummaryLabel.stringValue = @"Génération proxy annulée.";
        } else {
            self.binSummaryLabel.stringValue = [NSString
                stringWithFormat:@"Échec du proxy : %@",
                                 CMStringFromUtf8(task->second.error)];
        }
        item = self.state->pendingProxies.erase(item);
    }
    if (reload) {
        [self reloadDecodeWorkers];
        [self rebuildMediaList];
    }
}

- (void)loadOrEnqueueWaveformForMediaIdentifier:(NSString*)identifier {
    if (!identifier || !self.state) return;
    const Ulid mediaId(identifier.UTF8String ?: "");
    if (self.state->waveforms.count(mediaId) != 0) return;
    const std::filesystem::path projectPath = std::filesystem::absolute(
        std::filesystem::path(self.documentPath.UTF8String ?: ""));
    const std::filesystem::path output = projectPath.parent_path() /
                                         ".cutmachine" / "waveforms" /
                                         (mediaId + ".waveform");
    AudioWaveform waveform;
    std::string error;
    if (LoadAudioWaveform(output.string(), waveform, error)) {
        self.state->waveforms.emplace(mediaId, std::move(waveform));
        self.state->overlayDirty = true;
        return;
    }
    [self enqueueWaveformForMediaIdentifier:identifier];
}

- (void)enqueueWaveformForMediaIdentifier:(NSString*)identifier {
    if (!identifier || !self.state) return;
    const Ulid mediaId(identifier.UTF8String ?: "");
    const DocumentSource* source = self.state->document.FindSource(mediaId);
    if (!source) return;
    const LibraryMedia* media = self.state->document.FindLibraryMedia(mediaId);
    for (const auto& pending : self.state->pendingWaveforms)
        if (pending.second.media_id == mediaId) return;
    const std::filesystem::path projectPath = std::filesystem::absolute(
        std::filesystem::path(self.documentPath.UTF8String ?: ""));
    const std::filesystem::path base = projectPath.parent_path();
    std::filesystem::path input(source->path);
    if (input.is_relative()) input = base / input;
    const std::filesystem::path output =
        base / ".cutmachine" / "waveforms" / (mediaId + ".waveform");
    const std::string label =
        "Forme d'onde " + (media ? media->filename : input.filename().string());
    WaveformSettings settings;
    const Ulid taskId = self.state->mediaTasks->Enqueue(
        MediaTaskKind::Waveform, label,
        [input = input.lexically_normal(), output, duration = source->duration,
         settings](MediaTaskContext& context, std::string& taskError) {
            return GenerateAudioWaveform(input.string(), output.string(),
                                         duration, settings, context,
                                         taskError);
        });
    self.state->pendingWaveforms.emplace(taskId,
                                         PendingWaveform{mediaId, output});
    [self refreshMediaTaskStatus];
}

- (void)processCompletedMediaWaveforms {
    if (!self.state || self.state->pendingWaveforms.empty()) return;
    const std::vector<MediaTaskSnapshot> snapshots =
        self.state->mediaTasks->Snapshot();
    std::map<Ulid, MediaTaskSnapshot> byId;
    for (const MediaTaskSnapshot& task : snapshots) byId[task.id] = task;
    for (auto item = self.state->pendingWaveforms.begin();
         item != self.state->pendingWaveforms.end();) {
        const auto task = byId.find(item->first);
        if (task == byId.end() ||
            task->second.state == MediaTaskState::Queued ||
            task->second.state == MediaTaskState::Running) {
            ++item;
            continue;
        }
        if (task->second.state == MediaTaskState::Succeeded) {
            AudioWaveform waveform;
            std::string error;
            if (LoadAudioWaveform(item->second.absolute_path.string(), waveform,
                                  error)) {
                self.state->waveforms[item->second.media_id] =
                    std::move(waveform);
                self.state->overlayDirty = true;
            } else {
                self.binSummaryLabel.stringValue =
                    [NSString stringWithFormat:@"Waveform illisible : %@",
                                               CMStringFromUtf8(error)];
            }
        } else if (task->second.state == MediaTaskState::Failed) {
            self.binSummaryLabel.stringValue = [NSString
                stringWithFormat:@"Échec waveform : %@",
                                 CMStringFromUtf8(task->second.error)];
        }
        item = self.state->pendingWaveforms.erase(item);
    }
}

- (void)processCompletedMediaTranscriptions {
    if (!self.state || (self.state->pendingTranscriptions.empty() &&
                        self.state->pendingTimelineTranscriptions.empty()))
        return;
    const std::vector<MediaTaskSnapshot> snapshots =
        self.state->mediaTasks->Snapshot();
    std::map<Ulid, MediaTaskSnapshot> byId;
    for (const MediaTaskSnapshot& task : snapshots) byId[task.id] = task;
    for (auto item = self.state->pendingTranscriptions.begin();
         item != self.state->pendingTranscriptions.end();) {
        const auto task = byId.find(item->first);
        if (task == byId.end() ||
            task->second.state == MediaTaskState::Queued ||
            task->second.state == MediaTaskState::Running) {
            ++item;
            continue;
        }
        const PendingTranscription pending = item->second;
        item = self.state->pendingTranscriptions.erase(item);
        if (transcription_tasks::SettleBatchTask(
                self.state->pendingTimelineTranscriptions, pending, task->first,
                task->second.state, task->second.error))
            continue;
        if (task->second.state == MediaTaskState::Cancelled) {
            self.binSummaryLabel.stringValue = @"Transcription annulée.";
            continue;
        }
        if (task->second.state != MediaTaskState::Succeeded) {
            self.binSummaryLabel.stringValue = [NSString
                stringWithFormat:@"Échec de la transcription : %@",
                                 CMStringFromUtf8(task->second.error)];
            // AL4 -- the weights the task found unusable: why, and what to
            // set.
            if (pending.hesitations)
                [self showHesitationsRefusal:task->second.error];
            continue;
        }

        Transcript transcript;
        std::string message;
        // ITW3 -- captions built here cut on the same words as every tool.
        if (!LoadSourceWords(pending.absolute_path.parent_path().parent_path(),
                             pending.media_id, transcript, message)) {
            self.binSummaryLabel.stringValue =
                [NSString stringWithFormat:@"Transcript illisible : %@",
                                           CMStringFromUtf8(message)];
            continue;
        }
        if (pending.timeline_id != self.state->activeTimelineId) {
            self.binSummaryLabel.stringValue =
                @"Transcript prêt · revenez sur la timeline d’origine puis "
                 "relancez l’action pour créer S1.";
            continue;
        }

        transcription_tasks::SubtitleTrackPlan plan =
            transcription_tasks::SubtitleTrackOfMedia(
                self.state->document, transcript, pending.media_id);
        if (plan.refusal == transcription_tasks::SubtitleTrackRefusal::NoCue) {
            self.binSummaryLabel.stringValue =
                @"Transcript prêt · ce rush n’est pas présent sur la "
                 "timeline active.";
            continue;
        }
        if (plan.refusal ==
            transcription_tasks::SubtitleTrackRefusal::Overlap) {
            self.binSummaryLabel.stringValue =
                @"Transcript prêt · les occurrences du rush se chevauchent; "
                 "impossible de créer une seule piste S1.";
            continue;
        }
        [self applySubtitleTrackPlan:plan
                                line:transcription_tasks::MediaSubtitlesLine(
                                         plan.cues.size())];
    }

    for (auto item = self.state->pendingTimelineTranscriptions.begin();
         item != self.state->pendingTimelineTranscriptions.end();) {
        if (!item->second.task_ids.empty()) {
            ++item;
            continue;
        }
        PendingTimelineTranscription batch = std::move(item->second);
        item = self.state->pendingTimelineTranscriptions.erase(item);
        if (!batch.error.empty()) {
            self.binSummaryLabel.stringValue = [NSString
                stringWithFormat:@"Transcription de la timeline échouée : %@",
                                 CMStringFromUtf8(batch.error)];
            if (batch.hesitations &&
                batch.error != "timeline transcription cancelled")
                [self showHesitationsRefusal:batch.error];
            continue;
        }
        if (batch.timeline_id != self.state->activeTimelineId) {
            self.binSummaryLabel.stringValue =
                @"Transcripts prêts · revenez sur la timeline d’origine puis "
                 "relancez l’action pour créer S1.";
            continue;
        }

        std::map<Ulid, Transcript> transcripts;
        std::string message;
        bool loaded = true;
        for (const auto& transcriptPath : batch.transcript_paths) {
            Transcript transcript;
            if (!LoadSourceWords(
                    transcriptPath.second.parent_path().parent_path(),
                    transcriptPath.first, transcript, message)) {
                loaded = false;
                break;
            }
            transcripts.emplace(transcriptPath.first, std::move(transcript));
        }
        if (!loaded) {
            self.binSummaryLabel.stringValue = [NSString
                stringWithFormat:@"Transcript de timeline illisible : %@",
                                 CMStringFromUtf8(message)];
            continue;
        }

        transcription_tasks::SubtitleTrackPlan plan =
            transcription_tasks::SubtitleTrackOfTimeline(self.state->document,
                                                         transcripts);
        if (plan.refusal == transcription_tasks::SubtitleTrackRefusal::NoCue) {
            self.binSummaryLabel.stringValue =
                @"Transcription terminée, mais aucun mot ne correspond aux "
                 "coupes de la timeline.";
            continue;
        }
        if (plan.refusal ==
            transcription_tasks::SubtitleTrackRefusal::Overlap) {
            self.binSummaryLabel.stringValue =
                @"Transcripts prêts · plusieurs pistes audio parlées se "
                 "chevauchent; impossible de créer une seule piste S1.";
            continue;
        }
        [self applySubtitleTrackPlan:plan
                                line:transcription_tasks::TimelineSubtitlesLine(
                                         plan.cues.size())];
    }
}

// DC3 -- the track S1 of a transcription applied as one edit of the
// timeline, and the media panel's line: `line` once it is in, the refusal
// otherwise.
- (void)applySubtitleTrackPlan:(ui::transcription_tasks::SubtitleTrackPlan&)plan
                          line:(const std::string&)line {
    EditError editError = EditError::None;
    std::string message;
    if (![self applyAndPersistTimelineOperation:Operation{
                                                    std::move(*plan.operation)}
                                          error:editError
                                        message:message]) {
        self.binSummaryLabel.stringValue = [NSString
            stringWithFormat:@"Sous-titres non créés (%@) : %@",
                             CMStringFromUtf8(EditErrorName(editError)),
                             CMStringFromUtf8(message)];
        return;
    }
    [self refreshTimelineAfterEditFromPosition:self.state->requestedPosition];
    self.state->overlayDirty = true;
    self.binSummaryLabel.stringValue = CMStringFromUtf8(line);
}

- (void)loadOrEnqueueThumbnailForMediaIdentifier:(NSString*)identifier {
    if ([self stageThumbnailForMediaIdentifier:identifier])
        [self.mediaCollection reloadData];
}

// PERF-2026-09. Returns whether the collection view now shows something it
// did not before, so a caller loading a whole library can reload it once
// instead of once per rush. -reloadData is O(items), so the startup loop was
// quadratic in the number of rushes on top of reading each thumbnail off the
// drive on the main thread.
- (BOOL)stageThumbnailForMediaIdentifier:(NSString*)identifier {
    if (!identifier || !self.state || self.mediaThumbnails[identifier])
        return NO;
    const Ulid mediaId(identifier.UTF8String ?: "");
    const LibraryMedia* media = self.state->document.FindLibraryMedia(mediaId);
    if (media && !media->has_video) return NO;
    const std::filesystem::path projectPath = std::filesystem::absolute(
        std::filesystem::path(self.documentPath.UTF8String ?: ""));
    const std::filesystem::path output = projectPath.parent_path() /
                                         ".cutmachine" / "thumbnails" /
                                         (mediaId + ".png");
    NSImage* image = [[NSImage alloc]
        initWithContentsOfFile:[NSString stringWithUTF8String:output.c_str()]];
    if (image) {
        self.mediaThumbnails[identifier] = image;
        return YES;
    }
    [self enqueueThumbnailForMediaIdentifier:identifier];
    return NO;
}

- (void)enqueueThumbnailForMediaIdentifier:(NSString*)identifier {
    if (!identifier || !self.state) return;
    const Ulid mediaId(identifier.UTF8String ?: "");
    const DocumentSource* source = self.state->document.FindSource(mediaId);
    if (!source) return;
    const LibraryMedia* media = self.state->document.FindLibraryMedia(mediaId);
    if (media && !media->has_video) {
        self.binSummaryLabel.stringValue =
            @"Ce média est audio seul · aucune vignette à générer.";
        return;
    }
    for (const auto& pending : self.state->pendingThumbnails)
        if (pending.second.media_id == mediaId) return;
    const std::filesystem::path projectPath = std::filesystem::absolute(
        std::filesystem::path(self.documentPath.UTF8String ?: ""));
    const std::filesystem::path base = projectPath.parent_path();
    std::filesystem::path input(source->path);
    if (input.is_relative()) input = base / input;
    const std::filesystem::path output =
        base / ".cutmachine" / "thumbnails" / (mediaId + ".png");
    const std::string label =
        "Vignettes " + (media ? media->filename : input.filename().string());
    ThumbnailSettings settings;
    const Ulid taskId = self.state->mediaTasks->Enqueue(
        MediaTaskKind::Thumbnail, label,
        [input = input.lexically_normal(), output, duration = source->duration,
         settings](MediaTaskContext& context, std::string& taskError) {
            return GenerateMediaThumbnail(input.string(), output.string(),
                                          duration, settings, context,
                                          taskError);
        });
    self.state->pendingThumbnails.emplace(taskId,
                                          PendingThumbnail{mediaId, output});
    [self refreshMediaTaskStatus];
}

- (void)processCompletedMediaThumbnails {
    if (!self.state || self.state->pendingThumbnails.empty()) return;
    const std::vector<MediaTaskSnapshot> snapshots =
        self.state->mediaTasks->Snapshot();
    std::map<Ulid, MediaTaskSnapshot> byId;
    for (const MediaTaskSnapshot& task : snapshots) byId[task.id] = task;
    bool reload = false;
    for (auto item = self.state->pendingThumbnails.begin();
         item != self.state->pendingThumbnails.end();) {
        const auto task = byId.find(item->first);
        if (task == byId.end() ||
            task->second.state == MediaTaskState::Queued ||
            task->second.state == MediaTaskState::Running) {
            ++item;
            continue;
        }
        if (task->second.state == MediaTaskState::Succeeded) {
            NSString* identifier =
                [NSString stringWithUTF8String:item->second.media_id.c_str()];
            NSImage* image = [[NSImage alloc]
                initWithContentsOfFile:
                    [NSString stringWithUTF8String:item->second.absolute_path
                                                       .c_str()]];
            if (image) {
                self.mediaThumbnails[identifier] = image;
                reload = true;
            } else {
                self.binSummaryLabel.stringValue =
                    @"La vignette générée est illisible.";
            }
        } else if (task->second.state == MediaTaskState::Failed) {
            self.binSummaryLabel.stringValue = [NSString
                stringWithFormat:@"Échec vignette : %@",
                                 CMStringFromUtf8(task->second.error)];
        }
        item = self.state->pendingThumbnails.erase(item);
    }
    if (reload) [self.mediaCollection reloadData];
}

// DC3 -- docs/roadmap/DECOUPAGE-2026-10.md. A relink, single or in batch,
// is one transaction of the project's history; the document shown is then
// rebuilt from the project.
- (BOOL)commitRelink:(std::vector<ProjectRelinkItem>)items
               error:(EditError&)error
             message:(std::string&)message {
    Project stagedProject = self.state->project;
    ProjectEditLog stagedProjectLog = self.state->projectEditLog;
    ProjectOperation relink =
        RelinkProjectMediaOperation{std::move(items), std::nullopt};
    if (!stagedProjectLog.Apply(stagedProject, std::move(relink), error,
                                message) ||
        ![self commitProjectCandidate:stagedProject
                              editLog:self.state->editLog
                           projectLog:stagedProjectLog
                              message:message])
        return NO;
    self.state->project = std::move(stagedProject);
    self.state->projectEditLog = std::move(stagedProjectLog);
    self.state->lastHistoryDomain = HistoryDomain::Project;
    self.state->document =
        self.state->project.MakeDocument(self.state->activeTimelineId);
    return YES;
}

// DC3 -- what follows a committed relink of `relinked`, single or in batch.
// The tasks and caches derived from the old files go (PendingMediaTasks.h,
// StaleRelinkCaches), the decoders and the sound reopen once for all of
// them, and each rush's thumbnail, waveform and, when asked for, proxy are
// made again from its new file. False, with `audioError`, when the sound
// could not be reopened.
- (BOOL)followRelinkOfMedia:(const std::set<Ulid>&)relinked
                 audioError:(std::string&)audioError {
    MediaTaskManager& tasks = *self.state->mediaTasks;
    for (const Ulid& task : ui::media_tasks::ForgetTasksOfMedia(
             self.state->pendingProxies, relinked))
        tasks.Cancel(task);
    for (const Ulid& task : ui::media_tasks::ForgetTasksOfMedia(
             self.state->pendingWaveforms, relinked))
        tasks.Cancel(task);
    for (const Ulid& task : ui::media_tasks::ForgetTasksOfMedia(
             self.state->pendingThumbnails, relinked))
        tasks.Cancel(task);
    for (const Ulid& task : ui::media_tasks::ForgetTranscriptionsOfMedia(
             self.state->pendingTranscriptions,
             self.state->pendingTimelineTranscriptions, relinked))
        tasks.Cancel(task);

    const std::filesystem::path projectPath = std::filesystem::absolute(
        std::filesystem::path(self.documentPath.UTF8String ?: ""));
    const std::filesystem::path base = projectPath.parent_path();
    for (const Ulid& mediaId : relinked) {
        std::error_code ignored;
        for (const std::filesystem::path& stale :
             StaleRelinkCaches(base, mediaId))
            std::filesystem::remove_all(stale, ignored);
        self.state->waveforms.erase(mediaId);
        [self.mediaThumbnails
            removeObjectForKey:[NSString stringWithUTF8String:mediaId.c_str()]];
        if (const LibraryMedia* media =
                self.state->document.FindLibraryMedia(mediaId))
            self.state->mediaMetadata[mediaId] = *media;
    }

    [self reloadDecodeWorkers];
    auto audio = std::make_unique<AudioPlayback>();
    const bool audioReady =
        audio->Open(self.state->document, base.string(), audioError);
    self.state->audioPlayback = std::move(audio);
    [self rebuildMediaList];
    for (const Ulid& mediaId : relinked) {
        NSString* identifier = [NSString stringWithUTF8String:mediaId.c_str()];
        [self loadOrEnqueueThumbnailForMediaIdentifier:identifier];
        const LibraryMedia* media =
            self.state->document.FindLibraryMedia(mediaId);
        if (!media) continue;
        if (media->has_audio)
            [self loadOrEnqueueWaveformForMediaIdentifier:identifier];
        if (self.state->automaticProxiesEnabled && WantsAutomaticProxy(*media))
            [self enqueueProxyForMediaIdentifier:identifier];
        if (self.state->sourceMonitorId == mediaId) {
            self.sourceMonitorTitleLabel.stringValue =
                [NSString stringWithFormat:@"SOURCE — %@",
                                           CMStringFromUtf8(media->filename)];
            self.sourceOfflineMediaLabel.hidden =
                self.state->offlineSourceIds.count(mediaId) == 0;
        }
    }
    return audioReady;
}

- (void)processCompletedMediaRelinks {
    if (!self.state || self.state->pendingRelinks.empty()) return;
    const std::vector<MediaTaskSnapshot> snapshots =
        self.state->mediaTasks->Snapshot();
    std::map<Ulid, MediaTaskSnapshot> byId;
    for (const MediaTaskSnapshot& task : snapshots) byId[task.id] = task;
    for (auto item = self.state->pendingRelinks.begin();
         item != self.state->pendingRelinks.end();) {
        const auto task = byId.find(item->first);
        if (task == byId.end() ||
            task->second.state == MediaTaskState::Queued ||
            task->second.state == MediaTaskState::Running) {
            ++item;
            continue;
        }
        PendingRelink pending = item->second;
        item = self.state->pendingRelinks.erase(item);
        if (task->second.state != MediaTaskState::Succeeded) {
            if (task->second.state == MediaTaskState::Failed)
                self.binSummaryLabel.stringValue = [NSString
                    stringWithFormat:@"Reconnexion refusée : %@",
                                     CMStringFromUtf8(task->second.error)];
            continue;
        }

        if (!self.state->document.FindLibraryMedia(pending.media_id)) continue;
        std::string message;
        EditError editError = EditError::None;
        if (![self commitRelink:std::vector<ProjectRelinkItem> {
                { pending.media_id, pending.result->media, pending.stored_path }
            }
                          error:editError
                        message:message]) {
            self.binSummaryLabel.stringValue = [NSString
                stringWithFormat:@"Reconnexion impossible (%@) : %@",
                                 CMStringFromUtf8(EditErrorName(editError)),
                                 CMStringFromUtf8(message)];
            continue;
        }
        std::string audioError;
        const BOOL audioReady =
            [self followRelinkOfMedia:std::set<Ulid>{pending.media_id}
                           audioError:audioError];
        self.binSummaryLabel.stringValue =
            audioReady
                ? @"Média reconnecté · caches en cours de régénération"
                : [NSString stringWithFormat:
                                @"Média reconnecté · audio indisponible : %@",
                                CMStringFromUtf8(audioError)];
    }
}

- (void)processCompletedBatchRelinks {
    if (!self.state || self.state->pendingBatchRelinks.empty()) return;
    const std::vector<MediaTaskSnapshot> snapshots =
        self.state->mediaTasks->Snapshot();
    std::map<Ulid, MediaTaskSnapshot> byId;
    for (const MediaTaskSnapshot& task : snapshots) byId[task.id] = task;
    for (auto item = self.state->pendingBatchRelinks.begin();
         item != self.state->pendingBatchRelinks.end();) {
        const auto task = byId.find(item->first);
        if (task == byId.end() ||
            task->second.state == MediaTaskState::Queued ||
            task->second.state == MediaTaskState::Running) {
            ++item;
            continue;
        }
        std::shared_ptr<BatchRelinkResult> result = item->second.result;
        item = self.state->pendingBatchRelinks.erase(item);
        if (task->second.state != MediaTaskState::Succeeded) {
            if (task->second.state == MediaTaskState::Failed)
                self.binSummaryLabel.stringValue = [NSString
                    stringWithFormat:@"Reconnexion en lot échouée : %@",
                                     CMStringFromUtf8(task->second.error)];
            continue;
        }
        if (result->replacements.empty()) {
            self.binSummaryLabel.stringValue = CMStringFromUtf8(
                ui::media_tasks::BatchRelinkSummary(0, *result, true));
            continue;
        }

        std::set<Ulid> relinkedIds;
        std::vector<ProjectRelinkItem> items;
        items.reserve(result->replacements.size());
        for (const RelinkReplacement& replacement : result->replacements) {
            relinkedIds.insert(replacement.media_id);
            items.push_back({replacement.media_id, replacement.media,
                             replacement.stored_path});
        }
        std::string message;
        EditError editError = EditError::None;
        if (![self commitRelink:std::move(items)
                          error:editError
                        message:message]) {
            self.binSummaryLabel.stringValue = [NSString
                stringWithFormat:@"Reconnexion en lot annulée (%@) : %@",
                                 CMStringFromUtf8(EditErrorName(editError)),
                                 CMStringFromUtf8(message)];
            continue;
        }
        std::string audioError;
        const BOOL audioReady = [self followRelinkOfMedia:relinkedIds
                                               audioError:audioError];
        self.binSummaryLabel.stringValue =
            CMStringFromUtf8(ui::media_tasks::BatchRelinkSummary(
                relinkedIds.size(), *result, audioReady));
    }
}

- (void)commitMediaImportBatch:(ProbedImportBatch*)batch {
    if (!batch) return;
    const std::string targetBin =
        batch->target_bin.empty() ||
                self.state->document.FindBin(batch->target_bin)
            ? batch->target_bin
            : std::string{};
    IngestOutcome outcome;
    std::string errorName;
    std::string message;
    [self commitProbedMedia:batch->files
               documentPath:batch->document_path
                  targetBin:targetBin
                    outcome:outcome
                  errorName:errorName
                    message:message];
}

// PRD7 -- docs/roadmap/PRODUIT-2026-10.md. The engine adds what the task
// read (AddProbedMedia, Ingest.h), as it does for --ingest: known files, new
// ones, the target bin, the audio level. What stays here is the window's:
// putting the document back if it does not validate or cannot be written,
// and what a new rush needs on screen.
//
// F2.4 -- ROADMAP.md. The File menu's import and an agent's ingest_media
// (McpLiveBackend::SetIngestCommitCallback) both end here, so that a rush an
// agent imports reaches the browser as one imported by hand. An unset
// `targetBin` leaves a known rush in its bin, as --ingest does; a set one,
// the root (empty) included, files it there.
//
// DEC32 (PRD7) -- docs/roadmap/PRODUIT-2026-10.md. The new rushes and the
// moves are the plan's IngestMediaOperation, applied through the timeline's
// journal on copies and published once written (S3): Cmd+Z takes an import
// back. A target bin the document no longer has is refused by name.
- (BOOL)commitProbedMedia:(const std::vector<ProbedIngestFile>&)files
             documentPath:(const std::filesystem::path&)documentPath
                targetBin:(const std::optional<Ulid>&)targetBin
                  outcome:(IngestOutcome&)outcome
                errorName:(std::string&)errorName
                  message:(std::string&)message {
    errorName.clear();
    message.clear();
    const IngestPlan plan = PlanProbedMedia(
        self.state->document, documentPath.parent_path(), files, targetBin);
    outcome = plan.outcome;
    Document stagedDocument = self.state->document;
    EditLog stagedLog = self.state->editLog;
    if (plan.HasJournalEntry()) {
        EditError editError = EditError::None;
        if (!stagedLog.Apply(stagedDocument, plan.operation, editError,
                             message))
            errorName = EditErrorName(editError);
    }
    const size_t added = outcome.added_ids.size();
    const size_t completed = outcome.completed_ids.size();
    const size_t moved = outcome.moved;
    const size_t rejected = outcome.errors.size();
    // The rushes whose metadata the document has just learnt: the new ones,
    // and those it knew without having read them.
    std::vector<Ulid> readMedia = outcome.added_ids;
    readMedia.insert(readMedia.end(), outcome.completed_ids.begin(),
                     outcome.completed_ids.end());

    if (errorName.empty() && outcome.changed) {
        if (!stagedDocument.Validate(message)) {
            errorName = "ValidationFailed";
        } else if (![self persistStagedDocument:stagedDocument
                                        editLog:stagedLog
                                        message:message]) {
            errorName = "IoError";
        }
    }
    if (!errorName.empty()) {
        self.binSummaryLabel.stringValue =
            [NSString stringWithFormat:@"Import impossible : %@",
                                       CMStringFromUtf8(message)];
        return NO;
    }
    if (outcome.changed) {
        self.state->document = std::move(stagedDocument);
        self.state->editLog = std::move(stagedLog);
        self.state->lastHistoryDomain = HistoryDomain::Timeline;
    }
    // PERF10 -- no decoder is opened for an imported rush: the monitor opens
    // one when it first shows it. The file was probed a moment ago, so it is
    // not offline.
    for (const Ulid& mediaId : readMedia) {
        const LibraryMedia* media =
            self.state->document.FindLibraryMedia(mediaId);
        if (media) self.state->mediaMetadata[mediaId] = *media;
    }
    if (!readMedia.empty()) {
        auto audio = std::make_unique<AudioPlayback>();
        std::string audioError;
        if (audio->Open(self.state->document,
                        documentPath.parent_path().string(), audioError))
            self.state->audioPlayback = std::move(audio);
    }
    for (const Ulid& mediaId : readMedia) {
        const LibraryMedia* media =
            self.state->document.FindLibraryMedia(mediaId);
        if (!media) continue;
        if (self.state->automaticProxiesEnabled && WantsAutomaticProxy(*media))
            [self enqueueProxyForMediaIdentifier:
                      [NSString stringWithUTF8String:mediaId.c_str()]];
        if (media->has_audio)
            [self loadOrEnqueueWaveformForMediaIdentifier:
                      [NSString stringWithUTF8String:mediaId.c_str()]];
        [self loadOrEnqueueThumbnailForMediaIdentifier:
                  [NSString stringWithUTF8String:mediaId.c_str()]];
    }
    // The bin the rushes went to is shown; without one, new rushes are at
    // the root, and an ingest that added none leaves the selection alone.
    NSString* selected = nil;
    if (targetBin)
        selected = targetBin->empty()
                       ? @"__root__"
                       : [NSString stringWithUTF8String:targetBin->c_str()];
    else if (added)
        selected = @"__root__";
    [self refreshBinControlsSelecting:selected];
    NSMutableArray<NSString*>* results = [NSMutableArray array];
    if (added)
        [results addObject:[NSString stringWithFormat:@"%lu rush%@ importé%@",
                                                      (unsigned long)added,
                                                      added == 1 ? @"" : @"es",
                                                      added == 1 ? @"" : @"s"]];
    if (completed)
        [results
            addObject:[NSString stringWithFormat:@"%lu rush%@ complété%@",
                                                 (unsigned long)completed,
                                                 completed == 1 ? @"" : @"es",
                                                 completed == 1 ? @"" : @"s"]];
    if (moved)
        [results addObject:[NSString stringWithFormat:@"%lu rush%@ déplacé%@",
                                                      (unsigned long)moved,
                                                      moved == 1 ? @"" : @"es",
                                                      moved == 1 ? @"" : @"s"]];
    if (rejected)
        [results
            addObject:[NSString stringWithFormat:@"%lu refusé%@",
                                                 (unsigned long)rejected,
                                                 rejected == 1 ? @"" : @"s"]];
    if (results.count == 0) [results addObject:@"Aucun changement"];
    self.binSummaryLabel.stringValue =
        [results componentsJoinedByString:@" · "];
    return YES;
}

@end
