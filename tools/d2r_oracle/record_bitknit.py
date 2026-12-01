"""Record the BitKnit goldens: D2R.exe's own decoder over the 560-file sample.

  python -I record_bitknit.py <sample dir> <sample paths.txt> <out.json>

<sample dir> holds the files as d2r_dump extracts them (`data_data/hd/...`).
For each file, every section's decoded size and CRC-32, and the same for its
fixup and marshalling tables, go into the golden. Gate 0 runs first; nothing
is written if it is red or if any decode is unclean.
"""
from __future__ import annotations

import json
import os
import sys
import time
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import gate_harness  # noqa: E402
import granny  # noqa: E402
import oracle  # noqa: E402


def local_path(root: str, casc_path: str) -> str:
    return os.path.join(root, casc_path.replace(":", "_").replace("\\", os.sep))


def crc(data: bytes) -> str:
    return f"{zlib.crc32(data) & 0xFFFFFFFF:08x}"


def main(argv):
    if len(argv) != 4:
        print(__doc__)
        return 2
    root, list_path, out_path = argv[1:]
    paths = [p.strip() for p in open(list_path, encoding="utf-8") if p.strip()]
    if not os.path.isdir(root) or not paths:
        print("MADE NO CLAIMS: no sample to record from.")
        return 2
    orc = oracle.shared()
    print("Gate 0: the harness")
    if not gate_harness.run(orc, sample=local_path(root, paths[0])):
        print("Gate 0 is RED: nothing recorded.")
        return 1

    start = time.time()
    files = []
    for p in paths:
        b = open(local_path(root, p), "rb").read()
        f = granny.read_file(b)
        dec = granny.decode_file(orc, f)
        if dec is None or not f.crc_ok or f.tag != granny.TYPE_TAG:
            print(f"UNCLEAN {p}: nothing recorded.")
            return 1
        files.append({
            "path": p.replace("\\", "/"),
            "bytes": len(b),
            "sections": [[len(d), crc(d)] for d, _, _ in dec],
            "fixups": [[len(x) // 12, crc(x)] for _, x, _ in dec],
            "marshalling": [[len(m) // 16, crc(m)] for _, _, m in dec],
        })
    elapsed = time.time() - start
    doc = {
        "what": "D2R.exe 3.3.93847 BitKnit decoder (sub_140E26A40) over a random sample",
        "image_sha256": oracle.IMAGE_SHA256,
        "hash": "crc32 of each decoded section and table, with its size",
        "files": files,
    }
    with open(out_path, "w", encoding="utf-8", newline="\n") as fh:
        fh.write("{\n")
        for key in ("what", "image_sha256", "hash"):
            fh.write(f"  {json.dumps(key)}: {json.dumps(doc[key])},\n")
        fh.write('  "files": [\n')
        fh.write(",\n".join("    " + json.dumps(x, separators=(",", ":")) for x in files))
        fh.write("\n  ]\n}\n")
    print(f"recorded {len(files)} files in {elapsed:.0f}s -> {out_path}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
