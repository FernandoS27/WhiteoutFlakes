#!/usr/bin/env python3
"""The command log: what every command a test runs answers.

    python scripts/command-log.py run <build-dir> <out-dir> [ctest arguments]
    python scripts/command-log.py compare <before-dir> <after-dir>

`run` runs ctest in <build-dir> with WDX_COMMAND_LOG naming <out-dir>, which
it empties first (tests/command_log.cpp writes there). `compare` holds two
runs against each other, test binary by test binary, as bags of lines: ctest
runs a binary's cases in processes of their own, in no fixed order. A line is
one command run: its name, its arguments and its result. Exit 0 when every
binary wrote the same lines.
"""
import collections
import json
import os
import pathlib
import re
import subprocess
import sys

# What differs between two runs of one build: how long an auto skin took.
NOISE = [(re.compile(r'(skin over \d+ mesh\(es\) in )\d+( ms)'), r'\g<1>?\g<2>')]


def lines_of(folder):
    """{test binary: Counter of its lines}."""
    binaries = collections.defaultdict(collections.Counter)
    for path in sorted(pathlib.Path(folder).glob('*.jsonl')):
        binary = path.name.split('.')[0]
        for line in path.read_text(encoding='utf-8', errors='replace').splitlines():
            for pattern, word in NOISE:
                line = pattern.sub(word, line)
            binaries[binary][line] += 1
    return binaries


def command_of(line):
    try:
        return json.loads(line)['command']
    except (ValueError, KeyError):
        return '?'


def run(build, out, extra):
    out = pathlib.Path(out).resolve()
    out.mkdir(parents=True, exist_ok=True)
    for old in out.glob('*.jsonl'):
        old.unlink()
    env = dict(os.environ, WDX_COMMAND_LOG=str(out))
    code = subprocess.run(['ctest', '-C', 'Release', *extra], cwd=build, env=env).returncode
    binaries = lines_of(out)
    total = sum(sum(c.values()) for c in binaries.values())
    print(f'{total} command runs from {len(binaries)} test binaries in {out}')
    return code


def compare(before, after):
    a, b = lines_of(before), lines_of(after)
    same = True
    for binary in sorted(set(a) | set(b)):
        gone = a.get(binary, collections.Counter()) - b.get(binary, collections.Counter())
        new = b.get(binary, collections.Counter()) - a.get(binary, collections.Counter())
        if not gone and not new:
            continue
        same = False
        print(f'{binary}: {sum(gone.values())} line(s) gone, {sum(new.values())} new')
        for sign, lines in (('-', gone), ('+', new)):
            for line in sorted(lines, key=command_of)[:8]:
                print(f'  {sign} {line[:600]}')
    total_a = sum(sum(c.values()) for c in a.values())
    total_b = sum(sum(c.values()) for c in b.values())
    print(f'{total_a} and {total_b} command runs: ' + ('the same' if same else 'not the same'))
    return 0 if same else 1


def main(argv):
    if len(argv) >= 3 and argv[0] == 'run':
        return run(argv[1], argv[2], argv[3:])
    if len(argv) == 3 and argv[0] == 'compare':
        return compare(argv[1], argv[2])
    print(__doc__, file=sys.stderr)
    return 2


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
