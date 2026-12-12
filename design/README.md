# design/

`tokens.json` est le fichier de tokens du design system de CUTMACHINE : la
charte, ses couleurs en deux thèmes (« clair » pour la vue client, « sombre »
pour la vue pro), sa typographie, ses espacements, ses rayons et les métriques
de la timeline. Il vient du design system de CUTMACHINE, tenu
hors de ce dépôt, copié tel quel (JETONS-2026-11
JT1).

## Règles

- **On ne l'édite jamais dans ce dépôt.** Une valeur se change dans le design
  system, puis le fichier se remplace.
- **Il se remplace en entier, à l'octet près.** Pas de reformatage : il n'a
  pas de fin de ligne finale, et un éditeur qui en ajoute une change son
  SHA-256.

## Le mettre à jour

1. Télécharger `tokens.json` depuis l'onglet Files du design system.
2. Le copier par-dessus `design/tokens.json`, et noter son SHA-256
   (`shasum -a 256 design/tokens.json`) dans le message de commit.
3. Régénérer l'en-tête C++, depuis la racine du dépôt :
   `cmake -P cmake/UiTokens.cmake`. Il réécrit `src/ui/UiTokens.h` ; le
   script refuse, en nommant le token, ce qu'il ne sait pas traduire.
4. Livrer `tokens.json` et `UiTokens.h` dans le même commit. Deux tests le
   tiennent, dans les deux builds : `cutmachine_ui_tokens_freshness_tests`
   échoue si l'en-tête n'est pas, à l'octet, celui que donne le fichier
   (`cmake -DCHECK=ON -P cmake/UiTokens.cmake` fait la même vérification
   sans rien écrire), et `cutmachine_ui_tokens_tests` tient chaque token de
   l'en-tête au fichier.

## Reprendre un travail de design

Un mockup HTML/CSS ou une image ne se traduit pas mécaniquement vers des quads
Metal et des frames AppKit : ni flexbox, ni `border-radius`, ni `box-shadow`
n'ont d'équivalent dans l'interface, et le texte Metal se limite aux glyphes
de l'atlas (les trois primitives de la timeline et du moniteur sont décrites
dans `AGENTS.md`, « Interface »). Le moteur de motion, lui, a
une mise en page flexbox par Yoga : elle sert aux compositions du document,
pas à l'interface. Un mockup est une **référence visuelle**, jamais une source
à porter.

Ce qui se transmet réellement d'un agent à l'autre :

- des tokens : ceux du design system dans `design/tokens.json`, générés dans
  `UiTokens.h` (`tests/ui_tokens_tests.cc`), et les constantes de
  `UiTheme.h` (`tests/ui_theme_tests.cc`), testables sans macOS ;
- de la géométrie, sous forme de display list ou de table déclarative
  (`TimelineRenderData`, [`PanelLayout.h`](../src/ui/PanelLayout.h)) ;
- les états énumérés explicitement : survol, actif, sélectionné, désactivé,
  focus. Ils ne sont pas spécifiés ; le survol n'existe qu'à quatre
  endroits, par un `NSTrackingArea` : la surface Metal de la timeline
  (`TimelineMetalView`), les lignes de tableau que les panneaux dessinent
  eux-mêmes (`CMIndustrialTableRowView`, dont celles du navigateur de
  médias), les boutons `CMIndustrialButton` de `UiComponents.mm`, et le
  cadre de l'aperçu du panneau Charte (`CMCharterFrameView`) ;
- des captures de référence, comme cible de comparaison.
