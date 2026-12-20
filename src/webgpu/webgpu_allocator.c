// WebGPU bookkeeping allocator; mirrors wgpu::WebGpuAllocator from the
// former C++ implementation line-for-line.

#include "webgpu_allocator.h"

#include <stdlib.h>
#include <string.h>

struct wgpu_allocator {
    // First member: the object is castable to ArhiAllocator*.
    ArhiAllocator base;

    uint64_t allocatedBytes;
    uint64_t peakAllocatedBytes;
    uint64_t allocationCount;
    uint64_t blockCount;
    uint64_t uploadBlockSize;
    uint64_t uploadedBytes;
};

static uint64_t max_u64(uint64_t a, uint64_t b)
{
    return a > b ? a : b;
}

static const char* wgpu_allocator_name(ArhiAllocator* allocator)
{
    (void)allocator;
    return "webgpu-resource-allocator";
}

static ArhiAllocationStats wgpu_allocator_stats(ArhiAllocator* allocator)
{
    wgpu_allocator* self = (wgpu_allocator*)allocator;
    ArhiAllocationStats result;
    memset(&result, 0, sizeof(result));
    result.allocatedBytes = self->allocatedBytes;
    result.peakAllocatedBytes = self->peakAllocatedBytes;
    result.reservedBytes = self->allocatedBytes;
    result.allocationCount = self->allocationCount;
    result.blockCount = self->blockCount;
    return result;
}

static void wgpu_allocator_set_block_size(ArhiAllocator* allocator, uint64_t bytes)
{
    wgpu_allocator* self = (wgpu_allocator*)allocator;
    if (bytes >= 4096) {
        self->uploadBlockSize = bytes;
    }
}

static const ArhiAllocatorVtable wgpu_allocator_vtable = {
    wgpu_allocator_name,
    wgpu_allocator_stats,
    wgpu_allocator_set_block_size,
};

wgpu_allocator* wgpu_allocator_create(void)
{
    wgpu_allocator* allocator = calloc(1, sizeof(*allocator));
    if (allocator == NULL) {
        return NULL;
    }
    allocator->base.vtable = &wgpu_allocator_vtable;
    allocator->uploadBlockSize = 4ull * 1024ull * 1024ull;
    return allocator;
}

void wgpu_allocator_destroy(wgpu_allocator* allocator)
{
    free(allocator);
}

uint64_t wgpu_allocator_record_allocation(wgpu_allocator* allocator, uint64_t bytes, uint64_t alignment)
{
    const uint64_t align = max_u64(1, alignment);
    const uint64_t rounded = ((bytes + align - 1) / align) * align;
    allocator->allocatedBytes += rounded;
    allocator->peakAllocatedBytes = max_u64(allocator->peakAllocatedBytes, allocator->allocatedBytes);
    ++allocator->allocationCount;
    ++allocator->blockCount;
    return rounded;
}

void wgpu_allocator_free_allocation(wgpu_allocator* allocator, uint64_t accountedBytes)
{
    if (allocator->allocatedBytes >= accountedBytes) {
        allocator->allocatedBytes -= accountedBytes;
    } else {
        allocator->allocatedBytes = 0;
    }
    if (allocator->allocationCount > 0) {
        --allocator->allocationCount;
    }
    if (allocator->blockCount > 0) {
        --allocator->blockCount;
    }
}

void wgpu_allocator_record_upload(wgpu_allocator* allocator, uint64_t bytes)
{
    allocator->uploadedBytes += bytes;
}

uint64_t wgpu_allocator_uploaded_bytes(const wgpu_allocator* allocator)
{
    return allocator->uploadedBytes;
}