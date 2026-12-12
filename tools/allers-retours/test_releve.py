#!/usr/bin/env python3
"""Un transcript fabriqué, au format de Claude Code, dont chaque motif est connu."""
import json
import tempfile
import unittest
from pathlib import Path

import releve

P = releve.MCP_PREFIX


class Session:
    def __init__(self):
        self.lignes, self.t, self.n = [], 0, 0

    def _ts(self, pas):
        self.t += pas
        return f"2026-12-01T10:{self.t // 60:02d}:{self.t % 60:02d}.000Z"

    def tour(self, appels, modele=10, outil=2):
        """`appels` : [(nom, entrée, résultat)] lancés en parallèle."""
        self.n += 1
        mid = f"msg_{self.n}"
        ts = self._ts(modele)
        ids = []
        for k, (nom, entree, _) in enumerate(appels):
            uid = f"tu_{self.n}_{k}"
            ids.append(uid)
            self.lignes.append({"type": "assistant", "timestamp": ts, "message": {
                "id": mid, "content": [{"type": "tool_use", "id": uid,
                                        "name": nom, "input": entree}]}})
        ts = self._ts(outil)
        for uid, (_, _, res) in zip(ids, appels):
            self.lignes.append({"type": "user", "timestamp": ts, "message": {
                "content": [{"type": "tool_result", "tool_use_id": uid,
                             "content": [{"type": "text", "text": res}]}]}})

    def ecrire(self, dossier):
        f = Path(dossier) / "s.jsonl"
        f.write_text("\n".join(json.dumps(l) for l in self.lignes) + "\n")
        return f


class Releve(unittest.TestCase):
    def test_motifs(self):
        s = Session()
        s.tour([("ToolSearch", {"query": "select:x"}, "ok")])
        s.tour([("ToolSearch", {"query": "select:y"}, "ok")])
        s.tour([(P + "transcribe_media", {"media_ids": ["MEDIA0001"]},
                 '{"task_id":"TASK00001"}')])
        s.tour([(P + "get_task", {"task_id": "TASK00001"}, "running")])
        s.tour([(P + "get_task", {"task_id": "TASK00001"}, "done")])
        s.tour([(P + "prepare_edit_plan", {"label": "a"},
                 '{"plan_id":"PLAN00001"}')])
        s.tour([(P + "apply_edit_plan", {"plan_id": "PLAN00001"}, "ok")])
        s.tour([(P + "review_cuts", {}, '{"listen":["POS00001","POS00002"]}')])
        s.tour([(P + "add_marker", {"position": "POS00001"}, "ok"),
                (P + "add_marker", {"position": "POS00002"}, "ok")])
        s.tour([(P + "clean_disfluencies", {"clip_id": "CLIP0001"}, "ok")])
        s.tour([(P + "clean_disfluencies", {"clip_id": "CLIP0002"}, "ok")])
        s.tour([("Bash", {"command": "ffprobe out.mp4"}, "ok")])
        with tempfile.TemporaryDirectory() as d:
            r = releve.releve(releve.tours_de(s.ecrire(d)))
        m = r["motifs"]
        self.assertEqual(r["tours"], 12)
        self.assertEqual(r["appels"], 13)
        self.assertEqual(m["toolsearch"], 2)
        self.assertEqual(m["attente_tache"], 2)
        self.assertEqual(m["plan_en_deux"], 1)
        self.assertEqual(m["marqueur_par_marqueur"], 1)
        self.assertEqual(m["repetition_en_serie"], 1)
        self.assertEqual(m["hors_moteur"], 1)
        # get_task ← transcribe_media, apply ← prepare, deux add_marker ←
        # review_cuts. Le second get_task reprend un identifiant vu deux
        # tours plus tôt : pas un relais du tour d'avant.
        self.assertEqual(m["relais"], 4)
        self.assertIn(("review_cuts → add_marker", 2), r["relais_par_paire"])
        self.assertEqual(r["tours_economisables"], 7)
        self.assertEqual(r["temps_modele_median_par_tour_s"], 10.0)
        self.assertEqual(r["minutes_economisables_estimees"], round(70 / 60, 1))


if __name__ == "__main__":
    unittest.main()
