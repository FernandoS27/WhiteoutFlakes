#!/usr/bin/env python3
"""Hold two command schema dumps against each other.

    build-mr/tests/command_schema_dump before.json
    ... change ...
    build-mr/tests/command_schema_dump after.json
    python scripts/schema-diff.py before.json after.json

The dumps are compared as parsed JSON, command by command and in order, and
whether they are also the same bytes is said separately. Exit 0 when they
parse the same.
"""
import json
import sys


def load(path):
    with open(path, 'rb') as f:
        raw = f.read()
    return raw, json.loads(raw.decode('utf-8'))


def main(argv):
    if len(argv) != 2:
        print(__doc__, file=sys.stderr)
        return 2
    raw_a, a = load(argv[0])
    raw_b, b = load(argv[1])
    names_a = [c['name'] for c in a]
    names_b = [c['name'] for c in b]
    same = True
    for name in sorted(set(names_a) - set(names_b)):
        print('only in', argv[0], name)
        same = False
    for name in sorted(set(names_b) - set(names_a)):
        print('only in', argv[1], name)
        same = False
    by_name = {c['name']: c for c in b}
    for command in a:
        other = by_name.get(command['name'])
        if other is None:
            continue
        for key in sorted(set(command) | set(other)):
            # Compared as text, so that a schema's key order counts.
            if json.dumps(command.get(key)) != json.dumps(other.get(key)):
                print('differs', command['name'], key)
                same = False
    if same and names_a != names_b:
        print('the order differs')
        same = False
    print(f'{len(a)} and {len(b)} commands: ' + ('the same' if same else 'not the same') +
          (', the same bytes' if raw_a == raw_b else ', not the same bytes'))
    return 0 if same else 1


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
