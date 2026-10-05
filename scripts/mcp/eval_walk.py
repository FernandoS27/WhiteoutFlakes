#!/usr/bin/env python3
"""Eval 3, scripted (MCP_SERVER_PLAN.md G-M4 item 4).

Over stdio, as an agent would: a figure built and rigged as eval 2 leaves
it, then a one-second Walk keyed from one leg's swing -- mirrored onto the
other leg, offset half a cycle, made seamless -- with the left foot planted
through its stance by ik_reach. Checks:
  - pose_query: the planted foot slides less than 0.5 units;
  - the loop seam is under a degree;
  - validate {anim} is clean;
  - the filmstrip renders.

With --script the Walk, from the clip to the pose_query, is one script_run
(MCP_NEXT_PLAN.md G-L7), and both runs print that part's calls and bytes.

    python scripts/mcp/eval_walk.py --exe build/standalone/WhiteoutFlakes.exe [--script]
"""

import argparse
import base64
import json
import os
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "evals"))
import mcp_probe as probe  # noqa: E402
import score as scoring  # noqa: E402

# The Walk as one script: the same calls, run by the editor in one undo step.
WALK_SCRIPT = """
local thigh, shin = args.thigh, args.shin
cmd.clip_add{name = "Walk", duration_ms = 1000, looping = true}
for _, k in ipairs(args.keys) do
  cmd.pose_key{clip = "Walk", ms = k[1], bones = {[thigh] = {rotate = {0, k[2], 0}}, [shin] = {rotate = {0, k[3], 0}}}}
  cmd.clip_mirror_pose{clip = "Walk", ms = k[1], nodes = {thigh, shin}}
end
cmd.clip_offset_half{clip = "Walk", side = "right"}
local reach = cmd.ik_reach{clip = "Walk", ["end"] = "bone_leg_left", plant = {from_ms = 100, to_ms = 400}}
cmd.clip_seamless{clip = "Walk", blend_ms = 100}
local q = cmd.pose_query{clip = "Walk", frames = 5, nodes = {"bone_leg_left", "bone_leg_right"},
                         foot_slide = {node = "bone_leg_left", from_ms = 100, to_ms = 400, height = 3},
                         loop_seam = true}
return {miss = reach.miss, foot_slide = q.foot_slide, loop_seam = q.loop_seam}
"""


class Meter:
    """Counts the calls and the bytes each way of one part of the run."""

    def __init__(self, client):
        self.calls = 0
        self.sent = 0
        self.received = 0
        self._call = probe.call
        meter = self

        def counted(c, name, arguments, *rest, **kw):
            reply = meter._call(c, name, arguments, *rest, **kw)
            meter.calls += 1
            meter.sent += len(json.dumps({"name": name, "arguments": arguments}))
            meter.received += len(json.dumps(reply[0]))
            return reply

        probe.call = counted

    def stop(self):
        probe.call = self._call


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--exe", required=True)
    parser.add_argument("--out", help="keep the renders here (default: a temp folder)")
    parser.add_argument("--quiet", action="store_true")
    parser.add_argument("--script", action="store_true", help="the Walk as one script_run")
    args = parser.parse_args()
    out = os.path.abspath(args.out or tempfile.mkdtemp(prefix="eval_walk_"))
    os.makedirs(out, exist_ok=True)
    report = probe.Report(args.quiet)
    client = probe.StdioClient([args.exe, "--mcp-stdio", "--mcp-root", out])
    try:
        probe.handshake(client, report, False)
        ok = lambda name, arguments, what: probe.tool_ok(client, report, name, arguments, what)  # noqa: E731
        ok("doc_new", {"name": "Walker", "profile": "wc3_reforged"}, "doc_new")
        ok("mesh_create", {"primitive": "box", "size": [10, 14, 18], "at": [0, 0, 72], "name": "Torso"}, "torso")
        for side, y in (("L", 9), ("R", -9)):
            ok("mesh_create", {"primitive": "cylinder", "size": [5, 5, 26], "sides": 8, "at": [0, y, 27],
                               "name": "Leg" + side}, "leg " + side)
            ok("mesh_op", {"op": "subdivide", "mesh": "Leg" + side, "scheme": "linear", "levels": 2}, "cut leg")
        ok("rig_build", {"template": "biped", "attachments": False, "landmarks": {
            "hip": [0, 9, 52], "knee": [1, 9, 27], "ankle": [0, 9, 3], "toe": [7, 9, 1],
            "pelvis": [0, 0, 56], "chest": [0, 0, 78]}}, "rig_build")
        probe.call(client, "skin_auto", {"mode": "heat"})
        # One leg's swing: forward at 0, back at 500, forward again at 1000;
        # the knee bends as the leg passes.
        thigh, shin = "L_leg_01_bind_jnt", "L_leg_02_bind_jnt"
        keys = ((0, -25, 0), (250, 0, 35), (500, 25, 5), (750, 0, 10), (1000, -25, 0))
        meter = Meter(client)
        if args.script:
            ran = ok("script_run", {"code": WALK_SCRIPT, "label": "walk", "timeout_ms": 20000,
                                    "args": {"thigh": thigh, "shin": shin, "keys": [list(k) for k in keys]}},
                     "script_run the Walk")
            result = ran.get("result", {})
            report.check(ran.get("undo_label") == "MCP: script walk",
                         "the Walk is one undo step (%s, %s edits)" % (ran.get("undo_label"), ran.get("steps")))
            reach = {"miss": result.get("miss", 99)}
            query = {"foot_slide": result.get("foot_slide", {}), "loop_seam": result.get("loop_seam", {})}
        else:
            ok("clip_edit", {"op": "add", "name": "Walk", "duration_ms": 1000, "looping": True}, "clip Walk")
            for ms, swing, bend in keys:
                ok("pose_key", {"clip": "Walk", "ms": ms, "bones": {thigh: {"rotate": [0, swing, 0]},
                                                                     shin: {"rotate": [0, bend, 0]}}},
                   "pose_key %d ms" % ms)
                ok("clip_edit", {"op": "mirror_pose", "clip": "Walk", "ms": ms, "nodes": [thigh, shin]},
                   "mirror_pose %d ms" % ms)
            ok("clip_edit", {"op": "offset_half", "clip": "Walk", "side": "right"}, "offset_half right")
            # The left foot through its stance, held where it touched down.
            reach = ok("ik_reach", {"clip": "Walk", "end": "bone_leg_left",
                                    "plant": {"from_ms": 100, "to_ms": 400}}, "ik_reach plant left foot")
            ok("clip_edit", {"op": "seamless", "clip": "Walk", "blend_ms": 100}, "seamless")
            query = ok("pose_query", {"clip": "Walk", "frames": 5, "nodes": ["bone_leg_left", "bone_leg_right"],
                                      "foot_slide": {"node": "bone_leg_left", "from_ms": 100, "to_ms": 400,
                                                     "height": 3},
                                      "loop_seam": True}, "pose_query")
        meter.stop()
        print("the Walk: %d call(s), %d bytes sent, %d received (~%d tokens)" %
              (meter.calls, meter.sent, meter.received, (meter.sent + meter.received) // 4))
        # 1% of the figure's height: the stance's last frames ask the leg to
        # reach a little further than it is long.
        report.check(reach.get("miss", 99) < 1.0, "the plant holds within 1.0 (%s)" % reach.get("miss"))
        slide = query.get("foot_slide", {})
        report.check(slide.get("slide", 99) < 0.5 and slide.get("planted_frames", 0) >= 5,
                     "the planted foot slides %.3f over %s frames" % (slide.get("slide", -1),
                                                                     slide.get("planted_frames")))
        seam = query.get("loop_seam", {})
        report.check(seam.get("degrees", 99) < 1.0, "the loop seam is %.3f deg" % seam.get("degrees", -1))
        checked = ok("validate", {"domains": ["anim"]}, "validate anim")
        report.check(checked.get("ok") is True, "validate anim is clean")
        reply, _ = probe.call(client, "render", {"views": ["left"], "clip": "Walk", "frames": 8, "bones": True,
                                                 "shading": "clay", "size": 1536})
        images = [c for c in reply.get("result", {}).get("content", []) if c.get("type") == "image"]
        if report.check(len(images) == 1, "the filmstrip renders"):
            with open(os.path.join(out, "walk.png"), "wb") as f:
                f.write(base64.b64decode(images[0]["data"]))
        ok("doc_save", {"path": os.path.join(out, "walk.wem")}, "doc_save walk.wem")
    except Exception as err:  # noqa: BLE001 - an eval reports, it does not crash
        report.check(False, "eval_walk: %s" % err)
    client.close()
    passed, checks, failures = scoring.score("walk", args.exe, out)
    report.check(passed, "score.py walk: %d checks, %d failed" % (checks, failures))
    print("eval_walk: %d checks, %d failed; files in %s" % (report.checks, report.failures, out))
    return 1 if report.failures else 0


if __name__ == "__main__":
    sys.exit(main())
