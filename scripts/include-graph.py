#!/usr/bin/env python
"""The viewer's include graph, measured (COMPILE_TIME_PLAN.md).

usage: python scripts/include-graph.py <verb> [options]

  fanin [--top N]       each project header: viewer sources it reaches, how many
                        include it by name, its lines
  std [--top N]         each standard header: viewer sources that reach it
  replay [N]            the last N commits: viewer sources each one invalidates,
                        and the changed header that reaches furthest
  check [--budget F]    enforce scripts/include-budget.txt; exit 1 on a breach
  tlog <CL.read.1.tlog> compare the static graph with what cl.exe opened

A "viewer source" is a .cpp of the viewer or of the edit core, as the root
CMakeLists.txt lists them. The graph is static: every #include is followed
whatever #if surrounds it, so it over-reads slightly; `tlog` says by how much.

Budget lines (blank lines and # comments are skipped; paths from the repo root):

  reach  <header> <max>            the header reaches at most <max> viewer sources
  forbid <from> <to>               <from> must not reach <to>, directly or not
  allow  <header> <include>...     the project headers <header> may include by
                                   name; anything else it includes is a breach
  wide   <threshold> <max>         at most <max> headers under tools/ reach
                                   <threshold> viewer sources or more
"""
import collections
import os
import re
import statistics
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SUBMODULE = 'externals/WhiteoutLib'
# What the viewer target's include path resolves a project header against.
INCLUDE_DIRS = [
    'tools/basic_viewer', 'tools/common', 'tools/model_explorer', 'include', 'src', 'src/renderer',
    'src/io', 'src/renderer/corn_effects', SUBMODULE + '/include', 'externals/imgui',
    'externals/imgui/misc/cpp',
]
SOURCE_LISTS = ['WHITEOUTFLAKES_VIEWER_SOURCES', 'WHITEOUTFLAKES_EDIT_CORE_SOURCES']
INCLUDE = re.compile(r'^[ \t]*#[ \t]*include[ \t]*([<"])([^>"]+)[>"]', re.M)


def read(path):
    try:
        with open(os.path.join(ROOT, path), encoding='utf-8', errors='replace') as f:
            return f.read()
    except OSError:
        return ''


def viewer_sources():
    """Every source the lists in SOURCE_LISTS name, `list(APPEND ...)` included."""
    cmake = read('CMakeLists.txt')
    found = set()
    for name in SOURCE_LISTS:
        for block in re.finditer(r'(?:set|list)\(\s*(?:APPEND\s+)?' + name + r'\b(.*?)\n\s*\)|'
                                 r'list\(APPEND ' + name + r' ([^)\n]*)\)', cmake, re.S):
            text = block.group(1) or block.group(2) or ''
            found.update(re.findall(r'((?:tools|src)/[\w/.\-]+\.(?:cpp|mm))', text))
    return sorted(p for p in found if os.path.isfile(os.path.join(ROOT, p)))


class Graph:
    def __init__(self):
        self.direct = {}      # file -> project headers it includes by name
        self.system = {}      # file -> headers that resolved to nothing in the repo
        self.sources = viewer_sources()
        self.reach = {s: self.closure(s) for s in self.sources}
        self.fan = collections.Counter(h for hs in self.reach.values() for h in hs)

    def includes(self, path):
        if path not in self.direct:
            mine, theirs = [], []
            here = os.path.dirname(path)
            for kind, name in INCLUDE.findall(read(path)):
                for base in ([here] if kind == '"' else []) + INCLUDE_DIRS:
                    candidate = os.path.normpath(os.path.join(base, name)).replace('\\', '/')
                    if os.path.isfile(os.path.join(ROOT, candidate)):
                        mine.append(candidate)
                        break
                else:
                    theirs.append(name)
            self.direct[path], self.system[path] = mine, theirs
        return self.direct[path]

    def closure(self, path):
        seen, stack = set(), [path]
        while stack:
            for header in self.includes(stack.pop()):
                if header not in seen:
                    seen.add(header)
                    stack.append(header)
        return seen

    def includers(self, header):
        """Files anywhere in the graph that include @p header by name."""
        return sorted(f for f, hs in self.direct.items() if header in hs)


def lines_of(path):
    return read(path).count('\n')


def git(*args, cwd=ROOT):
    return subprocess.run(['git', *args], capture_output=True, text=True, cwd=cwd,
                          encoding='utf-8', errors='replace').stdout


def changed_files(commit):
    """What @p commit changed, a submodule move expanded into the files it moved."""
    out = set()
    for path in git('diff-tree', '--no-commit-id', '--name-only', '-r', commit).splitlines():
        if path == SUBMODULE:
            raw = git('diff-tree', '--no-commit-id', '-r', commit, '--', SUBMODULE).split()
            if len(raw) >= 4:
                inside = git('diff', '--name-only', raw[2], raw[3], cwd=os.path.join(ROOT, SUBMODULE))
                out.update(SUBMODULE + '/' + p for p in inside.splitlines())
        elif path:
            out.add(path)
    return out


def option(args, name, default):
    if name in args:
        return type(default)(args[args.index(name) + 1])
    return default


def cmd_fanin(graph, args):
    top = option(args, '--top', 60)
    total = len(graph.sources)
    print('viewer sources: %d' % total)
    print('%-64s %5s %6s %7s %6s' % ('header', 'reach', '', 'by name', 'lines'))
    shown = 0
    for header, count in graph.fan.most_common():
        if header.startswith('externals/imgui'):
            continue
        print('%-64s %5d %5.1f%% %7d %6d' % (header, count, 100.0 * count / total,
                                             len(graph.includers(header)), lines_of(header)))
        shown += 1
        if shown >= top:
            break


def cmd_std(graph, args):
    top = option(args, '--top', 40)
    reached = collections.Counter()
    for source in graph.sources:
        names = set(graph.system[source])
        for header in graph.reach[source]:
            names.update(graph.system[header])
        reached.update(names)
    for name, count in reached.most_common(top):
        print('%5d  <%s>' % (count, name))


def cmd_replay(graph, args):
    count = int(args[0]) if args and args[0].isdigit() else 60
    total = len(graph.sources)
    commits = [line.split(' ', 1) for line in git(
        'log', '-%d' % count, '--format=%h %s', '--', 'tools/basic_viewer', 'include', 'src',
        SUBMODULE).splitlines()]
    rebuilt = []
    print('%-9s %9s %6s  %-46s %s' % ('commit', 'rebuilt', 'files', 'widest changed header', 'subject'))
    for sha, subject in commits:
        files = changed_files(sha)
        hit = [s for s in graph.sources if s in files or graph.reach[s] & files]
        headers = sorted(((graph.fan[f], f) for f in files if graph.fan[f]), reverse=True)
        widest = '-'
        if headers:
            name = headers[0][1].replace('tools/basic_viewer/', '').replace(SUBMODULE + '/include/whiteout/', 'lib:')
            widest = '%s (%d)' % (name, headers[0][0])
        rebuilt.append(len(hit))
        print('%-9s %4d %3d%% %6d  %-46s %s' % (sha, len(hit), 100 * len(hit) // total, len(files),
                                              widest[:46], subject[:44]))
    if rebuilt:
        print('\n%d commits, %d viewer sources: median %d (%d%%), mean %.0f, half or more in %d' % (
            len(rebuilt), total, statistics.median(rebuilt), 100 * statistics.median(rebuilt) / total,
            statistics.mean(rebuilt), sum(1 for r in rebuilt if r >= total / 2)))


def cmd_check(graph, args):
    budget = option(args, '--budget', os.path.join('scripts', 'include-budget.txt'))
    breaches = []
    for number, raw in enumerate(read(budget).splitlines(), 1):
        line = raw.split('#', 1)[0].split()
        if not line:
            continue
        verb, rest = line[0], line[1:]
        where = '%s:%d' % (budget.replace('\\', '/'), number)
        if verb == 'reach':
            header, limit = rest[0], int(rest[1])
            if graph.fan[header] > limit:
                breaches.append('%s: %s reaches %d viewer sources, budget %d' % (where, header, graph.fan[header], limit))
        elif verb == 'forbid':
            origin, target = rest
            if target in graph.closure(origin):
                breaches.append('%s: %s reaches %s' % (where, origin, target))
        elif verb == 'allow':
            header, allowed = rest[0], set(rest[1:])
            for extra in sorted(set(graph.includes(header)) - allowed):
                breaches.append('%s: %s includes %s' % (where, header, extra))
        elif verb == 'wide':
            threshold, limit = int(rest[0]), int(rest[1])
            wide = sorted(h for h, c in graph.fan.items() if h.startswith('tools/') and c >= threshold)
            if len(wide) > limit:
                breaches.append('%s: %d headers under tools/ reach %d viewer sources or more, budget %d' % (
                    where, len(wide), threshold, limit))
        else:
            breaches.append('%s: unknown budget line "%s"' % (where, raw.strip()))
    for breach in breaches:
        print(breach)
    print('include budget: %s' % ('%d breach(es)' % len(breaches) if breaches else 'ok'))
    return 1 if breaches else 0


def cmd_tlog(graph, args):
    """The tracker log lists, per source, every file cl.exe read."""
    with open(args[0], 'rb') as f:
        text = f.read().decode('utf-16')
    root = ROOT.replace('/', '\\').upper() + '\\'
    opened, current = collections.Counter(), None
    sources = 0
    for line in text.splitlines():
        if line.startswith('^'):
            current = line[1:]
            sources += 1
        elif current and line.upper().startswith(root):
            opened[line[len(root):].replace('\\', '/').upper()] += 1
    print('%-52s %14s %14s' % ('header', 'static', 'cl.exe'))
    static_total = len(graph.sources)
    for header, count in graph.fan.most_common():
        if not header.startswith('tools/') or count < static_total / 4:
            continue
        seen = opened.get(header.upper(), 0)
        print('%-52s %5d of %-5d %5d of %-5d' % (header, count, static_total, seen, sources))


VERBS = {'fanin': cmd_fanin, 'std': cmd_std, 'replay': cmd_replay, 'check': cmd_check, 'tlog': cmd_tlog}


def main(argv):
    if len(argv) < 2 or argv[1] not in VERBS:
        print(__doc__)
        return 2
    return VERBS[argv[1]](Graph(), argv[2:]) or 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
