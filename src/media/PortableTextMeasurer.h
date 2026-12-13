#pragma once

// TX4 -- a MotionMeasurer without Apple: HarfBuzz shapes, UAX #14 breaks the
// lines (libunibreak), the faces come from FontFaceIndex. It reproduces what
// Core Text does with the attributes MotionRender.mm gives it, rule by rule,
// so that a composition breaks and places its text the same on the Mac and
// under Linux:
//
// - kerning always, letter spacing added once per glyph (a ligature counts
//   one), word spacing on top of it on every space and no-break space;
// - a caret in the middle of the spacing and kerning before its character,
//   and the line's end before the last of them; at the glyph for kerning
//   when the style changes one of the face's own features (ligatures off,
//   figures); inside a ligature, its characters share it in equal parts;
// - a pair of an AAT kerx table on its first glyph, where HarfBuzz splits it;
// - greedy breaking at UAX #14 opportunities, trailing spaces hanging, a
//   word wider than the line cut between grapheme clusters;
// - the advances of a variable font without rounding (HvarAdvances), its
//   opsz axis on the font size, and the vertical metrics of hhea;
// - text-transform by Unicode's case mappings, without a locale.
//
// "system-ui" is set in Inter, which the engine carries (DEC73). TX5 -- the
// glyphs it sets are drawn from its outlines (TextOutlines, VectorCanvas).
//
// TX7 -- the engine's one measurer, on the Mac as elsewhere: it answers for
// the pictures and sounds of a composition too, read by FFmpeg
// (MotionMedia.h), and keeps an image decoded for as long as it lives, so
// that a film's frames read a logo once. A photo is turned upright by its
// EXIF orientation (REM6, ImageOrientation.h); its colour profile, which
// Core Graphics applied, is not read.

#include "MotionEvaluate.h"
#include "VectorCanvas.h"

#include <cstddef>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

class MotionMediaTurns;

// TX7 -- the decoded pictures of several measurers, held once: a motion
// video drawn on every core gives each worker its own measurer, and would
// otherwise decode and keep every picture once a worker.
struct SharedMotionImages {
    std::mutex mutex;
    std::map<std::string, std::shared_ptr<const VectorImage>> images;
};

// TEXTE-UI-2026-12 TU1 -- a face as the interface's glyph atlas asks for it
// (UiGlyphAtlas.h). Core Text draws the system faces at a named instance,
// not at a weight: SF Mono's Medium is YAXS 320.70 with wght 483.54, which
// no CSS weight reaches, and SF's is wght 510. The instance's coordinates
// are read from the font, so a new copy of the face brings its own; the
// optical size follows the size, as it does for a style.
struct PortableFaceRequest {
    std::string family;
    // Chooses the face among the family's, as a style's weight does.
    int weight = 400;
    // Pixels.
    double size = 16.0;
    // The subfamily name of a variable face's named instance ("Medium");
    // empty, the weight is set on the wght axis.
    std::string instance;
    // Add the face's normal track (an AAT trak table, as SF has) to every
    // advance. Core Text does for the system font (systemFontOfSize), not
    // for a font asked by name: Hoefler Text and Skia keep their hmtx
    // advances there, trak or not.
    bool system_tracking = false;
};

// One character's glyph, without shaping: what the font's character map
// gives it, its advance unrounded (and tracked, if the request says so), as
// CTFontGetAdvancesForGlyphs gives it, its outline at its pen.
struct PortableGlyph {
    bool covered = false;
    double advance = 0.0;
    VectorPath outline;
};

class PortableTextMeasurer final : public MotionMeasurer {
public:
    // Relative image, video and sound sources resolve against
    // `media_directory`, and so does a relative font directory.
    explicit PortableTextMeasurer(std::string media_directory = {});
    ~PortableTextMeasurer() override;
    PortableTextMeasurer(const PortableTextMeasurer&) = delete;
    PortableTextMeasurer& operator=(const PortableTextMeasurer&) = delete;

    // REMOTION-PARITY-2026-09 REM2 -- the project's media, ULID to path
    // (relative paths resolve against the media directory): what a video or
    // an audio node that names `media` plays.
    void SetMediaPaths(std::map<std::string, std::string> paths);

    // PERF11 -- when frames are rendered at
    // the same time, the turn in which the frame painted with this measurer
    // decodes its video pictures: `ordinal` is its rank among them.
    // RenderMotionFrame enters the turn if the frame shows a video and
    // always leaves it. Null (the default): no order, as when frames are
    // rendered one after the other.
    void SetMediaTurns(MotionMediaTurns* turns, size_t ordinal);
    MotionMediaTurns* media_turns() const;
    size_t media_turn() const;

    // Where a video's or a sound's media is: the file `src` names, or the
    // project media `media` names (MediaMissing when the project has none).
    bool MediaPath(const std::string& src, const std::string& media,
                   std::string& path, MotionError& error) const;

    // The picture of an image node's source, premultiplied, decoded once
    // for the measurer's life. Null, MediaMissing, when it cannot be read.
    std::shared_ptr<const VectorImage> Image(const std::string& source,
                                             MotionError& error);
    // Pictures are looked up in, and added to, `shared` too. Two measurers
    // may decode the same picture at the same time; the first kept wins.
    void ShareImages(std::shared_ptr<SharedMotionImages> shared);

    bool LayoutText(const std::string& text, const MotionTextStyle& style,
                    double max_width, MotionTextLayout& layout,
                    MotionError& error) override;
    bool ImageSize(const std::string& source, double& width, double& height,
                   MotionError& error) override;
    bool MediaInfo(const std::string& src, const std::string& media,
                   MotionMediaInfo& info, MotionError& error) override;
    bool MediaSound(const std::string& src, const std::string& media,
                    std::shared_ptr<const MotionPcm>& pcm,
                    MotionError& error) override;
    bool FontPostScriptName(const MotionTextStyle& style, std::string& name,
                            MotionError& error) override;
    bool FontVariableWeight(const MotionTextStyle& style, int& weight,
                            bool& named) override;
    bool NumericVariantChanges(const std::string& text,
                               const MotionTextStyle& style) override;
    bool UseFontDirectories(const std::vector<std::string>& directories,
                            MotionError& error) override;

    // The font file `style` is set in, canonical.
    bool ResolveFontFile(const MotionTextStyle& style, std::string& file,
                         MotionError& error);

    // TX7 -- the vertical metrics of the face `style` is set in, in pixels
    // at its size: hhea's ascent, descent and line gap, as Core Text gave
    // them (CTFontGetAscent, CTFontGetDescent, CTFontGetLeading).
    bool FontMetrics(const MotionTextStyle& style, double& ascent,
                     double& descent, double& leading, MotionError& error);

    // TX5 -- `text` set as one line in `style`'s face, as Core Text draws a
    // line (CTLineDraw): each glyph's outline, one path a glyph, at its pen
    // from (x, baseline), y down. Kerned always; letter spacing after every
    // glyph, word spacing on top of it after a space or a no-break space.
    // Refused as LayoutText refuses (FontMissing).
    bool TextOutlines(const std::string& text, const MotionTextStyle& style,
                      double x, double baseline,
                      std::vector<VectorPath>& glyphs, MotionError& error);

    // TEXTE-UI-2026-12 TU1 -- `character` in `face`, its pen at (x,
    // baseline), y down. A character the face does not map is not covered,
    // and is no error: the caller cascades to another face. FontMissing
    // when the family or the instance is not there.
    bool CharacterGlyph(const PortableFaceRequest& face, char32_t character,
                        double x, double baseline, PortableGlyph& glyph,
                        MotionError& error);
    // The face's ascent, descent and leading in pixels, as FontMetrics.
    bool FaceMetrics(const PortableFaceRequest& face, double& ascent,
                     double& descent, double& leading, MotionError& error);
    // The PostScript name of the face `face` loads, as Core Text names it
    // (FontFaceChoice::postscript): what tells Menlo Bold from Menlo
    // Regular, which have the same advances.
    bool FacePostScriptName(const PortableFaceRequest& face, std::string& name,
                            MotionError& error);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
