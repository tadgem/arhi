// GLFW window wrapper for the example applications; mirrors
// arhi_example::Window and arhi_example::writePpm from the former C++
// implementation (same messages, same behaviour).

#include "window.h"

#include <GLFW/glfw3.h>

#define GLFW_EXPOSE_NATIVE_X11
#define GLFW_EXPOSE_NATIVE_WAYLAND
#include <GLFW/glfw3native.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct ExampleWindow {
    GLFWwindow* window;
    bool glfwInitialized;
};

static void glfw_error_callback(int error, const char* description)
{
    fprintf(stderr, "[arhi:glfw] ERROR: (%d) %s\n", error, description != NULL ? description : "");
}

ExampleWindow* example_window_create(uint32_t width, uint32_t height, const char* title)
{
    ExampleWindow* window = calloc(1, sizeof(*window));
    if (window == NULL) {
        return NULL;
    }
    glfwSetErrorCallback(glfw_error_callback);
    if (glfwInit() != GLFW_TRUE) {
        fprintf(stderr, "[arhi:example] ERROR: glfwInit failed\n");
        free(window);
        return NULL;
    }
    window->glfwInitialized = true;

    glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
    glfwWindowHint(GLFW_RESIZABLE, GLFW_TRUE);
    window->window = glfwCreateWindow((int)width, (int)height, title, NULL, NULL);
    if (window->window == NULL) {
        fprintf(stderr, "[arhi:example] ERROR: glfwCreateWindow failed\n");
        glfwTerminate();
        window->glfwInitialized = false;
        free(window);
        return NULL;
    }
    return window;
}

void example_window_destroy(ExampleWindow* window)
{
    if (window == NULL) {
        return;
    }
    if (window->window != NULL) {
        glfwDestroyWindow(window->window);
        window->window = NULL;
    }
    if (window->glfwInitialized) {
        glfwTerminate();
        window->glfwInitialized = false;
    }
    free(window);
}

bool example_window_valid(ExampleWindow* window)
{
    return window != NULL && window->window != NULL;
}

bool example_window_should_close(ExampleWindow* window)
{
    return window == NULL || window->window == NULL || glfwWindowShouldClose(window->window) == GLFW_TRUE;
}

void example_window_poll_events(ExampleWindow* window)
{
    (void)window;
    glfwPollEvents();
}

void example_window_wait_events(ExampleWindow* window)
{
    (void)window;
    glfwWaitEvents();
}

void example_window_get_framebuffer_size(ExampleWindow* window, uint32_t* width, uint32_t* height)
{
    int w = 0;
    int h = 0;
    if (window != NULL && window->window != NULL) {
        glfwGetFramebufferSize(window->window, &w, &h);
    }
    *width = w > 0 ? (uint32_t)w : 0;
    *height = h > 0 ? (uint32_t)h : 0;
}

ArhiNativeWindow example_window_native_window(ExampleWindow* window)
{
    ArhiNativeWindow result;
    memset(&result, 0, sizeof(result));
    if (window == NULL || window->window == NULL) {
        return result;
    }
    const int platform = glfwGetPlatform();
    if (platform == GLFW_PLATFORM_X11) {
        result.type = ARHI_NATIVE_WINDOW_TYPE_XLIB;
        result.display = glfwGetX11Display();
        result.window = (uint64_t)(uintptr_t)glfwGetX11Window(window->window);
    } else if (platform == GLFW_PLATFORM_WAYLAND) {
        result.type = ARHI_NATIVE_WINDOW_TYPE_WAYLAND;
        result.display = glfwGetWaylandDisplay();
        result.surface = glfwGetWaylandWindow(window->window);
    }
    uint32_t w = 0;
    uint32_t h = 0;
    example_window_get_framebuffer_size(window, &w, &h);
    result.width = w;
    result.height = h;
    return result;
}

double example_window_time_seconds(ExampleWindow* window)
{
    (void)window;
    return glfwGetTime();
}

bool example_write_ppm(const char* path, uint32_t width, uint32_t height,
                       const uint8_t* rgbaPixels, size_t pixelCount)
{
    if (width == 0 || height == 0 || rgbaPixels == NULL ||
        pixelCount < (size_t)width * height * 4) {
        fprintf(stderr, "[arhi:example] ERROR: invalid pixel data for PPM write\n");
        return false;
    }
    FILE* file = fopen(path, "wb");
    if (file == NULL) {
        fprintf(stderr, "[arhi:example] ERROR: failed to open %s for writing\n", path);
        return false;
    }
    fprintf(file, "P6\n%u %u\n255\n", width, height);

    const size_t pixelTotal = (size_t)width * height;
    uint8_t* rgb = malloc(pixelTotal * 3);
    if (rgb == NULL) {
        fprintf(stderr, "[arhi:example] ERROR: failed while writing %s\n", path);
        fclose(file);
        return false;
    }
    for (size_t i = 0; i < pixelTotal; ++i) {
        rgb[i * 3 + 0] = rgbaPixels[i * 4 + 0];
        rgb[i * 3 + 1] = rgbaPixels[i * 4 + 1];
        rgb[i * 3 + 2] = rgbaPixels[i * 4 + 2];
    }
    const size_t written = fwrite(rgb, 1, pixelTotal * 3, file);
    free(rgb);
    if (written != pixelTotal * 3 || ferror(file) != 0) {
        fprintf(stderr, "[arhi:example] ERROR: failed while writing %s\n", path);
        fclose(file);
        return false;
    }
    fclose(file);
    return true;
}
