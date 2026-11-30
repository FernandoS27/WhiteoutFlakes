#!/usr/bin/env python3
"""How long the production files and functions may be, and proof that a move
was only a move (MAINTAINABILITY_REDESIGN.md §3.12, its plan's §3.1).

    python scripts/code-budget.py list [N]          the largest files and functions
    python scripts/code-budget.py check             enforce scripts/code-budget.txt
    python scripts/code-budget.py census [word]     the census counts, file by file
    python scripts/code-budget.py write             write the ceilings of today's tree
    python scripts/code-budget.py snapshot <out> [path...]
    python scripts/code-budget.py same <snapshot|revision> [path...]
    python scripts/code-budget.py cut <snapshot|revision> <function[@file]> [new function...]

`--root <dir>` before the command reads another tree, laid out as this one.

Measured as the design measured: every source under src/, tools/ and include/
less the generated and vendored trees. An item is a thing at namespace scope
with a body, from its first line to its closing brace; a method written inside
a class body is one too, named `Class::Method`. A file may have 900 lines and a
function 250 unless `code-budget.txt` lists a ceiling for it.

`check` fails only inside a prefix the budget file marks `enforce`; elsewhere
it reports and passes. It also fails, anywhere, on a quoted #include whose path
does not match the name on disk letter for letter (Windows cannot see that;
Linux and macOS can). It reports, and does not fail on, a file under
tools/editor/ui/workspaces/<a>/ that includes one under another workspace's
folder: a workspace names no other (the plan's section 5.2, W2e), which V1
enforces once it has taken the last such call.

`snapshot` keeps every item's namespace, name, signature, file and text.
`same` reads the tree again and lists the items that are new, gone, changed,
or in another namespace; an item that only changed file is a move and is
listed as one. For a moved item it checks what the text reaches by name in
its file: a file-local helper or macro of the same name must have the same
text in the new file, or the move fails. `cut` takes a function as the
snapshot held it and the functions it now calls, inlines each call in the
order made, and prints what is not the same: what a cut prints is its seams.
"""
import collections
import difflib
import gzip
import hashlib
import io
import json
import os
import re
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BUDGET = 'scripts/code-budget.txt'
FILE_LINES = 900
ITEM_LINES = 250
TOPS = ('src', 'tools', 'include')
EXT = ('.cpp', '.h', '.hpp', '.cc', '.mm', '.inl', '.c')
SKIP = ('corn_effects/cornflakes/', 'field_defs_generated', '/third_party/', '/externals/',
        '_generated.', '/generated/')
# What a quoted #include resolves against besides the including file's folder.
INCLUDE_DIRS = ['tools/editor', 'tools/common', 'tools/model_explorer', 'include', 'src',
                'src/renderer', 'src/io', 'src/renderer/corn_effects', 'tools']
CENSUS = collections.OrderedDict([
    ('Workspace::', re.compile(r'\bWorkspace::')),
    ('ToolId::', re.compile(r'\bToolId::')),
    ('WorkshopState::Tool::', re.compile(r'\bWorkshopState::Tool::')),
    ('WDX_ENABLE_', re.compile(r'\bWDX_ENABLE_')),
    ('ForShot', re.compile(r'ForShot\b')),
    ('dynamic_cast', re.compile(r'\bdynamic_cast\s*<[^>]*(?:Adapter|Profile)\b')),
])


# ---- reading a tree -------------------------------------------------------------

class Tree:
    """The sources of one tree: the working tree under a root, or a revision."""

    def __init__(self, root=ROOT, revision=None):
        self.root, self.revision = root, revision

    def sources(self):
        if self.revision:
            out = subprocess.run(['git', 'ls-tree', '-r', '--name-only', self.revision, '--']
                                 + list(TOPS), cwd=self.root, capture_output=True, text=True,
                                 check=True).stdout.split('\n')
            return sorted(p for p in out if keep(p))
        try:  # what git tracks or would add: an ignored private tool is not counted
            out = subprocess.run(['git', 'ls-files', '--cached', '--others', '--exclude-standard',
                                  '--'] + list(TOPS), cwd=self.root, capture_output=True,
                                 text=True, check=True).stdout.split('\n')
            if out != ['']:
                return sorted(p for p in set(out) if keep(p)
                              and os.path.isfile(os.path.join(self.root, p)))
        except (OSError, subprocess.CalledProcessError):
            pass
        found = []
        for top in TOPS:
            for d, dirs, files in os.walk(os.path.join(self.root, top)):
                dirs.sort()
                rel = os.path.relpath(d, self.root).replace('\\', '/')
                found += [f'{rel}/{n}' for n in files if keep(f'{rel}/{n}')]
        return sorted(found)

    def lines(self, path):
        if self.revision:
            raw = subprocess.run(['git', 'show', f'{self.revision}:{path}'], cwd=self.root,
                                 capture_output=True, check=True).stdout
            text = raw.decode('utf-8', errors='replace')
        else:
            with io.open(os.path.join(self.root, path), encoding='utf-8', errors='replace') as f:
                text = f.read()
        return text.splitlines()


def keep(path):
    return path.endswith(EXT) and not any(s in '/' + path for s in SKIP)


def strip(line):
    line = re.sub(r'"(?:\\.|[^"\\])*"', '""', line)
    line = re.sub(r"'(?:\\.|[^'\\])'", "''", line)
    return re.sub(r'//.*$', '', line)


def name_of(head):
    """('type'|'func'|'data', name) of an item from its first lines, or None."""
    head = ' '.join(l.strip() for l in head)
    if head.startswith('template'):
        depth, i = 0, head.find('<')
        while 0 <= i < len(head):
            depth += (head[i] == '<') - (head[i] == '>')
            if head[i] == '>' and depth == 0:
                break
            i += 1
        head = head[i + 1:].strip()
    m = re.match(r'^(?:struct|class|union|enum(?: class)?)\s+(?:\[\[[^\]]*\]\]\s*)?(\w+)', head)
    if m:
        return ('type', m.group(1))
    m = re.match(r'^[^=(]*?([A-Za-z_~][\w:~]*(?:operator\s*\S+)?)\s*\(', head)
    if m:
        return ('func', re.sub(r'\s+', '', m.group(1)))
    m = re.match(r'^[^=(]*?([A-Za-z_]\w*)\s*(?:\[[^\]]*\]\s*)*(?:=\s*)?\{', head)
    return ('data', m.group(1)) if m else None


Item = collections.namedtuple('Item', 'kind name namespace local start end signature')


def items(lines):
    """Every item with a body: types, functions (and methods in a class body), and
    tables at namespace scope. Methods are found one level into a class."""
    out = []
    walk(lines, 0, len(lines), 0, '', [], out)
    return out


def walk(lines, lo, hi, indent, prefix, namespaces, out):
    i = lo
    while i < hi:
        line = lines[i]
        bare = line.strip()
        lead = len(line) - len(line.lstrip(' \t'))
        if not prefix and lead == 0 and re.match(r'(?:inline\s+)?namespace\b[^;=]*\{', bare):
            m = re.match(r'(?:inline\s+)?namespace\s*([\w:]*)', bare)
            namespaces.append(m.group(1) or '(anonymous)')
            if strip(bare).count('}') >= strip(bare).count('{'):
                namespaces.pop()  # namespace x { ... } on one line
            i += 1
            continue
        if not prefix and lead == 0 and re.match(r'extern\s+"C"\s*\{', bare):
            namespaces.append('')  # closed by a `}` like a namespace, named nothing
            i += 1
            continue
        if not prefix and lead == 0 and bare.startswith('}') and namespaces \
                and not strip(bare).rstrip().endswith(';'):
            namespaces.pop()
            i += 1
            continue
        if (not bare or bare.startswith(('//', '/*', '*', '#', 'namespace', '} // namespace',
                                         'using ', 'public:', 'private:', 'protected:', '}',
                                         'extern "C"'))
                or lead != indent):
            i += 1
            continue
        depth, j = 0, i
        while j < hi:
            code = strip(lines[j])
            depth += code.count('{') - code.count('}')
            if depth <= 0 and code.rstrip().endswith((';', '}')):
                break
            j += 1
        span = lines[i:min(j + 1, hi)]
        if any('{' in strip(l) for l in span):
            got = name_of(lines[i:i + 6])
            if got:
                kind, name = got
                ns = '::'.join(n for n in namespaces if n)
                head = ' '.join(strip(l).strip() for l in lines[i:i + 6])
                head = head.split('{', 1)[0]
                local = '(anonymous)' in namespaces or bool(re.match(r'(?:\[\[[^\]]*\]\]\s*)?static\b',
                                                                      head)) and not prefix
                sig = re.sub(r'\s+', ' ', head).strip()
                out.append(Item(kind, prefix + name, ns, local, i, min(j, hi - 1), sig))
                if kind == 'type':
                    walk(lines, i + 1, j, indent + 4, prefix + name + '::', namespaces, out)
        i = j + 1


def functions(found):
    return [it for it in found if it.kind == 'func']


def macros(lines):
    """#define NAME -> its text, continuation lines joined."""
    out, i = {}, 0
    while i < len(lines):
        m = re.match(r'\s*#\s*define\s+(\w+)', lines[i])
        if m:
            text = [lines[i]]
            while text[-1].rstrip().endswith('\\') and i + 1 < len(lines):
                i += 1
                text.append(lines[i])
            out[m.group(1)] = norm('\n'.join(text))
        i += 1
    return out


def norm(text):
    return re.sub(r'\s+', ' ', text).strip()


def code_only(text):
    text = re.sub(r'/\*.*?\*/', ' ', text, flags=re.S)
    return '\n'.join(strip(l) for l in text.split('\n'))


def digest(text):
    return hashlib.sha1(norm(text).encode('utf-8')).hexdigest()[:16]


# ---- the budget file ------------------------------------------------------------

class Budget:
    def __init__(self, root):
        self.path = os.path.join(root, BUDGET)
        self.files, self.items, self.census, self.enforce = {}, {}, {}, []
        if not os.path.isfile(self.path):
            return
        with io.open(self.path, encoding='utf-8') as f:
            for raw in f:
                w = raw.split('#', 1)[0].split()
                if not w:
                    continue
                if w[0] == 'file' and len(w) == 3:
                    self.files[w[1]] = int(w[2])
                elif w[0] == 'item' and len(w) == 4:
                    self.items[(w[1], w[2])] = int(w[3])
                elif w[0] == 'census' and len(w) == 4:
                    self.census[(w[1], w[2])] = int(w[3])
                elif w[0] == 'enforce' and len(w) == 2:
                    self.enforce.append(w[1])
                else:
                    sys.exit(f'{BUDGET}: cannot read: {raw.strip()}')

    def enforced(self, path):
        return any(path == p or path.startswith(p.rstrip('/') + '/') for p in self.enforce)


def census_of(lines):
    text = '\n'.join(lines)
    out = {}
    for word, rx in CENSUS.items():
        n = len(rx.findall(text))
        if n:
            out[word] = n
    return out


def longest(found):
    """name -> its longest body: overloads and #if twins share one ceiling."""
    seen = {}
    for it in functions(found):
        n = it.end - it.start + 1
        seen[it.name] = max(seen.get(it.name, 0), n)
    return seen


# ---- include case ---------------------------------------------------------------

_listing = {}


def on_disk(root, rel):
    """The path as the disk spells it, or None when it is not there."""
    parts, here, out = rel.split('/'), root, []
    for part in parts:
        if part in ('.', ''):
            continue
        if part == '..':
            out = out[:-1]
            here = os.path.dirname(here)
            continue
        if here not in _listing:
            try:
                _listing[here] = {n.lower(): n for n in os.listdir(here)}
            except OSError:
                _listing[here] = {}
        name = _listing[here].get(part.lower())
        if name is None:
            return None
        out.append(name)
        here = os.path.join(here, name)
    return '/'.join(out)


def include_case(tree, path, lines):
    bad = []
    here = os.path.dirname(path)
    for n, line in enumerate(lines, 1):
        m = re.match(r'\s*#\s*include\s*"([^"]+)"', line)
        if not m:
            continue
        name = m.group(1)
        for base in [here] + INCLUDE_DIRS:
            rel = os.path.normpath(os.path.join(base, name)).replace('\\', '/')
            disk = on_disk(tree.root, rel)
            if disk is None:
                continue
            if disk != rel:
                bad.append(f'{path}:{n}: #include "{name}" is spelt {disk} on disk')
            break
    return bad


WORKSPACES = 'tools/editor/ui/workspaces/'


def crossings(path, lines):
    """A workspace's file that includes another workspace's."""
    if not path.startswith(WORKSPACES) or '/' not in path[len(WORKSPACES):]:
        return []
    own = path[len(WORKSPACES):].split('/')[0]
    out = []
    for n, line in enumerate(lines, 1):
        m = re.match(r'\s*#\s*include\s*"ui/workspaces/([^/"]+)/', line)
        if m and m.group(1) != own:
            out.append(f'{path}:{n}: {own} includes {m.group(1)}\'s files')
    return out


# ---- list, check, census, write -------------------------------------------------

def measure(tree):
    rows = []
    for path in tree.sources():
        lines = tree.lines(path)
        rows.append((path, lines, items(lines)))
    return rows


def do_list(tree, argv):
    top = int(argv[0]) if argv else 40
    rows = measure(tree)
    funcs = [(it.end - it.start + 1, it.name, p, it.start + 1) for p, _, f in rows
             for it in functions(f)]
    funcs.sort(reverse=True)
    big = sorted(((len(l), p) for p, l, _ in rows), reverse=True)
    print(f'{len(rows)} sources, {sum(len(l) for _, l, _ in rows)} lines, {len(funcs)} functions')
    print(f'sources of 1,800 lines or more: {sum(1 for n, _ in big if n >= 1800)}; '
          f'over 900: {sum(1 for n, _ in big if n > FILE_LINES)}')
    print(f'functions over 250 lines: {sum(1 for f in funcs if f[0] > ITEM_LINES)}')
    print('\nlargest files')
    for n, p in big[:top]:
        print(f'{n:6} {p}')
    print('\nlongest functions')
    for n, name, p, at in funcs[:top]:
        print(f'{n:6} {name}  {p}:{at}')
    return 0


def do_check(tree, argv):
    budget = Budget(tree.root)
    over, notes, cases = [], [], []
    for path in tree.sources():
        lines = tree.lines(path)
        cases += include_case(tree, path, lines)
        notes += crossings(path, lines)
        strict = budget.enforced(path)
        found = items(lines)
        total = len(lines)
        ceiling = budget.files.get(path, FILE_LINES)
        if total > ceiling:
            (over if strict else notes).append(f'{path}: {total} lines, over {ceiling}')
        elif path in budget.files and total <= FILE_LINES and strict:
            notes.append(f'file {path}: now {total}, within {FILE_LINES}; drop its line')
        seen = longest(found)
        for name, n in seen.items():
            ceiling = budget.items.get((path, name), ITEM_LINES)
            if n > ceiling:
                (over if strict else notes).append(f'{path}: {name} is {n} lines, over {ceiling}')
        for (p, name) in budget.items:
            if p == path and name not in seen and strict:
                notes.append(f'item {path} {name}: not there any more; drop its line')
        counts = census_of(lines)
        for word, n in counts.items():
            line = budget.census.get((path, word))
            if line is None:
                if strict:
                    over.append(f'{path}: {n} of {word}, and no census line for it')
            elif n > line:
                (over if strict else notes).append(f'{path}: {n} of {word}, over {line}')
        for (p, word), line in budget.census.items():
            if p == path and counts.get(word, 0) < line and strict:
                notes.append(f'census {path} {word}: now {counts.get(word, 0)}, below {line}; '
                             'lower its line')
    for p in budget.files:
        if not os.path.isfile(os.path.join(tree.root, p)):
            notes.append(f'file {p}: not there any more; drop its lines')
    for line in notes:
        print('note: ' + line)
    for line in cases:
        print('include case: ' + line)
    for line in over:
        print('over budget: ' + line)
    if over:
        print('\nA file past its ceiling is cut, not raised (MAINTAINABILITY_REDESIGN_PLAN.md,\n'
              'section 2.1, rule 12). A ceiling in scripts/code-budget.txt is raised only\n'
              'with the reason beside it.')
    if over or cases:
        return 1
    print(f'code budget: {len(budget.enforce)} enforced prefixes within budget; '
          f'{len(notes)} notes elsewhere')
    return 0


def do_census(tree, argv):
    want = argv[0] if argv else None
    totals = collections.Counter()
    per = []
    for path in tree.sources():
        counts = census_of(tree.lines(path))
        for word, n in counts.items():
            if want and word != want:
                continue
            totals[word] += n
            per.append((word, n, path))
    for word in CENSUS:
        if word in totals:
            files = [r for r in per if r[0] == word]
            print(f'{word}: {totals[word]} in {len(files)} files')
            for _, n, path in sorted(files, key=lambda r: -r[1]):
                print(f'  {n:5} {path}')
    return 0


def do_write(tree, argv):
    old = Budget(tree.root)
    out = [
        '# How long the production files and functions may be, and the census counts',
        '# (MAINTAINABILITY_REDESIGN.md §3.12; its plan, §3.1). Checked by',
        '# `python scripts/code-budget.py check` and the `code_budget` ctest. Without a',
        '# line here a file may be 900 lines and a function 250, and a census word may',
        '# not appear.',
        '#',
        '# A line is a ceiling: the size on the day it was written. Only under an',
        '# `enforce` prefix does a ceiling fail; elsewhere it is reported. A phase that',
        '# reshapes a file adds the file here (plan §2.1 rule 12). A ceiling goes down',
        '# as the piece is cut, and is raised only with the reason beside it.',
        '#',
        '#   file    <path> <lines>',
        '#   item    <path> <name> <lines>',
        '#   census  <path> <word> <count>',
        '#   enforce <path prefix>',
        '',
        '# ---- enforced ----------------------------------------------------------------',
    ]
    out += [f'enforce {p}' for p in old.enforce]
    out += ['', '# ---- files over 900 lines ------------------------------------------------------']
    rows = measure(tree)
    for path, lines, found in rows:
        if len(lines) > FILE_LINES:
            out.append(f'file {path} {len(lines)}')
    out += ['', '# ---- functions over 250 lines -------------------------------------------------']
    for path, lines, found in rows:
        for name, n in sorted(longest(found).items()):
            if n > ITEM_LINES:
                out.append(f'item {path} {name} {n}')
    out += ['', '# ---- census ------------------------------------------------------------------']
    for path, lines, found in rows:
        for word, n in census_of(lines).items():
            out.append(f'census {path} {word} {n}')
    with io.open(os.path.join(tree.root, BUDGET), 'w', encoding='utf-8', newline='\n') as f:
        f.write('\n'.join(out) + '\n')
    print(f'wrote {BUDGET}')
    return 0


# ---- snapshot, same, cut --------------------------------------------------------

def take(tree, paths=None):
    """{'items': [...], 'macros': {path: {name: text}}} of the paths given, or all."""
    snap = {'items': [], 'macros': {}, 'files': []}
    for path in paths or tree.sources():
        lines = tree.lines(path)
        snap['files'].append(path)
        snap['macros'][path] = macros(lines)
        for it in items(lines):
            text = '\n'.join(lines[it.start:it.end + 1])
            snap['items'].append({
                'kind': it.kind, 'name': it.name, 'namespace': it.namespace, 'local': it.local,
                'file': path, 'line': it.start + 1, 'signature': it.signature,
                'hash': digest(text), 'code': digest(code_only(text)), 'text': text})
    return snap


def load(where, paths=None):
    """A snapshot file, or a revision read through git."""
    if os.path.isfile(where):
        with gzip.open(where, 'rt', encoding='utf-8') as f:
            return json.load(f)
    return take(Tree(ROOT, where), paths)


def do_snapshot(tree, argv):
    if not argv:
        sys.exit('snapshot <out> [path...]')
    snap = take(tree, argv[1:] or None)
    with gzip.open(argv[0], 'wt', encoding='utf-8') as f:
        json.dump(snap, f)
    print(f'{len(snap["items"])} items of {len(snap["files"])} files -> {argv[0]}')
    return 0


def key(it):
    return (it['name'], it['signature'])


def identifiers(text):
    """The names a text uses unqualified: in `Icon::Smooth` or `dl->Add`, the second
    name is a member, never a file-local helper of that name."""
    return set(re.findall(r'(?<![\w.])(?<!::)(?<!->)[A-Za-z_]\w*\b', code_only(text)))


def quoted_includes(tree, path):
    """The headers @p path includes by a quoted name, as paths from the root."""
    out = []
    here = os.path.dirname(path)
    for line in tree.lines(path):
        m = re.match(r'\s*#\s*include\s*"([^"]+)"', line)
        if not m:
            continue
        for base in [here] + INCLUDE_DIRS:
            rel = os.path.normpath(os.path.join(base, m.group(1))).replace('\\', '/')
            if on_disk(tree.root, rel) is not None:
                out.append(rel)
                break
    return out


def through_header(tree, after, path, name, had):
    """Whether a file-local helper a moved item used reaches @p path unchanged through a
    header: a header @p path quotes names it, and in each namespace that now holds an
    item of that name with external linkage, every such item is one of the old texts.
    A helper shared this way is no longer file-local, so it was moved too, and `same`
    lists it under `namespace`."""
    if had.startswith('#'):
        return any(after['macros'].get(h, {}).get(name) is not None
                   and '#' + digest(after['macros'][h][name]) == had for h in quoted_includes(tree, path))
    hashes = {had[i:i + 16] for i in range(0, len(had), 16)}
    found = [it for it in after['items'] if it['name'] == name and not it['local']]
    spaces = {it['namespace'] for it in found if it['hash'] in hashes}
    if not spaces or any(it['hash'] not in hashes for it in found if it['namespace'] in spaces):
        return False
    pattern = re.compile(r'\b' + re.escape(name) + r'\b')
    return any(pattern.search(code_only('\n'.join(tree.lines(h)))) for h in quoted_includes(tree, path))


def do_same(tree, argv):
    if not argv:
        sys.exit('same <snapshot|revision> [path...]')
    before = load(argv[0])
    scope = argv[1:] or None
    after = take(tree, None)
    if scope:
        keepf = lambda it: any(it['file'] == p or it['file'].startswith(p.rstrip('/') + '/')
                               for p in scope)
    else:
        keepf = lambda it: True
    old = collections.defaultdict(list)
    new = collections.defaultdict(list)
    for it in before['items']:
        old[key(it)].append(it)
    for it in after['items']:
        new[key(it)].append(it)
    report = collections.defaultdict(list)
    moved = []
    for k in sorted(set(old) | set(new)):
        a, b = list(old.get(k, [])), list(new.get(k, []))
        # pair equal texts first, then by namespace, then by order
        for x in list(a):
            y = next((y for y in b if y['hash'] == x['hash'] and y['namespace'] == x['namespace']), None)
            if y is not None:
                a.remove(x), b.remove(y)
                if y['file'] != x['file']:
                    moved.append((x, y))
        for x in list(a):
            y = next((y for y in b if y['hash'] == x['hash']), None)
            if y is not None:
                a.remove(x), b.remove(y)
                report['namespace'].append((x, y))
        for x in list(a):
            y = next((y for y in b if y['file'] == x['file']), None) or (b[0] if b else None)
            if y is not None:
                a.remove(x), b.remove(y)
                report['comments' if y['code'] == x['code'] else 'changed'].append((x, y))
        report['gone'] += [(x, None) for x in a]
        report['new'] += [(None, y) for y in b]
    # what a moved item reaches by name in its file, or through a header it quotes
    reach = []
    locals_before = local_names(before)
    locals_after = local_names(after)
    for x, y in moved:
        names = identifiers(x['text']) - {x['name'].split('::')[-1]}
        for n in sorted(names):
            had = locals_before.get((x['file'], n))
            if had is None:
                continue
            has = locals_after.get((y['file'], n))
            if has is None and through_header(tree, after, y['file'], n, had):
                continue
            if has != had:
                why = 'is not in the new file' if has is None else 'has another text there'
                reach.append(f'{y["name"]} ({x["file"]} -> {y["file"]}) uses {n}, which {why}')
    shown = 0
    for kind in ('changed', 'namespace', 'gone', 'new', 'comments'):
        rows = [(x, y) for x, y in report[kind] if keepf(x or y) or (y and keepf(y))]
        if not rows:
            continue
        print(f'{kind}: {len(rows)}')
        for x, y in rows:
            it = y or x
            where = f'{it["file"]}:{it["line"]}'
            extra = ''
            if kind == 'namespace':
                extra = f'  [{x["namespace"] or "::"} -> {y["namespace"] or "::"}]'
            elif x and y and x['file'] != y['file']:
                extra = f'  [from {x["file"]}]'
            print(f'  {it["name"]}  {where}{extra}')
        if kind != 'comments':
            shown += len(rows)
    moves = [(x, y) for x, y in moved if keepf(x) or keepf(y)]
    if moves:
        print(f'moved: {len(moves)}')
        for x, y in moves:
            print(f'  {y["name"]}  {x["file"]} -> {y["file"]}:{y["line"]}')
    for line in reach:
        print('reach: ' + line)
    if shown or reach:
        return 1
    print('same: nothing but moves' if moves else 'same: nothing changed')
    return 0


def local_names(snap):
    """(file, name) -> text of each file-local function, table or macro."""
    out = {}
    for it in snap['items']:
        if it['local']:
            out[(it['file'], it['name'])] = out.get((it['file'], it['name']), '') + it['hash']
    for path, defs in snap['macros'].items():
        for n, text in defs.items():
            out.setdefault((path, n), '#' + digest(text))
    return out


def body_lines(text):
    return [norm(code_only(l)) for l in text.split('\n') if norm(code_only(l))]


def do_cut(tree, argv):
    if len(argv) < 2:
        sys.exit('cut <snapshot|revision> <function> [new function...]')
    before, name, named = load(argv[0]), argv[1], argv[2:]
    name, _, path = name.partition('@')  # `Name@file` when two files have one
    after = take(tree, None)

    def the(snap, where):
        found = [it for it in snap['items'] if it['name'] == name and it['kind'] == 'func'
                 and (not path or it['file'] == path)]
        if len(found) != 1:
            sys.exit(f'{name}: {len(found)} functions of that name in {where}; '
                     'name its file as Name@path')
        return found[0]

    olds, news = [the(before, 'the snapshot')], [the(after, 'the tree')]
    old_keys = {key(it) for it in before['items']}
    pool = {}
    for it in after['items']:
        if it['kind'] == 'func' and (it['name'] in named or (not named and key(it) not in old_keys)):
            pool.setdefault(it['name'].split('::')[-1], it)
    used = set()

    def expand(it, depth=0):
        out = []
        for line in body_lines(it['text']):
            out.append(line)
            if depth > 8:
                continue
            for short, callee in pool.items():
                if short not in used and re.search(r'\b' + re.escape(short) + r'\s*\(', line) \
                        and callee is not it:
                    used.add(short)
                    out += expand(callee, depth + 1)
        return out

    a = body_lines(olds[0]['text'])
    b = expand(news[0])
    dropped, added = 0, 0
    for op in difflib.unified_diff(a, b, 'before', 'after', n=0, lineterm=''):
        if op.startswith(('---', '+++', '@@')):
            continue
        print(op)
        dropped += op.startswith('-')
        added += op.startswith('+')
    unused = sorted(set(pool) - used)
    print(f'cut {name}: {len(used)} functions inlined ({", ".join(sorted(used)) or "none"}); '
          f'{dropped} old lines in none of them, {added} new lines')
    if named and unused:
        print('not called: ' + ', '.join(unused))
    return 1 if dropped or (named and unused) else 0


COMMANDS = {'list': do_list, 'check': do_check, 'census': do_census, 'write': do_write,
            'snapshot': do_snapshot, 'same': do_same, 'cut': do_cut}


def main(argv):
    args = argv[1:]
    root = ROOT
    if args[:1] == ['--root']:
        root, args = os.path.abspath(args[1]), args[2:]
    command = args[0] if args else 'check'
    if command not in COMMANDS:
        sys.exit(__doc__)
    return COMMANDS[command](Tree(root), args[1:])


if __name__ == '__main__':
    sys.exit(main(sys.argv))
