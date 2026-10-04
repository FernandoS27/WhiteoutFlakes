#!/usr/bin/env python3
"""Eval 4, scripted (MCP_SERVER_PLAN.md G-M5).

Over stdio, as an agent would: a box re-textured from a game asset found by
name in the open Warcraft III storage, and a ball wearing a gradient made by
texture_import. Checks:
  - asset_find finds the footman's texture;
  - texture_import writes a BLP1 under the model's folder, and refuses a size
    the game does not take, naming the nearest;
  - the .mdx saves with both textures, and a second instance reads both paths
    back.

Needs a Warcraft III install the viewer can open.

    python scripts/mcp/eval_retexture.py --exe build/standalone/WhiteoutFlakes.exe
"""

import argparse
import os
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "evals"))
import mcp_probe as probe  # noqa: E402
import score as scoring  # noqa: E402


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--exe", required=True)
    parser.add_argument("--out", help="keep the files here (default: a temp folder)")
    parser.add_argument("--quiet", action="store_true")
    args = parser.parse_args()
    out = os.path.abspath(args.out or tempfile.mkdtemp(prefix="eval_retexture_"))
    os.makedirs(out, exist_ok=True)
    report = probe.Report(args.quiet)
    model = os.path.join(out, "retex.mdx")
    found_path = None

    client = probe.StdioClient([args.exe, "--mcp-stdio", "--mcp-root", out])
    try:
        probe.handshake(client, report, False)
        ok = lambda name, arguments, what: probe.tool_ok(client, report, name, arguments, what)  # noqa: E731
        ok("doc_new", {"name": "Retex", "profile": "wc3_classic"}, "doc_new")
        ok("mesh_create", {"primitive": "box", "size": 20, "at": [0, 0, 20], "name": "Box"}, "box")
        ok("mesh_create", {"primitive": "sphere", "size": 15, "sides": 16, "segments": 8, "at": [50, 0, 20],
                           "name": "Ball"}, "ball")

        found = ok("asset_find", {"query": "footman", "kind": "texture"}, "asset_find footman")
        matches = found.get("matches", [])
        report.check(found.get("total", 0) > 0, "footman textures found: %s of %s names" %
                     (found.get("total"), found.get("listed")))
        found_path = next((m for m in matches if m.lower().endswith("footman.blp")), matches[0] if matches else None)
        report.check(found_path is not None, "a footman .blp among them (%s)" % found_path)
        again = ok("asset_find", {"query": "footman", "kind": "texture", "limit": 1}, "asset_find again (indexed)")
        report.check(len(again.get("matches", [])) == 1 and again.get("total") == found.get("total"),
                     "the second search reads the same index, limited to 1")

        texture = ok("material_set", {"op": "texture_add", "path": found_path or ""}, "texture_add")
        material = ok("material_set", {"op": "add", "texture": texture.get("handle", "")}, "material over it")
        ok("material_set", {"op": "assign", "material": material.get("handle", ""), "meshes": ["Box"]},
           "the box wears it")

        reply, _ = probe.call(client, "texture_import", {"source": "colour", "colour": [1, 0, 0], "size": [300, 200],
                                                         "folder": out})
        refused = reply.get("result", {})
        text = "".join(c.get("text", "") for c in refused.get("content", []) if c.get("type") == "text")
        report.check(refused.get("isError") is True and "256x256" in text,
                     "a 300x200 picture is refused, naming 256x256: %s" % text[:120])
        imported = ok("texture_import", {"source": "gradient", "colour": [0.9, 0.7, 0.1], "colour_to": [0.2, 0.1, 0.5],
                                         "size": [64, 64], "name": "Textures/AgentGradient.blp", "folder": out,
                                         "new_material": True}, "texture_import gradient")
        written = os.path.join(out, "Textures", "AgentGradient.blp")
        report.check(os.path.isfile(written) and imported.get("format") == "blp1",
                     "the gradient is a BLP1 under the folder (%s)" % imported.get("file"))
        ok("material_set", {"op": "assign", "material": imported.get("material", ""), "meshes": ["Ball"]},
           "the ball wears the gradient")

        reply, _ = probe.call(client, "render", {"views": ["iso"], "size": 768})
        images = [c for c in reply.get("result", {}).get("content", []) if c.get("type") == "image"]
        if report.check(len(images) == 1, "the scene renders"):
            import base64
            with open(os.path.join(out, "retex.png"), "wb") as f:
                f.write(base64.b64decode(images[0]["data"]))
        ok("doc_save", {"path": model, "textures": True}, "doc_save retex.mdx with textures")
        report.check(os.path.isfile(model), "retex.mdx is on disk")
    except Exception as err:  # noqa: BLE001 - an eval reports, it does not crash
        report.check(False, "the build: %s" % err)
    client.close()

    reader = probe.StdioClient([args.exe, "--mcp-stdio"])
    try:
        probe.handshake(reader, report, False)
        probe.tool_ok(reader, report, "doc_open", {"path": model}, "doc_open retex.mdx")
        listed = probe.tool_ok(reader, report, "scene_query", {"kind": "textures"}, "scene_query textures")
        paths = [item.get("path", "").lower().replace("/", "\\") for item in listed.get("items", [])]
        report.check(any(p.endswith("agentgradient.blp") for p in paths), "the gradient's path reads back: %s" % paths)
        # A Classic save writes every texture as BLP1, so a .dds the storage
        # serves comes back under its .blp name.
        stems = [os.path.splitext(p)[0] for p in paths]
        wanted = os.path.splitext(found_path.lower().replace("/", "\\"))[0] if found_path else None
        report.check(wanted in stems, "the game texture's path reads back (%s)" % wanted)
        report.check(os.path.isfile(os.path.join(out, *wanted.split("\\")) + ".blp") if wanted else False,
                     "and its BLP1 was written beside the model")
    except Exception as err:  # noqa: BLE001
        report.check(False, "the reopen: %s" % err)
    reader.close()

    passed, checks, failures = scoring.score("retexture", args.exe, out)
    report.check(passed, "score.py retexture: %d checks, %d failed" % (checks, failures))
    print("eval_retexture: %d checks, %d failed; files in %s" % (report.checks, report.failures, out))
    return 1 if report.failures else 0


if __name__ == "__main__":
    sys.exit(main())
