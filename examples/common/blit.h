#ifndef ARHI_COMMON_BLIT_H
#define ARHI_COMMON_BLIT_H

#include "arhi/arhi.h"

#include <stdbool.h>

#include "runtime_shader.h"

typedef struct ExampleBlitPipeline ExampleBlitPipeline;

ExampleBlitPipeline* example_blit_pipeline_create(ArhiDevice* device, ExampleRuntimeShaderLibrary* shaders);
void example_blit_pipeline_destroy(ExampleBlitPipeline* pipeline);

bool example_blit_pipeline_valid(ExampleBlitPipeline* pipeline);
void example_blit_pipeline_draw(ExampleBlitPipeline* pipeline, ArhiCommandEncoder* encoder,
                                ArhiTextureView source, ArhiTextureView target);

// Drops the cached bind group so the next draw() recreates it. Call this when
// the source texture is destroyed and recreated (e.g., on window resize): the
// new texture view can reuse the same handle, and the cached bind group would
// otherwise keep referencing the destroyed image view.
void example_blit_pipeline_reset(ExampleBlitPipeline* pipeline);

#endif /* ARHI_COMMON_BLIT_H */
