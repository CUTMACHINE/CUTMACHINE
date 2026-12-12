// IE8 -- docs/roadmap/INSPECTEUR-2026-11.md, issue #384. Some of one clip's
// attributes pasted onto others (ClipAttributePaste.h): one step undone to
// the byte, the sound attributes on the linked sound, the keys at the same
// distance from the head or stretched to the target, what a clip cannot
// take skipped by attribute, and the order of the boxes deciding nothing.
// Portable: no AppKit, no Metal, no FFmpeg.

#include "ClipAttributePaste.h"
#include "EditLog.h"

#include <algorithm>
#include <iostream>
#include <string>
#include <vector>

#include "TestSupport.h"

namespace {

const Ulid kMedia = "01K40000000000000000000001";
const Ulid kVideoTrack = "01K40000000000000000000002";
const Ulid kAudioTrack = "01K40000000000000000000003";
const Ulid kShot0 = "01K40000000000000000000010";
const Ulid kShot1 = "01K40000000000000000000011";
const Ulid kShot2 = "01K40000000000000000000012";
const Ulid kShot3 = "01K40000000000000000000013";
const Ulid kSound0 = "01K40000000000000000000020";
const Ulid kSound1 = "01K40000000000000000000021";
const Ulid kSound3 = "01K40000000000000000000023";
const Ulid kGroup0 = "01K40000000000000000000030";
const Ulid kGroup1 = "01K40000000000000000000031";
const Ulid kGroup3 = "01K40000000000000000000033";

DocumentClip Clip(const Ulid& id, int64_t timelineFrame, int64_t frames,
                  int64_t sourceFrame, const Ulid& group) {
    DocumentClip clip;
    clip.id = id;
    clip.source_id = kMedia;
    clip.source_in = {sourceFrame, 25};
    clip.duration = {frames, 25};
    clip.timeline_in = {timelineFrame, 25};
    clip.include_audio = false;
    clip.link_group_id = group;
    return clip;
}

// Four shots on V1: 0 and 1 linked to a sound each, 2 alone and twice as
// long, 3 short (10 frames) and linked to a short sound.
Document PasteDocument() {
    Document document;
    document.sequence.frame_rate = {25, 1};
    LibraryMedia media;
    media.id = kMedia;
    media.path = "rush.mov";
    media.filename = "rush.mov";
    media.codec = "h264";
    media.orientation = "landscape";
    media.has_video = true;
    media.has_audio = true;
    media.audio_rate = 48000;
    media.audio_channels = 2;
    media.width = 1920;
    media.height = 1080;
    media.rate = {25, 1};
    media.duration = {1000, 25};
    media.metadata_complete = true;
    document.library.push_back(media);
    document.sources.push_back(
        {media.id, media.path, media.rate, media.duration});
    DocumentTrack video{kVideoTrack, "video", 0, {}};
    video.clips = {
        Clip(kShot0, 0, 50, 0, kGroup0), Clip(kShot1, 50, 50, 100, kGroup1),
        Clip(kShot2, 100, 100, 200, ""), Clip(kShot3, 200, 10, 400, kGroup3)};
    DocumentTrack audio{kAudioTrack, "audio", 1, {}};
    audio.clips = {Clip(kSound0, 0, 50, 0, kGroup0),
                   Clip(kSound1, 50, 50, 100, kGroup1),
                   Clip(kSound3, 200, 10, 400, kGroup3)};
    document.sequence.tracks = {video, audio};
    return document;
}

DocumentClip& Mutable(Document& document, const Ulid& id) {
    for (DocumentTrack& track : document.sequence.tracks)
        for (DocumentClip& clip : track.clips)
            if (clip.id == id) return clip;
    throw std::runtime_error("no clip " + id);
}

ClipKeyframe Key(const char* id, int64_t frame, int32_t num, int32_t den) {
    ClipKeyframe key;
    key.id = id;
    key.time = {frame, 25};
    key.value = {num, den};
    return key;
}

bool Has(const std::vector<ClipAttributePaste::Clip>& list, const Ulid& id,
         ClipAttribute attribute) {
    for (const ClipAttributePaste::Clip& clip : list)
        if (clip.clip_id == id &&
            std::find(clip.attributes.begin(), clip.attributes.end(),
                      attribute) != clip.attributes.end())
            return true;
    return false;
}

const ClipAttributePaste::Skipped* SkippedOf(const ClipAttributePaste& paste,
                                             const Ulid& id,
                                             ClipAttribute attribute) {
    for (const ClipAttributePaste::Skipped& item : paste.skipped)
        if (item.clip_id == id && item.attribute == attribute) return &item;
    return nullptr;
}

bool Build(const Document& document, const Ulid& sourceId,
           const std::vector<Ulid>& clipIds,
           std::vector<ClipAttribute> attributes, ClipAttributePaste& paste,
           std::string& message, bool stretch = false) {
    ClipAttributeSource source;
    if (!ClipAttributeSourceOf(document, sourceId, source, message))
        return false;
    ClipAttributePasteOptions options;
    options.attributes = std::move(attributes);
    options.stretch_keyframes = stretch;
    return BuildClipAttributePaste(document, source, clipIds, options, paste,
                                   message);
}

bool ApplyPaste(EditLog& log, Document& document,
                const ClipAttributePaste& paste, std::string& message) {
    if (!paste.operation) {
        message = "no operation";
        return false;
    }
    EditError error = EditError::None;
    return log.Apply(document, *paste.operation, error, message);
}

}  // namespace

int main() {
    Test("names read back, and the dialog's default leaves the speed", [] {
        for (ClipAttribute attribute : AllClipAttributes()) {
            ClipAttribute read = ClipAttribute::Speed;
            Check(ParseClipAttributeName(ClipAttributeName(attribute), read) &&
                      read == attribute,
                  std::string("the name reads back: ") +
                      ClipAttributeName(attribute));
        }
        ClipAttribute ignored;
        Check(!ParseClipAttributeName("stabilization", ignored),
              "an unknown name is refused");
        const std::vector<ClipAttribute> defaults = DefaultClipAttributes();
        Check(defaults.size() == AllClipAttributes().size() - 1 &&
                  std::find(defaults.begin(), defaults.end(),
                            ClipAttribute::Speed) == defaults.end(),
              "every attribute but the speed is checked by default");
    });

    Test(
        "framing and opacity pasted on clips are one step, undone to the "
        "byte",
        [] {
            Document document = PasteDocument();
            DocumentClip& source = Mutable(document, kShot0);
            source.framing.mode = FramingMode::Fill;
            source.framing.scale = {6, 5};
            source.framing.position_x = {1, 10};
            source.opacity = {1, 2};
            std::string validation;
            Check(document.Validate(validation),
                  "the fixture is valid: " + validation);
            const std::string initial = document.SaveToString();
            ClipAttributePaste paste;
            std::string message;
            Check(Build(document, kShot0, {kShot1, kShot2, kShot0, kShot1},
                        {ClipAttribute::Framing, ClipAttribute::Opacity}, paste,
                        message),
                  "the paste builds: " + message);
            Check(
                paste.operation &&
                    std::holds_alternative<BatchOperation>(*paste.operation) &&
                    std::get<BatchOperation>(*paste.operation)
                            .operations.size() == 4,
                "two shots, two attributes: four operations in one batch");
            Check(Has(paste.pasted, kShot1, ClipAttribute::Framing) &&
                      Has(paste.pasted, kShot2, ClipAttribute::Opacity) &&
                      Has(paste.unchanged, kShot0, ClipAttribute::Framing) &&
                      paste.pasted.size() == 2,
                  "the source is unchanged, a clip named twice counts once");
            Check(paste.skipped.empty(), "nothing is skipped");
            EditLog log;
            Check(ApplyPaste(log, document, paste, message),
                  "the paste applies: " + message);
            const DocumentClip* shot = document.FindClip(kShot2);
            Check(shot != nullptr && shot->framing.mode == FramingMode::Fill &&
                      shot->framing.scale.num == 6 &&
                      shot->framing.position_x.den == 10 &&
                      shot->opacity.num == 1 && shot->opacity.den == 2,
                  "the shot holds the source's framing and opacity");
            const std::string pasted = document.SaveToString();
            EditError error = EditError::None;
            Check(log.AppliedCount() == 1, "one history entry");
            Check(log.Undo(document, error, message) &&
                      document.SaveToString() == initial,
                  "one undo gives back the document byte for byte");
            Check(log.Redo(document, error, message) &&
                      document.SaveToString() == pasted,
                  "and redo the pasted one");
            const std::string journal =
                log.AppliedEntries().empty()
                    ? std::string()
                    : SerializeOperation(log.AppliedEntries().back().op);
            Operation parsed;
            Check(DeserializeOperation(journal, parsed, error, message) &&
                      SerializeOperation(parsed) == journal,
                  "the step round-trips through the journal exactly");
            Check(Build(document, kShot0, {kShot1}, {ClipAttribute::Framing},
                        paste, message) &&
                      !paste.operation &&
                      Has(paste.unchanged, kShot1, ClipAttribute::Framing),
                  "a clip already framed so is no step");
        });

    Test(
        "gain and fades go to the linked sound, picture attributes to the "
        "linked shot",
        [] {
            Document document = PasteDocument();
            DocumentClip& sound = Mutable(document, kSound0);
            sound.audio_gain_db = {-6, 1};
            sound.audio_fade_in = {5, 25};
            sound.audio_fade_out = {10, 25};
            // Issue #398 -- a fade is pasted with its curve.
            sound.audio_fade_out_curve = AudioFadeCurve::EqualPower;
            Mutable(document, kShot0).framing.scale = {5, 4};
            const std::string initial = document.SaveToString();
            ClipAttributePaste paste;
            std::string message;
            // The picture named as the source: its sound gives the gain.
            Check(Build(document, kShot0, {kShot1, kShot2},
                        {ClipAttribute::Gain, ClipAttribute::Fades}, paste,
                        message),
                  "the paste builds: " + message);
            Check(Has(paste.pasted, kSound1, ClipAttribute::Gain) &&
                      Has(paste.pasted, kSound1, ClipAttribute::Fades),
                  "the sound linked to shot 1 takes the gain and the fades");
            const ClipAttributePaste::Skipped* lone =
                SkippedOf(paste, kShot2, ClipAttribute::Gain);
            Check(lone != nullptr &&
                      lone->reason.find("no sound") != std::string::npos,
                  "a shot with no sound is skipped for the gain, and why");
            EditLog log;
            Check(ApplyPaste(log, document, paste, message),
                  "the paste applies: " + message);
            const DocumentClip* linked = document.FindClip(kSound1);
            Check(
                linked != nullptr && linked->audio_gain_db.num == -6 &&
                    linked->audio_fade_in.value == 5 &&
                    linked->audio_fade_out.value == 10 &&
                    linked->audio_fade_in_curve == AudioFadeCurve::Linear &&
                    linked->audio_fade_out_curve == AudioFadeCurve::EqualPower,
                "the sound holds -6 dB and the two fades, on their curves");
            EditError error = EditError::None;
            Check(log.Undo(document, error, message) &&
                      document.SaveToString() == initial,
                  "one undo gives back the document byte for byte");
            // A sound named alone: the framing goes to its shot.
            Check(Build(document, kShot0, {kSound1}, {ClipAttribute::Framing},
                        paste, message) &&
                      Has(paste.pasted, kShot1, ClipAttribute::Framing),
                  "a sound named takes the framing to its shot: " + message);
            // The fades longer than a 10-frame clip: the gain still goes.
            Mutable(document, kSound0).audio_fade_in = {20, 25};
            Check(Build(document, kShot0, {kShot3},
                        {ClipAttribute::Gain, ClipAttribute::Fades}, paste,
                        message) &&
                      Has(paste.pasted, kSound3, ClipAttribute::Gain),
                  "the gain goes where the fades cannot: " + message);
            const ClipAttributePaste::Skipped* fades =
                SkippedOf(paste, kSound3, ClipAttribute::Fades);
            Check(fades != nullptr &&
                      fades->reason.find("longer") != std::string::npos,
                  "the fades longer than the clip are skipped, and why");
        });

    Test("keys keep their distance from the head, or stretch to the clip", [] {
        Document document = PasteDocument();
        ClipParameterAnimation zoom;
        zoom.parameter = ClipAnimatedParameter::FramingScale;
        zoom.keyframes = {Key("01K400000000000000000000K1", 0, 1, 1),
                          Key("01K400000000000000000000K2", 50, 6, 5)};
        ClipParameterAnimation fade;
        fade.parameter = ClipAnimatedParameter::Opacity;
        fade.keyframes = {Key("01K400000000000000000000K3", 25, 1, 1),
                          Key("01K400000000000000000000K4", 49, 0, 1)};
        Mutable(document, kShot0).animation = {fade, zoom};
        std::string validation;
        Check(document.Validate(validation),
              "the animated fixture is valid: " + validation);
        ClipAttributePaste paste;
        std::string message;
        Check(Build(document, kShot0, {kShot2}, {ClipAttribute::Animation},
                    paste, message),
              "the paste builds: " + message);
        Document copied = document;
        EditLog log;
        Check(ApplyPaste(log, copied, paste, message),
              "the paste applies: " + message);
        const DocumentClip* kept = copied.FindClip(kShot2);
        Check(
            kept != nullptr && kept->animation.size() == 2 &&
                kept->animation[1].keyframes[1].time == RationalTime(50, 25) &&
                kept->animation[0].keyframes[0].time == RationalTime(25, 25),
            "copied as they are, the keys sit where they sat");
        Check(Build(document, kShot0, {kShot2}, {ClipAttribute::Animation},
                    paste, message, true),
              "the stretched paste builds: " + message);
        Document stretched = document;
        Check(ApplyPaste(log, stretched, paste, message),
              "the stretched paste applies: " + message);
        const DocumentClip* longer = stretched.FindClip(kShot2);
        // Frame f of 0..49 goes to f * 99 / 49 of 0..99: the last frame on
        // the last, and a key one past the end stays one past it.
        Check(
            longer != nullptr &&
                longer->animation[1].keyframes[1].time ==
                    RationalTime(101, 25) &&
                longer->animation[0].keyframes[0].time ==
                    RationalTime(51, 25) &&
                longer->animation[0].keyframes[1].time == RationalTime(99, 25),
            "stretched to a clip twice as long, the source's last frame "
            "on the target's last");
        // Shrunk to 10 frames, a fade ending on the last frame still ends
        // on the last frame: 49 goes to 9, not to 10, one past the clip.
        Mutable(document, kShot0).animation = {fade};
        Check(Build(document, kShot0, {kShot3}, {ClipAttribute::Animation},
                    paste, message, true) &&
                  paste.operation &&
                  std::holds_alternative<SetClipAnimationOperation>(
                      *paste.operation),
              "the shrunk fade builds: " + message);
        const auto& shrunk =
            std::get<SetClipAnimationOperation>(*paste.operation).clips.front();
        Check(
            shrunk.animation.size() == 1 &&
                shrunk.animation[0].keyframes.size() == 2 &&
                shrunk.animation[0].keyframes[0].time == RationalTime(5, 25) &&
                shrunk.animation[0].keyframes[1].time == RationalTime(9, 25),
            "shrunk to 10 frames, the fade ends on frame 9");
        // Three keys a frame apart, on a clip five times shorter: they
        // land on one frame, and the first stays.
        ClipParameterAnimation shake;
        shake.parameter = ClipAnimatedParameter::FramingPositionX;
        shake.keyframes = {Key("01K400000000000000000000K5", 0, 0, 1),
                           Key("01K400000000000000000000K6", 1, 1, 50),
                           Key("01K400000000000000000000K7", 2, 0, 1)};
        Mutable(document, kShot0).animation = {shake};
        Check(Build(document, kShot0, {kShot3}, {ClipAttribute::Animation},
                    paste, message, true) &&
                  paste.operation &&
                  std::holds_alternative<SetClipAnimationOperation>(
                      *paste.operation),
              "the shrunk paste builds: " + message);
        const auto& assignment =
            std::get<SetClipAnimationOperation>(*paste.operation).clips.front();
        Check(assignment.animation.size() == 1 &&
                  assignment.animation[0].keyframes.size() == 1 &&
                  assignment.animation[0].keyframes[0].id ==
                      "01K400000000000000000000K5",
              "keys landing on one frame give way to the first");
    });

    Test(
        "a blur and an animated framing: the order of the boxes decides "
        "nothing",
        [] {
            Document document = PasteDocument();
            // The source is blurred and still; the target moves, unblurred.
            Mutable(document, kShot0).blur = {10, 1};
            ClipParameterAnimation zoom;
            zoom.parameter = ClipAnimatedParameter::FramingScale;
            zoom.keyframes = {Key("01K400000000000000000000K1", 0, 1, 1),
                              Key("01K400000000000000000000K2", 50, 6, 5)};
            Mutable(document, kShot1).animation = {zoom};
            std::string validation;
            Check(document.Validate(validation),
                  "the fixture is valid: " + validation);
            const std::string initial = document.SaveToString();
            ClipAttributePaste paste;
            std::string message;
            Check(Build(document, kShot0, {kShot1},
                        {ClipAttribute::Blur, ClipAttribute::Animation}, paste,
                        message),
                  "the paste builds: " + message);
            Check(Has(paste.pasted, kShot1, ClipAttribute::Blur) &&
                      Has(paste.pasted, kShot1, ClipAttribute::Animation) &&
                      paste.skipped.empty(),
                  "the blur waits for the keys to go, and both paste");
            EditLog log;
            Check(ApplyPaste(log, document, paste, message),
                  "the paste applies: " + message);
            const DocumentClip* shot = document.FindClip(kShot1);
            Check(shot != nullptr && shot->blur.num == 10 &&
                      shot->animation.empty(),
                  "the shot is blurred and still");
            EditError error = EditError::None;
            Check(log.Undo(document, error, message) &&
                      document.SaveToString() == initial,
                  "one undo gives back the moving shot byte for byte");
            // The blur alone onto the moving shot: refused by the engine,
            // skipped with its reason, nothing else lost.
            Check(Build(document, kShot0, {kShot1, kShot2},
                        {ClipAttribute::Blur}, paste, message) &&
                      Has(paste.pasted, kShot2, ClipAttribute::Blur),
                  "the still shot takes the blur: " + message);
            const ClipAttributePaste::Skipped* moving =
                SkippedOf(paste, kShot1, ClipAttribute::Blur);
            Check(moving != nullptr &&
                      moving->reason.find("animates its framing") !=
                          std::string::npos,
                  "the moving shot is skipped, with the engine's reason: " +
                      (moving ? moving->reason : std::string()));
        });

    Test("the grade pastes as paste_clip_grade does, and a graphic is skipped",
         [] {
             Document document = PasteDocument();
             ClipEffect exposure;
             exposure.id = "01K400000000000000000000E1";
             exposure.type = "color.exposure";
             exposure.params["amount"] = {1, 2};
             Mutable(document, kShot0).effects = {exposure};
             ClipAttributePaste paste;
             std::string message;
             Check(Build(document, kShot0, {kShot1, kSound1},
                         {ClipAttribute::Grade}, paste, message) &&
                       paste.operation &&
                       std::holds_alternative<SetClipEffectsOperation>(
                           *paste.operation),
                   "one shot takes the grade; its sound has none to take: " +
                       message);
             const auto& step =
                 std::get<SetClipEffectsOperation>(*paste.operation);
             Check(step.clip_id == kShot1 && step.effects.size() == 1 &&
                       step.effects[0].id.empty(),
                   "the copy's ids are left for the apply to name");
             Document managed = document;
             managed.color_management.enabled = true;
             LibraryMedia logo = managed.library.front();
             logo.id = "01K40000000000000000000004";
             logo.path = "logo.png";
             logo.filename = "logo.png";
             logo.has_audio = false;
             logo.audio_rate = 0;
             logo.audio_channels = 0;
             logo.color_input.graphics = true;
             managed.library.push_back(logo);
             managed.sources.push_back(
                 {logo.id, logo.path, logo.rate, logo.duration});
             Mutable(managed, kShot2).source_id = logo.id;
             Check(Build(managed, kShot0, {kShot2}, {ClipAttribute::Grade},
                         paste, message) &&
                       !paste.operation,
                   "the paste onto a graphic builds no step: " + message);
             const ClipAttributePaste::Skipped* graphic =
                 SkippedOf(paste, kShot2, ClipAttribute::Grade);
             Check(graphic != nullptr &&
                       graphic->reason.find("graphic") != std::string::npos,
                   "a graphic under colour management is skipped, and why");
         });

    Test("speed: the clip keeps its duration, and its sound follows", [] {
        Document document = PasteDocument();
        Mutable(document, kShot2).speed = {2, 1};
        std::string validation;
        Check(document.Validate(validation),
              "the fixture is valid: " + validation);
        const std::string initial = document.SaveToString();
        ClipAttributePaste paste;
        std::string message;
        Check(
            Build(document, kShot2, {kShot1}, {ClipAttribute::Speed}, paste,
                  message) &&
                paste.operation &&
                std::holds_alternative<SetClipSpeedOperation>(*paste.operation),
            "one speed step for the shot and its sound: " + message);
        EditLog log;
        Check(ApplyPaste(log, document, paste, message),
              "the speed applies: " + message);
        const DocumentClip* shot = document.FindClip(kShot1);
        const DocumentClip* sound = document.FindClip(kSound1);
        Check(shot != nullptr && sound != nullptr && shot->speed.num == 2 &&
                  sound->speed.num == 2 &&
                  shot->duration == RationalTime(50, 25),
              "the shot and its sound play twice as fast, as long as before");
        EditError error = EditError::None;
        Check(log.Undo(document, error, message) &&
                  document.SaveToString() == initial,
              "one undo gives back the document byte for byte");
        // A ramp cannot go onto a linked shot: skipped with the reason.
        DocumentClip& ramped = Mutable(document, kShot2);
        ramped.speed = {1, 1};
        ramped.speed_ramp = {Key("01K400000000000000000000K8", 0, 1, 1),
                             Key("01K400000000000000000000K9", 50, 2, 1)};
        Check(document.Validate(validation),
              "the ramped fixture is valid: " + validation);
        Check(Build(document, kShot2, {kShot1}, {ClipAttribute::Speed}, paste,
                    message) &&
                  !paste.operation,
              "no step: " + message);
        const ClipAttributePaste::Skipped* linked =
            SkippedOf(paste, kShot1, ClipAttribute::Speed);
        Check(linked != nullptr &&
                  linked->reason.find("linked") != std::string::npos,
              "the ramp is refused on the linked shot, and why: " +
                  (linked ? linked->reason : std::string()));
    });

    Test(
        "a source without the attribute, an unknown clip, a name twice are "
        "refused",
        [] {
            const Document document = PasteDocument();
            ClipAttributePaste paste;
            std::string message;
            Check(!Build(document, kShot2, {kShot1}, {ClipAttribute::Gain},
                         paste, message) &&
                      message.find("no gain to copy") != std::string::npos,
                  "a shot with no sound has no gain to copy: " + message);
            Check(!Build(document, kShot0, {"01K400000000000000000000ZZ"},
                         {ClipAttribute::Framing}, paste, message) &&
                      message.find("unknown clip_id") != std::string::npos,
                  "an unknown clip is refused by name: " + message);
            Check(!Build(document, kShot0, {kShot1},
                         {ClipAttribute::Blur, ClipAttribute::Blur}, paste,
                         message) &&
                      message.find("twice") != std::string::npos,
                  "an attribute named twice is refused: " + message);
            Check(!Build(document, kShot0, {kShot1}, {}, paste, message),
                  "no attribute is refused");
            Check(!Build(document, kShot0, {}, {ClipAttribute::Blur}, paste,
                         message),
                  "no clip is refused");
        });

    Test("the window's copies: the first shot, and its sound", [] {
        const Document document = PasteDocument();
        std::vector<ClipAttributeCopy> copies = {
            {*document.FindClip(kSound1), "audio"},
            {*document.FindClip(kSound0), "audio"},
            {*document.FindClip(kShot0), "video"},
            {*document.FindClip(kShot1), "video"},
        };
        ClipAttributeSource source;
        std::string message;
        Check(ClipAttributeSourceOfCopies(copies, source, message) &&
                  source.picture && source.picture->id == kShot0 &&
                  source.sounds.size() == 1 &&
                  source.sounds[0].clip.id == kSound0,
              "the first shot copied and the sound linked to it: " + message);
        Check(ClipAttributeSourceOfCopies({copies[0]}, source, message) &&
                  !source.picture && source.sounds.size() == 1 &&
                  source.sounds[0].clip.id == kSound1,
              "a sound copied alone");
        // A synced shot copied with its two sounds: both, by track.
        DocumentClip recorder = *document.FindClip(kSound0);
        recorder.id = "01K40000000000000000000040";
        Check(ClipAttributeSourceOfCopies(
                  {{recorder, "audio", 1}, copies[1], copies[2]}, source,
                  message) &&
                  source.sounds.size() == 2 &&
                  source.sounds[0].clip.id == kSound0 &&
                  source.sounds[0].audio_track == 0 &&
                  source.sounds[1].clip.id == recorder.id &&
                  source.sounds[1].audio_track == 1,
              "a shot's two sounds, in the order of their tracks");
        Check(!ClipAttributeSourceOfCopies({}, source, message),
              "nothing copied is refused");
    });

    Test("a synced shot's two sounds: each takes the sound on its own track",
         [] {
             // sync_audio's layout: each shot linked to the camera's sound on
             // A1, turned down, and the recorder's on A2.
             Document document = PasteDocument();
             const Ulid kRecorderTrack = "01K40000000000000000000004";
             const Ulid kRecorder0 = "01K40000000000000000000050";
             const Ulid kRecorder1 = "01K40000000000000000000051";
             DocumentTrack recorder{kRecorderTrack, "audio", 2, {}};
             recorder.clips = {Clip(kRecorder0, 0, 50, 0, kGroup0),
                               Clip(kRecorder1, 50, 50, 100, kGroup1)};
             document.sequence.tracks.push_back(recorder);
             Mutable(document, kSound0).audio_gain_db = {-60, 1};
             Mutable(document, kSound1).audio_gain_db = {-60, 1};
             DocumentClip& voice = Mutable(document, kRecorder0);
             voice.audio_gain_db = {4, 1};
             voice.audio_fade_out = {10, 25};
             std::string validation;
             Check(document.Validate(validation),
                   "the synced fixture is valid: " + validation);
             const std::string initial = document.SaveToString();
             ClipAttributePaste paste;
             std::string message;
             Check(Build(document, kShot0, {kShot1},
                         {ClipAttribute::Gain, ClipAttribute::Fades}, paste,
                         message),
                   "the paste builds: " + message);
             Check(Has(paste.unchanged, kSound1, ClipAttribute::Gain) &&
                       Has(paste.pasted, kRecorder1, ClipAttribute::Gain) &&
                       Has(paste.pasted, kRecorder1, ClipAttribute::Fades) &&
                       paste.skipped.empty() && paste.targets_pasted == 1,
                   "A1 keeps the camera's level, A2 takes the recorder's");
             EditLog log;
             Check(ApplyPaste(log, document, paste, message),
                   "the paste applies: " + message);
             const DocumentClip* camera = document.FindClip(kSound1);
             const DocumentClip* taken = document.FindClip(kRecorder1);
             Check(camera != nullptr && camera->audio_gain_db.num == -60 &&
                       taken != nullptr && taken->audio_gain_db.num == 4 &&
                       taken->audio_fade_out.value == 10,
                   "the camera stays at -60 dB, the recorder goes to +4 dB");
             EditError error = EditError::None;
             Check(log.Undo(document, error, message) &&
                       document.SaveToString() == initial,
                   "one undo gives back the document byte for byte");
             // From a shot with one sound, on A1, onto the synced shot: A1
             // takes it, and A2, with no sound on its track, is skipped.
             Mutable(document, kSound3).audio_gain_db = {-3, 1};
             Check(Build(document, kShot3, {kShot1}, {ClipAttribute::Gain},
                         paste, message) &&
                       Has(paste.pasted, kSound1, ClipAttribute::Gain),
                   "A1 takes the one sound's gain: " + message);
             const ClipAttributePaste::Skipped* other =
                 SkippedOf(paste, kRecorder1, ClipAttribute::Gain);
             Check(other != nullptr && other->reason.find("no sound on A2") !=
                                           std::string::npos,
                   "A2 is skipped, and why: " +
                       (other ? other->reason : std::string()));
             // One sound on each side: the tracks need not match.
             Check(Build(document, kRecorder0, {kSound3}, {ClipAttribute::Gain},
                         paste, message) &&
                       Has(paste.pasted, kSound3, ClipAttribute::Gain),
                   "the A2 sound named alone gives its gain to an A1 sound: " +
                       message);
         });

    Test("a paste past one undo step is refused, not split", [] {
        Document document = PasteDocument();
        document.sequence.tracks[1].clips.clear();
        document.sequence.tracks[0].clips.clear();
        std::vector<Ulid> ids;
        for (int index = 0; index < 130; ++index) {
            char id[27];
            std::snprintf(id, sizeof id, "01K4100000000000000000%04d", index);
            document.sequence.tracks[0].clips.push_back(
                Clip(id, index * 5, 5, 0, ""));
            ids.push_back(id);
        }
        DocumentClip& source = document.sequence.tracks[0].clips.front();
        source.opacity = {1, 2};
        source.blur = {3, 1};
        std::string validation;
        Check(document.Validate(validation),
              "the fixture is valid: " + validation);
        ClipAttributePaste paste;
        std::string message;
        Check(!Build(document, ids.front(), ids,
                     {ClipAttribute::Opacity, ClipAttribute::Blur}, paste,
                     message) &&
                  message.find("one undo step holds at most 256") !=
                      std::string::npos,
              "past 256 operations the paste is refused, and why: " + message);
    });

    if (failures != 0) {
        std::cerr << failures << " clip attribute paste check(s) failed\n";
        return 1;
    }
    std::cout << "all clip attribute paste tests passed\n";
    return 0;
}
