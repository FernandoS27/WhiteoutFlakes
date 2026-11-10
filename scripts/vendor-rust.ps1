# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 Fernando Sahmkow
#
# Stage everything `cargo publish` needs into the crate directories.
#
# Cargo only packages files that live *inside* the crate being published —
# `include = ["../../../src/**"]` does not work, and symlinks are not
# followed into the tarball. So the C++ tree and the shader packs have to
# be physically copied in before publishing. Everything this script writes
# is gitignored and regenerated; nothing here is edited by hand.
#
#   scripts\vendor-rust.ps1              # stage
#   scripts\vendor-rust.ps1 -ShaderDirs <dir>
#                                        # stage, adding another build's shaders
#   scripts\vendor-rust.ps1 -Check       # verify staged == source, no writes
#   scripts\vendor-rust.ps1 -Clean       # remove staged trees
#
# A release needs a Mac build's shaders: only Xcode compiles the engine
# shaders' Metal libraries, so without them every Metal entry is a stub and
# the Metal backend cannot start. -ShaderDirs takes the `shaders/` directory
# of a macOS build of the WhiteoutFlakesShaders target, from the same shader
# sources — the `metal-shaders` workflow's artifact.

param(
    [switch]$Check,
    [switch]$Clean,
    [string[]]$ShaderDirs
)

$ErrorActionPreference = "Stop"
$repoRoot = Split-Path -Parent $PSScriptRoot
$rustDir  = Join-Path $repoRoot "bindings/rust"
$sysDir   = Join-Path $rustDir "whiteoutflakes-sys"
$vendor   = Join-Path $sysDir "vendor"

# Shader packs, split by graphics API. crates.io caps a .crate tarball at
# 10 MiB; the whole pack is ~90 MB raw, so it cannot ship as one crate.
# DXBC compresses ~18:1, which is why d3d11 is tiny; DXIL, SPIR-V and MTLB
# barely compress at all, which is why its siblings are not, and why two of
# them are past the cap even one API at a time.
#
# A pack past the cap is split across chunk crates: the crate under `Name`
# keeps everything not claimed by a chunk, and each chunk lists the bundles
# it owns by their path inside pack/shaders. Membership is bin-packing and
# nothing else — biggest bundles first, ~5 MiB a crate, so that a shader
# change does not immediately put one over the limit. DXIL and SPIR-V barely
# compress (gz ≈ 95% of raw), so raw size is the number to reason about.
# Re-splitting is expected: the crates that move need their versions bumped
# in lockstep, because a pack crate pins its chunks exactly.
$shaderCrates = @(
    @{ Name = "d3d11"; Dirs = @("ps", "vs") }              # ~1.1 MB gz
    @{ Name = "d3d12"; Dirs = @("d3d12")                   # 11.2 MB raw, split
       Chunks = @(
           @{ Name = "d3d12-p2"; Files = @("d3d12/ps/hd.bls",
                                           "d3d12/ps/crystal.bls",
                                           "d3d12/ps/gritty_hd.bls",
                                           "d3d12/ps/toon_hd.bls") }
       ) }
    @{ Name = "vulkan"; Dirs = @("vulkan")                 # 13.5 MB raw, split
       Chunks = @(
           @{ Name = "vulkan-p2"; Files = @("vulkan/ps/hd.bls",
                                            "vulkan/ps/crystal.bls") }
           @{ Name = "vulkan-p3"; Files = @("vulkan/ps/gritty_hd.bls",
                                            "vulkan/ps/toon_hd.bls",
                                            "vulkan/ps/sd_on_hd.bls") }
       ) }
    # metal is the next one to split: 8.6 MB gz of 47 MB raw, and this
    # release alone added 16 bundles to it.
    @{ Name = "metal"; Dirs = @("metal") }                 # ~8.6 MB gz
    @{ Name = "webgpu"; Dirs = @("webgpu") }               # ~6.1 MB gz
)

# Every crate that ends up with a staged pack/, chunks included.
$shaderCrateNames = foreach ($c in $shaderCrates) {
    $c.Name
    foreach ($chunk in $c.Chunks) { $chunk.Name }
}

function Remove-Staged {
    # A concurrent cargo build holds the vendored headers open, and
    # Remove-Item deletes what it can before failing — leaving a tree that
    # is neither the old one nor a new one. Fail before touching anything
    # instead: partial removal is the worst outcome available here.
    if (Test-Path $vendor) {
        try {
            Remove-Item -Recurse -Force $vendor -ErrorAction Stop
        } catch {
            throw "could not clear $vendor - a build is probably using it. " +
                  "Wait for cargo/MSBuild to finish and re-run. ($($_.Exception.Message))"
        }
    }
    # Globbed rather than walked from $shaderCrates: a chunk that has been
    # re-split away still has its old pack/ on disk, and leaving that behind
    # would publish the same bundles from two crates.
    foreach ($dir in Get-ChildItem -Directory (Join-Path $rustDir "whiteoutflakes-shaders-*")) {
        $p = Join-Path $dir.FullName "pack"
        if (Test-Path $p) { Remove-Item -Recurse -Force $p }
    }
}

if ($Clean) {
    Remove-Staged
    Write-Host "staged trees removed." -ForegroundColor Green
    exit 0
}

# ── Drift check: does the vendor glob still cover the real targets? ───────
# vendor-cmake/CMakeLists.txt globs src/**/*.cpp instead of listing files,
# which only stays correct while every .cpp under those trees belongs to a
# library target. A file that no CMakeLists names is either expected
# (cornflakes, referenced through a variable) or drift — and drift here is
# not theoretical: whiteoutlib's src/whiteout/sno/sno_defs.cpp is orphaned
# upstream and does not compile, which a glob happily picks up.
# Exclusion patterns come out of vendor-cmake/CMakeLists.txt itself, so a
# file that build deliberately drops is not reported as drift and the
# exclusion list stays the single source of truth. CMake's regex flavour
# matches .NET's closely enough for the simple path patterns used there.
# Paths the vendored build drops on purpose, in at least one configuration.
# A file matching one of these is handled, not drift.
#
# KEEP IN SYNC with the list(FILTER ... EXCLUDE REGEX) calls in
# whiteoutflakes-sys/vendor-cmake/CMakeLists.txt. Scraping them out of the
# CMake source was tried and abandoned: several are applied through a
# foreach variable rather than written literally, and a looser "any quoted
# literal" match drags in prose from the FATAL_ERROR messages. Duplicating
# twelve lines is worse than nothing and better than a parser that breaks
# on a comment. Getting it wrong here costs a spurious warning, never a
# bad build.
$excludePatterns = @(
    '/src/renderer/imgui/'
    '/src/renderer/profiles/wow/'
    '/src/renderer/profiles/sc2_heroes/'
    '/src/renderer/profiles/diablo3/'
    '/src/renderer/physics/'
    '/src/io/m2/'
    '/src/io/m3/'
    '/src/io/d3/'
    '/src/io/wow/'
    'd3_attachment_pool\.cpp$'
    'm3_deferred_light_service\.cpp$'
    'bls_reflect_tool\.cpp$'
    '/database/'
    '/src/gfx/webgpu/'
    '/src/gfx/vulkan/'
    '/src/gfx/d3d11/'
    '/src/gfx/d3d12/'
    '/casc/'
    'casc_file_system\.cpp$'
    '/mpq/'
    'mpq_file_system\.cpp$'
    'deflate_zlibng\.cpp$'
    '/sno/'
    'd4_parser_none\.cpp$'
    'd4_parser\.cpp$'
)

# $prefix puts every path into the space vendor-cmake's exclusion regexes are
# written in — "/src/renderer/..." for this tree, "/whiteoutlib/src/..." for
# the other — which is what lets one list serve both. Without it the
# flakes-side patterns matched nothing at all, and the exclusions they stand
# for were reported as drift.
function Test-Drift($tree, $cmakeFiles, $label, $prefix) {
    $root = (Resolve-Path $tree).Path
    $paths = Get-ChildItem -Recurse -Filter *.cpp $tree |
        ForEach-Object { $prefix + '/' + $_.FullName.Substring($root.Length + 1).Replace('\', '/') }
    $text = ($cmakeFiles | ForEach-Object { Get-Content $_ -Raw }) -join "`n"

    $drift = $paths | Where-Object {
        $path = $_
        $name = Split-Path $path -Leaf
        # Named in the real build? Not drift. Anchor on a path separator or
        # start of line: a bare substring test reports `device.cpp` as named
        # because `d3d11_device.cpp` is, and silently swallows exactly the
        # new files this check exists to surface.
        if ($text -match "(^|[/\\`"'\s])$([regex]::Escape($name))") { return $false }
        # Dropped by the vendored build on purpose? Not drift either.
        foreach ($pat in $excludePatterns) {
            if ($path -match $pat) { return $false }
        }
        # cornflakes is referenced through a CMake variable, never by name.
        return ($path -notmatch '/cornflakes/')
    } | Sort-Object

    if ($drift) {
        Write-Warning "$label`: .cpp files that no CMakeLists names and the vendored build still compiles:"
        $drift | ForEach-Object { Write-Warning "  $_" }
        Write-Warning "Confirm each is wanted, or exclude it in vendor-cmake/CMakeLists.txt."
    }
}

Test-Drift (Join-Path $repoRoot "src") (Join-Path $repoRoot "CMakeLists.txt") "flakes src/" "/src"
# WhiteoutLib lists each module's sources in cmake/modules/, and the storage
# libraries' in its root CMakeLists.txt.
$wlibCmake = @(Join-Path $repoRoot "externals/WhiteoutLib/CMakeLists.txt") +
    @(Get-ChildItem (Join-Path $repoRoot "externals/WhiteoutLib/cmake/modules") -Filter *.cmake |
      ForEach-Object { $_.FullName })
Test-Drift (Join-Path $repoRoot "externals/WhiteoutLib/src") $wlibCmake "whiteoutlib src/" "/whiteoutlib/src"

# The embedded header's entries by API, as embed_shaders.cmake labels them
# ("// kBlitVSMtl <em dash> 5376 bytes (Metal library binary)", or a stub).
$embeddedApis = [ordered]@{
    "DXBC"   = @{ Real = "— \d+ bytes \(DXBC ";      Stub = "— DXBC stub" }
    "SPIR-V" = @{ Real = "Spv — \d+ bytes \(SPIR-V"; Stub = "Spv — stub" }
    "WGSL"   = @{ Real = "Wgsl — \d+ bytes \(WGSL";  Stub = "Wgsl — stub" }
    "Metal"  = @{ Real = "Mtl — \d+ bytes \(Metal";  Stub = "Mtl — stub" }
}
function Measure-Embedded([string]$header, [string]$api) {
    $text = [System.IO.File]::ReadAllText($header)
    [pscustomobject]@{
        Real = [regex]::Matches($text, $embeddedApis[$api].Real).Count
        Stub = [regex]::Matches($text, $embeddedApis[$api].Stub).Count
    }
}

if ($Check) {
    $missing = @()
    if (-not (Test-Path $vendor)) { $missing += "vendor/" }
    foreach ($name in $shaderCrateNames) {
        $p = Join-Path $rustDir "whiteoutflakes-shaders-$name/pack"
        if (-not (Test-Path $p)) { $missing += "whiteoutflakes-shaders-$name/pack" }
    }
    if ($missing) {
        Write-Host "not staged: $($missing -join ', ')" -ForegroundColor Yellow
        exit 1
    }
    # A backend whose embedded shaders are all stubs cannot start, and
    # nothing in a Windows build notices (0.5.0 shipped with no Metal or WGSL).
    $short = @()
    foreach ($api in $embeddedApis.Keys) {
        $n = Measure-Embedded (Join-Path $vendor "embedded/compiled_shaders.h") $api
        if ($n.Real -eq 0) { $short += $api }
    }
    if ($short) {
        Write-Host "no real embedded shaders for: $($short -join ', ')" -ForegroundColor Yellow
        if ($short -contains "Metal") {
            Write-Host "re-stage with -ShaderDirs <a Mac build's shaders/ directory>" -ForegroundColor Yellow
        }
        exit 1
    }
    Write-Host "staged trees present." -ForegroundColor Green
    exit 0
}

$kinds = @("dxbc", "dxil", "spv", "wgsl", "metallib")
foreach ($dir in $ShaderDirs) {
    if (-not ($kinds | Where-Object { Test-Path (Join-Path $dir "*.$_") })) {
        throw "-ShaderDirs: no compiled shaders in $dir"
    }
}

Remove-Staged

# ── C++ sources ───────────────────────────────────────────────────────────
Write-Host "== vendoring C++ ==" -ForegroundColor Cyan
New-Item -ItemType Directory -Force $vendor | Out-Null

$copies = @(
    @{ From = "src";                                To = "src" }
    @{ From = "include";                            To = "include" }
    @{ From = "externals/WhiteoutLib/src";          To = "whiteoutlib/src" }
    @{ From = "externals/WhiteoutLib/include";      To = "whiteoutlib/include" }
    @{ From = "bindings/c";                         To = "c" }
)
foreach ($c in $copies) {
    $from = Join-Path $repoRoot $c.From
    if (-not (Test-Path $from)) { throw "missing source tree: $($c.From)" }
    $to = Join-Path $vendor $c.To
    New-Item -ItemType Directory -Force (Split-Path -Parent $to) | Out-Null
    Copy-Item $from $to -Recurse -Force
    Write-Host "  $($c.From) -> vendor/$($c.To)"
}

# The vendored C ABI keeps its sources but not the repo's CMakeLists —
# vendor-cmake/CMakeLists.txt is the build for this tree.
Remove-Item (Join-Path $vendor "c/CMakeLists.txt") -ErrorAction SilentlyContinue
Copy-Item (Join-Path $sysDir "vendor-cmake/CMakeLists.txt") (Join-Path $vendor "CMakeLists.txt") -Force

# ── Embedded resources ────────────────────────────────────────────────────
# Two headers the top-level build generates and the vendored build cannot:
#
#   team_glow_embedded.h   from resources/teamglow.tga — cheap, regenerate
#                          here with the same cmake script.
#   compiled_shaders.h     the engine's own small shaders (blit, capture,
#                          gtao, dof, tonemap), once per API, produced by
#                          slangc from the Vulkan SDK. No one machine
#                          compiles them all — DXBC needs Windows' fxc, Metal
#                          needs Xcode, WGSL a WebGPU build — so the header is
#                          rebuilt here by the build's own embed_shaders.cmake
#                          from each kind's blobs: the first build tree that
#                          has them, then -ShaderDirs. With no build tree, the
#                          committed prebuilt/compiled_shaders.h —
#                          the same bargain prebuilt/shaders already makes, so
#                          this script runs from a clean clone.
Write-Host "== embedding resources ==" -ForegroundColor Cyan
$embedded = Join-Path $vendor "embedded"
New-Item -ItemType Directory -Force $embedded | Out-Null
$shaderHeader = Join-Path $embedded "compiled_shaders.h"

# Only the shaders the vendored sources name. vendor-cmake drops whole
# products in every configuration — WoW, Diablo III, SC2/Heroes, the ImGui
# pass — and with them about two thirds of the engine shaders, which would
# otherwise put whiteoutflakes-sys over the 10 MiB cap. A shader named through
# a macro's token pasting (`X(BlitVS)`) still counts, and one this misses
# fails the vendored build rather than a render. The backends vendor-cmake
# keeps per feature are scanned, so no feature build misses one either.
# KEEP IN SYNC with vendor-cmake's unconditional exclusions.
$droppedProducts = @(
    '/src/renderer/imgui/'
    '/src/renderer/profiles/wow/'
    '/src/renderer/profiles/sc2_heroes/'
    '/src/renderer/profiles/diablo3/'
    '/src/renderer/physics/'
    '/src/io/m2/'
    '/src/io/m3/'
    '/src/io/d3/'
    '/src/io/wow/'
    'd3_attachment_pool\.cpp$'
    'm3_deferred_light_service\.cpp$'
)
# Takes and returns the blobs' names (kBlitVS); a macro is handed BlitVS.
function Get-NamedShaders([string[]]$names) {
    $pattern = '\bk?(' + (($names | ForEach-Object { [regex]::Escape($_.Substring(1)) }) -join '|') +
               ')(?:Spv|Wgsl|Mtl|Dxil)?\b'
    $found = [System.Collections.Generic.HashSet[string]]::new()
    $sources = Get-ChildItem -Recurse -File (Join-Path $vendor "src"), (Join-Path $vendor "include") `
                             -Include *.cpp, *.mm, *.h, *.hpp, *.inl
    foreach ($f in $sources) {
        $p = $f.FullName.Replace('\', '/')
        if ($f.Extension -in '.cpp', '.mm' -and ($droppedProducts | Where-Object { $p -match $_ })) {
            continue
        }
        foreach ($m in [regex]::Matches([System.IO.File]::ReadAllText($f.FullName), $pattern)) {
            [void]$found.Add("k" + $m.Groups[1].Value)
        }
    }
    , $found
}

$trees = @(@("build", "build-rust", "build-winci", "build-web") |
    ForEach-Object { Join-Path $repoRoot "$_/shaders" } |
    Where-Object { Test-Path (Join-Path $_ "*.spv") }) + @($ShaderDirs | Where-Object { $_ })
if ($trees) {
    $staging = Join-Path ([System.IO.Path]::GetTempPath()) "wfs-embedded-shaders"
    Remove-Item -Recurse -Force $staging -ErrorAction SilentlyContinue
    New-Item -ItemType Directory -Force $staging | Out-Null
    $all = @(foreach ($t in $trees) {
        Get-ChildItem -File $t | Where-Object { $kinds -contains $_.Extension.TrimStart('.') } |
            ForEach-Object { $_.BaseName }
    }) | Sort-Object -Unique
    $named = Get-NamedShaders $all
    Write-Host "  $($named.Count) of $($all.Count) shaders named by the vendored sources"
    foreach ($kind in $kinds) {
        $from = $trees | Where-Object { Test-Path (Join-Path $_ "*.$kind") } | Select-Object -First 1
        if (-not $from) { continue }
        Get-ChildItem (Join-Path $from "*.$kind") | Where-Object { $named.Contains($_.BaseName) } |
            Copy-Item -Destination $staging
        Write-Host ("  {0,-9} from {1}" -f ".$kind", (Resolve-Path $from))
    }
    & cmake "-DSHADER_DIR=$staging" "-DOUTPUT=$shaderHeader" "-DEMBED_SPV=ON" `
            -P (Join-Path $repoRoot "src/renderer/shaders/embed_shaders.cmake")
    if ($LASTEXITCODE -ne 0) { throw "embed_shaders.cmake failed" }
    Remove-Item -Recurse -Force $staging
} else {
    $prebuilt = Join-Path $repoRoot "prebuilt/compiled_shaders.h"
    if (-not (Test-Path $prebuilt)) {
        throw "no shaders under build*/shaders/ and no prebuilt/compiled_shaders.h. " +
              "Build the project once (needs slangc from the Vulkan SDK) and re-run, " +
              "or restore prebuilt/compiled_shaders.h."
    }
    Copy-Item $prebuilt $shaderHeader -Force
    Write-Host "  compiled_shaders.h from prebuilt/"
}
foreach ($api in $embeddedApis.Keys) {
    $n = Measure-Embedded $shaderHeader $api
    $colour = if ($n.Real -eq 0) { "Yellow" } else { "Gray" }
    Write-Host ("  {0,-7} {1,4} embedded, {2,4} stubs" -f $api, $n.Real, $n.Stub) -ForegroundColor $colour
}
$script = Join-Path $repoRoot "resources/embed_binary.cmake"
if (-not (Test-Path $script)) { throw "missing $script — cannot embed teamglow.tga" }
& cmake "-DINPUT=$(Join-Path $repoRoot 'resources/teamglow.tga')" `
        "-DOUTPUT=$(Join-Path $embedded 'team_glow_embedded.h')" `
        "-DVAR_NAME=kTeamGlowTGA" `
        "-DNAMESPACE=whiteout::flakes::io" `
        -P $script
if ($LASTEXITCODE -ne 0) { throw "embed_binary.cmake failed" }
Write-Host "  team_glow_embedded.h"

# ── Shader packs ──────────────────────────────────────────────────────────
# Each crate's pack/ mirrors the layout the BLS cache expects under its
# search root, i.e. pack/shaders/<api>/<stage>/<name>.bls. The sys crate
# merges the enabled packs into one directory at build time.
Write-Host "== vendoring shaders ==" -ForegroundColor Cyan
$shaderSrc = Join-Path $repoRoot "prebuilt/shaders"
if (-not (Test-Path $shaderSrc)) { throw "missing prebuilt/shaders" }
function Get-PackSize($dir) {
    [math]::Round((Get-ChildItem -Recurse -File $dir | Measure-Object Length -Sum).Sum / 1MB, 1)
}

foreach ($c in $shaderCrates) {
    $dest = Join-Path $rustDir "whiteoutflakes-shaders-$($c.Name)/pack/shaders"
    New-Item -ItemType Directory -Force $dest | Out-Null
    foreach ($d in $c.Dirs) {
        $from = Join-Path $shaderSrc $d
        if (-not (Test-Path $from)) { throw "missing shader dir: prebuilt/shaders/$d" }
        Copy-Item $from (Join-Path $dest $d) -Recurse -Force
    }
    # The Diablo III bundles load only from profiles/diablo3/, which the
    # vendored build drops, and they alone put d3d12 and vulkan over the cap.
    Get-ChildItem -Recurse -Directory $dest -Filter d3 | Remove-Item -Recurse -Force
    # Hand the chunked bundles over to their chunk crates. Moved, not copied:
    # the merged root the sys crate builds takes every chunk, so a bundle in
    # two crates ships twice, and the pack crate is the one that has to come
    # down under the cap.
    foreach ($chunk in $c.Chunks) {
        $chunkDest = Join-Path $rustDir "whiteoutflakes-shaders-$($chunk.Name)/pack/shaders"
        foreach ($rel in $chunk.Files) {
            $src = Join-Path $dest $rel
            if (-not (Test-Path $src)) {
                throw "whiteoutflakes-shaders-$($chunk.Name) claims shaders/$rel, which " +
                      "prebuilt/shaders does not have. Re-assign it here: a renamed or " +
                      "deleted bundle otherwise leaves the pack crate holding what the " +
                      "chunk was carrying, which is how it goes over the 10 MiB limit."
            }
            $to = Join-Path $chunkDest $rel
            New-Item -ItemType Directory -Force (Split-Path -Parent $to) | Out-Null
            Move-Item $src $to -Force
        }
        Write-Host "  whiteoutflakes-shaders-$($chunk.Name): $(Get-PackSize $chunkDest) MB raw"
    }
    Write-Host "  whiteoutflakes-shaders-$($c.Name): $(Get-PackSize $dest) MB raw"
}

Write-Host "`nStaged. Verify with: cargo package --list -p whiteoutflakes-sys" -ForegroundColor Green
