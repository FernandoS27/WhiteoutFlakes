"""Blender's tangents for three small meshes, as the fixture `wem_ops_test` checks
`RecomputeTangents` against (EDIT_MODE_NORMALS_PLAN.md P4).

Blender's `calc_tangents` is MikkTSpace, the rule Warcraft III's files follow and
the bake tools use. Nothing of it is copied: this runs it and records what it
answers. It also writes the same meshes as `.glb` and `.fbx` with tangents, so the
importers' side for `w` is tested on files another program wrote.

Run by hand, then commit what it wrote:

  blender --background --factory-startup --python scripts/oracle/tangent_oracle.py -- \
      externals/WhiteoutLib/tests/data/wem

The text fixture, one mesh after another:
  m <name> <vertices> <corners>
  v <x> <y> <z>
  c <vertex> <u> <v> <nx> <ny> <nz> <tx> <ty> <tz> <sign>     three to a triangle
UVs are Blender's (v up); WEM's are `1 - v`. `sign` is `bitangent_sign`:
`bitangent = sign * cross(normal, tangent)`, toward increasing Blender v.
"""
import math
import os
import sys

import bpy


def blob():
    """A lumpy lat-long sphere: a UV seam down one meridian, a fan at each pole."""
    around, bands = 12, 6
    verts, faces, uvs = [], [], []

    def place(i, j):
        theta = 2.0 * math.pi * i / around
        phi = math.pi * j / bands
        r = 1.0 + 0.25 * math.sin(3.0 * theta) * math.sin(2.0 * phi) + 0.1 * math.cos(phi * 3.0)
        return (r * math.sin(phi) * math.cos(theta), r * math.sin(phi) * math.sin(theta), r * math.cos(phi))

    index = {}
    for j in range(bands + 1):
        for i in range(around):
            if j in (0, bands) and i > 0:
                index[(i, j)] = index[(0, j)]
                continue
            index[(i, j)] = len(verts)
            verts.append(place(i, j))
    for j in range(bands):
        for i in range(around):
            a, b = (i, j), (i + 1, j)
            c, d = (i + 1, j + 1), (i, j + 1)
            quad = [a, d, c, b]
            tris = [[quad[0], quad[1], quad[2]], [quad[0], quad[2], quad[3]]]
            for tri in tris:
                ids = [index[(p[0] % around, p[1])] for p in tri]
                if len(set(ids)) < 3:
                    continue
                faces.append(ids)
                uvs.append([(p[0] / around, 1.0 - p[1] / bands) for p in tri])
    return "blob", verts, faces, uvs, []


def can():
    """A cylinder: smooth round its side, hard at both rims, three UV islands."""
    sides = 10
    verts, faces, uvs, sharp = [], [], [], []
    for z in (-1.0, 1.0):
        for i in range(sides):
            a = 2.0 * math.pi * i / sides
            verts.append((math.cos(a), math.sin(a), z))
    bottom, top = len(verts), len(verts) + 1
    verts += [(0.0, 0.0, -1.0), (0.0, 0.0, 1.0)]
    for i in range(sides):
        j = (i + 1) % sides
        a, b, c, d = i, j, sides + j, sides + i
        u0, u1 = i / sides, (i + 1) / sides
        faces += [[a, b, c], [a, c, d]]
        uvs += [[(u0, 0.5), (u1, 0.5), (u1, 1.0)], [(u0, 0.5), (u1, 1.0), (u0, 1.0)]]
        faces += [[bottom, b, a], [top, d, c]]
        disc = lambda v, ox: (ox + 0.2 * verts[v][0], 0.25 + 0.2 * verts[v][1])
        uvs += [[disc(bottom, 0.25), disc(b, 0.25), disc(a, 0.25)], [disc(top, 0.75), disc(d, 0.75), disc(c, 0.75)]]
        sharp += [(a, b), (d, c)]
    return "can", verts, faces, uvs, sharp


def mirror():
    """A bent strip whose right half maps the left half's UVs, mirrored."""
    verts, faces, uvs = [], [], []
    for j in range(3):
        for i in range(5):
            x = -2.0 + i
            verts.append((x, float(j), 0.3 * x * x + 0.1 * j * x))
    uv = lambda v: (abs(verts[v][0]) / 2.0, verts[v][1] / 2.0)
    for j in range(2):
        for i in range(4):
            a, b, c, d = j * 5 + i, j * 5 + i + 1, (j + 1) * 5 + i + 1, (j + 1) * 5 + i
            for tri in ([a, b, c], [a, c, d]):
                faces.append(tri)
                uvs.append([uv(v) for v in tri])
    return "mirror", verts, faces, uvs, []


def build(name, verts, faces, uvs, sharp):
    mesh = bpy.data.meshes.new(name)
    mesh.from_pydata(verts, [], faces)
    mesh.polygons.foreach_set("use_smooth", [True] * len(mesh.polygons))
    layer = mesh.uv_layers.new(name="UVMap")
    for polygon, corners in zip(mesh.polygons, uvs):
        for loop, value in zip(polygon.loop_indices, corners):
            layer.data[loop].uv = value
    hard = {tuple(sorted(e)) for e in sharp}
    for edge in mesh.edges:
        if tuple(sorted(edge.vertices)) in hard:
            edge.use_edge_sharp = True
    mesh.update()
    obj = bpy.data.objects.new(name, mesh)
    bpy.context.collection.objects.link(obj)
    return mesh


def main():
    out = sys.argv[sys.argv.index("--") + 1] if "--" in sys.argv else "."
    os.makedirs(out, exist_ok=True)
    bpy.ops.wm.read_factory_settings(use_empty=True)
    lines = ["# Written by scripts/oracle/tangent_oracle.py with Blender %s. Do not edit." % bpy.app.version_string]
    for make in (blob, can, mirror):
        name, verts, faces, uvs, sharp = make()
        mesh = build(name, verts, faces, uvs, sharp)
        mesh.calc_tangents(uvmap="UVMap")
        lines.append("m %s %d %d" % (name, len(mesh.vertices), len(mesh.loops)))
        for v in mesh.vertices:
            lines.append("v %.9g %.9g %.9g" % tuple(v.co))
        layer = mesh.uv_layers["UVMap"].data
        for polygon in mesh.polygons:
            assert polygon.loop_total == 3
            for index in polygon.loop_indices:
                loop = mesh.loops[index]
                lines.append("c %d %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %d" % (
                    loop.vertex_index, layer[index].uv[0], layer[index].uv[1],
                    loop.normal[0], loop.normal[1], loop.normal[2],
                    loop.tangent[0], loop.tangent[1], loop.tangent[2], int(loop.bitangent_sign)))
        mesh.free_tangents()
    with open(os.path.join(out, "tangent_oracle.txt"), "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(lines) + "\n")
    bpy.ops.object.select_all(action="SELECT")
    bpy.ops.export_scene.gltf(filepath=os.path.join(out, "tangent_oracle.glb"), export_format="GLB",
                              export_tangents=True, export_materials="NONE", export_animations=False)
    bpy.ops.export_scene.fbx(filepath=os.path.join(out, "tangent_oracle.fbx"), use_tspace=True,
                             mesh_smooth_type="EDGE", bake_anim=False, add_leaf_bones=False)
    print("wrote", out)


main()
