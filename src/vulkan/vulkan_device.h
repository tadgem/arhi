#ifndef ARHI_VULKAN_DEVICE_H
#define ARHI_VULKAN_DEVICE_H

#include "arhi/device.h"
#include "vulkan_allocator.h"

#include <vulkan/vulkan.h>

ArhiDevice* vk_device_create(const ArhiDeviceDesc* desc);

#endif /* ARHI_VULKAN_DEVICE_H */
