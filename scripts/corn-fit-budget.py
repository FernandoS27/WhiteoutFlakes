#!/usr/bin/env python3
"""How long the corn fitter's files and functions may be (CORN_FIT_REDESIGN.md §5.3).

    python scripts/corn-fit-budget.py check    fail when one is over its ceiling
    python scripts/corn-fit-budget.py list     every file and its longest items

The fitter grew as two files of two functions. It is now a pipeline of small
stages, and this keeps it one: a new step is a new stage, not forty more lines
in an old one. What was over on the day the check landed is listed in
`scripts/corn-fit-budget.txt` with its size as a ceiling.
"""
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BUDGET = os.path.join(ROOT, 'scripts', 'corn-fit-budget.txt')
EXPORT = 'tools/editor/export'
FILE_LINES = 900
ITEM_LINES = 250


def sources():
    out = [f'{EXPORT}/corn_fit.cpp', f'{EXPORT}/corn_fit.h', f'{EXPORT}/corn_dag.cpp',
           f'{EXPORT}/corn_dag.h']
    for folder in ('corn_fit', 'corn_dag'):
        path = os.path.join(ROOT, EXPORT, folder)
        for name in sorted(os.listdir(path)):
            if name.endswith(('.cpp', '.h')):
                out.append(f'{EXPORT}/{folder}/{name}')
    return out


def strip(line):
    line = re.sub(r'"(?:\\.|[^"\\])*"', '""', line)
    line = re.sub(r"'(?:\\.|[^'\\])'", "''", line)
    return re.sub(r'//.*$', '', line)


def name_of(head):
    """What a top-level item is called: its type's name, or its function's."""
    head = ' '.join(l.strip() for l in head)
    if head.startswith('template'):
        depth, i = 0, head.find('<')
        while i < len(head):
            depth += (head[i] == '<') - (head[i] == '>')
            if head[i] == '>' and depth == 0:
                break
            i += 1
        head = head[i + 1:].strip()
    m = re.match(r'^(?:struct|class|enum(?: class)?)\s+(\w+)', head)
    if m:
        return m.group(1)
    m = re.match(r'^[^=(]*?([A-Za-z_][\w:]*)\s*\(', head)
    return m.group(1) if m else None


def items(path):
    """Each item at namespace scope that has a body: (name, lines)."""
    with open(os.path.join(ROOT, path), encoding='utf-8') as f:
        lines = f.read().splitlines()
    out, i = [], 0
    while i < len(lines):
        line = lines[i]
        bare = line.strip()
        if not bare or bare.startswith(('//', '#', 'namespace', '} // namespace', 'using ')) \
                or line[0] in ' \t}':
            i += 1
            continue
        depth, j = 0, i
        while j < len(lines):
            code = strip(lines[j])
            depth += code.count('{') - code.count('}')
            if depth == 0 and code.rstrip().endswith((';', '}')):
                break
            j += 1
        if any('{' in strip(l) for l in lines[i:j + 1]):
            name = name_of(lines[i:i + 6])
            if name:
                out.append((name, j - i + 1))
        i = j + 1
    return len(lines), out


def budget():
    """Ceilings: {path: lines} and {(path, item): lines}."""
    files, named = {}, {}
    with open(BUDGET, encoding='utf-8') as f:
        for raw in f:
            line = raw.split('#', 1)[0].split()
            if not line:
                continue
            if line[0] == 'file' and len(line) == 3:
                files[line[1]] = int(line[2])
            elif line[0] == 'item' and len(line) == 4:
                named[(line[1], line[2])] = int(line[3])
            else:
                sys.exit(f'{BUDGET}: cannot read: {raw.strip()}')
    return files, named


def main(argv):
    command = argv[1] if len(argv) > 1 else 'check'
    files, named = budget()
    over, loose = [], []
    for path in sources():
        total, found = items(path)
        if command == 'list':
            longest = sorted(found, key=lambda x: -x[1])[:3]
            print(f'{total:5} {path}  ' + ', '.join(f'{n} {k}' for n, k in longest))
        ceiling = files.get(path, FILE_LINES)
        if total > ceiling:
            over.append(f'{path}: {total} lines, over {ceiling}')
        elif path in files and total <= FILE_LINES:
            loose.append(f'file {path}: now {total}, within {FILE_LINES}; drop its line')
        seen = {}
        for name, count in found:
            seen[name] = max(seen.get(name, 0), count)
        for name, count in seen.items():
            ceiling = named.get((path, name), ITEM_LINES)
            if count > ceiling:
                over.append(f'{path}: {name} is {count} lines, over {ceiling}')
            elif (path, name) in named and count <= ITEM_LINES:
                loose.append(f'item {path} {name}: now {count}, within {ITEM_LINES}; drop its line')
        for (p, name) in named:
            if p == path and name not in seen:
                loose.append(f'item {path} {name}: not there any more; drop its line')
    for line in loose:
        print('note: ' + line)
    if command == 'check':
        for line in over:
            print('over budget: ' + line)
        if over:
            print('\nA stage that has grown is two stages (CORN_FIT_REDESIGN.md section 7). A ceiling in\n'
                  'scripts/corn-fit-budget.txt is raised only with the reason beside it.')
            return 1
        print(f'corn fitter: {len(sources())} files within budget')
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
