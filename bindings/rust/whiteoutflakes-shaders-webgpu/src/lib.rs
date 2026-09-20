// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Fernando Sahmkow

//! Prebuilt BLS shader bundles for the WebGPU (WGSL) backend of
//! [WhiteoutFlakes](https://github.com/FernandoS27/WhiteoutFlakes).
//!
//! Data only — no code, no dependencies. See
//! `whiteoutflakes-shaders-d3d11` for the layout rationale.

use std::path::PathBuf;

/// Every root this pack is spread across — one of them here, because this
/// pack fits in a single crate. Contains `shaders/webgpu/<stage>/<name>.bls`.
pub fn pack_dirs() -> Vec<PathBuf> {
    vec![PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("pack")]
}
