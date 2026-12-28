<p align="center">
  <img src="resources/WhiteoutFlakes.png" alt="WhiteoutFlakes" width="320">
</p>

<h1 align="center">WhiteoutFlakes</h1>

<p align="center">
  A real-time rendering library for the 3D models of Blizzard's games:<br>
  Warcraft III, World of Warcraft, StarCraft II, Heroes of the Storm,
  Diablo III, Diablo II: Resurrected, Diablo IV and Overwatch.
</p>

<p align="center">
  <a href="#the-library">Library</a> ·
  <a href="#whiteoutflakes-viewer-and-editor">Editor</a> ·
  <a href="#web-viewer">Web viewer</a> ·
  <a href="guide/markdown/edit-mode.md">User guide</a> ·
  <a href="https://discord.gg/4cvEDPMGn3">Discord</a>
</p>

<p align="center">
  <img src="resources/screenshots/animated_01.webp" alt="A rock golem wreathed in green fire, rendered by WhiteoutFlakes" width="640">
</p>

**WhiteoutFlakes** is a C++20 rendering library. It reads the native models,
textures, effects and archives of eight Blizzard games and draws them as each
game does, with the same materials, lighting, animation, particles and physics.
It renders through Direct3D 12, Direct3D 11, Vulkan, Metal or WebGPU. Other
programs can embed it from C++, C, Rust or JavaScript.

This repository also contains the programs built on the library:

- **[WhiteoutFlakes+](#whiteoutflakes-viewer-and-editor)**: a model viewer and
  editor for Windows, macOS and Linux.
- **[Web viewer](#web-viewer)**: the library compiled to WebAssembly, running
  in the browser on WebGPU.
- **[3ds Max plugin and Model Explorer](#other-tools)**.

## Preview

<table>
  <tr>
    <td><img src="resources/screenshots/animated_12.webp" alt="Lilith from Diablo IV walking, her torn robe moving with her" width="400"></td>
    <td><img src="resources/screenshots/animated_13.webp" alt="Reinhardt from Overwatch running with his hammer in both hands" width="400"></td>
  </tr>
</table>

<details>
<summary><b>More</b></summary>

<table>
  <tr>
    <td><img src="resources/screenshots/animated_10.webp" alt="Deckard Cain, animated" width="400"></td>
    <td><img src="resources/screenshots/animated_11.webp" alt="Tyrael with animated wings of light" width="400"></td>
  </tr>
  <tr>
    <td><img src="resources/screenshots/animated_02.webp" alt="Zeratul swinging a green warp blade" width="400"></td>
    <td><img src="resources/screenshots/animated_06.webp" alt="A Mutalisk in flight" width="400"></td>
  </tr>
  <tr>
    <td><img src="resources/screenshots/animated_05.webp" alt="Malthael with smoke-like wings" width="400"></td>
    <td><img src="resources/screenshots/animated_08.webp" alt="A warrior in gold armour holding a glowing sword" width="400"></td>
  </tr>
  <tr>
    <td><img src="resources/screenshots/animated_04.webp" alt="A void creature with particle effects" width="400"></td>
    <td><img src="resources/screenshots/animated_03.webp" alt="A character with its physics bodies drawn over it" width="400"></td>
  </tr>
  <tr>
    <td><img src="resources/screenshots/animated_07.webp" alt="A dwarf rifleman with a cloth cape" width="400"></td>
    <td><img src="resources/screenshots/animated_09.webp" alt="A murloc on a transparent background" width="400"></td>
  </tr>
</table>

</details>

## The library

- **Faithful to each game.** Each game has its own render profile (pass order,
  render targets, colour space, world scale) and shading model: Reforged's PBR
  and PopcornFX effects, World of Warcraft's 12.1 zone lighting and buildings,
  StarCraft II's materials and lens flares, Diablo III's bloom, Diablo IV's
  weathers.
- **Reads the games' own data.** Each file format has an adapter. CASC and MPQ
  storage reads the files straight from an install.
- **Animation, effects and physics.** Skinning and animation blending,
  particles and ribbons, a PopcornFX runtime, and rigid-body and cloth
  simulation.
- **Host-agnostic.** The engine never sees a window or a graphics API's
  handles: every backend sits behind one device interface. The host program
  drives the camera, input and UI.

### Supported games

| Game | Files | Materials | Animations | Physics | Effects |
| --- | --- | :-: | :-: | :-: | :-: |
| Warcraft III (classic and Reforged) | `.mdx` `.mdl` `.pkb` `.blp` | ✓ | ✓ | — | ✓ |
| World of Warcraft | `.m2` `.wmo` `.skin` `.phys` `.blp` | ✓ | ✓ | ✓ | ✓ |
| StarCraft II | `.m3` `.m3a` `.dds` | ✓ | ✓ | ✓ | ✓ |
| Heroes of the Storm | `.m3` `.m3a` `.dds` | ✓ | ✓ | ✓ | ✓ |
| Diablo III | `.acr` `.app` `.tex` | ✓ | ✓ | ✓ | ✓ |
| Diablo II: Resurrected | unit `.json` `.model` `.texture` `.particles` | Partial | ✓ | Not yet | Partial |
| Diablo IV | `.acr` `.app` `.ani` `.prt` `.tex` | ✓ | ✓ | ✓ | ✓ |
| Overwatch | heroes, skins, models and textures of the installed game | Partial | ✓ | Partial | Not yet |

- Warcraft III has no physics of its own. The editor can bake a simulation
  into animation keys, which the game plays.
- Diablo II: Resurrected characters open whole, put together from their parts as
  the game does it. The materials are close to the game's but do not use its own
  shader yet.
- Diablo IV files open from the installed game. Ragdolls, hanging parts and
  cloth are simulated; objects that break apart are not.
- Overwatch heroes, skins and models open from the installed game with their
  weapons, animations and moving cloth. The materials are close to the game's
  but do not use its own shaders, and its effects are not drawn.

The guide has [a page for each game](guide/markdown/games.md): which files
open, what can be set, and what is still missing.

### Using the library

| Language | Package | Notes |
| --- | --- | --- |
| C++ | The `WhiteoutFlakesLib` CMake target | The public API is in [`include/whiteout/flakes/`](include/whiteout/flakes/). `Renderer` owns the scene, and an `ActorView` drives each loaded model. |
| C | `whiteoutflakes_native` (`-DWDX_BUILD_C_BINDINGS=ON`) | A C ABI generated from the C++ headers, in [`bindings/c/`](bindings/c/). |
| Rust | [`whiteoutflakes`](https://crates.io/crates/whiteoutflakes) on crates.io | Builds the engine from source with CMake. Covers Warcraft III models. |
| JavaScript | [`whiteout-js-viewer`](https://www.npmjs.com/package/whiteout-js-viewer) on npm | The WebAssembly build behind a viewer API. See [Web viewer](#web-viewer). |

### Platforms

| Platform | Graphics backends | Toolchains |
| --- | --- | --- |
| Windows | Direct3D 12 (default), Direct3D 11, Vulkan | MSVC 2022 (primary), Clang 21 + Ninja, MinGW UCRT64 + Ninja |
| macOS 13.3+ | Metal (default), Vulkan through MoltenVK | AppleClang 15, universal arm64 + x86_64 |
| Linux | Vulkan | GCC 15 + Ninja |
| Browser | WebGPU | Emscripten 4.0.10+ with emdawnwebgpu |

The Windows releases are built to start on Windows 7 SP1 and later.

The shaders are written in Slang and compiled for every backend. A prebuilt
pack in [`prebuilt/shaders/`](prebuilt/shaders) lets a fresh clone render
without the Slang toolchain.

## WhiteoutFlakes+: viewer and editor

WhiteoutFlakes+ is the library's desktop app, for Windows, macOS and Linux. It
opens models straight from your game installs, then edits, converts and
exports them.

- **Reads your installs.** Games are found automatically and read from their
  CASC or MPQ archives. The Storage Explorer lists them by folder, or sorted by
  what they are: heroes, monsters, items. Loose files open too.
- **Dresses characters.** The Wardrobe puts the games' own armour, weapons, sets
  and dyes on the players of World of Warcraft, Diablo II: Resurrected,
  Diablo III and Diablo IV, and saves the outfits by name.
- **A full model editor.** Model, unwrap, rig, skin, animate with IK, and set
  up materials, effects and physics. Every change can be undone.
  See [Edit Mode](#edit-mode).
- **Converts between games.** Export any model as a Warcraft III `.mdx` or a
  StarCraft II / Heroes `.m3`, Diablo IV's and Overwatch's included. Materials
  are remade for the target, and physics can be baked into keys.
- **Publishes to maps.** *File ▸ Commit* puts a model and everything it uses
  into a Warcraft III map or a StarCraft II map or mod.
- **Exports for 3D printing.** The pose on screen becomes one closed solid, in
  full colour or split into filaments.
- **Works with AI agents.** A built-in MCP server lets Claude Code, Claude
  Desktop, Cursor or VS Code edit the open model. Each call is one undo step.
- **In 11 languages.** The interface and the guide are in English, Spanish,
  German, French, Italian, Brazilian Portuguese, Russian, Simplified and
  Traditional Chinese, Japanese and Korean. A language pack adds another to the
  interface.
- **Updates itself.** On Windows, *Help ▸ Check for Updates* downloads the
  newest release and installs it as the viewer closes, and can check at every
  start. On macOS and Linux it opens the releases page.

### Edit Mode

*Edit Model* turns the open model into a document you can change. Every change
is one step of *Undo*. The view is drawn from the document, so what you see is
what gets saved.

Edit Mode works on Warcraft III, StarCraft II and Heroes of the Storm models,
on glTF, FBX and OBJ files, and on new models (*File ▸ New Model*). World of
Warcraft, Diablo II: Resurrected, Diablo III, Diablo IV and Overwatch models can
be viewed and exported but not edited; the exported file can be.
*Save* writes the editor's own `.wem` document.
*Export* writes the file the game reads.

<table>
  <tr>
    <td><img src="resources/screenshots/editor_05.png" alt="The Mesh workspace: a jet modelled between three reference pictures" width="420"><br><sub><b>Mesh</b>: modelling over reference planes, with symmetry on</sub></td>
    <td><img src="resources/screenshots/editor_02.png" alt="The Mesh workspace: polygons selected on a StarCraft II vehicle" width="420"><br><sub><b>Mesh</b>: a StarCraft II model at polygon level</sub></td>
  </tr>
  <tr>
    <td><img src="resources/screenshots/editor_03.png" alt="The Nodes workspace: a knight's skeleton and a collision sphere" width="420"><br><sub><b>Nodes</b>: bones, helpers and collision shapes</sub></td>
    <td><img src="resources/screenshots/editor_08.png" alt="The UV workspace: the UV Editor beside the model" width="420"><br><sub><b>UV</b>: seams, unwrapping and packing</sub></td>
  </tr>
  <tr>
    <td><img src="resources/screenshots/editor_07.png" alt="The Materials workspace: a StarCraft II vehicle and the layers of one of its materials" width="420"><br><sub><b>Materials</b>: the layers of a StarCraft II material</sub></td>
    <td><img src="resources/screenshots/editor_06.png" alt="The Physics workspace: a ragdoll's bodies and its bake timeline" width="420"><br><sub><b>Physics</b>: a ragdoll baked into a death animation</sub></td>
  </tr>
  <tr>
    <td><img src="resources/screenshots/editor_04.png" alt="The Effects workspace: a green PopcornFX effect playing on a grid" width="420"><br><sub><b>Effects</b>: a Reforged PopcornFX effect on its own stage</sub></td>
    <td><img src="resources/screenshots/editor_01.png" alt="The Animations workspace: curve editor, timeline and IK panel" width="420"><br><sub><b>Animations</b>: timeline, curve editor and limb IK</sub></td>
  </tr>
</table>

| Workspace | What it does |
| --- | --- |
| **Mesh** | Models at vertex, edge, border and polygon level: extrude, inset, bevel, bridge, cut, boolean, retopologize, with live symmetry, soft selection and reference planes. |
| **Nodes** | Bones, helpers, attachments, lights, cameras, emitters and collision shapes. Repose a model or stand it in a T-pose. |
| **UV** | Marks seams, unwraps, straightens and packs, by hand or with a one-press quick unwrap. |
| **Normals** | Sets hard and soft edges and smoothing groups, and rebuilds tangents. |
| **Skin** | Generates weights automatically, then paints, mirrors and transfers them. |
| **Materials** | Edits layers, textures and blend modes on a live preview, and animates textures. |
| **Physics** | Sets up ragdolls, cloth and force fields, and bakes them into keys. |
| **Effects** | Edits particles, ribbons and effects, each playing alone on a stage. |
| **Animations** | A timeline and curve editor, with limb, spline and aim IK, saved poses and sequences. |
| **Profiles** | Gives one model a material set per target: Warcraft III Classic, Reforged and Definitive Edition, StarCraft II, Heroes of the Storm, or Generic. |
| **Workshop** | Does a whole job in one press: Anim Transfer, Track Sets, Pose Stages, Anim Layers, Reduce Keys, Fit Curves, Soft Body, Scene Rescaler, Scene Merger, Fracture, Extents, Reduce Bones and Portrait Maker. |

*Help ▸ Guide* (<kbd>F1</kbd>) opens an illustrated guide with a chapter for
each workspace and [step-by-step tutorials](guide/markdown/tutorials.md). You
can also [read it here](guide/markdown/edit-mode.md).

### Import and export

| Format | Open | Export |
| --- | :-: | :-: |
| Warcraft III `.mdx` / `.mdl` | ✓ | `.mdx` |
| StarCraft II and Heroes `.m3` | ✓ | ✓ |
| Editor document `.wem` | ✓ | ✓ |
| glTF `.glb` / `.gltf` | ✓ | ✓ |
| FBX, binary and ASCII 7.1–7.7 | ✓ | ✓ |
| OBJ + MTL | ✓ | ✓ |
| 3D printing: 3MF, STL, GLB, OBJ, PLY | | ✓ |
| Animation frames, sprite sheets, animated WebP | | ✓ |

- **Between games.** Exporting to another game's format converts the model.
  Models from every supported game export to `.mdx`, `.m3`, `.wem`, glTF, FBX
  and OBJ. Materials are restated for the target. Reforged's PopcornFX effects
  become StarCraft II particles, and World of Warcraft, StarCraft II and Diablo
  III particles become PopcornFX effects for Reforged. The effects of Diablo
  II: Resurrected and Diablo IV are not exported yet. A report lists what could
  not be converted.
- **glTF, FBX and OBJ** carry the skeleton, skin and animations (OBJ is a
  static mesh). They are checked against 3ds Max and Blender reading the same
  files.
- **Commit.** *File ▸ Commit* writes a model, with every texture, effect and
  spawned model it uses, into a Warcraft III map, campaign or MPQ, or into a
  StarCraft II map, mod or MPQ. A Warcraft III map lists each file in its
  imports, so the World Editor's Import Manager keeps it.
- **Command line.** Exports also run without the window: `--export-mdx`,
  `--export-m3`, `--export-gltf`, `--export-fbx`, `--export-obj`,
  `--commit-mdx`, `--commit-m3`, and more.

## Web viewer

The web viewer is the library compiled to WebAssembly, drawing through WebGPU
in Chromium 113+ or a recent Firefox or Safari. It opens Warcraft III and
StarCraft II, Heroes of the Storm and World of Warcraft models, and standalone
Reforged PopcornFX effects. FrostFaceLib plays facial animations. Assets come
from a local folder or from Hive Workshop's CASC mirror.

- [`whiteout-js-viewer`](packages/whiteout-js-viewer/) is the npm package for
  your own pages: a viewer API and an optional ready-made UI.
- [`tools/web_viewer/`](tools/web_viewer/) is the demo page.

The [build steps](#building-from-source) are below.

## Other tools

- **[3ds Max plugin](tools/max_plugin/)**: the renderer inside 3ds Max, next to
  the modeller, with materials that reload as you change them.
- **[Model Explorer](tools/model_explorer/)**: a storage browser that shows a
  live thumbnail of every model.

## Building from source

Clone with submodules:

```
git clone --recursive https://github.com/FernandoS27/WhiteoutFlakes.git
```

**Windows (MSVC):**

```
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release --target WhiteoutFlakesStandalone
```

The app is written to `build/standalone/WhiteoutFlakes.exe`, with its shaders,
fonts, languages and guide beside it.

**Linux and macOS:**

```
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --target WhiteoutFlakesStandalone
```

Linux needs the Vulkan SDK and the X11/Wayland, ALSA/PulseAudio and GTK 3
development packages. [`linux-appimage.yml`](.github/workflows/linux-appimage.yml)
and [`macos-dmg.yml`](.github/workflows/macos-dmg.yml) list everything they
install.

**Web (Emscripten):**

```
emcmake cmake -S . -B build-web -G Ninja
cmake --build build-web --target wf_web
python tools/web_viewer/serve_nocache.py 8080   # then open http://localhost:8080
```

<details>
<summary><b>CMake options</b></summary>

| Option | Default | Purpose |
| --- | --- | --- |
| `WDX_ENABLE_M2` | `ON` | World of Warcraft `.m2` / `.wmo` support. |
| `WDX_ENABLE_M3` | `ON` | StarCraft II / Heroes `.m3` support. |
| `WDX_ENABLE_D3` | `ON` | Diablo III actor support. |
| `WDX_ENABLE_D2R` | `ON` | Diablo II: Resurrected support. |
| `WDX_ENABLE_D4` | `ON` | Diablo IV support. |
| `WDX_ENABLE_OVERWATCH` | `ON` | Overwatch support. |
| `WDX_ENABLE_PHYSICS` | `ON` | Rigid-body and cloth simulation (needs M2, M3, D3 or D4). |
| `WDX_ENABLE_FACE` | `ON` | Facial animation in the desktop and web viewers when FrostFaceLib supports the toolchain. |
| `WDX_ENABLE_METAL` | `ON` on macOS | Native Metal backend (macOS only). |
| `WDX_ENABLE_WEBGPU` | `OFF` | WebGPU backend in native builds (fetches Dawn). |
| `WDX_USE_PREBUILT_SHADERS` | auto | Use the committed `prebuilt/shaders/` pack. |
| `WDX_BUILD_WC3_SHADERS` | `OFF` | Run `slangc` and rebuild the shader bundles from `externals/Wc3Shaders/`. |
| `WDX_BUILD_WC3_DEBUG_SHADERS` | `OFF` | Also build shader bundles with debug symbols (large). |
| `WDX_ENABLE_IMGUI` | `ON` | Dear ImGui integration for the hosts. |
| `WDX_ENABLE_TRACY` | `ON` | Link the Tracy profiler client. |
| `WDX_ENABLE_MESHOPT` | `ON` | Generate levels of detail at `.mdx` export (fetches meshoptimizer). |
| `WDX_ENABLE_XATLAS` | `ON` | Chart meshes for UV unwrapping (fetches xatlas). |
| `WDX_ENABLE_SATSUMA` | `ON` | Exact quad-count solver for Retopologize (fetches libSatsuma, LEMON, libTimekeeper). Off falls back to a coarser built-in solver. |
| `WDX_ENABLE_THEORA` | `ON` | Write and play Theora video textures (fetches libogg, libtheora). |
| `WDX_ENABLE_WEBP` | `ON` | Animated WebP export in the viewer (fetches libwebp). |
| `WDX_ENABLE_MCP` | `ON` | The editor's MCP server for AI agents (viewer only; fetches cpp-httplib). |
| `WDX_ENABLE_LUA` | `ON` | Lua 5.4 scripts for the MCP server's `script_run` (viewer only; fetches Lua). |
| `WDX_VIEWER_PCH` | `ON` with MSVC | Precompile the STL and Dear ImGui for the viewer. Build time only. |
| `WDX_COMPILE_JOBS` | `8` | Files each large target compiles at once with MSVC. Lower it if a build runs out of memory; `0` is one per hardware thread. |
| `WDX_TARGET_WINDOWS7` | `OFF` | Build for Windows 7 SP1 and later, as the releases are: MSVC's v143 toolset (`-T v143`), with the C runtime linked in. |
| `WDX_BUILD_MAX_PLUGIN` | `OFF` | Build the 3ds Max plugin (Windows; needs `-DMAX_VERSION=<year>`). |
| `WDX_BUILD_C_BINDINGS` | `OFF` | Build `whiteoutflakes_native`, the C ABI for language bindings. |
| `WDX_BUILD_C_STATIC` | `OFF` | Also build its static library (needs `WDX_BUILD_C_BINDINGS`). |
| `WDX_BUILD_CASC_SERVER` | `OFF` | Build `wf_casc_server`, a local stand-in for Hive's CASC mirror. |
| `WDX_BUILD_TESTS` | `OFF` | Build the Catch2 unit tests under `tests/`. |

Options that fetch a third-party library record its licence in
[THIRD-PARTY.md](THIRD-PARTY.md); nothing is vendored. For a Warcraft III-only
build, configure with `-DWDX_ENABLE_M2=OFF -DWDX_ENABLE_M3=OFF
-DWDX_ENABLE_D3=OFF -DWDX_ENABLE_D2R=OFF -DWDX_ENABLE_D4=OFF
-DWDX_ENABLE_OVERWATCH=OFF`.

</details>

### Tests

The tests cover the headless engine: every game's format adapters and
skinning, animation, particles and ribbons, storage and the editor. They need
no GPU, window or game install.

```
cmake -S . -B build -DWDX_BUILD_TESTS=ON
cmake --build build --config Release --target wdx_tests --parallel
ctest --test-dir build --build-config Release --output-on-failure
```

`cmake --build build --target check` runs the last two in one step.

### Project layout

```
include/whiteout/flakes/   The library's public C++ API
src/gfx/                   Graphics interface and its D3D11, D3D12, Vulkan, Metal and WebGPU backends
src/io/                    Format adapters, image loaders, CASC/MPQ storage
src/renderer/              The engine: pipeline, scene, particles, physics, one profile per game
bindings/                  C ABI and Rust crates
packages/                  The web viewer's npm package
tools/                     The editor app (editor/), web viewer demo, 3ds Max plugin, Model Explorer
tests/                     Catch2 tests for the headless engine
guide/                     The user guide's sources (built by scripts/guide.py)
prebuilt/                  Prebuilt shader pack
externals/                 Submodules: WhiteoutLib, Wc3Shaders, GLFW, Dear ImGui, cubeb, Tracy, ...
```

To contribute, read [CONTRIBUTING.md](CONTRIBUTING.md).

## License

See [`LICENSE`](LICENSE) for the project's terms and
[`LICENSE-AI.md`](LICENSE-AI.md) for the AI-tooling disclosure. Third-party
libraries keep their own licences: see [THIRD-PARTY.md](THIRD-PARTY.md) and
each submodule under [`externals/`](externals/).

> *Warcraft III, World of Warcraft, StarCraft II, Heroes of the Storm,
> Diablo III, Diablo II: Resurrected, Diablo IV and Overwatch are trademarks of
> Blizzard Entertainment, Inc. WhiteoutFlakes is an independent project, not affiliated
> with or endorsed by Blizzard. It reads only assets you already own.*
