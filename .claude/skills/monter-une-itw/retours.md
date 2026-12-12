# Traiter des retours

Un retour arrive sur une version livrée : les notes de la personne qui
signe, les commentaires d'une plateforme de relecture, un message. Il se
traite sur une copie, avec un marqueur par changement. Chaque marqueur vert
est ensuite contrôlé par un agent qui n'a rien modifié.

Ce fichier sert les trois procédures : interview, reel ou pub, motion.

## Sur une copie, et seulement ce qui est commenté

- **Copie.** `clone_timeline` de la timeline livrée, avec `motif` : la copie
  porte la version suivante. La livrée ne bouge plus. C'est elle que les
  retours citent, et c'est contre elle que le contrôle compare.
- **Seulement ce qui est commenté.** Un commentaire qui vise un plan ne
  change que ce plan. Un message général (« encore trop de plans anciens »)
  résume les commentaires, il n'en ajoute pas. S'il semble en viser
  d'autres, liste ces plans et demande avant d'y toucher.
- **Motif de chaque édition.**
  - `marker` avec son `marker_id`, quand le retour est un marqueur de la
    timeline ;
  - sinon `other`, avec le retour en `note`.
- **Avant l'export,** écris en une ligne combien de plans ont changé par
  rapport à la version livrée.

## Ce qui se vérifie avant de renvoyer

Un retour ne touche que quelques plans. Ne relance pas `check_timeline` sur
la copie : il prend plusieurs minutes par film et ne dit rien de neuf sur ce
qui n'a pas bougé depuis la version livrée, qui l'a déjà passé.

- `inspect_cut` sur chaque coupe que tu as touchée, et sur la fin du film si
  elle a changé : ses images et ses niveaux disent si un mot est coupé, si un
  plan saute, et combien d'air suit le dernier mot.
- `check_caption_legibility` sur le film, avec `async: true` puis
  `get_task`, si des cartons ont été ajoutés ou retouchés. Un carton déplacé avec sa phrase garde son style et n'a pas
  besoin d'être remesuré.
- `export_timeline` avec `verify: true`, comme pour toute livraison.

Le contrôle des marqueurs verts, plus bas, reste.

## Un marqueur par changement

Pose-le sur la copie, à l'endroit du changement. Son nom dit ce qui a changé
et cite le retour. Trois couleurs :

- **vert** : fait ;
- **orange, catégorie `question`** : à décider. C'est un choix qui revient à
  la personne, un élément qui manque ou une question de droits ;
- **bleu** : déjà traité dans une version précédente, rien n'a changé.

Un vert reste provisoire jusqu'au contrôle. Resolve n'accepte qu'un marqueur
par image : deux changements sur la même image partagent un marqueur, et
leurs noms s'y suivent.

## Le contrôle

Quand tous les retours sont traités, un agent qui n'a rien modifié contrôle
chaque marqueur vert, une fois.

- **Qui le lance.** Sous Claude Code, c'est le sous-agent
  `controleur-retours`
  ([`.claude/agents/controleur-retours.md`](../../agents/controleur-retours.md)
  dans le dépôt). Il ne lit que par `inspect_cut`, `describe` et
  `get_timeline_transcript`. Un agent ajouté pendant la session n'apparaît
  qu'à la suivante. En attendant, lance un sous-agent ordinaire sur Sonnet,
  avec le corps de ce fichier dans sa consigne et l'interdiction de rien
  modifier.
- **Sa consigne.** Les identifiants des deux timelines, puis, pour chaque
  marqueur :
  - son `marker_id` ;
  - sa position dans la copie ;
  - le texte du retour tel qu'il a été écrit ;
  - l'instant que ce retour cite dans la livrée.

  Un retour sur tout le film (« plus lumineux ») se contrôle à deux ou trois
  instants que tu nommes.
- **Son verdict.** Pour chaque marqueur, « fait », « pas fait » ou « à
  écouter », avec les images et les temps que `inspect_cut` lui a rendus. Un
  verdict qui ne les cite pas ne compte pas.

Ensuite, selon le verdict :

- **fait** : le marqueur reste vert.
- **pas fait** : corrige une fois, puis relance le contrôle sur ces seuls
  marqueurs. S'il est encore « pas fait », le marqueur passe en `question`,
  avec la raison du contrôleur dans son nom.
- **à écouter** : le marqueur passe en `question`, avec « à écouter » en tête
  de son nom. Le son se juge à l'oreille de la personne.

Le compte rendu dit combien de marqueurs le contrôle a confirmés, combien
sont passés en `question`, et pourquoi.

Sans sous-agents (le panneau Agent de l'app, un client qui n'en lance pas),
celui qui a modifié ne se contrôle pas lui-même. Écris dans le compte rendu
que les verts n'ont pas été contrôlés.

## Origine

L'idée d'un contrôleur qui n'a pas fait la modification, qui ne fait que
lire et qui compare l'avant et l'après vient de
[aion88/hyperframes-storyboard](https://github.com/aion88/hyperframes-storyboard)
(licence MIT). Rien de son code n'est repris.
