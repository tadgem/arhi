#ifndef ARHI_WEBGPU_ALLOCATOR_H
#define ARHI_WEBGPU_ALLOCATOR_H

#include "arhi/allocator.h"

#include <stdint.h>

// WebGPU memory is owned by the WebGPU implementation, so ARHI's WebGPU
// allocator provides the bookkeeping layer for the RHI: alignment-rounded
// logical allocations for every buffer/texture created through Device, peak
// and live usage tracking, and upload traffic accounting. set_block_size()
// tunes the upload staging chunk size hint.
//
// The concrete allocator object starts with an ArhiAllocator base, so it can
// be used through the public allocator interface:
//     ArhiAllocator* publicAllocator = (ArhiAllocator*)allocator;

typedef struct wgpu_allocator wgpu_allocator;

wgpu_allocator* wgpu_allocator_create(void);
void wgpu_allocator_destroy(wgpu_allocator* allocator);

// Accounts a logical allocation; returns the alignment-rounded size.
uint64_t wgpu_allocator_record_allocation(wgpu_allocator* allocator, uint64_t bytes, uint64_t alignment);
void wgpu_allocator_free_allocation(wgpu_allocator* allocator, uint64_t accountedBytes);

// Accounts upload traffic.
void wgpu_allocator_record_upload(wgpu_allocator* allocator, uint64_t bytes);
uint64_t wgpu_allocator_uploaded_bytes(const wgpu_allocator* allocator);

#endif /* ARHI_WEBGPU_ALLOCATOR_H */
