// Procedurally generated RGBA8 checker/stripe texture uploaded through the
// RHI and sampled by the raster and ray traced triangle shaders; mirrors
// arhi_example::createPatternTexture from the former C++ implementation.

#include "pattern_texture.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

static uint8_t to_byte(float value)
{
    const float clamped = value < 0.0f ? 0.0f : (value > 1.0f ? 1.0f : value);
    return (uint8_t)(clamped * 255.0f + 0.5f);
}

ArhiTexture example_create_pattern_texture(ArhiDevice* device)
{
    const uint32_t size = 128;
    const uint32_t tileSize = size / 4;
    uint8_t* pixels = malloc((size_t)size * size * 4);
    if (pixels == NULL) {
        return ARHI_HANDLE_INVALID;
    }

    for (uint32_t y = 0; y < size; ++y) {
        for (uint32_t x = 0; x < size; ++x) {
            const float u = ((float)x + 0.5f) / (float)size;
            const float v = ((float)y + 0.5f) / (float)size;
            const uint32_t tileX = x / tileSize;
            const uint32_t tileY = y / tileSize;
            const bool evenTile = ((tileX + tileY) & 1u) == 0;

            float r = evenTile ? 0.94f : 0.12f;
            float g = evenTile ? 0.78f : 0.50f;
            float b = evenTile ? 0.26f : 0.86f;

            const float stripes = 0.5f + 0.5f * sinf((u + v) * 8.0f * 6.2831853f);
            const float stripeScale = stripes > 0.5f ? 1.0f : 0.68f;
            r *= stripeScale;
            g *= stripeScale;
            b *= stripeScale;

            const uint32_t fx = x % tileSize;
            const uint32_t fy = y % tileSize;
            if (fx < 3 || fy < 3) {
                r *= 0.16f;
                g *= 0.16f;
                b *= 0.16f;
            }

            const size_t index = ((size_t)y * size + x) * 4;
            pixels[index + 0] = to_byte(r);
            pixels[index + 1] = to_byte(g);
            pixels[index + 2] = to_byte(b);
            pixels[index + 3] = 255;
        }
    }

    ArhiTextureDesc desc;
    memset(&desc, 0, sizeof(desc));
    desc.label = "triangle pattern texture";
    desc.width = size;
    desc.height = size;
    desc.format = ARHI_FORMAT_R8G8B8A8_UNORM;
    desc.usage = ARHI_TEXTURE_USAGE_SAMPLED | ARHI_TEXTURE_USAGE_COPY_DST;
    ArhiTexture texture = arhi_device_create_texture(device, &desc);
    if (arhi_handle_valid(texture)) {
        arhi_device_update_texture(device, texture, pixels, (uint64_t)size * 4);
    }
    free(pixels);
    return texture;
}
