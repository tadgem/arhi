// Suballocating VkDeviceMemory allocator; mirrors vk::VulkanAllocator from
// the former C++ implementation line-for-line.

#include "vulkan_allocator.h"

#include "../common/log.h"

#include <stdlib.h>
#include <string.h>

typedef struct vk_free_range {
    uint64_t offset;
    uint64_t size;
} vk_free_range;

typedef struct vk_block {
    VkDeviceMemory memory;
    uint64_t size;
    uint32_t memoryTypeIndex;
    bool hostVisible;
    bool deviceAddress;
    bool mapped;
    void* mappedPointer;
    vk_free_range* freeRanges;
    uint32_t freeRangeCount;
    uint32_t freeRangeCap;
} vk_block;

struct vk_allocator {
    // First member: the object is castable to ArhiAllocator*.
    ArhiAllocator base;

    VkDevice device;
    VkPhysicalDevice physicalDevice;
    VkPhysicalDeviceMemoryProperties memoryProperties;
    vk_block* blocks;
    uint32_t blockCount;
    uint32_t blockCap;
    uint64_t blockSize;
    uint64_t allocatedBytes;
    uint64_t peakAllocatedBytes;
    uint64_t reservedBytes;
    uint64_t allocationCount;
};

static uint64_t align_up(uint64_t value, uint64_t alignment)
{
    if (alignment <= 1) {
        return value;
    }
    const uint64_t remainder = value % alignment;
    if (remainder == 0) {
        return value;
    }
    return value + (alignment - remainder);
}

static uint64_t max_u64(uint64_t a, uint64_t b)
{
    return a > b ? a : b;
}

// ---------------------------------------------------------------------------
// ArhiAllocator vtable implementations
// ---------------------------------------------------------------------------

static const char* vk_allocator_name(ArhiAllocator* allocator)
{
    (void)allocator;
    return "vulkan-block-allocator";
}

static ArhiAllocationStats vk_allocator_stats(ArhiAllocator* allocator)
{
    vk_allocator* self = (vk_allocator*)allocator;
    ArhiAllocationStats result;
    memset(&result, 0, sizeof(result));
    result.allocatedBytes = self->allocatedBytes;
    result.peakAllocatedBytes = self->peakAllocatedBytes;
    result.reservedBytes = self->reservedBytes;
    result.allocationCount = self->allocationCount;
    result.blockCount = (uint64_t)self->blockCount;
    return result;
}

static void vk_allocator_set_block_size(ArhiAllocator* allocator, uint64_t bytes)
{
    vk_allocator* self = (vk_allocator*)allocator;
    if (bytes >= 64ull * 1024ull) {
        self->blockSize = bytes;
    }
}

static const ArhiAllocatorVtable vk_allocator_vtable = {
    vk_allocator_name,
    vk_allocator_stats,
    vk_allocator_set_block_size,
};

// ---------------------------------------------------------------------------
// Free-range list helpers
// ---------------------------------------------------------------------------

static bool free_ranges_reserve(vk_block* block, uint32_t minCount)
{
    if (minCount <= block->freeRangeCap) {
        return true;
    }
    uint32_t newCap = block->freeRangeCap == 0 ? 8u : block->freeRangeCap;
    while (newCap < minCount) {
        newCap *= 2u;
    }
    vk_free_range* grown = realloc(block->freeRanges, (size_t)newCap * sizeof(vk_free_range));
    if (grown == NULL) {
        return false;
    }
    block->freeRanges = grown;
    block->freeRangeCap = newCap;
    return true;
}

static void free_ranges_insert(vk_block* block, uint32_t index, vk_free_range range)
{
    // Caller must have reserved room for count + 1 elements.
    memmove(block->freeRanges + index + 1, block->freeRanges + index,
            (size_t)(block->freeRangeCount - index) * sizeof(vk_free_range));
    block->freeRanges[index] = range;
    ++block->freeRangeCount;
}

static void free_ranges_remove(vk_block* block, uint32_t index)
{
    memmove(block->freeRanges + index, block->freeRanges + index + 1,
            (size_t)(block->freeRangeCount - index - 1) * sizeof(vk_free_range));
    --block->freeRangeCount;
}

// ---------------------------------------------------------------------------
// Internal allocator methods
// ---------------------------------------------------------------------------

static uint32_t find_memory_type(vk_allocator* allocator, uint32_t typeBits,
                                 VkMemoryPropertyFlags requiredProperties,
                                 VkMemoryPropertyFlags preferredProperties)
{
    uint32_t bestIndex = UINT32_MAX;
    int bestScore = -1;

    for (uint32_t i = 0; i < allocator->memoryProperties.memoryTypeCount; ++i) {
        if ((typeBits & (1u << i)) == 0) {
            continue;
        }
        const VkMemoryPropertyFlags flags = allocator->memoryProperties.memoryTypes[i].propertyFlags;
        if ((flags & requiredProperties) != requiredProperties) {
            continue;
        }
        int score = 0;
        if (preferredProperties != 0) {
            // Prefer a type that has all preferred bits; otherwise prefer as
            // many of them as possible.
            if ((flags & preferredProperties) == preferredProperties) {
                score = 100;
            } else {
                const uint32_t matching = (uint32_t)(flags & preferredProperties);
                score = (int)matching;
            }
        }
        if (score > bestScore) {
            bestScore = score;
            bestIndex = i;
        }
    }
    return bestIndex;
}

static uint32_t create_block(vk_allocator* allocator, uint32_t memoryTypeIndex, uint64_t minimumSize,
                             bool hostVisible, bool deviceAddress)
{
    VkMemoryAllocateInfo allocateInfo;
    memset(&allocateInfo, 0, sizeof(allocateInfo));
    allocateInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    VkMemoryAllocateFlagsInfo flagsInfo;
    memset(&flagsInfo, 0, sizeof(flagsInfo));
    if (deviceAddress) {
        flagsInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO;
        flagsInfo.flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT;
        allocateInfo.pNext = &flagsInfo;
    }

    uint64_t blockSize = max_u64(allocator->blockSize, minimumSize);
    // Make block sizes look like a reasonable multiple of 64 KiB.
    const uint64_t granularity = 64ull * 1024ull;
    blockSize = align_up(blockSize, granularity);

    allocateInfo.allocationSize = blockSize;
    allocateInfo.memoryTypeIndex = memoryTypeIndex;

    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkResult result = vkAllocateMemory(allocator->device, &allocateInfo, NULL, &memory);
    if (result != VK_SUCCESS) {
        // Retry once with the exact requested size if the large block failed.
        allocateInfo.allocationSize = align_up(minimumSize, granularity);
        result = vkAllocateMemory(allocator->device, &allocateInfo, NULL, &memory);
        if (result != VK_SUCCESS) {
            ARHI_LOG_ERROR("vulkan", "vkAllocateMemory failed for type %u size %llu (VkResult %d)",
                           memoryTypeIndex, (unsigned long long)allocateInfo.allocationSize,
                           (int)result);
            return UINT32_MAX;
        }
        // Track the size that was actually allocated: the bookkeeping below
        // (vkMapMemory extent, block->size, free ranges) must never claim more
        // than the VkDeviceMemory really is.
        blockSize = allocateInfo.allocationSize;
    }

    void* mappedPointer = NULL;
    bool mapped = false;
    if (hostVisible) {
        result = vkMapMemory(allocator->device, memory, 0, blockSize, 0, &mappedPointer);
        if (result != VK_SUCCESS) {
            ARHI_LOG_ERROR("vulkan", "vkMapMemory failed (VkResult %d)", (int)result);
            vkFreeMemory(allocator->device, memory, NULL);
            return UINT32_MAX;
        }
        mapped = true;
    }

    if (allocator->blockCount == allocator->blockCap) {
        const uint32_t newCap = allocator->blockCap == 0 ? 8u : allocator->blockCap * 2u;
        vk_block* grown = realloc(allocator->blocks, (size_t)newCap * sizeof(vk_block));
        if (grown == NULL) {
            if (mapped) {
                vkUnmapMemory(allocator->device, memory);
            }
            vkFreeMemory(allocator->device, memory, NULL);
            return UINT32_MAX;
        }
        allocator->blocks = grown;
        allocator->blockCap = newCap;
    }

    vk_block* block = &allocator->blocks[allocator->blockCount];
    memset(block, 0, sizeof(*block));
    block->memory = memory;
    block->size = blockSize;
    block->memoryTypeIndex = memoryTypeIndex;
    block->hostVisible = hostVisible;
    block->deviceAddress = deviceAddress;
    block->mapped = mapped;
    block->mappedPointer = mappedPointer;

    if (!free_ranges_reserve(block, 1u)) {
        if (mapped) {
            vkUnmapMemory(allocator->device, memory);
        }
        vkFreeMemory(allocator->device, memory, NULL);
        return UINT32_MAX;
    }
    block->freeRanges[0].offset = 0;
    block->freeRanges[0].size = blockSize;
    block->freeRangeCount = 1;

    const uint32_t index = allocator->blockCount;
    allocator->reservedBytes += blockSize;
    ++allocator->blockCount;
    return index;
}

static bool try_allocate_from_block(vk_allocator* allocator, vk_block* block,
                                    const VkMemoryRequirements* requirements,
                                    uint32_t blockIndex, vk_allocation* out)
{
    (void)allocator;
    if (requirements->size == 0) {
        return false;
    }
    const uint64_t alignment = max_u64(1, requirements->alignment);

    for (uint32_t i = 0; i < block->freeRangeCount; ++i) {
        const vk_free_range range = block->freeRanges[i];
        const uint64_t alignedOffset = align_up(range.offset, alignment);
        if (alignedOffset < range.offset) {
            continue;
        }
        const uint64_t extra = alignedOffset - range.offset;
        if (extra > range.size || range.size - extra < requirements->size) {
            continue;
        }

        // Split the free range around the allocation.
        if (!free_ranges_reserve(block, block->freeRangeCount + 1u)) {
            return false;
        }
        free_ranges_remove(block, i);
        const uint64_t allocationEnd = alignedOffset + requirements->size;
        const uint64_t rangeEnd = range.offset + range.size;
        if (rangeEnd > allocationEnd) {
            const vk_free_range tail = { allocationEnd, rangeEnd - allocationEnd };
            free_ranges_insert(block, i, tail);
        }
        if (alignedOffset > range.offset) {
            const vk_free_range head = { range.offset, alignedOffset - range.offset };
            free_ranges_insert(block, i, head);
        }

        out->blockIndex = blockIndex;
        out->offset = alignedOffset;
        out->size = requirements->size;
        return true;
    }
    return false;
}

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------

vk_allocator* vk_allocator_create(VkDevice device, VkPhysicalDevice physicalDevice)
{
    vk_allocator* allocator = calloc(1, sizeof(*allocator));
    if (allocator == NULL) {
        return NULL;
    }
    allocator->base.vtable = &vk_allocator_vtable;
    allocator->device = device;
    allocator->physicalDevice = physicalDevice;
    vkGetPhysicalDeviceMemoryProperties(physicalDevice, &allocator->memoryProperties);
    allocator->blockSize = 16ull * 1024ull * 1024ull;
    return allocator;
}

void vk_allocator_destroy(vk_allocator* allocator)
{
    if (allocator == NULL) {
        return;
    }
    for (uint32_t i = 0; i < allocator->blockCount; ++i) {
        vk_block* block = &allocator->blocks[i];
        if (block->memory != VK_NULL_HANDLE) {
            if (block->mapped) {
                vkUnmapMemory(allocator->device, block->memory);
                block->mappedPointer = NULL;
                block->mapped = false;
            }
            vkFreeMemory(allocator->device, block->memory, NULL);
            block->memory = VK_NULL_HANDLE;
        }
        free(block->freeRanges);
    }
    free(allocator->blocks);
    free(allocator);
}

vk_allocation vk_allocator_allocate(vk_allocator* allocator, const VkMemoryRequirements* requirements,
                                    VkMemoryPropertyFlags requiredProperties,
                                    VkMemoryPropertyFlags preferredProperties,
                                    bool deviceAddress)
{
    vk_allocation allocation;
    allocation.blockIndex = VK_ALLOCATION_INVALID_BLOCK;
    allocation.offset = 0;
    allocation.size = 0;
    if (requirements->size == 0) {
        return allocation;
    }

    const uint32_t typeIndex =
        find_memory_type(allocator, requirements->memoryTypeBits, requiredProperties, preferredProperties);
    if (typeIndex == UINT32_MAX) {
        ARHI_LOG_ERROR("vulkan",
                       "no suitable Vulkan memory type for requirements (typeBits=0x%x required=0x%x preferred=0x%x)",
                       requirements->memoryTypeBits, (unsigned)requiredProperties,
                       (unsigned)preferredProperties);
        return allocation;
    }

    for (uint32_t i = 0; i < allocator->blockCount; ++i) {
        vk_block* block = &allocator->blocks[i];
        if (block->memoryTypeIndex != typeIndex || block->deviceAddress != deviceAddress) {
            continue;
        }
        if (try_allocate_from_block(allocator, block, requirements, i, &allocation)) {
            allocator->allocatedBytes += allocation.size;
            allocator->peakAllocatedBytes = max_u64(allocator->peakAllocatedBytes, allocator->allocatedBytes);
            ++allocator->allocationCount;
            return allocation;
        }
    }

    const bool hostVisible = (requiredProperties & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) != 0;
    const uint32_t newBlockIndex = create_block(allocator, typeIndex, requirements->size, hostVisible, deviceAddress);
    if (newBlockIndex == UINT32_MAX) {
        return allocation;
    }
    if (!try_allocate_from_block(allocator, &allocator->blocks[newBlockIndex], requirements, newBlockIndex,
                                 &allocation)) {
        ARHI_LOG_ERROR("vulkan", "failed to suballocate %llu bytes from a fresh block",
                       (unsigned long long)requirements->size);
        allocation.blockIndex = VK_ALLOCATION_INVALID_BLOCK;
        allocation.offset = 0;
        allocation.size = 0;
        return allocation;
    }
    allocator->allocatedBytes += allocation.size;
    allocator->peakAllocatedBytes = max_u64(allocator->peakAllocatedBytes, allocator->allocatedBytes);
    ++allocator->allocationCount;
    return allocation;
}

void vk_allocator_free(vk_allocator* allocator, vk_allocation allocation)
{
    if (!vk_allocation_valid(&allocation) || allocation.blockIndex >= allocator->blockCount) {
        return;
    }
    vk_block* block = &allocator->blocks[allocation.blockIndex];
    const uint64_t rangeStart = allocation.offset;

    // Insert and coalesce with neighbours.
    uint32_t i = 0;
    while (i < block->freeRangeCount && block->freeRanges[i].offset < rangeStart) {
        ++i;
    }
    if (!free_ranges_reserve(block, block->freeRangeCount + 1u)) {
        return;
    }
    const vk_free_range inserted = { rangeStart, allocation.size };
    free_ranges_insert(block, i, inserted);

    // Merge with next.
    if (i + 1u < block->freeRangeCount &&
        block->freeRanges[i].offset + block->freeRanges[i].size == block->freeRanges[i + 1].offset) {
        block->freeRanges[i].size += block->freeRanges[i + 1].size;
        free_ranges_remove(block, i + 1u);
    }
    // Merge with previous.
    if (i > 0u &&
        block->freeRanges[i - 1u].offset + block->freeRanges[i - 1u].size == block->freeRanges[i].offset) {
        block->freeRanges[i - 1u].size += block->freeRanges[i].size;
        free_ranges_remove(block, i);
    }

    if (allocator->allocatedBytes >= allocation.size) {
        allocator->allocatedBytes -= allocation.size;
    } else {
        allocator->allocatedBytes = 0;
    }
    if (allocator->allocationCount > 0) {
        --allocator->allocationCount;
    }
}

VkDeviceMemory vk_allocator_memory(vk_allocator* allocator, vk_allocation allocation)
{
    if (!vk_allocation_valid(&allocation) || allocation.blockIndex >= allocator->blockCount) {
        return VK_NULL_HANDLE;
    }
    return allocator->blocks[allocation.blockIndex].memory;
}

void* vk_allocator_map(vk_allocator* allocator, vk_allocation allocation)
{
    if (!vk_allocation_valid(&allocation) || allocation.blockIndex >= allocator->blockCount) {
        return NULL;
    }
    const vk_block* block = &allocator->blocks[allocation.blockIndex];
    if (!block->mapped || block->mappedPointer == NULL) {
        return NULL;
    }
    return (uint8_t*)block->mappedPointer + allocation.offset;
}

bool vk_allocator_is_mapped(vk_allocator* allocator, vk_allocation allocation)
{
    if (!vk_allocation_valid(&allocation) || allocation.blockIndex >= allocator->blockCount) {
        return false;
    }
    return allocator->blocks[allocation.blockIndex].mapped;
}