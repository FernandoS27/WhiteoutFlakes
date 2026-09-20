# whiteoutflakes-shaders-d3d12

Prebuilt WhiteoutFlakes BLS shader bundles for the Direct3D 12 (DXIL) backend.

Data only. Pulled in as a build-dependency by `whiteoutflakes-sys`, which
merges the enabled packs into one search root; you do not depend on this
crate directly.

The packs are split per backend because crates.io caps a `.crate` tarball
at 10 MiB and the whole pack is ~90 MB raw.

This one does not fit in a single crate either, so its largest bundles live
in chunk crates (`-p2`, `-p3`) that this crate pins exactly. Chunk
membership is decided by size and changes whenever the shaders do, so
nothing should name a chunk crate itself.
