#pragma once

// IE2 -- docs/roadmap/INSPECTEUR-2026-11.md. What a clip carries that the
// Inspector gives a section of its own, in the one order every renderer
// applies it, and the operation that takes one off.
//
// Asked by the author on 25 November 2026: « un système d'effet à drag & drop
// [...] ça permettra d'alléger l'inspecteur ». The Effets tab already
// dropped effects (EFFETS-2026-10), but the Inspector still showed every
// section of every effect: a « Flou » at 0 and some forty grading rows on a
// clip nobody had graded. From here the Inspector always shows what every
// clip has -- its properties, its sound, its opacity and its framing, as
// Resolve's Transform and Premiere's Motion and Opacity -- and, under them,
// one section per effect this file says the clip carries, each with its
// title and a × that removes it. An effect is added from the Effets tab,
// dropped on the clip or on the Inspector, or double-clicked.
//
// DERIVED, NEVER STORED. A clip carries an effect when the document says
// so: a blur that is not zero, a mask of a shape, a grading stage of a
// family. Nothing is kept by the interface or in the preferences, so an
// undo, an agent's set_clip_blur or a pasted grade shows or hides a section
// by itself, and a project reopened elsewhere shows the same Inspector. A
// grading tool added from the tab is its stage at the neutral value
// (AddGradeStage, InspectorGradeControls.h): the document carries it as any
// other stage, and the export draws it as nothing.
//
// THE ORDER IS FIXED: the order the renderers apply the effects, top to
// bottom. The blur acts on the picture alone (EF3); then the grade, GR1's
// canonical order of stages inside it, its families as the panel always
// grouped them; then the mask or the person matte, an alpha laid before the
// clip is placed in the frame (PA8, PA15). Record and the export agree on
// that order because each renderer writes it once. A section dragged above
// another would promise a picture neither draws: nothing here reorders.
//
// The stabilisation is not in this list: PA7 writes it as keys on the
// framing, which the always-shown « Composition » section already shows,
// and the document keeps no trace of where those keys came from.

#include "Document.h"
#include "Operations.h"

#include <optional>
#include <string>
#include <vector>

namespace ui::effects {

// In the fixed order (see the file comment).
enum class ClipEffectKind {
    // EF3 -- DocumentClip::blur above zero.
    Blur,
    // GR16 -- a node of DaVinci Resolve, imported (color.resolve_primaries).
    // Shown so that it can be seen and removed; nothing here sets it.
    ResolveNode,
    // The scalar stages the panel groups under one title: exposure,
    // contrast (and its pivot), saturation, vibrance, temperature, tint,
    // highlights, shadows and hue rotation.
    ColorCorrection,
    // F1.3, GR4 -- color.wheels, with its per-channel sliders folded under.
    Wheels,
    // F1.3, GR5 -- color.curves.
    Curves,
    // GR8 -- color.hue_curves.
    HueCurves,
    // PA8 -- a mask of shape rectangle or ellipse.
    Mask,
    // PA15 -- a mask of shape person: the roto.
    PersonMatte,
};

// Every kind, in the fixed order.
const std::vector<ClipEffectKind>& EffectOrder();

// What `clip` carries, in the fixed order. A grading stage this build does
// not register renders nothing and is not listed.
std::vector<ClipEffectKind> CarriedEffects(const DocumentClip& clip);
bool CarriesEffect(const DocumentClip& clip, ClipEffectKind kind);

// The section's title, in the interface's French.
const char* ClipEffectTitle(ClipEffectKind kind);
bool IsGradeEffect(ClipEffectKind kind);

// The family a registered color.* stage belongs to; none for any other type.
std::optional<ClipEffectKind> GradeEffectOfStage(const std::string& type);

// The stage a grading tool added from the tab lays, at its neutral value:
// the first of its family in the panel's order. Empty for a kind that is
// not a grading tool, or that the tab does not add (ResolveNode).
std::string GradeEffectStageType(ClipEffectKind kind);

// `effects` with the tool's stage laid at its canonical place (GR1), or
// without every stage of the family, any other stage kept in its order.
std::vector<ClipEffect> WithGradeEffect(const std::vector<ClipEffect>& effects,
                                        ClipEffectKind kind);
std::vector<ClipEffect> WithoutGradeEffect(
    const std::vector<ClipEffect>& effects, ClipEffectKind kind);

// Whether the Inspector shows the section of `kind` for a clip carrying
// `carried`. ON4 -- the Couleur page is where one grades: every grading tool
// is shown there, carried or not, as Resolve's Color page shows its
// palettes; a tool not carried is laid by its first gesture, as before.
// Everywhere else, what is carried and nothing more. An imported Resolve
// node is shown only when carried, on any page: nothing here sets one.
bool InspectorShowsEffect(ClipEffectKind kind,
                          const std::vector<ClipEffectKind>& carried,
                          bool colorPage);

// IE7 -- the rows of the always-shown « Composition », shown when the
// renderer takes them into account (default choice, to be confirmed by
// the author). The opacity for any picture of a video track: a media's, or a
// motion clip's, whose opacity and its keys the monitor and the export
// apply (REEL-2026-09 R2b). The framing for a media's picture alone
// (CanFrameClip): a motion clip is laid out at the sequence's size and a
// carton drawn in the frame, neither scaled into it. A sound and a carton
// have neither, as a subtitle in Resolve has only its text.
struct CompositionRows {
    bool opacity = false;
    bool framing = false;
};

CompositionRows CompositionRowsFor(const DocumentClip& clip,
                                   const DocumentTrack* track);

// IE7 -- whether `clip` takes a grade at all: a media's picture on a video
// track, unless it is a graphic under colour management (DEC31: placed as
// authored, a grade on it refused by the export). A motion clip carries no
// colour stage (ValidateMotionClip). The Couleur page shows its grading
// tools only to a clip that takes them.
bool ClipTakesGrade(const Document& document, const DocumentClip& clip,
                    const DocumentTrack* track);

// What an edit of the Inspector's effects does, or why it does nothing.
struct EffectEdit {
    std::optional<Operation> operation;
    // For the status line: what was done.
    std::string summary;
    // In the interface's French, when there is no operation.
    std::string refusal;
};

// The × of a section: the one operation that takes `kind` off `clipId`.
// The blur goes back to 0 (SetClipBlur), the mask to none (SetClipMask), a
// grading family loses its stages (SetClipEffects) -- the operations an
// agent already has, so a removal undoes in one step and replays from the
// journal. Refused on a locked track, or when the clip does not carry it.
EffectEdit RemoveEffect(const Document& document, const Ulid& clipId,
                        ClipEffectKind kind);

// PA8 -- the mask « Masque » lays: an ellipse in the middle of the picture,
// half its width and half its height, its edge softened over a fifth of the
// way to the centre. A window that reads at once as one on the monitor,
// which the Inspector then shapes.
ClipMask DefaultClipMask();

// The Inspector's mask rows, in their order. Values are shown and set in
// percent of the picture; the document keeps exact fractions.
enum class MaskControl { CenterX, CenterY, Width, Height, Feather };

struct MaskControlSpec {
    MaskControl control;
    const char* label;
    // The slider's travel, in percent. A mask set past it by an agent (the
    // engine takes a centre in [-100, 200] and a size up to 400) is shown
    // as it is and kept until the slider moves, as the blur is.
    float min_percent;
    float max_percent;
    const char* help;
};

const std::vector<MaskControlSpec>& MaskControls();

// The value of `control` in percent.
float MaskControlPercent(const ClipMask& mask, MaskControl control);

// `mask` with `control` at `percent`, quantised to a tenth of a percent and
// reduced, every other field kept. A size never reaches 0, which the engine
// refuses: it stops at a tenth of a percent.
ClipMask WithMaskControl(ClipMask mask, MaskControl control, float percent);

}  // namespace ui::effects
