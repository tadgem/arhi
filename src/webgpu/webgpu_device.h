#ifndef ARHI_WEBGPU_DEVICE_H
#define ARHI_WEBGPU_DEVICE_H

#include "arhi/device.h"

#include <webgpu/webgpu.h>
#include <webgpu/wgpu.h>

// Creates a WebGPU device implementing the public ArhiDevice interface.
// Returns NULL (after logging the reason) when initialization fails; the
// returned device is released with arhi_device_destroy().
ArhiDevice* wgpu_device_create(const ArhiDeviceDesc* desc);

#endif /* ARHI_WEBGPU_DEVICE_H */
