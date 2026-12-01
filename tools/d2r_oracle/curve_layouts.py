"""Print each curve format's struct layout, as the files' type definitions give it.

  python -I curve_layouts.py <file.animations>...

A curve is a variant {type, object}; the object starts with u8 format, u8 degree.
Each format's members are printed once with offset, kind, width and size.
"""
from __future__ import annotations

import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import curve_census  # noqa: E402
import granny  # noqa: E402
import layout_dump  # noqa: E402
import oracle  # noqa: E402


def curve_slots(m, root):
    """Every curve variant slot in the file: (group, track, channel, slot)."""
    groups = m.i32((root[0], root[1] + 108))
    arr = m.ptr((root[0], root[1] + 112))
    for g in range(groups):
        tg = m.ptr((arr[0], arr[1] + 8 * g))
        n, tt = m.i32((tg[0], tg[1] + 20)), m.ptr((tg[0], tg[1] + 24))
        for i in range(n if tt else 0):
            t = (tt[0], tt[1] + 60 * i)
            for kind, off in (("orientation", 12), ("position", 28), ("scaleShear", 44)):
                yield g, i, kind, (t[0], t[1] + off)
        n, vt = m.i32((tg[0], tg[1] + 8)), m.ptr((tg[0], tg[1] + 12))
        for i in range(n if vt else 0):
            v = (vt[0], vt[1] + 32 * i)
            yield g, i, "vector", (v[0], v[1] + 16)


if __name__ == "__main__":
    orc = oracle.shared()
    seen = {}
    for path in sys.argv[1:]:
        f = granny.read_file(open(path, "rb").read())
        m = layout_dump.Mem(granny.decode_file(orc, f))
        root = struct.unpack_from("<2I", f.data, 32 + 28)
        for _g, _i, _kind, slot in curve_slots(m, root):
            typ, obj = m.ptr(slot), m.ptr((slot[0], slot[1] + 8))
            if not obj or not typ:
                continue
            fmt = m.secs[obj[0]][obj[1]]
            if fmt in seen:
                continue
            off, rows = 0, []
            for kind, name, ref, width in layout_dump.members(m, typ):
                s = layout_dump.size_of(m, ref) if kind == 1 else layout_dump.FIXED.get(kind) or layout_dump.PRIM[kind]
                rows.append(f"    +{off:<3} {layout_dump.KIND[kind]:<12} {name}{f'[{width}]' if width else ''}")
                if kind == 1:
                    for k2, n2, r2, w2 in layout_dump.members(m, ref):
                        rows.append(f"         .{layout_dump.KIND[k2]:<12} {n2}{f'[{w2}]' if w2 else ''}")
                if kind == 3:
                    for k2, n2, r2, w2 in layout_dump.members(m, ref):
                        rows.append(f"         [] {layout_dump.KIND[k2]:<12} {n2}")
                off += s * max(1, width)
            seen[fmt] = (curve_census.FORMATS[fmt], rows)
    for fmt in sorted(seen):
        print(f"{fmt:2d} {seen[fmt][0]}")
        print("\n".join(seen[fmt][1]))
