# Mesure du texte (TX1)

Outils de la mesure du 12 décembre 2026 : la mise en page et les pixels du
texte du moteur (Core Text et Core Graphics) contre HarfBuzz et FreeType, sur
les mêmes fichiers de police. Le résultat et ce qu'il décide sont dans
`docs/roadmap/TEXTE-2026-12.md`. Ils ne
font pas partie du moteur et ne sont liés à aucune cible CMake.

- `corpus.json` : les polices (fichiers du dépôt, de `~/Library/Fonts` ou du
  système), les styles, les textes et les largeurs. Chaque style croise
  chaque texte et chaque largeur ; l'alignement tourne entre centré, à gauche
  et à droite.
- `measure.py` empile les cas d'une police dans une composition, la fait
  décrire par le moteur (`--describe-motion-frame`, avec `--font-dir` sur une
  copie des fichiers) et compare chaque ligne et chaque mot à HarfBuzz, sous
  plusieurs modèles : `ct` (ce que fait Core Text avec ce que le moteur lui
  donne depuis TX2), `kern-spaced` (le moteur d'avant TX2, qui ne crénait
  que sous interlettrage, pour un ancien binaire passé par `--engine`),
  `kern-never` et `css`. Les hauteurs de ligne et les
  lignes de base sont comparées aux tables `hhea`, `OS/2` typo et `OS/2` win.
- `render.py` fait dessiner une ligne par le moteur (`--render-motion-frame`)
  et la redessine par FreeType, sans hinting, aux positions de HarfBuzz, puis
  compare les couvertures.

Une police du corpus absente de la machine est sautée, avec un message.

```sh
python3 -m venv text-venv
text-venv/bin/pip install -r tools/text-measure/requirements.txt
cmake --build build --target cutmachine
text-venv/bin/python -I tools/text-measure/measure.py --out mesure.json
text-venv/bin/python -I tools/text-measure/render.py --out pixels.json \
  --images pixels/
```

`--engine` désigne un autre exécutable que `build/cutmachine`, `--only` une
seule police du corpus. `--no-optical` laisse l'axe `opsz` d'une police
variable à sa valeur par défaut, au lieu du corps : de quoi voir ce que
Core Text fait de cet axe. `--images` écrit, par cas, le rendu du moteur, celui
de FreeType et leur différence multipliée par quatre, l'un sous l'autre.
