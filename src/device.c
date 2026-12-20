// Backend selection for arhi_device_create(); mirrors Device::create() from
// the former C++ implementation, including the log messages.

#include "arhi/device.h"

#include "common/log.h"
#include "vulkan/vulkan_device.h"
#include "webgpu/webgpu_device.h"

ArhiDevice* arhi_device_create(const ArhiDeviceDesc* desc)
{
    if (desc == NULL) {
        return NULL;
    }

    if (desc->backend == ARHI_BACKEND_AUTO) {
        ArhiDevice* device = vk_device_create(desc);
        if (device != NULL) {
            return device;
        }
        ARHI_LOG_WARN("arhi", "Vulkan device creation failed; falling back to WebGPU");
        device = wgpu_device_create(desc);
        if (device != NULL) {
            return device;
        }
        ARHI_LOG_ERROR("arhi", "failed to create a rendering device");
        return NULL;
    }
    if (desc->backend == ARHI_BACKEND_VULKAN) {
        ArhiDevice* device = vk_device_create(desc);
        if (device == NULL) {
            ARHI_LOG_ERROR("arhi", "failed to create a Vulkan device");
        }
        return device;
    }
    if (desc->backend == ARHI_BACKEND_WEBGPU) {
        ArhiDevice* device = wgpu_device_create(desc);
        if (device == NULL) {
            ARHI_LOG_ERROR("arhi", "failed to create a WebGPU device");
        }
        return device;
    }
    ARHI_LOG_ERROR("arhi", "unknown backend requested");
    return NULL;
}

void arhi_device_destroy(ArhiDevice* device)
{
    if (device == NULL) {
        return;
    }
    device->vtable->destroy(device);
}