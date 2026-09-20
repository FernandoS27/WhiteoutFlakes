# whiteoutflakes-shaders-vulkan-p2

Chunk 2 of the prebuilt WhiteoutFlakes BLS shader pack for the Vulkan (SPIR-V)
backend.

Data only, and not meant to be depended on directly: use
`whiteoutflakes-shaders-vulkan`, which pins this chunk and hands the
renderer every chunk it owns.

The pack is split because crates.io caps a `.crate` tarball at 10 MiB and
this one is larger. Chunk membership is decided by size and changes
whenever the shaders do.
