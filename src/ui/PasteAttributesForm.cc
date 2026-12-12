#include "PasteAttributesForm.h"

#include <algorithm>

namespace ui::paste_attributes {

namespace {

bool Contains(const std::vector<ClipAttribute>& list, ClipAttribute attribute) {
    return std::find(list.begin(), list.end(), attribute) != list.end();
}

std::string Plural(size_t count, const char* one, const char* many) {
    return std::to_string(count) + " " + (count == 1 ? one : many);
}

}  // namespace

const std::vector<Group>& Groups() {
    static const std::vector<Group> groups = {
        {"Image",
         {{ClipAttribute::Framing,
           "Cadrage (mode, échelle, position, recadrage)"},
          {ClipAttribute::Opacity, "Opacité"},
          {ClipAttribute::Blur, "Flou"},
          {ClipAttribute::Mask, "Masque et détourage"},
          {ClipAttribute::Animation, "Images clés (cadrage et opacité)"}}},
        {"Couleur", {{ClipAttribute::Grade, "Étalonnage"}}},
        {"Son (sur le son lié)",
         {{ClipAttribute::Gain, "Gain"},
          {ClipAttribute::Fades, "Fondus d’entrée et de sortie"}}},
        {"Vitesse",
         {{ClipAttribute::Speed,
           "Vitesse (le plan garde sa durée et lit plus ou moins de son "
           "rush)"}}},
    };
    return groups;
}

std::vector<ClipAttribute> InitialChecks(
    const std::optional<std::vector<std::string>>& stored) {
    if (!stored) return DefaultClipAttributes();
    std::vector<ClipAttribute> checked;
    for (ClipAttribute attribute : AllClipAttributes())
        if (std::find(stored->begin(), stored->end(),
                      ClipAttributeName(attribute)) != stored->end())
            checked.push_back(attribute);
    return checked;
}

std::vector<std::string> StoredAfter(
    const std::optional<std::vector<std::string>>& stored,
    const std::vector<ClipAttribute>& enabled,
    const std::vector<ClipAttribute>& checked) {
    const std::vector<ClipAttribute> before = InitialChecks(stored);
    std::vector<std::string> names;
    for (ClipAttribute attribute : AllClipAttributes()) {
        const bool on = Contains(enabled, attribute)
                            ? Contains(checked, attribute)
                            : Contains(before, attribute);
        if (on) names.push_back(ClipAttributeName(attribute));
    }
    return names;
}

FormLayout Layout() {
    FormLayout layout;
    double top = 0.0;
    bool first = true;
    for (const Group& group : Groups()) {
        if (!first) top += kGroupGap;
        first = false;
        layout.lines.push_back(
            {std::nullopt, false, group.title, top, kGroupTitleHeight, 0.0});
        top += kGroupTitleHeight;
        for (const Row& row : group.rows) {
            layout.lines.push_back(
                {row.attribute, false, row.title, top, kRowHeight, kRowIndent});
            top += kRowHeight;
        }
    }
    top += kGroupGap * 2.0;
    layout.lines.push_back(
        {std::nullopt, true, kStretchTitle, top, kRowHeight, 0.0});
    top += kRowHeight;
    layout.height = top;
    return layout;
}

std::string Summary(const ClipAttributePaste& paste) {
    if (paste.pasted.empty()) {
        if (paste.skipped.empty())
            return "Rien à coller : les plans ont déjà ces attributs";
        return "Rien n’a été collé : " +
               Plural(paste.skipped.size(), "réglage ne convient pas",
                      "réglages ne conviennent pas") +
               " aux plans sélectionnés";
    }
    // Plans, not clips: a shot and its linked sounds are one.
    std::string line =
        "Attributs collés sur " + Plural(paste.targets_pasted, "plan", "plans");
    if (paste.skipped.size() == 1)
        line += " ; 1 réglage non collé, que son plan ne prend pas";
    else if (paste.skipped.size() > 1)
        line += " ; " + std::to_string(paste.skipped.size()) +
                " réglages non collés, que leur plan ne prend pas";
    return line + ". ⌘Z l’annule.";
}

}  // namespace ui::paste_attributes
