# Tables de casse (TX4)

`generate.py` écrit [`src/media/UnicodeCaseData.cc`](../../src/media/UnicodeCaseData.cc),
les tables avec lesquelles le mesureur de texte portable applique
`text-transform` sans Core Foundation (TEXTE-2026-12 TX4). Il ne fait pas
partie du build : le fichier généré est versionné, et on ne relance le script
qu'en changeant de version d'Unicode.

Le script lit deux fichiers de l'Unicode Character Database, qui ne sont pas
versionnés ici : `UnicodeData.txt` et `SpecialCasing.txt`, à prendre sous
`https://www.unicode.org/Public/<version>/ucd/`. La version est lue sur la
première ligne de `SpecialCasing.txt` et écrite dans la sortie
(`UnicodeCaseVersion()`). Les tables actuelles viennent de la 17.0.0.

```sh
python3 -I tools/unicode-case/generate.py UnicodeData.txt SpecialCasing.txt \
    > src/media/UnicodeCaseData.cc
```

Ce qu'il garde :

- les correspondances simples en majuscule, en minuscule et en titre, en
  intervalles de décalage constant (pas de 1, ou de 2 pour les paires
  alternées) ; le titre n'est écrit que là où il diffère de la majuscule ;
- les correspondances complètes sans condition de `SpecialCasing.txt`
  (« ß » → « SS », « ŉ » → « ʼN », « ﬁ » → « FI ») ;
- rien des règles qui dépendent d'une langue : Core Foundation, à qui le
  moteur ne donne pas de locale, ne les applique pas. Le sigma final, seule
  règle de contexte retenue, est décidé dans `UnicodeCase.cc`, comme Core
  Foundation le décide (mesuré, voir le commentaire de `IsFinalSigma`).

Le script s'arrête si deux intervalles se chevauchent. La licence des données
est la Unicode License V3, jointe dans
[`third_party/unicode/LICENSE`](../../third_party/unicode/LICENSE) et dans le
bundle.
