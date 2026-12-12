# Livrer : contrôles et compte rendu

La liste des contrôles est dans [SKILL.md](SKILL.md), « Avant de rendre ».
Ce fichier dit ce qu'ils laissent à écrire, et la forme du bloc qui termine
le compte rendu ; [phases.md](phases.md) en recopie la forme dans son
fichier d'état.

## Ce que les contrôles laissent à écrire

- **`ffprobe`** : vérifie d'abord que le fichier existe. Sur un chemin
  absent, il sort une chaîne vide, et une comparaison avec du vide passe
  pour un résultat.
- **`propose_grade`** : toute exception à la tolérance (une scène voulue
  sombre, un contre-jour gardé, un plan `limited_by_highlights` regardé et
  laissé) s'écrit dans le compte rendu.
- **`review_cuts`** : ses alertes sont à examiner ; un jump cut peut être
  voulu. Reprends ce qui est involontaire et liste ce que tu gardes, avec
  sa raison. `edge_word_cut` (le premier ou le dernier mot du film entamé)
  et `sentence_suspended` (le film finit en pleine phrase selon les
  mesures) se reprennent. `click` (le son saute à la coupe) ne devrait
  pas sortir : chaque bord a déjà un fondu de 3 ms. S'il sort, pose un
  fondu court sur ce bord (`set_clip_audio`) et dis-le dans le compte rendu,
  comme un défaut du moteur à signaler. Les entrées de `listen` portent
  chacune un marqueur orange ; le compte rendu dit combien, et lesquelles.
- **`check_timeline`** : sa politique par défaut interdit le fondu au noir
  final ; `final_black: "allowed"` seulement si le brief en veut un. Quand
  la marque a sa charte dans la bibliothèque, crée le style des cartons par
  `add_caption_style` avec `kit`, et passe `kit` dans `policy`.
  Les six garde-fous de l'interview se demandent dans `policy` et se
  reprennent avant de rendre : une coupe dans un mot (`cuts_in_words`), un
  film qui finit sur la dernière syllabe (`ending_air`), un fragment de
  parole laissé à la fin (`final_speech`), un éclair d'image entre deux
  plans de coupe (`short_shots`), un plan de coupe qui en répète un autre
  (`repeated_shots`, le même rush ou la même image). `suspended_ending`
  juge la fin de la dernière phrase : `not_run` quand les mesures ne
  tranchent pas, à écouter, pas un vert. Deux de plus pour les
  plans de coupe : une entrée ou une sortie qui bouge (`unsteady_cutaways`,
  `nearest_window` dit où le glisser), un film qui s'ouvre sur un plan de
  coupe (`opening_cutaway`). Pas de durée minimale (`cutaway_min`) dans une
  interview : le temps qu'il faut à un plan de coupe dépend de ce qu'il
  montre, et se juge à l'image.
  `nearest` donne, pour
  chaque plan de coupe, le plan qui lui ressemble le plus : sous 0,6, regarde
  les deux images avant de garder la paire.
- **`caption_contrast`** se juge sans fichier, sur la timeline
  (`measured_on: "timeline"`) : un film sous-titré ne se rend plus avec ce
  contrôle `not_run` faute d'export. Un carton lu à moins de 5 % au-dessus
  du minimum peut passer dessous dans le fichier : dis-le, ou donne-lui un
  contour.

## Le bloc qui termine le compte rendu

Le compte rendu final se termine par un bloc JSON à forme fixe. Il ne
remplace pas le texte : il garde ce que seul le chat garde, et qui se perd
avec la session. Le projet dit ce qui a changé, jamais pourquoi. Le panneau
Agent le rend consultable derrière « Afficher le rapport technique ».

```json
{
  "compte_rendu": 1,
  "brief": {
    "compris": [{"point": "…", "texte": "…", "source": "…"}],
    "questions": [{"question": "…", "hypothese": "…", "reponse": null}]
  },
  "propos": "la phrase de l'étape 5",
  "timeline_source": "ID de la timeline où les blocs ont été lus",
  "blocs_retenus": [
    {"ordre": 1, "source_id": "…",
     "source_in": {"value": 0, "rate": 25},
     "duration": {"value": 0, "rate": 25},
     "texte": "…", "block_id": "B3", "transcript_revision": "…"}
  ],
  "plans_ecartes": [{"plan_id": "…", "raison": "…"}],
  "frictions": [{"outil": "…", "ce_qui_a_coute": "…"}]
}
```

- `brief` : sa forme est dans [brief.md](brief.md) ; `null` pour une
  retouche, qui n'a pas de brief à préciser.
- `propos` : la phrase de l'étape 5, pas un résumé du film rendu.
- `blocs_retenus` : dans l'ordre du film, avec leur plage exacte dans le
  rush et leur texte ; `block_id` et `transcript_revision` quand la
  sélection est passée par `list_speech_blocks`, `null` sinon.
- `plans_ecartes` : chaque plan d'édition préparé puis écarté
  (`discard_edit_plan`) ou laissé sans suite, avec sa raison en une phrase.
- `frictions` : un refus, un outil qui manquait, une étape faite hors du
  moteur, une réponse trop lourde pour être lue ; une phrase chacune.
- Rien ne s'omet : une liste vide s'écrit `[]`, une valeur inconnue `null`.
