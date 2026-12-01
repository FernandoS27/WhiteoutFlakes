"""Which curve formats and degrees each kind of track uses.

  python -I curve_census.py <file.animations>...
"""
from __future__ import annotations

import collections
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import granny  # noqa: E402
import layout_dump  # noqa: E402
import oracle  # noqa: E402

FORMATS = ["DaKeyframes32f", "DaK32fC32f", "DaIdentity", "DaConstant32f", "D3Constant32f", "D4Constant32f",
           "DaK16uC16u", "DaK8uC8u", "D4nK16uC15u", "D4nK8uC7u", "D3K16uC16u", "D3K8uC8u", "D9I1K16uC16u",
           "D9I3K16uC16u", "D9I1K8uC8u", "D9I3K8uC8u", "D3I1K32fC32f", "D3I1K16uC16u", "D3I1K8uC8u"]


def curve(m, slot):
    obj = m.ptr((slot[0], slot[1] + 8))
    if not obj:
        return None
    fmt, degree = m.secs[obj[0]][obj[1]], m.secs[obj[0]][obj[1] + 1]
    return FORMATS[fmt] if fmt < len(FORMATS) else f"?{fmt}", degree


if __name__ == "__main__":
    orc = oracle.shared()
    tally = collections.Counter()
    for path in sys.argv[1:]:
        f = granny.read_file(open(path, "rb").read())
        m = layout_dump.Mem(granny.decode_file(orc, f))
        root = struct.unpack_from("<2I", f.data, 32 + 28)
        groups = m.i32((root[0], root[1] + 108))
        arr = m.ptr((root[0], root[1] + 112))
        for g in range(groups):
            tg = m.ptr((arr[0], arr[1] + 8 * g))
            n, tt = m.i32((tg[0], tg[1] + 20)), m.ptr((tg[0], tg[1] + 24))
            for i in range(n if tt else 0):
                t = (tt[0], tt[1] + 60 * i)
                for kind, off in (("orientation", 12), ("position", 28), ("scaleShear", 44)):
                    c = curve(m, (t[0], t[1] + off))
                    if c:
                        tally[(kind, c[0], c[1])] += 1
            n, vt = m.i32((tg[0], tg[1] + 8)), m.ptr((tg[0], tg[1] + 12))
            for i in range(n if vt else 0):
                v = (vt[0], vt[1] + 32 * i)
                dim = m.i32((v[0], v[1] + 12))
                c = curve(m, (v[0], v[1] + 16))
                if c:
                    tally[(f"vector{dim}", c[0], c[1])] += 1
    for k, n in sorted(tally.items()):
        print(f"{n:8d}  {k[0]:<12} {k[1]:<15} degree {k[2]}")
