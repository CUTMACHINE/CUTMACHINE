#pragma once
// IE8 -- docs/roadmap/INSPECTEUR-2026-11.md, issue #384. Pasting some of
// one clip's attributes onto other clips, chosen box by box, as Resolve's
// Paste Attributes (Alt+V) and Premiere's do. The author, 30 November 2026,
// reviewing a 9:16 interview: every shot of a rush framed alike, a cutaway's
// gain and fades on all the others, one setting put back on a series after
// retouching one shot. Until then only the grade pasted (ClipGradeCopy.h).
//
// No new operation, as for the grade: each attribute is the state an
// existing operation already replaces whole -- SetClipFraming, SetClipOpacity,
// SetClipBlur, SetClipMask, SetClipAnimation, SetClipEffects, SetClipAudio,
// SetClipSpeed -- and a paste onto any number of clips is one batch, so one
// undo step. Each attribute maps to one tool's state, so that what a box
// pastes is what that tool would set: framing pastes the static framing,
// `animation` the keys (of the framing and of the opacity), which is why the
// keys have a box of their own rather than travelling with their attribute.
// A stabilisation (PA7) and a followed framing (CA3) are written as framing
// and keys, and are pasted by those two boxes: the document keeps no trace
// of where keys came from (INSPECTEUR-2026-11, « La stabilisation n'a pas de
// section »).
//
// The rules the issue asks for, held here and nowhere else:
//
//   * A clip and the clips linked to it at its place are one target: the
//     picture attributes go to its video clips, the sound attributes to its
//     audio clips. A sound named alone takes the picture attributes to the
//     shot linked to it, as the window's linked selection would.
//   * Each sound of a target takes the source's sound on the audio track of
//     the same rank -- A2 from A2 -- since a synced shot holds two sounds at
//     two levels: the camera's, turned off, and the recorder's (sync_audio,
//     SeparateSound.h). When the source and the target hold one sound each,
//     their tracks need not match. A sound with no source sound on its
//     track is skipped, and said.
//   * A key's time is local to its clip (ClipAnimation.h), so keys copied as
//     they are sit at the same distance from the target's head as from the
//     source's. `stretch_keyframes` stretches them to the target instead --
//     Premiere's "Scale Attribute Times", Resolve's "Stretch to fit" -- the
//     source's first frame on the target's first and its last frame on the
//     target's last, so that a fade ending on the last frame still ends
//     there; each key lands on the nearest frame of the sequence, and a key
//     that lands on the frame of an earlier one gives way to it. A speed
//     ramp's keys follow the same rule.
//   * Speed keeps the target's duration, as set_clip_speed does: the clip
//     reads more or less of its media. A clip whose media is too short for
//     the pasted speed is skipped, with the engine's reason.
//
// What a target cannot take is skipped and said, attribute by attribute,
// never refused whole: a selection that holds a title, a carton or a lone
// sound pastes onto the shots it holds. Whether a target can take a value is
// the operations' own answer: each attribute is tried on a copy of the
// document, in turn, and kept only when its operations apply there. An
// attribute refused because of another one (a blur and an animated framing
// cannot sit together) is tried again once the others are in, so the order
// the boxes are read in does not decide what pastes.
//
// Policy here, portable: the window's Edit > Paste Attributes and the MCP
// tool paste_clip_attributes both build their step by this one function.

#include "Document.h"
#include "Operations.h"

#include <functional>
#include <optional>
#include <string>
#include <vector>

// The boxes, in the order the dialog shows them and the tool lists them.
enum class ClipAttribute {
    // Picture.
    Framing,
    Opacity,
    Blur,
    Mask,
    Animation,
    // Colour.
    Grade,
    // Sound.
    Gain,
    Fades,
    // Speed: changes what the clip shows, so off by default in the dialog.
    Speed,
};

// Every attribute, in the order above.
const std::vector<ClipAttribute>& AllClipAttributes();

// What the dialog checks the first time: every attribute but the speed.
std::vector<ClipAttribute> DefaultClipAttributes();

// The name the tool, the journal and the window's preferences spell
// ("framing", "opacity", "blur", "mask", "animation", "grade", "gain",
// "fades", "speed").
const char* ClipAttributeName(ClipAttribute attribute);
bool ParseClipAttributeName(const std::string& name, ClipAttribute& attribute);

// Whether the attribute is read from, and pasted onto, a clip of a video
// track (true) or of an audio track (false). Speed is both: it is set once
// per target and a link group follows it (ApplySetClipSpeed).
bool ClipAttributeIsSound(ClipAttribute attribute);

// A sound the attributes are copied from, and the rank of its track among
// the audio tracks (0 for A1), which decides the target sound it goes to.
struct ClipAttributeSound {
    DocumentClip clip;
    size_t audio_track = 0;
};

// What the attributes are copied from: the clip copied, and the clips
// linked to it on the other kind of track at its place. Copies rather than
// ids, so that the window's clipboard pastes what was copied even after its
// source changed or went, as a copied grade does.
struct ClipAttributeSource {
    // A clip of a video track.
    std::optional<DocumentClip> picture;
    // Clips of audio tracks, in the order of their tracks.
    std::vector<ClipAttributeSound> sounds;
};

// The source of `clipId` in `document`. A clip of a video track gives
// itself, and every clip of its link group on an audio track that overlaps
// it in time. A clip of an audio track gives itself alone as the sound, and
// the first clip of its link group on a video track that overlaps it as the
// picture. Fails on an unknown clip, and on a clip of neither a video nor
// an audio track.
bool ClipAttributeSourceOf(const Document& document, const Ulid& clipId,
                           ClipAttributeSource& source, std::string& error);

// One copy the window holds: the clip, the kind of its track, and the rank
// of its track among the tracks of that kind, by index.
struct ClipAttributeCopy {
    DocumentClip clip;
    std::string track_kind;
    size_t kind_ordinal = 0;
};

// The source of clips copied earlier, in timeline order: the first copy of a
// video track, and the copies of an audio track linked to it at its place;
// with no copy of a video track, the first copy of an audio track. Fails
// when no copy is of either.
bool ClipAttributeSourceOfCopies(const std::vector<ClipAttributeCopy>& copies,
                                 ClipAttributeSource& source,
                                 std::string& error);

// Why `source` has no `attribute` to give, in English; empty when it has.
// Framing, blur and mask need the picture of a media; opacity and animation
// a clip of a video track; the grade what ClipGradeRefusal accepts; gain and
// fades a sound; speed a clip that is not a motion clip.
std::string ClipAttributeSourceRefusal(const Document& document,
                                       const ClipAttributeSource& source,
                                       ClipAttribute attribute);

struct ClipAttributePasteOptions {
    std::vector<ClipAttribute> attributes;
    // Keys scaled to each target's duration instead of copied as they are.
    bool stretch_keyframes = false;
    // PA15 -- whether a media's person matte is computed, asked before a
    // "person" mask is pasted onto a clip of it; null asks nothing. The
    // matte lives in the package (PersonMatte.h, a later module), which the
    // caller knows and this file does not.
    std::function<bool(const Ulid& mediaId)> media_has_person_matte;
};

struct ClipAttributePaste {
    // Nullopt when no attribute of any clip changes.
    std::optional<Operation> operation;
    // Per clip, the attributes the step replaces, or that already held the
    // source's value, in the order the clips were reached.
    struct Clip {
        Ulid clip_id;
        std::vector<ClipAttribute> attributes;
    };
    std::vector<Clip> pasted;
    std::vector<Clip> unchanged;
    // How many targets -- a clip named and the clips linked to it at its
    // place, a shot and its sounds -- took at least one attribute.
    size_t targets_pasted = 0;
    // An attribute a clip does not take, with why, in English.
    struct Skipped {
        Ulid clip_id;
        ClipAttribute attribute = ClipAttribute::Framing;
        std::string reason;
    };
    std::vector<Skipped> skipped;
};

// The step that pastes `options.attributes` of `source` onto `clipIds`.
// Fails, saying why, on no clip named, no attribute asked, an attribute
// asked twice, an attribute the source has none of
// (ClipAttributeSourceRefusal), an unknown clip, or a step that would hold
// more than kMaxBatchOperations operations -- one undo step has that bound,
// and the paste does not split into several in silence.
bool BuildClipAttributePaste(const Document& document,
                             const ClipAttributeSource& source,
                             const std::vector<Ulid>& clipIds,
                             const ClipAttributePasteOptions& options,
                             ClipAttributePaste& paste, std::string& error);
