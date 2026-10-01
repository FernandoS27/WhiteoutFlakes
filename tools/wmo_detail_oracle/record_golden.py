"""Record the WMO detail-doodad (MDDL) goldens from retail WoW 12.1's own code.

Runs `CMapObjDetailDoodadData_ParseMDDL`, `CMapObjGroup_InitDetailDoodadData`,
`CMapObjDetailDoodadData_GenerateLocs`, `Sort_DetailDoodadLocs` and
`CDetailDoodadBatch_FillWmoInstances` from the IDB's image under Unicorn, through the
Domino oracle's PE loader, on real roots and their LOD-0 groups. What they produce is
written for `tests/wmo_detail_doodad_test.cpp`, which regenerates it with WhiteoutLib from
the install and compares bit for bit.

Only the allocator, free, memcpy, the two DB2 field getters and the instance buffer's
map/unmap are stubbed; everything else, libm included, is the client's code. Any other
stub reached fails the recording.

    python record_golden.py <wow12.dump.json> <dir of <FileDataID>.wmo files> [roots...]

The image comes from `export_image.py` in C:/Projects/Domino/tools/domino_oracle; the
files from any CASC extractor, named by FileDataID.
"""
import argparse
import hashlib
import json
import os
import struct
import sys

sys.path.insert(0, "C:/Projects/Domino/tools/domino_oracle")
from oracle import DominoOracle  # noqa: E402

PARSE_MDDL = 0x14368E110
INIT_DETAIL = 0x141A80640
GENERATE_LOCS = 0x14368DEC0
SORT_LOCS = 0x141B16080
FILL_INSTANCES = 0x141AB8B60
ALLOC = 0x1435D2790
FREE = 0x1435D3A50
MEMCPY = 0x1437B1CC0
ROW_INT = 0x1404DA9D0
ROW_FLOAT = 0x1404DAB80

ROOTS = [6369076, 5305800, 6693139, 7508826, 5146041]

# GroundEffectDoodad-like field sets the instances are filled under: fields 1, 3..7.
PARAMS = {
    "unaligned": {"flags": 0, "amount": 0.6, "minScale": 0.75, "maxScale": 1.4, "yawMin": 0.0,
                  "yawMax": 360.0},
    "aligned": {"flags": 1, "amount": 1.7, "minScale": 0.5, "maxScale": 2.2, "yawMin": 30.0,
                "yawMax": 200.0},
}
HEAD = 24
ROTATIONS = 512  # aligned instances whose rotation bytes are kept
FULL = False  # --full: every instance too, for chasing a mismatch


def chunks(d, start=0, end=None):
    end = len(d) if end is None else end
    o = start
    while o + 8 <= end:
        tag = d[o:o + 4][::-1].decode("latin1")
        size = struct.unpack_from("<I", d, o + 4)[0]
        yield tag, o + 8, size
        o += 8 + size


def parse_root(d):
    out = {"groups": 0, "gfid": [], "mddl": b""}
    for tag, o, size in chunks(d):
        if tag == "MOHD":
            out["groups"] = struct.unpack_from("<I", d, o + 4)[0]
        elif tag == "GFID":
            out["gfid"] = list(struct.unpack_from("<%dI" % (size // 4), d, o))
        elif tag == "MDDL":
            out["mddl"] = d[o:o + size]
    return out


def parse_group(d):
    g = {"movi": None, "movt": b"", "moba": b"", "mocv": [], "mogx": 0, "flags": 0, "flags2": 0}
    for tag, o, size in chunks(d):
        if tag != "MOGP":
            continue
        g["flags"] = struct.unpack_from("<I", d, o + 8)[0]
        g["flags2"] = struct.unpack_from("<I", d, o + 60)[0]
        for t, p, s in chunks(d, o + 0x44, o + size):
            if t == "MOVI":
                g["movi"] = d[p:p + s]
            elif t == "MOVT":
                g["movt"] = d[p:p + s]
            elif t == "MOBA":
                g["moba"] = d[p:p + s]
            elif t == "MOCV":
                g["mocv"].append(d[p:p + s])
            elif t == "MOGX" and s >= 5:
                g["mogx"] = d[p + 4]
    # Colour set 0 is the first MOCV, with GroupFlag::VertexColors.
    g["set0"] = g["mocv"][0] if (g["flags"] & 4) and g["mocv"] else None
    return g


def fnv64(data):
    h = 0xCBF29CE484222325
    for b in data:
        h = ((h ^ b) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return "%016x" % h


class Emulator:
    def __init__(self, image):
        self.o = DominoOracle(image, {})
        self.params = PARAMS["unaligned"]
        o = self.o

        def alloc(_o, a):
            n = (a[0] & 0xFFFFFFFF) or 16
            return _o.zeros(n)

        def memcpy(_o, a):
            n = a[2] & 0xFFFFFFFFFFFFFFFF
            if n:
                _o.write(a[0], _o.read(a[1], n))
            return a[0]

        o.stub(ALLOC, "alloc", alloc)
        o.stub(FREE, "free", lambda _o, a: 0)
        o.stub(MEMCPY, "memcpy", memcpy)
        o.stub(ROW_INT, "row_int", lambda _o, a: self.params["flags"])

        def row_float(_o, a):
            field = a[1] & 0xFFFFFFFF
            p = self.params
            return float({3: p["amount"], 4: p["minScale"], 5: p["maxScale"], 6: p["yawMin"],
                          7: p["yawMax"]}[field])

        o.stub(ROW_FLOAT, "row_float", row_float)
        # The instance buffer: vtable +448 maps (returns the buffer), +456 unmaps.
        self.buffer = 0
        self.map_stub = o.zeros(16)
        self.unmap_stub = o.zeros(16)
        o.stub(self.map_stub, "map", lambda _o, a: self.buffer)
        o.stub(self.unmap_stub, "unmap", lambda _o, a: 0)
        self.vtable = o.zeros(0x200)
        o.write(self.vtable + 448, struct.pack("<QQ", self.map_stub, self.unmap_stub))
        self.base = o.img.heap_ptr
        o.commit_base_state()

    def blob(self, data):
        p = self.o.zeros(max(len(data), 16))
        if data:
            self.o.write(p, data)
        return p

    def call(self, fn, args):
        r = self.o.call(fn, args=args)
        bad = [c["name"] for c in r.stub_calls if not c["modelled"]]
        if r.error or r.faults or bad:
            raise RuntimeError("%#x: %s %s %s" % (fn, r.error, r.faults, sorted(set(bad))))
        return r

    def u64(self, addr):
        return struct.unpack("<Q", self.o.read(addr, 8))[0]

    def run_root(self, root, groups):
        """Every group's locations and instances, as the client makes them."""
        o = self.o
        o.img.heap_ptr = self.base
        data = o.zeros(0x80)
        mddl = self.blob(root["mddl"])
        r = self.call(PARSE_MDDL, [data, mddl, len(root["mddl"]), root["groups"]])
        if not (r.rax & 0xFF) or not self.u64(data + 56):
            return []
        out = []
        parsed = o.img.heap_ptr
        for index, g in groups:
            if g["movi"] is None:
                continue
            # Each group from the parsed MDDL up; the heap is 64 MB.
            o.img.heap_ptr = parsed
            group = o.zeros(0x400)
            o.write(group + 32, struct.pack("<H", index))
            o.write(group + 44, struct.pack("<I", g["flags2"]))
            o.write(group + 144, struct.pack("<Q", self.blob(g["moba"])))
            o.write(group + 376, struct.pack("<I", len(g["moba"]) // 24))
            o.write(group + 640, struct.pack("<Q", self.blob(g["movi"])))
            o.write(group + 656, struct.pack("<Q", self.blob(g["movt"])))
            o.write(group + 704, struct.pack("<Q", self.blob(g["set0"]) if g["set0"] else 0))
            o.write(group + 788, struct.pack("<I", len(g["movi"]) // 2))
            o.write(group + 841, bytes([g["mogx"]]))
            job = o.zeros(0x40)
            o.write(job, struct.pack("<Q", group))
            self.call(INIT_DETAIL, [job, group])
            key, count = struct.unpack("<HI", o.read(job + 10, 6))
            locs = o.zeros(24)
            self.call(GENERATE_LOCS, [data, index, key, self.u64(job + 40), count, job + 16, locs])
            first, n = self.u64(locs), self.u64(locs + 8)
            if n:
                self.call(SORT_LOCS, [first, first + 12 * n, n, 0])
            raw = o.read(first, 12 * n) if n else b""
            record = {"group": index, "key": key, "count": n, "hash": fnv64(raw),
                      "head": [list(struct.unpack_from("<IHHI", raw, 12 * i)) for i in range(min(n, HEAD))],
                      "instances": {}}
            for name, params in PARAMS.items():
                record["instances"][name] = self.instances(group, first, raw, n, params)
            out.append(record)
        return out

    def instances(self, group, first, raw, n, params):
        """FillWmoInstances over each run of equal id, as the client batches them."""
        o = self.o
        self.params = params
        ids = [struct.unpack_from("<I", raw, 12 * i + 8)[0] for i in range(n)]
        blob = b""
        start = 0
        while start < n:
            end = start
            while end < n and ids[end] == ids[start]:
                end += 1
            count = end - start
            batch = o.zeros(0x80)
            dset = o.zeros(0x40)
            model = o.zeros(0x80)
            o.write(model + 120, struct.pack("<Q", o.zeros(16)))
            o.write(dset + 8, struct.pack("<Q", group))
            o.write(dset + 40, struct.pack("<Q", first))
            o.write(batch + 24, struct.pack("<I", count))
            o.write(batch + 36, struct.pack("<I", start))
            o.write(batch + 40, struct.pack("<Q", dset))
            o.write(batch + 48, struct.pack("<Q", model))
            self.buffer = o.zeros(32 * count)
            obj = o.zeros(16)
            o.write(obj, struct.pack("<Q", self.vtable))
            self.call(FILL_INSTANCES, [batch, obj, 0])
            # A triangle past MOVI stops the batch; its later slots stay unwritten (zero).
            blob += o.read(self.buffer, 32 * count)
            start = end
        n = len(blob) // 32
        out = {"count": n, "hash": fnv64(blob),
               "head": [blob[32 * i:32 * i + 32].hex() for i in range(min(n, 8))]}
        if params["flags"] & 1:
            # The aligned rotation goes through the CRT's acosf/sinf/cosf, which the port
            # matches within an ulp: exact without bytes 24..27, those within one step.
            fixed = bytearray(blob)
            for i in range(n):
                fixed[32 * i + 24:32 * i + 28] = bytes(4)
            out["hash"] = fnv64(bytes(fixed))
            out["rotation"] = "".join(blob[32 * i + 24:32 * i + 28].hex() for i in range(min(n, ROTATIONS)))
        if FULL:
            out["all"] = blob.hex()
        return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("image")
    ap.add_argument("files")
    ap.add_argument("roots", nargs="*", type=int)
    ap.add_argument("--out", default=os.path.join(os.path.dirname(__file__), "golden",
                                                   "wmo_detail.json"))
    ap.add_argument("--full", action="store_true")
    a = ap.parse_args()
    global FULL
    FULL = a.full
    emu = Emulator(a.image)
    subjects = []
    for fdid in a.roots or ROOTS:
        root = parse_root(open(os.path.join(a.files, "%d.wmo" % fdid), "rb").read())
        groups = []
        for index in range(root["groups"]):
            gid = root["gfid"][index] if index < len(root["gfid"]) else 0
            path = os.path.join(a.files, "%d.wmo" % gid)
            if gid and os.path.exists(path):
                groups.append((index, parse_group(open(path, "rb").read())))
        records = emu.run_root(root, groups)
        subjects.append({"root": fdid, "groups": records})
        print(fdid, [(r["group"], r["count"], r["instances"]["unaligned"]["count"]) for r in records])
    image_sha = hashlib.sha256(open(a.image, "rb").read()).hexdigest()
    os.makedirs(os.path.dirname(a.out), exist_ok=True)
    with open(a.out, "w", newline="\n") as fh:
        json.dump({"source": "Wow.exe 12.1 via " + os.path.basename(a.image), "manifest_sha256": image_sha,
                   "params": PARAMS, "subjects": subjects}, fh, indent=1)
        fh.write("\n")


if __name__ == "__main__":
    main()
