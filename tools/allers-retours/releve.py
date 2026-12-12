#!/usr/bin/env python3
"""Relevé des allers-retours d'un agent qui monte avec CUTMACHINE.

    python3 releve.py SESSION.jsonl [SESSION2.jsonl ...]
    python3 releve.py ~/.claude/projects/<projet>/        # toutes les sessions
    python3 releve.py SESSION.jsonl --json

Lit les transcripts de Claude Code (une ligne JSON par enregistrement ; les
sous-agents sous `<session>/subagents/*.jsonl` sont lus avec leur session)
et compte ce que coûte un montage en *tours de modèle*, pas en tokens :
AX3 a fait baisser d'un tiers le contexte relu sans bouger le temps hors
export (AX-2026-09, 28,9 / 27,8 / 28,1 min). Le temps suit le nombre de
tours et ce que le modèle écrit à chacun.

Un tour est une réponse du modèle (un `message.id`), avec tous les appels
d'outils qu'elle lance en parallèle. Son temps de modèle va du dernier
résultat d'outil qui le précède à sa dernière ligne ; le temps d'outil, de
l'appel à son résultat.

Les motifs relevés, chacun avec les tours qu'un outil composé ou une
consigne supprimerait :

- `toolsearch` : un tour qui ne fait que charger des outils différés ;
  un seul `select:a,b,c` par phase suffit.
- `plan_en_deux` : `apply_edit_plan` seul dans son tour, juste après le
  `prepare_edit_plan` qui l'a rendu.
- `marqueur_par_marqueur` : un tour d'`add_marker` seuls.
- `attente_tache` : un tour de `get_task` seuls.
- `repetition_en_serie` : le même outil, seul dans son tour, sur des tours
  consécutifs ; un lot (`clip_ids`, `pairs`, `media_ids`) ou des appels
  parallèles en feraient un tour.
- `relais` : un appel dont chaque identifiant vient du résultat du tour
  d'avant. Ce n'est pas une perte en soi (le modèle peut avoir choisi) ;
  la table `relais_par_paire` dit quelles paires A → B reviennent le plus,
  donc quel outil composé chercher.
- `hors_moteur` : `Bash`, `Read`, `Grep`, `Glob` pendant un montage.

Lecture seule ; Python 3, bibliothèque standard.
"""
from __future__ import annotations

import argparse
import json
import re
import statistics
import sys
from collections import Counter, defaultdict
from datetime import datetime
from pathlib import Path

MCP_PREFIX = "mcp__cutmachine__"
HORS_MOTEUR = {"Bash", "Read", "Grep", "Glob"}
ID_LIKE = re.compile(r"^[0-9A-Za-z_\-:.]{8,}$")


def court(nom: str) -> str:
    return nom[len(MCP_PREFIX):] if nom.startswith(MCP_PREFIX) else nom


def instant(texte: str | None) -> float | None:
    if not texte:
        return None
    return datetime.fromisoformat(texte.replace("Z", "+00:00")).timestamp()


def feuilles(valeur):
    """Les chaînes qui ressemblent à un identifiant, à toute profondeur."""
    if isinstance(valeur, str):
        if ID_LIKE.match(valeur) and not valeur.isdigit():
            yield valeur
    elif isinstance(valeur, dict):
        for v in valeur.values():
            yield from feuilles(v)
    elif isinstance(valeur, list):
        for v in valeur:
            yield from feuilles(v)


def texte_resultat(contenu) -> str:
    if isinstance(contenu, str):
        return contenu
    if isinstance(contenu, list):
        return "\n".join(c.get("text", "") for c in contenu
                         if isinstance(c, dict))
    return ""


def fichiers(chemins):
    for brut in chemins:
        p = Path(brut).expanduser()
        if p.is_dir():
            for f in sorted(p.glob("*.jsonl")):
                yield f
                yield from sorted((p / f.stem / "subagents").glob("*.jsonl"))
            # Une copie du bench range les sous-agents à côté de la session.
            yield from sorted((p / "subagents").glob("*.jsonl"))
        else:
            yield p
            yield from sorted((p.parent / p.stem / "subagents").glob("*.jsonl"))


def tours_de(chemin: Path):
    """Les tours d'un transcript, dans l'ordre, avec leurs appels."""
    tours: list[dict] = []
    par_id: dict[str, dict] = {}
    appels: dict[str, dict] = {}
    dernier_resultat = None
    with open(chemin, encoding="utf-8") as f:
        for ligne in f:
            try:
                d = json.loads(ligne)
            except json.JSONDecodeError:
                continue
            t = d.get("type")
            m = d.get("message") or {}
            quand = instant(d.get("timestamp"))
            if t == "assistant" and m.get("id"):
                tour = par_id.get(m["id"])
                if tour is None:
                    tour = {"appels": [], "debut": dernier_resultat,
                            "fin": quand, "fichier": chemin.name}
                    par_id[m["id"]] = tour
                    tours.append(tour)
                if quand:
                    tour["fin"] = quand
                for c in m.get("content") or []:
                    if isinstance(c, dict) and c.get("type") == "tool_use":
                        a = {"id": c.get("id"), "outil": court(c.get("name", "")),
                             "entree": c.get("input") or {}, "appel": quand,
                             "resultat": "", "retour": None, "erreur": False}
                        tour["appels"].append(a)
                        appels[a["id"]] = a
            elif t == "user":
                contenu = m.get("content")
                if not isinstance(contenu, list):
                    continue
                for c in contenu:
                    if isinstance(c, dict) and c.get("type") == "tool_result":
                        a = appels.get(c.get("tool_use_id"))
                        if a is not None:
                            a["resultat"] = texte_resultat(c.get("content"))
                            a["retour"] = quand
                            a["erreur"] = bool(c.get("is_error"))
                        dernier_resultat = quand
    return [t for t in tours if t["appels"]]


def seul(tour, outils) -> bool:
    return all(a["outil"] in outils for a in tour["appels"])


def releve(tours):
    motifs = defaultdict(int)
    paires = Counter()
    par_outil = Counter()
    temps_modele, temps_outils = [], 0.0

    for i, tour in enumerate(tours):
        precedent = tours[i - 1] if i else None
        if tour["debut"] and tour["fin"] and tour["fin"] >= tour["debut"]:
            temps_modele.append(tour["fin"] - tour["debut"])
        for a in tour["appels"]:
            par_outil[a["outil"]] += 1
            if a["appel"] and a["retour"]:
                temps_outils += max(0.0, a["retour"] - a["appel"])
            if a["outil"] in HORS_MOTEUR:
                motifs["hors_moteur"] += 1

        if seul(tour, {"ToolSearch"}):
            motifs["toolsearch"] += 1
        if seul(tour, {"get_task"}):
            motifs["attente_tache"] += 1
        if seul(tour, {"add_marker"}):
            motifs["marqueur_par_marqueur"] += 1
        if (seul(tour, {"apply_edit_plan"}) and precedent
                and any(a["outil"] == "prepare_edit_plan"
                        for a in precedent["appels"])):
            motifs["plan_en_deux"] += 1
        if (precedent and len(tour["appels"]) == 1
                and len(precedent["appels"]) == 1
                and tour["appels"][0]["outil"] == precedent["appels"][0]["outil"]
                and tour["appels"][0]["outil"] not in
                {"get_task", "ToolSearch", "add_marker", "Write", "Edit"}
                | HORS_MOTEUR):
            motifs["repetition_en_serie"] += 1

        if precedent:
            for a in tour["appels"]:
                ids = set(feuilles(a["entree"]))
                if not ids:
                    continue
                sources = {p["outil"] for p in precedent["appels"]
                           for v in ids if v in p["resultat"]}
                portes = {v for v in ids
                          if any(v in p["resultat"] for p in precedent["appels"])}
                if portes == ids:
                    motifs["relais"] += 1
                    for s in sources:
                        paires[f"{s} → {a['outil']}"] += 1

    mediane = statistics.median(temps_modele) if temps_modele else 0.0
    economisables = sum(motifs[k] for k in (
        "toolsearch", "plan_en_deux", "marqueur_par_marqueur",
        "attente_tache", "repetition_en_serie"))
    return {
        "tours": len(tours),
        "appels": sum(len(t["appels"]) for t in tours),
        "appels_par_tour": round(sum(len(t["appels"]) for t in tours)
                                 / max(1, len(tours)), 2),
        "erreurs": sum(a["erreur"] for t in tours for a in t["appels"]),
        "temps_modele_min": round(sum(temps_modele) / 60, 1),
        "temps_outils_min": round(temps_outils / 60, 1),
        "temps_modele_median_par_tour_s": round(mediane, 1),
        "motifs": dict(motifs),
        "tours_economisables": economisables,
        "minutes_economisables_estimees": round(economisables * mediane / 60, 1),
        "relais_par_paire": paires.most_common(15),
        "par_outil": par_outil.most_common(25),
    }


def markdown(nom, r) -> str:
    lignes = [f"## {nom}", "",
              f"{r['tours']} tours, {r['appels']} appels "
              f"({r['appels_par_tour']} par tour), {r['erreurs']} en erreur.",
              f"Modèle : {r['temps_modele_min']} min "
              f"(médiane {r['temps_modele_median_par_tour_s']} s par tour) ; "
              f"outils : {r['temps_outils_min']} min.", "",
              "| Motif | Tours ou appels |", "|---|---:|"]
    for k, v in sorted(r["motifs"].items(), key=lambda kv: -kv[1]):
        lignes.append(f"| `{k}` | {v} |")
    lignes += ["",
               f"**Tours supprimables** (hors relais) : {r['tours_economisables']}, "
               f"soit environ {r['minutes_economisables_estimees']} min de modèle.",
               "", "| Relais A → B | Appels |", "|---|---:|"]
    lignes += [f"| {p} | {n} |" for p, n in r["relais_par_paire"]]
    lignes += ["", "| Outil | Appels |", "|---|---:|"]
    lignes += [f"| `{o}` | {n} |" for o, n in r["par_outil"]]
    return "\n".join(lignes) + "\n"


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("chemins", nargs="+")
    ap.add_argument("--json", action="store_true")
    args = ap.parse_args(argv)

    tous = []
    rapports = {}
    for f in fichiers(args.chemins):
        if not f.exists():
            print(f"absent : {f}", file=sys.stderr)
            continue
        tours = tours_de(f)
        tous.extend(tours)
        rapports[str(f)] = releve(tours)
    if len(rapports) > 1:
        rapports["total"] = releve(tous)
    if args.json:
        json.dump(rapports, sys.stdout, ensure_ascii=False, indent=2)
        print()
    else:
        for nom, r in rapports.items():
            print(markdown(nom, r))
    return 0 if rapports else 1


if __name__ == "__main__":
    sys.exit(main())
