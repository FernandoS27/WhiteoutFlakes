#!/usr/bin/env python3
"""Eval 5, scripted (MCP_NEXT_PLAN.md G4): a ragdoll made right by tools alone.

Over stdio, on a COPY of the Two-Handed Footman (the user's working file is
never opened in place), as an agent would:
  - the Problems rows are read, each with its reason;
  - the chest becomes a box, the head a sphere, the sword a box welded to the
    hand that holds it;
  - the shins are refitted until each thigh outweighs its shin, and the head is
    made under 9% of the mass;
  - the plate takes a light armour material and the plume a hanging one;
  - the overlaps are parted and the arms' pivots put on their bones;
  - no error row remains;
  - the Test from rest holds within 2% of the height and is at rest by 10 s;
  - a loincloth cloth, pinned at its top, with colliders on the thighs;
  - Ragdoll now keyed in Death 1;
  - a physics render is saved, and the file reopened and scored (score.py).

    python scripts/mcp/eval_ragdoll.py --exe build/standalone/WhiteoutFlakes.exe \\
        --model C:/Projects/WhiteoutLib/Corpus/MDL/TwoHandFooty/two_handed_footy.wem
"""

import argparse
import base64
import os
import shutil
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "evals"))
import mcp_probe as probe  # noqa: E402
import score as scoring  # noqa: E402


def body_on(ok, bone):
    """The body on @p bone, from physics_query: its row, or None."""
    rows = ok("physics_query", {"what": "bodies", "bones": [bone]}, "physics_query bodies on " + bone).get("items", [])
    for row in rows:
        if row.get("bone") == bone:
            return row
    return None


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--exe", required=True)
    parser.add_argument("--model", required=True, help="the Footman .wem; a copy is opened, never this")
    parser.add_argument("--out", help="keep the files here (default: a temp folder)")
    parser.add_argument("--quiet", action="store_true")
    args = parser.parse_args()
    out = os.path.abspath(args.out or tempfile.mkdtemp(prefix="eval_ragdoll_"))
    os.makedirs(out, exist_ok=True)
    copy = os.path.join(out, "footman.wem")
    shutil.copyfile(args.model, copy)
    report = probe.Report(args.quiet)
    client = probe.StdioClient([args.exe, "--mcp-stdio", "--mcp-root", out])
    try:
        probe.handshake(client, report, False)
        ok = lambda name, arguments, what: probe.tool_ok(client, report, name, arguments, what)  # noqa: E731
        ok("doc_open", {"path": copy}, "doc_open the copy")
        problems = ok("physics_query", {"what": "problems"}, "physics_query problems").get("items", [])
        report.check(bool(problems) and all(p.get("text") for p in problems),
                     "%d Problems rows, each with its reason" % len(problems))
        rigs = ok("physics_query", {"what": "rigs"}, "physics_query rigs").get("items", [])
        report.check(len(rigs) >= 1, "the ragdoll is there")
        rig = rigs[0]["id"] if rigs else 0

        # The shapes the figure's parts want.
        chest = body_on(ok, "bone_chest")
        ok("physics_body", {"op": "shape_change", "body": chest["id"], "shape": 0, "kind": "box"}, "chest to a box")
        head = body_on(ok, "bone_head")
        ok("physics_body", {"op": "shape_change", "body": head["id"], "shape": 0, "kind": "sphere"}, "head to a sphere")
        sword = body_on(ok, "Wep01_L0_0_jnt")
        ok("physics_body", {"op": "shape_change", "body": sword["id"], "shape": 0, "kind": "box"}, "sword to a box")
        ok("physics_joint", {"op": "connect", "a": {"bone": "arm_L0_end_jnt"}, "b": {"body": sword["id"]},
                             "joint_kind": "weld"}, "the sword welded to the hand")

        # Masses: a thigh outweighs its shin, the head under 9%.
        for side in ("L", "R"):
            thigh, shin = "leg_%s0_0_jnt" % side, "leg_%s0_2_jnt" % side
            ok("physics_body", {"op": "refit", "bones": [shin]}, "refit " + shin)
            for _ in range(8):
                if body_on(ok, thigh)["mass"] > body_on(ok, shin)["mass"]:
                    break
                ok("physics_body", {"op": "scale", "bodies": [body_on(ok, shin)["id"]], "factor": 0.9},
                   "thin " + shin)
            report.check(body_on(ok, thigh)["mass"] > body_on(ok, shin)["mass"], "%s outweighs %s" % (thigh, shin))
        for _ in range(10):
            if body_on(ok, "bone_head")["mass_share"] < 0.09:
                break
            ok("physics_body", {"op": "scale", "bodies": [head["id"]], "factor": 0.93}, "a smaller head")
        report.check(body_on(ok, "bone_head")["mass_share"] < 0.09,
                     "the head is %.1f%% of the mass" % (100 * body_on(ok, "bone_head")["mass_share"]))

        # Materials: the plate a light armour, the plume a hanging one.
        presets = [m["name"] for m in ok("physics_query", {"what": "presets"}, "presets").get("materials", [])]
        plate = next((n for n in presets if n.replace(" ", "").lower() in ("lightarmor", "metallight")), None)
        hanging = next((n for n in presets if n.replace(" ", "").lower() in ("clothlight", "hair")), None)
        report.check(plate is not None and hanging is not None, "the presets name %s and %s" % (plate, hanging))
        torso = [body_on(ok, b)["id"] for b in ("spine_C0_0_jnt", "bone_chest")]
        ok("physics_body", {"op": "material", "bodies": torso, "material": plate}, "the plate " + str(plate))
        plume = [body_on(ok, "plume_C0_%d_jnt" % k)["id"] for k in (1, 2, 3)]
        ok("physics_body", {"op": "material", "bodies": plume, "material": hanging}, "the plume " + str(hanging))

        # What the Problems rows ask: the overlaps parted, the forearms'
        # pivots on their bones.
        ok("physics_rig", {"op": "clear_overlaps", "rigs": [rig]}, "clear overlaps")
        ok("physics_joint", {"op": "frame", "bones": ["arm_L0_2_jnt", "arm_R0_2_jnt"], "frame_op": "pivot_on_child"},
           "the forearms' pivots on their bones")
        rows = ok("physics_query", {"what": "problems"}, "physics_query problems after").get("items", [])
        errors = [r for r in rows if r.get("severity") == "error"]
        report.check(not errors, "no error row remains (%s)" % [r.get("text") for r in errors][:3])

        # The Test from rest.
        test = ok("physics_sim", {"op": "test", "start": "rest", "seconds": 12}, "physics_sim test")
        report.check(test.get("moved") is True and test.get("finite") is True, "the Test runs")
        report.check(test.get("worst_gap", 1) < 0.02, "the joints hold within 2%% (%.2f%%)" %
                     (100 * test.get("worst_gap", 1)))
        settled = test.get("settled_at")
        report.check(settled is not None and settled <= 10.0, "at rest by 10 s (%s)" % settled)

        # A loincloth cloth, pinned at its top, with colliders on the thighs.
        made = ok("physics_cloth", {"op": "make", "mesh": "footman_rig:body_geo",
                                    "where": {"bone_weight": {"bone": "loin_C0_0_jnt", "min": 0.5}}},
                  "a cloth of the loincloth")
        cloths = ok("physics_query", {"what": "cloths"}, "physics_query cloths").get("items", [])
        report.check(len(cloths) >= 1, "the cloth is there (made %s)" % made.get("made"))
        if cloths:
            ok("physics_cloth", {"op": "pins", "cloth": cloths[-1]["id"], "above": 0.85}, "pin the cloth's top")
        ok("physics_cloth", {"op": "collider_add", "bones": ["leg_L0_0_jnt", "leg_R0_0_jnt"]}, "colliders on the thighs")

        # Ragdoll now in Death 1.
        ok("physics_sim", {"op": "switch", "clip": "Death 1", "ms": 400, "verb": "on", "rigs": [rig]},
           "Ragdoll now in Death 1")
        spans = ok("physics_query", {"what": "spans", "clip": "Death 1", "ids": [rig]}, "spans in Death 1")
        keyed = [s for s in spans.get("items", []) if s.get("row") == "rig" and s.get("record") == rig]
        report.check(bool(keyed) and keyed[0].get("keyed") is True, "Death 1 keys the ragdoll's drop")

        reply, _ = probe.call(client, "render", {"views": ["front", "iso"], "shading": "physics", "size": 1536})
        images = [c for c in reply.get("result", {}).get("content", []) if c.get("type") == "image"]
        if report.check(len(images) == 1, "the physics render"):
            with open(os.path.join(out, "ragdoll.png"), "wb") as f:
                f.write(base64.b64decode(images[0]["data"]))
        ok("doc_save", {"path": os.path.join(out, "ragdoll.wem")}, "doc_save ragdoll.wem")
    except Exception as err:  # noqa: BLE001 - an eval reports, it does not crash
        report.check(False, "eval_ragdoll: %s" % err)
    client.close()
    passed, checks, failures = scoring.score("ragdoll", args.exe, out)
    report.check(passed, "score.py ragdoll: %d checks, %d failed" % (checks, failures))
    print("eval_ragdoll: %d checks, %d failed; files in %s" % (report.checks, report.failures, out))
    return 1 if report.failures else 0


if __name__ == "__main__":
    sys.exit(main())
