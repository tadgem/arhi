#ifndef ARHI_SLOTS_H
#define ARHI_SLOTS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

// ---------------------------------------------------------------------------
// Dynamic slot arrays
//
// Backend resource tables are dynamically grown arrays of POD slot structs.
// Handle ids are 1-based indexes into the array (id 0 is invalid); a slot is
// reusable exactly when its `alive` flag is false. Every slot struct used with
// these helpers must therefore begin with a `bool alive` member.
// ---------------------------------------------------------------------------

typedef struct ArhiSlotArray {
    void* items;
    uint32_t count;
    uint32_t cap;
} ArhiSlotArray;

#define ARHI_SLOT_ARRAY_INIT { NULL, 0, 0 }

// Ensures room for at least minCount elements of elemSize bytes. Returns true
// on success; on failure the array is left unchanged.
bool arhi_slot_array_reserve(ArhiSlotArray* array, size_t elemSize, uint32_t minCount);

// Returns a pointer to the live slot with the given 1-based id, or NULL.
#define ARHI_SLOT_GET(array, type, id)                                                                 \
    (((id) != 0u && (id) <= (array).count && ((type*)(array).items)[(id) - 1].alive)                   \
         ? &((type*)(array).items)[(id) - 1]                                                           \
         : NULL)

// Acquires a slot: revives the first dead slot (zeroed first) or appends a new
// zeroed slot. Returns the 1-based id, or 0 when the array could not grow.
uint32_t arhi_slot_array_acquire(ArhiSlotArray* array, size_t elemSize);

#endif /* ARHI_SLOTS_H */
