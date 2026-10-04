#!/usr/bin/env python3
"""Eval 2, scripted (MCP_SERVER_PLAN.md G-M3 item 4).

Over stdio, as an agent would:
  1. the HD footman opened, exported as OBJ (geometry only), and that file
     reopened: a mesh with no bones and no weights;
  2. rig_build biped, every landmark measured from the bounds;
  3. skin_auto heat, as a job;
  4. validate {skin, rig} comes back clean;
  5. a pose sheet and a weight view render on the agent's copy, and the
     user's playback reads the same before and after (G-M3 item 3).

    python scripts/mcp/eval_rig.py --exe build/standalone/WhiteoutFlakes.exe \
        --model C:/Projects/WhiteoutLib/Corpus/hero_footman.mdx
"""

import argparse
import base64
import os
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "evals"))
import mcp_probe as probe  # noqa: E402
import score as scoring  # noqa: E402


def save_image(reply, path):
    for c in reply.get("result", {}).get("content", []):
        if c.get("type") == "image":
            with open(path, "wb") as f:
                f.write(base64.b64decode(c["data"]))
            return True
    return False


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--exe", required=True)
    parser.add_argument("--model", required=True, help="a Warcraft III model to strip to geometry")
    parser.add_argument("--out", help="keep the files and renders here (default: a temp folder)")
    parser.add_argument("--quiet", action="store_true")
    args = parser.parse_args()
    out = os.path.abspath(args.out or tempfile.mkdtemp(prefix="eval_rig_"))
    os.makedirs(out, exist_ok=True)
    report = probe.Report(args.quiet)
    client = probe.StdioClient([args.exe, "--mcp-stdio", "--mcp-root", out])
    try:
        probe.handshake(client, report, False)
        ok = lambda name, arguments, what: probe.tool_ok(client, report, name, arguments, what)  # noqa: E731
        ok("doc_open", {"path": args.model}, "doc_open the model")
        obj = os.path.join(out, "stripped.obj")
        ok("doc_save", {"path": obj, "textures": False}, "doc_save as OBJ")
        ok("doc_open", {"path": obj}, "doc_open the OBJ")
        status = ok("editor_status", {}, "editor_status")
        nodes = status.get("active", {}).get("document", {}).get("nodes", -1)
        report.check(nodes <= 1, "the OBJ has no skeleton (%s nodes)" % nodes)
        built = ok("rig_build", {"template": "biped"}, "rig_build biped from the bounds")
        report.check(built.get("differ") == [], "detection reads every bone as meant: %s" % built.get("differ"))
        reply, notes = probe.call(client, "skin_auto", {"mode": "heat"}, progress=True)
        result = reply.get("result", {})
        report.check("result" in reply and not result.get("isError"),
                     "skin_auto heat: " + " ".join(c.get("text", "") for c in result.get("content", []))[:200])
        checked = ok("validate", {"domains": ["skin", "rig"]}, "validate skin, rig")
        domains = checked.get("domains", {})
        report.check(checked.get("ok") is True, "validate is clean")
        skin = domains.get("skin", {})
        report.check(skin.get("counts", {}).get("Unskinned") == 0, "no unskinned vertex")
        report.check(skin.get("counts", {}).get("Unnormalised") == 0, "no unnormalised vertex")
        report.check(skin.get("counts", {}).get("CrossSideLeak") == 0,
                     "no cross-side leak (%s)" % skin.get("counts", {}).get("CrossSideLeak"))

        before = ok("editor_status", {}, "playback before").get("active", {}).get("playback")
        reply, _ = probe.call(client, "render", {"views": ["front"], "pose_sheet": True, "bones": True,
                                                 "shading": "clay", "size": 1536})
        report.check(save_image(reply, os.path.join(out, "pose_sheet.png")), "the pose sheet renders")
        reply, _ = probe.call(client, "render", {"views": ["front", "left"], "shading": "weights",
                                                 "bone": "L_upr_arm_bind_jnt", "size": 1024})
        report.check(save_image(reply, os.path.join(out, "weights.png")), "the weight view renders")
        after = ok("editor_status", {}, "playback after").get("active", {}).get("playback")
        report.check(before == after, "the user's playback did not move: %s -> %s" % (before, after))
        ok("doc_save", {"path": os.path.join(out, "rigged.wem")}, "doc_save rigged.wem")
    except Exception as err:  # noqa: BLE001 - an eval reports, it does not crash
        report.check(False, "eval_rig: %s" % err)
    client.close()
    passed, checks, failures = scoring.score("rig", args.exe, out)
    report.check(passed, "score.py rig: %d checks, %d failed" % (checks, failures))
    print("eval_rig: %d checks, %d failed; files in %s" % (report.checks, report.failures, out))
    return 1 if report.failures else 0


if __name__ == "__main__":
    sys.exit(main())
