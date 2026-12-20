#pragma once

#include "arhi/types.h"

#ifdef __cplusplus
extern "C" {
#endif

// Built-in GPU allocator interface. Every backend owns an allocator and routes
// buffer/texture allocations through it.
//
// - The Vulkan backend implements a suballocating device-memory allocator:
//   large VkDeviceMemory blocks are reserved and split with alignment-aware
//   free lists, with persistently mapped host-visible blocks for dynamic
//   buffers and staging uploads.
// - The WebGPU backend implements a WebGPU resource/upload allocator: WebGPU
//   owns raw memory internally, so ARHI tracks logical allocations, peak use,
//   alignment/size accounting and upload traffic through this interface.
//
// arhi_device_allocator() exposes live statistics; set_block_size lets callers
// tune the Vulkan allocator's backing block size. Allocators are owned by
// their device: callers must not free them.

typedef struct ArhiAllocator ArhiAllocator;

typedef struct ArhiAllocatorVtable {
    // Returns a static name such as "vulkan-block-allocator".
    const char* (*name)(ArhiAllocator* allocator);
    // Live allocation statistics.
    ArhiAllocationStats (*stats)(ArhiAllocator* allocator);
    // Backing block/pool size hint in bytes. Backends that do not expose
    // explicit memory (WebGPU) ignore this.
    void (*set_block_size)(ArhiAllocator* allocator, uint64_t bytes);
} ArhiAllocatorVtable;

struct ArhiAllocator {
    const ArhiAllocatorVtable* vtable;
};

static inline const char* arhi_allocator_name(ArhiAllocator* allocator)
{
    return allocator->vtable->name(allocator);
}

static inline ArhiAllocationStats arhi_allocator_stats(ArhiAllocator* allocator)
{
    return allocator->vtable->stats(allocator);
}

static inline void arhi_allocator_set_block_size(ArhiAllocator* allocator, uint64_t bytes)
{
    allocator->vtable->set_block_size(allocator, bytes);
}

#ifdef __cplusplus
}
#endif
