#ifndef ARHI_COMMON_PATTERN_TEXTURE_H
#define ARHI_COMMON_PATTERN_TEXTURE_H

#include "arhi/arhi.h"

// Creates the procedural 128x128 RGBA8 checker/stripe pattern texture used
// by the raster and ray traced triangle examples; mirrors
// arhi_example::createPatternTexture from the earlier implementation.
// Returns ARHI_HANDLE_INVALID on failure.
ArhiTexture example_create_pattern_texture(ArhiDevice* device);

#endif /* ARHI_COMMON_PATTERN_TEXTURE_H */
