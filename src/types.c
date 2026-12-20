// Implementations of the free functions declared in arhi/types.h (they were
// inline functions in the former C++ header).

#include "arhi/types.h"

const char* arhi_backend_name(ArhiBackend backend)
{
    switch (backend) {
    case ARHI_BACKEND_VULKAN:
        return "vulkan";
    case ARHI_BACKEND_WEBGPU:
        return "webgpu";
    case ARHI_BACKEND_AUTO:
    default:
        return "auto";
    }
}

uint32_t arhi_format_pixel_size(ArhiFormat format)
{
    switch (format) {
    case ARHI_FORMAT_R8G8B8A8_UNORM:
    case ARHI_FORMAT_R8G8B8A8_SRGB:
    case ARHI_FORMAT_B8G8R8A8_UNORM:
    case ARHI_FORMAT_B8G8R8A8_SRGB:
    case ARHI_FORMAT_R32_FLOAT:
    case ARHI_FORMAT_D32_FLOAT:
        return 4;
    case ARHI_FORMAT_R32G32_FLOAT:
        return 8;
    case ARHI_FORMAT_R32G32B32_FLOAT:
        return 12;
    case ARHI_FORMAT_R32G32B32A32_FLOAT:
        return 16;
    case ARHI_FORMAT_UNDEFINED:
    default:
        return 0;
    }
}

uint32_t arhi_vertex_format_size(ArhiVertexFormat format)
{
    switch (format) {
    case ARHI_VERTEX_FORMAT_FLOAT:
        return 4;
    case ARHI_VERTEX_FORMAT_FLOAT2:
        return 8;
    case ARHI_VERTEX_FORMAT_FLOAT3:
        return 12;
    case ARHI_VERTEX_FORMAT_FLOAT4:
    case ARHI_VERTEX_FORMAT_UINT4:
        return 16;
    case ARHI_VERTEX_FORMAT_UNORM8_4:
        return 4;
    default:
        return 0;
    }
}
