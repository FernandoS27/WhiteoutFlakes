#!/usr/bin/env python
"""Checks a binary .mdx against what Warcraft III 3.0's loader requires.

usage: python mdx_lint.py <file-or-dir> [...] [--summary] [--only CODE,CODE] [--json out.json]

Each finding is a code and a line. The codes starting with F are conditions the
3.0 binary refuses or reads out of bounds on; W are things it tolerates.

It reads the bytes with its own reader, on purpose: a layout mistake that
WhiteoutLib's writer and parser share reads back as correct through them.
`mdx_export_sweep.py` runs it over a folder of exports.
"""
import argparse
import json
import math
import os
import struct
import sys

F32 = ('f', 4)
V3 = ('3f', 12)
Q4 = ('4f', 16)
U32 = ('I', 4)

TRACKS = {
    b'KGTR': V3, b'KGRT': Q4, b'KGSC': V3,
    b'KGAO': F32, b'KGAC': V3,
    b'KMTF': U32, b'KMTA': F32, b'KMTE': F32, b'KFC3': V3, b'KFCA': F32, b'KFTC': F32,
    b'KTAT': V3, b'KTAR': Q4, b'KTAS': V3,
    b'KLAS': F32, b'KLAE': F32, b'KLAC': V3, b'KLAI': F32, b'KLBI': F32, b'KLBC': V3,
    b'KLAV': F32, b'KLSS': F32, b'KLSE': F32, b'KLQF': F32, b'KLLF': F32, b'KLDA': F32,
    b'KATV': F32,
    b'KPEE': F32, b'KPEG': F32, b'KPLN': F32, b'KPLT': F32, b'KPEL': F32, b'KPES': F32,
    b'KPEV': F32,
    b'KP2S': F32, b'KP2R': F32, b'KP2L': F32, b'KP2G': F32, b'KP2E': F32, b'KP2N': F32,
    b'KP2W': F32, b'KP2V': F32,
    b'KRHA': F32, b'KRHB': F32, b'KRAL': F32, b'KRCO': V3, b'KRTX': U32, b'KRVS': F32,
    b'KCTR': V3, b'KCRL': F32, b'KTTR': V3, b'KCVS': F32, b'IDUF': F32, b'ELAF': F32,
    b'PTSF': F32,
    b'KPPL': F32, b'KPPE': F32, b'KPPS': F32, b'KPPC': V3, b'KPPA': F32, b'KPPV': F32,
}

EVENT_PREFIXES = (b'SPL', b'FPT', b'SND', b'SPN', b'UBR', b'MRF', b'MRD')


class Track:
    __slots__ = ('tag', 'count', 'interp', 'gs', 'times', 'values', 'owner')


class Lint:
    def __init__(self, path):
        self.path = path
        self.d = open(path, 'rb').read()
        self.out = []
        self.version = 800
        self.tracks = []
        self.objects = []          # (chunk, name, objectId, parentId, flags) in read order
        self.seqs = []
        self.glbs = []
        self.textures = []
        self.materials = []        # list of layers: dict
        self.material_records = [] # each material's whole record, as bytes
        self.txan = 0
        self.geosets = []
        self.geoa = []
        self.bones = []
        self.cams = 0
        self.pivots = None
        self.counts = {}

    def say(self, code, text):
        self.out.append((code, text))

    def u32(self, p):
        return struct.unpack_from('<I', self.d, p)[0]

    def f32(self, p):
        return struct.unpack_from('<f', self.d, p)[0]

    def text(self, p, n):
        return self.d[p:p + n].split(b'\0')[0].decode('latin-1')

    # ---- tracks ---------------------------------------------------------
    def track(self, p, end, owner):
        """One track chunk at p; returns the offset after it, or None."""
        tag = self.d[p:p + 4]
        if tag not in TRACKS:
            self.say('F-unknown-track', '%s: unknown track tag %r at %d' % (owner, tag, p))
            return None
        count, interp, gs = struct.unpack_from('<III', self.d, p + 4)
        fmt, size = TRACKS[tag]
        integer = TRACKS[tag] is U32
        per = 3 if (interp > 1 and not integer) else 1
        stride = 4 + size * per
        if integer and interp > 1:
            self.say('F-uint-smooth', '%s: %s is an integer track written %s; the game reads '
                     '8 bytes a key whatever the type' % (owner, tag.decode(), interp))
            stride = 4 + size * 3   # what our writer would have written
        q = p + 16
        if count == 0:
            self.say('F-zero-keys', '%s: track %s has no keys' % (owner, tag.decode()))
        if interp > 3:
            self.say('F-interp', '%s: track %s interpolation %d' % (owner, tag.decode(), interp))
        if q + stride * count > end:
            self.say('F-track-overrun', '%s: track %s runs past its record' % (owner, tag.decode()))
            return None
        t = Track()
        t.tag, t.count, t.interp, t.gs, t.owner = tag, count, interp, gs, owner
        t.times = []
        t.values = []
        for k in range(count):
            t.times.append(struct.unpack_from('<i', self.d, q)[0])
            t.values.append(struct.unpack_from('<' + fmt, self.d, q + 4))
            q += stride
        self.tracks.append(t)
        return q

    def tracks_until(self, p, end, owner):
        found = []
        while p is not None and p + 16 <= end:
            before = len(self.tracks)
            p = self.track(p, end, owner)
            found += self.tracks[before:]
        if p is not None and p != end:
            self.say('F-record-size', '%s: %d stray bytes after its tracks' % (owner, end - p))
        return found

    def node(self, p, chunk):
        """A generic object at p. Returns (end, name, tracks)."""
        size = self.u32(p)
        name = self.text(p + 4, 80)
        oid, parent, flags = struct.unpack_from('<III', self.d, p + 84)
        owner = '%s "%s"' % (chunk, name)
        if size < 96:
            self.say('F-record-size', '%s: node size %d' % (owner, size))
            return p + 96, name, []
        tr = self.tracks_until(p + 96, p + size, owner)
        self.objects.append((chunk, name, oid, parent, flags))
        return p + size, name, tr

    # ---- chunks ---------------------------------------------------------
    def run(self):
        d = self.d
        if d[:4] != b'MDLX':
            self.say('F-magic', 'not an MDX')
            return self
        p = 4
        order = []
        while p + 8 <= len(d):
            tag = d[p:p + 4]
            size = self.u32(p + 4)
            body = p + 8
            if body + size > len(d):
                self.say('F-chunk-overrun', '%r: section length is greater than the bytes '
                         'remaining' % tag)
                break
            order.append(tag)
            handler = getattr(self, 'c_' + tag.decode('latin-1'), None)
            if handler:
                try:
                    handler(body, size)
                except struct.error as error:
                    self.say('F-parse', '%s: %s' % (tag.decode('latin-1'), error))
            p = body + size
        self.cross()
        return self

    def c_VERS(self, p, size):
        self.version = self.u32(p)

    def c_MODL(self, p, size):
        if size != 372:
            self.say('F-chunk-size', 'MODL is %d bytes' % size)
        self.extent('Model', p + 340)

    def extent(self, owner, p, zero_ok=False):
        r = self.f32(p)
        lo = struct.unpack_from('<3f', self.d, p + 4)
        hi = struct.unpack_from('<3f', self.d, p + 16)
        vals = (r,) + lo + hi
        if not all(math.isfinite(v) for v in vals):
            self.say('F-extent-nan', '%s: extent holds a NaN or infinity' % owner)
            return None
        if any(a > b for a, b in zip(lo, hi)):
            self.say('W-extent-inverted', '%s: minimum above maximum %s %s' % (owner, lo, hi))
        if all(v == 0 for v in vals):
            if not zero_ok:
                self.say('W-extent-zero', '%s: extent is all zero' % owner)
            return (r, lo, hi)
        if r == 0:
            self.say('W-radius-zero', '%s: BoundsRadius 0 with a box' % owner)
        return (r, lo, hi)

    def c_SEQS(self, p, size):
        if size % 132:
            self.say('F-chunk-size', 'SEQS is not a whole number of sequences')
        for i in range(size // 132):
            q = p + i * 132
            name = self.text(q, 80)
            start, end = struct.unpack_from('<II', self.d, q + 80)
            ext = self.extent('Sequence "%s"' % name, q + 104)
            self.seqs.append((name, start, end, ext))
            if end < start:
                self.say('F-seq-interval', 'Sequence "%s": interval %d..%d' % (name, start, end))
            if end == start:
                self.say('W-seq-empty', 'Sequence "%s": zero length' % name)
        if len(self.seqs) > 255:
            self.say('F-seq-255', '%d sequences; the game counts them in a byte' % len(self.seqs))
        spans = sorted((s, e, n) for n, s, e, _ in self.seqs)
        for a, b in zip(spans, spans[1:]):
            if b[0] < a[1]:
                self.say('W-seq-overlap', 'Sequences "%s" and "%s" overlap' % (a[2], b[2]))
        names = [n for n, _, _, _ in self.seqs]
        for n in sorted(set(names)):
            if names.count(n) > 1:
                self.say('W-seq-dup-name', 'Sequence name "%s" used %d times' % (n, names.count(n)))

    def c_GLBS(self, p, size):
        self.glbs = list(struct.unpack_from('<%dI' % (size // 4), self.d, p))
        for i, g in enumerate(self.glbs):
            if g == 0:
                self.say('W-glbs-zero', 'GlobalSequence %d has duration 0' % i)

    def c_TEXS(self, p, size):
        if size % 268:
            self.say('F-chunk-size', 'TEXS is not a whole number of textures')
        for i in range(size // 268):
            q = p + i * 268
            self.textures.append((self.u32(q), self.text(q + 4, 260), self.u32(q + 264)))

    def c_MTLS(self, p, size):
        end = p + size
        while p < end:
            msize = self.u32(p)
            q = p + 12
            if 800 < self.version < 1100:
                q += 80
            if self.d[q:q + 4] != b'LAYS':
                self.say('F-parse', 'Material %d: no LAYS' % len(self.materials))
                return
            n = self.u32(q + 4)
            q += 8
            layers = []
            for li in range(n):
                owner = 'Material %d layer %d' % (len(self.materials), li)
                lsize = self.u32(q)
                lend = q + lsize
                filt, flags, tex, txa, coord = struct.unpack_from('<5I', self.d, q + 4)
                r = q + 28
                if self.version > 800:
                    r += 4
                if self.version > 900:
                    r += 20
                texs = []
                flip = []
                if self.version >= 1100:
                    shader, nsub = struct.unpack_from('<II', self.d, r)
                    r += 8
                    for s in range(nsub):
                        texs.append(self.u32(r))
                        r += 8
                        if self.d[r:r + 4] == b'KMTF':
                            before = len(self.tracks)
                            r = self.track(r, lend, owner + ' texture %d' % s)
                            flip += self.tracks[before:]
                            if r is None:
                                break
                else:
                    shader = 0
                    texs.append(tex)
                tr = self.tracks_until(r, lend, owner) if r is not None else []
                flip += [t for t in tr if t.tag == b'KMTF']
                layers.append(dict(filter=filt, flags=flags, texs=texs, txan=txa, coord=coord,
                                   shader=shader, flip=flip, owner=owner,
                                   raw=bytes(self.d[q:lend])))
                q = lend
            self.materials.append(layers)
            self.material_records.append(bytes(self.d[p + 4:p + msize]))
            p += msize

    def c_TXAN(self, p, size):
        end = p + size
        while p < end:
            s = self.u32(p)
            self.tracks_until(p + 4, p + s, 'TextureAnim %d' % self.txan)
            self.txan += 1
            p += s

    def c_GEOS(self, p, size):
        end = p + size
        while p < end:
            gsize = self.u32(p)
            gi = len(self.geosets)
            owner = 'Geoset %d' % gi
            q = p + 4
            g = {}
            for tag, width in ((b'VRTX', 12), (b'NRMS', 12), (b'PTYP', 4), (b'PCNT', 4),
                               (b'PVTX', 2), (b'GNDX', 1), (b'MTGC', 4), (b'MATS', 4)):
                if self.d[q:q + 4] != tag:
                    self.say('F-geoset-tag', '%s: expected %s' % (owner, tag.decode()))
                    self.geosets.append(g)
                    p += gsize
                    break
                n = self.u32(q + 4)
                g[tag] = (q + 8, n)
                q += 8 + n * width
            else:
                g['material'], g['selgroup'], g['selflags'] = struct.unpack_from('<3I', self.d, q)
                q += 12
                if self.version > 800:
                    g['lod'] = self.u32(q)
                    g['name'] = self.text(q + 4, 80)
                    q += 84
                g['extent'] = self.extent(owner, q, zero_ok=True)
                q += 28
                nx = self.u32(q)
                q += 4
                g['seqext'] = nx
                for k in range(nx):
                    self.extent('%s sequence extent %d' % (owner, k), q, zero_ok=True)
                    q += 28
                g['uvs'] = []
                while q + 8 <= p + gsize:
                    tag = self.d[q:q + 4]
                    n = self.u32(q + 4)
                    if tag == b'TANG':
                        g['tang'] = (q + 8, n)
                        q += 8 + 16 * n
                        if n == 0:
                            self.say('F-zero-tang', '%s: zero length tangent section' % owner)
                    elif tag == b'SKIN':
                        g['skin'] = (q + 8, n)
                        q += 8 + (2 * n if self.version >= 1400 else n)
                        if n == 0:
                            self.say('F-zero-skin', '%s: zero length skin section' % owner)
                    elif tag == b'UVAS':
                        q += 8
                        if n > 16:
                            self.say('F-uvas', '%s: %d texture coordinate layers' % (owner, n))
                        for k in range(n):
                            if self.d[q:q + 4] != b'UVBS':
                                self.say('F-geoset-tag', '%s: expected UVBS' % owner)
                                q = p + gsize
                                break
                            m = self.u32(q + 4)
                            g['uvs'].append((q + 8, m))
                            q += 8 + 8 * m
                    else:
                        self.say('W-geoset-unknown', '%s: unknown optional %r' % (owner, tag))
                        break
                if q != p + gsize:
                    self.say('F-record-size', '%s: size does not match its contents' % owner)
                self.geoset(owner, g)
                self.geosets.append(g)
                p += gsize

    def geoset(self, owner, g):
        d = self.d
        vp, vn = g[b'VRTX']
        if vn > 0xFFFF:
            self.say('F-geoset-65535', '%s: %d vertices; the game builds no geoset past 65535 '
                     'and then reads through the null one' % (owner, vn))
        if vn == 0:
            self.say('W-geoset-empty', '%s: no vertices' % owner)
        if g[b'NRMS'][1] != vn:
            self.say('F-geoset-streams', '%s: %d normals for %d vertices' % (owner, g[b'NRMS'][1], vn))
        floats = struct.unpack_from('<%df' % (vn * 3), d, vp)
        if not all(math.isfinite(v) for v in floats):
            self.say('F-nan-vertex', '%s: a vertex position is NaN or infinite' % owner)
        np_, nn = g[b'NRMS']
        normals = struct.unpack_from('<%df' % (nn * 3), d, np_)
        if not all(math.isfinite(v) for v in normals):
            self.say('F-nan-vertex', '%s: a normal is NaN or infinite' % owner)
        ptyp = struct.unpack_from('<%dI' % g[b'PTYP'][1], d, g[b'PTYP'][0])
        pcnt = struct.unpack_from('<%dI' % g[b'PCNT'][1], d, g[b'PCNT'][0])
        if any(t != 4 for t in ptyp):
            self.say('W-ptyp', '%s: primitive types %s' % (owner, ptyp))
        if len(ptyp) != len(pcnt):
            self.say('F-geoset-streams', '%s: %d primitive types, %d counts' % (owner, len(ptyp), len(pcnt)))
        fp, fn = g[b'PVTX']
        if sum(pcnt) != fn:
            self.say('F-geoset-streams', '%s: PCNT says %d indices, PVTX holds %d' % (owner, sum(pcnt), fn))
        if fn % 3:
            self.say('W-faces', '%s: %d indices is not whole triangles' % (owner, fn))
        faces = struct.unpack_from('<%dH' % fn, d, fp)
        if faces and max(faces) >= vn:
            self.say('F-face-index', '%s: face index %d of %d vertices' % (owner, max(faces), vn))
        groups = struct.unpack_from('<%dI' % g[b'MTGC'][1], d, g[b'MTGC'][0])
        mats = struct.unpack_from('<%dI' % g[b'MATS'][1], d, g[b'MATS'][0])
        g['mats'] = mats
        g['groups'] = groups
        if sum(groups) != len(mats):
            self.say('F-geoset-streams', '%s: matrix groups name %d entries, MATS holds %d'
                     % (owner, sum(groups), len(mats)))
        if any(c == 0 for c in groups):
            self.say('W-empty-group', '%s: an empty matrix group' % owner)
        gp, gn = g[b'GNDX']
        gndx = d[gp:gp + gn]
        skin = g.get('skin')
        if skin is None:
            if gn != vn:
                self.say('F-geoset-streams', '%s: %d vertex groups for %d vertices' % (owner, gn, vn))
            if gndx and max(gndx) >= len(groups):
                self.say('F-group-index', '%s: vertex group %d of %d' % (owner, max(gndx), len(groups)))
        else:
            sp, sn = skin
            if sn != vn * 8:
                self.say('F-geoset-streams', '%s: SKIN holds %d for %d vertices' % (owner, sn, vn))
            wide = self.version >= 1400
            raw = struct.unpack_from('<%d%s' % (sn, 'H' if wide else 'B'), d, sp)
            worst = 0
            badsum = 0
            for v in range(sn // 8):
                idx = raw[v * 8:v * 8 + 4]
                wts = raw[v * 8 + 4:v * 8 + 8]
                for i, w in zip(idx, wts):
                    if w:
                        worst = max(worst, i)
                if sum(wts) != 255:
                    badsum += 1
            g['skinmax'] = worst
            if worst >= max(len(groups), 1) and worst >= len(mats):
                self.say('F-skin-index', '%s: SKIN names bone slot %d of %d groups' % (owner, worst, len(groups)))
            if badsum:
                self.say('W-skin-sum', '%s: %d vertices whose weights do not sum to 255' % (owner, badsum))
            if gn not in (0, vn):
                self.say('W-gndx', '%s: %d vertex groups beside SKIN for %d vertices' % (owner, gn, vn))
        if 'tang' in g and g['tang'][1] != vn:
            self.say('F-geoset-streams', '%s: %d tangents for %d vertices' % (owner, g['tang'][1], vn))
        for k, (up, un) in enumerate(g['uvs']):
            if un != vn:
                self.say('F-geoset-streams', '%s: UV set %d holds %d for %d vertices' % (owner, k, un, vn))
            uv = struct.unpack_from('<%df' % (un * 2), d, up)
            if not all(math.isfinite(v) for v in uv):
                self.say('F-nan-vertex', '%s: a texture coordinate is NaN or infinite' % owner)

    def c_GEOA(self, p, size):
        end = p + size
        while p < end:
            s = self.u32(p)
            alpha, flags = struct.unpack_from('<fI', self.d, p + 4)
            color = struct.unpack_from('<3f', self.d, p + 12)
            geoset = self.u32(p + 24)
            tr = self.tracks_until(p + 28, p + s, 'GeosetAnim %d' % len(self.geoa))
            self.geoa.append(dict(alpha=alpha, flags=flags, color=color, geoset=geoset, tracks=tr))
            p += s

    def c_BONE(self, p, size):
        end = p + size
        while p < end:
            p, name, _ = self.node(p, 'Bone')
            gid, gaid = struct.unpack_from('<II', self.d, p)
            self.bones.append((name, gid, gaid, len(self.objects) - 1))
            p += 8

    def c_HELP(self, p, size):
        end = p + size
        while p < end:
            p, _, _ = self.node(p, 'Helper')

    def sized(self, p, size, chunk, fixed, check=None):
        end = p + size
        index = 0
        while p < end:
            s = self.u32(p)
            q, name, tr = self.node(p + 4, chunk)
            owner = '%s "%s"' % (chunk, name)
            if check:
                check(owner, q, index)
            tr = self.tracks_until(q + fixed, p + s, owner)
            if hasattr(self, 'post_' + chunk):
                getattr(self, 'post_' + chunk)(owner, q, tr)
            p += s
            index += 1

    def c_LITE(self, p, size):
        fixed = 44
        if self.version >= 1200:
            fixed += 4
        if self.version >= 1300:
            fixed += 12
        if self.version >= 1600:
            fixed += 12
        self.sized(p, size, 'Light', fixed)

    def c_ATCH(self, p, size):
        self.attach = []
        self.sized(p, size, 'Attachment', 264,
                   lambda owner, q, i: self.attach.append(self.u32(q + 260)))
        ids = self.attach
        if any(b <= a for a, b in zip(ids, ids[1:])):
            self.say('F-attach-ids', 'attachment ids do not climb: %s' % ids)

    def c_PREM(self, p, size):
        def check(owner, q, i):
            rate = self.f32(q)
            life = self.f32(q + 276)
            if not (rate >= 0) or not (life >= 0):
                self.say('F-emitter-negative', '%s: emission rate %g, lifespan %g' % (owner, rate, life))
        self.sized(p, size, 'ParticleEmitter', 284, check)

    def c_PRE2(self, p, size):
        self.pre2tex = []

        def check(owner, q, i):
            life, rate = struct.unpack_from('<ff', self.d, q + 16)
            filt, rows, cols, hot = struct.unpack_from('<4I', self.d, q + 32)
            tex, squirt, prio, repl = struct.unpack_from('<IIiI', self.d, q + 155)
            self.pre2tex.append((owner, tex, repl))
            if not (rate >= 0) or not (life >= 0):
                self.say('F-emitter-negative', '%s: emission rate %g, lifespan %g' % (owner, rate, life))
            if rows == 0 or cols == 0:
                self.say('W-emitter-grid', '%s: %d rows, %d columns' % (owner, rows, cols))
            if filt > 4:
                self.say('W-emitter-filter', '%s: filter mode %d' % (owner, filt))
            if hot > 2:
                self.say('W-emitter-head', '%s: head/tail %d' % (owner, hot))
        self.sized(p, size, 'ParticleEmitter2', 171, check)

    def post_ParticleEmitter2(self, owner, q, tr):
        for t in tr:
            if t.tag == b'KP2E' and any(not (v[0] >= 0) for v in t.values):
                self.say('F-emitter-negative', '%s: a keyed emission rate is negative' % owner)

    def post_ParticleEmitter(self, owner, q, tr):
        for t in tr:
            if t.tag in (b'KPEE', b'KPEL') and any(not (v[0] >= 0) for v in t.values):
                self.say('F-emitter-negative', '%s: a keyed rate or lifespan is negative' % owner)

    def c_CORN(self, p, size):
        self.sized(p, size, 'Popcorn', 552)

    def post_Popcorn(self, owner, q, tr):
        for t in tr:
            if t.tag == b'KPPE' and any(v[0] < 0 for v in t.values):
                self.say('W-corn-negative', '%s: a keyed emission rate is negative' % owner)
            if t.tag == b'KPPV' and t.values and all(v[0] == 0 for v in t.values):
                self.say('W-corn-never-visible', '%s: every visibility key is 0 (%d keys)'
                         % (owner, t.count))

    def c_RIBB(self, p, size):
        self.ribbmat = []

        def check(owner, q, i):
            rows, cols, mat = struct.unpack_from('<3I', self.d, q + 36)
            self.ribbmat.append((owner, mat))
            if rows == 0 or cols == 0:
                self.say('W-emitter-grid', '%s: %d rows, %d columns' % (owner, rows, cols))
        self.sized(p, size, 'RibbonEmitter', 52, check)

    def c_CAMS(self, p, size):
        end = p + size
        while p < end:
            word = self.u32(p)
            s = word & 0xFFFFFF
            variant = word >> 24
            name = self.text(p + 4, 80)
            fixed = 4 + 80 + 12 + 12 + 12 + (12 if variant in (1, 2) else 0)
            self.tracks_until(p + fixed, p + s, 'Camera "%s"' % name)
            self.cams += 1
            if s == 0:
                break
            p += s

    def c_EVTS(self, p, size):
        end = p + size
        self.events = []
        self.event_gs = set()
        while p < end:
            p, name, _ = self.node(p, 'EventObject')
            owner = 'EventObject "%s"' % name
            self.events.append(name)
            if p >= end or self.d[p:p + 4] != b'KEVT':
                self.say('F-event-no-keys', '%s: no event track%s' %
                         (owner, '' if p >= end else '; the reader takes the next object for it'))
                continue
            n, gs = struct.unpack_from('<II', self.d, p + 4)
            self.event_gs.add(gs)
            if n == 0:
                self.say('F-event-no-keys', '%s: an event track of 0 keys, which the game '
                         'fails the model on' % owner)
            times = struct.unpack_from('<%di' % n, self.d, p + 12)
            if any(b < a for a, b in zip(times, times[1:])):
                self.say('W-event-order', '%s: event times out of order' % owner)
            if gs != 0xFFFFFFFF and gs >= len(self.glbs):
                self.say('F-global-seq', '%s: global sequence %d of %d' % (owner, gs, len(self.glbs)))
            if gs == 0xFFFFFFFF and self.seqs:
                outside = [t for t in times if not any(s <= t <= e for _, s, e, _ in self.seqs)]
                if outside:
                    self.say('W-event-outside', '%s: %d of %d times in no sequence' % (owner, len(outside), n))
            if name.encode('latin-1')[:3] not in EVENT_PREFIXES:
                self.say('W-event-name', '%s: not one of the seven prefixes the game reads' % owner)
            p += 12 + 4 * n
        for n in sorted(set(self.events)):
            if self.events.count(n) > 1:
                self.say('W-event-dup', 'EventObject name "%s" used %d times' % (n, self.events.count(n)))

    def c_CLID(self, p, size):
        end = p + size
        self.shapes = []
        # The 3.0 reader, at every version: 0 box 24 bytes, 1 cylinder 20 (base,
        # height, radius), 2 sphere 16, 3 plane 8 (length, width); a type past 3
        # reads nothing. Other writers store 1 as a plane of 24 bytes and 3 as a
        # cylinder of 28, which this walk falls out of step on, as the game does.
        def broken(index):
            self.say('F-clid-layout', 'CollisionShape %d: the chunk does not follow the layout '
                     'Warcraft III 3.0 reads (1 = cylinder, 20 bytes; 3 = plane, 8 bytes)' % index)

        while p < end:
            if p + 96 > end or not 96 <= self.u32(p) <= end - p:
                return broken(len(self.shapes))
            p, name, _ = self.node(p, 'CollisionShape')
            owner = 'CollisionShape "%s"' % name
            if p + 4 > end:
                return broken(len(self.shapes))
            kind = self.u32(p)
            game = {0: 24, 1: 20, 2: 16, 3: 8}.get(kind, 0)
            if p + 4 + game > end:
                return broken(len(self.shapes))
            self.shapes.append(kind)
            if kind > 3:
                self.say('W-clid-type', '%s: type %d, which the game reads nothing for' % (owner, kind))
            vals = struct.unpack_from('<%df' % (game // 4), self.d, p + 4)
            if not all(math.isfinite(v) for v in vals):
                self.say('F-nan-vertex', '%s: a NaN or infinity' % owner)
            if kind == 2 and vals[3] <= 0:
                self.say('W-clid-radius', '%s: sphere radius %g' % (owner, vals[3]))
            if kind == 1 and (vals[3] < 0 or vals[4] <= 0):
                self.say('W-clid-radius', '%s: cylinder height %g, radius %g' % (owner, vals[3], vals[4]))
            if kind == 0 and any(a > b for a, b in zip(vals[:3], vals[3:])):
                self.say('W-clid-box', '%s: box corners not ordered' % owner)
            p += 4 + game

    def c_PIVT(self, p, size):
        self.pivots = size // 12
        floats = struct.unpack_from('<%df' % (self.pivots * 3), self.d, p)
        if not all(math.isfinite(v) for v in floats):
            self.say('F-nan-vertex', 'a pivot point is NaN or infinite')

    def c_FAFX(self, p, size):
        if size % 340:
            self.say('F-chunk-size', 'FAFX is not a whole number of entries')
        self.counts['facefx'] = size // 340
        self.facefx = self.text(p + 80, 260) if size >= 340 else ''

    def c_BPOS(self, p, size):
        n = self.u32(p)
        self.counts['bpos'] = n
        if 4 + n * 48 != size:
            self.say('F-chunk-size', 'BPOS count %d does not fill its %d bytes' % (n, size))

    # ---- cross checks ---------------------------------------------------
    def cross(self):
        n = len(self.objects)
        ids = [o[2] for o in self.objects]
        if ids != list(range(n)):
            wrong = [i for i, v in enumerate(ids) if v != i]
            self.say('F-object-order', '%d of %d object ids differ from the order the game '
                     'reads them in (first: %s "%s" stored %d, read %d)' %
                     (len(wrong), n, self.objects[wrong[0]][0], self.objects[wrong[0]][1],
                      ids[wrong[0]], wrong[0]))
        for chunk, name, oid, parent, flags in self.objects:
            if parent != 0xFFFFFFFF and parent >= n:
                self.say('F-parent', '%s "%s": parent %d of %d objects' % (chunk, name, parent, n))
        parents = {o[2]: o[3] for o in self.objects}
        for chunk, name, oid, parent, flags in self.objects:
            seen = set()
            at = oid
            while at in parents and parents[at] != 0xFFFFFFFF:
                if at in seen:
                    self.say('F-parent-cycle', '%s "%s" is in a parent cycle' % (chunk, name))
                    break
                seen.add(at)
                at = parents[at]
        if self.pivots is not None and self.pivots < n:
            self.say('F-pivots', '%d pivot points for %d objects' % (self.pivots, n))
        elif self.pivots is not None and self.pivots != n:
            self.say('W-pivots', '%d pivot points for %d objects' % (self.pivots, n))
        if 'bpos' in self.counts and self.counts['bpos'] != n + self.cams:
            self.say('W-bpos', 'BPOS holds %d frames for %d objects and %d cameras'
                     % (self.counts['bpos'], n, self.cams))

        bone_ids = {self.objects[i][2] for _, _, _, i in self.bones}
        ng = len(self.geosets)
        for gi, g in enumerate(self.geosets):
            if 'material' not in g:
                continue
            owner = 'Geoset %d' % gi
            if g['material'] >= len(self.materials):
                self.say('F-material-index', '%s: material %d of %d' % (owner, g['material'], len(self.materials)))
            bad = [m for m in g.get('mats', ()) if m not in bone_ids]
            if bad:
                self.say('F-mats-not-bone', '%s: %d MATS entries name no bone (first %d)' % (owner, len(bad), bad[0]))
            if self.seqs and g['seqext'] not in (0, len(self.seqs)):
                self.say('W-geoset-seqext', '%s: %d sequence extents for %d sequences' % (owner, g['seqext'], len(self.seqs)))
            if g['material'] < len(self.materials):
                for layer in self.materials[g['material']]:
                    if layer['coord'] >= max(len(g['uvs']), 1):
                        self.say('F-coord-id', '%s: its material reads UV set %d of %d' % (owner, layer['coord'], len(g['uvs'])))
        if self.geosets and self.seqs and all(g.get('seqext') == 0 for g in self.geosets):
            self.say('W-geoset-seqext-none', 'no geoset holds per-sequence extents (%d sequences)' % len(self.seqs))

        # LOD ladder: the game switches only when levels 1-3 each match level 0's count.
        lods = {}
        for g in self.geosets:
            lods[g.get('lod', 0)] = lods.get(g.get('lod', 0), 0) + 1
        real = {k: v for k, v in lods.items() if k < 4}
        if len(real) > 1 and any(real.get(k, 0) != real.get(0, 0) for k in (1, 2, 3)):
            self.say('W-lod-uneven', 'LOD counts %s: the game draws level 0 only' % sorted(real.items()))

        used_tex = set()
        for mi, layers in enumerate(self.materials):
            if not layers:
                self.say('W-material-empty', 'Material %d has no layers' % mi)
            for layer in layers:
                for t in layer['texs']:
                    used_tex.add(t)
                    if t >= len(self.textures):
                        self.say('F-texture-index', '%s: texture %d of %d' % (layer['owner'], t, len(self.textures)))
                for t in layer['flip']:
                    for v in t.values:
                        used_tex.add(v[0])
                        if v[0] >= len(self.textures):
                            self.say('F-texture-index', '%s: a keyed texture id %d of %d' % (layer['owner'], v[0], len(self.textures)))
                            break
                if layer['txan'] != 0xFFFFFFFF and layer['txan'] >= self.txan:
                    self.say('F-txan-index', '%s: texture animation %d of %d' % (layer['owner'], layer['txan'], self.txan))
        for owner, tex, repl in getattr(self, 'pre2tex', ()):
            used_tex.add(tex)
            if tex >= len(self.textures):
                self.say('F-texture-index', '%s: texture %d of %d' % (owner, tex, len(self.textures)))
        used_mat = {g['material'] for g in self.geosets if 'material' in g}
        for owner, mat in getattr(self, 'ribbmat', ()):
            used_mat.add(mat)
            if mat >= len(self.materials):
                self.say('F-material-index', '%s: material %d of %d' % (owner, mat, len(self.materials)))
        spare_tex = [i for i in range(len(self.textures)) if i not in used_tex]
        if spare_tex:
            self.say('W-unused-texture', '%d of %d textures are read by nothing' % (len(spare_tex), len(self.textures)))
        spare_mat = [i for i in range(len(self.materials)) if i not in used_mat]
        if spare_mat:
            self.say('W-unused-material', '%d of %d materials are drawn by nothing' % (len(spare_mat), len(self.materials)))
        # The whole record, not the layers alone: two materials that differ in
        # their priority plane or their flags are two materials.
        raws = self.material_records
        dup = len(raws) - len(set(raws))
        if dup:
            self.say('W-duplicate-material', '%d of %d materials repeat another byte for byte' % (dup, len(raws)))
        for i, (repl, path, flags) in enumerate(self.textures):
            if not path and repl == 0 and i in used_tex:
                self.say('W-texture-blank', 'Texture %d has no path and no replaceable id' % i)

        linked = set()
        for name, gid, gaid, _ in self.bones:
            if gaid != 0xFFFFFFFF:
                if gaid >= len(self.geoa):
                    self.say('F-geoa-index', 'Bone "%s": geoset animation %d of %d, which the game '
                             'indexes unchecked' % (name, gaid, len(self.geoa)))
                elif gid != 0xFFFFFFFF:
                    linked.add(gaid)
                if gaid >= 255:
                    self.say('W-geoa-byte', 'Bone "%s": geoset animation %d does not fit the byte the game keeps' % (name, gaid))
            if gid != 0xFFFFFFFF and gid >= ng:
                self.say('W-bone-geoset', 'Bone "%s": GeosetId %d of %d geosets' % (name, gid, ng))
        seen = {}
        inert = 0
        gates = 0
        for ai, a in enumerate(self.geoa):
            if a['geoset'] >= ng:
                self.say('F-geoa-geoset', 'GeosetAnim %d: geoset %d of %d' % (ai, a['geoset'], ng))
            seen.setdefault(a['geoset'], []).append(ai)
            plain = (not a['tracks'] and a['alpha'] == 1.0 and a['color'] == (1.0, 1.0, 1.0)
                     and not (a['flags'] & 1))
            inert += plain and ai not in linked
            gates += plain and ai in linked
        if inert:
            self.say('W-geoa-inert', '%d of %d geoset animations do nothing: alpha 1, white, '
                     'no keys, no drop shadow, no bone linked' % (inert, len(self.geoa)))
        if gates:
            self.say('W-geoa-gate-inert', '%d geoset animations are always visible and only '
                     'gate a bone, which they never hide' % gates)
        dups = {k: v for k, v in seen.items() if len(v) > 1}
        if dups:
            self.say('W-geoa-dup', '%d geosets have more than one geoset animation' % len(dups))

        for t in self.tracks:
            if t.gs != 0xFFFFFFFF and t.gs >= len(self.glbs):
                self.say('F-global-seq', '%s: track %s on global sequence %d of %d'
                         % (t.owner, t.tag.decode(), t.gs, len(self.glbs)))
            if any(b < a for a, b in zip(t.times, t.times[1:])):
                self.say('W-key-order', '%s: track %s keys out of time order' % (t.owner, t.tag.decode()))
            elif any(b == a for a, b in zip(t.times, t.times[1:])):
                self.say('W-key-dup-time', '%s: track %s has two keys at one time' % (t.owner, t.tag.decode()))
            flat = [x for v in t.values for x in v]
            if TRACKS[t.tag] is not U32 and not all(math.isfinite(x) for x in flat):
                self.say('F-nan-key', '%s: track %s holds a NaN or infinity' % (t.owner, t.tag.decode()))
            if t.tag == b'KGRT':
                for v in t.values:
                    n2 = sum(x * x for x in v)
                    if not (0.5 < n2 < 1.5):
                        self.say('W-quat-norm', '%s: a rotation key of length^2 %.3g' % (t.owner, n2))
                        break
            if t.gs == 0xFFFFFFFF and self.seqs and t.times:
                if not any(any(s <= x <= e for x in t.times) for _, s, e, _ in self.seqs):
                    self.say('W-track-unplayed', '%s: track %s has no key inside any sequence'
                             % (t.owner, t.tag.decode()))
        if self.glbs:
            used = {t.gs for t in self.tracks} | getattr(self, 'event_gs', set())
            spare = [i for i in range(len(self.glbs)) if i not in used]
            if spare:
                self.say('W-unused-glbs', '%d of %d global sequences are used by no track' % (len(spare), len(self.glbs)))
        self.counts.update(objects=n, geosets=ng, geoa=len(self.geoa), materials=len(self.materials),
                           textures=len(self.textures), seqs=len(self.seqs))



def sources(roots):
    """Every MDLX .mdx under @p roots (files or folders), sorted."""
    paths = []
    for root in roots:
        if os.path.isfile(root):
            paths.append(root)
            continue
        for folder, _, files in os.walk(root):
            for name in files:
                path = os.path.join(folder, name)
                if not name.lower().endswith('.mdx'):
                    continue
                with open(path, 'rb') as f:
                    if f.read(4) == b'MDLX':   # the corpus holds another container too
                        paths.append(path)
    return sorted(paths)


def check(path):
    """The findings of one file, as (code, text) pairs."""
    try:
        return Lint(path).run().out
    except Exception as error:  # a file this script cannot walk
        return [('F-parse', repr(error))]


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('paths', nargs='+', help='.mdx files or folders')
    parser.add_argument('--summary', action='store_true', help='one line a code')
    parser.add_argument('--only', default='', help='comma separated codes to keep')
    parser.add_argument('--json', default='', help='write every finding to this file')
    args = parser.parse_args()
    only = set(filter(None, args.only.split(',')))

    paths = sources(args.paths)
    tally = {}
    record = {}
    for path in paths:
        found = [f for f in check(path) if not only or f[0] in only]
        record[path] = found
        for code in sorted({c for c, _ in found}):
            tally.setdefault(code, []).append(path)
        if not args.summary and found:
            print(path)
            shown = {}
            for code, text in found:
                shown[code] = shown.get(code, 0) + 1
                if shown[code] <= 4:
                    print('   %-22s %s' % (code, text))
            for code, count in shown.items():
                if count > 4:
                    print('   %-22s ... %d in all' % (code, count))
    if args.summary:
        print('%d files' % len(paths))
        for code in sorted(tally):
            files = tally[code]
            print('%-24s %4d files   e.g. %s' % (code, len(files), os.path.basename(files[0])))
    if args.json:
        with open(args.json, 'w') as f:
            json.dump(record, f)
    return 1 if any(c.startswith('F-') for c in tally) else 0


if __name__ == '__main__':
    sys.exit(main())
