#!/usr/bin/env python
"""Exports a folder of models to .mdx headless and checks every file written.

usage: python mdx_export_sweep.py <viewer.exe> <source dir> <out dir>
                                  [--save] [--reuse] [--jobs N] [--json out.json] [viewer flags...]

Each .mdx (MDLX) and .wem under the source folder goes through the viewer's
`--export-mdx` (or, with --save, `--save-mdx`, which writes an .mdx as it was
read). `mdx_lint.py` then reads each source and each file written, and the
table says, a code, how many sources had it, how many written files have it,
and how many of those were repaired, carried or introduced on the way.

Opt-in: it needs a built viewer and a corpus, and the 354 files of
`WhiteoutLib/Corpus/MDL` take about five minutes. --reuse checks the files a
previous run left in the out dir instead of writing them again. Flags it does
not know are handed to the viewer.
"""
import argparse
import concurrent.futures
import json
import os
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import mdx_lint  # noqa: E402


def sources(root):
    found = list(mdx_lint.sources([root]))
    for folder, _, files in os.walk(root):
        found += [os.path.join(folder, name) for name in files if name.lower().endswith('.wem')]
    return sorted(found)


def export(job):
    index, viewer, source, out, flags = job
    target = os.path.join(out, '%04d.mdx' % index)
    if os.path.isfile(target):
        os.remove(target)
    began = time.time()
    try:
        with open(os.path.join(out, '%04d.log' % index), 'wb') as log:
            code = subprocess.run([viewer, source] + [target if f is None else f for f in flags],
                                  stdout=log, stderr=subprocess.STDOUT, timeout=600,
                                  cwd=os.path.dirname(viewer)).returncode
    except subprocess.TimeoutExpired:
        code = 'timeout'
    return index, dict(source=source, exit=code, seconds=round(time.time() - began, 1),
                       written=os.path.isfile(target))


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('viewer')
    parser.add_argument('source')
    parser.add_argument('out')
    parser.add_argument('--save', action='store_true', help='--save-mdx instead of --export-mdx')
    parser.add_argument('--reuse', action='store_true', help='check what a previous run wrote')
    parser.add_argument('--jobs', type=int, default=4)
    parser.add_argument('--json', default='', help='write every finding to this file')
    args, extra = parser.parse_known_args()
    # A corpus names files in every script; a console may hold one code page.
    sys.stdout.reconfigure(errors='backslashreplace')

    viewer = os.path.abspath(args.viewer)
    out = os.path.abspath(args.out)
    os.makedirs(out, exist_ok=True)
    manifest = {}
    if args.reuse:
        with open(os.path.join(out, 'manifest.json')) as f:
            manifest = {int(index): entry for index, entry in json.load(f).items()}
    else:
        # None stands for the file each job writes.
        flags = ['--save-mdx', None] if args.save else ['--export-mdx', None, '--export-mdx-no-textures']
        jobs = [(i, viewer, s, out, flags + extra) for i, s in enumerate(sources(args.source))]
        with concurrent.futures.ThreadPoolExecutor(max_workers=args.jobs) as pool:
            for index, result in pool.map(export, jobs):
                manifest[index] = result
        with open(os.path.join(out, 'manifest.json'), 'w') as f:
            json.dump(manifest, f, indent=1)

    missing = [r for r in manifest.values() if not r['written']]
    print('%d sources, %d written, %d not' % (len(manifest), len(manifest) - len(missing), len(missing)))
    for r in missing[:40]:
        print('   exit %s  %s' % (r['exit'], r['source']))

    # A code's row: the pairs are the sources this script can read (.mdx).
    rows = {}
    record = {}
    pairs = 0
    for index, entry in sorted(manifest.items()):
        if not entry['written']:
            continue
        target = os.path.join(out, '%04d.mdx' % index)
        after = {c for c, _ in record.setdefault(target, mdx_lint.check(target))}
        paired = entry['source'].lower().endswith('.mdx')
        before = {c for c, _ in record.setdefault(entry['source'], mdx_lint.check(entry['source']))} if paired else set()
        pairs += paired
        for code in before | after:
            row = rows.setdefault(code, dict(source=0, export=0, repaired=0, carried=0, introduced=[]))
            row['source'] += code in before
            row['export'] += code in after
            if code in after and code not in before:
                row['introduced'].append('%s(%04d)' % (os.path.basename(entry['source']), index))
            elif code in before and code not in after:
                row['repaired'] += 1
            else:
                row['carried'] += 1
    print('%d written files, %d of them joined to an .mdx source' % (len(manifest) - len(missing), pairs))
    print('%-24s %6s %6s %8s %8s %10s' % ('code', 'source', 'export', 'repaired', 'carried', 'introduced'))
    for code in sorted(rows):
        r = rows[code]
        print('%-24s %6d %6d %8d %8d %10d   %s' % (code, r['source'], r['export'], r['repaired'],
              r['carried'], len(r['introduced']), ', '.join(r['introduced'][:3])))
    if args.json:
        with open(args.json, 'w') as f:
            json.dump(record, f)
    # A file the game refuses is the one result that fails the run.
    refused = sorted(c for c, r in rows.items() if c.startswith('F-') and r['export'])
    return 1 if missing or refused else 0


if __name__ == '__main__':
    sys.exit(main())
