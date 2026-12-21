#ifndef ARHI_VULKAN_DEVICE_H
#define ARHI_VULKAN_DEVICE_H

#include "arhi/device.h"
#include "vulkan_allocator.h"

#include <vulkan/vulkan.h>

// Creates a Vulkan device implementing the public ArhiDevice interface.
// Returns NULL (after logging the reason) when initialization fails; the
// returned device is released with arhi_device_destroy().
ArhiDevice* vk_device_create(const ArhiDeviceDesc* desc);

#endif /* ARHI_VULKAN_DEVICE_H */
