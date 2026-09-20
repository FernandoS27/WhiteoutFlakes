// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Fernando Sahmkow

//! Prebuilt BLS shader bundles for the Vulkan (SPIR-V) backend of
//! [WhiteoutFlakes](https://github.com/FernandoS27/WhiteoutFlakes).
//!
//! Data only — no code beyond the path accessor below. The pack ships as
//! files rather than `include_bytes!` constants because there are dozens of
//! megabytes of them across the backends, and the renderer wants a
//! directory to search anyway.
//!
//! Consumers do not use this crate directly: `whiteoutflakes-sys` takes it
//! as a build-dependency, merges the enabled packs into one tree under
//! `OUT_DIR`, and hands the path to the renderer.
//!
//! This pack does not fit in one crate — crates.io caps a `.crate` tarball
//! at 10 MiB and the SPIR-V pack is ~13 MB, of which almost nothing
//! compresses — so the largest bundles live in the chunk crates this one
//! pins. `pack_dirs()` reports every chunk; which shaders sit in which is a
//! bin-packing decision, not a boundary with any meaning.

use std::path::PathBuf;

/// Every root this pack is spread across, in no particular order. Each
/// contains `shaders/<api>/<stage>/<name>.bls`, the layout the BLS cache
/// expects beneath its search root, so merging them is a directory copy.
///
/// Resolved from `CARGO_MANIFEST_DIR` at compile time, so the paths point
/// into the registry checkout for a published build and into the worktree
/// for a path dependency. Either way the files outlive the process.
pub fn pack_dirs() -> Vec<PathBuf> {
    vec![
        PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("pack"),
        whiteoutflakes_shaders_vulkan_p2::pack_dir(),
        whiteoutflakes_shaders_vulkan_p3::pack_dir(),
    ]
}
