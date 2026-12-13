// TX4 -- the portable text measurer on its own, wherever the engine builds:
// the values Core Text gives on the Mac for the fonts the repository holds
// (Fira Sans Condensed, Outfit, the Inter the engine carries), so that a
// Linux build is held to them. motion_text_parity_tests.cc compares the two
// measurers case by case on the Mac; these are its witnesses, measured with
// it on 12 December 2026.

#include "FontFaceIndex.h"
#include "MotionEvaluate.h"
#include "PortableTextMeasurer.h"
#include "TestSupport.h"
#include "UnicodeCase.h"

#include <cmath>
#include <string>
#include <vector>

namespace {

constexpr double kTolerance = 0.001;

bool Near(double actual, double expected) {
    return std::fabs(actual - expected) <= kTolerance;
}

std::string Number(double value) { return std::to_string(value); }

void Fonts() {
    static bool registered = false;
    if (registered) {
        return;
    }
    registered = true;
    std::string error;
    Check(RegisterPortableFontDirectory(FONT_FIXTURES_DIR, error) &&
              RegisterPortableFontDirectory(
                  std::string(FONT_FIXTURES_DIR) + "/outfit", error),
          "the fixture fonts register: " + error);
}

MotionTextStyle Style(const std::string& family, double weight, double size) {
    MotionTextStyle style;
    style.font_family = family;
    style.font_weight = weight;
    style.font_size = size;
    return style;
}

MotionTextLayout Layout(const std::string& text, const MotionTextStyle& style,
                        double width) {
    Fonts();
    PortableTextMeasurer measurer;
    MotionTextLayout layout;
    MotionError error;
    Check(measurer.LayoutText(text, style, width, layout, error),
          "'" + text + "' lays out: " + error.code + " " + error.message);
    return layout;
}

// The cluster that starts at byte `start` of line `line`.
const MotionTextCluster* ClusterAt(const MotionTextLayout& layout, size_t line,
                                   size_t start) {
    if (line >= layout.lines.size()) {
        return nullptr;
    }
    for (const MotionTextCluster& cluster : layout.lines[line].clusters) {
        if (cluster.start == start) {
            return &cluster;
        }
    }
    return nullptr;
}

void CheckCluster(const MotionTextLayout& layout, size_t line, size_t start,
                  double x, double width, double offset,
                  const std::string& what) {
    const MotionTextCluster* cluster = ClusterAt(layout, line, start);
    Check(cluster != nullptr && Near(cluster->x, x) &&
              Near(cluster->width, width) &&
              Near(cluster->glyph_offset, offset),
          what + ": " +
              (cluster == nullptr
                   ? std::string("no cluster")
                   : Number(cluster->x) + ", " + Number(cluster->width) + ", " +
                         Number(cluster->glyph_offset)));
}

void CheckLines(const MotionTextLayout& layout,
                const std::vector<std::string>& texts,
                const std::vector<double>& widths, const std::string& what) {
    std::string got;
    for (const MotionTextLine& line : layout.lines) {
        got += "[" + line.text + " " + Number(line.width) + "]";
    }
    bool same = layout.lines.size() == texts.size();
    for (size_t index = 0; same && index < texts.size(); ++index) {
        same =
            layout.lines[index].text == texts[index] &&
            (widths.empty() || Near(layout.lines[index].width, widths[index]));
    }
    Check(same, what + ": " + got);
}

void TestKerning() {
    // TX2 -- the pair on the first glyph, the caret in the middle of it.
    const MotionTextLayout layout =
        Layout("TA VOIX", Style("Fira Sans Condensed", 600, 96), -1.0);
    Check(Near(layout.width, 299.712) && Near(layout.height, 115.1997) &&
              !layout.lines.empty() && Near(layout.lines[0].baseline, 89.7598),
          "TA VOIX at 96: 299.712 wide, 115.1997 tall, baseline 89.7598: " +
              Number(layout.width));
    CheckCluster(layout, 0, 1, 44.16, 49.344, -2.4, "the A after T");
    CheckCluster(layout, 0, 4, 163.92, 60.144, -0.24, "the O after V");

    // Inter has no ligatures to turn off: the caret stays in the middle.
    MotionTextStyle inter = Style("Inter", 400, 52);
    const MotionTextLayout plain = Layout("re AVA", inter, -1.0);
    Check(Near(plain.width, 164.1758), "re AVA: " + Number(plain.width));
    CheckCluster(plain, 0, 0, 0.0, 19.1445, 0.0, "r before e");
    CheckCluster(plain, 0, 1, 19.1445, 29.8848, -0.4316, "e after r");
    inter.ligatures = false;
    const MotionTextLayout chars = Layout("re AVA", inter, -1.0);
    CheckCluster(chars, 0, 1, 19.1445, 29.8848, -0.4316,
                 "e after r, ligatures off");
    // Its tabular figures are one of its own features: the caret moves to
    // the glyph, and the space narrows.
    inter.ligatures = true;
    inter.numeric_spacing = "tabular";
    const MotionTextLayout tabular = Layout("re AVA", inter, -1.0);
    Check(Near(tabular.width, 163.5156),
          "re AVA tabular: " + Number(tabular.width));
    CheckCluster(tabular, 0, 1, 18.7129, 30.3164, 0.0, "e after r, tabular");
    CheckCluster(tabular, 0, 4, 95.3164, 32.3223, 0.0, "V after A, tabular");
}

void TestSpacing() {
    // Letter spacing once per glyph, half of it before each caret; inside
    // the fi ligature, the caret GDEF gives.
    MotionTextStyle style = Style("Fira Sans Condensed", 600, 40);
    style.letter_spacing = 4.0;
    const MotionTextLayout spaced = Layout("défile fjord", style, -1.0);
    Check(Near(spaced.width, 226.56),
          "défile fjord spaced: " + Number(spaced.width));
    CheckCluster(spaced, 0, 1, 23.72, 24.16, 2.0, "é");
    CheckCluster(spaced, 0, 3, 47.88, 14.84, 2.0, "f of fi");
    CheckCluster(spaced, 0, 4, 62.72, 10.84, 0.0, "i of fi");
    CheckCluster(spaced, 0, 12, 199.4, 23.16, 1.44, "the last d");

    // Word spacing on top, on a space and a no-break space.
    style = Style("Fira Sans Condensed", 500, 48);
    style.letter_spacing = 2.0;
    style.word_spacing = 10.0;
    const MotionTextLayout words = Layout("ab cd ef", style, -1.0);
    Check(Near(words.width, 192.0), "ab cd ef: " + Number(words.width));
    CheckCluster(words, 0, 3, 70.24, 27.304, 6.0, "c after a space");
    CheckCluster(words, 0, 7, 142.688, 31.048, 6.0, "e after a no-break space");
}

void TestBreaking() {
    CheckLines(Layout("Une idée qui prend forme, un mot après l'autre.",
                      Style("Fira Sans Condensed", 500, 64), 560.0),
               {"Une idée qui prend ", "forme, un mot après ", "l'autre."},
               {501.632, 533.056, 183.104}, "a sentence in 560");
    // A word wider than the line is cut between graphemes.
    CheckLines(
        Layout("anticonstitutionnellement", Style("Inter", 700, 96), 300.0),
        {"antico", "nstitu", "tionne", "lleme", "nt"},
        {292.0312, 269.625, 296.7656, 254.0156, 94.9219},
        "a word wider than the line");
    // No break before a no-break space, nor inside « ».
    CheckLines(
        Layout("Ça commence à l’été : on affiche « vingt-"
               "quatre » fleurs !",
               Style("Inter", 400, 52), 560.0),
        {"Ça commence à l’été : ", "on affiche « vingt-", "quatre » fleurs !"},
        {542.9531, 449.4395, 386.877}, "French punctuation");
}

void TestLines() {
    MotionTextStyle style = Style("Fira Sans Condensed", 600, 96);
    style.line_height = 1.1 * 96;
    style.text_align = "center";
    const MotionTextLayout centered =
        Layout("TA VOIX\nPrénom Nom", style, 500.0);
    CheckLines(centered, {"TA VOIX", "Prénom ", "Nom"}, {}, "two paragraphs");
    if (centered.lines.size() == 3) {
        Check(Near(centered.lines[0].x, 100.144) &&
                  Near(centered.lines[1].x, 97.408) &&
                  Near(centered.lines[2].x, 158.8) &&
                  Near(centered.lines[1].y, 105.6) &&
                  Near(centered.lines[0].baseline, 84.9599) &&
                  Near(centered.lines[2].baseline, 296.1599),
              "centred lines of 105.6: " + Number(centered.lines[1].x) + ", " +
                  Number(centered.lines[0].baseline));
    }
    style.line_height = 0.0;
    style.text_align = "right";
    const MotionTextLayout right = Layout("Prénom Nom", style, 500.0);
    Check(right.lines.size() == 2 && Near(right.lines[0].x, 194.816) &&
              Near(right.lines[1].x, 317.6) &&
              Near(right.lines[1].baseline, 204.9595),
          "right-aligned, the trailing space hanging");
}

void TestVariable() {
    Fonts();
    PortableTextMeasurer measurer;
    // HVAR without rounding: 602.5 units, not 603.
    const MotionTextLayout bold = Layout("a", Style("Outfit", 800, 100), -1.0);
    Check(Near(bold.width, 60.25) && bold.drawn_weight == 800,
          "Outfit a at 800: " + Number(bold.width));
    const MotionTextLayout between =
        Layout("a", Style("Outfit", 350, 72), -1.0);
    Check(Near(between.width, 42.003),
          "Outfit a at 350: " + Number(between.width));
    // GDEF's caret inside fi; the f's glyph left of its caret.
    const MotionTextLayout ligature =
        Layout("défile", Style("Outfit", 300, 72), -1.0);
    CheckCluster(ligature, 0, 3, 80.208, 19.44, -0.612, "Outfit f of fi");
    CheckCluster(ligature, 0, 4, 99.648, 20.088, 0.0, "Outfit i of fi");
    CheckLines(Layout("Rendez-vous le 11/06/2027 à 18 h 30, salle 104.",
                      Style("Outfit", 450, 56), 560.0),
               {"Rendez-vous le ", "11/06/2027 à 18 h 30, ", "salle 104."},
               {371.385, 517.195, 227.241}, "Outfit at 450 in 560");

    // The names Core Text makes up for an instance without its own.
    MotionError error;
    std::string name;
    Check(measurer.FontPostScriptName(Style("Outfit", 300, 72), name, error) &&
              name == "Outfit-Thin_Light",
          "a named instance: " + name);
    Check(measurer.FontPostScriptName(Style("Outfit", 350, 72), name, error) &&
              name == "Outfit-Thin_wght15E0000",
          "between instances: " + name);
    int weight = 0;
    bool named = false;
    Check(
        measurer.FontVariableWeight(Style("Outfit", 350, 72), weight, named) &&
            weight == 350 && !named,
        "350 is no instance");
    Check(
        measurer.FontVariableWeight(Style("Outfit", 300, 72), weight, named) &&
            weight == 300 && named,
        "300 is the Light instance");
}

void TestFaces() {
    Fonts();
    PortableTextMeasurer measurer;
    MotionError error;
    std::string name;
    // Below 400, the lighter weights first, then the heavier.
    const MotionTextLayout light =
        Layout("a", Style("Fira Sans Condensed", 300, 64), -1.0);
    Check(light.drawn_weight == 500 && Near(light.width, 31.68),
          "Fira at 300 draws its Medium");
    Check(measurer.FontPostScriptName(Style("Fira Sans Condensed", 700, 64),
                                      name, error) &&
              name == "FiraSansCondensed-SemiBold",
          "Fira at 700 draws its SemiBold: " + name);
    // DEC73 -- system-ui is the Inter the engine carries.
    Check(
        measurer.FontPostScriptName(Style("system-ui", 400, 40), name, error) &&
            name == "Inter-Regular",
        "system-ui: " + name);
    Check(
        measurer.FontPostScriptName(Style("system-ui", 700, 40), name, error) &&
            name == "Inter-Bold",
        "bold system-ui: " + name);

    Check(font_face_index::MatchWeight({500, 600}, 300) == 500 &&
              font_face_index::MatchWeight({500, 600}, 700) == 600 &&
              font_face_index::MatchWeight({300, 600}, 450) == 300 &&
              font_face_index::MatchWeight({300, 600}, 550) == 600 &&
              font_face_index::MatchWeight({400, 500}, 450) == 500 &&
              font_face_index::MatchWeight({}, 400) == -1,
          "CSS Fonts 4 weight matching");
}

void TestRefusals() {
    Fonts();
    PortableTextMeasurer measurer;
    MotionTextLayout layout;
    MotionError error;
    Check(!measurer.LayoutText("日本", Style("Fira Sans Condensed", 500, 64),
                               -1.0, layout, error) &&
              error.code == "FontMissing" &&
              error.message.find("U+65E5") != std::string::npos,
          "a character the face lacks: " + error.message);
    Check(!measurer.LayoutText("a", Style("No Such Family", 400, 52), -1.0,
                               layout, error) &&
              error.code == "FontMissing",
          "an unknown family: " + error.message);
}

std::string Cased(const std::string& text, const char* how) {
    std::u32string decoded;
    DecodeUtf8(text, decoded);
    const std::string kind(how);
    return EncodeUtf8(kind == "upper"   ? UnicodeUppercase(decoded)
                      : kind == "lower" ? UnicodeLowercase(decoded)
                                        : UnicodeCapitalize(decoded));
}

void TestCase() {
    Check(std::string(UnicodeCaseVersion()) == "17.0.0", "Unicode 17");
    const struct {
        const char* how;
        const char* text;
        const char* expected;
    } cases[] = {
        {"upper", "straße ŉ ﬁ", "STRASSE ʼN FI"},
        {"lower", "İ", "i̇"},
        {"lower", "ΟΔΟΣ ΣΑΣ\nΑΣ", "οδος σας\nας"},
        {"lower", "ΑΣ'Β Α'Σ ΑΣ.Β Σ", "ασ'β α'ς ας.β σ"},
        {"capitalize", "c'est-à-dire peut-être 18h30 1st",
         "C'est-À-Dire Peut-Être 18H30 1St"},
        {"capitalize", "a^b a.b a·b ⓐⓑ ǆa", "A^b A.B A·B ⒶⒷ ǅa"},
    };
    for (const auto& each : cases) {
        const std::string got = Cased(each.text, each.how);
        Check(got == each.expected,
              std::string(each.how) + " '" + each.text + "': '" + got + "'");
    }
    MotionTextStyle style = Style("Inter", 400, 52);
    style.text_transform = "uppercase";
    const MotionTextLayout upper =
        Layout("straße c'est-à-dire 18h30", style, -1.0);
    CheckLines(upper, {"STRASSE C'EST-À-DIRE 18H30"}, {764.2324},
               "a transformed text is measured transformed");
}

}  // namespace

int main() {
    Test("kerning and its carets", TestKerning);
    Test("letter and word spacing", TestSpacing);
    Test("line breaking", TestBreaking);
    Test("line height and alignment", TestLines);
    Test("variable faces", TestVariable);
    Test("the face a weight is drawn in", TestFaces);
    Test("refusals", TestRefusals);
    Test("text transforms", TestCase);
    return failures == 0 ? 0 : 1;
}
