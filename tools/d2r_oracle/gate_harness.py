"""Gate 0: the harness checks itself before anything records.

  image identity   D2R.decrypted.exe's SHA-256 is the 3.3.93847 image
  stored stream    a hand-built stored block (odd length, so padded) comes back
                   byte for byte: memory plumbing and the framing
  bad magic        a stream without 0x75B1 fails with a non-zero return
  coded stream     one sample file's sections decode cleanly, and every decoded
                   fixup points inside the decoded sections
  curve call       laid into the heap with its fixups as addresses, the sample's
                   first D4nK16uC15u curve reports dimension 4 and some knots, and
                   the evaluator gives a unit quaternion at its first knot
  purity           every call above: no strays, no faults, MXCSR 0x1F80
"""
from __future__ import annotations

import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import granny  # noqa: E402
import oracle  # noqa: E402


def run(orc: oracle.Oracle | None = None, sample: str | None = None, verbose: bool = True):
    orc = orc or oracle.shared()
    ok = True

    def check(name, cond, detail=""):
        nonlocal ok
        if verbose:
            print(f"  [{'ok' if cond else 'RED'}] {name}: {detail}")
        ok = ok and bool(cond)

    check("image identity", orc.sha256 == oracle.IMAGE_SHA256, orc.sha256[:16] + "...")

    payload = bytes(range(1, 102))  # 101 bytes: odd, so the stream pads
    stream = struct.pack("<HH", 0x75B1, 0) + payload + b"\0"
    out, res = orc.bitknit(stream, len(payload))
    check("stored stream", out == payload and res.clean, f"rax {res.rax & 0xFFFFFFFF:#x}")

    _, res = orc.bitknit(struct.pack("<HH", 0x1234, 0) + payload, len(payload))
    check("bad magic", (res.rax & 0xFFFFFFFF) != 0 and not res.faults,
          f"rax {res.rax & 0xFFFFFFFF:#x}")

    if sample:
        f = granny.read_file(open(sample, "rb").read())
        dec = granny.decode_file(orc, f)
        good = dec is not None
        inside = True
        if good:
            for i, (data, fix, _mar) in enumerate(dec):
                for k in range(len(fix) // 12):
                    _src, sec, off = struct.unpack_from("<3I", fix, 12 * k)
                    if sec >= len(dec) or off > len(dec[sec][0]):
                        inside = False
        check("coded stream", good and inside, os.path.basename(sample))
        if good:
            check("curve call", *curve_call(orc, f, dec))
    else:
        check("coded stream", False, "no sample file given")
    return ok


def curve_call(orc, f, dec):
    import math

    import curve_oracle as co
    try:
        loaded = co.Loaded(orc, dec)
        root = tuple(struct.unpack_from("<2I", f.data, 32 + 28))
        m = loaded.mem
        for _a, _clip, dur, step, groups in co.animations(m, root):
            for tg in groups:
                for kind, _i, _name, ch, dim, norm, slot in co.curves_of_group(m, tg):
                    obj = m.ptr((slot[0], slot[1] + 8))
                    if not obj or m.secs[obj[0]][obj[1]] != 8:
                        continue
                    h = loaded.addr(slot)
                    d, n = loaded.dimension(h), loaded.knot_count(h)
                    p = loaded.params(0, co.bits(dur), False, 0)
                    q = struct.unpack("<4f", loaded.evaluate(p, 4, h, loaded.identity["orientation"], True))
                    length = math.sqrt(sum(v * v for v in q))
                    return d == 4 and n > 0 and abs(length - 1) < 1e-5, f"dimension {d}, {n} knots, |q| {length:.7f}"
    except co.Unclean as e:
        return False, str(e)
    return False, "no D4nK16uC15u curve in the sample"


if __name__ == "__main__":
    good = run(sample=sys.argv[1] if len(sys.argv) > 1 else None)
    print("Gate 0", "GREEN" if good else "RED")
    sys.exit(0 if good else 1)
