// Generated from design/tokens.json by cmake/UiTokens.cmake -- do not edit.
// A value changes in the design system; its tokens.json then replaces
// design/tokens.json whole (design/README.md) and `cmake -P
// cmake/UiTokens.cmake` writes this file again.
//
// JT2 -- docs/roadmap/JETONS-2026-11.md. The design system's tokens as C++:
// each colour once per theme, an alias as a reference to the constant it
// names, one Palette per theme, the other tokens in points, and every token
// by its name for what checks them against the file
// (tests/ui_tokens_tests.cc). A token's comment is its usage, quoted from
// tokens.json, in the design system's French.
// clang-format off
#pragma once

#include "UiColor.h"

namespace ui::tokens {

using ui::theme::Color;

// The themes of tokens.json, in its order.
enum class Theme { kClair, kSombre };
inline constexpr int kThemeCount = 2;
inline constexpr const char* kThemeNames[kThemeCount] = {"clair", "sombre"};

// ---- metriques (points) ----
// piste-v-clair -- Hauteur de la piste vidéo, vue client.
inline constexpr double kPisteVClair = 62.0;
// piste-p-clair -- Hauteur de la piste des plans de coupe, vue client.
inline constexpr double kPistePClair = 46.0;
// piste-a-clair -- Hauteur de la piste voix, vue client.
inline constexpr double kPisteAClair = 30.0;
// piste-m-clair -- Hauteur de la piste musique, vue client.
inline constexpr double kPisteMClair = 26.0;
// piste-t-clair -- Hauteur de la piste des titres, vue client.
inline constexpr double kPisteTClair = 16.0;
// piste-s-clair -- Hauteur de la piste des sous-titres, vue client.
inline constexpr double kPisteSClair = 12.0;
// piste-v-sombre -- Hauteur de la piste vidéo, vue pro.
inline constexpr double kPisteVSombre = 40.0;
// en-tete-clair -- Colonne des lettres de piste, vue client.
inline constexpr double kEnTeteClair = 52.0;
// en-tete-sombre -- En-tête de piste, vue pro (aujourd'hui 96 dans le moteur).
inline constexpr double kEnTeteSombre = 64.0;
// regle-clair -- Hauteur de la règle client, notes comprises.
inline constexpr double kRegleClair = 46.0;
// regle-sombre -- Hauteur de la règle pro, notes comprises.
inline constexpr double kRegleSombre = 30.0;
// jeu-clips-clair -- Espace entre deux clips client. Casse l'invariant de
// cutmachine_timeline_drawing_tests : à trancher.
inline constexpr double kJeuClipsClair = 3.0;

// ---- radius (points) ----
// radius-sm -- Petits éléments denses : champ, étiquette.
inline constexpr double kRadiusSm = 4.0;
// radius-md -- Encarts, vignettes, images recadrées.
inline constexpr double kRadiusMd = 10.0;
// radius-lg -- Grands cadres, panneaux.
inline constexpr double kRadiusLg = 14.0;
// radius-pilule -- Pilules : la forme signature de la marque (barre, pastille,
// bouton rond).
inline constexpr double kRadiusPilule = 999.0;
// radius-clip -- Écrans — clips de la vue client.
inline constexpr double kRadiusClip = 10.0;
// radius-pro -- Écrans — clips de la vue pro (kCornerRadius).
inline constexpr double kRadiusPro = 4.0;

// ---- spacing (points) ----
// space-xxs -- Décalage d'un contour, jeu minimal.
inline constexpr double kSpaceXxs = 2.0;
// space-xs -- Entre deux pastilles.
inline constexpr double kSpaceXs = 4.0;
// space-sm -- Entre une icône et son texte.
inline constexpr double kSpaceSm = 8.0;
// space-md -- Marge interne d'un petit encart.
inline constexpr double kSpaceMd = 12.0;
// space-lg -- Marge interne d'un encart, écart entre paragraphes.
inline constexpr double kSpaceLg = 16.0;
// space-xl -- Écart entre blocs.
inline constexpr double kSpaceXl = 24.0;
// space-xxl -- Écart entre sections.
inline constexpr double kSpaceXxl = 32.0;
// space-marge -- Marge de page sur grand écran et en impression : la place des
// créatures et du croquis.
inline constexpr double kSpaceMarge = 96.0;

namespace clair {

inline constexpr Color kPapier{0.988f, 0.988f, 0.980f, 1.0f};  // #FCFCFA
inline constexpr Color kPapierReleve{1.000f, 1.000f, 1.000f, 1.0f};  // #FFFFFF
inline constexpr Color kPapierCreux{0.925f, 0.906f, 0.878f, 1.0f};  // #ECE7E0
inline constexpr Color kRegle{0.914f, 0.890f, 0.859f, 1.0f};  // #E9E3DB
inline constexpr Color kBistre{0.290f, 0.204f, 0.149f, 1.0f};  // #4A3426
inline constexpr Color kBistreDoux{0.420f, 0.353f, 0.306f, 1.0f};  // #6B5A4E
inline constexpr Color kPointeArgent{0.549f, 0.541f, 0.522f, 1.0f};  // #8C8A85
inline constexpr Color kEncreDeFer{0.169f, 0.227f, 0.290f, 1.0f};  // #2B3A4A
inline constexpr Color kSanguine{0.620f, 0.231f, 0.149f, 1.0f};  // #9E3B26
inline constexpr Color kRoseChair{0.922f, 0.761f, 0.737f, 1.0f};  // #EBC2BC
inline constexpr Color kVertDeau{0.612f, 0.761f, 0.682f, 1.0f};  // #9CC2AE
inline constexpr Color kBleuLointain{0.561f, 0.686f, 0.812f, 1.0f};  // #8FAFCF
inline constexpr Color kOcre{0.788f, 0.635f, 0.294f, 1.0f};  // #C9A24B
inline constexpr Color kAttention{0.541f, 0.392f, 0.086f, 1.0f};  // #8A6416
inline constexpr Color kErreur{0.541f, 0.180f, 0.110f, 1.0f};  // #8A2E1C
inline constexpr Color kSucces{0.184f, 0.353f, 0.267f, 1.0f};  // #2F5A44
inline constexpr Color kClipVideo{0.961f, 0.871f, 0.855f, 1.0f};  // #F5DEDA
inline constexpr Color kClipVideoSurvol{0.941f, 0.824f, 0.804f, 1.0f};  // #F0D2CD
inline constexpr Color kClipCoupe{0.937f, 0.894f, 0.839f, 1.0f};  // #EFE4D6
inline constexpr Color kOndeAudio{0.780f, 0.604f, 0.573f, 1.0f};  // #C79A92
inline constexpr Color kClipMusique{0.890f, 0.933f, 0.906f, 1.0f};  // #E3EEE7
inline constexpr Color kOndeMusique{0.612f, 0.761f, 0.682f, 1.0f};  // #9CC2AE
inline constexpr Color kActionOff{0.945f, 0.925f, 0.902f, 1.0f};  // #F1ECE6
inline constexpr const Color& kFocus = kEncreDeFer;  // {encre-de-fer}
inline constexpr const Color& kClipAudio = kClipVideo;  // {clip-video}
inline constexpr const Color& kPastilleTitre = kEncreDeFer;  // {encre-de-fer}
inline constexpr const Color& kPastilleSousTitre = kOcre;  // {ocre}
inline constexpr const Color& kSelection = kEncreDeFer;  // {encre-de-fer}
inline constexpr const Color& kTeteLecture = kEncreDeFer;  // {encre-de-fer}
inline constexpr const Color& kCoupe = kSanguine;  // {sanguine}
inline constexpr const Color& kNoteMachine = kBistre;  // {bistre}
inline constexpr const Color& kNotePersonne = kPapier;  // {papier}
inline constexpr const Color& kAction = kBistre;  // {bistre}

}  // namespace clair

namespace sombre {

inline constexpr Color kPapier{0.098f, 0.090f, 0.082f, 1.0f};  // #191715
inline constexpr Color kPapierReleve{0.133f, 0.122f, 0.110f, 1.0f};  // #221F1C
inline constexpr Color kPapierCreux{0.165f, 0.149f, 0.137f, 1.0f};  // #2A2623
inline constexpr Color kRegle{0.180f, 0.165f, 0.153f, 1.0f};  // #2E2A27
inline constexpr Color kBistre{0.929f, 0.902f, 0.871f, 1.0f};  // #EDE6DE
inline constexpr Color kBistreDoux{0.659f, 0.604f, 0.557f, 1.0f};  // #A89A8E
inline constexpr Color kPointeArgent{0.431f, 0.408f, 0.384f, 1.0f};  // #6E6862
inline constexpr Color kEncreDeFer{0.561f, 0.686f, 0.812f, 1.0f};  // #8FAFCF
inline constexpr Color kSanguine{0.753f, 0.333f, 0.239f, 1.0f};  // #C0553D
inline constexpr Color kRoseChair{0.478f, 0.322f, 0.294f, 1.0f};  // #7A524B
inline constexpr Color kVertDeau{0.373f, 0.541f, 0.455f, 1.0f};  // #5F8A74
inline constexpr Color kBleuLointain{0.369f, 0.490f, 0.612f, 1.0f};  // #5E7D9C
inline constexpr Color kOcre{0.690f, 0.549f, 0.243f, 1.0f};  // #B08C3E
inline constexpr Color kAttention{0.831f, 0.690f, 0.384f, 1.0f};  // #D4B062
inline constexpr Color kErreur{0.878f, 0.478f, 0.384f, 1.0f};  // #E07A62
inline constexpr Color kSucces{0.561f, 0.761f, 0.659f, 1.0f};  // #8FC2A8
inline constexpr Color kClipVideo{0.251f, 0.337f, 0.290f, 1.0f};  // #40564A
inline constexpr Color kClipVideoSurvol{0.290f, 0.392f, 0.333f, 1.0f};  // #4A6455
inline constexpr Color kClipCoupe{0.380f, 0.310f, 0.149f, 1.0f};  // #614F26
inline constexpr Color kOndeAudio{0.561f, 0.761f, 0.659f, 1.0f};  // #8FC2A8
inline constexpr Color kClipMusique{0.247f, 0.310f, 0.376f, 1.0f};  // #3F4F60
inline constexpr Color kOndeMusique{0.561f, 0.686f, 0.812f, 1.0f};  // #8FAFCF
inline constexpr Color kActionOff{0.165f, 0.149f, 0.137f, 1.0f};  // #2A2623
inline constexpr const Color& kFocus = kEncreDeFer;  // {encre-de-fer}
inline constexpr const Color& kClipAudio = kClipVideo;  // {clip-video}
inline constexpr const Color& kPastilleTitre = kEncreDeFer;  // {encre-de-fer}
inline constexpr const Color& kPastilleSousTitre = kOcre;  // {ocre}
inline constexpr const Color& kSelection = kEncreDeFer;  // {encre-de-fer}
inline constexpr const Color& kTeteLecture = kEncreDeFer;  // {encre-de-fer}
inline constexpr const Color& kCoupe = kSanguine;  // {sanguine}
inline constexpr const Color& kNoteMachine = kBistre;  // {bistre}
inline constexpr const Color& kNotePersonne = kPapier;  // {papier}
inline constexpr const Color& kAction = kBistre;  // {bistre}

}  // namespace sombre

// A theme's colours: a member per colour token, in the order of tokens.json.
struct Palette {
    // papier -- Le fond de tout : pages, documents, affiches. Jamais crème,
    // c'est un blanc à peine chaud. En sombre, un noir bistre, jamais un gris
    // bleuté.
    Color papier;
    // papier-releve -- Une surface posée sur le papier : carte, encart, champ
    // de saisie.
    Color papier_releve;
    // papier-creux -- Un creux : emplacement vide, élément inactif, aplat de
    // fond d'un encart secondaire.
    Color papier_creux;
    // regle -- Filets d'un point, bords de cadre. Seul trait non dessiné à la
    // main de la charte.
    Color regle;
    // bistre -- L'encre : texte, logotype, traits des illustrations. 11:1 sur
    // papier, 13:1 en sombre.
    Color bistre;
    // bistre-doux -- Texte secondaire, légendes, traits du croquis. 6,5:1 sur
    // papier et en sombre.
    Color bistre_doux;
    // pointe-argent -- Marques sans texte : pointillés de construction,
    // graduations. 3,5:1 : jamais pour du texte.
    Color pointe_argent;
    // encre-de-fer -- Ce qui désigne : lien, focus, élément choisi. En trait
    // ou en petite pastille, jamais en grand aplat. 11:1 sur papier.
    Color encre_de_fer;
    // sanguine -- La coupe, et rien d'autre : le trait de coupe dans une
    // illustration, une marque de coupe. Ni bouton, ni lien, ni alerte.
    Color sanguine;
    // rose-chair -- Le lavis unique, posé sur les créatures des
    // illustrations. En aplat, couleur d'accent principale de la marque (blocs,
    // fonds d'encart).
    Color rose_chair;
    // vert-deau -- Couleur secondaire : aplats, fonds d'encart, données.
    // Jamais en texte (1,9:1).
    Color vert_deau;
    // bleu-lointain -- Couleur secondaire, les lointains : aplats, fonds,
    // données. Jamais en texte (2,1:1).
    Color bleu_lointain;
    // ocre -- Couleur d'appoint, en petite touche : pastille, repère. Jamais
    // en texte sur papier (2,3:1).
    Color ocre;
    // focus -- Anneau de focus clavier, 2 pt, décalé de 2 pt ; 11:1 sur
    // papier.
    Color focus;
    // attention -- Avertissement, toujours avec une icône et un mot. 5,6:1 sur
    // papier.
    Color attention;
    // erreur -- Erreur, en texte et icône seulement, jamais en aplat : le
    // rouge plein appartient à la coupe.
    Color erreur;
    // succes -- Confirmation, en texte et icône.
    Color succes;
    // clip-video -- Écrans — corps d'un clip d'interview (piste V). Clair :
    // rose chair éclairci. Sombre : vert d'eau lavé. Nom du clip en bistre
    // dessus.
    Color clip_video;
    // clip-video-survol -- Écrans — corps d'un clip vidéo au survol.
    Color clip_video_survol;
    // clip-coupe -- Écrans — corps d'un plan de coupe (piste P).
    Color clip_coupe;
    // clip-audio -- Écrans — corps d'un clip de voix (piste A), même
    // couleur que son image.
    Color clip_audio;
    // onde-audio -- Écrans — barres de la forme d'onde de la voix.
    Color onde_audio;
    // clip-musique -- Écrans — corps d'un clip de musique (piste M).
    Color clip_musique;
    // onde-musique -- Écrans — barres de la forme d'onde de la musique.
    Color onde_musique;
    // pastille-titre -- Écrans — barre d'un titre (piste T), texte en papier
    // dessus.
    Color pastille_titre;
    // pastille-sous-titre -- Écrans — barre d'un sous-titre (piste S), sans
    // texte, 70 % en clair, 80 % en sombre.
    Color pastille_sous_titre;
    // selection -- Écrans — contour de 2 pt d'un clip sélectionné, à 2 pt
    // hors du clip.
    Color selection;
    // tete-lecture -- Écrans — tête de lecture : trait de 2 pt (1 pt en
    // sombre), rond de 10 pt sur la règle.
    Color tete_lecture;
    // coupe -- Écrans — marque de coupe : trait de 2 pt de V à A, point de
    // 6 pt au-dessus.
    Color coupe;
    // note-machine -- Écrans — pastille pleine d'une note de la machine.
    Color note_machine;
    // note-personne -- Écrans — pastille cerclée de bistre d'un commentaire
    // d'une personne.
    Color note_personne;
    // action -- Écrans — bouton principal actif (rond « lancer » de la
    // barre d'accueil), icône en papier.
    Color action;
    // action-off -- Écrans — bouton principal inactif.
    Color action_off;
};

inline constexpr Palette kClair{
    clair::kPapier,
    clair::kPapierReleve,
    clair::kPapierCreux,
    clair::kRegle,
    clair::kBistre,
    clair::kBistreDoux,
    clair::kPointeArgent,
    clair::kEncreDeFer,
    clair::kSanguine,
    clair::kRoseChair,
    clair::kVertDeau,
    clair::kBleuLointain,
    clair::kOcre,
    clair::kFocus,
    clair::kAttention,
    clair::kErreur,
    clair::kSucces,
    clair::kClipVideo,
    clair::kClipVideoSurvol,
    clair::kClipCoupe,
    clair::kClipAudio,
    clair::kOndeAudio,
    clair::kClipMusique,
    clair::kOndeMusique,
    clair::kPastilleTitre,
    clair::kPastilleSousTitre,
    clair::kSelection,
    clair::kTeteLecture,
    clair::kCoupe,
    clair::kNoteMachine,
    clair::kNotePersonne,
    clair::kAction,
    clair::kActionOff,
};

inline constexpr Palette kSombre{
    sombre::kPapier,
    sombre::kPapierReleve,
    sombre::kPapierCreux,
    sombre::kRegle,
    sombre::kBistre,
    sombre::kBistreDoux,
    sombre::kPointeArgent,
    sombre::kEncreDeFer,
    sombre::kSanguine,
    sombre::kRoseChair,
    sombre::kVertDeau,
    sombre::kBleuLointain,
    sombre::kOcre,
    sombre::kFocus,
    sombre::kAttention,
    sombre::kErreur,
    sombre::kSucces,
    sombre::kClipVideo,
    sombre::kClipVideoSurvol,
    sombre::kClipCoupe,
    sombre::kClipAudio,
    sombre::kOndeAudio,
    sombre::kClipMusique,
    sombre::kOndeMusique,
    sombre::kPastilleTitre,
    sombre::kPastilleSousTitre,
    sombre::kSelection,
    sombre::kTeteLecture,
    sombre::kCoupe,
    sombre::kNoteMachine,
    sombre::kNotePersonne,
    sombre::kAction,
    sombre::kActionOff,
};

constexpr const Palette& PaletteFor(Theme theme) {
    switch (theme) {
        case Theme::kClair:
            return kClair;
        case Theme::kSombre:
            return kSombre;
    }
    return kClair;
}

// Every colour token by its name in tokens.json, in its order: the member of
// Palette that holds it and its constant in each theme, in the order of Theme
// (an alias's is the constant it names).
struct ColorToken {
    const char* name;
    Color Palette::*member;
    const Color* by_theme[kThemeCount];
};
inline constexpr ColorToken kColorTokens[] = {
    {"papier", &Palette::papier, {&clair::kPapier, &sombre::kPapier}},
    {"papier-releve", &Palette::papier_releve, {&clair::kPapierReleve, &sombre::kPapierReleve}},
    {"papier-creux", &Palette::papier_creux, {&clair::kPapierCreux, &sombre::kPapierCreux}},
    {"regle", &Palette::regle, {&clair::kRegle, &sombre::kRegle}},
    {"bistre", &Palette::bistre, {&clair::kBistre, &sombre::kBistre}},
    {"bistre-doux", &Palette::bistre_doux, {&clair::kBistreDoux, &sombre::kBistreDoux}},
    {"pointe-argent", &Palette::pointe_argent, {&clair::kPointeArgent, &sombre::kPointeArgent}},
    {"encre-de-fer", &Palette::encre_de_fer, {&clair::kEncreDeFer, &sombre::kEncreDeFer}},
    {"sanguine", &Palette::sanguine, {&clair::kSanguine, &sombre::kSanguine}},
    {"rose-chair", &Palette::rose_chair, {&clair::kRoseChair, &sombre::kRoseChair}},
    {"vert-deau", &Palette::vert_deau, {&clair::kVertDeau, &sombre::kVertDeau}},
    {"bleu-lointain", &Palette::bleu_lointain, {&clair::kBleuLointain, &sombre::kBleuLointain}},
    {"ocre", &Palette::ocre, {&clair::kOcre, &sombre::kOcre}},
    {"focus", &Palette::focus, {&clair::kFocus, &sombre::kFocus}},
    {"attention", &Palette::attention, {&clair::kAttention, &sombre::kAttention}},
    {"erreur", &Palette::erreur, {&clair::kErreur, &sombre::kErreur}},
    {"succes", &Palette::succes, {&clair::kSucces, &sombre::kSucces}},
    {"clip-video", &Palette::clip_video, {&clair::kClipVideo, &sombre::kClipVideo}},
    {"clip-video-survol", &Palette::clip_video_survol, {&clair::kClipVideoSurvol, &sombre::kClipVideoSurvol}},
    {"clip-coupe", &Palette::clip_coupe, {&clair::kClipCoupe, &sombre::kClipCoupe}},
    {"clip-audio", &Palette::clip_audio, {&clair::kClipAudio, &sombre::kClipAudio}},
    {"onde-audio", &Palette::onde_audio, {&clair::kOndeAudio, &sombre::kOndeAudio}},
    {"clip-musique", &Palette::clip_musique, {&clair::kClipMusique, &sombre::kClipMusique}},
    {"onde-musique", &Palette::onde_musique, {&clair::kOndeMusique, &sombre::kOndeMusique}},
    {"pastille-titre", &Palette::pastille_titre, {&clair::kPastilleTitre, &sombre::kPastilleTitre}},
    {"pastille-sous-titre", &Palette::pastille_sous_titre, {&clair::kPastilleSousTitre, &sombre::kPastilleSousTitre}},
    {"selection", &Palette::selection, {&clair::kSelection, &sombre::kSelection}},
    {"tete-lecture", &Palette::tete_lecture, {&clair::kTeteLecture, &sombre::kTeteLecture}},
    {"coupe", &Palette::coupe, {&clair::kCoupe, &sombre::kCoupe}},
    {"note-machine", &Palette::note_machine, {&clair::kNoteMachine, &sombre::kNoteMachine}},
    {"note-personne", &Palette::note_personne, {&clair::kNotePersonne, &sombre::kNotePersonne}},
    {"action", &Palette::action, {&clair::kAction, &sombre::kAction}},
    {"action-off", &Palette::action_off, {&clair::kActionOff, &sombre::kActionOff}},
};

// Every other token by its group and its name in tokens.json: the groups in
// alphabetical order (CMake's reader sorts the keys of an object), the tokens
// of a group in the file's order.
struct DimensionToken {
    const char* group;
    const char* name;
    double value;
};
inline constexpr DimensionToken kDimensionTokens[] = {
    {"metriques", "piste-v-clair", kPisteVClair},
    {"metriques", "piste-p-clair", kPistePClair},
    {"metriques", "piste-a-clair", kPisteAClair},
    {"metriques", "piste-m-clair", kPisteMClair},
    {"metriques", "piste-t-clair", kPisteTClair},
    {"metriques", "piste-s-clair", kPisteSClair},
    {"metriques", "piste-v-sombre", kPisteVSombre},
    {"metriques", "en-tete-clair", kEnTeteClair},
    {"metriques", "en-tete-sombre", kEnTeteSombre},
    {"metriques", "regle-clair", kRegleClair},
    {"metriques", "regle-sombre", kRegleSombre},
    {"metriques", "jeu-clips-clair", kJeuClipsClair},
    {"radius", "radius-sm", kRadiusSm},
    {"radius", "radius-md", kRadiusMd},
    {"radius", "radius-lg", kRadiusLg},
    {"radius", "radius-pilule", kRadiusPilule},
    {"radius", "radius-clip", kRadiusClip},
    {"radius", "radius-pro", kRadiusPro},
    {"spacing", "space-xxs", kSpaceXxs},
    {"spacing", "space-xs", kSpaceXs},
    {"spacing", "space-sm", kSpaceSm},
    {"spacing", "space-md", kSpaceMd},
    {"spacing", "space-lg", kSpaceLg},
    {"spacing", "space-xl", kSpaceXl},
    {"spacing", "space-xxl", kSpaceXxl},
    {"spacing", "space-marge", kSpaceMarge},
};

}  // namespace ui::tokens
// clang-format on
