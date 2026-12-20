// cgltf implementation translation unit. cgltf is a single-file glTF 2.0
// loader (stb-style): defining CGLTF_IMPLEMENTATION in exactly one
// translation unit emits the definitions; everything else just includes the
// header for the declarations. This keeps the loader an example-only
// dependency (see the gltf_model example) and out of the arhi library.

#define CGLTF_IMPLEMENTATION
#include "cgltf.h"
