#include "McpToolProfiles.h"

#include <algorithm>

std::vector<std::string> McpToolDomains() {
    using namespace mcp_domain;
    return {kEdit,    kSequence,   kClip,       kCaption,  kProject, kSpeech,
            kPicture, kColor,      kSound,      kDelivery, kAfter,   kSession,
            kMotion,  kMotionClip, kGeneration, kVoice};
}

const std::vector<McpToolProfile>& McpToolProfiles() {
    using namespace mcp_domain;
    static const std::vector<McpToolProfile> profiles = {
        {"full", "every tool of the catalog", true, {}, {}},
        // PF1 -- for an agent that makes motion design and hands it to After
        // Effects: the three domains whole, and from the others what the
        // motion-design procedure names (tests/mcp_tools_tests.cc checks it)
        // and what a composition needs around it -- a project and its
        // timelines, a clip under it, the music it is timed on, a look at the
        // result, its export, undo and the tasks a render runs as.
        {"motion",
         "motion design: compositions, motion clips and After Effects, with "
         "the project, timeline, music and export tools they need",
         false,
         {kMotion, kMotionClip, kAfter},
         {// project
          "get_procedure", "create_project", "open_project", "ingest_media",
          "describe", "list_timelines", "add_timeline", "clone_timeline",
          "remove_timeline", "rename_timeline", "set_active_timeline",
          // edit, sequence
          "insert_clip", "move_clip", "trim_clip", "remove_clip", "add_track",
          // session
          "undo", "redo", "get_task", "list_tasks", "cancel_task",
          // picture
          "read_frame", "contact_sheet",
          // sound: the music a composition is timed on
          "analyze_audio_beats", "list_audio_beats", "list_tempo_grid",
          "list_music_structure",
          // delivery
          "check_timeline", "export_timeline", "export_timelines",
          "verify_export"}},
        // PA10 -- for an agent that edits
        // an interview: speech, captions and the session whole, and from
        // the others what the monter-une-itw procedure names
        // (tests/mcp_tools_tests.cc checks it) with the plain edits, the
        // timelines and the delivery a film needs around them.
        {"itw",
         "interview editing: speech, word cuts and captions, with the "
         "project, edit, picture, colour, sound and delivery tools they need",
         false,
         {kSpeech, kCaption, kSession},
         {// project
          "get_procedure", "create_project", "open_project", "ingest_media",
          "describe", "list_timelines", "add_timeline", "clone_timeline",
          "remove_timeline", "rename_timeline", "set_active_timeline",
          "choose_timeline_variant", "create_timeline_variants",
          "query_project_archive",
          // the window: what the person looks at, and their markers
          "get_editor_view",
          // edit
          "insert_clip", "move_clip", "trim_clip", "remove_clip", "split_clip",
          "delete_timeline_range", "paste_clips", "remove_linked_clips",
          "ripple_trim", "roll_edit", "edit_source_range", "delete_gap",
          // sequence
          "update_sequence", "add_track", "add_marker", "update_marker",
          "remove_marker", "add_transition",
          // clip
          "set_clip_framing", "set_clip_mask", "analyze_person_matte",
          "track_subject_framing", "stabilize_clip", "set_clip_audio",
          "set_clip_enabled", "paste_clip_attributes",
          // picture: the cutaways and the look at a cut
          "analyze_shot_quality", "describe_shots", "inspect_cut",
          "list_stable_windows", "media_sheet", "read_frame", "review_cuts",
          "search_shots", "contact_sheet", "cut_sheet",
          // colour
          "apply_cdl", "conform_color_management", "export_cdl",
          "measure_color", "propose_grade", "set_media_color_input",
          // sound
          "analyze_timeline_audio", "measure_audio_offset", "propose_ducking",
          "sync_audio",
          // delivery
          "check_timeline", "export_timeline", "export_timelines",
          "verify_export", "timeline_stats", "export_resolve_xml",
          "send_to_resolve",
          // motion: a title card laid on the film
          "add_motion_template", "list_motion_templates", "place_motion_clip"}},
        // PA10 -- for an agent that cuts a reel or an ad: a clip's
        // settings, the pictures, the sound, generation, motion clips and
        // the session whole, and from the others what the monter-un-reel
        // procedure names with the edits and the delivery around them.
        {"reel",
         "reels and ads: clip speed, framing and animation, pictures, music "
         "and generation, with the project, edit, colour, caption and "
         "delivery tools they need",
         false,
         {kClip, kPicture, kSound, kGeneration, kMotionClip, kSession},
         {// project
          "get_procedure", "create_project", "open_project", "ingest_media",
          "describe", "list_timelines", "add_timeline", "clone_timeline",
          "remove_timeline", "rename_timeline", "set_active_timeline",
          "choose_timeline_variant", "get_editor_view",
          // edit
          "insert_clip", "move_clip", "trim_clip", "remove_clip", "split_clip",
          "roll_edit", "ripple_trim", "split_at_interval", "slip_edit",
          "delete_gap", "edit_source_range", "paste_clips",
          // sequence: a declined format's clone keeps its locked tracks
          "add_track", "add_transition", "update_transition",
          "remove_transition", "conform_sequence", "update_sequence",
          "set_track_lock", "add_marker",
          // colour
          "conform_color_management", "propose_exposure", "propose_grade",
          "set_sequence_lut", "match_color",
          // delivery
          "check_timeline", "export_timeline", "export_timelines",
          "verify_export", "timeline_stats", "export_resolve_xml",
          "send_to_resolve",
          // motion: a title card laid on the film
          "add_motion_template", "list_motion_templates", "render_motion_frame",
          // speech and captions, for a face to camera
          "get_timeline_transcript", "generate_captions", "add_caption_style",
          "check_caption_legibility"}},
        // H9 -- the slim engine (headless/CMakeLists.txt, CUTMACHINE_SLIM):
        // what reads nothing but the project package -- its document, and
        // the transcripts, word timings and analyses already stored in it.
        // Nothing here decodes a picture or a sound, transcribes, exports a
        // film or drives another program: the project is transcribed and
        // aligned where the rushes are, edited here, and checked and
        // delivered there again. TX7 -- text is measured and drawn by the
        // engine itself, in the fonts it carries: a motion frame and the
        // captions' lines are its own work, not a rush's. Read from each
        // dispatcher's backend calls (McpBackend.h), by name for the domains
        // that mix the two.
        {"slim",
         "edits on a project prepared elsewhere: timelines, word cuts on "
         "its stored transcripts, captions, motion frames, plans and "
         "exchange formats, without reading a picture or a sound",
         false,
         {kEdit, kSequence, kSession},
         {// project: the package and its archive, never a rush
          "get_procedure", "create_project", "open_project", "describe",
          "list_timelines", "add_timeline", "clone_timeline", "remove_timeline",
          "rename_timeline", "set_active_timeline", "set_timeline_bin",
          "choose_timeline_variant", "create_timeline_variants",
          "archive_project", "backup_project_archive", "import_project_archive",
          "project_archive_status", "query_project_archive",
          "restore_project_archive", "sync_project_archive",
          // speech: the stored transcripts, word timings and onsets
          "get_timeline_transcript", "list_source_words", "list_timeline_words",
          "list_speech_blocks", "list_speech_onsets", "list_speakers",
          "inspect_speech_selection", "list_disfluencies", "clean_disfluencies",
          "remove_words", "remove_source_ranges", "create_interview_short",
          "tighten_pauses", "trim_boundary_air", "close_junction_air",
          // captions: their text and styles, and since TX7 the cartons cut
          // from the stored words, measured by the engine's own caption
          // renderer (CaptionRenderer.h). Not train_caption_breaks, which
          // runs its own trainer, nor check_caption_legibility, which reads
          // the picture under them.
          "import_srt", "set_clip_caption", "add_caption_style",
          "update_caption_style", "remove_caption_style", "generate_captions",
          "translate_captions",
          // clip settings
          "list_clip_framing", "set_clip_framing", "set_clip_mask",
          "set_clip_animation", "set_clip_audio", "set_clip_blur",
          "set_clip_effects", "set_clip_enabled", "set_clip_link",
          "set_clip_opacity", "set_clip_speed", "split_link_groups",
          "paste_clip_attributes", "paste_clip_grade",
          // picture: the stored shot analyses and descriptions
          "describe_shots", "search_shots", "list_shot_quality",
          "list_stable_windows", "locate_source_frame",
          // colour: the document's settings and decision lists
          "apply_cdl", "export_cdl", "conform_color_management",
          // sound: the stored beats and tempo
          "list_audio_beats", "list_tempo_grid", "list_music_structure",
          "list_clip_tempo_beats", "place_sound_stem",
          // delivery: exchange formats, written from the document
          "timeline_stats", "export_edl", "export_edl_markers",
          "import_edl_markers", "export_fcpxml", "export_otio",
          "export_resolve_xml", "import_resolve_timeline",
          // motion: compositions as data, and since TX7 their frames and
          // their texts measured -- a picture or a video they show is read
          // by FFmpeg, which this engine lacks, and refused by name. Not
          // render_motion_video, which needs an ffmpeg program to encode.
          "render_motion_frame", "check_motion_safe_area",
          "humanize_motion_composition", "list_fonts", "list_motion_templates",
          "add_motion_template", "save_motion_template",
          "list_motion_compositions", "add_motion_composition",
          "describe_motion_composition", "edit_motion_composition",
          "remove_motion_composition", "read_motion_kit", "save_motion_kit",
          "edit_motion_kit", "restore_motion_kit", "insert_motion_clip",
          "set_clip_motion_props"}},
    };
    return profiles;
}

const McpToolProfile& FullMcpToolProfile() { return McpToolProfiles().front(); }

const McpToolProfile* FindMcpToolProfile(const std::string& name) {
    for (const McpToolProfile& profile : McpToolProfiles()) {
        if (profile.name == name) return &profile;
    }
    return nullptr;
}

std::string McpToolProfileNames() {
    std::string names;
    for (const McpToolProfile& profile : McpToolProfiles()) {
        names += (names.empty() ? "" : ", ") + profile.name;
    }
    return names;
}

bool McpToolProfileServes(const McpToolProfile& profile,
                          const std::string& domain, const std::string& tool) {
    if (profile.everything) return true;
    const auto has = [](const std::vector<std::string>& names,
                        const std::string& name) {
        return std::find(names.begin(), names.end(), name) != names.end();
    };
    return has(profile.domains, domain) || has(profile.tools, tool);
}
