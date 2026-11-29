#!/usr/bin/env python3
"""Hold one shot digest against another (MAINTAINABILITY_REDESIGN_PLAN.md §3.2).

A digest is the `digest.tsv` that `scripts/ui-shots.ps1 -Digest <dir>` writes:
for each instance its picture's and its window list's SHA-256, its exit code,
and what went wrong or why it is only looked at by eye.

    shot-digest.py compare <a> <b>    what differs; exit 1 if anything does
                                      but the instances marked by-eye
    shot-digest.py show <a>           the header and the instances not ok
    shot-digest.py table <viewer>     the viewer's `--ui-shot-list`: every row
                                      read, no id twice, and every panel the
                                      guide's pictures name listed

<a> and <b> are digest folders or their `digest.tsv`.
"""
import json
import subprocess
import sys
from pathlib import Path


def load(where: str):
    path = Path(where)
    if path.is_dir():
        path = path / "digest.tsv"
    head, rows = [], {}
    for line in path.read_text(encoding="utf-8").splitlines():
        if line.startswith("#"):
            head.append(line[1:].strip().replace("\t", "  "))
            continue
        cols = line.split("\t")
        cols += [""] * (6 - len(cols))
        rows[cols[0]] = {"panel": cols[1], "png": cols[2], "rects": cols[3], "code": cols[4], "note": cols[5],
                         "dir": path.parent}
    return head, rows


def broken(row) -> bool:
    return row["note"] != "" and not row["note"].startswith("by-eye")


def compare(a: str, b: str) -> int:
    head_a, rows_a = load(a)
    head_b, rows_b = load(b)
    print("a:", *head_a, sep="\n   ")
    print("b:", *head_b, sep="\n   ")
    bad = 0
    gone = sorted(set(rows_a) - set(rows_b))
    new = sorted(set(rows_b) - set(rows_a))
    for name in gone:
        print(f"only in a: {name}")
    for name in new:
        print(f"only in b: {name}")
    bad += len(gone) + len(new)
    by_eye = []
    for name in sorted(set(rows_a) & set(rows_b)):
        x, y = rows_a[name], rows_b[name]
        if broken(x) or broken(y):
            if x["note"] != y["note"]:
                print(f"state     {name}: {x['note'] or 'ok'} -> {y['note'] or 'ok'}")
                bad += 1
            continue
        what = [part for part in ("png", "rects") if x[part] != y[part]]
        if not what:
            continue
        line = f"{name}: {' and '.join('picture' if w == 'png' else 'window list' for w in what)}"
        if x["note"].startswith("by-eye") or y["note"].startswith("by-eye"):
            by_eye.append(line)
            continue
        print(f"differs   {line}")
        print(f"          {x['dir'] / (name + '.png')}")
        print(f"          {y['dir'] / (name + '.png')}")
        bad += 1
    for line in by_eye:
        print(f"by eye    {line}")
    same = len(set(rows_a) & set(rows_b)) - bad - len(by_eye) + len(gone) + len(new)
    print(f"{same} the same, {bad} not, {len(by_eye)} by eye")
    return 1 if bad else 0


def show(a: str) -> int:
    head, rows = load(a)
    print(*head, sep="\n")
    broke = [n for n, r in rows.items() if broken(r)]
    for name in sorted(broke):
        print(f"{name}: {rows[name]['note']}")
    eye = sum(1 for r in rows.values() if r["note"].startswith("by-eye"))
    print(f"{len(rows)} instances: {len(rows) - len(broke)} taken ({eye} by eye), {len(broke)} not")
    return 0


def table(viewer: str) -> int:
    """What `--ui-shot-list` prints, held to what the gate and the guide need of it:
    a name the table does not list is no shot (MAINTAINABILITY_REDESIGN_PLAN.md
    §4.2 step 5), so a guide picture of one would no longer be taken."""
    out = subprocess.run([str(Path(viewer).resolve()), "--ui-shot-list"], capture_output=True, text=True, encoding="utf-8")
    rows = [json.loads(l) for l in out.stdout.splitlines() if l.startswith("{")]
    bad = []
    if out.returncode != 0 or not rows:
        bad.append(f"--ui-shot-list exited {out.returncode} with {len(rows)} rows")
    seen = set()
    for r in rows:
        if r["id"] in seen:
            bad.append(f"two instances are named {r['id']}")
        seen.add(r["id"])
    names = {r["panel"] for r in rows}
    guide = json.loads((Path(__file__).parent.parent / "guide" / "shots.json").read_text(encoding="utf-8"))
    for key, g in guide.items():
        if isinstance(g, dict) and g.get("panel") and g["panel"] not in names:
            bad.append(f"the guide's {key} names {g['panel']}, which no scenario lists")
    for b in bad:
        print(b)
    print(f"{len(rows)} instances of {len(names)} names; {len(bad)} problem(s)")
    return 1 if bad else 0


def main(argv) -> int:
    if len(argv) == 3 and argv[0] == "compare":
        return compare(argv[1], argv[2])
    if len(argv) == 2 and argv[0] == "show":
        return show(argv[1])
    if len(argv) == 2 and argv[0] == "table":
        return table(argv[1])
    print(__doc__.strip())
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
