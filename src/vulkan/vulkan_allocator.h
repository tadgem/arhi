#ifndef ARHI_VULKAN_ALLOCATOR_H
#define ARHI_VULKAN_ALLOCATOR_H

#include "arhi/allocator.h"

#include <vulkan/vulkan.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// The concrete allocator object starts with an ArhiAllocator base, so it can
// be used through the public allocator interface:
//     ArhiAllocator* publicAllocator = (ArhiAllocator*)allocator;

#define VK_ALLOCATION_INVALID_BLOCK UINT32_MAX

typedef struct vk_allocation {
    uint32_t blockIndex; // VK_ALLOCATION_INVALID_BLOCK when unassigned
    uint64_t offset;
    uint64_t size;
} vk_allocation;

static inline bool vk_allocation_valid(const vk_allocation* allocation)
{
    return allocation->blockIndex != VK_ALLOCATION_INVALID_BLOCK;
}

typedef struct vk_allocator vk_allocator;

vk_allocator* vk_allocator_create(VkDevice device, VkPhysicalDevice physicalDevice);

void vk_allocator_destroy(vk_allocator* allocator);

// Carves an allocation out of the suballocator. preferredProperties/deviceAddress
// may be 0/false to use the defaults.
vk_allocation vk_allocator_allocate(vk_allocator* allocator, const VkMemoryRequirements* requirements,
                                    VkMemoryPropertyFlags requiredProperties,
                                    VkMemoryPropertyFlags preferredProperties,
                                    bool deviceAddress);

void vk_allocator_free(vk_allocator* allocator, vk_allocation allocation);

VkDeviceMemory vk_allocator_memory(vk_allocator* allocator, vk_allocation allocation);

void* vk_allocator_map(vk_allocator* allocator, vk_allocation allocation);

bool vk_allocator_is_mapped(vk_allocator* allocator, vk_allocation allocation);

#endif /* ARHI_VULKAN_ALLOCATOR_H */
