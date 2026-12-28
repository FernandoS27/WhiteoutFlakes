#!/usr/bin/env python3
"""Build Overwatch's graph shaders into bundles, and the table that finds them.

    python scripts/build-ow-graphs.py                    every backend this host can compile for
    python scripts/build-ow-graphs.py --target metal     one alone (macOS)
    python scripts/build-ow-graphs.py --only windows     compile one file's and write nothing
    python scripts/build-ow-graphs.py --check            fail if the bundles are not of these sources

The graphs are the `struct ... : IOwGraph` of src/renderer/shaders/ow_graphs/*.slang. The
lines right above each say what the game has for it:

    // @program <guid> ...    the pixel programs that calculate the same
    // @over                  it is lit, but goes over what is behind it
    // @maps <number> ...     which of the program's maps are M<0>, M<1>..., where it names
                              more than a graph has places for

A file is a bundle, `ow/<file>`, with kEntries permutations a graph, in their order; null
where a graph has no use for one. A bundle is a position in a table, so both are written
together: src/io/ow/ow_graphs.inc and prebuilt/shaders/<api>/ps/ow/. A Metal bundle can
only be linked on macOS; one of other sources is refused by its length alone, so build it
from the commit the others are of.

What was compiled is kept in build/ow_graphs (--work) and used again while its sources
are the same.
"""
import argparse
import concurrent.futures
import hashlib
import os
import re
import shutil
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SHADERS = os.path.join(ROOT, 'src', 'renderer', 'shaders')
GRAPHS = os.path.join(SHADERS, 'ow_graphs')
TABLE = os.path.join(ROOT, 'src', 'io', 'ow', 'ow_graphs.inc')
PREBUILT = os.path.join(ROOT, 'prebuilt', 'shaders')
SHARED = 'ow_graph'  # What the graphs share; it has none.
PLACES = 13  # OwGraphDesc::maps.

# OwGraphs::Entry (ow_graph_shaders.h).
ENTRIES = {
    'Fill': 'OwTargets psFill(PSInput input) { return OwFillGBuffer<OwOfGraph<%s, 0>>(input); }',
    'Draw': 'float4 psDraw(PSInput input) : SV_Target0 { return OwShade<OwOfGraph<%s, OVER>>(input).color; }',
    'Debug': 'float4 psDebug(PSInput input) : SV_Target0 { return OwShadeDebug<OwOfGraph<%s, OVER>>(input); }',
    # Depth alone, cut where the graph cuts itself.
    'Caster': 'void psCaster(PSInput input) { OwDraw<%s>(input); }',
}
# As CMakeLists.txt compiles the embedded shaders.
COMMON = ['-matrix-layout-column-major', '-I', SHADERS, '-default-downstream-compiler', 'hlsl', 'dxc',
          '-warnings-disable', '39001', '-stage', 'fragment']
TARGETS = {
    # D3D12 takes D3D11's (BlsShaderCache falls back to them).
    'd3d11': {'ext': 'dxbc', 'flags': ['-target', 'dxbc', '-profile', 'sm_5_0'], 'dir': 'ps',
              'tag': b'05XD', 'bits': 1, 'host': 'win32'},
    'vulkan': {'ext': 'spv', 'flags': ['-target', 'spirv', '-profile', 'glsl_450'], 'dir': 'vulkan/ps',
               'tag': b'RIPS', 'bits': 0, 'host': None},
    'webgpu': {'ext': 'wgsl', 'flags': ['-DWGSL_TARGET=1', '-target', 'wgsl'], 'dir': 'webgpu/ps',
               'tag': b'LSGW', 'bits': 0, 'host': None},
    'metal': {'ext': 'metal', 'flags': ['-DMETAL_TARGET=1', '-target', 'metal', '-profile', 'sm_6_0'],
              'dir': 'metal/ps', 'tag': None, 'bits': 0, 'host': 'darwin'},
}


class Graph:
    def __init__(self, name, programs, body, cuts, over, maps):
        self.name = name
        self.programs = programs
        self.lit = 'static const bool kLit = true;' in body
        self.depth = 'static const bool kDepth = true;' in body
        self.cuts = cuts
        self.over = over
        self.maps = maps

    def entries(self):
        solid = self.lit and not self.over
        return [solid, True, True, solid and self.cuts]


def read(path):
    with open(path, encoding='utf-8') as f:
        return f.read().replace('\r\n', '\n')


def blocks(text):
    """Every struct and function at the left margin: (first line, all of it)."""
    out, lines, i = [], text.split('\n'), 0
    while i < len(lines):
        if lines[i] == '{':
            end = next(j for j in range(i, len(lines)) if lines[j] == '}')
            out.append((lines[i - 1], '\n'.join(lines[i - 1:end + 1])))
            i = end
        i += 1
    return out


def cutting_of(path):
    """The functions that cut, and those that call them, with those of the graph files it imports."""
    text, cutting = read(path), set()
    for module in re.findall(r'^import ow_graphs\.(\w+);', text, re.M):
        cutting |= cutting_of(os.path.join(GRAPHS, module + '.slang'))
    whole = blocks(text)
    while True:
        more = {re.match(r'.*?(\w+)(?:<[^(]*>)?\(', head)[1] for head, body in whole
                if '(' in head and not head.startswith('struct') and
                (re.search(r'\bdiscard\b', body) or any(re.search(r'\b%s\b' % c, body) for c in cutting))}
        if more <= cutting:
            return cutting
        cutting |= more


def graphs_of(path):
    text = read(path)
    whole = blocks(text)
    cutting = cutting_of(path)
    bodies = dict(whole)
    out, programs, over, maps = [], [], False, ()
    for line in text.split('\n'):
        if line.startswith('// @program '):
            programs += re.findall(r'\b[0-9a-f]{16}\b', line)
        elif line == '// @over':
            over = True
        elif line.startswith('// @maps '):
            maps = tuple(int(n) for n in line.split()[2:])
            if len(maps) > PLACES or len(set(maps)) < len(maps):
                sys.exit('%s: %s: at most %d, and none twice' % (path, line, PLACES))
        elif m := re.match(r'struct (\w+) : IOwGraph$', line):
            if not programs:
                sys.exit('%s: %s says no @program' % (path, m[1]))
            body = bodies[line]
            cuts = re.search(r'\bdiscard\b', body) or any(re.search(r'\b%s\b' % c, body) for c in cutting)
            out.append(Graph(m[1], programs, body, bool(cuts), over, maps))
            programs, over, maps = [], False, ()
        elif line and not line.startswith('//') and (programs or over or maps):
            sys.exit('%s: an @ line that no graph follows, before "%s"' % (path, line))
    return out


def files():
    names = sorted(n[:-6] for n in os.listdir(GRAPHS) if n.endswith('.slang'))
    return [n for n in names if n != SHARED]


def digest_of(name):
    """Of all the sources a file's graphs are compiled from."""
    out = [os.path.join(SHADERS, 'ow_shade.slang')] + [os.path.join(GRAPHS, n + '.slang') for n in (SHARED, name)]
    for path in out:
        for module in re.findall(r'^import ([\w.]+);', read(path), re.M):
            source = os.path.join(SHADERS, *module.split('.')) + '.slang'
            if source not in out:
                out.append(source)
    return hashlib.sha1(''.join(map(read, sorted(out))).encode()).hexdigest()


def table_text(bundles):
    seen, rows, chosen = {}, [], [()]
    for b, (name, graphs) in enumerate(bundles):
        for i, g in enumerate(graphs):
            for program in g.programs:
                if program in seen:
                    sys.exit('%s is drawn by %s and by %s' % (program, seen[program], g.name))
                seen[program] = g.name
                flags = [n for n, on in (('kLit', g.lit), ('kDepth', g.depth), ('kCuts', g.cuts)) if on]
                if g.maps not in chosen:
                    chosen.append(g.maps)
                rows.append((program, b, i, ' | '.join(flags) or '0', chosen.index(g.maps), g.name))
    lines = ['// Generated by scripts/build-ow-graphs.py. Do not edit.',
             '// Which of our graphs (src/renderer/shaders/ow_graphs/) draws a pixel program of the game\'s.',
             '', 'constexpr OwGraphBundle kBundles[] = {']
    # With what each was compiled from, so --check sees a pack that is older than its shaders.
    lines += ['    {"ow/%s", %d}, // %s' % (name, len(graphs), digest_of(name)[:12]) for name, graphs in bundles]
    lines += ['};', '', 'constexpr Maps kMaps[] = {']
    lines += ['    {%d, {%s}},' % (len(maps), ', '.join(map(str, maps))) for maps in chosen]
    lines += ['};', '', 'constexpr OwGraph kGraphs[] = {']
    lines += ['    {0x%sull, %d, %d, %s, %d}, // %s' % r for r in sorted(rows)]
    return '\n'.join(lines + ['};', ''])


def compile_one(job):
    slangc, target, work, module, graph, entry, digest = job
    cfg = TARGETS[target]
    out = os.path.join(work, target, '%s.%s.%s' % (graph.name, entry, cfg['ext']))
    done = os.path.splitext(out)[0] + '.metallib' if target == 'metal' else out
    key = hashlib.sha1((digest + ENTRIES[entry] + ' '.join(cfg['flags'])).encode()).hexdigest()
    if os.path.exists(done) and os.path.exists(out + '.key') and read(out + '.key') == key:
        return done, None, False
    source = os.path.join(work, target, '%s.%s.slang' % (graph.name, entry))
    with open(source, 'w', encoding='utf-8', newline='\n') as f:
        f.write('import ow_graphs.%s;\nimport ow_graphs.%s;\nimport ow_inputs;\nimport ow_point;\n'
                'import ow_shade;\n\n[shader("fragment")]\n%s\n' % (SHARED, module, (ENTRIES[entry] % graph.name).replace('OVER', str(int(graph.over)))))
    steps = [[slangc, source] + COMMON + ['-entry', 'ps' + entry] + cfg['flags'] + ['-o', out]]
    if target == 'metal':
        air = os.path.splitext(out)[0] + '.air'
        steps += [['xcrun', 'metal', '-c', '-mmacosx-version-min=11.0', out, '-o', air],
                  ['xcrun', 'metallib', air, '-o', done]]
    if os.path.exists(done):
        os.remove(done)
    for step in steps:
        r = subprocess.run(step, capture_output=True, text=True, encoding='utf-8', errors='replace')
        if r.returncode:
            return None, '%s %s %s\n%s' % (target, graph.name, entry, (r.stdout + r.stderr)[:3000]), True
    if not os.path.exists(done):
        return None, '%s %s %s: nothing written' % (target, graph.name, entry), True
    with open(out + '.key', 'w', encoding='utf-8') as f:
        f.write(key)
    return done, None, True


def pack(target, blobs):
    sys.path.insert(0, os.path.join(ROOT, 'externals', 'Wc3Shaders'))
    import build_bls as bb
    cfg = TARGETS[target]
    if target == 'metal':
        return bytes(bb.assemble_metal_v18_bls([b or b'' for b in blobs], len(blobs)))
    one = bb.pack_v14_dx_perm if target == 'd3d11' else bb.pack_blob_perm
    return bb.build_v14_outer([one(b) if b else b'' for b in blobs], cfg['tag'], cfg['bits'])


def find_slangc(given):
    if given:
        return given
    sdk = os.environ.get('VULKAN_SDK')
    for folder in ([os.path.join(sdk, 'Bin'), os.path.join(sdk, 'bin')] if sdk else []):
        found = shutil.which('slangc', path=folder)
        if found:
            return found
    return shutil.which('slangc') or sys.exit('slangc is neither in the Vulkan SDK nor on the path')


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--target', action='append', choices=list(TARGETS))
    ap.add_argument('--only', action='append', choices=files())
    ap.add_argument('--check', action='store_true')
    ap.add_argument('--slangc')
    ap.add_argument('--work', default=os.path.join(ROOT, 'build', 'ow_graphs'))
    ap.add_argument('--jobs', type=int, default=max(1, (os.cpu_count() or 2) // 2))
    args = ap.parse_args()

    bundles = [(name, graphs_of(os.path.join(GRAPHS, name + '.slang'))) for name in files()]
    table = table_text(bundles)
    if args.check:
        if not os.path.exists(TABLE) or read(TABLE) != table:
            sys.exit('Overwatch\'s graphs have changed since they were built: python scripts/build-ow-graphs.py')
        for target, cfg in TARGETS.items():
            there = os.path.join(PREBUILT, *cfg['dir'].split('/'), 'ow')
            have = sorted(n[:-4] for n in os.listdir(there)) if os.path.isdir(there) else []
            if have != files() and (have or target != 'metal'):
                sys.exit('%s has not a bundle for each file of graphs' % there)
        return

    targets = args.target or [t for t, c in TARGETS.items() if c['host'] in (None, sys.platform) and t != 'metal']
    slangc = find_slangc(args.slangc)
    jobs, places = [], []
    for target in targets:
        os.makedirs(os.path.join(args.work, target), exist_ok=True)
        for b, (name, graphs) in enumerate(bundles):
            if args.only and name not in args.only:
                continue
            digest = digest_of(name)
            for i, graph in enumerate(graphs):
                for e, (entry, wanted) in enumerate(zip(ENTRIES, graph.entries())):
                    if wanted:
                        jobs.append((slangc, target, args.work, name, graph, entry, digest))
                        places.append((target, b, i * len(ENTRIES) + e))
    blobs = {(t, b): [None] * (len(g) * len(ENTRIES)) for t in targets for b, (_, g) in enumerate(bundles)}
    failed = compiled = 0
    with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
        for (target, b, at), (path, why, fresh) in zip(places, pool.map(compile_one, jobs)):
            compiled += fresh
            if why:
                failed += 1
                print(why)
                continue
            with open(path, 'rb') as f:
                blobs[target, b][at] = f.read()
    if failed:
        sys.exit('%d of %d did not compile; nothing written' % (failed, len(jobs)))
    if args.only:
        for target in targets:
            sizes = [sum(map(len, filter(None, blobs[target, b][e::len(ENTRIES)]))) for b in range(len(bundles))
                     for e in range(len(ENTRIES))]
            print(target, {n: sum(sizes[e::len(ENTRIES)]) for e, n in enumerate(ENTRIES)}, 'bytes')
        print('%d compiled of %d' % (compiled, len(jobs)))
        return
    for target in targets:
        out = os.path.join(PREBUILT, *TARGETS[target]['dir'].split('/'), 'ow')
        shutil.rmtree(out, ignore_errors=True)
        os.makedirs(out)
        size = 0
        for b, (name, _) in enumerate(bundles):
            data = pack(target, blobs[target, b])
            size += len(data)
            with open(os.path.join(out, name + '.bls'), 'wb') as f:
                f.write(data)
        print('%s: %d bundles, %.1f MB' % (target, len(bundles), size / 1e6))
    if not os.path.exists(TABLE) or read(TABLE) != table:
        with open(TABLE, 'w', encoding='utf-8', newline='\n') as f:
            f.write(table)
    print('%d graphs, %d entries, %d compiled' % (sum(len(g) for _, g in bundles), len(jobs), compiled))


if __name__ == '__main__':
    main()
