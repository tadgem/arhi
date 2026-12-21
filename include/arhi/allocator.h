#ifndef ARHI_ALLOCATOR_H
#define ARHI_ALLOCATOR_H

#include "arhi/types.h"

// arhi_device_allocator() exposes live statistics; set_block_size lets callers
// tune the Vulkan allocator's backing block size. Allocators are owned by
// their device: callers must not free them.

typedef struct ArhiAllocator ArhiAllocator;

typedef struct ArhiAllocatorVtable {
    const char* (*name)(ArhiAllocator* allocator);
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

#endif /* ARHI_ALLOCATOR_H */
