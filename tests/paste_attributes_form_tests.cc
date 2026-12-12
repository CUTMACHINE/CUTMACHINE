// IE8 -- docs/roadmap/INSPECTEUR-2026-11.md, issue #384. The « Coller les
// attributs » dialog as policy (PasteAttributesForm.h): every attribute has
// one box, the speed starts unchecked, the last boxes are remembered and a
// disabled box keeps what was remembered for it, the rows stack without
// overlapping, and the summary counts. Portable.

#include "PasteAttributesForm.h"

#include <algorithm>
#include <iostream>
#include <set>
#include <string>
#include <vector>

#include "TestSupport.h"

namespace paste = ui::paste_attributes;

namespace {

bool Contains(const std::vector<ClipAttribute>& list, ClipAttribute attribute) {
    return std::find(list.begin(), list.end(), attribute) != list.end();
}

}  // namespace

int main() {
    Test("every attribute has one box, in the engine's order", [] {
        std::vector<ClipAttribute> seen;
        for (const paste::Group& group : paste::Groups())
            for (const paste::Row& row : group.rows)
                seen.push_back(row.attribute);
        Check(seen == AllClipAttributes(),
              "the boxes are the attributes, each once, in order");
        Check(paste::Groups().size() == 4 &&
                  std::string(paste::Groups()[0].title) == "Image" &&
                  std::string(paste::Groups()[3].title) == "Vitesse",
              "grouped as Resolve groups them: picture, colour, sound, speed");
    });

    Test("the dialog opens on the speed unchecked, then on what was left", [] {
        const std::vector<ClipAttribute> first = paste::InitialChecks({});
        Check(!Contains(first, ClipAttribute::Speed) &&
                  Contains(first, ClipAttribute::Framing) &&
                  Contains(first, ClipAttribute::Gain),
              "the first time, every box but the speed");
        const std::vector<ClipAttribute> again = paste::InitialChecks(
            std::vector<std::string>{"framing", "speed", "unknown"});
        Check(again == std::vector<ClipAttribute>{ClipAttribute::Framing,
                                                  ClipAttribute::Speed},
              "then what was checked, an unknown name ignored");
        Check(paste::InitialChecks(std::vector<std::string>{}).empty(),
              "nothing checked is remembered as nothing");
    });

    Test("a disabled box keeps what was remembered for it", [] {
        // A shot copied without its sound: gain and fades are disabled.
        std::vector<ClipAttribute> enabled;
        for (ClipAttribute attribute : AllClipAttributes())
            if (!ClipAttributeIsSound(attribute)) enabled.push_back(attribute);
        const std::vector<std::string> stored =
            paste::StoredAfter(std::nullopt, enabled, {ClipAttribute::Framing});
        Check(stored == std::vector<std::string>{"framing", "gain", "fades"},
              "the framing alone among the enabled boxes, the sound kept");
        const std::vector<std::string> later = paste::StoredAfter(
            stored, AllClipAttributes(), {ClipAttribute::Speed});
        Check(later == std::vector<std::string>{"speed"},
              "every box enabled: exactly what was checked");
    });

    Test("the rows stack from the top without overlapping", [] {
        const paste::FormLayout layout = paste::Layout();
        double bottom = 0.0;
        std::set<int> attributes;
        size_t options = 0;
        for (const paste::LineFrame& line : layout.lines) {
            Check(line.top >= bottom - 1e-9,
                  std::string("a line starts below the one before: ") +
                      line.title);
            bottom = line.top + line.height;
            if (line.attribute)
                attributes.insert(static_cast<int>(*line.attribute));
            if (line.option) ++options;
        }
        Check(attributes.size() == AllClipAttributes().size() && options == 1 &&
                  layout.lines.back().option,
              "a row per attribute, and the stretch option last");
        Check(layout.height == bottom && layout.height > 0.0,
              "the form is as tall as its lines");
    });

    Test("the summary counts shots, not clips, and settings left", [] {
        ClipAttributePaste result;
        Check(paste::Summary(result).find("déjà") != std::string::npos,
              "nothing changed says so");
        // Two shots, one of them with its sound: three clips, two shots.
        result.pasted.push_back(
            {"01K40000000000000000000010", {ClipAttribute::Framing}});
        result.pasted.push_back(
            {"01K40000000000000000000020", {ClipAttribute::Gain}});
        result.pasted.push_back(
            {"01K40000000000000000000011", {ClipAttribute::Framing}});
        result.targets_pasted = 2;
        Check(paste::Summary(result) ==
                  "Attributs collés sur 2 plans. ⌘Z l’annule.",
              "two shots: " + paste::Summary(result));
        result.skipped.push_back(
            {"01K40000000000000000000012", ClipAttribute::Gain, "no sound"});
        Check(paste::Summary(result).find("1 réglage non collé") !=
                  std::string::npos,
              "a setting left is counted: " + paste::Summary(result));
    });

    if (failures != 0) {
        std::cerr << failures << " paste attributes form check(s) failed\n";
        return 1;
    }
    std::cout << "all paste attributes form tests passed\n";
    return 0;
}
