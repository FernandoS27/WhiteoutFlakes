# CI, release and publishing rules

Rules for the workflows, CMake beyond a source list, releases and publishing.
[`AGENTS.md`](../../AGENTS.md) holds the rules most tasks need and says when to
read this file.

## CI & release

CI-equivalent viewer build flags (used by the workflows):
`-DWDX_BUILD_WC3_SHADERS=OFF -DWDX_USE_PREBUILT_SHADERS=ON
-DWDX_BUILD_WC3_DEBUG_SHADERS=OFF -DWDX_ENABLE_TRACY=OFF
-DWDX_BUILD_MAX_PLUGIN=OFF -DWDX_ENABLE_WEBGPU=OFF`.

- Per-OS reusable workflows in `.github/workflows/`: `windows.yml`,
  `macos-dmg.yml`, `linux-appimage.yml`. `release.yml` calls all three and
  publishes a GitHub Release (on a `v*` tag, or a manual `nightly` prerelease).
- **AppVeyor builds Linux and wasm only**, on every push (`appveyor.yml`). A
  job's 60 minutes no longer hold either build, so each is a run of parts that
  `scripts/appveyor.sh` chains: a part builds to minute `WDX_CI_STOP_MIN`, and
  the next carries on from its build folder. When the last part fails asking
  for another, add a matrix row.
- **The viewer's version is `WDX_VIEWER_VERSION`** in `CMakeLists.txt`: Help ▸
  About and the macOS bundle read it. About adds the commit (`3.0.0-gabc1234`)
  until a tag at or past the number is in reach, so the commit tagged
  `v<number>` reads the bare number. Bump it with each release.
- **The release notes are `resources/changelog.md`**, which Help ▸ What's New
  shows (`tools/editor/changelog.h` says what Markdown it reads). New work goes
  under `# Next`; name that chapter by its number (`# 4.1.0`) in the commit the
  release is tagged on, with the days it covers in the line under it.
- **Released viewers update from the releases** (Help ▸ Check for Updates,
  `tools/editor/platform/app_update.h`). Windows downloads the asset whose name
  ends `-windows-x64.zip`, checks it against GitHub's SHA-256 digest, and
  needs `WhiteoutFlakes.exe` at the zip's root; a `v*` tag is compared by its
  number, `nightly` by its commit (`--target`). Keep those, or the viewers out
  there stop updating. The zip stays Deflate for as long as viewers of 4.0.0 or
  older are to update from it; later ones read BZip2 and LZMA entries too
  (`whiteout/zip.h`). An old viewer starts the new exe with
  `--apply-update <pid> [--relaunch [files]]`, and leaves it the `.update/`
  folder `platform/update_package.h` describes, so both stay as they are.
- **Every job checks out the full history** (`fetch-depth: 0`): the version
  in the exe is `git describe` over the `v*` tags, and the updater weighs a
  release against it. A shallow clone reads as a build on its way to the
  number, which a release of that number then counts as newer than.
- **The Windows release is built for Windows 7 SP1** (`WDX_TARGET_WINDOWS7`):
  with Visual Studio 2022's toolset (`-T v143`; 2026's own libraries need
  Windows 8 or later) and the C runtime linked in, so the zip carries none.
  Every library linked into it has to be built `/MT` too, FrostFace's included
  (`frostface-mt.lib`).
- **A function Windows 7 lacks, imported the plain way, stops the exe before
  its first line** there, and on no computer it is built on.
  `scripts/required-dlls.py --windows7`, which the `required_dlls` test and the
  Package step run, fails on any that `scripts/windows7-imports.txt` does not
  list. Add one there once its page gives Windows 7 or older as the minimum;
  find a newer one with `GetProcAddress`, or delay-load its DLL.
- The LunarG **Vulkan SDK is a build dependency on every OS**: it provides
  `slangc`, which compiles the small engine shaders (line/blit/gtao/…) to
  DXBC + SPIR-V at build time — this is *separate* from the prebuilt WC3 model
  shaders and is not covered by `WDX_USE_PREBUILT_SHADERS`.
- **World of Warcraft's listfile is fetched, never committed**: each of the three
  runs `scripts/fetch-wow-listfile.sh` before Configure, which puts the
  community's newest release into `resources/listfiles/`, staged beside the
  viewer. A failed download fails the job, for a release without it lists no
  WoW file by name.
- Pin the same SDK version across all three jobs so `slangc` emits identical
  shader bytes.
- **The AppImage builds on `ubuntu-22.04`, and that is its glibc floor** (2.35):
  the exe and the libraries linuxdeploy bundles are pinned to the build host's
  symbol versions (`__isoc23_*`, `fmod`, `pthread_*`), so a newer runner raises
  the floor for every user. The viewer links libstdc++ statically for the same
  reason. Measure with `objdump -T <elf> | grep -o 'GLIBC_[0-9.]*' | sort -uV`.
- **CMake floor is 3.20**, and CI runners ship cmake as old as **3.22** (AppVeyor
  Ubuntu). Don't use newer `cmake -E` subcommands — e.g. `copy_directory_if_different`
  (3.26+); use `copy_directory` for POST_BUILD asset staging.

## The app's shown name

- The app is shown as **WhiteoutFlakes+**: the window title (`ui::kWindowTitle`),
  About, the catalogs, the guide, the bundle and desktop names. Targets, the
  exe, the `.app`, the settings folders, the repository and the library keep
  `WhiteoutFlakes`.

## Packaging the web viewer for npm

- Initialize submodules, including `externals/FrostFaceLib`. Use the Emscripten
  version pinned in `appveyor.yml` and Slang from the Vulkan SDK or the pinned
  standalone Slang release.
- Bump `packages/whiteout-js-viewer/package.json` and `FACADE_VERSION` in
  `wf-viewer.js` together. Configure with
  `emcmake cmake -S . -B build-web -G Ninja -DCMAKE_BUILD_TYPE=Release` and
  build with `cmake --build build-web --target wf_web`.
- From the repository root, run `npm pack ./build-web/web/whiteout-js-viewer`
  to validate and create the tarball. The release check verifies the staged
  runtime, FrostFaceLib license and shader files. Publish that tarball with
  `npm publish <tarball>`.

## Publishing the Rust crates

- `bindings/` — generated C ABI + the Rust crates built on it. Everything
  under `bindings/c/` except `*_shims.cpp` / `*_common.*` is autogenerated;
  `bindings/rust/` is a six-crate workspace (`whiteoutflakes`, `-sys`, four
  shader packs). See `BINDINGS.md`; publish with
  `scripts/vendor-rust.ps1 -ShaderDirs <the metal-shaders workflow's
  artifact>` then `scripts/publish-rust.ps1`.
