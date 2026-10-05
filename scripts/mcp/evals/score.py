#!/usr/bin/env python3
"""The numbers an agent's eval run is scored by (MCP_SERVER_PLAN.md E).

Each task's file is reopened in a fresh hidden instance over stdio and read
back with the same tools and the same thresholds the scripted evals use:
never a judge looking at pictures.

    python scripts/mcp/evals/score.py --task crate --exe build/standalone/WhiteoutFlakes.exe --out <run folder>
"""

import argparse
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
import mcp_probe as probe  # noqa: E402

TASKS = ("crate", "rig", "walk", "retexture", "ragdoll")
FILES = {"crate": "crate.mdx", "rig": "rigged.wem", "walk": "walk.wem", "retexture": "retex.mdx",
         "ragdoll": "ragdoll.wem"}


def rows(structured):
    return structured.get("meshes", [])


def score_crate(ok, report, out):
    meshes = rows(ok("mesh_info", {}, "mesh_info"))
    report.check(bool(meshes) and all(m.get("open_edges") == 0 for m in meshes), "every mesh is closed")
    faces = sum(m.get("faces", 0) for m in meshes)
    # Twelve edges of at least two strips each, beside the six sides.
    report.check(faces >= 6 + 24, "the edges are bevelled (%d faces)" % faces)
    lows = [m.get("bounds", {}).get("min", [0, 0, 0])[2] for m in meshes]
    highs = [m.get("bounds", {}).get("max", [0, 0, 0])[2] for m in meshes]
    height = (max(highs) - min(lows)) if meshes else 0
    report.check(70 <= height <= 90 and abs(min(lows)) < 2, "about 80 tall, on the ground (%.1f)" % height)
    checked = ok("validate", {"domains": ["mesh", "uv", "export:wc3"]}, "validate mesh, uv, export:wc3")
    report.check(checked.get("ok") is True, "validate is clean")
    report.check(checked.get("domains", {}).get("uv", {}).get("problems") == 0, "no UV problems")
    textures = ok("scene_query", {"kind": "textures"}, "scene_query textures").get("items", [])
    on_disk = [t for t in textures if os.path.isfile(os.path.join(out, *t.get("path", "").replace("\\", "/").split("/")))]
    report.check(bool(on_disk), "a texture written beside the model (%s)" % [t.get("path") for t in textures])


def score_rig(ok, report, out):
    checked = ok("validate", {"domains": ["rig", "skin"]}, "validate rig, skin")
    report.check(checked.get("ok") is True, "validate rig and skin are clean")
    nodes = ok("scene_query", {"kind": "nodes", "fields": ["handle", "rig"], "limit": 1000}, "scene_query nodes")
    roles = [(n.get("rig") or {}) for n in nodes.get("items", [])]
    labelled = [r for r in roles if r.get("role")]
    report.check(len(labelled) >= 12, "a labelled skeleton (%d labelled nodes)" % len(labelled))
    meshes = rows(ok("mesh_info", {}, "mesh_info"))
    unweighted = sum(m.get("skin", {}).get("unweighted", 0) for m in meshes)
    bones = max((len(m.get("skin", {}).get("bones", [])) for m in meshes), default=0)
    report.check(unweighted == 0 and bones >= 8, "every vertex weighted, over %d bones" % bones)


def left_foot(ok):
    nodes = ok("scene_query", {"kind": "nodes", "fields": ["handle", "rig"], "limit": 1000}, "scene_query nodes")
    for node in nodes.get("items", []):
        rig = node.get("rig") or {}
        if (rig.get("role", "").lower() == "end" and rig.get("side", "").lower() == "left"
                and rig.get("limb", "").lower() == "leg"):
            return node.get("handle")
    return None


def score_walk(ok, report, out):
    clips = ok("scene_query", {"kind": "clips", "fields": ["handle", "name", "duration_ms", "looping"]},
               "scene_query clips").get("items", [])
    walk = next((c for c in clips if c.get("name", "").lower().startswith("walk")), None)
    report.check(walk is not None and walk.get("looping") is True and abs(walk.get("duration_ms", 0) - 1000) <= 50,
                 "a looping Walk of 1000 ms (%s)" % walk)
    foot = left_foot(ok)
    report.check(foot is not None, "the left foot is labelled (%s)" % foot)
    if walk is None or foot is None:
        return
    query = ok("pose_query", {"clip": walk.get("handle"), "frames": 2, "nodes": [foot], "loop_seam": True,
                              "foot_slide": {"node": foot, "from_ms": 100, "to_ms": 400, "height": 3}},
               "pose_query")
    slide = query.get("foot_slide", {})
    # 1% of the figure's height, as eval_walk.py takes it.
    report.check(slide.get("slide", 99) < 1.0 and slide.get("planted_frames", 0) >= 5,
                 "the planted foot slides %.3f over %s frames" % (slide.get("slide", -1), slide.get("planted_frames")))
    seam = query.get("loop_seam", {})
    report.check(seam.get("degrees", 99) < 1.0, "the loop seam is %.3f deg" % seam.get("degrees", -1))
    report.check(ok("validate", {"domains": ["anim"]}, "validate anim").get("ok") is True, "validate anim is clean")


def score_retexture(ok, report, out):
    textures = ok("scene_query", {"kind": "textures"}, "scene_query textures").get("items", [])
    paths = [t.get("path", "").lower().replace("/", "\\") for t in textures]
    report.check(any("footman" in os.path.basename(p) for p in paths), "the footman's texture is on it: %s" % paths)
    made = [p for p in paths if "footman" not in os.path.basename(p)]
    report.check(any(os.path.isfile(os.path.join(out, *p.split("\\"))) for p in made),
                 "a texture of its own written beside the model")
    meshes = rows(ok("mesh_info", {}, "mesh_info"))
    worn = {s.get("material") for m in meshes for s in m.get("sections", []) if s.get("material")}
    report.check(len(meshes) >= 2 and len(worn) >= 2, "two meshes in two materials (%s)" % sorted(worn))
    report.check(ok("validate", {"domains": ["export:wc3"]}, "validate export:wc3").get("ok") is True,
                 "the .mdx export writes")


def score_ragdoll(ok, report, out):
    bodies = {b.get("bone"): b for b in ok("physics_query", {"what": "bodies"}, "physics_query bodies").get("items", [])}
    kinds = lambda bone: [s.get("kind") for s in bodies.get(bone, {}).get("shapes", [])]  # noqa: E731
    report.check(kinds("bone_chest")[:1] in (["box"], ["convexHull"]), "the chest is a box or a hull")
    report.check(kinds("bone_head")[:1] in (["sphere"], ["convexHull"]), "the head is a sphere or a hull")
    report.check(kinds("Wep01_L0_0_jnt")[:1] == ["box"], "the sword is a box")
    joints = ok("physics_query", {"what": "joints", "bones": ["Wep01_L0_0_jnt"]}, "the sword's joint").get("items", [])
    report.check(any(j.get("kind") == "weld" for j in joints), "the sword is welded")
    mass = lambda bone: bodies.get(bone, {}).get("mass", 0)  # noqa: E731
    for side in ("L", "R"):
        report.check(mass("leg_%s0_0_jnt" % side) > mass("leg_%s0_2_jnt" % side), "thigh %s outweighs its shin" % side)
    report.check(bodies.get("bone_head", {}).get("mass_share", 1) < 0.09, "the head is under 9% of the mass")
    plate = (bodies.get("bone_chest", {}).get("material_preset") or "").replace(" ", "").lower()
    report.check(plate in ("lightarmor", "metallight"), "the plate is a light armour (%s)" % plate)
    plume = (bodies.get("plume_C0_1_jnt", {}).get("material_preset") or "").replace(" ", "").lower()
    report.check(plume in ("clothlight", "hair"), "the plume hangs (%s)" % plume)
    rows = ok("physics_query", {"what": "problems"}, "physics_query problems").get("items", [])
    report.check(not [r for r in rows if r.get("severity") == "error"], "no error row")
    cloths = ok("physics_query", {"what": "cloths"}, "physics_query cloths").get("items", [])
    report.check(bool(cloths), "a cloth")
    colliders = ok("physics_query", {"what": "colliders"}, "physics_query colliders").get("items", [])
    report.check(sum(1 for c in colliders if c.get("bone") in ("leg_L0_0_jnt", "leg_R0_0_jnt")) >= 2,
                 "colliders on both thighs")
    rigs = ok("physics_query", {"what": "rigs"}, "physics_query rigs").get("items", [])
    rig = rigs[0]["id"] if rigs else 0
    spans = ok("physics_query", {"what": "spans", "clip": "Death 1", "ids": [rig]}, "spans in Death 1").get("items", [])
    report.check(any(s.get("row") == "rig" and s.get("keyed") for s in spans), "Death 1 keys the ragdoll's drop")


SCORERS = {"crate": score_crate, "rig": score_rig, "walk": score_walk, "retexture": score_retexture,
           "ragdoll": score_ragdoll}


def score(task, exe, out, quiet=True):
    """(passed, checks, failures) for one run's folder."""
    report = probe.Report(quiet)
    path = os.path.join(out, FILES[task])
    if not report.check(os.path.isfile(path), "%s was saved" % FILES[task]):
        return False, report.checks, report.failures
    client = probe.StdioClient([exe, "--mcp-stdio"])
    try:
        probe.handshake(client, report, False)
        ok = lambda name, arguments, what: probe.tool_ok(client, report, name, arguments, what)  # noqa: E731
        ok("doc_open", {"path": path}, "doc_open " + FILES[task])
        SCORERS[task](ok, report, out)
    except Exception as err:  # noqa: BLE001 - a scorer reports, it does not crash
        report.check(False, "scoring: %s" % err)
    client.close()
    return report.failures == 0, report.checks, report.failures


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--task", choices=TASKS, required=True)
    parser.add_argument("--exe", required=True)
    parser.add_argument("--out", required=True)
    parser.add_argument("--quiet", action="store_true")
    args = parser.parse_args()
    passed, checks, failures = score(args.task, os.path.abspath(args.exe), os.path.abspath(args.out), args.quiet)
    print("%s: %d checks, %d failed" % (args.task, checks, failures))
    return 0 if passed else 1


if __name__ == "__main__":
    sys.exit(main())
