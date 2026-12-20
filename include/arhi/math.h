#pragma once

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ARHI_PI 3.14159265358979323846f

// ---------------------------------------------------------------------------
// Vec3
// ---------------------------------------------------------------------------

typedef struct ArhiVec3 {
    float x;
    float y;
    float z;
} ArhiVec3;

static inline ArhiVec3 arhi_vec3(float x, float y, float z)
{
    ArhiVec3 v;
    v.x = x;
    v.y = y;
    v.z = z;
    return v;
}

static inline ArhiVec3 arhi_vec3_add(ArhiVec3 a, ArhiVec3 b)
{
    return arhi_vec3(a.x + b.x, a.y + b.y, a.z + b.z);
}

static inline ArhiVec3 arhi_vec3_sub(ArhiVec3 a, ArhiVec3 b)
{
    return arhi_vec3(a.x - b.x, a.y - b.y, a.z - b.z);
}

static inline ArhiVec3 arhi_vec3_scale(ArhiVec3 a, float s)
{
    return arhi_vec3(a.x * s, a.y * s, a.z * s);
}

static inline float arhi_vec3_dot(ArhiVec3 a, ArhiVec3 b)
{
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

static inline ArhiVec3 arhi_vec3_cross(ArhiVec3 a, ArhiVec3 b)
{
    return arhi_vec3(a.y * b.z - a.z * b.y,
                     a.z * b.x - a.x * b.z,
                     a.x * b.y - a.y * b.x);
}

static inline ArhiVec3 arhi_vec3_normalize(ArhiVec3 v)
{
    const float len = sqrtf(arhi_vec3_dot(v, v));
    if (len <= 0.0f) {
        return arhi_vec3(0.0f, 0.0f, 0.0f);
    }
    return arhi_vec3_scale(v, 1.0f / len);
}

// ---------------------------------------------------------------------------
// Mat4 (column-major: element (column, row) lives at m[column * 4 + row])
// Vectors are column vectors, so transforms compose as M * v and parent * child.
// ---------------------------------------------------------------------------

typedef struct ArhiMat4 {
    float m[16];
} ArhiMat4;

static inline ArhiMat4 arhi_mat4_zero(void)
{
    ArhiMat4 r;
    memset(r.m, 0, sizeof(r.m));
    return r;
}

static inline ArhiMat4 arhi_mat4_identity(void)
{
    ArhiMat4 r = arhi_mat4_zero();
    r.m[0] = 1.0f;
    r.m[5] = 1.0f;
    r.m[10] = 1.0f;
    r.m[15] = 1.0f;
    return r;
}

#define ARHI_MAT4_AT(mat, column, row) ((mat).m[(uint32_t)(column) * 4u + (uint32_t)(row)])

static inline ArhiMat4 arhi_mat4_mul(ArhiMat4 a, ArhiMat4 b)
{
    ArhiMat4 r;
    for (uint32_t c = 0; c < 4; ++c) {
        for (uint32_t row = 0; row < 4; ++row) {
            float sum = 0.0f;
            for (uint32_t k = 0; k < 4; ++k) {
                sum += ARHI_MAT4_AT(a, k, row) * ARHI_MAT4_AT(b, c, k);
            }
            ARHI_MAT4_AT(r, c, row) = sum;
        }
    }
    return r;
}

static inline ArhiMat4 arhi_mat4_translation(ArhiVec3 t)
{
    ArhiMat4 r = arhi_mat4_identity();
    ARHI_MAT4_AT(r, 3, 0) = t.x;
    ARHI_MAT4_AT(r, 3, 1) = t.y;
    ARHI_MAT4_AT(r, 3, 2) = t.z;
    return r;
}

static inline ArhiMat4 arhi_mat4_rotation_x(float radians)
{
    const float c = cosf(radians);
    const float s = sinf(radians);
    ArhiMat4 r = arhi_mat4_identity();
    ARHI_MAT4_AT(r, 1, 1) = c;
    ARHI_MAT4_AT(r, 2, 1) = -s;
    ARHI_MAT4_AT(r, 1, 2) = s;
    ARHI_MAT4_AT(r, 2, 2) = c;
    return r;
}

static inline ArhiMat4 arhi_mat4_rotation_y(float radians)
{
    const float c = cosf(radians);
    const float s = sinf(radians);
    ArhiMat4 r = arhi_mat4_identity();
    ARHI_MAT4_AT(r, 0, 0) = c;
    ARHI_MAT4_AT(r, 2, 0) = s;
    ARHI_MAT4_AT(r, 0, 2) = -s;
    ARHI_MAT4_AT(r, 2, 2) = c;
    return r;
}

static inline ArhiMat4 arhi_mat4_rotation_z(float radians)
{
    const float c = cosf(radians);
    const float s = sinf(radians);
    ArhiMat4 r = arhi_mat4_identity();
    ARHI_MAT4_AT(r, 0, 0) = c;
    ARHI_MAT4_AT(r, 1, 0) = -s;
    ARHI_MAT4_AT(r, 0, 1) = s;
    ARHI_MAT4_AT(r, 1, 1) = c;
    return r;
}

// Right-handed look-at matrix.
static inline ArhiMat4 arhi_mat4_look_at(ArhiVec3 eye, ArhiVec3 target, ArhiVec3 up)
{
    const ArhiVec3 f = arhi_vec3_normalize(arhi_vec3_sub(target, eye));
    const ArhiVec3 s = arhi_vec3_normalize(arhi_vec3_cross(f, up));
    const ArhiVec3 u = arhi_vec3_cross(s, f);

    ArhiMat4 r = arhi_mat4_identity();
    ARHI_MAT4_AT(r, 0, 0) = s.x;
    ARHI_MAT4_AT(r, 1, 0) = s.y;
    ARHI_MAT4_AT(r, 2, 0) = s.z;
    ARHI_MAT4_AT(r, 0, 1) = u.x;
    ARHI_MAT4_AT(r, 1, 1) = u.y;
    ARHI_MAT4_AT(r, 2, 1) = u.z;
    ARHI_MAT4_AT(r, 0, 2) = -f.x;
    ARHI_MAT4_AT(r, 1, 2) = -f.y;
    ARHI_MAT4_AT(r, 2, 2) = -f.z;
    ARHI_MAT4_AT(r, 3, 0) = -arhi_vec3_dot(s, eye);
    ARHI_MAT4_AT(r, 3, 1) = -arhi_vec3_dot(u, eye);
    ARHI_MAT4_AT(r, 3, 2) = arhi_vec3_dot(f, eye);
    return r;
}

// Right-handed perspective projection mapping depth to [0, 1] (Vulkan/WebGPU
// clip depth range) with clip-space +Y pointing up (WebGPU convention; the
// Vulkan backend flips its viewport to match).
static inline ArhiMat4 arhi_mat4_perspective(float fovYRadians, float aspect, float nearZ, float farZ)
{
    const float f = 1.0f / tanf(fovYRadians * 0.5f);
    ArhiMat4 r = arhi_mat4_zero();
    ARHI_MAT4_AT(r, 0, 0) = f / aspect;
    ARHI_MAT4_AT(r, 1, 1) = f;
    ARHI_MAT4_AT(r, 2, 2) = farZ / (nearZ - farZ);
    ARHI_MAT4_AT(r, 2, 3) = -1.0f;
    ARHI_MAT4_AT(r, 3, 2) = (farZ * nearZ) / (nearZ - farZ);
    return r;
}

// Gauss-Jordan inverse; returns a zero matrix when the input is singular.
static inline ArhiMat4 arhi_mat4_inverse(ArhiMat4 mat)
{
    double aug[4][8];
    memset(aug, 0, sizeof(aug));
    for (int row = 0; row < 4; ++row) {
        for (int column = 0; column < 4; ++column) {
            aug[row][column] = (double)ARHI_MAT4_AT(mat, (uint32_t)column, (uint32_t)row);
        }
        aug[row][4 + row] = 1.0;
    }

    for (int column = 0; column < 4; ++column) {
        int pivot = column;
        for (int row = column + 1; row < 4; ++row) {
            if (fabs(aug[row][column]) > fabs(aug[pivot][column])) {
                pivot = row;
            }
        }
        if (fabs(aug[pivot][column]) <= 1e-12) {
            return arhi_mat4_zero();
        }
        if (pivot != column) {
            for (int c = 0; c < 8; ++c) {
                const double temp = aug[column][c];
                aug[column][c] = aug[pivot][c];
                aug[pivot][c] = temp;
            }
        }
        const double divisor = aug[column][column];
        for (int c = 0; c < 8; ++c) {
            aug[column][c] /= divisor;
        }
        for (int row = 0; row < 4; ++row) {
            if (row == column) {
                continue;
            }
            const double factor = aug[row][column];
            if (factor == 0.0) {
                continue;
            }
            for (int c = 0; c < 8; ++c) {
                aug[row][c] -= factor * aug[column][c];
            }
        }
    }

    ArhiMat4 result;
    for (int row = 0; row < 4; ++row) {
        for (int column = 0; column < 4; ++column) {
            ARHI_MAT4_AT(result, (uint32_t)column, (uint32_t)row) = (float)aug[row][4 + column];
        }
    }
    return result;
}

#ifdef __cplusplus
}
#endif
