#!/usr/bin/env python3
"""Two key maps, or two workspace tours, compared (MAINTAINABILITY_REDESIGN_PLAN.md
section 3.3): the files scripts/key-map.ps1 joins, key-map.txt or tour.txt.

    key-map-compare.py <a> <b>

Prints, state by state, each line that differs: the key or the tour step, and
what each run wrote for it. Exit 0 when the two are the same, 1 otherwise.
"""

import sys


def read(path):
    """state -> [(label, text)] in file order; a `# ...` line is the state's own."""
    states = {}
    order = []
    state = ""
    with open(path, encoding="utf-8") as f:
        for line in f:
            line = line.rstrip("\r\n")
            if line.startswith("## "):
                # How many viewers a state took is the run's, not the map's.
                state = line[3:].split(": ok,")[0]
                order.append(state)
                states[state] = []
                continue
            label, _, text = line.partition("\t")
            states.setdefault(state, []).append((label, text))
    return order, states


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    order_a, a = read(sys.argv[1])
    order_b, b = read(sys.argv[2])
    differs = 0
    for state in order_a + [s for s in order_b if s not in a]:
        if state not in b or state not in a:
            print("%s: only in %s" % (state, "a" if state in a else "b"))
            differs += 1
            continue
        rows_a, rows_b = a[state], b[state]
        for i in range(max(len(rows_a), len(rows_b))):
            ra = rows_a[i] if i < len(rows_a) else ("", "(none)")
            rb = rows_b[i] if i < len(rows_b) else ("", "(none)")
            if ra != rb:
                differs += 1
                print("%s / %s:" % (state, ra[0] or rb[0]))
                print("    a: %s" % ra[1][:400])
                print("    b: %s" % rb[1][:400])
    print("%d line(s) differ" % differs)
    return 1 if differs else 0


if __name__ == "__main__":
    sys.exit(main())
