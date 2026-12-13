#pragma once

// TX4 -- the font faces the portable text measurer sets text in, found
// without Core Text: font files read by HarfBuzz, by their own tables. The
// process sees what Core Text sees on the Mac -- the directories a
// composition registers, the fonts the engine carries (TX6), and the fonts
// installed in the system's usual folders -- and a face is chosen the way
// MotionRender.mm chose one with Core Text until TX7: the family's name, CSS
// Fonts 4 weight matching over the weights each face covers, never an italic
// for an upright text, a registered file before an installed copy of the same
// face.
//
// TX7 -- on the Mac, the faces Adobe Fonts syncs are read where Creative
// Cloud keeps them, as installed ones. Not seen: fonts another font manager
// activates from elsewhere, which Core Text saw.

#include <cstdint>
#include <string>
#include <vector>

struct hb_blob_t;

struct FontFaceRecord {
    // Canonical path, and the face's index in a collection.
    std::string file;
    unsigned index = 0;
    // The typographic family (name 16), else the family (name 1).
    std::string family;
    std::string postscript;
    bool italic = false;
    // OS/2 usWidthClass: 5 is the normal width.
    int width_class = 5;
    // A wght axis: the face covers [weight_low, weight_high].
    bool variable = false;
    int weight_low = 400;
    int weight_high = 400;
    // The wght coordinates Core Text lists the face at: the default
    // instance and each named instance of a variable face, with the
    // PostScript name the font gives the named ones; the weight class of a
    // static face.
    std::vector<double> instances;
    std::vector<std::string> instance_names;
    // The subfamily name of each named instance (empty for the default),
    // and the face's variation axes with their defaults, for the names Core
    // Text makes up (FontFaceChoice::postscript).
    std::vector<std::string> instance_subfamilies;
    std::vector<std::string> axis_tags;
    std::vector<double> axis_defaults;
    // From a registered directory or the engine's own fonts.
    bool registered = false;
    // TX7 -- OS/2 usWeightClass: a variable face's is its default
    // instance's, whatever instance a name designates, as Core Text read it.
    int weight_class = 400;
};

struct FontFaceChoice {
    FontFaceRecord face;
    // The weight the face is drawn at: the one matched, set on the wght
    // axis of a variable face.
    int weight = 0;
    // A variable face's instance nearest that weight stands exactly on it.
    bool named = false;
    // Its PostScript name as Core Text gives it: a static face's; a named
    // instance's own, else the face's then "_" and the instance's subfamily
    // ("Outfit-Thin_Light"); between instances the face's then each axis,
    // the weight's with its 16.16 value in hex and opsz bare, as Core Text
    // sizes it itself ("InterVariable_opsz_wght960000").
    std::string postscript;
};

namespace font_face_index {

// The faces of one font file -- a collection has several -- or none when
// HarfBuzz reads no face in it.
std::vector<FontFaceRecord> ReadFontFile(const std::string& path,
                                         bool registered);

// CSS Fonts 4 font-weight matching: from 400 to 500 look up to 500 first,
// then down, then up; below 400 look down first; above 500 look up first.
// -1 when `available` is empty.
int MatchWeight(const std::vector<int>& available, int desired);

// The face `family` (without case), `weight` and `italic` are drawn in among
// `faces`; false when the family has no face of that slant.
bool ChooseFace(const std::vector<FontFaceRecord>& faces,
                const std::string& family, int weight, bool italic,
                FontFaceChoice& choice);

}  // namespace font_face_index

// Registers the font files directly in `directory` for the process, as
// RegisterMotionFontDirectory does for Core Text. False with the reason
// when it is not a directory.
bool RegisterPortableFontDirectory(const std::string& directory,
                                   std::string& error);

// Whether `directory` (canonical) was registered already.
bool PortableFontDirectoryRegistered(const std::string& directory);

// The fonts the engine carries (TX6): CUTMACHINE_FONTS when set, else the
// fonts folder beside the executable, else the copy the build made; empty
// when none is there. One subfolder per family.
std::string PortableBundledFontDirectory();

// The face for a family, among the registered, carried and installed ones.
bool ChoosePortableFontFace(const std::string& family, int weight, bool italic,
                            FontFaceChoice& choice);

// Every family the process sees, sorted, each once.
std::vector<std::string> PortableFontFamilies();

// Counts registrations: a measurer forgets the faces it chose when it moves.
uint64_t PortableFontGeneration();

// TEXTE-2026-12 TX7 -- the engine's own fonts, when it carries them inside
// its binary (the slim engine, the one file dropped into a cloud session):
// FontFaceRecord::file is then this prefix and the font's path under
// assets/fonts. They stand in for the folder when none is found
// (PortableBundledFontDirectory).
inline constexpr const char* kEmbeddedFontPrefix = "embedded:";

// The bytes of a font file the index lists, from the disk or from the
// binary; null when they cannot be read. The caller destroys the blob.
hb_blob_t* OpenFontBlob(const std::string& file);

// MB7 -- the face whose PostScript name is `name`, a variable face's named
// instance included, among the registered, carried and installed faces
// (registered first); false when none carries it.
bool FindPortableFontByPostScriptName(const std::string& name,
                                      FontFaceRecord& face);
