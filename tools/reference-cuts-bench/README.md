# Banc du découpage d'un film

REFERENCE-2026-11 RF1, RF4 et RF6
(le lot). `--measure-cuts` contre
seize timelines montées dans CUTMACHINE, dont le document donne les coupes :
des interviews à jump cuts et sous-titres incrustés, un clip sur des films
d'archives, une boucle de danse, une pub tout en motion, un sketch
sous-titré, deux timelines d'essai à fondu, un reel coupé sur une grille de
130 BPM, un film de fondus enchaînés et de fondus par une couleur, et quatre
films livrés coupés sur leur musique : un récap de défilé en deux versions
(plans dès 5 images, titres, rampes de vitesse) et deux stories closes par un
carton. 381 coupes visibles.

[`truth.json`](truth.json) ne contient que des numéros d'image et des types :
pour chaque film, ses coupes (la première image du nouveau plan, l'étendue
d'un fondu, l'ampleur d'un jump cut en images source), les détections
écartées comme ambiguës, et ce que la mesure trouvait le jour où elle est
entrée. Les vérités viennent des documents et, là où le document ne voit pas
(coupes à l'intérieur d'un film d'archives utilisé comme rush, changements
plein cadre dans une composition, extrait corrigé d'un même rush), d'un
arbitrage image par image.

Les rendus ne sont pas dans le dépôt : ce sont des films de personnes et de
commandes. Ils sont l'export du moteur de chaque timeline (`<film>.mp4`) et
une copie recompressée comme un réseau la servirait, 540 px de large, x264
CRF 30 (`<film>_social.mp4`).

```sh
CUTMACHINE_REFERENCE_CUTS_BENCH=/chemin/des/rendus \
  ctest --test-dir build -R reference_cuts_bench --output-on-failure
```

Sans cette variable, ou s'il manque un rendu, la suite sort en 77 :
« Skipped », jamais un vert. Elle échoue si la mesure trouve moins de coupes,
ou en invente plus, que `truth.json` n'en attend, à deux près sur tout le
banc.
