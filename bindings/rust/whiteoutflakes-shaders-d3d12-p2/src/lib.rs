// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Fernando Sahmkow

//! Chunk 2 of the prebuilt BLS shader pack for the Direct3D 12 (DXIL) backend of
//! [WhiteoutFlakes](https://github.com/FernandoS27/WhiteoutFlakes).
//!
//! Data only. Nothing should depend on this crate by name — depend on
//! `whiteoutflakes-shaders-d3d12`, which pins this chunk exactly and
//! reports it from `pack_dirs()`.
//!
//! The chunk exists because crates.io caps a `.crate` tarball at 10 MiB
//! and this pack is larger than that. Which shaders land in which chunk is
//! a bin-packing decision made in `scripts/vendor-rust.ps1` and it changes
//! whenever the shaders do.

use std::path::PathBuf;

/// Root of this chunk: `shaders/<api>/<stage>/<name>.bls`, the same layout
/// the whole pack has. A chunk holds a subset of the files, not a different
/// tree, so merging the chunks is a plain directory copy.
///
/// Resolved from `CARGO_MANIFEST_DIR` at compile time, so it points into
/// the registry checkout for a published build and into the worktree for a
/// path dependency. Either way the files outlive the process.
pub fn pack_dir() -> PathBuf {
    PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("pack")
}
