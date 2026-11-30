# SPDX-License-Identifier: BSD-3-Clause
"""Binding codegen for the WhiteoutFlakes renderer service library.

    python -m tools.bindings.codegen flakes --backend rust
    python -m tools.bindings.codegen flakes            # the whole Rust chain

The parser, IR and emitters are WhiteoutLib's, imported from the submodule
at `externals/WhiteoutLib/tools/codegen/` — see BINDINGS.md §3 for why we
reuse rather than fork. What lives here is the flakes-specific part: the
module configs under `modules/`, and the output layout below.

We drive the emitters directly instead of shelling out to upstream's CLI
for two reasons: its `_load_module_config` resolves configs only under
`tools.codegen.modules`, and its Rust output path is hardcoded to
WhiteoutLib's own crate. Both are one-line assumptions upstream, not
extension points.

Rust is the only backend wired up today. The C ABI is not a deliverable of
its own — it is the layer the Rust crate calls through, so `--backend all`
regenerates it alongside.
"""

from __future__ import annotations

import argparse
import importlib
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
WHITEOUT_LIB = REPO_ROOT / 'externals' / 'WhiteoutLib'

if not (WHITEOUT_LIB / 'tools' / 'codegen' / 'codegen.py').is_file():
    raise SystemExit(
        f'WhiteoutLib codegen not found under {WHITEOUT_LIB}.\n'
        'Run: git submodule update --init externals/WhiteoutLib')

# Ahead of the repo root: both trees have a `tools` package, and the
# emitters import each other as `tools.codegen.*`.
sys.path.insert(0, str(WHITEOUT_LIB))

# Rust crate root. The generated per-module file lands in its `src/`
# alongside the hand-written support code.
RUST_CRATE = 'bindings/rust/whiteoutflakes'

# NOTE: the runtime-types TU (`whiteout_c_common.{h,cpp}` upstream) is NOT
# generated here. Ours is hand-written as
# `bindings/c/whiteout_c_common.h` + `whiteout_flakes_common.cpp` so the
# release functions can carry a project prefix — upstream's
# `whiteout_Bytes_free` collides with WhiteoutLib's identically-named export
# when both are linked statically into one binary. See that header's comment.
BACKENDS = ('c-header', 'c-source', 'rust')


# Every exported C function with its signature; see WhiteoutLib's
# tools/codegen/abilock.py. A removed or changed one fails generation.
ABI_LOCK = 'tools/bindings/abi.lock'


def _load_config(name: str):
    return importlib.import_module(f'tools.bindings.modules.{name}').CONFIG


def _read(rel: str) -> str | None:
    path = REPO_ROOT / rel
    if not path.is_file():
        return None
    return path.read_text(encoding='utf-8').replace('\r\n', '\n')


def _write(rel: str, text: str) -> None:
    path = REPO_ROOT / rel
    path.parent.mkdir(parents=True, exist_ok=True)
    # Explicit open() rather than write_text(newline=...): the latter is
    # 3.10+, and codegen should keep running on older interpreters.
    with open(path, 'w', encoding='utf-8', newline='\n') as fp:
        fp.write(text)
    print(f'  {rel} ({len(text)} bytes, {len(text.splitlines())} lines)')


def _generate(backend: str, config, module) -> tuple[str, str]:
    from tools.codegen import emit_c

    if backend == 'c-header':
        return config.c_header_output_path, emit_c.emit_header(module)
    if backend == 'c-source':
        return config.c_source_output_path, emit_c.emit_source(module)
    from tools.codegen import emit_rust
    return f'{RUST_CRATE}/src/{config.name}.rs', emit_rust.emit_module(module)


def main(argv: list[str] | None = None) -> int:
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('module', nargs='?', default='flakes',
                   help='Module under tools/bindings/modules/ (default: flakes)')
    p.add_argument('--backend', choices=BACKENDS + ('all',), default='all',
                   help='"all" runs the full Rust chain (default)')
    p.add_argument('--check', action='store_true',
                   help='compare with the tree instead of writing; exit 1 on a difference')
    p.add_argument('--abi-accept', default='',
                   help='comma-separated C symbols (or "all") whose removal or '
                        f'signature change is accepted into {ABI_LOCK}')
    args = p.parse_args(argv)

    backends = BACKENDS if args.backend == 'all' else (args.backend,)

    # A libclang parse of the umbrella TU costs ~40s, so do it once and
    # feed every module-dependent emitter from the same IR.
    config = _load_config(args.module)
    print(f'== parse {config.name} ==')
    from tools.codegen.parser import parse_module
    module = parse_module(config, REPO_ROOT)

    outputs: dict[str, str] = {}
    for backend in backends:
        rel, text = _generate(backend, config, module)
        outputs[rel] = text

    if 'c-header' in backends:
        from tools.codegen import abilock
        accept = {s.strip() for s in args.abi_accept.split(',') if s.strip()}
        lock, errors = abilock.update(_read(ABI_LOCK) or '',
                                      {config.c_header_output_path:
                                       outputs[config.c_header_output_path]}, accept)
        if errors:
            for e in errors:
                print(f'error: ABI lock: {e}', file=sys.stderr)
            return 1
        outputs[ABI_LOCK] = lock

    if args.check:
        differ = [rel for rel, text in outputs.items() if _read(rel) != text]
        for rel in differ:
            print(f'differs  {rel}')
        if differ:
            print('Run `python -m tools.bindings.codegen` and commit the result.')
            return 1
        print(f'ok: {len(outputs)} generated file(s) match the tree')
        return 0

    for rel, text in outputs.items():
        if _read(rel) != text:
            _write(rel, text)
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
