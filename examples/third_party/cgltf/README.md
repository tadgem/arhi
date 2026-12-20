# cgltf (vendored)

Single-file glTF 2.0 loader written in C99, vendored here for the
`gltf_model` example. It is compiled into the `arhi_example_gltf` static
library and is **not** a dependency of the `arhi` library.

- Upstream: https://github.com/jkuhlmann/cgltf
- Version: v1.15 (`cgltf.h`, 2025-02-09)
- License: MIT (see `LICENSE`)

Integration: `cgltf.c` defines `CGLTF_IMPLEMENTATION` and includes
`cgltf.h`, which is the standard stb-style single-file usage. Consumers
include `cgltf.h` (declarations only) and link against this directory's
include path.
