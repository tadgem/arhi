#ifndef ARHI_WEBGPU_DEVICE_H
#define ARHI_WEBGPU_DEVICE_H

#include "arhi/device.h"

#include <webgpu/webgpu.h>
#include <webgpu/wgpu.h>

ArhiDevice* wgpu_device_create(const ArhiDeviceDesc* desc);

#endif /* ARHI_WEBGPU_DEVICE_H */
