"""D2R.exe's curve code under Unicorn, on curves from real files.

A decoded Granny file is laid into the oracle heap with its fixups written as
64-bit emulator addresses, so a curve's internal references are real pointers.
A curve handle is the address of its 16-byte variant reference {type, data}.

  format table   0x1419BD180: 19 entries of {type, name, slot0..slot10}
                 slot0 Dimension, 1 KnotCount, 2 FindKnot(handle, xmm1 t),
                 4 ExtractKnotValues(handle, first, count, knots, controls, identity)
  evaluator      sub_140E1B3C0(params, dim, handle, result, identity, normalize)
  track sampler  sub_140E1BDA0(params, transformTrack, boundTrack, out)
  binding        sub_140E16880(boundTrack): channel modes and the constant
                 transform, from the transform track at boundTrack+4
"""
from __future__ import annotations

import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import layout_dump  # noqa: E402
import oracle  # noqa: E402

FORMAT_TABLE = 0x1419BD180
EVALUATE = 0x140E1B3C0
SAMPLE_TRACK = 0x140E1BDA0
BIND_TRACK = 0x140E16880

SENTINEL = 0x7FBADBAD  # a NaN no decode produces: marks floats a call left alone
STACK_TOP = oracle.STACK + oracle.STACK_SIZE - 0x10000  # where oracle.call puts rsp
STACK_FILL = 0x8000


class Unclean(Exception):
    pass


def f32(x: float) -> float:
    return struct.unpack("<f", struct.pack("<f", x))[0]


def bits(x: float) -> int:
    return struct.unpack("<I", struct.pack("<f", x))[0]


class Loaded:
    """One decoded file in the oracle heap."""

    def __init__(self, orc: oracle.Oracle, dec):
        orc.reset_heap()
        self.orc = orc
        self.mem = layout_dump.Mem(dec)
        self.bases = [orc.alloc(len(d) + 16, 16) for d, _, _ in dec]
        for i, (data, fix, _mar) in enumerate(dec):
            buf = bytearray(data)
            for k in range(len(fix) // 12):
                src, dsec, doff = struct.unpack_from("<3I", fix, 12 * k)
                struct.pack_into("<Q", buf, src, self.bases[dsec] + doff)
            if buf:
                orc.write(self.bases[i], bytes(buf))
        self.scratch = orc.alloc(0x10000, 64)
        self.identity = {
            "position": struct.pack("<3f", 0, 0, 0),
            "orientation": struct.pack("<4f", 0, 0, 0, 1),
            "scaleShear": struct.pack("<9f", 1, 0, 0, 0, 1, 0, 0, 0, 1),
        }

    def addr(self, p) -> int:
        return self.bases[p[0]] + p[1]

    # -- calls -----------------------------------------------------------------
    def _call(self, fn, args, stack_args=None, floats=None):
        # The knot window compares a stack float before writing it (sub_140E1DAC0
        # nudges a repeated last knot by testing ti[got - 2] from the buffer's
        # start). What is there depends on earlier calls; a NaN fill makes every
        # run see "unequal", the branch the port takes.
        self.orc.write(STACK_TOP - STACK_FILL, struct.pack("<I", SENTINEL) * (STACK_FILL // 4))
        res = self.orc.call(fn, args, stack_args=stack_args, floats=floats)
        if not res.clean:
            raise Unclean(f"call {fn:#x}: strays {res.strays} faults {res.faults} "
                          f"mxcsr {res.mxcsr_before:#x}/{res.mxcsr_after:#x}")
        return res

    def slot(self, fmt: int, slot: int) -> int:
        return struct.unpack("<Q", self.orc.read(FORMAT_TABLE + 104 * fmt + 16 + 8 * slot, 8))[0]

    def fmt(self, handle: int) -> tuple[int, int]:
        data = struct.unpack("<Q", self.orc.read(handle + 8, 8))[0]
        f, d = self.orc.read(data, 2)
        return f, d

    def dimension(self, handle: int) -> int:
        return self._call(self.slot(self.fmt(handle)[0], 0), [handle]).rax & 0xFFFFFFFF

    def knot_count(self, handle: int) -> int:
        v = self._call(self.slot(self.fmt(handle)[0], 1), [handle]).rax & 0xFFFFFFFF
        return v - (1 << 32) if v & 0x80000000 else v

    def find_knot(self, handle: int, t_bits: int) -> int:
        v = self._call(self.slot(self.fmt(handle)[0], 2), [handle],
                       floats=[b"\0" * 4, struct.pack("<I", t_bits)]).rax & 0xFFFFFFFF
        return v - (1 << 32) if v & 0x80000000 else v

    def extract(self, handle: int, first: int, count: int, knots_n: int, controls_n: int, identity: bytes):
        k, c, ident = self.scratch, self.scratch + 0x4000, self.scratch + 0xF000
        self.orc.write(k, struct.pack("<I", SENTINEL) * knots_n)
        self.orc.write(c, struct.pack("<I", SENTINEL) * controls_n)
        self.orc.write(ident, identity.ljust(64, b"\0"))
        self._call(self.slot(self.fmt(handle)[0], 4), [handle, first, count, k], stack_args=[c, ident])
        return self.orc.read(k, 4 * knots_n), self.orc.read(c, 4 * controls_n)

    def params(self, time_bits: int, duration_bits: int, loop: bool, frame: int) -> int:
        p = self.scratch + 0x8000
        self.orc.write(p, struct.pack("<IIiii", time_bits, duration_bits, int(loop), int(loop), frame))
        return p

    def evaluate(self, params: int, dim: int, handle: int, identity: bytes, normalize: bool) -> bytes:
        out, ident = self.scratch + 0x9000, self.scratch + 0xF000
        self.orc.write(out, struct.pack("<I", SENTINEL) * dim)
        self.orc.write(ident, identity.ljust(64, b"\0"))
        self._call(EVALUATE, [params, dim, handle, out], stack_args=[ident, int(normalize)])
        return self.orc.read(out, 4 * dim)

    def bind_track(self, track: int) -> int:
        """A bound track (92 bytes) for the transform track at `track`."""
        bound = self.scratch + 0xA000
        self.orc.write(bound, b"\0" * 96)
        self.orc.write(bound + 4, struct.pack("<Q", track))
        self._call(BIND_TRACK, [bound])
        return bound

    def sample_track(self, params: int, track: int, bound: int) -> bytes:
        out = self.scratch + 0xB000
        self.orc.write(out, b"\0" * 68)
        self._call(SAMPLE_TRACK, [params, track, bound, out])
        return self.orc.read(out, 68)


def frame_index(time: float, duration: float, step: float) -> int:
    """sub_140DFED50's frame: float division, truncation, +0.5 at the very end."""
    def trunc(v):
        return int(v) if -2147483648.0 <= v < 2147483648.0 else -2147483648
    if step == 0.0:
        return -2147483648
    if time == duration:
        return trunc(f32(f32(duration / step) + 0.5))
    return trunc(f32(time / step))


# -- walking a file: the root's animations, their groups, tracks and curves ----------
CHANNELS = (("orientation", 12, 4, True), ("position", 28, 3, False), ("scaleShear", 44, 9, False))


def animations(m, root):
    """(index, name, duration, timeStep, [group pointers]) for every animation."""
    n, arr = m.i32((root[0], root[1] + 120)), m.ptr((root[0], root[1] + 124))
    for a in range(n if arr else 0):
        an = m.ptr((arr[0], arr[1] + 8 * a))
        dur = struct.unpack_from("<f", m.secs[an[0]], an[1] + 8)[0]
        step = struct.unpack_from("<f", m.secs[an[0]], an[1] + 12)[0]
        gn, garr = m.i32((an[0], an[1] + 20)), m.ptr((an[0], an[1] + 24))
        groups = [m.ptr((garr[0], garr[1] + 8 * g)) for g in range(gn if garr else 0)]
        yield a, m.cstr((an[0], an[1])), dur, step, groups


def curves_of_group(m, tg):
    """(kind, track index, track name, channel, dim, normalize, slot) per curve."""
    n, tt = m.i32((tg[0], tg[1] + 20)), m.ptr((tg[0], tg[1] + 24))
    for i in range(n if tt else 0):
        t = (tt[0], tt[1] + 60 * i)
        for ch, off, dim, norm in CHANNELS:
            yield "transform", i, m.cstr(t), ch, dim, norm, (t[0], t[1] + off)
    n, vt = m.i32((tg[0], tg[1] + 8)), m.ptr((tg[0], tg[1] + 12))
    for i in range(n if vt else 0):
        v = (vt[0], vt[1] + 32 * i)
        yield "vector", i, m.cstr(v), "value", m.i32((v[0], v[1] + 12)), False, (v[0], v[1] + 16)
