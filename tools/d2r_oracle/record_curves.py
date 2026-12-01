"""Record the curve goldens: D2R.exe's own curve callbacks, evaluator and track
sampler, run under Unicorn on curves from shipped animation files.

  python -I record_curves.py <sample dir> <out.json> <casc path>...
  python -I record_curves.py <sample dir> --census <casc path>...

<sample dir> holds the files as d2r_dump extracts them (`data_data/hd/...`);
several dirs may be given, separated by os.pathsep.
Per format that appears, up to 20 curves: dimension, knot count, FindKnot at
16 times across the clip, ExtractKnotValues over every knot, and the evaluator
at the same times with the loop flags off and on (normalised as the track
sampler asks: orientations yes, the rest no). Then the `root` transform
tracks of the first file's `walk` clip through the track sampler (every track
with a sampled channel, and one constant track per mix of channel modes),
bound by D2R's own binder. Floats are stored as bit patterns. Gate 0 runs first, and
any unclean call stops the run before anything is written.
"""
from __future__ import annotations

import collections
import json
import os
import struct
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import curve_census  # noqa: E402
import curve_oracle as co  # noqa: E402
import gate_harness  # noqa: E402
import granny  # noqa: E402
import oracle  # noqa: E402

PER_FORMAT = 20
MAX_KNOTS = 64  # keeps the golden small; longer curves only add more of the same
FRACTIONS = (0.0, 0.013, 0.071, 0.1337, 0.2, 0.25, 0.318, 0.4, 0.5, 0.577, 0.666, 0.75, 0.8125, 0.9, 0.987, 1.0)
TRACK_CLIP = "walk"


def local_path(roots: str, casc_path: str) -> str:
    """The extracted copy under the first of `roots` (separated by os.pathsep) that has it."""
    rel = casc_path.replace(":", "_").replace("\\", os.sep)
    found = [os.path.join(r, rel) for r in roots.split(os.pathsep) if os.path.isfile(os.path.join(r, rel))]
    return found[0] if found else os.path.join(roots.split(os.pathsep)[0], rel)


def hexs(raw: bytes) -> str:
    return "".join(f"{v:08x}" for v in struct.unpack(f"<{len(raw) // 4}I", raw))


def times_for(duration: float):
    return [co.bits(co.f32(duration * x)) for x in FRACTIONS]


def load(orc, root, casc_path):
    f = granny.read_file(open(local_path(root, casc_path), "rb").read())
    dec = granny.decode_file(orc, f)
    if dec is None or not f.crc_ok or f.tag != granny.TYPE_TAG:
        raise co.Unclean(f"{casc_path} does not decode cleanly")
    loaded = co.Loaded(orc, dec)
    rootobj = tuple(struct.unpack_from("<2I", f.data, 32 + 28))
    return loaded, rootobj


def candidates(loaded, rootobj, casc_path):
    m = loaded.mem
    for a, clip, dur, step, groups in co.animations(m, rootobj):
        for g, tg in enumerate(groups):
            for kind, i, name, ch, dim, norm, slot in co.curves_of_group(m, tg):
                obj = m.ptr((slot[0], slot[1] + 8))
                if not obj:
                    continue
                fmt, degree = m.secs[obj[0]][obj[1]], m.secs[obj[0]][obj[1] + 1]
                yield {"path": casc_path, "clip": a, "clipName": clip, "group": g, "groupName": m.cstr(tg),
                       "kind": kind, "track": i, "trackName": name, "channel": ch, "format": fmt,
                       "degree": degree, "dim": dim, "normalize": norm, "duration": dur, "timeStep": step,
                       "slot": slot}


def stored_knots(m, slot, fmt):
    """The knot count each format's KnotCount gives, read in Python (for choosing only)."""
    obj = m.ptr((slot[0], slot[1] + 8))
    i32 = lambda off: m.i32((obj[0], obj[1] + off))  # noqa: E731
    if fmt == 0:
        dim = struct.unpack_from("<h", m.secs[obj[0]], obj[1] + 2)[0]
        return i32(4) // dim if dim > 0 else 0
    if fmt in (2,):
        return 0
    if fmt in (3, 4, 5):
        return 1
    return {1: lambda: i32(4), 6: lambda: i32(16) // (i32(4) // 2 + 1), 7: lambda: i32(16) // (i32(4) // 2 + 1),
            8: lambda: i32(8) >> 2, 9: lambda: i32(8) >> 2, 10: lambda: i32(28) >> 2, 11: lambda: i32(28) >> 2,
            12: lambda: i32(12) // 2, 14: lambda: i32(12) // 2, 13: lambda: i32(28) // 4,
            15: lambda: i32(28) // 4}.get(fmt, lambda: i32(28) // 2)()


def choose(pool):
    """Up to PER_FORMAT curves per format: the shortest of every (degree, channel,
    file) first, then a spread over knot counts."""
    picked = []
    by_format = collections.defaultdict(list)
    for c in pool:
        by_format[c["format"]].append(c)
    for fmt in sorted(by_format):
        cands = by_format[fmt]
        shortest = {}
        for c in cands:
            key = (c["degree"], c["channel"], c["path"])
            if key not in shortest or c["knots"] < shortest[key]["knots"]:
                shortest[key] = c
        chosen = sorted(shortest.values(), key=lambda c: (c["path"], c["channel"]))
        taken = {id(c) for c in chosen}
        rest = sorted((c for c in cands if id(c) not in taken and c["knots"] <= MAX_KNOTS), key=lambda c: c["knots"])
        step = max(1, len(rest) // max(1, PER_FORMAT - len(chosen)))
        chosen += rest[::step]
        picked += chosen[:PER_FORMAT]
    return picked


def record_curve(loaded, c):
    h = loaded.addr(c["slot"])
    dim, n = loaded.dimension(h), loaded.knot_count(h)
    ident = loaded.identity.get(c["channel"], b"\0" * 4 * max(dim, 1))
    times = times_for(c["duration"])
    rows = max(n, 1)
    knots, controls = loaded.extract(h, 0, n, rows, rows * max(dim, c["dim"]), ident)
    out = {k: c[k] for k in ("path", "clip", "clipName", "group", "groupName", "kind", "track", "trackName",
                             "channel", "format", "degree")}
    out.update({
        "formatName": curve_census.FORMATS[c["format"]],
        "dimension": dim,
        "knotCount": n,
        "evalDimension": c["dim"],
        "normalize": c["normalize"],
        "duration": f"{co.bits(c['duration']):08x}",
        "timeStep": f"{co.bits(c['timeStep']):08x}",
        "times": [f"{t:08x}" for t in times],
        "frames": [],
        "findKnot": [loaded.find_knot(h, t) for t in times],
        "knots": hexs(knots),
        "controls": hexs(controls),
    })
    for loop in (False, True):
        values = []
        for t in times:
            tf = struct.unpack("<f", struct.pack("<I", t))[0]
            frame = co.frame_index(tf, c["duration"], c["timeStep"])
            if not loop:
                out["frames"].append(frame)
            p = loaded.params(t, co.bits(c["duration"]), loop, frame)
            values.append(hexs(loaded.evaluate(p, c["dim"], h, ident, c["normalize"])))
        out["loop" if loop else "noLoop"] = "".join(values)
    return out


def record_tracks(loaded, rootobj, casc_path):
    m = loaded.mem
    for a, clip, dur, step, groups in co.animations(m, rootobj):
        if clip.lower() != TRACK_CLIP:
            continue
        tg = next(g for g in groups if m.cstr(g) == "root")
        n, tt = m.i32((tg[0], tg[1] + 20)), m.ptr((tg[0], tg[1] + 24))
        times = times_for(dur)
        doc = {"path": casc_path, "clip": a, "clipName": clip, "duration": f"{co.bits(dur):08x}",
               "timeStep": f"{co.bits(step):08x}", "times": [f"{t:08x}" for t in times], "trackCount": n, "tracks": []}
        constant_modes = set()
        for i in range(n):
            t = (tt[0], tt[1] + 60 * i)
            track = loaded.addr(t)
            bound = loaded.bind_track(track)
            flags = loaded.orc.read(bound + 3, 1)[0]
            # Every track with a sampled channel; of the constant ones, one per mix of modes.
            if not any((flags >> s) & 3 >= 2 for s in (0, 2, 4)):
                if flags in constant_modes:
                    continue
                constant_modes.add(flags)
            row = {"index": i, "name": m.cstr(t), "modes": flags}
            for loop in (False, True):
                values = []
                for tb in times:
                    tf = struct.unpack("<f", struct.pack("<I", tb))[0]
                    p = loaded.params(tb, co.bits(dur), loop, co.frame_index(tf, dur, step))
                    values.append(hexs(loaded.sample_track(p, track, bound)))
                row["loop" if loop else "noLoop"] = "".join(values)
            doc["tracks"].append(row)
        return doc
    raise co.Unclean(f"{casc_path} has no clip {TRACK_CLIP}")


def main(argv):
    census = "--census" in argv
    args = [a for a in argv[1:] if a != "--census"]
    if len(args) < (2 if census else 3):
        print(__doc__)
        return 2
    root = args[0]
    out_path = None if census else args[1]
    paths = args[1:] if census else args[2:]
    if not all(os.path.isfile(local_path(root, p)) for p in paths):
        print("MADE NO CLAIMS: the sample files are not there.")
        return 2
    orc = oracle.shared()
    print("Gate 0: the harness")
    if not gate_harness.run(orc, sample=local_path(root, paths[0])):
        print("Gate 0 is RED: nothing recorded.")
        return 1

    start = time.time()
    try:
        pool = []
        for p in paths:
            loaded, rootobj = load(orc, root, p)
            for c in candidates(loaded, rootobj, p):
                c["knots"] = stored_knots(loaded.mem, c["slot"], c["format"])
                pool.append(c)
        if census:
            tally = collections.Counter((curve_census.FORMATS[c["format"]], c["degree"], c["channel"]) for c in pool)
            for k, v in sorted(tally.items()):
                print(f"{v:7d}  {k[0]:<15} degree {k[1]} {k[2]}")
            return 0
        picked = choose(pool)
        curves = []
        for p in paths:
            mine = [c for c in picked if c["path"] == p]
            if not mine:
                continue
            loaded, rootobj = load(orc, root, p)
            for c in mine:
                curves.append(record_curve(loaded, c))
        loaded, rootobj = load(orc, root, paths[0])
        tracks = record_tracks(loaded, rootobj, paths[0])
    except co.Unclean as e:
        print(f"UNCLEAN: {e}\nnothing recorded.")
        return 1

    doc = {
        "what": "D2R.exe 3.3.93847 curve table callbacks (0x1419BD180), evaluator sub_140E1B3C0 and track "
                "sampler sub_140E1BDA0 (bound by sub_140E16880) under Unicorn",
        "image_sha256": oracle.IMAGE_SHA256,
        "floats": "hex bit patterns; knots and controls of every knot; evaluator values per time, "
                  "loop flags off (noLoop) and on (loop); untouched outputs hold 7fbadbad",
        "curves": curves,
        "tracks": tracks,
    }
    with open(out_path, "w", encoding="utf-8", newline="\n") as fh:
        fh.write("{\n")
        for key in ("what", "image_sha256", "floats"):
            fh.write(f"  {json.dumps(key)}: {json.dumps(doc[key])},\n")
        fh.write('  "curves": [\n')
        fh.write(",\n".join("    " + json.dumps(c, separators=(",", ":")) for c in curves))
        fh.write("\n  ],\n")
        fh.write(f'  "tracks": {json.dumps(tracks, separators=(",", ":"))}\n}}\n')
    per = collections.Counter(c["formatName"] for c in curves)
    print(f"recorded {len(curves)} curves ({dict(sorted(per.items()))}) and {len(tracks['tracks'])} tracks "
          f"in {time.time() - start:.0f}s -> {out_path}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
