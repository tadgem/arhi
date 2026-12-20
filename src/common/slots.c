#include "slots.h"

#include <string.h>

bool arhi_slot_array_reserve(ArhiSlotArray* array, size_t elemSize, uint32_t minCount)
{
    if (minCount <= array->cap) {
        return true;
    }
    uint32_t newCap = array->cap == 0u ? 16u : array->cap;
    while (newCap < minCount) {
        if (newCap > UINT32_MAX / 2u) {
            return false;
        }
        newCap *= 2u;
    }
    void* newItems = realloc(array->items, (size_t)newCap * elemSize);
    if (newItems == NULL) {
        return false;
    }
    array->items = newItems;
    array->cap = newCap;
    return true;
}

// The `alive` flag of slot i sits at byte offset i * elemSize (every slot
// struct starts with `bool alive` by contract).
static bool* slot_alive_flag(const void* items, size_t elemSize, uint32_t index)
{
    return (bool*)((char*)items + (size_t)index * elemSize);
}

uint32_t arhi_slot_array_acquire(ArhiSlotArray* array, size_t elemSize)
{
    for (uint32_t i = 0; i < array->count; ++i) {
        if (!*slot_alive_flag(array->items, elemSize, i)) {
            memset((char*)array->items + (size_t)i * elemSize, 0, elemSize);
            *slot_alive_flag(array->items, elemSize, i) = true;
            return i + 1u;
        }
    }
    if (!arhi_slot_array_reserve(array, elemSize, array->count + 1u)) {
        return 0u;
    }
    memset((char*)array->items + (size_t)array->count * elemSize, 0, elemSize);
    *slot_alive_flag(array->items, elemSize, array->count) = true;
    array->count++;
    return array->count;
}
