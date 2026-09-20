# whiteoutflakes-shaders-d3d12-p2

Chunk 2 of the prebuilt WhiteoutFlakes BLS shader pack for the Direct3D 12 (DXIL)
backend.

Data only, and not meant to be depended on directly: use
`whiteoutflakes-shaders-d3d12`, which pins this chunk and hands the
renderer every chunk it owns.

The pack is split because crates.io caps a `.crate` tarball at 10 MiB and
this one is larger. Chunk membership is decided by size and changes
whenever the shaders do.
