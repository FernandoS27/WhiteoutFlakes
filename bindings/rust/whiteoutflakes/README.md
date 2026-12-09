# whiteoutflakes

Rust bindings for the [WhiteoutFlakes](https://github.com/FernandoS27/WhiteoutFlakes)
renderer service library — a Warcraft III model renderer with SD and HD
(Reforged PBR) material paths, which also draws Diablo II Resurrected's
models and particle effects.

Load an `.mdx` model, drive its animation and camera, and render it into a
window or an offscreen target — from Rust, without an ImGui host. The C++
engine is built from source by `whiteoutflakes-sys` and the prebuilt
shaders ship as separate crates, so a plain `cargo build` needs a C++20
compiler and CMake and nothing else.

## Installing

```toml
[dependencies]
whiteoutflakes = "0.6"
```

That builds the C++ renderer from source through CMake — a C++20
compiler and about three minutes, no submodules, no vcpkg, no SDKs.

| Feature | Default | Effect |
|---|---|---|
| `d3d11` | yes | D3D11 backend + shader pack (1.1 MiB) |
| `casc` | yes | Reads assets out of an installed Warcraft III or Diablo II Resurrected |
| `d3d12` | | D3D12 backend + shader pack (10.7 MiB over two crates) |
| `vulkan` | | Vulkan backend; needs a Vulkan SDK (with the VMA component) |
| `metal` | | Metal backend + shader pack; macOS only |
| `webgpu` | | WebGPU backend; Windows-only here, and needs `WHITEOUTFLAKES_DAWN_DIR` |

```toml
whiteoutflakes = { version = "0.6", features = ["d3d12"] }
```

On macOS the default `d3d11` is dead weight; swap it for `metal`:

```toml
whiteoutflakes = { version = "0.6", default-features = false, features = ["metal", "casc", "bundled-whiteoutlib"] }
```

Each backend brings its own prebuilt shader pack as a separate crate — the
whole pack is ~90 MB and crates.io caps a crate at 10 MiB. The D3D12 and
Vulkan packs are past that on their own, so they spread over chunk crates
(`-p2`, `-p3`) that the pack crate pins and pulls in for you; you still
depend on the feature, not the chunks.
`Renderer::use_bundled_shaders()` points the renderer at whichever packs
got staged.

Turning `casc` off is possible but rarely what you want: a model whose
textures live in game storage still renders its geometry, with every
surface a placeholder magenta.

`webgpu` is the one backend that cannot be self-contained. Dawn is only
distributed as a shared library, and this crate never downloads it, so you
supply an unpacked distribution at build time and copy `webgpu_dawn.*`
beside your executable at run time:

```pwsh
$env:WHITEOUTFLAKES_DAWN_DIR = "C:\path\to\dawn"
cargo run --example viewer --features webgpu -- model.mdx --backend webgpu
```

### Alongside `whiteoutlib`

The renderer is built on WhiteoutLib and ships a copy of it. If your
binary also depends on the [`whiteoutlib`] crate directly, that copy is
compiled a second time and ~9,900 identically-mangled C++ symbols end up
defined in both archives, with the linker silently picking one. Switch
this crate to the copy `whiteoutlib` already built:

```toml
whiteoutflakes = { version = "0.6", default-features = false,
                   features = ["d3d11", "casc", "system-whiteoutlib"] }
whiteoutlib    = { version = "0.3", features = ["casc"] }
```

Both must agree on `casc` — the renderer compiles against headers gated on
it and calls into the other archive. The build fails with an explanation
rather than mislinking if they disagree.

`whiteoutlib` declares `links = "whiteout_native"`, so cargo permits
exactly one copy in the graph. If you depend on it from a local checkout
rather than crates.io, that collides with the registry copy this crate
resolves — the error names the `links` value. Point both at the same
source with a patch:

```toml
[patch.crates-io]
whiteoutlib = { path = "…/WhiteoutLib/bindings/rust/whiteout" }
```

[`whiteoutlib`]: https://crates.io/crates/whiteoutlib

### Working from a checkout

The crates only build from a clone once the C++ sources have been staged
into them — cargo cannot package files from outside a crate directory:

```pwsh
scripts\vendor-rust.ps1
```

Or skip the from-source build entirely and link a library you already
built:

```pwsh
scripts\build-rust.ps1          # cmake + fmt + clippy + test
```

| Variable | Meaning |
|---|---|
| `WHITEOUTFLAKES_LIB_DIR` | Link a prebuilt `whiteoutflakes_native` from here, skipping CMake |
| `WHITEOUTFLAKES_STATIC` | `1` to link `whiteoutflakes_native_static` instead |

## The example viewer

```pwsh
scripts\build-rust.ps1                 # builds the native lib and stages shaders
cd bindings\rust
cargo run --example viewer -- "path\to\model.mdx"
```

A winit window with the model in it: left-drag orbits, right-drag pans,
wheel zooms. `--frames N` renders N frames, prints what the last one
drew, and exits — a self-checking mode that needs nobody to close the
window.

It opens effects too (`.pkb`, `.pkfx`), and Diablo II Resurrected
content: a `.model`, a unit's `.json` or a `.particles`. A path that is
not on disk is read from the installed game's storage, which the renderer
finds by itself:

```pwsh
cargo run --example viewer -- data/hd/character/enemy/fallen1.json
cargo run --example viewer -- data/hd/vfx/basic.particles
```

On macOS, build it with the Metal backend:

```sh
cd bindings/rust
cargo run -p whiteoutflakes --no-default-features \
    --features metal,casc,bundled-whiteoutlib --example viewer -- path/to/model.mdx
```

Windows and macOS: `create_swap_chain_target` takes an HWND on Windows
and winit's `NSView` for Metal. Linux wants a `VkSurfaceKHR`, which would
mean an `ash` dependency the example declines to take. The bindings
themselves are platform-neutral.

The example calls `Renderer::use_bundled_shaders()` before
`init_device`, which points the renderer at the shader pack
`whiteoutflakes-sys` staged at build time. Any host has to do the
equivalent: the C++ default search root is the executable's directory,
which is never right for a library.

## Picking a backend

`Renderer::preferred_backend()` returns the best backend this build can
use here — D3D12 then D3D11 on Windows, Metal on macOS, Vulkan elsewhere,
matching the C++ viewer's own order — skipping anything not compiled in or
missing its shader pack. `None` means nothing usable, which is honest to
report rather than discovering it inside `init_device`.

```rust,no_run
# use whiteoutflakes::Renderer;
let mut r = Renderer::new();
let api = r.preferred_backend().expect("no usable gfx backend");
r.use_bundled_shaders();
r.pipeline().unwrap().init_device(api);
```

## Usage

```rust,no_run
use whiteoutflakes::{GfxApi, Renderer};

let mut r = Renderer::new();
r.pipeline().unwrap().init_device(GfxApi::D3D11);

// `hwnd` is your window handle; see PipelineView::create_swap_chain_target
// for the platform contract.
# let hwnd = 0usize;
let target = unsafe { r.pipeline().unwrap().create_swap_chain_target(hwnd, 1280, 720) };
r.pipeline().unwrap().set_primary_target(target);

let _actor = r.loader().unwrap().spawn_unit("Units/Human/Footman/Footman.mdx");

loop {
    r.tick(1.0 / 60.0);
    r.pipeline().unwrap().render_frame(target);
    r.pipeline().unwrap().present(target);
    # break;
}
```

## Caveats

**Views don't borrow.** `Renderer::pipeline()` and friends hand back a
raw pointer into the renderer's internals with no lifetime attached.
Dropping the renderer while a view is alive is undefined behaviour that
the compiler will not catch. Keep views at the call site.

**Not `Sync`.** The renderer is single-threaded by design. Handles are
`Send`, so a renderer can be moved between threads, but never shared.

**`init_device` first.** `Renderer::tick`, every `AssetsView` method and
`ReplaceablesView` reach subsystems the C++ side only builds during
device init; calling them before then crashes. This is a precondition of
the underlying library, not something the bindings add.

**Using this and `whiteoutlib` together.** Enable `system-whiteoutlib`,
as above. Without it both crates compile WhiteoutLib and the linker picks
between the duplicate definitions. The C ABIs do not collide — this
crate's runtime helpers are named `whiteout_flakes_Bytes_free` /
`whiteout_flakes_CString_free`, so a buffer is always freed through the
function that allocated it.

## Breaking changes

### 0.6.0 — `ProductId::D2r`

Diablo II Resurrected is a product now, so `ProductId` has a sixth
variant, `D2r = 5`. A `match` over `ProductId` without a wildcard arm needs
one for it. `SceneView::product()` reports it once a Diablo II Resurrected
model or `.particles` is loaded: `LoaderView::spawn_unit` and
`spawn_effect` switch the scene to it themselves, so a host need not call
`set_product` first.

### 0.5.0 — none

Additive only. `Renderer::effect(actor, emitter_id)` returns an
`EffectView` onto one corn emitter: per-layer alive and spawned counts and
bounds (live and dying instances together, so a stopped effect's tail
shows), whether it is running or has finished, the runtime's issues, the
files it names and whether each resolved, a state digest and one particle
as JSON; and a fixed seed, `restart`, `stop` and held attributes to drive
it with.

### 0.4.0 — `AssetsViewKind` renamed and renumbered

`AssetsViewKind` grew from three Warcraft III-shaped values to four
product-neutral ones, so the renderer can name a World of Warcraft or
StarCraft II asset without the enum accumulating a variant per game:

| 0.3.x | 0.4.0 | |
|---|---|---|
| `Texture = 0` | `Texture = 0` | unchanged |
| `Particle = 1` | `Effect = 2` | **renamed and renumbered** |
| `ChildModel = 2` | `Model = 1` | **renamed and renumbered** |
| — | `Data = 3` | new; format-specific side files |

Match on the new names. Code that round-tripped these through `i32` needs
re-checking: `1` and `2` both still parse, and both now mean the other
thing. There is no deprecation path — the discriminants moved, so an old
value is a valid new value with a different meaning, and only a rename can
surface that at compile time.

Also new, and additive:

- `SceneView::product` / `set_product` and `StorageBrowser::product`, both
  returning the new `ProductId` enum (`Neutral`, `Wc3`, `Wow`, `Sc2`,
  `D3`). A scene defaults to `Neutral`, which the renderer treats as
  Warcraft III — existing hosts need no change.
- Asset needs now carry a `subKind` alongside the kind. Always `0` for
  Warcraft III.
- `SettingsView::debug_view` / `set_debug_view`, and the `DebugView` /
  `DebugViewFamily` enums behind them: 22 surface views (albedo, normals,
  roughness, team mask, wireframes …), with the family saying which menu a
  view belongs in. A view the surface cannot answer draws a hatch rather
  than black, so asking for one is always safe.
- `ActorView::play` / `stop_play` / `stop_all_plays` / `play_count`: a
  scene plays *N* clips at once now rather than one sequence, which is what
  a `.m3` playlist and Warcraft III's concurrent animations both need.
  `SequenceInfo::concurrent` and `always_plays` report how a sequence takes
  part. Setting a single sequence still works and is unchanged.
- `ActorView::debug_family` — which debug-view family suits this actor's
  materials, for a host building the menu.
- `AssetsView::retry_unloaded`, to re-drive the needs queue for assets a
  host failed to supply the first time.
- `Wc3ArtTier` (`Classic`, `Reforged`, `Definitive`): which files a
  Warcraft III model reads, distinct from the shader path it draws with.

## Coverage

`src/flakes.rs` is generated from the annotated C++ headers in
`include/whiteout/flakes/`; `src/shims.rs` and `src/support.rs` are
hand-written.

The bindings cover the public renderer surface with the exceptions listed
at the bottom of `src/flakes.rs` under "Not yet bound". Broadly: the
host-implemented interfaces (`IContentProvider`, `ISoundEmitter`,
`IModelSource`) need trampolines the generator doesn't synthesise, and
`LoaderView::update_materials` needs `std::vector<T>` parameter support.
