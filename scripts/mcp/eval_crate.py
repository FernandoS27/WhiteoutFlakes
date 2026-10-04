#!/usr/bin/env python3
"""Eval 1, scripted (MCP_SERVER_PLAN.md G-M2 item 5, G-M5).

Over stdio, as an agent would:
  1. a new document, and a crate built from arrays (six quads, every corner
     its own, which the editor welds into one closed surface);
  2. its edges bevelled round in three segments, the Prop preset unwrapped
     onto it;
  3. validate {mesh, uv, export:wc3} comes back clean;
  4. the .mdx saved with an imported wood texture, then reopened in a second
     instance, whose counts match what the first said it would write;
  5. score.py scores the folder as it scores an agent's run.

    python scripts/mcp/eval_crate.py --exe build/standalone/WhiteoutFlakes.exe
"""

import argparse
import os
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "evals"))
import mcp_probe as probe  # noqa: E402
import score as scoring  # noqa: E402

SIZE = 40.0


def crate_arrays():
    s = SIZE
    corners = [(-s, -s, 0), (s, -s, 0), (s, s, 0), (-s, s, 0),
               (-s, -s, 2 * s), (s, -s, 2 * s), (s, s, 2 * s), (-s, s, 2 * s)]
    quads = [(0, 3, 2, 1), (4, 5, 6, 7), (0, 1, 5, 4), (1, 2, 6, 5), (2, 3, 7, 6), (3, 0, 4, 7)]
    positions, faces, uvs = [], [], []
    square = [(0, 0), (1, 0), (1, 1), (0, 1)]
    for quad in quads:
        face = []
        for i, c in enumerate(quad):
            face.append(len(positions))
            positions.append(list(corners[c]))
            uvs.append(list(square[i]))
        faces.append(face)
    return positions, faces, uvs


def mesh_row(structured):
    rows = structured.get("meshes", [])
    return rows[0] if rows else {}


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--exe", required=True)
    parser.add_argument("--out", help="keep the .mdx and renders here (default: a temp folder)")
    parser.add_argument("--quiet", action="store_true")
    args = parser.parse_args()
    out = os.path.abspath(args.out or tempfile.mkdtemp(prefix="eval_crate_"))
    os.makedirs(out, exist_ok=True)
    report = probe.Report(args.quiet)

    client = probe.StdioClient([args.exe, "--mcp-stdio", "--mcp-root", out])
    expected = {}
    try:
        probe.handshake(client, report, False)
        ok = lambda name, arguments, what: probe.tool_ok(client, report, name, arguments, what)  # noqa: E731
        ok("doc_new", {"name": "Crate", "profile": "wc3_classic"}, "doc_new")
        positions, faces, uvs = crate_arrays()
        made = ok("mesh_create", {"name": "Crate", "positions": positions, "faces": faces, "uvs": uvs},
                  "mesh_create from arrays")
        report.check(made.get("mesh") == "Crate", "the mesh is called Crate (%s)" % made.get("mesh"))
        info = mesh_row(ok("mesh_info", {"mesh": "Crate"}, "mesh_info"))
        report.check(info.get("faces") == 6 and info.get("parts") == 1 and info.get("open_edges") == 0,
                     "one closed part of six faces: %s" % {k: info.get(k) for k in ("faces", "parts", "open_edges")})
        # Every edge bevelled: three strips across each, a fan at each corner.
        ok("mesh_op", {"op": "soft", "mesh": "Crate", "level": "edges", "where": {}}, "soft edges")
        ok("mesh_op", {"op": "bevel", "mesh": "Crate", "where": {}, "amount": 3, "segments": 3}, "bevel every edge")
        info = mesh_row(ok("mesh_info", {"mesh": "Crate"}, "mesh_info after bevel"))
        # Six faces, twelve edges of three strips, eight corners of nine triangles.
        report.check(info.get("faces") == 6 + 36 + 72, "the bevel made 114 faces (%s)" % info.get("faces"))
        report.check(info.get("open_edges") == 0, "and left it closed (%s open)" % info.get("open_edges"))
        ok("mesh_op", {"op": "normals", "mesh": "Crate"}, "normals outside")
        wood = ok("texture_import", {"source": "gradient", "colour": [0.55, 0.36, 0.18],
                                     "colour_to": [0.36, 0.22, 0.1], "size": [128, 128],
                                     "name": "Textures/CrateWood.blp", "folder": out, "new_material": True},
                  "texture_import wood")
        ok("material_set", {"op": "assign", "material": wood.get("material", ""), "meshes": ["Crate"]},
           "the crate wears it")
        unwrap = ok("uv_unwrap", {"mesh": "Crate", "preset": "prop", "replace": True}, "uv_unwrap prop")
        rows = unwrap.get("rows", {})
        report.check(rows.get("overlapping") == 0 and rows.get("outside") == 0,
                     "the map neither overlaps nor leaves the square: %s" % rows)
        checked = ok("validate", {"domains": ["mesh", "uv", "export:wc3"]}, "validate mesh, uv, export:wc3")
        domains = checked.get("domains", {})
        report.check(checked.get("ok") is True, "validate is clean (%s)" % {
            k: domains.get(k, {}).get("errors", domains.get(k, {}).get("ok")) for k in domains})
        report.check(domains.get("mesh", {}).get("warnings") == 0,
                     "no mesh warnings: %s" % domains.get("mesh", {}).get("issues", [])[:3])
        report.check(domains.get("uv", {}).get("problems") == 0, "no UV problems")
        report.check(domains.get("export:wc3", {}).get("ok") is True, "the .mdx export writes")
        info = mesh_row(ok("mesh_info", {"mesh": "Crate"}, "mesh_info before save"))
        expected = {"triangles": info.get("triangles"), "vertices": info.get("written_vertices")}
        reply, _ = probe.call(client, "render", {"views": ["front", "iso"], "shading": "uv_checker", "size": 1024})
        images = [c for c in reply.get("result", {}).get("content", []) if c.get("type") == "image"]
        if report.check(len(images) == 1, "the crate renders"):
            import base64
            with open(os.path.join(out, "crate.png"), "wb") as f:
                f.write(base64.b64decode(images[0]["data"]))
        path = os.path.join(out, "crate.mdx")
        ok("doc_save", {"path": path, "textures": True}, "doc_save crate.mdx")
        report.check(os.path.isfile(path) and os.path.getsize(path) > 0, "crate.mdx is on disk")
    except Exception as err:  # noqa: BLE001 - an eval reports, it does not crash
        report.check(False, "the build: %s" % err)
    client.close()

    # A second instance reads the file back.
    reader = probe.StdioClient([args.exe, "--mcp-stdio"])
    try:
        probe.handshake(reader, report, False)
        probe.tool_ok(reader, report, "doc_open", {"path": os.path.join(out, "crate.mdx")}, "doc_open crate.mdx")
        info = mesh_row(probe.tool_ok(reader, report, "mesh_info", {}, "mesh_info of the reopened file"))
        report.check(info.get("triangles") == expected.get("triangles"),
                     "triangles match: %s written, %s read" % (expected.get("triangles"), info.get("triangles")))
        report.check(info.get("vertices") == expected.get("vertices"),
                     "vertices match: %s written, %s read" % (expected.get("vertices"), info.get("vertices")))
    except Exception as err:  # noqa: BLE001
        report.check(False, "the reopen: %s" % err)
    reader.close()

    passed, checks, failures = scoring.score("crate", args.exe, out)
    report.check(passed, "score.py crate: %d checks, %d failed" % (checks, failures))
    print("eval_crate: %d checks, %d failed; files in %s" % (report.checks, report.failures, out))
    return 1 if report.failures else 0


if __name__ == "__main__":
    sys.exit(main())
