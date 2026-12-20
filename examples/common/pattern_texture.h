#pragma once

#include "arhi/arhi.h"

// Creates the procedural 128x128 RGBA8 checker/stripe pattern texture used
// by the raster and ray traced triangle examples; mirrors
// arhi_example::createPatternTexture from the former C++ implementation.
// Returns ARHI_HANDLE_INVALID on failure.
ArhiTexture example_create_pattern_texture(ArhiDevice* device);
