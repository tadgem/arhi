#ifndef ARHI_COMMON_WINDOW_H
#define ARHI_COMMON_WINDOW_H

#include "arhi/arhi.h"

#include <stdbool.h>
#include <stdint.h>

typedef struct ExampleWindow ExampleWindow;

ExampleWindow* example_window_create(uint32_t width, uint32_t height, const char* title);
void example_window_destroy(ExampleWindow* window);

bool example_window_valid(ExampleWindow* window);
bool example_window_should_close(ExampleWindow* window);
void example_window_poll_events(ExampleWindow* window);
void example_window_wait_events(ExampleWindow* window);
void example_window_get_framebuffer_size(ExampleWindow* window, uint32_t* width, uint32_t* height);
ArhiNativeWindow example_window_native_window(ExampleWindow* window);
double example_window_time_seconds(ExampleWindow* window);

bool example_write_ppm(const char* path, uint32_t width, uint32_t height,
                       const uint8_t* rgbaPixels, size_t pixelCount);

#endif /* ARHI_COMMON_WINDOW_H */
