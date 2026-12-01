"""Print the struct layouts a D2R Granny file's type tree describes.

  python -I layout_dump.py [--compact] <file>...

--compact prints `path|offset|kind|name|width` per member, and `path=>target`
where a path reaches a type already printed: the form the C++ layout table and
the sweep use.

Each struct is printed once, by the path of member names that first reaches it,
with every member's offset, kind, width and size. This is where granny_layout.h
comes from.
"""
from __future__ import annotations

import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import granny  # noqa: E402
import oracle  # noqa: E402

KIND = {0: "End", 1: "Inline", 2: "Ref", 3: "RefToArray", 4: "ArrayOfRefs", 5: "VariantRef",
        7: "RefToVariantArray", 8: "String", 9: "Transform", 10: "Real32", 11: "Int8", 12: "UInt8",
        13: "BinormalInt8", 14: "NormalUInt8", 15: "Int16", 16: "UInt16", 17: "BinormalInt16",
        18: "NormalUInt16", 19: "Int32", 20: "UInt32", 21: "Real16", 22: "EmptyRef"}
PRIM = {10: 4, 11: 1, 12: 1, 13: 1, 14: 1, 15: 2, 16: 2, 17: 2, 18: 2, 19: 4, 20: 4, 21: 2}
FIXED = {2: 8, 8: 8, 22: 8, 3: 12, 4: 12, 5: 16, 7: 20, 9: 68}


class Mem:
    def __init__(self, dec):
        self.secs = [bytearray(d) for d, _, _ in dec]
        self.fix = {}
        for i, (_, fix, _) in enumerate(dec):
            for k in range(len(fix) // 12):
                src, dsec, doff = struct.unpack_from("<3I", fix, 12 * k)
                self.fix[(i, src)] = (dsec, doff)

    def u32(self, p):
        return struct.unpack_from("<I", self.secs[p[0]], p[1])[0]

    def i32(self, p):
        return struct.unpack_from("<i", self.secs[p[0]], p[1])[0]

    def ptr(self, p):
        return self.fix.get(p)

    def cstr(self, p):
        q = self.ptr(p)
        if not q:
            return None
        buf = self.secs[q[0]]
        return buf[q[1]:buf.index(0, q[1])].decode("utf-8", "replace")


def members(m, t):
    out = []
    while t:
        kind = m.i32(t)
        if kind == 0:
            break
        out.append((kind, m.cstr((t[0], t[1] + 4)), m.ptr((t[0], t[1] + 12)), m.i32((t[0], t[1] + 20))))
        t = (t[0], t[1] + 44)
    return out


def size_of(m, t):
    total = 0
    for kind, _, ref, width in members(m, t):
        s = size_of(m, ref) if kind == 1 else FIXED.get(kind) or PRIM[kind]
        total += s * max(1, width)
    return total


def dump(m, t, path, seen, compact=False):
    if t in seen:
        # A type met before: an alias. Files may also carry a second copy of a
        # type; the C++ check compares paths resolved through aliases.
        if compact and seen[t] != path:
            print(f"{path}=>{seen[t]}")
        return
    seen[t] = path
    if not compact:
        print(f"{path}  (size {size_of(m, t)})")
    off = 0
    subs = []
    for kind, name, ref, width in members(m, t):
        s = size_of(m, ref) if kind == 1 else FIXED.get(kind) or PRIM[kind]
        w = f"[{width}]" if width else ""
        if compact:
            print(f"{path}|{off}|{kind}|{name}|{width}")
        else:
            print(f"    +{off:<4} {KIND[kind]:<18} {name}{w}  ({s * max(1, width)})")
        if ref and kind in (1, 2, 3, 4):
            subs.append((ref, f"{path}.{name}"))
        off += s * max(1, width)
    for ref, p in subs:
        dump(m, ref, p, seen, compact)


if __name__ == "__main__":
    orc = oracle.shared()
    compact = "--compact" in sys.argv
    for path in [a for a in sys.argv[1:] if a != "--compact"]:
        f = granny.read_file(open(path, "rb").read())
        dec = granny.decode_file(orc, f)
        m = Mem(dec)
        b = f.data
        rt = struct.unpack_from("<2I", b, 32 + 20)
        if not compact:
            print(f"=== {os.path.basename(path)}")
        dump(m, tuple(rt), "root", {}, compact)
