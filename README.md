<p align="center">
  <img src="resources/WhiteoutFlakes.png" alt="WhiteoutFlakes" width="320">
</p>

<h1 align="center">WhiteoutFlakes</h1>

<p align="center">
  A rendering library for Blizzard game assets — Warcraft III, World of
  Warcraft, StarCraft II, Heroes of the Storm, Diablo III and Diablo II
  Resurrected.
</p>

---

WhiteoutFlakes is a modular real-time renderer that reads native model, texture
and archive data and draws it through whichever graphics backend the platform
supports. Each game gets a **render profile** (pass order, target set, colour
space, world scale) and a **shading model**; each file format gets an
**adapter**. A game is a new profile rather than a branch through an existing
one. The same library powers a standalone viewer, a storage explorer, a 3ds Max
preview plugin, and any host that links `WhiteoutFlakesLib`.

## Screenshots

<p align="center">
  <img src="resources/screenshots/animated_01.webp" alt="WhiteoutFlakes preview" width="560">
</p>

<details>
<summary><b>More screenshots</b></summary>

<table>
  <tr>
    <td><img src="resources/screenshots/animated_02.webp" alt="Screenshot 2" width="380"></td>
    <td><img src="resources/screenshots/animated_03.webp" alt="Screenshot 3" width="380"></td>
  </tr>
  <tr>
    <td><img src="resources/screenshots/animated_04.webp" alt="Screenshot 4" width="380"></td>
    <td><img src="resources/screenshots/animated_05.webp" alt="Screenshot 5" width="380"></td>
  </tr>
  <tr>
    <td><img src="resources/screenshots/animated_06.webp" alt="Screenshot 6" width="380"></td>
    <td><img src="resources/screenshots/animated_07.webp" alt="Screenshot 7" width="380"></td>
  </tr>
  <tr>
    <td><img src="resources/screenshots/animated_08.webp" alt="Screenshot 8" width="380"></td>
    <td><img src="resources/screenshots/animated_09.webp" alt="Screenshot 7" width="380"></td>
  </tr>
</table>

</details>

## Games

| Game | Formats | Profile | Storage |
| --- | --- | --- | --- |
| Warcraft III — classic + Reforged | `.mdx` / `.mdl`, `.blp` | `wc3` | CASC + MPQ |
| World of Warcraft | `.m2` + `.skin`, `.phys`, `.blp` | `wow` | CASC + MPQ |
| StarCraft II | `.m3` + `.m3a`, `.dds` | `sc2_heroes` | CASC |
| Heroes of the Storm | `.m3` + `.m3a`, `.dds` | `sc2_heroes` | CASC |
| Diablo III | `.acr` / `.app`, `.tex` | `diablo3` | CASC |
| Diablo II Resurrected | unit `.json`, `.model`, `.texture`, `.particles` | `diablo2r` | CASC |

Installs are located automatically per game; the viewer's settings panel can
point each one somewhere else or ignore CASC entirely.

### Current Support

| Game | Materials | Animations | Physics | Effects |
| --- | --- | --- | --- | --- |
| Warcraft III — classic + Reforged | Complete | Complete | N/A | Complete |
| World of Warcraft | Complete | Complete | Complete | Complete |
| StarCraft II | Complete | Complete | Complete | Complete |
| Heroes of the Storm | Complete | Complete | Complete | Complete |
| Diablo III | Complete | Complete | Complete | Complete |
| Diablo II Resurrected | Partial | Complete | Not yet | Partial |

Diablo II Resurrected's materials draw through a plain PBR model that reads the
game's own maps; the game's shader is the next step. Its PopcornFX effects run
on units, alone and as its skills and deaths fire them: lit and liquid particles,
animated and displaced mesh particles, lights and ground decals included.

### Planned Support

| Game |
| --- |
| Diablo IV |
| Overwatch |

## Graphics backends

| Backend | Platform | Notes |
| --- | --- | --- |
| D3D12   | Windows | Default on Windows. |
| D3D11   | Windows | Fallback for older drivers. |
| Vulkan  | Windows / Linux / macOS | macOS via MoltenVK; primary backend on Linux. |
| Metal   | macOS   | Native backend — default on macOS. |
| WebGPU  | Browser | Emscripten + emdawnwebgpu; powers the web viewer. |

Every backend sits behind a unified `gfx::IGFXDevice`; the engine never sees an
`HWND` / `VkDevice` / `ID3D12*` / `MTLDevice` / `WGPUDevice`. Shaders compile
once from Slang sources into BLS bundles targeting DXBC / DXIL / SPIR-V / MSL /
WGSL in parallel; the prebuilt pack ships under
[`prebuilt/shaders/`](prebuilt/shaders) so a fresh clone renders without the
Slang toolchain.

## Hosts

- **[`tools/editor/`](tools/editor/) — WhiteoutFlakes+ (`WhiteoutFlakes`)** standalone
  GLFW + Dear ImGui viewer with a per-game settings panel, file picker, and
  cubeb-backed 3D audio. Cross-platform. Its [guide](GUIDE.md) explains the
  interface a part at a time; in the viewer it is Help ▸ Guide (F1).
- **[`tools/model_explorer/`](tools/model_explorer/) — `WhiteoutFlakesExplorer`**
  CASC/MPQ storage browser with live per-cell model thumbnails.
- **[`tools/max_plugin/`](tools/max_plugin/) — `WhiteoutFlakes.dlx`** 3ds Max
  plugin: the same ImGui surface next to the modeler, hot-reloads materials.
- **[`tools/web_viewer/`](tools/web_viewer/)** Emscripten / WebGPU build
  (`wf-core.{js,wasm}`) driven by an ES module facade mirroring mdx-m3-viewer's
  shape. Assets stream from a picked local directory and/or Hiveworkshop's CASC
  mirror; [`casc_server/`](tools/web_viewer/casc_server/) is a Crow-based dev
  server for offline iteration.

## Interchange

The viewer opens and writes the DCC formats through the same WEM documents it
edits. **glTF** (`.glb`/`.gltf`), **FBX** (binary and ASCII 7.1–7.7; written as
binary 7.4 or 7.5) and **OBJ** + MTL open as neutral documents that draw as
Warcraft III Reforged. Any model the viewer reads exports to all three:
*File ▸ Export to glTF / FBX / OBJ*, or `--export-gltf`, `--export-fbx` and
`--export-obj`. FBX carries the skeleton, skin and every clip as a take (or one
file per clip), with textures beside it or embedded. OBJ is a static mesh,
at bind or posed at a clip time. Every file opens in centimetres: FBX by the
unit it declares, glTF and OBJ as metres. *File ▸ Open* shows the size that
makes and can read the file as another unit (`--import-units`). FBX is written
in centimetres and OBJ in metres unless another unit is picked
(`--export-fbx-units`, `--export-obj-units`); glTF is always metres. Both are checked against 3ds Max and Blender
reading the same files ([`scripts/oracle/`](scripts/oracle/)). See
[FBX_OBJ_DESIGN.md](FBX_OBJ_DESIGN.md) and [GLTF_DESIGN.md](GLTF_DESIGN.md).

*File ▸ Commit* writes the model as *Export* (or *Save As*, for a model already
in that format) would, then publishes it with every texture, PopcornFX effect
and spawned model it names into an archive that already exists: an `.mdx` into
a Warcraft III map (`.w3m`, `.w3x`), campaign (`.w3n`) or `.mpq`, an `.m3` into
a StarCraft II map (`.SC2Map`), mod (`.SC2Mod`) or `.mpq` (`--commit-mdx`,
`--commit-m3`, `--commit-path` for its place inside). A file at the same
path is replaced, and a Warcraft III map or campaign lists each file in its
`war3map.imp` / `war3campaign.imp`, so the World Editor's Import Manager keeps
it. The archive is rewritten whole, keeping a map's HM3W header, files no
`(listfile)` names, and a StarCraft II archive's HET/BET tables and MD5s. A map
the World Editor saved as a folder takes the same files loose, at the same
paths (*Commit ▸ Warcraft III Map Folder*, or the folder given to
`--commit-mdx`).

## Edit Mode

The standalone viewer also edits what it draws. A Warcraft III model (`.mdx`,
`.mdl` or a `.wem` of one) opens into a buffer with its own journal, and every
change is one undoable entry; the picture is rebuilt from the buffer, so what is
on screen is what a save writes.

Workspaces, each with its own ribbon, panel and viewport tools:

- **Nodes** — the rig: bones, helpers, attachments, colliders, emitters and
  cameras, with move and rotate gizmos, hierarchy edits and a radial wheel.
- **Mesh** — whole meshes (name, material, flags, merge, levels of detail) and
  the levels below one: **Vertex, Edge, Border and Polygon**. At those levels a
  triangle soup goes back to quads and polygons, and Extrude, Inset, Chamfer,
  Collapse, Cut, Slice, Bridge, Symmetrize and the rest work on the selection,
  previewed live before they are applied. Boolean unions, intersects or
  subtracts whole meshes, open ones (a cape, a banner) included, with the
  operands movable while the result is worked out again.
- **Skin** — weights: paint, envelopes, heat and geodesic generation, mirror,
  transfer, the classic quantizer, and the problem views.
- **Materials** — layers, textures and their previews.
- **Animations** — sequences, keys and the curve editor.
- **Profiles** — which games a document states, and what each one keeps.
- **Workshop** — bring things over from other models. Anim Transfer plays the
  animations of any model the viewer reads (`.wem`, `.mdx`, `.m3`, `.m2`, D3
  `.acr`, glTF, FBX) on this skeleton, through an editable node equivalence matched
  by name and bone role, previewed in the viewport before it is applied.
  Fracture breaks one or more meshes into pieces: shards along random cells,
  or floors, columns and bricks along planes. A blast throws them apart, a pull
  draws them in, or with no push they are let go in order and collapse. A slice
  plane is placed, turned and sized on its own, and cuts what it crosses all
  the way through: one across an arm cuts the arm alone. It sets up the pieces'
  bones, hulls and rig, and simulates them in the viewport. A skinned figure
  stays whole until it breaks: the pieces take the mesh's place at the start.
  Or the skeleton is cut with it: each piece keeps its skin on bones of its
  own, so both sides of a slash move on with the animation; a ragdoll the
  model has is cut along with it, and each side is a ragdoll of its own. The
  broken faces can take a material of their own, with their UVs packed into one
  square. For a game with no physics, it bakes the pieces into keys.
  Soft Body makes a part of the model soft and gives it effects: Inflate, Bulge,
  Jiggle, Wobble, Blobify, Drip, Squash & stretch, Melt and Ripple. The part is
  moved by lumps (a bone itself, a copy of one, or a frame on the surface), so
  every effect is a bone animation a game can play; a bake keys them, and an
  export writes the lumps as bones. A Drip's strands are bones and a small mesh
  the effect adds. A rigid part worn on the body (a bracelet, a saddle) can ride
  it as one piece that never stretches. A Jiggle takes kicks marked on its
  strip and is kept out of the model's colliders, and a Bulge can come from
  where a collider presses, or travel down a line drawn over the surface, with
  lumps of its own along it. A Drip's sites can be placed by hand in the view.
  Physics ▸ Simulate plays the soft bodies with the rest, before a clip is
  baked.

An AI agent can do the same through the editor's **MCP server**: Claude Code,
Claude Desktop, Cursor or VS Code model, unwrap, rig, skin, animate, texture and
give physics to the open model (or one of their own), each call one undo step.
Setup, the tools and the security model are in [MCP.md](MCP.md).

Levels of detail are not kept in a document: an `.mdx` import drops them, and an
export generates the ladder from the base level when it is asked to. The design
documents (`EDIT_MODE_*.md`, `WEM_DESIGN.md`) carry the contracts and the
reverse-engineering each rule came from.

## Building

### Quick start (Windows / MSVC)

```
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release --target WhiteoutFlakesStandalone
```

The viewer lands at `build/standalone/Release/WhiteoutFlakes.exe`.

### Web viewer (Emscripten / WebGPU)

```
emcmake cmake -S . -B build-web -G Ninja
cmake --build build-web --target wf_web
python tools/web_viewer/serve_nocache.py 8080   # then open http://localhost:8080
```

### Other toolchains

| Toolchain | Tested |
| --- | --- |
| MSVC 2022 | ✓ (primary) |
| Clang 21 (LLVM) + Ninja | ✓ |
| MinGW UCRT64 + Ninja | ✓ |
| GCC 15 (Linux) + Ninja | ✓ via CI |
| AppleClang 15 (macOS 13.3+) | ✓ first-class — Metal backend, universal (arm64 + x86_64), signed `.dmg` |
| Emscripten 4.0.10+ + emdawnwebgpu | ✓ web viewer build (`-DEMSCRIPTEN=ON`) |

### Useful CMake options

| Option | Default | Purpose |
| --- | --- | --- |
| `WDX_ENABLE_M2`                | `ON`  | World of Warcraft `.m2` support. |
| `WDX_ENABLE_M3`                | `ON`  | StarCraft II / Heroes `.m3` support. |
| `WDX_ENABLE_D3`                | `ON`  | Diablo III actor support. |
| `WDX_ENABLE_D2R`               | `ON`  | Diablo II Resurrected support. |
| `WDX_ENABLE_PHYSICS`           | `ON`  | Snowball rigid-body and cloth simulation (needs M2 or M3). |
| `WDX_BUILD_WC3_SHADERS`        | `OFF` | Run slangc and rebuild the BLS bundles from `externals/Wc3Shaders/`. |
| `WDX_USE_PREBUILT_SHADERS`     | auto  | Use the committed `prebuilt/shaders/` pack. |
| `WDX_ENABLE_TRACY`             | `ON`  | Link the Tracy profiler client. |
| `WDX_ENABLE_IMGUI`             | `ON`  | Engine-side BLS-backed Dear ImGui adapter + GLFW/Win32 frontends. |
| `WDX_ENABLE_MESHOPT`           | `ON`  | Generate levels of detail at `.mdx` export (fetches meshoptimizer). |
| `WDX_ENABLE_XATLAS`            | `ON`  | Chart meshes for UV unwrapping (fetches xatlas). |
| `WDX_ENABLE_SATSUMA`           | `ON`  | The exact quad-count solver for Retopologize (fetches libSatsuma, LEMON, libTimekeeper; built with exceptions). Off falls back to a coarser built-in solver. |
| `WDX_ENABLE_MCP`               | `ON`  | The editor's MCP server for AI agents (viewer only; fetches cpp-httplib). See [MCP.md](MCP.md). |
| `WDX_ENABLE_LUA`               | `ON`  | The MCP server's `script_run`: Lua 5.4 scripts over the editor's commands (viewer only; fetches Lua). |
| `WDX_VIEWER_PCH`               | `ON` with MSVC, else `OFF` | Precompile the STL and Dear ImGui for the viewer and its edit layer. Build time only; see [COMPILE_TIME_PLAN.md](COMPILE_TIME_PLAN.md). |
| `WDX_BUILD_MAX_PLUGIN`         | `OFF` | Build the 3ds Max plugin (Windows; needs `-DMAX_VERSION=<year>`). |
| `WDX_BUILD_CASC_SERVER`        | `OFF` | Build `wf_casc_server` — local dev replacement for Hive's CASC delivery. |
| `WDX_BUILD_TESTS`              | `OFF` | Build the Catch2 unit tests under `tests/`. |

The five options that fetch a third-party library record their licences in
[THIRD-PARTY.md](THIRD-PARTY.md); nothing is vendored.

Warcraft III rendering is unaffected by the other games' toggles; configure with
`-DWDX_ENABLE_M2=OFF -DWDX_ENABLE_M3=OFF -DWDX_ENABLE_D3=OFF -DWDX_ENABLE_D2R=OFF` for a
WC3-only build.

## Tests

The `tests/` suite covers the headless engine — format adapters and skinning for
every game, animation math and blending, the particle and ribbon simulations,
surface classification, storage rules, path and texture-format policy. No GPU,
window or game archive is needed:

```
cmake -S . -B build -DWDX_BUILD_TESTS=ON
cmake --build build --config Release --target wdx_tests --parallel
ctest --test-dir build --build-config Release --output-on-failure
```

`cmake --build build --target check` does the last two in one go. Each
`TEST_CASE` registers as its own CTest test, so `ctest -R <name>` filters. The
AppVeyor Windows job runs the suite on every build.

## Packaging

Prebuilt artifacts come from [GitHub Actions](.github/workflows/):
`linux-appimage.yml` produces `WhiteoutFlakes-linux-x86_64.AppImage` (Ubuntu
22.04, GCC 15, LunarG SDK), and `macos-dmg.yml` produces
`WhiteoutFlakes-macos-universal.dmg` (built on macOS 15, universal arm64 + x86_64, native Metal with
Vulkan-via-MoltenVK also linked for backend comparison, ad-hoc signed).

## Project layout

```
src/
  gfx/          Backend-agnostic graphics interface; D3D11 / D3D12 /
                Vulkan / Metal / WebGPU implementations.
  io/           Format adapters — mdx, m2/, m3/, d3/, d2r/ — plus image loaders,
                WoW client-DB tables (wow/) and CASC/MPQ storage (storage/).
  renderer/     Engine: pipeline, scene, BLS shader cache, particles,
                ribbons, shadow / IBL / GTAO / DoF services, cornflakes
                (Reforged effects), physics/snowball (Domino re-impl).
    profiles/   One directory per game: wc3/, wow/, sc2_heroes/, diablo3/,
                diablo2r/.
  public_api/   Stable C++ ABI used by external hosts (ActorView, etc.).

tools/          Hosts — editor/, model_explorer/, max_plugin/,
                web_viewer/, and common/ host utilities.
tests/          Catch2 unit tests for the headless engine.
externals/      Submodules: WhiteoutLib (formats, CASC/MPQ, client DBs),
                Wc3Shaders, CornsyrupLib (builds PopcornFX effects),
                GLFW, Dear ImGui, cubeb, Tracy, nativefiledialog-extended.
prebuilt/       Pre-compiled BLS shader pack + warmed-up PSO trace.
guide/          The viewer's guide, as sources: scripts/guide.py builds
                resources/guide/ (staged beside the exe) and GUIDE.md.
packaging/      Linux .desktop + macOS Info.plist template.
```

## Status

Active development. Warcraft III is feature-complete for classic and Reforged
content; the other games render textured, animated and simulated content
and are still gaining coverage.

## License

See [`LICENSE`](LICENSE) for project terms and
[`LICENSE-AI.md`](LICENSE-AI.md) for the AI-tooling disclosure.
WhiteoutFlakes bundles third-party libraries under their own licenses; consult
each submodule under [`externals/`](externals/).

> *Warcraft III, World of Warcraft, StarCraft II, Heroes of the Storm,
> Diablo III and Diablo II Resurrected are trademarks of Blizzard Entertainment, Inc. WhiteoutFlakes is
> an independent project not affiliated with or endorsed by Blizzard. The
> renderer reads only assets the user already owns.*
