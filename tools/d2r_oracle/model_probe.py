"""Print each Granny model of a file: its name, ExtendedData and mesh count.

  python -I model_probe.py <file>...
"""
from __future__ import annotations

import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import granny  # noqa: E402
import layout_dump  # noqa: E402
import oracle  # noqa: E402


def variant_values(m, slot):
    t, o = m.ptr(slot), m.ptr((slot[0], slot[1] + 8))
    if not t or not o:
        return {}
    out, off = {}, 0
    for kind, name, ref, width in layout_dump.members(m, t):
        size = layout_dump.size_of(m, ref) if kind == 1 else layout_dump.FIXED.get(kind) or layout_dump.PRIM[kind]
        if kind in (19, 20) and not width:
            out[name] = struct.unpack_from("<i" if kind == 19 else "<I", m.secs[o[0]], o[1] + off)[0]
        off += size * max(1, width)
    return out


if __name__ == "__main__":
    orc = oracle.shared()
    for path in sys.argv[1:]:
        f = granny.read_file(open(path, "rb").read())
        m = layout_dump.Mem(granny.decode_file(orc, f))
        root = struct.unpack_from("<2I", f.data, 32 + 28)
        root = (root[0], root[1])
        count = m.i32((root[0], root[1] + 96))
        arr = m.ptr((root[0], root[1] + 100))
        print(os.path.basename(path), "file", variant_values(m, (root[0], root[1] + 132)))
        for i in range(count):
            model = m.ptr((arr[0], arr[1] + 8 * i))
            meshes = m.i32((model[0], model[1] + 84))
            print(f"  model {i} at {model} {m.cstr(model)!r} meshes {meshes}",
                  variant_values(m, (model[0], model[1] + 96)))
