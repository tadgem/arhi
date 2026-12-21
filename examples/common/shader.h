#ifndef ARHI_COMMON_SHADER_H
#define ARHI_COMMON_SHADER_H

#include "arhi/math.h"

// Packs a column-major ArhiMat4 into 16 row-major floats (mirrors
// arhi_example::packMat4Rows from the earlier implementation).
static inline void example_pack_mat4_rows(const ArhiMat4* matrix, float* outRows)
{
    for (uint32_t row = 0; row < 4; ++row) {
        for (uint32_t column = 0; column < 4; ++column) {
            outRows[row * 4 + column] = ARHI_MAT4_AT(*matrix, column, row);
        }
    }
}

#endif /* ARHI_COMMON_SHADER_H */
