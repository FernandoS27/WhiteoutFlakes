<p align="center">
  <img src="resources/WhiteoutFlakes.png" alt="WhiteoutFlakes" width="320">
</p>

<h1 align="center">WhiteoutFlakes</h1>

<p align="center">
  View, edit and convert the 3D models of Blizzard's games:<br>
  Warcraft III, World of Warcraft, StarCraft II, Heroes of the Storm,
  Diablo III and Diablo II: Resurrected.
</p>

<p align="center">
  <a href="guide/markdown/edit-mode.md">User guide</a> ·
  <a href="guide/markdown/tutorials.md">Tutorials</a> ·
  <a href="#building-from-source">Build</a> ·
  <a href="https://discord.gg/4cvEDPMGn3">Discord</a>
</p>

<p align="center">
  <img src="resources/screenshots/animated_01.webp" alt="A rock golem wreathed in green fire, animated in WhiteoutFlakes+" width="640">
</p>

**WhiteoutFlakes+** is a desktop app for Windows, macOS and Linux. It opens
models straight from your game installs and draws them as their games do: the
same materials, lighting, animations, particles and physics. Warcraft III,
StarCraft II and Heroes of the Storm models can be edited and exported back to
files the game reads. A model from any of the six games can be converted to
another game's format, or to glTF, FBX or OBJ.

The app is built on **WhiteoutFlakes**, a C++20 rendering library with
Direct3D 12, Direct3D 11, Vulkan, Metal and WebGPU backends. The library also
runs a 3ds Max plugin and a web viewer.

## Features

- **Faithful to each game.** Every game has its own render path: Reforged's
  PBR and PopcornFX effects, World of Warcraft's 12.1 zone lighting and
  buildings, StarCraft II's materials and lens flares, Diablo III's bloom.
- **Reads your installs.** Games are found automatically and read from their
  CASC or MPQ archives, which the Storage Explorer lets you browse. Loose files
  open too.
- **A full model editor.** Model, unwrap, rig, skin, animate with IK, and set
  up materials, effects and physics. Every change can be undone.
  See [Edit Mode](#edit-mode).
- **Converts between games.** Export any model as a Warcraft III `.mdx` or a
  StarCraft II / Heroes `.m3`. Its effects are rebuilt for the target, and its
  physics is baked into keys for a game that has none.
- **Publishes to maps.** *File ▸ Commit* puts a model and everything it uses
  into a Warcraft III map or a StarCraft II map or mod.
- **Exports for 3D printing.** The pose on screen becomes one closed solid, in
  full colour or split into filaments.
- **Works with AI agents.** A built-in MCP server lets Claude Code, Claude
  Desktop, Cursor or VS Code edit the open model. Each call is one undo step.
- **In 11 languages.** The interface and the guide are in English, Spanish,
  German, French, Italian, Brazilian Portuguese, Russian, Simplified and
  Traditional Chinese, Japanese and Korean.

## Preview

<table>
  <tr>
    <td><img src="resources/screenshots/animated_10.webp" alt="Deckard Cain, animated" width="400"></td>
    <td><img src="resources/screenshots/animated_11.webp" alt="Tyrael with animated wings of light" width="400"></td>
  </tr>
</table>

<details>
<summary><b>More</b></summary>

<table>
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

## Supported games

| Game | Files | Materials | Animations | Physics | Effects | Edit Mode |
| --- | --- | :-: | :-: | :-: | :-: | :-: |
| Warcraft III (classic and Reforged) | `.mdx` `.mdl` `.blp` | ✓ | ✓ | — | ✓ | ✓ |
| World of Warcraft | `.m2` `.wmo` `.skin` `.phys` `.blp` | ✓ | ✓ | ✓ | ✓ | Export only |
| StarCraft II | `.m3` `.m3a` `.dds` | ✓ | ✓ | ✓ | ✓ | ✓ |
| Heroes of the Storm | `.m3` `.m3a` `.dds` | ✓ | ✓ | ✓ | ✓ | ✓ |
| Diablo III | `.acr` `.app` `.tex` | ✓ | ✓ | ✓ | ✓ | Export only |
| Diablo II: Resurrected | unit `.json` `.model` `.texture` `.particles` | Partial | ✓ | Not yet | Partial | Export only |

- *Export only* means the model can be viewed and exported, but not edited.
  Its export can then be edited.
- Warcraft III has no physics of its own. The editor bakes a simulation into
  animation keys, which the game plays.
- Diablo II: Resurrected is new in 3.2.0. Its materials are close to the game's
  but do not use its own shader yet.
- Diablo IV and Overwatch are planned.

## Edit Mode

*Edit Model* turns the open model into a document you can change. Every change
is one step of *Undo*. The view is drawn from the document, so what you see is
what gets saved.

Edit Mode works on Warcraft III, StarCraft II and Heroes of the Storm models,
on glTF, FBX and OBJ files, and on new models (*File ▸ New Model*). *Save*
writes the editor's own `.wem` document. *Export* writes the file the game
reads.

<table>
  <tr>
    <td><img src="resources/screenshots/editor_05.png" alt="The Mesh workspace: a polygon loop selected on a high-detail head" width="420"><br><sub><b>Mesh</b>: polygon modelling on a Reforged model</sub></td>
    <td><img src="resources/screenshots/editor_02.png" alt="The Mesh workspace: polygons selected on a StarCraft II vehicle" width="420"><br><sub><b>Mesh</b>: a StarCraft II model at polygon level</sub></td>
  </tr>
  <tr>
    <td><img src="resources/screenshots/editor_03.png" alt="The Nodes workspace: a knight's skeleton and a collision sphere" width="420"><br><sub><b>Nodes</b>: bones, helpers and collision shapes</sub></td>
    <td><img src="resources/screenshots/editor_08.png" alt="The UV workspace: the UV Editor beside the model" width="420"><br><sub><b>UV</b>: seams, unwrapping and packing</sub></td>
  </tr>
  <tr>
    <td><img src="resources/screenshots/editor_07.png" alt="The Materials workspace: a StarCraft II material and its preview sphere" width="420"><br><sub><b>Materials</b>: a StarCraft II material on a live preview</sub></td>
    <td><img src="resources/screenshots/editor_06.png" alt="The Physics workspace: a ragdoll's bodies and its bake timeline" width="420"><br><sub><b>Physics</b>: a ragdoll baked into a death animation</sub></td>
  </tr>
  <tr>
    <td><img src="resources/screenshots/editor_04.png" alt="The Effects workspace: a green PopcornFX effect playing on a grid" width="420"><br><sub><b>Effects</b>: a Reforged PopcornFX effect on its own stage</sub></td>
    <td><img src="resources/screenshots/editor_01.png" alt="The Animations workspace: curve editor, timeline and IK panel" width="420"><br><sub><b>Animations</b>: timeline, curve editor and limb IK</sub></td>
  </tr>
</table>

| Workspace | What it does |
| --- | --- |
| **Mesh** | Models at vertex, edge, border and polygon level: extrude, inset, bridge, cut, symmetrize, boolean, retopologize. |
| **Nodes** | Bones, helpers, attachments, lights, cameras, emitters and collision shapes. Repose a model or stand it in a T-pose. |
| **UV** | Marks seams, unwraps, straightens and packs, by hand or with a one-press quick unwrap. |
| **Normals** | Sets hard and soft edges and smoothing groups, and rebuilds tangents. |
| **Skin** | Generates weights automatically, then paints, mirrors and transfers them. |
| **Materials** | Edits layers, textures and blend modes on a live preview, and animates textures. |
| **Physics** | Sets up ragdolls, cloth and force fields, and bakes them into keys. |
| **Effects** | Edits particles, ribbons and effects, each playing alone on a stage. |
| **Animations** | A timeline and curve editor, with limb, spline and aim IK, saved poses and sequences. |
| **Profiles** | Gives one model a material set per target: Warcraft III Classic, Reforged and Definitive Edition, StarCraft II, Heroes of the Storm, or Generic. |
| **Workshop** | Does a whole job in one press: Anim Transfer, Anim Layers, Track Sets, Fracture, Soft Body, Reduce Keys, Reduce Bones, Scene Merger, Scene Rescaler, Extents and Portrait Maker. |

*Help ▸ Guide* (<kbd>F1</kbd>) opens an illustrated guide with a chapter for
each workspace and step-by-step tutorials. You can also
[read it here](guide/markdown/edit-mode.md).

## Import and export

| Format | Open | Export |
| --- | :-: | :-: |
| Warcraft III `.mdx` / `.mdl` | ✓ | `.mdx` |
| StarCraft II and Heroes `.m3` | ✓ | ✓ |
| Editor document `.wem` | ✓ | ✓ |
| glTF `.glb` / `.gltf` | ✓ | ✓ |
| FBX, binary and ASCII 7.1–7.7 | ✓ | ✓ |
| OBJ + MTL | ✓ | ✓ |
| 3D printing: GLB, 3MF, OBJ | | ✓ |
| Animation frames, sprite sheets, animated WebP | | ✓ |

- **Between games.** Exporting to another game's format converts the model.
  Materials are restated for the target. Reforged's PopcornFX effects become
  StarCraft II particles, and StarCraft II and Diablo III particles become
  PopcornFX effects for Reforged. A report lists what could not be converted.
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

## Other tools

- **[3ds Max plugin](tools/max_plugin/)**: the renderer inside 3ds Max, next to
  the modeller, with materials that reload as you change them.
- **[Web viewer](tools/web_viewer/)**: a WebGPU build that runs in the browser,
  with assets from a local folder or Hive Workshop's CASC mirror.
- **[Model Explorer](tools/model_explorer/)**: a storage browser that shows a
  live thumbnail of every model.
- **[Bindings](bindings/)**: a C ABI and Rust crates for embedding the
  renderer in other programs.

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

### Platforms

| Platform | Graphics backends | Toolchains |
| --- | --- | --- |
| Windows | Direct3D 12 (default), Direct3D 11, Vulkan | MSVC 2022 (primary), Clang 21 + Ninja, MinGW UCRT64 + Ninja |
| macOS 13.3+ | Metal (default), Vulkan through MoltenVK | AppleClang 15, universal arm64 + x86_64 |
| Linux | Vulkan | GCC 15 + Ninja |
| Browser | WebGPU | Emscripten 4.0.10+ with emdawnwebgpu |

The shaders are written in Slang and compiled for every backend. A prebuilt
pack in [`prebuilt/shaders/`](prebuilt/shaders) lets a fresh clone render
without the Slang toolchain.

<details>
<summary><b>CMake options</b></summary>

| Option | Default | Purpose |
| --- | --- | --- |
| `WDX_ENABLE_M2` | `ON` | World of Warcraft `.m2` / `.wmo` support. |
| `WDX_ENABLE_M3` | `ON` | StarCraft II / Heroes `.m3` support. |
| `WDX_ENABLE_D3` | `ON` | Diablo III actor support. |
| `WDX_ENABLE_D2R` | `ON` | Diablo II: Resurrected support. |
| `WDX_ENABLE_PHYSICS` | `ON` | Rigid-body and cloth simulation (needs M2 or M3). |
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
| `WDX_BUILD_MAX_PLUGIN` | `OFF` | Build the 3ds Max plugin (Windows; needs `-DMAX_VERSION=<year>`). |
| `WDX_BUILD_C_BINDINGS` | `OFF` | Build `whiteoutflakes_native`, the C ABI for language bindings. |
| `WDX_BUILD_C_STATIC` | `OFF` | Also build its static library (needs `WDX_BUILD_C_BINDINGS`). |
| `WDX_BUILD_CASC_SERVER` | `OFF` | Build `wf_casc_server`, a local stand-in for Hive's CASC mirror. |
| `WDX_BUILD_TESTS` | `OFF` | Build the Catch2 unit tests under `tests/`. |

Options that fetch a third-party library record its licence in
[THIRD-PARTY.md](THIRD-PARTY.md); nothing is vendored. For a Warcraft III-only
build, configure with `-DWDX_ENABLE_M2=OFF -DWDX_ENABLE_M3=OFF
-DWDX_ENABLE_D3=OFF -DWDX_ENABLE_D2R=OFF`.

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
src/gfx/        Graphics interface and its D3D11, D3D12, Vulkan, Metal and WebGPU backends
src/io/         Format adapters, image loaders, CASC/MPQ storage
src/renderer/   The engine: pipeline, scene, particles, physics, one profile per game
tools/          The app (editor/), Model Explorer, 3ds Max plugin, web viewer
bindings/       C ABI and Rust crates
tests/          Catch2 tests for the headless engine
guide/          The user guide's sources (built by scripts/guide.py)
prebuilt/       Prebuilt shader pack
externals/      Submodules: WhiteoutLib, Wc3Shaders, GLFW, Dear ImGui, cubeb, Tracy, ...
```

To contribute, read [CONTRIBUTING.md](CONTRIBUTING.md).

## License

See [`LICENSE`](LICENSE) for the project's terms and
[`LICENSE-AI.md`](LICENSE-AI.md) for the AI-tooling disclosure. Third-party
libraries keep their own licences: see [THIRD-PARTY.md](THIRD-PARTY.md) and
each submodule under [`externals/`](externals/).

> *Warcraft III, World of Warcraft, StarCraft II, Heroes of the Storm,
> Diablo III and Diablo II: Resurrected are trademarks of Blizzard
> Entertainment, Inc. WhiteoutFlakes is an independent project, not affiliated
> with or endorsed by Blizzard. It reads only assets you already own.*
