#!/usr/bin/env python3
"""12.1's own pixel programs as the oracle for ours (WOW_LIGHT_PLAN.md, E0).

Each trial draws one shading situation: a pixel, the view frame, the normal, the
UVs, the light block, the light-buffer texel, the fog record, the blend mode and
the draw's colour. It binds that situation twice:
- into our Slang program's blocks, in world space and renderer units, the way
  M2CombinerShading packs them;
- into the retail permutation's registers, in 12.1's +Z-forward view space and
  yards, the way the client packs them (M2_FLAGS_RE.md §5.1e-f).
Both programs run through dxbc_interp on one texel field. Their SV_Target0 and
their discard decisions must agree.

The retail programs come from the install's .bls through CASC; the Catch2 driver
(wow_shader_oracle_test.cpp) fetches them, and they are never stored. Our
programs are the build's own .dxbc. The SDK's fxc disassembles both.

A cell (id, blend) that disagrees with 12.1 until a plan item lands is listed in
KNOWN with that item. A known cell that passes fails the run too, so the list
shrinks with the plan.
"""

import argparse
import json
import math
import random
import re
import subprocess
import sys
import tempfile
import zlib
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / "externals" / "Wc3Shaders" / "tools"))

import dxbc_interp  # noqa: E402
from dxbc_interp import Program, TextureModel, _apply_swz, b2f, execute, f2b  # noqa: E402
from extract_wow_bls import parse_gxsh, slice_dxbc, unwrap_gfat  # noqa: E402
from shader_diff import is_x10_inflated, map_inputs  # noqa: E402

# ---------------------------------------------------------------------------
# Programs
# ---------------------------------------------------------------------------

_PRECISE = re.compile(r"\s*\[precise(?:\([xyzw]+\))?\]")


def disassemble(fxc, blob, work, name):
    """``(Program, listing)`` for a DXBC blob, through fxc /dumpbin."""
    dxbc = work / f"{name}.dxbc"
    asm = work / f"{name}.asm"
    dxbc.write_bytes(blob)
    subprocess.run([str(fxc), "/nologo", "/dumpbin", "/Fc", str(asm), str(dxbc)],
                   check=True, capture_output=True)
    text = asm.read_text("utf-8", "replace")
    # The interpreter's parser predates fxc's `op [precise](resource)` spelling,
    # and the marker changes nothing it computes.
    clean = "\n".join(_PRECISE.sub("", line).rstrip() for line in text.splitlines())
    return Program.from_text(clean), text


class RetailFamily:
    """One .bls: its permutation slots, disassembled on demand."""

    def __init__(self, fxc, bls_path, work):
        self.fxc, self.work, self.name = fxc, work, Path(bls_path).stem
        data = unwrap_gfat(Path(bls_path).read_bytes())
        self.slots = {slot: slice_dxbc(rec) for slot, rec in parse_gxsh(data)}
        self.cache = {}

    def program(self, slot):
        if slot not in self.cache:
            blob = self.slots.get(slot)
            if blob is None:
                raise KeyError(f"{self.name} has no permutation {slot}")
            self.cache[slot] = disassemble(self.fxc, blob, self.work, f"{self.name}_{slot}")[0]
        return self.cache[slot]


class OurProgram:
    """One of our entries: the program and its constant-block layout."""

    def __init__(self, fxc, dxbc_path, work):
        self.name = Path(dxbc_path).stem
        self.program, text = disassemble(fxc, Path(dxbc_path).read_bytes(), work, self.name)
        self.layout = cbuffer_layout(text)


_SUFFIX = re.compile(r"_\d+$")
_MEMBER = re.compile(r"^//\s+(?:row_major\s+|column_major\s+)?(\w+)\s+(\w+)(?:\[(\d+)\])?;\s+//\s+Offset:\s+(\d+)")
_STRUCT_END = re.compile(r"^//\s+\}\s+(\w+)(?:\[(\d+)\])?;\s+//\s+Offset:\s+(\d+)")
_BINDING = re.compile(r"^//\s+(\w+)\s+cbuffer\s+NA\s+NA\s+cb(\d+)\s+\d+")


def _bare(name):
    return _SUFFIX.sub("", name)


def cbuffer_layout(listing):
    """``{"draw.params": (slot, byte offset)}`` from a listing's Buffer Definitions.

    Nested members are listed with offsets from the buffer's start, and a struct's
    own name comes after its closing brace, so members are collected per level and
    prefixed when the level closes.
    """
    lines = listing.splitlines()
    slots = {}
    for line in lines:
        m = _BINDING.match(line)
        if m:
            slots[_bare(m.group(1))] = int(m.group(2))
    out = {}
    buffer = None
    stack = []  # one {name: offset} per open struct
    for line in lines:
        if line.startswith("// cbuffer "):
            buffer = _bare(line.split()[2])
            stack = []
            continue
        if buffer is None:
            continue
        s = line.strip()
        if s.startswith("//") and s[2:].strip().startswith("struct "):
            stack.append({})
            continue
        m = _STRUCT_END.match(line)
        if m and stack:
            members = stack.pop()
            name = _bare(m.group(1))
            if stack:
                stack[-1].update({f"{name}.{k}": v for k, v in members.items()})
            else:
                # the buffer's single struct instance, named after the buffer
                out.update({f"{buffer}.{k}": (slots.get(buffer), v) for k, v in members.items()})
            continue
        m = _MEMBER.match(line)
        if m and stack:
            stack[-1][_bare(m.group(2))] = int(m.group(4))
    return out


# ---------------------------------------------------------------------------
# Constant blocks and textures
# ---------------------------------------------------------------------------

class Blocks:
    """Constant buffers as raw 32-bit lanes, written by float, int or bits."""

    ROWS = 4096

    def __init__(self):
        self.slots = {}

    def rows(self, slot):
        if slot not in self.slots:
            self.slots[slot] = [[0, 0, 0, 0] for _ in range(self.ROWS)]
        return self.slots[slot]

    def put(self, slot, row, values, lane=0):
        r = self.rows(slot)
        for k, v in enumerate(values):
            r[row + (lane + k) // 4][(lane + k) % 4] = (
                v & 0xFFFFFFFF if isinstance(v, int) and not isinstance(v, bool) else f2b(float(v)))

    def put_at(self, where, values):
        slot, offset = where
        self.put(slot, offset // 16, values, (offset % 16) // 4)


class Ours(Blocks):
    """Our blocks, addressed by field name through the program's layout."""

    def __init__(self, layout):
        super().__init__()
        self.layout = layout

    def has(self, name):
        return name in self.layout

    def set(self, name, values, index=0):
        if name not in self.layout:
            return  # dead-stripped from this entry
        slot, offset = self.layout[name]
        self.put_at((slot, offset + 16 * index), values)

    def matrix(self, name, m):
        """``m[i][j]`` as ``mul(float4, M)`` reads it (column-major storage)."""
        for j in range(4):
            self.set(name, [m[0][j], m[1][j], m[2][j], m[3][j]], j)


def _field(coords, slot, phase):
    """A smooth texel with plateaus at 0 and 1, so alpha tests and masks see both ends."""
    out = []
    for c in range(4):
        s = slot * 0.71 + c * 1.31 + phase
        v = math.sin(coords[0] * (0.9 + 0.23 * c) + s) + math.sin(coords[1] * (0.7 + 0.19 * c) + 2 * s)
        out.append(min(1.0, max(0.0, 0.5 + 0.75 * math.sin(v + s))))
    return out


class Texels(TextureModel):
    """Per-program slot map onto shared named textures.

    ``slots`` maps a program's texture slot to ``(name, kind)``: ``uv`` samples a
    material texture at its UV, ``px`` reads a screen-sized target at the texel
    the coordinate falls in, whether it arrives as a UV of 1 per pixel or as an
    integer load.
    """

    def __init__(self, slots, screens):
        self.slots, self.screens = slots, screens

    def sample(self, slot, coords):
        name, kind = self.slots.get(slot, (None, None))
        if name is None:
            return [0.0, 0.0, 0.0, 0.0]
        if kind == "px":
            return self.screens[name](math.floor(coords[0]), math.floor(coords[1]))
        return _field(coords, int(name[3:]), 0.0)

    def sample_lod(self, slot, coords, lod):
        return self.sample(slot, coords)

    def sample_compare(self, slot, coords, ref):
        return 1.0

    def lod(self, slot, coords):
        return 0.0


# ---------------------------------------------------------------------------
# Vectors
# ---------------------------------------------------------------------------

def dot(a, b):
    return sum(x * y for x, y in zip(a, b))


def cross(a, b):
    return [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]]


def add(a, b):
    return [x + y for x, y in zip(a, b)]


def sub(a, b):
    return [x - y for x, y in zip(a, b)]


def mul(a, k):
    return [x * k for x in a]


def normalize(a):
    n = math.sqrt(dot(a, a)) or 1.0
    return [x / n for x in a]


def unit(rng):
    return normalize([rng.gauss(0, 1) for _ in range(3)])


class Frame:
    """The camera: 12.1's view (x right, y up, z forward, yards) and ours.

    Both share the right and up axes; ours looks down −z in renderer units, the
    `look_at_rh` the pipeline builds. A world direction keeps its dot products in
    either, so everything but the sphere map is handedness-blind.
    """

    def __init__(self, rng):
        self.f = unit(rng)
        r = unit(rng)
        self.r = normalize(sub(r, mul(self.f, dot(r, self.f))))
        self.u = cross(self.r, self.f)  # r × u = −f, as look_at_rh's axes
        self.C = [rng.uniform(-3000, 3000) for _ in range(3)]
        self.s = rng.choice([0.01, 1.0, 0.37])  # yards per renderer unit

    def to_view(self, pw):
        d = sub(pw, self.C)
        return [dot(d, self.r) * self.s, dot(d, self.u) * self.s, dot(d, self.f) * self.s]

    def dir_to_view(self, v):
        return [dot(v, self.r), dot(v, self.u), dot(v, self.f)]

    def from_view(self, pv):
        d = add(add(mul(self.r, pv[0]), mul(self.u, pv[1])), mul(self.f, pv[2]))
        return add(self.C, mul(d, 1.0 / self.s))

    def our_view(self):
        """``mul(float4(P, 1), V)`` = (P−C)·(r, u, −f), renderer units."""
        cols = [self.r, self.u, mul(self.f, -1.0)]
        m = [[cols[j][i] for j in range(3)] + [0.0] for i in range(3)]
        m.append([-dot(self.C, c) for c in cols] + [1.0])
        return m


# ---------------------------------------------------------------------------
# The fog record (MakeWowFogRecord's shape, random fields)
# ---------------------------------------------------------------------------

def no_fog_record():
    """``FogRecord_InitNoFog`` (0x1419C9350): 12.1's records 8-11, and a zone's fogless one."""
    reg = [[0.0] * 4 for _ in range(14)]
    reg[0] = [0.0, 1.0e7, 0.0, 0.0]
    reg[1] = [0.0, 1.0e10, 1.0e-10, 1.0]
    reg[2] = [0.0, 0.0, 1.0, -10000.0]
    reg[5] = [1.0, 0.0, 0.0, 0.0]
    reg[6] = [0.0, 0.0, 0.0, 1.0e7]
    reg[7] = [0.0, 0.0, 1.0, 1.0]
    for i in range(8, 12):
        reg[i] = [0.0, 0.0, 1.0, 0.0]
    reg[12] = [1.0e7, 0.0, 1.0, 1.0]
    return reg


def random_fog(rng, frame):
    """A zone record as our reg[14] holds it: world axes, yards."""
    if rng.random() < 0.15:
        return no_fog_record()
    col = lambda: [rng.uniform(0, 1) for _ in range(3)]  # noqa: E731
    k = 0.0005
    far = 1000.0
    start = rng.uniform(-0.2, 0.9) * far
    end = far
    reg = [[0.0] * 4 for _ in range(14)]
    reg[0] = [start, end, rng.uniform(0.9, 6.0) * k, 0.0]
    reg[1] = [0.0, end, 1.0 / (end - start), 1.0]
    reg[2] = [0.0, 0.0, 1.0, rng.uniform(-150, 150)]
    reg[3] = col() + [rng.choice([0.0, rng.uniform(0.001, 0.03)])]
    reg[4] = [rng.uniform(0.0, 6.0) * k] + col()
    reg[5] = [rng.uniform(0.3, 1.0)] + col()
    reg[6] = col() + [rng.uniform(50, 900)]
    reg[7] = [rng.choice([0.0, rng.uniform(0, 1)]), 0.0, 1.0, 1.0]
    reg[8] = unit(rng) + [rng.choice([0.0, rng.uniform(-5, 60)])]
    curve = lambda: [rng.uniform(-1, 1) for _ in range(4)]  # noqa: E731
    reg[9] = rng.choice([[0.0, 0.0, 1.0, 0.0], curve()])
    reg[10] = curve()
    reg[11] = curve()
    main_start = rng.uniform(0, 400)
    reg[12] = [max(main_start + 0.001, rng.uniform(300, 1200)), main_start,
               rng.choice([1.0, 0.0, rng.uniform(0, 1)]), 1.0]
    reg[13] = col() + [rng.uniform(0, 200)]
    return reg


def random_fog_list(rng, frame):
    """The zone's fog list (records 1-4): 1 to 4 records, each with its own
    colours, as only the first one's may reach the pixel, and its share."""
    n = rng.choice([1, 1, 2, 3, 4])
    recs = [random_fog(rng, frame) for _ in range(n)]
    for r in recs:
        r[12][3] = rng.choice([1.0, rng.uniform(0.2, 1.0)]) if n == 1 else rng.uniform(0.05, 0.6)
    return recs


# The colour record a fog mode reads (sub_141A6D460): the list's first for mode
# 1, else the black, white or grey record.
COLOUR_RECORD = {1: 1, 2: 9, 3: 10, 4: 11}


def put_retail_fog(b, t, fr):
    """cb0[0] = (1, 1, colour, 0), cb0[2] = (2, 3, 4, N), records 1-N in cb5; for
    fog id 0 (an interior doodad, ``M2DrawCtx_SetupBatchFog``) cb0[0] = (0, 0,
    colour, 0), cb0[2] = (8, 8, 8, 1) and record 0 alone, its own colours."""
    fid = 0 if getattr(t, "interior_fog", False) else 1
    colour = COLOUR_RECORD.get(t.fog_mode, fid) if t.fog_mode >= 2 else fid
    b.put(0, 0, [float(fid), float(fid), float(colour), 0.0])
    b.put(0, 1, [0.0, 0.0 if t.fogged else 1.0, 0.0, 0.0])
    b.put(0, 2, [2.0, 3.0, 4.0, float(len(t.fogs))] if fid == 1 else [8.0, 8.0, 8.0, 1.0])
    for k, fog in enumerate(t.fogs):
        for i, r in enumerate(fog_to_view(fog, fr)):
            b.put(5, 14 * (1 + k) + i, r)
    if fid == 0:
        for i, r in enumerate(fog_to_view(t.interior, fr)):
            b.put(5, i, r)
    if t.fog_mode >= 2:
        g = [t.fog_grey] * 3
        rng = random.Random(f"colour-record:{t.px}")
        base = 14 * colour
        for i in range(14):
            b.put(5, base + i, [rng.uniform(-1, 1) for _ in range(4)])
        b.put(5, base + 3, g, 0)
        b.put(5, base + 4, g, 1)
        b.put(5, base + 5, g, 1)
        b.put(5, base + 6, g, 0)
        b.put(5, base + 13, [0.0, 0.0, 0.0], 0)


def put_our_fog(b, name, t, fr):
    for k, fog in enumerate(t.fogs):
        for i, r in enumerate(fog):
            b.set(f"{name}.reg", r, 14 * k + i)
    b.set(f"{name}.frame", fr.C + [fr.s])
    b.set(f"{name}.count", [float(len(t.fogs)), 0.0, 0.0, 0.0])


def put_our_interior_fog(b, name, reg, fr):
    """Our interior set: 12.1's record 0 alone."""
    for i, r in enumerate(reg):
        b.set(f"{name}.reg", r, i)
    b.set(f"{name}.frame", fr.C + [fr.s])
    b.set(f"{name}.count", [1.0, 0.0, 0.0, 0.0])


def fog_to_view(reg, frame):
    """The client's cb5 record: the height plane and the sun direction in view space."""
    v = [list(r) for r in reg]
    up = frame.dir_to_view([0.0, 0.0, 1.0])
    v[2] = up + [frame.C[2] * frame.s + reg[2][3]]
    v[8] = frame.dir_to_view(reg[8][:3]) + [reg[8][3]]
    return v


# ---------------------------------------------------------------------------
# The M2 combiners
# ---------------------------------------------------------------------------

U22, NMFA, U33 = "combiners_uber_2_2", "combiners_uber_2_2_no_mod_fog_alpha", "combiners_uber_3_3"

# M2PixelShader index -> (our entry, retail family, cb1[0].x or None).
PIXEL_SHADERS = {
    0: ("Combiners_Opaque", "combiners_opaque", None),
    1: ("Combiners_Mod", "combiners_mod", None),
    2: ("Combiners_Opaque_Mod", U22, 2),
    3: ("Combiners_Opaque_Mod2x", U22, 3),
    4: ("Combiners_Opaque_Mod2xNA", U22, 4),
    5: ("Combiners_Opaque_Opaque", U22, 5),
    6: ("Combiners_Mod_Mod", NMFA, 6),
    7: ("Combiners_Mod_Mod2x", NMFA, 7),
    8: ("Combiners_Mod_Add", U22, 8),
    9: ("Combiners_Mod_Mod2xNA", U22, 9),
    10: ("Combiners_Mod_AddNA", U22, 10),
    11: ("Combiners_Mod_Opaque", U22, 11),
    12: ("Combiners_Opaque_Mod2xNA_Alpha", NMFA, 12),
    13: ("Combiners_Opaque_AddAlpha", U22, 13),
    14: ("Combiners_Opaque_AddAlpha_Alpha", U22, 14),
    15: ("Combiners_Opaque_Mod2xNA_Alpha_Add", U33, 15),
    16: ("Combiners_Mod_AddAlpha", U22, 16),
    17: ("Combiners_Mod_AddAlpha_Alpha", U22, 17),
    18: ("Combiners_Opaque_Alpha_Alpha", U22, 18),
    19: ("Combiners_Opaque_Mod2xNA_Alpha_3s", U33, 19),
    20: ("Combiners_Opaque_AddAlpha_Wgt", U22, 20),
    21: ("Combiners_Mod_Add_Alpha", U22, 21),
    22: ("Combiners_Opaque_ModNA_Alpha", U22, 22),
    23: ("Combiners_Mod_AddAlpha_Wgt", U22, 23),
    24: ("Combiners_Opaque_Mod_Add_Wgt", U22, 24),
    25: ("Combiners_Opaque_Mod2xNA_Alpha_UnshAlpha", U33, 25),
    26: ("Combiners_Mod_Dual_Crossfade", "combiners_mod_dual_crossfade", None),
    27: ("Combiners_Opaque_Mod2xNA_Alpha_Alpha", U33, 27),
    28: ("Combiners_Mod_Masked_Dual_Crossfade", "combiners_mod_masked_dual_crossfade", None),
    29: ("Combiners_Opaque_Alpha", U22, 29),
    30: ("Guild", "guild", None),
    31: ("Guild_NoBorder", "guild_noborder", None),
    32: ("Guild_Opaque", "guild_opaque", None),
    33: ("Combiners_Mod_Depth", "combiners_mod_depth", None),
    34: ("Illum", "illum", None),
    35: ("Combiners_Mod_Mod_Mod_Const", U33, 35),
    36: ("Combiners_Mod_Mod_Depth", "combiners_mod_mod_depth", None),
}

# Which of the draw's UV sets each of our units reads, where the vertex stage
# hands several units one set: the crossfades' three maps share the first.
UNIT_UV = {26: [0, 0, 0, 0], 28: [0, 0, 0, 1]}

# The permutation bits these families share (combiners_uber_2_2/REPORT.md).
BASE_SLOT = 1 << 9
SOFT_FADE = 1 << 5
SHADOWS = 1 << 3
CLUSTERED = 1 << 2

# s_gxBlend's shader side (M2DrawCtx_SetMaterialConstants): M2 blend -> cb0[24].x,
# which our params.x carries too (M2ShaderBlend).
RETAIL_BM = [1, 2, 0, 0, 0, 0, 0, 4]
# s_fogModeList by M2 blend: 1 the zone's colour, 2 black, 3 white, 4 0.5 grey.
FOG_MODE = [1, 1, 1, 2, 2, 3, 4, 2]
FOG_GREY = {2: 0.0, 3: 1.0, 4: 0.5}

# Cells 12.1 disagrees with until the plan item lands: {case: {(id, blend): item}}.
KNOWN = {}


def _known_all(case, ids, blends, item):
    for i in ids:
        for b in blends:
            KNOWN.setdefault(case, {}).setdefault((i, b), item)





class Situation:
    """One trial's draw, in world terms."""


def draw_situation(rng, pid, soft):
    t = Situation()
    t.pid = pid
    t.frame = fr = Frame(rng)
    t.px = [rng.randrange(0, 2048) + 0.5, rng.randrange(0, 2048) + 0.5]
    t.uv = [[rng.uniform(-2, 2), rng.uniform(-2, 2)] for _ in range(4)]
    t.env = rng.choice([0, 0, 1, 2, 3])
    z = rng.uniform(0.5, 700.0)
    t.pv = [rng.uniform(-z, z), rng.uniform(-z, z) * 0.6, z]
    t.pw = fr.from_view(t.pv)
    # The interpolated normal: not unit, as the sun's N·L takes it raw.
    t.nw = mul(unit(rng), rng.uniform(0.6, 1.0))

    t.blend = rng.randrange(8)
    t.unlit_flag = rng.random() < 0.2
    t.lit = not t.unlit_flag and t.blend not in (5, 6)
    t.fogged = rng.random() < 0.85
    t.fog_mode = FOG_MODE[t.blend] if t.fogged else 0

    # The colour the combiner's `in` is lit from, and the emissive.
    d = [rng.uniform(0, 1.2) for _ in range(3)]
    e = [rng.uniform(0, 0.4) for _ in range(3)] if rng.random() < 0.5 else [0.0] * 3
    if t.blend == 5:
        d, e = [1.0] * 3, [0.0] * 3
    elif t.blend == 6:
        d, e = [0.5] * 3, [0.0] * 3
    t.color = d if t.lit else [min(1.0, max(0.0, x + y)) for x, y in zip(d, e)]
    t.ambient_add = e if t.lit else [0.0] * 3
    t.transp = 1.0 if (t.blend <= 1 and rng.random() < 0.5) else rng.uniform(0.0, 1.0)
    t.weights = [rng.choice([1.0, rng.uniform(0, 1.5)]) for _ in range(4)]
    t.tabard = [[rng.uniform(0, 1) for _ in range(3)] for _ in range(3)]

    # 12.1's opaque lists read the light buffer; nothing else does here.
    t.light_buffer = t.blend <= 1 and t.transp >= 0.99999
    t.lb = {}
    t.sky = [rng.uniform(0, 1.2) for _ in range(3)]
    t.horizon = [rng.uniform(0, 1.2) for _ in range(3)]
    t.ground = [rng.uniform(0, 1.2) for _ in range(3)]
    t.sun_dir = unit(rng)
    t.sun_diffuse = [rng.uniform(0, 1) for _ in range(3)]
    t.sun_pos = add(t.pw, mul(unit(rng), rng.uniform(0, 80) / fr.s))
    t.atten_on = rng.random() < 0.3
    start = rng.uniform(0, 40)
    t.atten_yd = (start, 1.0 / rng.uniform(1, 60))  # start, 1/(end − start), yards

    t.fogs = random_fog_list(rng, fr)
    t.fog_strength = rng.choice([1.0, rng.uniform(0.0, 1.0)])  # AFRA × field 43
    # Fog id 0: an interior WMO doodad's, the interior record alone.
    t.interior_fog = rng.random() < 0.25
    t.interior = random_fog(rng, fr)
    t.fog_grey = FOG_GREY.get(t.fog_mode, 0.0)

    t.soft = soft
    t.soft_scale = rng.uniform(0.05, 3.0)  # per yard
    t.soft_exp = rng.uniform(0.3, 3.0)
    t.scene_depth = t.pv[2] + rng.uniform(-0.5, 3.0)  # yards

    # The shadow's source: 0 none, 1 the mask (t12, the light buffer's route),
    # 2 the cascades in the pixel shader (CLUSTERED, no light buffer).
    t.shadow = 0
    t.k = rng.choice([0.0, 1.0, rng.uniform(0.0, 1.0)])
    t.shadow_texel = [rng.uniform(0.0, 1.0), rng.uniform(0.0, 1.0)]
    t.cascade_rows = random_cascade_rows(rng)
    return t


def random_cascade_rows(rng):
    """cb9: 2-5 cascades' projection rows, bounds and splits, and the filter taps."""
    rows = [[0.0] * 4 for _ in range(47)]
    layers = rng.choice([2, 3, 4, 5])
    for j in range(layers - 1):
        s = 1.0 / rng.uniform(10.0, 200.0)
        for r in range(3):
            rows[6 * j + r] = [rng.uniform(-s, s) for _ in range(3)] + [rng.uniform(-0.8, 0.8)]
        rows[6 * j + 2][3] = rng.uniform(0.2, 0.8)
        rows[6 * j + 3] = [rng.uniform(-1e-3, 1e-3) for _ in range(3)] + [1.0]
        rows[6 * j + 4] = [rng.uniform(0.0, 0.4), rng.uniform(0.0, 0.4), rng.uniform(0.6, 1.0),
                           rng.uniform(0.6, 1.0)]
        rows[6 * j + 5] = [[20.0, 60.0, 180.0, 540.0][j], rng.uniform(5.0, 200.0), 0.0, 0.0]
    for r in range(6):
        rows[6 * (layers - 1) + r] = list(rows[r])
    for r in range(30, 32):
        rows[r] = [rng.uniform(-2e-3, 2e-3) for _ in range(4)]
    rows[46] = [layers, 1, 0, 0]  # ints
    return rows


def set_shadow(t, rng):
    """The combiners case's shadow axis, with the light route it implies."""
    t.shadow = rng.choice([0, 0, 1, 2])
    if t.shadow == 1:
        t.light_buffer = True
    elif t.shadow == 2:
        t.light_buffer = False


def light_buffer_texel(t):
    rng = random.Random(f"lb:{t.px}:{t.pv}")
    return lambda x, y: [rng.uniform(0, 1.5) for _ in range(3)] + [1.0]


def bind_ours(t, prog):
    b = Ours(prog.layout)
    fr = t.frame
    b.matrix("pass.view", fr.our_view())
    b.set("pass.cameraPosWS", fr.C + [0.0])
    put_our_fog(b, "pass.fog", t, fr)
    put_our_interior_fog(b, "pass.interiorFog", t.interior, fr)
    b.set("pass.viewAxis", fr.f + [-dot(fr.C, fr.f)])
    b.set("pass.clusterCount", [0.0, 0.0, 0.0, 0.0])
    b.set("draw.fogSource", [1.0 if t.interior_fog else 0.0, 0.0, 0.0, 0.0])

    b.set("draw.elementColor", t.color + [t.transp])
    b.set("draw.unitWeights", t.weights)
    for k in range(3):
        b.set("draw.tabard", t.tabard[k] + [1.0], k)
    b.set("draw.params", [float(RETAIL_BM[t.blend]), float(t.fog_mode), 1.0 if t.lit else 0.0,
                          float(t.env)])
    add_ = t.ambient_add
    b.set("draw.light.sky", add(t.sky, add_) + [0.0])
    b.set("draw.light.horizon", add(t.horizon, add_) + [0.0])
    b.set("draw.light.ground", add(t.ground, add_) + [0.0])
    b.set("draw.light.direction", t.sun_dir + [0.0])
    b.set("draw.light.position", t.sun_pos + [0.0])
    start_u, inv_u = t.atten_yd[0] / fr.s, t.atten_yd[1] * fr.s
    b.set("draw.light.attenuation", [start_u, inv_u, 1.0 if t.atten_on else 0.0, 0.0])
    b.set("draw.light.diffuse", t.sun_diffuse + [0.0])
    b.set("draw.vertexMode", [0.0, 1.0 if t.light_buffer else 0.0, float(t.pid), float(t.shadow)])
    b.set("pass.aoParams", [t.k, 0.0, 0.0, 0.0])
    for r, row in enumerate(t.cascade_rows):
        b.set("pass.shadowRows", row, r)
    b.set("draw.soft", [1.0 if t.soft else 0.0, t.soft_scale * fr.s, t.soft_exp, t.fog_strength])

    uv = [t.uv[k] for k in UNIT_UV.get(t.pid, [0, 1, 2, 3])]
    sem = {
        ("SV_POSITION", 0): [f2b(t.px[0]), f2b(t.px[1]), f2b(0.5), f2b(1.0)],
        ("COLOR", 0): [f2b(x) for x in t.color + [t.transp]],
        ("TEXCOORD", 0): [f2b(x) for x in uv[0] + uv[1]],
        ("TEXCOORD", 1): [f2b(x) for x in uv[2] + uv[3]],
        ("TEXCOORD", 2): [f2b(x) for x in t.pw] + [0],
        ("TEXCOORD", 3): [f2b(x) for x in t.nw] + [0],
    }
    slots = {0: ("tex0", "uv"), 1: ("tex1", "uv"), 2: ("tex2", "uv"), 3: ("tex3", "uv"),
             4: ("depth", "px"), 5: ("lightbuffer", "px"), 6: ("shadowmask", "px"),
             7: ("cascades", "cmp")}
    return sem, b.slots, slots


def bind_retail(t, prog):
    b = Blocks()
    fr = t.frame
    nv = fr.dir_to_view(t.nw)
    up = fr.dir_to_view([0.0, 0.0, 1.0])

    put_retail_fog(b, t, fr)
    b.put(0, 5, [t.transp, float(t.env), 0.0, 0.0])
    b.put(0, 6, t.weights)
    b.put(0, 22, t.weights)
    for k in range(3):
        b.put(0, 10 + k, t.tabard[k] + [1.0])
    b.put(0, 23, [t.soft_scale, t.soft_exp, t.fog_strength, 0.0])
    b.put(0, 24, [RETAIL_BM[t.blend], 1 if t.lit else 0, 0, 0])
    if PIXEL_SHADERS[t.pid][2] is not None:
        b.put(1, 0, [PIXEL_SHADERS[t.pid][2], 0, 0, 0])

    b.put(5, 168, [1.0, 1.0, 0.0, 0.0])
    b.put(5, 169, [1.0, 1.0, 0.0, 0.0])
    b.put(5, 172, up + [0.0])
    b.put(6, 1, [1.0, 1.0, 0.0, 0.0])

    add_ = t.ambient_add
    b.put(8, 0, add(t.sky, add_) + [0.0])
    b.put(8, 1, add(t.horizon, add_) + [0.0])
    b.put(8, 2, add(t.ground, add_) + [0.0])
    b.put(8, 3, fr.dir_to_view(t.sun_dir) + [0.0])
    b.put(8, 4, fr.to_view(t.sun_pos) + [0.0])
    b.put(8, 5, [t.atten_yd[0], t.atten_yd[1], 1.0 if t.atten_on else 0.0, 0.0])
    b.put(8, 6, t.sun_diffuse + [0.0])
    b.put(8, 7, [min(x, 1.0) for x in t.sun_diffuse] + [0.0])
    b.put(8, 8, [0.0, 0.0, t.k, 0.0])
    b.put(8, 10, up + [0.0])
    for r, row in enumerate(t.cascade_rows):
        b.put(9, r, row)

    sem = {
        ("SV_POSITION", 0): [f2b(t.px[0]), f2b(t.px[1]), f2b(0.5), f2b(1.0)],
        ("COLOR", 0): [f2b(x * 0.5) for x in t.color] + [f2b(1.0)],
        ("COLOR", 2): [f2b(1.0), 0, 0, 0],
        ("TEXCOORD", 0): [f2b(x) for x in t.pv] + [f2b(0.0)],
        ("TEXCOORD", 1): [f2b(x) for x in nv] + [f2b(0.0)],
        ("TEXCOORD", 2): [f2b(x) for x in t.uv[0]] + [0, 0],
        ("TEXCOORD", 3): [f2b(x) for x in t.uv[1]] + [0, 0],
        ("TEXCOORD", 4): [f2b(x) for x in t.uv[2]] + [0, 0],
        ("TEXCOORD", 5): [f2b(x) for x in t.uv[3]] + [0, 0],
    }
    slots = {0: ("tex0", "uv"), 1: ("tex1", "uv"), 2: ("tex2", "uv"), 3: ("tex3", "uv"),
             6: ("cascades", "cmp"), 10: ("depth", "px"), 11: ("lightbuffer", "px"),
             12: ("shadowmask", "px")}
    return sem, b.slots, slots


def screens_for(t):
    lb_rng = random.Random(f"lb:{t.px}:{t.pv}")
    lb = [lb_rng.uniform(0, 1.5) for _ in range(3)] + [1.0]
    fr = t.frame
    return {
        "shadowmask": lambda x, y: t.shadow_texel + [1.0, 1.0],
        "lightbuffer": (lambda x, y: lb) if t.light_buffer else (lambda x, y: [0.0] * 4),
        # yards for 12.1's copy, renderer units for ours: resolved per program
        "depth": None,
    }


_ZERO_ROWS = [[0, 0, 0, 0] for _ in range(Blocks.ROWS)]


def run_program(prog, sem, cbufs, slots, screens):
    # a block the draw leaves unwritten reads as zeros (cb7 without lightning)
    cbufs = {k: cbufs.get(k, _ZERO_ROWS) for k in range(14)}
    inputs = map_inputs(prog, sem)
    return execute(prog, inputs, cbufs, texture=MaskTexels(slots, screens), deriv_scale=0.0)


def compare_outputs(a, b, ours_reg=0, retail_reg=0, flip_z=False):
    """Worst relative difference of our ``ours_reg`` against retail's ``retail_reg``.

    ``flip_z`` turns a packed view-space z of ours (−z forward) into 12.1's.
    """
    worst, where = 0.0, None
    for k in range(4):
        x, y = a.f(ours_reg, k), b.f(retail_reg, k)
        if flip_z and k == 2:
            x = 1.0 - x
        if math.isnan(x) and math.isnan(y):
            continue
        d = math.inf if (math.isnan(x) or math.isnan(y)) else abs(x - y) / max(1.0, abs(x), abs(y))
        if d > worst:
            worst, where = d, ("xyzw"[k], x, y)
    return worst, where


# Per case: our entry for an ID (None = the combiner's own), the retail slot bits,
# and which retail target ours is compared with. A case naming a family runs that
# one retail program at that slot, once.
PREPASS = 1 << 4
CASES = {
    "combiners": {"entry": None, "slot": 0, "retail_reg": 0, "flip_z": False},
    # 12.1's prepass: our normal target against its SV_Target1, the packed normal.
    "prepass": {"entry": "Normal", "slot": PREPASS, "retail_reg": 1, "flip_z": True},
    # An opaque batch's prepass, Model2PrepassOpaque: prepassmodel2 without the dither.
    "prepass_opaque": {"entry": "PrepassOpaque", "slot": 0, "retail_reg": 1, "flip_z": True,
                       "family": "prepassmodel2"},
    "projected": None,  # its own situation: run_projected
    "vertex": None,     # its own situation: run_vertex
    "shadow": None,     # its own situation: run_shadow
    "shadowmask": None, # its own situation: run_shadowmask
    "assao": None,      # its own situation: run_assao
    "wmo": None,        # its own situation: run_wmo, and the two below
    "wmo_prepass": None,
    "wmo_prepass_opaque": None,
    "wmo_vertex": None,  # its own situation: run_wmo_vertex
    "liquid": None,  # run_liquid: pixel/water and pixel/magma
    "liquid_vertex": None,  # run_liquid_vertex
    "detail": None,  # run_detail: pixel/detaildoodad's WMO permutations
    "detail_vertex": None,  # run_detail_vertex
}


def run_combiners(args, retail, ours_dir, fxc, work):
    case = CASES[args.case]
    ids = sorted(PIXEL_SHADERS) if not args.ids else [int(x) for x in args.ids.split(",")]
    if "family" in case:
        ids = ids[:1]
    ours_cache = {}
    cells = {}
    for pid in ids:
        entry, family, _ = PIXEL_SHADERS[pid]
        entry = case["entry"] or entry
        family = case.get("family", family)
        if family not in retail:
            continue
        if entry not in ours_cache:
            ours_cache[entry] = OurProgram(fxc, ours_dir / f"kM2Ps_{entry}.dxbc", work)
        ours = ours_cache[entry]
        for trial in range(args.trials):
            seed = zlib.crc32(f"{args.case}:{pid}:{trial}".encode())
            rng = random.Random(seed)
            soft = rng.random() < 0.25 and not case["slot"] and "family" not in case
            t = draw_situation(rng, pid, soft)
            slot = case["slot"] if "family" in case else BASE_SLOT | (SOFT_FADE if soft else 0) | case["slot"]
            if args.case == "combiners":
                set_shadow(t, rng)
                slot |= (SHADOWS if t.shadow else 0) | (CLUSTERED if t.shadow == 2 else 0)
            gold = retail[family].program(slot)

            screens = screens_for(t)
            s_o, cb_o, sl_o = bind_ours(t, ours)
            s_r, cb_r, sl_r = bind_retail(t, gold)
            fr = t.frame
            so = dict(screens)
            sr = dict(screens)
            so["depth"] = lambda x, y, d=t.scene_depth / fr.s: [d] * 4
            sr["depth"] = lambda x, y, d=t.scene_depth: [d] * 4
            out_o = run_program(ours.program, s_o, cb_o, sl_o, so)
            out_r = run_program(gold, s_r, cb_r, sl_r, sr)

            cell = cells.setdefault((pid, t.blend), {"trials": 0, "fail": 0, "worst": 0.0,
                                                     "where": None, "seed": None})
            cell["trials"] += 1
            bad = False
            if out_o.discarded != out_r.discarded:
                bad = True
                where = ("discard", out_o.discarded, out_r.discarded)
                worst = math.inf
            elif not out_o.discarded:
                worst, where = compare_outputs(out_o, out_r, 0, case["retail_reg"], case["flip_z"])
                bad = worst > args.tol
            if bad:
                cell["fail"] += 1
                if worst >= cell["worst"]:
                    cell["worst"], cell["where"], cell["seed"] = worst, where, trial
    return cells


# ---------------------------------------------------------------------------
# The projected batch (proj_*_single_texture on its receivers, the ground here)
# ---------------------------------------------------------------------------

# Our program kind -> the retail family. The two- and three-texture programs
# read coordinates the vertex stage transforms, which this pixel-only case skips.
PROJ_FAMILIES = {1: "proj_opaque_single_texture", 4: "proj_add_single_texture"}
PROJ_BASE, PROJ_KEYED = 2, 3  # permutations: plain, and the alpha key's


def draw_projected(rng, program):
    t = Situation()
    t.program = program
    t.frame = fr = Frame(rng)
    t.px = [rng.randrange(0, 2048) + 0.5, rng.randrange(0, 2048) + 0.5]
    z = rng.uniform(0.5, 600.0)
    t.pv = [rng.uniform(-z, z), rng.uniform(-z, z) * 0.6, z]
    t.pw = fr.from_view(t.pv)
    # The planar map, per renderer unit: u, v and the height through the projector.
    t.plane_u = [rng.uniform(-0.05, 0.05) for _ in range(3)]
    t.plane_v = [rng.uniform(-0.05, 0.05) for _ in range(3)]
    t.plane_w = [0.0, 0.0, rng.uniform(0.001, 0.05)]
    t.uv = [dot(t.plane_u, t.pw) + 0.0, dot(t.plane_v, t.pw) + 0.0]
    t.plane_uw = rng.uniform(-3, 3) - t.uv[0] + rng.uniform(-2, 2)
    t.plane_vw = rng.uniform(-3, 3) - t.uv[1] + rng.uniform(-2, 2)
    t.uv = [t.uv[0] + t.plane_uw, t.uv[1] + t.plane_vw]
    # w around the projector's span, often inside it, sometimes past either end
    t.w = rng.choice([rng.uniform(0.0, 1.0), rng.uniform(-0.2, 1.2)])
    t.plane_ww = t.w - dot(t.plane_w, t.pw)

    t.blend = rng.randrange(8)
    t.lit = rng.random() >= 0.2 and t.blend not in (5, 6)
    t.fogged = rng.random() < 0.85
    t.fog_mode = FOG_MODE[t.blend] if t.fogged else 0
    t.color = [int(rng.uniform(0, 1) * 255) / 255.0 for _ in range(3)]
    t.alpha = 1.0 if rng.random() < 0.3 else rng.uniform(0.0, 1.0)
    t.ambient_add = [rng.uniform(0, 0.4) for _ in range(3)] if t.lit and rng.random() < 0.5 else [0.0] * 3
    t.sky = [rng.uniform(0, 1.2) for _ in range(3)]
    t.horizon = [rng.uniform(0, 1.2) for _ in range(3)]
    t.ground = [rng.uniform(0, 1.2) for _ in range(3)]
    t.sun_dir = unit(rng)
    t.sun_diffuse = [rng.uniform(0, 1) for _ in range(3)]
    t.sun_pos = add(t.pw, mul(unit(rng), rng.uniform(0, 80) / fr.s))
    t.atten_on = rng.random() < 0.3
    t.atten_yd = (rng.uniform(0, 40), 1.0 / rng.uniform(1, 60))
    t.fogs = random_fog_list(rng, fr)
    t.fog_grey = FOG_GREY.get(t.fog_mode, 0.0)
    t.fog_strength = rng.choice([1.0, rng.uniform(0.0, 1.0)])
    return t


def bind_ours_projected(t, prog):
    b = Ours(prog.layout)
    fr = t.frame
    b.set("proj.planeU", t.plane_u + [t.plane_uw])
    b.set("proj.planeV", t.plane_v + [t.plane_vw])
    b.set("proj.planeW", t.plane_w + [t.plane_ww])
    b.set("proj.color", t.color + [t.alpha])
    b.set("proj.params", [float(t.program), 1.0 if t.lit else 0.0, float(RETAIL_BM[t.blend]), 0.0])
    add_ = t.ambient_add
    b.set("proj.light.sky", add(t.sky, add_) + [0.0])
    b.set("proj.light.horizon", add(t.horizon, add_) + [0.0])
    b.set("proj.light.ground", add(t.ground, add_) + [0.0])
    b.set("proj.light.direction", t.sun_dir + [0.0])
    b.set("proj.light.position", t.sun_pos + [0.0])
    b.set("proj.light.attenuation", [t.atten_yd[0] / fr.s, t.atten_yd[1] * fr.s,
                                     1.0 if t.atten_on else 0.0, 0.0])
    b.set("proj.light.diffuse", t.sun_diffuse + [0.0])
    b.set("proj.fogMode", [float(t.fog_mode), 0.0, t.fog_strength, 0.0])
    put_our_fog(b, "proj.fog", t, fr)
    sem = {("SV_POSITION", 0): [f2b(t.px[0]), f2b(t.px[1]), f2b(0.5), f2b(1.0)],
           ("TEXCOORD", 0): [f2b(x) for x in t.pw] + [0]}
    return sem, b.slots, {0: ("tex0", "uv")}


def bind_retail_projected(t, prog):
    b = Blocks()
    fr = t.frame
    up = fr.dir_to_view([0.0, 0.0, 1.0])
    put_retail_fog(b, t, fr)
    b.put(0, 5, [t.alpha, 0.0, 0.0, 0.0])
    b.put(0, 23, [0.0, 0.0, t.fog_strength, 0.0])
    b.put(0, 24, [RETAIL_BM[t.blend], 1 if t.lit else 0, 0, 0])
    b.put(5, 172, up + [0.0])
    b.put(6, 1, [1.0, 1.0, 0.0, 0.0])
    add_ = t.ambient_add
    b.put(8, 0, add(t.sky, add_) + [0.0])
    b.put(8, 1, add(t.horizon, add_) + [0.0])
    b.put(8, 2, add(t.ground, add_) + [0.0])
    b.put(8, 3, fr.dir_to_view(t.sun_dir) + [0.0])
    b.put(8, 4, fr.to_view(t.sun_pos) + [0.0])
    b.put(8, 5, [t.atten_yd[0], t.atten_yd[1], 1.0 if t.atten_on else 0.0, 0.0])
    b.put(8, 6, t.sun_diffuse + [0.0])
    b.put(8, 7, [min(x, 1.0) for x in t.sun_diffuse] + [0.0])
    b.put(8, 8, [0.0, 0.0, 1.0, 0.0])
    b.put(8, 10, up + [0.0])
    sem = {
        ("SV_POSITION", 0): [f2b(t.px[0]), f2b(t.px[1]), f2b(0.5), f2b(1.0)],
        ("COLOR", 0): [f2b(x * 0.5) for x in t.color] + [f2b(1.0)],
        ("COLOR", 2): [f2b(1.0)] * 4,
        ("TEXCOORD", 0): [f2b(x) for x in t.pv] + [f2b(0.0)],
        ("TEXCOORD", 1): [f2b(x) for x in up] + [f2b(1.0)],
        ("TEXCOORD", 2): [f2b(x) for x in t.uv] + [0, 0],
        ("TEXCOORD", 3): [f2b(t.w), 0, 0, 0],
    }
    return sem, b.slots, {0: ("tex0", "uv")}


def run_projected(args, retail, ours_dir, fxc, work):
    ours = OurProgram(fxc, ours_dir / "kM2ProjectedPS.dxbc", work)
    cells = {}
    for program, family in sorted(PROJ_FAMILIES.items()):
        if family not in retail:
            continue
        for trial in range(args.trials):
            rng = random.Random(zlib.crc32(f"projected:{program}:{trial}".encode()))
            t = draw_projected(rng, program)
            slot = PROJ_KEYED if t.blend == 1 else PROJ_BASE
            gold = retail[family].program(slot)
            s_o, cb_o, sl_o = bind_ours_projected(t, ours)
            s_r, cb_r, sl_r = bind_retail_projected(t, gold)
            out_o = run_program(ours.program, s_o, cb_o, sl_o, {})
            out_r = run_program(gold, s_r, cb_r, sl_r, {})
            cell = cells.setdefault((program, t.blend), {"trials": 0, "fail": 0, "worst": 0.0,
                                                         "where": None, "seed": None})
            cell["trials"] += 1
            if out_o.discarded != out_r.discarded:
                worst, where = math.inf, ("discard", out_o.discarded, out_r.discarded)
            elif out_o.discarded:
                continue
            else:
                worst, where = compare_outputs(out_o, out_r)
            if worst > args.tol:
                cell["fail"] += 1
                if worst >= cell["worst"]:
                    cell["worst"], cell["where"], cell["seed"] = worst, where, trial
    return cells


# ---------------------------------------------------------------------------
# The shadow map's caster (shadowmapsl: alpha test + 2 · fading)
# ---------------------------------------------------------------------------

def run_shadow(args, retail, ours_dir, fxc, work):
    ours = OurProgram(fxc, ours_dir / "kM2Ps_Shadow.dxbc", work)
    cells = {}
    if "shadowmapsl" not in retail:
        return cells
    # Eight times the trials: the texels plateau at 0 and 1, and the alpha test
    # is only told apart by the few that land near 128/255.
    for trial in range(args.trials * 8):
        rng = random.Random(zlib.crc32(f"shadow:{trial}".encode()))
        alpha_test = rng.random() < 0.5
        fade = 1.0 if rng.random() < 0.3 else rng.uniform(0.0, 1.0)
        fading = fade < 0.999
        px = [rng.randrange(0, 2048) + 0.5, rng.randrange(0, 2048) + 0.5]
        light = [rng.uniform(-40, 40), rng.uniform(-40, 40), rng.uniform(0.0, 0.3)]
        uv = [rng.uniform(-2, 2), rng.uniform(-2, 2)]
        slot = (1 if alpha_test else 0) + (2 if fading else 0)
        gold = retail["shadowmapsl"].program(slot)
        sem = {("SV_POSITION", 0): [f2b(px[0]), f2b(px[1]), f2b(0.5), f2b(1.0)],
               ("TEXCOORD", 0): [f2b(x) for x in light] + [f2b(1.0)],
               ("TEXCOORD", 1): [f2b(x) for x in uv] + [0, 0]}
        b_o = Ours(ours.layout)
        b_o.set("draw.params", [fade, 1.0 if alpha_test else 0.0, 1.0 if fading else 0.0, 0.0])
        b_r = Blocks()
        b_r.put(1, 0, [fade, 0.0, 0.0, 0.0])
        runs = []
        for prog, blocks in ((ours.program, b_o), (gold, b_r)):
            cbufs = {k: blocks.slots.get(k, _ZERO_ROWS) for k in range(14)}
            # The dither's face normal is a derivative: the interpreter's stand-in
            # keys on the value alone, so both see the same gradient.
            runs.append(execute(prog, map_inputs(prog, sem), cbufs,
                                texture=Texels({0: ("tex0", "uv")}, {}), deriv_scale=1.0))
        cell = cells.setdefault((slot, 0), {"trials": 0, "fail": 0, "worst": 0.0, "where": None,
                                            "seed": None})
        cell["trials"] += 1
        if runs[0].discarded != runs[1].discarded:
            cell["fail"] += 1
            cell["worst"], cell["where"], cell["seed"] = math.inf, ("discard", runs[0].discarded,
                                                                     runs[1].discarded), trial
    return cells


# ---------------------------------------------------------------------------
# The shadow mask (pixel/shadowmask): 12.1's view space and yards on its side,
# the prepass's conventions on ours, one cb1 for both
# ---------------------------------------------------------------------------

class MaskTexels(Texels):
    """Texels whose cascade compare is a smooth function of (u, v, layer, reference),
    so a wrong bias, layer or tap moves the result."""

    def sample_compare(self, slot, coords, ref):
        x = (math.sin(coords[0] * 23.0 + coords[2] * 1.7) + math.sin(coords[1] * 19.0 - coords[2] * 0.9) +
             math.sin(ref * 13.0))
        return 0.5 + 0.5 * math.sin(x)


def draw_mask(rng):
    t = Situation()
    t.px = [rng.randrange(0, 1024) + 0.5, rng.randrange(0, 1024) + 0.5]
    t.k = rng.choice([100.0, 17.0])
    t.normal = unit(rng)
    t.exterior = rng.choice([1.0, 1.0, 0.0, rng.uniform(0.0, 1.0)])
    t.depth = rng.choice([rng.uniform(0.5, 25.0), rng.uniform(15.0, 70.0), rng.uniform(50.0, 200.0),
                          rng.uniform(150.0, 600.0), 1000.0])
    t.ao = rng.uniform(0.0, 1.0)
    t.ray = [rng.uniform(-1.0, 1.0), rng.uniform(-0.6, 0.6), 1.0]
    rows = [[0.0] * 4 for _ in range(50)]
    t.layers = rng.choice([2, 3, 4, 5])
    splits = [20.0, 60.0, 180.0, 540.0]
    for j in range(t.layers - 1):
        s = 1.0 / rng.uniform(10.0, 200.0)
        for r in range(3):
            rows[6 * j + r] = [rng.uniform(-s, s) for _ in range(3)] + [rng.uniform(-0.8, 0.8)]
        rows[6 * j + 2][3] = rng.uniform(0.2, 0.8)
        rows[6 * j + 3] = [rng.uniform(-1e-3, 1e-3) for _ in range(3)] + [1.0]
        rows[6 * j + 4] = [rng.uniform(0.0, 0.4), rng.uniform(0.0, 0.4), rng.uniform(0.6, 1.0),
                           rng.uniform(0.6, 1.0)]
        rows[6 * j + 5] = [splits[j], rng.uniform(5.0, 200.0), 0.0, 0.0]
    for r in range(6):  # the interior layer copies cascade 0
        rows[6 * (t.layers - 1) + r] = list(rows[r])
    for r in range(30, 46):
        rows[r] = [rng.uniform(-2e-3, 2e-3) for _ in range(4)]
    t.rows = rows
    t.ints46 = [t.layers, 1]
    t.row47 = [1.0 if rng.random() < 0.5 else 0.0, 0.0, 1.0 if rng.random() < 0.5 else 0.0, 0.0]
    t.taps = rng.choice([5, 32])
    t.light = unit(rng)
    t.clouds = [[rng.uniform(-0.05, 0.05) for _ in range(4)] for _ in range(2)]
    for _ in range(3):
        t.clouds.append([rng.choice([0.0, rng.uniform(0.0, 1.0)]), rng.uniform(0.01, 0.2),
                         rng.uniform(-5.0, 5.0), rng.uniform(-5.0, 5.0)])
    return t


def run_shadowmask(args, retail, ours_dir, fxc, work):
    ours = OurProgram(fxc, ours_dir / "kWowShadowMaskPS.dxbc", work)
    cells = {}
    if "shadowmask" not in retail:
        return cells
    gold = retail["shadowmask"].program(0)
    for trial in range(args.trials * 4):
        rng = random.Random(zlib.crc32(f"shadowmask:{trial}".encode()))
        t = draw_mask(rng)
        n = t.normal
        packed = [x * 0.5 + 0.5 for x in n]
        screens = {
            "normals": lambda x, y, v=packed + [t.exterior]: v,
            "normals_ours": lambda x, y, v=[packed[0], packed[1], 1.0 - packed[2], t.exterior]: v,
            "depth": lambda x, y, d=t.depth: [d] * 4,
            "depth_ours": lambda x, y, d=t.depth * t.k: [d] * 4,
            "ao": lambda x, y, a=t.ao: [a] * 4,
        }
        # retail: t0 normals, t1 depth, t2 AO, t5 cascades, t6-t8 clouds; ours t0-t6 in that order
        slots_r = {0: ("normals", "px"), 1: ("depth", "px"), 2: ("ao", "px"), 5: ("cascades", "cmp"),
                   6: ("tex7", "uv"), 7: ("tex8", "uv"), 8: ("tex9", "uv")}
        slots_o = {0: ("normals_ours", "px"), 1: ("depth_ours", "px"), 2: ("ao", "px"),
                   3: ("cascades", "cmp"), 4: ("tex7", "uv"), 5: ("tex8", "uv"), 6: ("tex9", "uv")}
        b_r = Blocks()
        b_o = Ours(ours.layout)
        for r in range(46):
            b_r.put(1, r, t.rows[r])
            b_o.set("mask.cb1", t.rows[r], r)
        b_r.put(1, 46, t.ints46)
        b_o.set("mask.cb1", t.ints46, 46)
        b_r.put(1, 47, t.row47)
        b_o.set("mask.cb1", t.row47, 47)
        b_r.put(1, 48, [t.taps])
        b_o.set("mask.cb1", [t.taps], 48)
        b_r.put(1, 49, t.light + [0.0])
        b_o.set("mask.cb1", t.light + [0.0], 49)
        for r, row in enumerate(t.clouds):
            b_r.put(2, r, row)
            b_o.set("mask.cb2", row, r)
        b_o.set("mask.ray", [1.0, 1.0, t.k, 0.0])
        sem_r = {("SV_POSITION", 0): [f2b(t.px[0]), f2b(t.px[1]), f2b(0.5), f2b(1.0)],
                 ("TEXCOORD", 0): [f2b(t.px[0]), f2b(t.px[1]), 0, 0],
                 ("TEXCOORD", 1): [f2b(x) for x in t.ray] + [0]}
        sem_o = {("SV_POSITION", 0): [f2b(t.px[0]), f2b(t.px[1]), f2b(0.5), f2b(1.0)],
                 ("TEXCOORD", 0): [f2b(x) for x in t.ray] + [0]}
        outs = []
        for prog, blocks, sem, slots in ((ours.program, b_o, sem_o, slots_o), (gold, b_r, sem_r, slots_r)):
            cbufs = {k: blocks.slots.get(k, _ZERO_ROWS) for k in range(14)}
            outs.append(execute(prog, map_inputs(prog, sem), cbufs, texture=MaskTexels(slots, screens),
                                deriv_scale=0.0))
        cell = cells.setdefault((t.taps, int(t.exterior == 1.0)), {"trials": 0, "fail": 0, "worst": 0.0,
                                                                  "where": None, "seed": None})
        cell["trials"] += 1
        worst, where = compare_outputs(outs[0], outs[1])
        if worst > args.tol:
            cell["fail"] += 1
            if worst >= cell["worst"]:
                cell["worst"], cell["where"], cell["seed"] = worst, where, trial
    return cells


# ---------------------------------------------------------------------------
# The M2 vertex stage
# ---------------------------------------------------------------------------

# Our entry -> (retail family, the units whose coordinates a pixel stage reads,
# whether it edge-fades, 12.1's matrix slots as sub_1418FCFC0 fills them). Env
# units are the pixel stage's business, but Diffuse_EdgeFade_Env's (0, 0) is read.
VERTEX_SHADERS = {
    "Diffuse_T1": ("diffuse_t1", [0], False, (0, None)),
    "Diffuse_Env": ("diffuse_env", [], False, (None, None)),
    "Diffuse_T1_T2": ("diffuse_t1_t2", [0, 1], False, (0, 1)),
    "Diffuse_T1_Env": ("diffuse_t1_env", [0], False, (0, None)),
    "Diffuse_Env_T1": ("diffuse_env_t1", [1], False, (0, None)),
    "Diffuse_Env_Env": ("diffuse_env_env", [], False, (None, None)),
    "Diffuse_T1_Env_T1": ("diffuse_t1_env_t1", [0, 2], False, (0, None)),
    "Diffuse_T1_T1": ("diffuse_t1_t1", [0, 1], False, (0, None)),
    "Diffuse_EdgeFade_T1": ("diffuse_edgefade_t1", [0], True, (0, None)),
    "Diffuse_T2": ("diffuse_t2", [0], False, (None, 0)),
    "Diffuse_T1_Env_T2": ("diffuse_t1_env_t2", [0, 2], False, (0, 2)),
    "Diffuse_EdgeFade_T1_T2": ("diffuse_edgefade_t1_t2", [0, 1], True, (0, 1)),
    "Diffuse_EdgeFade_Env": ("diffuse_edgefade_env", [0], True, (0, None)),
    "Diffuse_T1_T2_T1": ("diffuse_t1_t2_t1", [0, 1, 2], False, (0, 1)),
    "Diffuse_T1_T2_T3": ("diffuse_t1_t2_t3", [0, 1], False, (0, 1)),
}
# static, not instanced, no clip plane, COLOR0 = cb0[7]·½
VS_SLOT = 4


def rotation(rng):
    a = unit(rng)
    b = normalize(sub(unit(rng), mul(a, dot(unit(rng), a))))
    b = normalize(sub(b, mul(a, dot(b, a))))
    return [a, b, cross(a, b)]  # rows


def draw_vertex(rng):
    t = Situation()
    t.frame = fr = Frame(rng)
    # the model: yards, rotated and placed in the world (renderer units)
    t.rot = rotation(rng)
    z = rng.uniform(5.0, 400.0)
    t.origin = fr.from_view([rng.uniform(-z, z), rng.uniform(-z, z) * 0.6, z])
    t.p = [rng.uniform(-5, 5) for _ in range(3)]
    t.n = mul(unit(rng), 1.0)
    t.uv = [[rng.uniform(-2, 2), rng.uniform(-2, 2)] for _ in range(3)]
    t.slots = [[[rng.uniform(-1.5, 1.5) for _ in range(3)] for _ in range(2)] for _ in range(2)]
    t.color = [rng.uniform(0, 1.2) for _ in range(3)]
    t.edge = rng.choice([[0.72, 0.385, 1.22],
                         [rng.uniform(0.3, 1.0), rng.uniform(0.0, 0.5), rng.uniform(0.2, 3.0)]])
    return t


def model_to_world(t, v, point):
    r = t.rot
    w = [dot([r[0][i], r[1][i], r[2][i]], v) for i in range(3)]  # Rᵀ·v
    return add(t.origin, mul(w, 1.0 / t.frame.s)) if point else w


def bind_ours_vertex(t, prog):
    b = Ours(prog.layout)
    fr = t.frame
    # our world: model yards to renderer units; mul(float4(p, 1), W)
    m = [[0.0] * 4 for _ in range(4)]
    for i in range(3):
        e = [0.0, 0.0, 0.0]
        e[i] = 1.0
        col = model_to_world(t, e, False)
        for j in range(3):
            m[i][j] = col[j] / fr.s
    for j in range(3):
        m[3][j] = t.origin[j]
    m[3][3] = 1.0
    b.matrix("draw.world", m)
    b.matrix("pass.view", fr.our_view())
    b.set("pass.cameraPosWS", fr.C + [0.0])
    for k, name in ((0, "draw.texMtx0"), (1, "draw.texMtx1")):
        r0, r1 = t.slots[k]
        b.matrix(name, [[r0[0], r1[0], 0.0, 0.0], [r0[1], r1[1], 0.0, 0.0],
                        [0.0, 0.0, 1.0, 0.0], [r0[2], r1[2], 0.0, 1.0]])
    b.set("draw.elementColor", t.color + [1.0])
    b.set("draw.edgeFade", t.edge + [0.0])
    b.set("draw.vertexMode", [0.0, 0.0, 0.0, 0.0])
    b.set("bones.rows", [1.0, 0.0, 0.0, 0.0], 0)
    b.set("bones.rows", [0.0, 1.0, 0.0, 0.0], 1)
    b.set("bones.rows", [0.0, 0.0, 1.0, 0.0], 2)
    sem = {
        ("POSITION", 0): [f2b(x) for x in t.p] + [f2b(1.0)],
        ("NORMAL", 0): [f2b(x) for x in t.n] + [0],
        ("TEXCOORD", 0): [f2b(x) for x in t.uv[0] + t.uv[1]],
        ("BLENDWEIGHT", 0): [f2b(1.0), 0, 0, 0],
        ("BLENDINDICES", 0): [0, 0, 0, 0],
    }
    return sem, b.slots


def bind_retail_vertex(t, prog):
    b = Blocks()
    fr = t.frame
    # model yards straight to view yards, as the world rows; the view rows identity
    origin_v = fr.to_view(t.origin)
    axes = [fr.dir_to_view(model_to_world(t, e, False)) for e in ([1, 0, 0], [0, 1, 0], [0, 0, 1])]
    for i in range(3):
        b.put(0, 15 + i, [axes[0][i], axes[1][i], axes[2][i], origin_v[i]])
        row = [0.0, 0.0, 0.0, 0.0]
        row[i] = 1.0
        b.put(0, 12 + i, row)
    b.put(0, 1, [0.0, 0.0, 0.0, 0.0])
    b.put(0, 2, [0.0, 0.0, 0.0, 0.0])
    for k in range(2):
        r0, r1 = t.slots[k]
        b.put(0, 3 + 2 * k, [r0[0], r0[1], 0.0, r0[2]])
        b.put(0, 4 + 2 * k, [r1[0], r1[1], 0.0, r1[2]])
    b.put(0, 7, t.color + [1.0])
    b.put(1, 0, t.edge + [0.0])
    for i in range(4):
        row = [0.0, 0.0, 0.0, 0.0]
        row[i] = 1.0
        b.put(4, i, row)
    sem = {
        ("POSITION", 0): [f2b(x) for x in t.p] + [f2b(1.0)],
        ("NORMAL", 0): [f2b(x) for x in t.n] + [0],
        ("TEXCOORD", 0): [f2b(x) for x in t.uv[0]] + [0, 0],
        ("TEXCOORD", 1): [f2b(x) for x in t.uv[1]] + [0, 0],
        ("TEXCOORD", 2): [f2b(x) for x in t.uv[2]] + [0, 0],
    }
    return sem, b.slots


def output_semantic(out, prog, name, index):
    """The four lanes a program wrote for one output semantic, by its mask."""
    lanes = []
    inflated = is_x10_inflated(prog.output_sig)
    for sname, sidx, mask, reg in prog.output_sig:
        if sname == name and (sidx // 10 if inflated else sidx) == index:
            for c in mask:
                lanes.append(out.f(reg, "xyzw".index(c)))
    return lanes


def run_vertex(args, retail, ours_dir, fxc, work):
    cells = {}
    names = sorted(VERTEX_SHADERS) if not args.ids else args.ids.split(",")
    for vid, name in enumerate(sorted(VERTEX_SHADERS)):
        if name not in names:
            continue
        family, units, edge, _ = VERTEX_SHADERS[name]
        if family not in retail:
            continue
        ours = OurProgram(fxc, ours_dir / f"kM2Vs_{name}.dxbc", work)
        gold = retail[family].program(VS_SLOT)
        for trial in range(args.trials):
            t = draw_vertex(random.Random(zlib.crc32(f"vertex:{name}:{trial}".encode())))
            s_o, cb_o = bind_ours_vertex(t, ours)
            s_r, cb_r = bind_retail_vertex(t, gold)
            out_o = run_program(ours.program, s_o, cb_o, {}, {})
            out_r = run_program(gold, s_r, cb_r, {}, {})
            pairs = []
            co = output_semantic(out_o, ours.program, "COLOR", 0)
            cr = output_semantic(out_r, gold, "COLOR", 0)
            pairs += [("colour." + "rgb"[k], co[k] * 0.5, cr[k]) for k in range(3)]
            fade = output_semantic(out_r, gold, "COLOR", 2)[0]
            pairs.append(("edge fade", co[3], fade if edge else 1.0))
            uv_o = (output_semantic(out_o, ours.program, "TEXCOORD", 0) +
                    output_semantic(out_o, ours.program, "TEXCOORD", 1))
            for u in units:
                uv_r = output_semantic(out_r, gold, "TEXCOORD", 2 + u)
                pairs += [(f"unit {u}.{'uv'[k]}", uv_o[2 * u + k], uv_r[k]) for k in range(2)]
            worst, where = 0.0, None
            for label, x, y in pairs:
                d = math.inf if (math.isnan(x) != math.isnan(y)) else (
                    0.0 if math.isnan(x) else abs(x - y) / max(1.0, abs(x), abs(y)))
                if d > worst:
                    worst, where = d, (label, x, y)
            cell = cells.setdefault((vid, 0), {"trials": 0, "fail": 0, "worst": 0.0,
                                               "where": None, "seed": None, "name": name})
            cell["trials"] += 1
            if worst > args.tol:
                cell["fail"] += 1
                if worst >= cell["worst"]:
                    cell["worst"], cell["where"], cell["seed"] = worst, where, trial
    return cells


# ---------------------------------------------------------------------------
# ASSAO (pixel/assao_*, ssao_normals, vertex/assao): these gather, load and
# sample one texture, so the texels are real grids read through real samplers
# ---------------------------------------------------------------------------

_AOFFIMMI = re.compile(r"_aoffimmi(?:_indexable)?\((-?\d+),(-?\d+),(-?\d+)\)")


class Grid:
    """A texture: ``fn(x, y, mip, layer) -> 4 floats`` over its mips and layers."""

    def __init__(self, w, h, fn, mips=1, layers=1):
        self.w, self.h, self.fn, self.mips, self.layers = w, h, fn, mips, layers

    def size(self, mip):
        return max(1, self.w >> mip), max(1, self.h >> mip)


def _address(i, n, mode):
    if mode == "mirror":
        m = i % (2 * n)
        return m if m < n else 2 * n - 1 - m
    return min(max(i, 0), n - 1)


class GridTexels(TextureModel):
    """Grids read by 12.1's ASSAO samplers: s0 point clamp, s1 linear clamp,
    s2 point mirror. A gather, a load and a sample of one texel agree."""

    SAMPLERS = {0: ("point", "clamp"), 1: ("linear", "clamp"), 2: ("point", "mirror")}

    def __init__(self, grids, buffers=None):
        self.grids = grids
        self.buffers = buffers or {}
        self.adds = []  # (uav, address, value) per atomic_iadd

    def _layer(self, g, layer):
        return min(max(int(round(layer)), 0), g.layers - 1)

    def _texel(self, g, x, y, mip, layer, mode):
        w, h = g.size(mip)
        return g.fn(_address(x, w, mode), _address(y, h, mode), mip, layer)

    def load(self, slot, x, y, mip, layer):
        g = self.grids.get(slot)
        if g is None or not (0 <= mip < g.mips and 0 <= layer < g.layers):
            return [0.0] * 4
        w, h = g.size(mip)
        return g.fn(x, y, mip, layer) if 0 <= x < w and 0 <= y < h else [0.0] * 4

    def sample_at(self, slot, sampler, u, v, lod, layer, offset):
        g = self.grids.get(slot)
        if g is None:
            return [0.0] * 4
        filt, mode = self.SAMPLERS[sampler]
        mip = min(max(int(math.floor(lod + 0.5)), 0), g.mips - 1)
        layer = self._layer(g, layer)
        w, h = g.size(mip)
        if filt == "point":
            return self._texel(g, math.floor(u * w) + offset[0], math.floor(v * h) + offset[1], mip, layer, mode)
        x, y = u * w - 0.5, v * h - 0.5
        i, j = math.floor(x), math.floor(y)
        fx, fy = x - i, y - j
        i, j = i + offset[0], j + offset[1]
        a, b = self._texel(g, i, j, mip, layer, mode), self._texel(g, i + 1, j, mip, layer, mode)
        c, d = self._texel(g, i, j + 1, mip, layer, mode), self._texel(g, i + 1, j + 1, mip, layer, mode)
        return [(a[k] * (1 - fx) + b[k] * fx) * (1 - fy) + (c[k] * (1 - fx) + d[k] * fx) * fy for k in range(4)]

    def gather(self, slot, sampler, u, v, layer, offset, comp):
        g = self.grids[slot]
        mode = self.SAMPLERS[sampler][1]
        layer = self._layer(g, layer)
        w, h = g.size(0)
        i = math.floor(u * w - 0.5) + offset[0]
        j = math.floor(v * h - 0.5) + offset[1]
        t = [self._texel(g, x, y, 0, layer, mode)[comp] for x, y in ((i, j + 1), (i + 1, j + 1), (i + 1, j), (i, j))]
        return t


_interp_do_op = dxbc_interp._do_op


def _grid_do_op(vm, node):
    """dxbc_interp's op, with the texture reads a GridTexels serves: texel
    offsets, gathers, typed buffers and atomic adds, which it leaves out."""
    _, op, dest, srcs, raw = node
    tex = vm.tex
    if (not isinstance(tex, GridTexels) or op.startswith("ld_structured")
            or not op.startswith(("gather4", "sample_l", "ld", "atomic_iadd", "resinfo"))):
        return _interp_do_op(vm, node)
    if op.startswith("resinfo"):
        g = tex.grids[srcs[1][2]]
        w, h = g.size(vm.uread(srcs[0])[0])
        dims = [w, h, g.layers, g.mips]
        if op.endswith("_uint"):
            vm.write_bits(dest, _apply_swz(dims, srcs[1][4]))
        else:
            vm.write_f(dest, _apply_swz([float(d) for d in dims], srcs[1][4]))
        return
    m = _AOFFIMMI.search(op)
    offset = (int(m.group(1)), int(m.group(2))) if m else (0, 0)
    array = "texture2darray" in op
    if op.startswith("atomic_iadd"):
        tex.adds.append((int(raw[0][1:]), vm.uread(srcs[0])[0], vm.uread(srcs[1])[0]))
        return
    if op.startswith("gather4"):
        c, res, samp = vm.fread(srcs[0]), srcs[1], srcs[2]
        vals = tex.gather(res[2], samp[2], c[0], c[1], c[2] if array else 0, offset, samp[4][0])
        vm.write_f(dest, _apply_swz(vals, res[4]))
        return
    if op.startswith("sample_l"):
        c, res, samp = vm.fread(srcs[0]), srcs[1], srcs[2]
        vals = tex.sample_at(res[2], samp[2], c[0], c[1], vm.fread(srcs[3])[0], c[2] if array else 0, offset)
        vm.write_f(dest, _apply_swz(vals, res[4]))
        return
    c, res = vm.iread(srcs[0]), srcs[1]
    if "(buffer)" in op:
        vm.write_bits(dest, _apply_swz(tex.buffers[res[2]], res[4]))
        return
    layer, mip = (c[2], c[3]) if array else (0, c[2])
    vals = _apply_swz(tex.load(res[2], c[0] + offset[0], c[1] + offset[1], mip, layer), res[4])
    if "(uint" in op:
        vm.write_bits(dest, [int(v) & 0xFFFFFFFF for v in vals])
    else:
        vm.write_f(dest, vals)


dxbc_interp._do_op = _grid_do_op


def _depth_field(rng):
    """View z in yards over full-res pixels: a tilted surface, ripples of about
    the AO radius, and a step, so taps find occluders and edges."""
    base = rng.uniform(1.0, 120.0)
    tilt = (rng.uniform(-0.02, 0.02), rng.uniform(-0.02, 0.02))
    ripple = rng.uniform(0.0, 1.5)
    freq = rng.uniform(0.05, 0.4)
    step = rng.choice([0.0, rng.uniform(0.2, 20.0)])
    line = (rng.uniform(-1.0, 1.0), rng.uniform(-1.0, 1.0), rng.uniform(-200.0, 200.0))
    # Rough texels on some trials: edges between most neighbours.
    rough = rng.choice([0.0, 0.0, rng.uniform(0.005, 0.08)])

    def z(X, Y):
        v = base + tilt[0] * X + tilt[1] * Y + ripple * math.sin(X * freq) * math.cos(Y * freq * 0.8)
        v = max(0.05, v + (step if line[0] * X + line[1] * Y > line[2] else 0.0))
        return v * (1.0 + rough * ((((X * 73856093) ^ (Y * 19349663)) & 1023) / 1023.0 - 0.5))
    return z


def _normal_field(rng):
    a, b, f = rng.uniform(0.0, 0.8), rng.uniform(0.0, 0.8), rng.uniform(0.02, 0.3)
    # Rough texels on some trials: creases between neighbours.
    rough = rng.choice([0.0, rng.uniform(0.5, 3.0)])

    def n(X, Y):
        h = ((X * 83492791) ^ (Y * 19349663)) & 1023
        v = [a * math.sin(X * f) + rough * (h / 1023.0 - 0.5), b * math.cos(Y * f * 1.3) + rough * ((h * 7 & 1023) / 1023.0 - 0.5), -1.0]
        s = 1.0 / math.sqrt(sum(x * x for x in v))
        return [x * s for x in v]
    return n


def _smooth(rng, lo=0.0, hi=1.0):
    p = [rng.uniform(0.01, 0.3) for _ in range(4)] + [rng.uniform(0, 6.3) for _ in range(4)]

    def f(x, y, k):
        t = 0.5 + 0.25 * math.sin(x * p[k % 4] + p[4 + k % 4]) + 0.25 * math.cos(y * p[(k + 1) % 4] + p[4 + k % 4])
        return lo + (hi - lo) * t
    return f


def _packed(rng):
    """An RG8 texel of AO and packed edges: the edges are a whole byte."""
    ao = _smooth(rng)
    salt = rng.randrange(1 << 30)

    def fn(x, y, mip, layer):
        k = (x * 73856093 ^ y * 19349663 ^ layer * 83492791 ^ salt) & 0xFF
        return [ao(x, y, layer), k / 255.0, 0.0, 1.0]
    return fn


def _assao_rows(rng, W, H, p):
    """12.1's cb0 (ASSAO_UpdateConstants), with every setting drawn at random."""
    hw, hh = (W + 1) // 2, (H + 1) // 2
    qw, qh = (hw + 1) // 2, (hh + 1) // 2
    p5 = 1.0 / math.tan(math.radians(rng.uniform(30.0, 100.0)) * 0.5)
    p0 = p5 / rng.uniform(0.5, 2.5)
    radius = rng.uniform(0.3, 6.0)
    fade_from = rng.uniform(5.0, 100.0)
    fade_to = fade_from + rng.uniform(10.0, 400.0)
    eff_radius = radius * rng.choice([1.0, 0.8])
    rows = [
        [1.0 / W, 1.0 / H, 1.0 / hw, 1.0 / hh],
        [0.0, 0.0, 1.0 / p0, 1.0 / p5],
        [2.0 / p0, -2.0 / p5, -1.0 / p0, 1.0 / p5],
        [p % 2, p // 2, (p % 2) / W, (p // 2) / H],
        [2.0 / W, 2.0 / H, 0.5 / W, 0.5 / H],
        [eff_radius, rng.uniform(0.0, 10.0), rng.uniform(0.3, 3.0), rng.uniform(0.5, 1.0)],
        [-1.0 / (fade_to - fade_from), fade_from / (fade_to - fade_from) + 1.0, rng.uniform(0.0, 0.8),
         1.0 / (p5 * radius * 1.2 * rng.choice([1.0, 1.5]))],
        [0.9992, -1.0 / eff_radius, 9.0 / (qw * qh * 255.0), rng.uniform(0.1, 1.0)],
        [rng.uniform(0.0, 0.3), p, 1.0 / qw, 1.0 / qh],
    ]
    base = [0.0, 0.31415927, 1.2566371, 0.94247788, 0.62831855]
    scales = [0.972, 0.986, 1.028, 1.014, 1.0]
    for s in range(5):
        a = p * 1.5707964 + base[s]
        sc = ((p - 1.5) * 0.07 + scales[s])
        rows.append([sc * math.cos(a), -sc * math.sin(a), -sc * math.sin(a), -sc * math.cos(a)])
    # [14].w is 12.1's Dummy0; ours reads its copy's yards per unit there.
    rows.append([2.0, -1.0, rng.choice([0.0, rng.uniform(0.0, 2.0)]), 0.0])
    ints = {(3, 0), (3, 1), (8, 1)}
    return [[int(v) if (r, k) in ints else v for k, v in enumerate(row)] for r, row in enumerate(rows)], (hw, hh, qw, qh)


# Our entry -> (retail family, the target it draws: full, half, quarter or mip).
ASSAO_PROGRAMS = {
    "kWowAssaoPrepareDepthsPS": ("assao_preparedepths", "half"),
    "kWowAssaoPrepareDepthsHalfPS": ("assao_preparedepthshalf", "half"),
    "kWowAssaoPrepareDepthMipPS": ("assao_preparedepthmip", "mip"),
    "kWowAssaoGenerateQ0PS": ("assao_generateq0", "half"),
    "kWowAssaoGenerateQ1PS": ("assao_generateq1", "half"),
    "kWowAssaoGenerateQ3BasePS": ("assao_generateq3base", "half"),
    "kWowAssaoGenerateQ3PS": ("assao_generateq3", "half"),
    "kWowAssaoSmartBlurPS": ("assao_smartblur", "half"),
    "kWowAssaoNonSmartBlurPS": ("assao_nonsmartblur", "half"),
    "kWowAssaoApplyPS": ("assao_apply", "full"),
    "kWowAssaoNonSmartApplyPS": ("assao_nonsmartapply", "full"),
    "kWowAssaoNonSmartHalfApplyPS": ("assao_nonsmarthalfapply", "full"),
    "kWowAssaoImportanceMapPS": ("assao_generateimportancemap", "quarter"),
    "kWowAssaoImportanceMapAPS": ("assao_postprocessimportancemapa", "quarter"),
    "kWowAssaoImportanceMapBPS": ("assao_postprocessimportancemapb", "quarter"),
    "kWowSsaoNormalsPS": ("ssao_normals", "full"),
}


def draw_assao(rng, family):
    """One trial: the frame, the constants, the textures (retail's and ours) and the pixel."""
    W, H = rng.randrange(64, 2561), rng.randrange(64, 1441)
    p = rng.randrange(4)
    rows, (hw, hh, qw, qh) = _assao_rows(rng, W, H, p)
    z = _depth_field(rng)
    n = _normal_field(rng)
    enc = lambda v: [c * 0.5 + 0.5 for c in v]

    def half_depth(q):
        dx, dy = q % 2, q // 2  # the pass's corner of each 2×2 block

        def fn(x, y, mip, layer):
            s = 1 << mip
            return [z((x * s) * 2 + dx, (y * s) * 2 + dy), 0.0, 0.0, 1.0]
        return fn

    full_depth = Grid(W, H, lambda x, y, mip, layer: [z(x, y), 0.0, 0.0, 1.0])
    normals = Grid(W, H, lambda x, y, mip, layer: enc(n(x, y)) + [1.0])
    normals_ours = Grid(W, H, lambda x, y, mip, layer: (lambda e: [e[0], e[1], 1.0 - e[2], 1.0])(enc(n(x, y))))
    imp = _smooth(rng)
    importance = Grid(qw, qh, lambda x, y, mip, layer: [imp(x, y, 0)] * 4)
    finals = Grid(hw, hh, _packed(rng), layers=4)
    counter = rng.randrange(1, max(2, qw * qh * 255 // 9))
    target = {"full": (W, H), "half": (hw, hh), "quarter": (qw, qh)}
    retail = {}
    ours = {}
    extra = {}
    if family in ("assao_preparedepths", "assao_preparedepthshalf"):
        # Ours reads its copy in renderer units.
        k = rng.choice([100.0, 17.0])
        retail = {0: full_depth}
        ours = {0: Grid(W, H, lambda x, y, mip, layer: [z(x, y) * k, 0.0, 0.0, 1.0])}
        extra["yards_per_unit"] = 1.0 / k
    elif family == "assao_preparedepthmip":
        m = rng.randrange(1, 4)
        size = (max(1, hw >> (m - 1)), max(1, hh >> (m - 1)))
        for q in range(4):
            fn = half_depth(q)
            retail[q] = Grid(size[0], size[1], lambda x, y, mip, layer, fn=fn, m=m: fn(x, y, m - 1 + mip, layer))
        target["mip"] = (max(1, hw >> m), max(1, hh >> m))
    elif family.startswith("assao_generateq"):
        retail = {0: Grid(hw, hh, half_depth(p), mips=4), 1: normals, 3: importance, 4: finals}
        # 12.1 reads the counter as a typed buffer at t2, ours as one texel at t5.
        ours = dict(retail)
        ours[5] = Grid(1, 1, lambda x, y, mip, layer: [counter, 0, 0, 1])
        extra = {"retail_buffers": {2: [counter, 0, 0, 1]}}
    elif family in ("assao_smartblur", "assao_nonsmartblur"):
        retail = {2: Grid(hw, hh, _packed(rng))}
    elif family in ("assao_apply", "assao_nonsmartapply", "assao_nonsmarthalfapply",
                    "assao_generateimportancemap"):
        retail = {4: finals}
    elif family.startswith("assao_postprocessimportancemap"):
        retail = {3: importance}
    elif family == "ssao_normals":
        retail = {0: full_depth, 1: normals}
        ours = {0: full_depth, 1: normals_ours}
        lo, hi = rng.uniform(5.0, 40.0), rng.uniform(45.0, 80.0)
        cl, ch = math.cos(math.radians(lo)), math.cos(math.radians(hi))
        p5 = 1.0 / rows[1][3]
        p0 = 1.0 / rows[1][2]
        extra["cb1"] = [[2.0 / (W * p0), -2.0 / (H * p5), -1.0 / p0, 1.0 / p5], [1.0 / (cl - ch), -ch / (cl - ch), 0.0, 0.0]]
    if not ours:
        ours = dict(retail)
    kind = ASSAO_PROGRAMS_BY_FAMILY[family][1]
    tw, th = target[kind]
    x, y = rng.randrange(tw), rng.randrange(th)
    # Edge texels are where clamp and mirror addressing show.
    if rng.random() < 0.15:
        x = rng.choice([0, tw - 1])
    if rng.random() < 0.15:
        y = rng.choice([0, th - 1])
    sem = {("SV_POSITION", 0): [f2b(x + 0.5), f2b(y + 0.5), f2b(0.5), f2b(1.0)],
           ("TEXCOORD", 0): [f2b((x + 0.5) / tw), f2b((y + 0.5) / th), 0, 0]}
    return rows, retail, ours, extra, sem


ASSAO_PROGRAMS_BY_FAMILY = {fam: (entry, kind) for entry, (fam, kind) in ASSAO_PROGRAMS.items()}


def _assao_compare(ours, gold, gold_prog):
    """Worst relative difference over every channel the retail program writes."""
    worst, where = 0.0, None
    for name, idx, mask, reg in gold_prog.output_sig:
        for ch in mask:
            k = "xyzw".index(ch)
            x, y = ours.f(reg, k), gold.f(reg, k)
            if math.isnan(x) and math.isnan(y):
                continue
            d = math.inf if (math.isnan(x) or math.isnan(y)) else abs(x - y) / max(1.0, abs(x), abs(y))
            if d > worst:
                worst, where = d, (f"o{reg}.{ch}", x, y)
    return worst, where


def run_assao(args, retail, ours_dir, fxc, work):
    cells = {}
    for entry, (family, _kind) in ASSAO_PROGRAMS.items():
        if family not in retail:
            continue
        ours = OurProgram(fxc, ours_dir / f"{entry}.dxbc", work)
        gold = retail[family].program(0)
        for trial in range(args.trials * 2):
            rng = random.Random(zlib.crc32(f"assao:{family}:{trial}".encode()))
            rows, grids_r, grids_o, extra, sem = draw_assao(rng, family)
            b = Blocks()
            for r, row in enumerate(rows):
                b.put(0, r, row)
            for r, row in enumerate(extra.get("cb1", [])):
                b.put(1, r, row)
            b_o = Blocks()
            b_o.slots = {k: [list(r) for r in v] for k, v in b.slots.items()}
            b_o.put(0, 14, [extra.get("yards_per_unit", 1.0)], 3)
            cbufs = {k: b.slots.get(k, _ZERO_ROWS) for k in range(14)}
            cbufs_o = {k: b_o.slots.get(k, _ZERO_ROWS) for k in range(14)}
            tex_o = GridTexels(grids_o)
            tex_r = GridTexels(grids_r, extra.get("retail_buffers"))
            out_o = execute(ours.program, map_inputs(ours.program, sem), cbufs_o, texture=tex_o,
                            deriv_scale=0.0)
            out_r = execute(gold, map_inputs(gold, sem), cbufs, texture=tex_r, deriv_scale=0.0)
            worst, where = _assao_compare(out_o, out_r, gold)
            if family == "assao_postprocessimportancemapb":
                # 12.1's atomic add against our second target.
                add = sum(v for _, _, v in tex_r.adds)
                if out_o.bits(1, 0) != add:
                    worst, where = math.inf, ("load", out_o.bits(1, 0), add)
            cell = cells.setdefault((family, 0), {"trials": 0, "fail": 0, "worst": 0.0, "where": None,
                                                  "seed": None, "name": family})
            cell["trials"] += 1
            if worst > args.tol:
                cell["fail"] += 1
                if worst >= cell["worst"]:
                    cell["worst"], cell["where"], cell["seed"] = worst, where, trial
    # Our sum of postprocessimportancemapb's loads, which 12.1 adds atomically:
    # every third texel each way, whatever the others hold.
    ours = OurProgram(fxc, ours_dir / "kWowAssaoLoadCounterPS.dxbc", work)
    cell = cells.setdefault(("load sum", 0), {"trials": 0, "fail": 0, "worst": 0.0, "where": None,
                                             "seed": None, "name": "load sum (ours)"})
    for trial in range(args.trials):
        rng = random.Random(zlib.crc32(f"assao:loadsum:{trial}".encode()))
        w, h = rng.randrange(1, 60), rng.randrange(1, 60)
        salt = rng.randrange(1 << 30)
        load = lambda x, y: ((x * 73856093) ^ (y * 19349663) ^ salt) & 0xFF
        grid = Grid(w, h, lambda x, y, mip, layer: [load(x, y), 0, 0, 1])
        out = execute(ours.program, map_inputs(ours.program, {("SV_POSITION", 0): [f2b(0.5), f2b(0.5), 0, f2b(1.0)]}),
                      {}, texture=GridTexels({6: grid}), deriv_scale=0.0)
        want = sum(load(x, y) for y in range(0, h, 3) for x in range(0, w, 3))
        cell["trials"] += 1
        if out.bits(0, 0) != want:
            cell["fail"] += 1
            cell["worst"], cell["where"], cell["seed"] = math.inf, ("sum", out.bits(0, 0), want), trial
    if "assao" in retail:
        ours = OurProgram(fxc, ours_dir / "kWowAssaoVS.dxbc", work)
        gold = retail["assao"].program(0)
        cell = cells.setdefault(("vertex/assao", 0), {"trials": 0, "fail": 0, "worst": 0.0, "where": None,
                                                      "seed": None, "name": "vertex/assao"})
        for vid in range(3):
            sem = {("SV_VERTEXID", 0): [vid, 0, 0, 0]}
            outs = [execute(prog, map_inputs(prog, sem), {}, deriv_scale=0.0) for prog in (ours.program, gold)]
            worst, where = _assao_compare(outs[0], outs[1], gold)
            cell["trials"] += 1
            if worst > args.tol:
                cell["fail"] += 1
                cell["worst"], cell["where"], cell["seed"] = worst, where, vid
    return cells


# ---------------------------------------------------------------------------
# WMO batches: uber and prepassmapobj (WMO_RE.md B, wmo_uber.slang)
# ---------------------------------------------------------------------------

# The MOMT shaders uber evaluates. Shader 22's tangent frame takes screen
# derivatives, which the interpreter fakes from each program's own operands:
# ours are world-space renderer units, 12.1's view-space yards, so no fake
# agrees and the case leaves it out.
WMO_SHADERS = [i for i in range(25) if i != 22]
UBER_CLUSTERED, UBER_SHADOWS, UBER_PREPASS, UBER_BASE = 1, 2, 4, 32
WMO_NO_FOG = 8  # the record an unfogged batch names
WMO_SENTINEL = 0x8717  # cb2[4].y: no edge highlight
WMO_GREY = [0.5, 0.49999, 0.5]  # the vertex stage's colour without MOCV

# Our entry, the retail family, and whether it is a prepass (our normal against
# 12.1's SV_Target1).
WMO_CASES = {
    "wmo": ("kWmoPs", "uber", False),
    "wmo_prepass": ("kWmoPsPrepass", "uber", True),
    "wmo_prepass_opaque": ("kWmoPsPrepassOpaque", "prepassmapobj", True),
}


def draw_wmo(rng, sid):
    t = Situation()
    t.sid = sid
    t.frame = fr = Frame(rng)
    t.px = [rng.randrange(0, 2048) + 0.5, rng.randrange(0, 2048) + 0.5]
    z = rng.uniform(0.5, 700.0)
    t.pv = [rng.uniform(-z, z), rng.uniform(-z, z) * 0.6, z]
    t.pw = fr.from_view(t.pv)
    t.nw = mul(unit(rng), rng.uniform(0.6, 1.0))
    t.uv = [[rng.uniform(-2, 2), rng.uniform(-2, 2)] for _ in range(6)]
    # The emissive fade, 1 to 0 between 0.85 and 0.99 of the group's distance.
    far = rng.uniform(20.0, 900.0)
    t.fade = [-1.0 / (0.14 * far), 0.99 / 0.14]

    t.vcol = rng.choice([WMO_GREY, [rng.uniform(0, 1) for _ in range(3)]])
    t.c1 = [rng.uniform(0, 2) for _ in range(3)]
    t.c1a = rng.choice([0.0, 1.0, rng.uniform(0, 1)])
    t.w = rng.choice([0.0, 1.0, rng.uniform(0, 1)])  # 1 − MOCV.a
    t.exterior = rng.choice([0.0, 1.0])
    t.ext_color = [rng.uniform(0, 1) for _ in range(4)]

    # Not 3: alpha to coverage is MSAA's, which WmoAlphaMode never asks for.
    t.bm = rng.choice([0, 0, 1, 2, 4, 5])
    t.lm = rng.choice([0, 1, 2, 2, 2, 3])
    t.env = rng.choice([0, 0, 0, 1, 2, 3])
    t.dual = rng.random() < 0.4
    t.fog = rng.choice([0, 1, 1, 1])
    if t.fog and t.dual and rng.random() < 0.7:
        t.fog = 2
    # An unfogged transition batch may still take the dual-fog path: record 8 both sides.
    t.dual_fog = t.fog == 2 or (t.fog == 0 and t.dual and rng.random() < 0.5)
    t.fogs = random_fog_list(rng, fr)
    # Slot 0's interior record (12.1's record 0): a transition's second side,
    # or an interior batch's fog alone (3).
    t.interior = random_fog(rng, fr)
    if t.fog == 1 and not t.dual and rng.random() < 0.3:
        t.fog = 3

    t.sky = [rng.uniform(0, 1.2) for _ in range(3)]
    t.horizon = [rng.uniform(0, 1.2) for _ in range(3)]
    t.ground = [rng.uniform(0, 1.2) for _ in range(3)]
    t.light2 = [[rng.uniform(0, 1.2) for _ in range(3)] for _ in range(4)]  # sky, ground, horizon, direct
    t.sun_dir = unit(rng)
    t.sun_diffuse = [rng.uniform(0, 1) for _ in range(3)]
    t.sun_pos = add(t.pw, mul(unit(rng), rng.uniform(0, 80) / fr.s))
    t.atten_on = rng.random() < 0.3
    t.atten_yd = (rng.uniform(0, 40), 1.0 / rng.uniform(1, 60))
    t.amb_scale = rng.uniform(0.0, 1.5)

    # 0 no shadow, 1 the mask (an opaque list: the light buffer), 2 the cascades
    # (a transparent list: the clusters, empty here).
    t.shadow = rng.choice([0, 0, 1, 2])
    t.clustered = t.shadow == 2 or (t.shadow == 0 and rng.random() < 0.3)
    t.light_buffer = not t.clustered and rng.random() < 0.8
    t.k = rng.choice([0.0, 1.0, rng.uniform(0.0, 1.0)])
    t.shadow_texel = [rng.uniform(0.0, 1.0), rng.uniform(0.0, 1.0)]
    t.cascade_rows = random_cascade_rows(rng)
    return t


def bind_ours_wmo(t, prog):
    b = Ours(prog.layout)
    fr = t.frame
    b.matrix("pass.view", fr.our_view())
    b.set("pass.cameraPosWS", fr.C + [0.0])
    put_our_fog(b, "pass.fog", t, fr)
    put_our_interior_fog(b, "pass.interiorFog", t.interior, fr)
    b.set("pass.clusterCount", [0.0, 0.0, 0.0, 0.0])
    b.set("pass.aoParams", [t.k, 0.0, 0.0, 0.0])
    for r, row in enumerate(t.cascade_rows):
        b.set("pass.shadowRows", row, r)

    b.set("draw.light.sky", t.sky + [0.0])
    b.set("draw.light.horizon", t.horizon + [0.0])
    b.set("draw.light.ground", t.ground + [0.0])
    b.set("draw.light.direction", t.sun_dir + [0.0])
    b.set("draw.light.position", t.sun_pos + [0.0])
    b.set("draw.light.attenuation", [t.atten_yd[0] / fr.s, t.atten_yd[1] * fr.s,
                                     1.0 if t.atten_on else 0.0, 0.0])
    b.set("draw.light.diffuse", t.sun_diffuse + [0.0])
    for name, c in zip(("light2Sky", "light2Ground", "light2Horizon", "light2Direct"), t.light2):
        b.set(f"draw.{name}", c + [0.0])
    b.set("draw.material", [t.sid, 1, t.bm, t.lm])
    b.set("draw.uvGen", [0, 0, 0, 1 if t.dual else 0])
    b.set("draw.params", [float(t.env), t.exterior] + t.fade)
    b.set("draw.extensionColor", t.ext_color)
    b.set("draw.source", [2.0 if t.clustered else 1.0, float(t.shadow), float(t.fog), t.amb_scale])

    uv = t.uv
    sem = {
        ("SV_POSITION", 0): [f2b(t.px[0]), f2b(t.px[1]), f2b(0.5), f2b(1.0)],
        ("COLOR", 0): [f2b(x) for x in t.vcol + [1.0]],
        ("COLOR", 1): [f2b(x) for x in t.c1 + [t.c1a]],
        ("COLOR", 2): [f2b(x) for x in (1.0, 0.0, 0.0, t.exterior)],
        ("TEXCOORD", 0): [f2b(x) for x in t.pw + [t.w]],
        ("TEXCOORD", 1): [f2b(x) for x in t.nw] + [0],
        ("TEXCOORD", 2): [f2b(x) for x in uv[0] + uv[1]],
        ("TEXCOORD", 3): [f2b(x) for x in uv[2] + uv[3]],
        ("TEXCOORD", 4): [f2b(x) for x in uv[4] + uv[5]],
        ("TEXCOORD", 5): [f2b(x) for x in t.fade] + [0, 0],
    }
    slots = {k: (f"tex{k}", "uv") for k in range(5)}
    slots.update({5 + k: (f"tex{17 + k}", "uv") for k in range(4)})
    slots.update({9: ("lightbuffer", "px"), 10: ("shadowmask", "px"), 11: ("cascades", "cmp")})
    return sem, b.slots, slots


def bind_retail_wmo(t, prog):
    """``MapObjRender_ApplyMaterial``'s registers (WMO_RE.md B §5)."""
    b = Blocks()
    fr = t.frame
    nv = fr.dir_to_view(t.nw)
    up = fr.dir_to_view([0.0, 0.0, 1.0])

    # cb0[0].x/.z the primary id, .y the second side's: the interior record 0
    # across a fogged transition.
    fog1 = {0: WMO_NO_FOG, 1: 1, 2: 1, 3: 0}[t.fog]
    fog2 = 0 if t.fog == 2 else fog1
    b.put(0, 0, [float(fog1), float(fog2), float(fog1), 0.0])
    b.put(0, 2, [2.0, 3.0, 4.0, float(len(t.fogs))] if fog1 == 1 else [8.0, 8.0, 8.0, 1.0])
    b.put(0, 4, [1.0, 1.0, 0.0, 0.0])  # one sample, no fade
    b.put(0, 5, [1.0, float(t.env), 0.0, 0.0])
    for r, c in zip((18, 19, 20, 21), t.light2):
        b.put(0, r, c + [0.0])
    b.put(0, 23, [0.0, 0.0, 1.0, 0.0])
    b.put(0, 24, [t.bm, t.lm, 1 if t.dual_fog else 0, 1 if t.dual else 0])
    b.put(2, 4, [t.sid, WMO_SENTINEL, 0, 0])
    b.put(2, 5, t.ext_color)

    for k, fog in enumerate(t.fogs):
        for i, r in enumerate(fog_to_view(fog, fr)):
            b.put(5, 14 * (1 + k) + i, r)
    for i, r in enumerate(no_fog_record()):
        b.put(5, 14 * WMO_NO_FOG + i, r)
    for i, r in enumerate(fog_to_view(t.interior, fr)):
        b.put(5, i, r)
    b.put(5, 168, [1.0, 1.0, 0.0, 0.0])
    b.put(5, 169, [1.0, 1.0, 0.0, 0.0])
    b.put(5, 172, up + [0.0])
    b.put(6, 1, [1.0, 1.0, 0.0, 0.0])

    b.put(8, 0, t.sky + [0.0])
    b.put(8, 1, t.horizon + [0.0])
    b.put(8, 2, t.ground + [0.0])
    b.put(8, 3, fr.dir_to_view(t.sun_dir) + [0.0])
    b.put(8, 4, fr.to_view(t.sun_pos) + [0.0])
    b.put(8, 5, [t.atten_yd[0], t.atten_yd[1], 1.0 if t.atten_on else 0.0, 0.0])
    b.put(8, 6, t.sun_diffuse + [0.0])
    b.put(8, 7, [min(x, 1.0) for x in t.sun_diffuse] + [0.0])
    b.put(8, 8, [0.0, 0.0, t.k, t.amb_scale])
    b.put(8, 10, up + [0.0])
    for r, row in enumerate(t.cascade_rows):
        b.put(9, r, row)

    uv = t.uv
    sem = {
        ("SV_POSITION", 0): [f2b(t.px[0]), f2b(t.px[1]), f2b(0.5), f2b(1.0)],
        ("COLOR", 0): [f2b(x) for x in t.vcol + [1.0]],
        ("COLOR", 1): [f2b(x) for x in t.c1 + [t.c1a]],
        ("COLOR", 2): [f2b(x) for x in (1.0, 0.0, 0.0, t.exterior)],
        ("TEXCOORD", 0): [f2b(x) for x in t.pv + [t.w]],
        ("TEXCOORD", 1): [f2b(x) for x in nv] + [0],
        ("TEXCOORD", 6): [f2b(x) for x in t.fade] + [0, 0],
    }
    for reg, k in zip((2, 3, 4, 7, 8, 9), range(6)):
        sem[("TEXCOORD", reg)] = [f2b(x) for x in uv[k]] + [0, 0]
    slots = {k: (f"tex{k}", "uv") for k in range(5)}
    slots.update({17 + k: (f"tex{17 + k}", "uv") for k in range(4)})
    slots.update({6: ("cascades", "cmp"), 11: ("lightbuffer", "px"), 12: ("shadowmask", "px")})
    return sem, b.slots, slots


def run_wmo(args, retail, ours_dir, fxc, work):
    entry, family, prepass = WMO_CASES[args.case]
    if family not in retail:
        return {}
    ours = OurProgram(fxc, ours_dir / f"{entry}.dxbc", work)
    ids = WMO_SHADERS if not args.ids else [int(x) for x in args.ids.split(",")]
    if family == "prepassmapobj":
        ids = ids[:1]  # no material
    cells = {}
    for sid in ids:
        for trial in range(args.trials):
            rng = random.Random(zlib.crc32(f"{args.case}:{sid}:{trial}".encode()))
            t = draw_wmo(rng, sid)
            if family == "prepassmapobj":
                slot = 0
            elif prepass:
                slot = UBER_BASE | UBER_PREPASS
            else:
                slot = (UBER_BASE | (UBER_CLUSTERED if t.clustered else 0) |
                        (UBER_SHADOWS if t.shadow else 0))
            gold = retail[family].program(slot)
            s_o, cb_o, sl_o = bind_ours_wmo(t, ours)
            s_r, cb_r, sl_r = bind_retail_wmo(t, gold)
            screens = screens_for(t)
            out_o = run_program(ours.program, s_o, cb_o, sl_o, screens)
            out_r = run_program(gold, s_r, cb_r, sl_r, screens)

            cell = cells.setdefault((sid, t.bm), {"trials": 0, "fail": 0, "worst": 0.0,
                                                  "where": None, "seed": None})
            cell["trials"] += 1
            bad = False
            if out_o.discarded != out_r.discarded:
                bad, worst, where = True, math.inf, ("discard", out_o.discarded, out_r.discarded)
            elif not out_o.discarded:
                worst, where = compare_outputs(out_o, out_r, 0, 1 if prepass else 0, prepass)
                bad = worst > args.tol
            if bad:
                cell["fail"] += 1
                if worst >= cell["worst"]:
                    cell["worst"], cell["where"], cell["seed"] = worst, where, trial
    return cells


# The vertex side: vsWmo against vertex/uber with CLIP_PLANE and INSTANCED,
# which the CPU always sets. Its folder's uber.bls is the vertex family's.
WMO_VS_SLOT = 3
# cb2[1].xyz by MOMT shader (MapObjRender_ApplyMaterial), else (0, 0, 0).
WMO_UV_GENERATORS = {
    3: (0, 3, 0), 5: (0, 3, 0), 24: (0, 3, 0), 6: (0, 1, 0), 9: (0, 1, 0), 13: (0, 1, 0),
    15: (0, 1, 0), 19: (0, 1, 0), 7: (0, 1, 3), 8: (0, 5, 0), 11: (0, 99, 1), 12: (0, 99, 1),
    17: (0, 99, 1), 18: (0, 1, 6), 20: (0, 1, 6), 22: (7, 1, 8),
}


def draw_wmo_vertex(rng, sid):
    t = Situation()
    t.sid = sid
    t.frame = fr = Frame(rng)
    # The placement: a rotation, a uniform scale and an origin in front of the camera.
    a, v = unit(rng), unit(rng)
    b = normalize(sub(v, mul(a, dot(v, a))))
    t.axes = [a, b, cross(a, b)]
    t.scale = rng.choice([1.0, rng.uniform(0.3, 3.0)])
    z = rng.uniform(1.0, 500.0)
    t.origin = fr.from_view([rng.uniform(-z, z), rng.uniform(-z, z) * 0.6, z])
    t.p = [rng.uniform(-20.0, 20.0) for _ in range(3)]
    t.n = mul(unit(rng), rng.uniform(0.5, 1.5))
    t.uv = [[rng.uniform(-2, 2), rng.uniform(-2, 2)] for _ in range(4)]
    t.moc2 = [rng.uniform(0, 1) for _ in range(4)]
    t.col0 = [rng.uniform(0, 1) for _ in range(4)]
    t.col1 = [rng.uniform(0, 1) for _ in range(4)]
    t.vlm = rng.choice([0, 1, 1, 2, 3, 4])
    # The shader's own generators, or any mode on any output.
    modes = [0, 1, 2, 3, 4, 5, 6, 7, 8, 99]
    t.gens = (WMO_UV_GENERATORS.get(sid, (0, 0, 0)) if rng.random() < 0.6 else
              tuple(rng.choice(modes) for _ in range(3)))
    t.tex = [[rng.uniform(-2, 2) for _ in range(4)] for _ in range(4)]
    if 5 in t.gens and rng.random() < 0.7:
        # Shader 8's second matrix: 12.1's view to world, in yards.
        r, u, f = fr.r, fr.u, fr.f
        t.tex[2] = [r[0], u[0], f[0], fr.C[0] * fr.s]
        t.tex[3] = [r[1], u[1], f[1], fr.C[1] * fr.s]
    t.fade = [rng.uniform(-0.05, 0.0), rng.uniform(0.0, 8.0)]
    t.exterior = rng.choice([0.0, 1.0])
    return t


def wmo_model(t, p):
    return add(t.origin, mul(add(add(mul(t.axes[0], p[0]), mul(t.axes[1], p[1])),
                                 mul(t.axes[2], p[2])), t.scale))


def bind_ours_wmo_vertex(t, prog):
    b = Ours(prog.layout)
    fr = t.frame
    world = [mul(t.axes[i], t.scale) + [0.0] for i in range(3)] + [t.origin + [1.0]]
    b.matrix("draw.world", world)
    b.matrix("pass.view", fr.our_view())
    b.matrix("pass.projection", [[1.0 if i == j else 0.0 for j in range(4)] for i in range(4)])
    b.set("pass.fog.frame", fr.C + [fr.s])
    for r, row in enumerate(t.tex):
        b.set("draw.texRows", row, r)
    b.set("draw.material", [t.sid, t.vlm, 0, 0])
    b.set("draw.uvGen", list(t.gens) + [0])
    b.set("draw.params", [0.0, t.exterior] + t.fade)
    sem = {
        ("POSITION", 0): [f2b(x) for x in t.p] + [0],
        ("NORMAL", 0): [f2b(x) for x in t.n] + [0],
        ("TEXCOORD", 0): [f2b(x) for x in t.uv[0] + t.uv[1]],
        ("TANGENT", 0): [f2b(x) for x in t.uv[2] + t.uv[3]],
        ("COLOR", 0): [f2b(x) for x in t.col0],
        ("BLENDWEIGHT", 0): [f2b(x) for x in t.col1],
        ("BLENDINDICES", 0): [f2b(x) for x in t.moc2],
    }
    return sem, b.slots


def bind_retail_wmo_vertex(t, prog):
    b = Blocks()
    fr = t.frame
    for r, row in enumerate(t.tex):
        b.put(1, r, row)
    # Model-view in yards, one row per view axis.
    at = lambda p, k: fr.to_view(wmo_model(t, p))[k]  # noqa: E731
    for k in range(3):
        o = at([0.0, 0.0, 0.0], k)
        b.put(1, 5 + k, [at([1.0 if j == i else 0.0 for j in range(3)], k) - o for i in range(3)] + [o])
    b.put(1, 8, t.fade + [t.exterior, 0.0])
    b.put(2, 0, [t.sid, 0, 0, 0])
    b.put(2, 1, list(t.gens) + [t.vlm])
    sem = {
        ("POSITION", 0): [f2b(x) for x in t.p] + [0],
        ("NORMAL", 0): [f2b(x) for x in t.n] + [0],
        ("COLOR", 0): [f2b(x) for x in t.col0],
        ("COLOR", 1): [f2b(x) for x in t.col1],
        ("TEXCOORD", 4): [f2b(x) for x in t.moc2],
    }
    for k in range(4):
        sem[("TEXCOORD", k)] = [f2b(x) for x in t.uv[k]] + [0, 0]
    return sem, b.slots


def run_wmo_vertex(args, retail, ours_dir, fxc, work):
    if "uber" not in retail:
        return {}
    ours = OurProgram(fxc, ours_dir / "kWmoVs.dxbc", work)
    gold = retail["uber"].program(WMO_VS_SLOT)
    ids = list(range(25)) if not args.ids else [int(x) for x in args.ids.split(",")]
    cells = {}
    for sid in ids:
        for trial in range(args.trials):
            t = draw_wmo_vertex(random.Random(zlib.crc32(f"wmo_vertex:{sid}:{trial}".encode())), sid)
            s_o, cb_o = bind_ours_wmo_vertex(t, ours)
            s_r, cb_r = bind_retail_wmo_vertex(t, gold)
            out_o = run_program(ours.program, s_o, cb_o, {}, {})
            out_r = run_program(gold, s_r, cb_r, {}, {})
            o = lambda name, i: output_semantic(out_o, ours.program, name, i)  # noqa: E731
            r = lambda name, i: output_semantic(out_r, gold, name, i)  # noqa: E731
            fr = t.frame
            pairs = []

            def cmp(label, xs, ys):
                pairs.extend((f"{label}[{k}]", x, y) for k, (x, y) in enumerate(zip(xs, ys)))

            cmp("COLOR0", o("COLOR", 0), r("COLOR", 0))
            cmp("COLOR1", o("COLOR", 1), r("COLOR", 1))
            c2o, c2r = o("COLOR", 2), r("COLOR", 2)
            cmp("COLOR2", [c2o[0], c2o[3]], [c2r[0], c2r[3]])
            po, pr = o("TEXCOORD", 0), r("TEXCOORD", 0)
            cmp("position", fr.to_view(po[:3]) + po[3:], pr)
            cmp("normal", fr.dir_to_view(o("TEXCOORD", 1)[:3]), r("TEXCOORD", 1)[:3])
            uv_o = o("TEXCOORD", 2) + o("TEXCOORD", 3) + o("TEXCOORD", 4)
            uv_r = sum((r("TEXCOORD", k) for k in (2, 3, 4, 7, 8, 9)), [])
            cmp("uv", uv_o, uv_r)
            cmp("fade", o("TEXCOORD", 5), r("TEXCOORD", 6))

            worst, where = 0.0, None
            for label, x, y in pairs:
                d = math.inf if (math.isnan(x) != math.isnan(y)) else (
                    0.0 if math.isnan(x) else abs(x - y) / max(1.0, abs(x), abs(y)))
                if d > worst:
                    worst, where = d, (label, x, y)
            cell = cells.setdefault((sid, 0), {"trials": 0, "fail": 0, "worst": 0.0, "where": None,
                                               "seed": None, "name": f"vs shader {sid:2d}"})
            cell["trials"] += 1
            if worst > args.tol:
                cell["fail"] += 1
                if worst >= cell["worst"]:
                    cell["worst"], cell["where"], cell["seed"] = worst, where, trial
    return cells


# ---------------------------------------------------------------------------
# WMO liquids (wow_liquid.slang): `water` and `magma` at waterDetail 0, and
# `procwater` + `mediumwater` at 1, both stages, against the retail families of
# those names.
# ---------------------------------------------------------------------------

LIQUID_KINDS = ("water", "magma", "mediumwater")
LIQUID_VERTEX_KINDS = ("water", "magma", "procwater")


def draw_liquid(rng, kind):
    t = Situation()
    t.kind = kind
    t.frame = fr = Frame(rng)
    t.px = [rng.randrange(0, 2048) + 0.5, rng.randrange(0, 2048) + 0.5]
    z = rng.uniform(0.5, 700.0)
    t.pv = [rng.uniform(-z, z), rng.uniform(-z, z) * 0.6, z]
    t.pw = fr.from_view(t.pv)
    t.color = [rng.uniform(0, 1) for _ in range(4)]
    t.weight = [rng.choice([0.0, 1.0]), rng.uniform(0.0, 1.0)]
    t.uv = [rng.uniform(-3, 3), rng.uniform(-3, 3)]
    t.depth_uv = [rng.uniform(-1, 1), rng.uniform(0, 1.5)]
    t.color_a = [rng.uniform(0, 1) for _ in range(3)] + [rng.uniform(0, 1)]
    t.color_b = [rng.uniform(0, 1) for _ in range(3)] + [rng.uniform(0, 1)]
    # The sun: toward it, a positional one with a falloff now and then, and
    # 12.1's interior light (0, 0, 1) with nothing but a white direct term.
    t.interior = rng.random() < 0.25
    t.sun = [0.0, 0.0, 1.0] if t.interior else unit(rng)
    t.sun_pos = add(t.pw, mul(unit(rng), rng.uniform(0, 80) / fr.s))
    t.falloff_on = not t.interior and rng.random() < 0.3
    t.atten_yd = (rng.uniform(0, 40), 1.0 / rng.uniform(1, 60))
    t.ambient = [0.0] * 3 if t.interior else [rng.uniform(0, 1) for _ in range(3)]
    t.direct = [1.0] * 3 if t.interior else [rng.uniform(0, 1) for _ in range(3)]
    t.spec = [0.0] * 3 if t.interior else [rng.uniform(0, 1) for _ in range(3)]
    t.exponent = rng.choice([50.0, rng.uniform(1.0, 80.0)])
    t.fogged = rng.random() < 0.85
    t.fogs = random_fog_list(rng, fr)
    if kind == "mediumwater":
        # The two bump pairs, then c31, c32 (F13, F14, F15, F6) and c36.
        t.bump_uv = [rng.uniform(-6, 6) for _ in range(8)]
        t.foam = [rng.uniform(-6, 6) for _ in range(4)]
        t.reflection = [rng.uniform(0, 1) for _ in range(3)]
        t.bump = [rng.uniform(0, 2), rng.choice([0.5, 0.7, 1.0, rng.uniform(0.1, 1.5)]),
                  rng.uniform(0, 3), rng.choice([0.5, 1.0, rng.uniform(0.1, 1.5)])]
        t.gains = [rng.uniform(0, 1) for _ in range(4)]
    return t


def bind_ours_liquid(t, prog):
    b = Ours(prog.layout)
    fr = t.frame
    b.matrix("pass.view", fr.our_view())
    b.set("pass.cameraPosWS", fr.C + [0.0])
    put_our_fog(b, "pass.fog", t, fr)
    b.set("liquid.colorA", t.color_a)
    b.set("liquid.colorB", t.color_b)
    b.set("liquid.sunToward", t.sun + [-1.0])
    b.set("liquid.sunPos", t.sun_pos + [1.0])
    b.set("liquid.sunFalloff", [t.atten_yd[0] / fr.s, t.atten_yd[1] * fr.s, 1.0 if t.falloff_on else 0.0, 0.0])
    b.set("liquid.ambient", t.ambient + [1.0])
    b.set("liquid.direct", t.direct + [1.0])
    b.set("liquid.specular", t.spec + [t.exponent])
    b.set("liquid.params", [1.0 if t.fogged else 0.0, 0.0, 0.0, 0.0])
    if t.kind == "mediumwater":
        b.set("liquid.reflection", t.reflection + [1.0])
        b.set("liquid.bump", t.bump)
        b.set("liquid.gains", t.gains)
        sem = {
            ("SV_POSITION", 0): [f2b(t.px[0]), f2b(t.px[1]), f2b(0.5), f2b(1.0)],
            ("COLOR", 0): [f2b(x) for x in t.color[:3] + [1.0]],
            ("TEXCOORD", 0): [f2b(x) for x in t.pw + [1.0]],
            ("TEXCOORD", 1): [f2b(x) for x in t.bump_uv[:4]],
            ("TEXCOORD", 2): [f2b(x) for x in t.bump_uv[4:]],
            ("TEXCOORD", 3): [f2b(x) for x in t.foam],
            ("TEXCOORD", 4): [f2b(x) for x in t.depth_uv + t.weight],
        }
        return sem, b.slots, {0: ("tex5", "uv")}
    sem = {
        ("SV_POSITION", 0): [f2b(t.px[0]), f2b(t.px[1]), f2b(0.5), f2b(1.0)],
        ("COLOR", 0): [f2b(x) for x in t.color],
        ("TEXCOORD", 0): [f2b(x) for x in t.pw + [1.0]],
        ("TEXCOORD", 1): [f2b(x) for x in t.depth_uv + t.uv],
        ("TEXCOORD", 2): [f2b(x) for x in t.weight + [0.0, 0.0]],
    }
    return sem, b.slots, {0: ("tex0", "uv")}


def bind_retail_liquid(t, prog):
    b = Blocks()
    fr = t.frame
    b.put(1, 0, t.sun + [-1.0])
    b.put(1, 1, fr.to_view(t.sun_pos) + [1.0])
    b.put(1, 2, [t.atten_yd[0], t.atten_yd[1], 1.0, 0.0] if t.falloff_on else [0.0] * 4)
    b.put(1, 3, t.ambient + [1.0])
    b.put(1, 4, t.direct + [1.0])
    b.put(1, 5, t.spec + [t.exponent])
    # Fog id 1 and the list, or 12.1's no-fog record 8 alone. The froxel
    # composite (c9.w) is left out, as the WMO and M2 ports leave it.
    if t.fogged:
        b.put(1, 8, [1.0, 1.0, 1.0, 1.0])
        b.put(1, 10, [2.0, 3.0, 4.0, float(len(t.fogs))])
    else:
        b.put(1, 8, [float(WMO_NO_FOG)] * 3 + [1.0])
        b.put(1, 10, [8.0, 8.0, 8.0, 1.0])
    b.put(1, 20, t.color_a)
    b.put(1, 21, t.color_b)
    for k, fog in enumerate(t.fogs):
        for i, r in enumerate(fog_to_view(fog, fr)):
            b.put(5, 14 * (1 + k) + i, r)
    for i, r in enumerate(no_fog_record()):
        b.put(5, 14 * WMO_NO_FOG + i, r)
    b.put(5, 172, fr.dir_to_view([0.0, 0.0, 1.0]) + [0.0])
    pv = fr.to_view(t.pw)
    rel = mul(sub(t.pw, fr.C), fr.s)
    if t.kind == "mediumwater":
        b.put(1, 31, t.reflection + [1.0])
        b.put(1, 32, t.bump)
        b.put(1, 36, t.gains)
        sem = {
            ("SV_POSITION", 0): [f2b(t.px[0]), f2b(t.px[1]), f2b(0.5), f2b(1.0)],
            ("TEXCOORD", 0): [f2b(x) for x in pv] + [0],
            ("TEXCOORD", 1): [f2b(x) for x in t.bump_uv[:4]],
            ("TEXCOORD", 2): [f2b(x) for x in t.bump_uv[4:]],
            ("TEXCOORD", 3): [f2b(x) for x in t.foam],
            ("TEXCOORD", 4): [f2b(x) for x in t.depth_uv + t.weight],
            ("TEXCOORD", 5): [f2b(x) for x in rel] + [0],
            ("TEXCOORD", 6): [0, 0, 0, f2b(1.0)],
            ("COLOR", 0): [f2b(x) for x in t.color[:3]],
        }
        return sem, b.slots, {5: ("tex5", "uv")}
    if t.kind == "water":
        sem = {
            ("SV_POSITION", 0): [f2b(t.px[0]), f2b(t.px[1]), f2b(0.5), f2b(1.0)],
            ("COLOR", 0): [f2b(x) for x in t.color],
            ("TEXCOORD", 0): [f2b(x) for x in pv] + [0],
            ("TEXCOORD", 1): [f2b(x) for x in t.depth_uv],
            ("TEXCOORD", 2): [f2b(x) for x in t.uv],
            ("TEXCOORD", 3): [f2b(x) for x in t.weight + [0.0, 0.0]],
            ("TEXCOORD", 4): [f2b(x) for x in rel] + [0],
        }
        return sem, b.slots, {1: ("tex0", "uv")}
    sem = {
        ("SV_POSITION", 0): [f2b(t.px[0]), f2b(t.px[1]), f2b(0.5), f2b(1.0)],
        ("TEXCOORD", 0): [f2b(x) for x in pv] + [0],
        ("TEXCOORD", 1): [f2b(x) for x in t.uv] + [0, 0],
        ("TEXCOORD", 2): [f2b(x) for x in t.weight],
    }
    return sem, b.slots, {0: ("tex0", "uv")}


def run_liquid(args, retail, ours_dir, fxc, work):
    cells = {}
    for kind in LIQUID_KINDS:
        if kind not in retail:
            continue
        entry = {"water": "kLiquidWaterPs", "magma": "kLiquidMagmaPs",
                 "mediumwater": "kLiquidMediumWaterPs"}[kind]
        ours = OurProgram(fxc, ours_dir / f"{entry}.dxbc", work)
        gold = retail[kind].program(0)
        for trial in range(args.trials * 2):
            t = draw_liquid(random.Random(zlib.crc32(f"liquid:{kind}:{trial}".encode())), kind)
            s_o, cb_o, sl_o = bind_ours_liquid(t, ours)
            s_r, cb_r, sl_r = bind_retail_liquid(t, gold)
            out_o = run_program(ours.program, s_o, cb_o, sl_o, {})
            out_r = run_program(gold, s_r, cb_r, sl_r, {})
            worst, where = compare_outputs(out_o, out_r)
            cell = cells.setdefault((LIQUID_KINDS.index(kind), 0), {"trials": 0, "fail": 0, "worst": 0.0,
                                                                    "where": None, "seed": None,
                                                                    "name": f"ps {kind}"})
            cell["trials"] += 1
            if worst > args.tol:
                cell["fail"] += 1
                if worst >= cell["worst"]:
                    cell["worst"], cell["where"], cell["seed"] = worst, where, trial
    return cells


def draw_liquid_vertex(rng, kind):
    t = Situation()
    t.frame = fr = Frame(rng)
    a, v = unit(rng), unit(rng)
    b = normalize(sub(v, mul(a, dot(v, a))))
    t.axes = [a, b, cross(a, b)]
    t.scale = rng.choice([1.0, rng.uniform(0.3, 3.0)])
    z = rng.uniform(1.0, 500.0)
    t.origin = fr.from_view([rng.uniform(-z, z), rng.uniform(-z, z) * 0.6, z])
    t.p = [rng.uniform(-40.0, 40.0) for _ in range(3)]
    t.color = [rng.uniform(0, 1) for _ in range(4)]
    t.uv = [rng.uniform(-8, 8), rng.uniform(-8, 8)]
    t.weight = [rng.choice([0.0, 1.0]), rng.uniform(0.0, 1.0)]
    t.uv_rows = [[rng.uniform(-2, 2), rng.uniform(-2, 2), 0.0, 0.0] for _ in range(3)]
    t.depth_rows = [[rng.uniform(-2, 2), rng.uniform(-2, 2), 0.0, 0.0] for _ in range(3)]
    t.scroll = rng.choice([0.0, rng.uniform(-1, 1)])
    if kind == "procwater":
        # The second bump set's rows, the flow matrix's, and vc29.
        t.bump_rows = [[rng.uniform(-2, 2), rng.uniform(-2, 2), 0.0, 0.0] for _ in range(3)]
        t.flow_rows = [[rng.uniform(-2, 2), rng.uniform(-2, 2), 0.0, 0.0] for _ in range(3)]
        t.anim = [rng.uniform(0.0, math.pi), rng.choice([0.0, rng.uniform(-1, 1)]),
                  rng.choice([0.0, rng.uniform(-1, 1)]), rng.choice([0.25, 0.5, 1.0, rng.uniform(0, 2)])]
    return t


def run_liquid_vertex(args, retail, ours_dir, fxc, work):
    cells = {}
    for kind in LIQUID_VERTEX_KINDS:
        if kind not in retail:
            continue
        entry = {"water": "kLiquidWaterVs", "magma": "kLiquidMagmaVs",
                 "procwater": "kLiquidProcWaterVs"}[kind]
        ours = OurProgram(fxc, ours_dir / f"{entry}.dxbc", work)
        gold = retail[kind].program(0)
        for trial in range(args.trials * 2):
            t = draw_liquid_vertex(random.Random(zlib.crc32(f"liquid_vertex:{kind}:{trial}".encode())), kind)
            fr = t.frame
            b = Ours(ours.layout)
            world = [mul(t.axes[i], t.scale) + [0.0] for i in range(3)] + [t.origin + [1.0]]
            b.matrix("liquid.world", world)
            b.matrix("pass.view", fr.our_view())
            b.matrix("pass.projection", [[1.0 if i == j else 0.0 for j in range(4)] for i in range(4)])
            for r in range(3):
                b.set("liquid.uvRows", t.uv_rows[r], r)
                b.set("liquid.depthRows", t.depth_rows[r], r)
            b.set("liquid.anim", [0.0, t.scroll, 0.0, 0.0])
            if kind == "procwater":
                for r in range(3):
                    b.set("liquid.bumpRows", t.bump_rows[r], r)
                    b.set("liquid.flowRows", t.flow_rows[r], r)
                b.set("liquid.anim", t.anim)
            sem_o = {
                ("POSITION", 0): [f2b(x) for x in t.p] + [0],
                ("COLOR", 0): [f2b(x) for x in t.color],
                ("TEXCOORD", 0): [f2b(x) for x in t.uv] + [0, 0],
                ("BLENDWEIGHT", 0): [f2b(x) for x in t.weight] + [0, 0],
            }
            g = Blocks()
            at = lambda q, k: fr.to_view(wmo_model(t, q))[k]  # noqa: E731
            # Row vectors: the model's axes in view space, then its origin.
            origin = [at([0.0, 0.0, 0.0], k) for k in range(3)]
            for i in range(3):
                e = [1.0 if j == i else 0.0 for j in range(3)]
                g.put(1, 4 + i, [at(e, k) - origin[k] for k in range(3)] + [0.0])
            g.put(1, 7, origin + [1.0])
            for r, reg in enumerate((13, 14, 16)):
                g.put(1, reg, t.uv_rows[r])
            if kind == "procwater":
                for r in range(3):
                    g.put(1, (17, 18, 20)[r], t.bump_rows[r])
                    g.put(1, (21, 22, 24)[r], t.depth_rows[r])
                    g.put(1, (25, 26, 28)[r], t.flow_rows[r])
                g.put(1, 29, t.anim)
            else:
                for r, reg in enumerate((17, 18, 20)):
                    g.put(1, reg, t.depth_rows[r])
                g.put(1, 29, [0.0, t.scroll, 0.0, 0.0])
            sem_r = {
                ("POSITION", 0): [f2b(x) for x in t.p] + [0],
                ("COLOR", 0): [f2b(x) for x in t.color],
                ("TEXCOORD", 0): [f2b(x) for x in t.uv] + [0, 0],
                ("TEXCOORD", 1): [f2b(x) for x in t.weight] + [0, 0],
            }
            out_o = run_program(ours.program, sem_o, b.slots, {}, {})
            out_r = run_program(gold, sem_r, g.slots, {}, {})
            o = lambda name, i: output_semantic(out_o, ours.program, name, i)  # noqa: E731
            r = lambda name, i: output_semantic(out_r, gold, name, i)  # noqa: E731
            pairs = []

            def cmp(label, xs, ys):
                pairs.extend((f"{label}[{k}]", x, y) for k, (x, y) in enumerate(zip(xs, ys)))

            po = o("TEXCOORD", 0)
            cmp("position", fr.to_view(po[:3]), r("TEXCOORD", 0)[:3])
            du = o("TEXCOORD", 1)
            if kind == "procwater":
                cmp("COLOR0", o("COLOR", 0)[:3], r("COLOR", 0))
                cmp("bump0", du, r("TEXCOORD", 1))
                cmp("bump1", o("TEXCOORD", 2), r("TEXCOORD", 2))
                cmp("foam", o("TEXCOORD", 3), r("TEXCOORD", 3))
                cmp("depth", o("TEXCOORD", 4), r("TEXCOORD", 4))
            elif kind == "water":
                cmp("COLOR0", o("COLOR", 0), r("COLOR", 0))
                cmp("depth", du[:2], r("TEXCOORD", 1))
                cmp("uv", du[2:], r("TEXCOORD", 2))
                cmp("raw", o("TEXCOORD", 2)[:2], r("TEXCOORD", 3))
            else:
                cmp("uv", du[2:], r("TEXCOORD", 1)[:2])
                cmp("raw", o("TEXCOORD", 2)[:2], r("TEXCOORD", 2))
            worst, where = 0.0, None
            for label, x, y in pairs:
                d = math.inf if (math.isnan(x) != math.isnan(y)) else (
                    0.0 if math.isnan(x) else abs(x - y) / max(1.0, abs(x), abs(y)))
                if d > worst:
                    worst, where = d, (label, x, y)
            cell = cells.setdefault((LIQUID_VERTEX_KINDS.index(kind), 0), {"trials": 0, "fail": 0,
                                                                           "worst": 0.0, "where": None,
                                                                           "seed": None, "name": f"vs {kind}"})
            cell["trials"] += 1
            if worst > args.tol:
                cell["fail"] += 1
                if worst >= cell["worst"]:
                    cell["worst"], cell["where"], cell["seed"] = worst, where, trial
    return cells


# ---------------------------------------------------------------------------
# WMO detail doodads (wow_detail_doodad.slang): psDetailDoodad against
# pixel/detaildoodad's WMO permutations 2 + 4·shadows + 8·mode + 24·ramp, and
# vsDetailDoodad against vertex/detaildoodad's permutation 2.
# ---------------------------------------------------------------------------

def detail_perm(shadows, mode, ramp):
    return 2 + 4 * shadows + 8 * mode + 24 * ramp


def draw_detail(rng, shadows, mode, ramp):
    t = Situation()
    t.frame = fr = Frame(rng)
    t.shadows, t.mode, t.ramp = shadows, mode, ramp
    t.px = [rng.randrange(0, 2048) + 0.5, rng.randrange(0, 2048) + 0.5]
    z = rng.uniform(0.5, 400.0)
    t.pv = [rng.uniform(-z, z), rng.uniform(-z, z) * 0.6, z]
    t.pw = fr.from_view(t.pv)
    t.nw = unit(rng)
    t.uv0 = [rng.uniform(-2, 2), rng.uniform(-2, 2)]
    t.uv1 = [rng.uniform(-2, 2), rng.uniform(-2, 2)]
    t.fade = rng.choice([1.0, rng.uniform(0.0, 1.0)])
    t.color = [rng.uniform(0, 1) for _ in range(4)]
    t.interior = rng.random() < 0.4
    t.sky = [rng.uniform(0, 1.2) for _ in range(3)]
    t.horizon = [rng.uniform(0, 1.2) for _ in range(3)]
    t.ground = [rng.uniform(0, 1.2) for _ in range(3)]
    t.sun_dir = unit(rng)
    t.sun_diffuse = [rng.uniform(0, 1) for _ in range(3)]
    t.sun_pos = add(t.pw, mul(unit(rng), rng.uniform(0, 80) / fr.s))
    t.atten_on = not t.interior and rng.random() < 0.3
    t.atten_yd = (rng.uniform(0, 40), 1.0 / rng.uniform(1, 60))
    t.ramp_sb = [rng.uniform(0.05, 0.5), rng.uniform(-1.0, 0.5)]
    t.fogs = random_fog_list(rng, fr)
    t.interior_fog = random_fog(rng, fr)
    t.cascade_rows = random_cascade_rows(rng)
    t.clouds = [[rng.uniform(-1, 1) for _ in range(4)] for _ in range(2)] + \
               [[rng.uniform(0, 1.5), rng.uniform(0.01, 0.2), rng.uniform(-50, 50), rng.uniform(-50, 50)]
                for _ in range(3)]
    return t


def bind_ours_detail(t, prog):
    b = Ours(prog.layout)
    fr = t.frame
    b.matrix("pass.view", fr.our_view())
    b.set("pass.cameraPosWS", fr.C + [0.0])
    put_our_fog(b, "pass.fog", t, fr)
    put_our_interior_fog(b, "pass.interiorFog", t.interior_fog, fr)
    b.set("pass.clusterCount", [0.0, 0.0, 0.0, 0.0])
    for r, row in enumerate(t.cascade_rows):
        b.set("pass.shadowRows", row, r)
    b.set("detail.params", [1.0, float(t.mode), float(t.ramp), float(t.shadows)])
    b.set("detail.ramp", t.ramp_sb + [0.0, 0.0])
    b.set("detail.light.sky", t.sky + [0.0])
    b.set("detail.light.horizon", t.horizon + [0.0])
    b.set("detail.light.ground", t.ground + [0.0])
    b.set("detail.light.direction", t.sun_dir + [0.0])
    b.set("detail.light.position", t.sun_pos + [0.0])
    b.set("detail.light.attenuation", [t.atten_yd[0] / fr.s, t.atten_yd[1] * fr.s,
                                       1.0 if t.atten_on else 0.0, 0.0])
    b.set("detail.light.diffuse", [0.0] * 4 if t.interior else t.sun_diffuse + [1.0])
    b.set("detail.source", [3.0 if t.interior else 1.0, 0.0, 1.0, 0.0])
    for r, row in enumerate(t.clouds):
        b.set("detail.cloud", row, r)
    sem = {
        ("SV_POSITION", 0): [f2b(t.px[0]), f2b(t.px[1]), f2b(0.5), f2b(1.0)],
        ("COLOR", 0): [f2b(x) for x in t.color],
        ("TEXCOORD", 0): [f2b(x) for x in t.pw + [1.0]],
        ("TEXCOORD", 1): [f2b(x) for x in t.nw] + [0],
        ("TEXCOORD", 2): [f2b(x) for x in t.uv0 + t.uv1],
        ("TEXCOORD", 3): [f2b(t.fade), f2b(1.0), 0, 0],
    }
    slots = {0: ("tex0", "uv"), 2: ("tex2", "uv"), 3: ("tex3", "uv"), 4: ("tex4", "uv"),
             5: ("tex17", "uv"), 6: ("tex18", "uv"), 7: ("tex19", "uv"), 11: ("cascades", "cmp")}
    return sem, b.slots, slots


def bind_retail_detail(t, prog):
    """``WorldRender_SetPerViewPSResources`` and ``DetailDoodad_DrawBatches``' registers."""
    b = Blocks()
    fr = t.frame
    up = fr.dir_to_view([0.0, 0.0, 1.0])
    for r, row in enumerate(t.clouds):
        b.put(0, r, row)
    b.put(1, 0, t.ramp_sb + [0.0, 0.0])
    # Fog id 0 alone indoors, the zone's list (id 1) outdoors.
    fid = 0 if t.interior else 1
    b.put(3, 0, [float(fid)] * 3 + [0.0])
    b.put(3, 2, [2.0, 3.0, 4.0, float(len(t.fogs))] if fid == 1 else [8.0, 8.0, 8.0, 1.0])
    for k, fog in enumerate(t.fogs):
        for i, r in enumerate(fog_to_view(fog, fr)):
            b.put(5, 14 * (1 + k) + i, r)
    for i, r in enumerate(no_fog_record()):
        b.put(5, 14 * WMO_NO_FOG + i, r)
    for i, r in enumerate(fog_to_view(t.interior_fog, fr)):
        b.put(5, i, r)
    b.put(5, 172, up + [0.0])
    b.put(6, 1, [1.0, 1.0, 0.0, 0.0])
    b.put(8, 0, t.sky + [0.0])
    b.put(8, 1, t.horizon + [0.0])
    b.put(8, 2, t.ground + [0.0])
    b.put(8, 3, fr.dir_to_view(t.sun_dir) + [1.0])
    b.put(8, 4, fr.to_view(t.sun_pos) + [0.0])
    b.put(8, 5, [t.atten_yd[0], t.atten_yd[1], 1.0, 0.0] if t.atten_on else [0.0] * 4)
    b.put(8, 6, [0.0] * 4 if t.interior else t.sun_diffuse + [1.0])
    b.put(8, 10, up + [0.0])
    for r, row in enumerate(t.cascade_rows):
        b.put(9, r, row)
    sem = {
        ("SV_POSITION", 0): [f2b(t.px[0]), f2b(t.px[1]), f2b(0.5), f2b(1.0)],
        ("COLOR", 0): [f2b(x) for x in t.color],
        ("TEXCOORD", 0): [f2b(x) for x in t.pv] + [0],
        ("TEXCOORD", 1): [f2b(x) for x in fr.dir_to_view(t.nw)] + [0],
        ("TEXCOORD", 2): [f2b(x) for x in t.uv0] + [0, 0],
        ("TEXCOORD", 3): [f2b(x) for x in t.uv1] + [0, 0],
        ("TEXCOORD", 4): [f2b(t.fade), f2b(1.0), 0, 0],
    }
    slots = {0: ("tex0", "uv"), 2: ("tex2", "uv"), 3: ("tex3", "uv"), 4: ("tex4", "uv"),
             5: ("cascades", "cmp"), 6: ("tex17", "uv"), 7: ("tex18", "uv"), 8: ("tex19", "uv")}
    return sem, b.slots, slots


def run_detail(args, retail, ours_dir, fxc, work):
    if "detaildoodad" not in retail:
        return {}
    ours = OurProgram(fxc, ours_dir / "kDetailDoodadPs.dxbc", work)
    cells = {}
    for shadows in (0, 1):
        for mode in (0, 1, 2):
            for ramp in (0, 1):
                perm = detail_perm(shadows, mode, ramp)
                gold = retail["detaildoodad"].program(perm)
                for trial in range(args.trials):
                    rng = random.Random(zlib.crc32(f"detail:{perm}:{trial}".encode()))
                    t = draw_detail(rng, shadows, mode, ramp)
                    s_o, cb_o, sl_o = bind_ours_detail(t, ours)
                    s_r, cb_r, sl_r = bind_retail_detail(t, gold)
                    out_o = run_program(ours.program, s_o, cb_o, sl_o, {})
                    out_r = run_program(gold, s_r, cb_r, sl_r, {})
                    cell = cells.setdefault((perm, 0), {"trials": 0, "fail": 0, "worst": 0.0, "where": None,
                                                        "seed": None, "name": f"ps perm {perm:2d}"})
                    cell["trials"] += 1
                    bad = False
                    if out_o.discarded != out_r.discarded:
                        bad, worst, where = True, math.inf, ("discard", out_o.discarded, out_r.discarded)
                    elif not out_o.discarded:
                        worst, where = compare_outputs(out_o, out_r)
                        bad = worst > args.tol
                    if bad:
                        cell["fail"] += 1
                        if worst >= cell["worst"]:
                            cell["worst"], cell["where"], cell["seed"] = worst, where, trial
    return cells


def draw_detail_vertex(rng):
    t = Situation()
    t.frame = fr = Frame(rng)
    a, v = unit(rng), unit(rng)
    b = normalize(sub(v, mul(a, dot(v, a))))
    t.axes = [a, b, cross(a, b)]
    t.scale = rng.choice([1.0, rng.uniform(0.3, 3.0)])
    z = rng.uniform(1.0, 400.0)
    t.origin = fr.from_view([rng.uniform(-z, z), rng.uniform(-z, z) * 0.6, z])
    t.p = [rng.uniform(-1.5, 1.5), rng.uniform(-1.5, 1.5), rng.uniform(0.0, 2.0)]
    t.uv0 = [rng.uniform(-2, 2), rng.uniform(-2, 2)]
    t.sw = [rng.uniform(0, 1.5), rng.uniform(0, 1)]
    t.uv1 = [rng.uniform(-2, 2), rng.uniform(-2, 2)]
    unorm = lambda: rng.randrange(0, 256) / 255.0  # noqa: E731
    t.nrm = [unorm() for _ in range(4)]
    t.col1 = [unorm() for _ in range(4)]
    t.ipos = [rng.uniform(-40, 40), rng.uniform(-40, 40), rng.uniform(-10, 10)]
    t.rot = [unorm() for _ in range(4)]
    t.isc = [unorm(), unorm(), 0.0, 0.0]
    if rng.random() < 0.5:
        t.upright = [[1.0, 0.0, 0.0, 0.0], [0.0, 1.0, 0.0, 0.0], [0.0, 0.0, 1.0, 0.0]]
    else:
        x, y = unit(rng), unit(rng)
        y = normalize(sub(y, mul(x, dot(y, x))))
        t.upright = [r + [0.0] for r in (x, y, cross(x, y))]
    t.c4 = 1.0 / (t.scale * fr.s) if rng.random() < 0.5 else rng.uniform(0.2, 3.0)
    t.wind = [rng.uniform(0, 31.4), rng.uniform(0.5, 2.5), rng.choice([0.0, rng.uniform(0, 2)]),
              rng.uniform(1, 4)]
    t.pusher = [rng.uniform(-40, 40), rng.uniform(-40, 40), rng.uniform(-5, 5), 0.0]
    d = rng.uniform(40, 320)
    k = 1.0 / (0.2 * d)
    t.fade = [-k, k * d, 0.0, 0.0]
    return t


def run_detail_vertex(args, retail, ours_dir, fxc, work):
    if "detaildoodad" not in retail:
        return {}
    ours = OurProgram(fxc, ours_dir / "kDetailDoodadVs.dxbc", work)
    gold = retail["detaildoodad"].program(2)
    cells = {}
    for trial in range(args.trials * 4):
        t = draw_detail_vertex(random.Random(zlib.crc32(f"detail_vertex:{trial}".encode())))
        fr = t.frame
        b = Ours(ours.layout)
        world = [mul(t.axes[i], t.scale) + [0.0] for i in range(3)] + [t.origin + [1.0]]
        b.matrix("detail.world", world)
        b.matrix("pass.view", fr.our_view())
        b.matrix("pass.projection", [[1.0 if i == j else 0.0 for j in range(4)] for i in range(4)])
        b.set("pass.cameraPosWS", fr.C + [0.0])
        b.set("pass.fog.frame", fr.C + [fr.s])
        for r in range(3):
            b.set("detail.upright", t.upright[r], r)
        b.set("detail.params", [t.c4, 0.0, 0.0, 0.0])
        b.set("detail.wind", t.wind)
        b.set("detail.pusher", t.pusher)
        b.set("detail.fade", t.fade)
        sem_o = {
            ("POSITION", 0): [f2b(x) for x in t.p] + [0],
            ("TEXCOORD", 0): [f2b(x) for x in t.uv0 + t.sw],
            ("TANGENT", 0): [f2b(x) for x in t.uv1] + [0, 0],
            ("NORMAL", 0): [f2b(x) for x in t.nrm],
            ("COLOR", 0): [f2b(x) for x in t.col1],
            ("BINORMAL", 0): [f2b(x) for x in t.ipos] + [0],
            ("BLENDINDICES", 0): [f2b(x) for x in t.rot],
            ("BLENDWEIGHT", 0): [f2b(x) for x in t.isc],
        }
        g = Blocks()
        at = lambda q, k: fr.to_view(wmo_model(t, q))[k]  # noqa: E731
        for k in range(3):
            o = at([0.0, 0.0, 0.0], k)
            g.put(1, k, [at([1.0 if j == i else 0.0 for j in range(3)], k) - o for i in range(3)] + [o])
        g.put(1, 3, [0.0, 0.0, 0.0, 1.0])
        g.put(1, 4, [t.c4, 0.0, 0.0, 0.0])
        g.put(1, 6, t.wind)
        g.put(1, 7, t.pusher)
        g.put(2, 0, t.fade)
        for r in range(3):
            g.put(3, r, t.upright[r])
        for r in range(4):
            g.put(4, r, [1.0 if j == r else 0.0 for j in range(4)])
        sem_r = {
            ("POSITION", 0): [f2b(x) for x in t.p] + [0],
            ("TEXCOORD", 0): [f2b(x) for x in t.uv0] + [0, 0],
            ("TEXCOORD", 1): [f2b(x) for x in t.sw] + [0, 0],
            ("TEXCOORD", 2): [f2b(x) for x in t.uv1] + [0, 0],
            ("NORMAL", 0): [f2b(x) for x in t.nrm],
            ("COLOR", 0): [f2b(x) for x in (0.5, 0.5, 0.5, 1.0)],
            ("COLOR", 1): [f2b(x) for x in t.col1],
            ("TEXCOORD", 3): [f2b(x) for x in t.ipos] + [0],
            ("TEXCOORD", 4): [f2b(x) for x in t.rot],
            ("TEXCOORD", 5): [f2b(x) for x in t.isc],
        }
        out_o = run_program(ours.program, sem_o, b.slots, {}, {})
        out_r = run_program(gold, sem_r, g.slots, {}, {})
        o = lambda name, i: output_semantic(out_o, ours.program, name, i)  # noqa: E731
        r = lambda name, i: output_semantic(out_r, gold, name, i)  # noqa: E731
        pairs = []

        def cmp(label, xs, ys):
            pairs.extend((f"{label}[{k}]", x, y) for k, (x, y) in enumerate(zip(xs, ys)))

        cmp("COLOR0", o("COLOR", 0), r("COLOR", 0))
        cmp("position", fr.to_view(o("TEXCOORD", 0)[:3]), r("TEXCOORD", 0)[:3])
        cmp("normal", fr.dir_to_view(o("TEXCOORD", 1)[:3]), r("TEXCOORD", 1)[:3])
        uv = o("TEXCOORD", 2)
        cmp("uv0", uv[:2], r("TEXCOORD", 2)[:2])
        cmp("uv1", uv[2:], r("TEXCOORD", 3)[:2])
        cmp("fade", o("TEXCOORD", 3)[:2], r("TEXCOORD", 4)[:2])
        worst, where = 0.0, None
        for label, x, y in pairs:
            dd = math.inf if (math.isnan(x) != math.isnan(y)) else (
                0.0 if math.isnan(x) else abs(x - y) / max(1.0, abs(x), abs(y)))
            if dd > worst:
                worst, where = dd, (label, x, y)
        cell = cells.setdefault((0, 0), {"trials": 0, "fail": 0, "worst": 0.0, "where": None,
                                         "seed": None, "name": "vs perm 2"})
        cell["trials"] += 1
        if worst > args.tol:
            cell["fail"] += 1
            if worst >= cell["worst"]:
                cell["worst"], cell["where"], cell["seed"] = worst, where, trial
    return cells


def report(cells, known, out):
    unexpected = []
    items = {}  # plan item -> whether any of its cells failed
    for (pid, blend), c in sorted(cells.items()):
        item = known.get((pid, blend))
        failed = c["fail"] > 0
        mark = "ok  " if not failed else "FAIL"
        note = f" [{item}]" if item else ""
        if item:
            items[item] = items.get(item, False) or failed
            mark = "knwn" if failed else mark
        elif failed:
            unexpected.append((pid, blend))
        detail = f" worst={c['worst']:.3g} trial={c['seed']} at {c['where']}" if failed else ""
        label = c.get("name") or f"ps {pid:2d} blend {blend}"
        print(f"  [{mark}] {label}: {c['fail']}/{c['trials']}{detail}{note}",
              file=out)
    # A single known cell can pass by chance (an alpha key discarding most of its
    # trials); a whole item passing means it has landed.
    stale = sorted(item for item, failed in items.items() if not failed)
    return unexpected, stale


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--case", default="combiners", choices=sorted(CASES))
    ap.add_argument("--bls", required=True, help="folder holding the retail .bls files")
    ap.add_argument("--ours", required=True, help="the build's shaders folder (.dxbc)")
    ap.add_argument("--fxc", required=True)
    ap.add_argument("--ids", default="")
    ap.add_argument("--trials", type=int, default=64)
    ap.add_argument("--tol", type=float, default=1e-3)
    ap.add_argument("--report-only", action="store_true",
                    help="print the table and exit 0 (development)")
    args = ap.parse_args(argv)

    bls = Path(args.bls)
    with tempfile.TemporaryDirectory(prefix="wow_oracle_") as wd:
        work = Path(wd)
        retail = {}
        for p in sorted(bls.glob("*.bls")):
            retail[p.stem] = RetailFamily(args.fxc, p, work)
        run = {"projected": run_projected, "vertex": run_vertex, "shadow": run_shadow,
               "shadowmask": run_shadowmask, "assao": run_assao,
               **dict.fromkeys(WMO_CASES, run_wmo),
               "wmo_vertex": run_wmo_vertex, "liquid": run_liquid,
               "liquid_vertex": run_liquid_vertex, "detail": run_detail,
               "detail_vertex": run_detail_vertex}.get(args.case, run_combiners)
        cells = run(args, retail, Path(args.ours), args.fxc, work)
    unexpected, stale = report(cells, KNOWN.get(args.case, {}), sys.stdout)
    if args.report_only:
        return 0
    if unexpected:
        print(f"FAIL: {len(unexpected)} cells disagree with 12.1: {unexpected}")
    if stale:
        print(f"FAIL: every cell of {stale} agrees with 12.1 now; drop them from KNOWN")
    if not cells:
        print("FAIL: nothing ran")
        return 1
    return 1 if (unexpected or stale) else 0


if __name__ == "__main__":
    sys.exit(main())
