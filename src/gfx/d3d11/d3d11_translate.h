#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <cassert>
#include <d3d11.h>
#include <dxgi.h>

#include "gfx/gfx_pipeline_types.h"

namespace whiteout::flakes::gfx::d3d11 {

template <typename T>
inline void SafeRelease(T*& ptr) {
    if (ptr) {
        ptr->Release();
        ptr = nullptr;
    }
}

inline DXGI_FORMAT ToDXGI(Format f) {
    switch (f) {
    case Format::R8_UNORM:
        return DXGI_FORMAT_R8_UNORM;
    case Format::R8G8_UNORM:
        return DXGI_FORMAT_R8G8_UNORM;
    case Format::R8G8B8A8_UNORM:
        return DXGI_FORMAT_R8G8B8A8_UNORM;
    case Format::R8G8B8A8_UNORM_SRGB:
        return DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    case Format::R8G8B8A8_UINT:
        return DXGI_FORMAT_R8G8B8A8_UINT;
    case Format::R8G8B8A8_SNORM:
        return DXGI_FORMAT_R8G8B8A8_SNORM;
    case Format::R16G16_SNORM:
        return DXGI_FORMAT_R16G16_SNORM;
    case Format::R16G16B16A16_SNORM:
        return DXGI_FORMAT_R16G16B16A16_SNORM;
    case Format::B8G8R8A8_UNORM:
        return DXGI_FORMAT_B8G8R8A8_UNORM;
    case Format::B8G8R8A8_UNORM_SRGB:
        return DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
    case Format::R16_UNORM:
        return DXGI_FORMAT_R16_UNORM;
    case Format::R16_FLOAT:
        return DXGI_FORMAT_R16_FLOAT;
    case Format::R16G16_UNORM:
        return DXGI_FORMAT_R16G16_UNORM;
    case Format::R16G16_FLOAT:
        return DXGI_FORMAT_R16G16_FLOAT;
    case Format::R16G16B16A16_UINT:
        return DXGI_FORMAT_R16G16B16A16_UINT;
    case Format::R16G16B16A16_UNORM:
        return DXGI_FORMAT_R16G16B16A16_UNORM;
    case Format::R16G16B16A16_FLOAT:
        return DXGI_FORMAT_R16G16B16A16_FLOAT;
    case Format::R11G11B10_FLOAT:
        return DXGI_FORMAT_R11G11B10_FLOAT;
    case Format::R10G10B10A2_UNORM:
        return DXGI_FORMAT_R10G10B10A2_UNORM;
    case Format::R16_UINT:
        return DXGI_FORMAT_R16_UINT;
    case Format::R32_UINT:
        return DXGI_FORMAT_R32_UINT;
    case Format::R32_FLOAT:
        return DXGI_FORMAT_R32_FLOAT;
    case Format::R32G32_FLOAT:
        return DXGI_FORMAT_R32G32_FLOAT;
    case Format::R32G32B32_FLOAT:
        return DXGI_FORMAT_R32G32B32_FLOAT;
    case Format::R32G32B32A32_FLOAT:
        return DXGI_FORMAT_R32G32B32A32_FLOAT;
    case Format::D24_UNORM_S8_UINT:
        return DXGI_FORMAT_D24_UNORM_S8_UINT;
    case Format::D32_FLOAT:
        return DXGI_FORMAT_D32_FLOAT;
    case Format::D32_FLOAT_S8_UINT:
        return DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
    case Format::BC1_UNORM:
        return DXGI_FORMAT_BC1_UNORM;
    case Format::BC1_UNORM_SRGB:
        return DXGI_FORMAT_BC1_UNORM_SRGB;
    case Format::BC2_UNORM:
        return DXGI_FORMAT_BC2_UNORM;
    case Format::BC2_UNORM_SRGB:
        return DXGI_FORMAT_BC2_UNORM_SRGB;
    case Format::BC3_UNORM:
        return DXGI_FORMAT_BC3_UNORM;
    case Format::BC3_UNORM_SRGB:
        return DXGI_FORMAT_BC3_UNORM_SRGB;
    case Format::BC4_UNORM:
        return DXGI_FORMAT_BC4_UNORM;
    case Format::BC5_UNORM:
        return DXGI_FORMAT_BC5_UNORM;
    case Format::BC6H_UF16:
        return DXGI_FORMAT_BC6H_UF16;
    case Format::BC7_UNORM:
        return DXGI_FORMAT_BC7_UNORM;
    case Format::BC7_UNORM_SRGB:
        return DXGI_FORMAT_BC7_UNORM_SRGB;
    default:
        return DXGI_FORMAT_UNKNOWN;
    }
}

inline D3D11_PRIMITIVE_TOPOLOGY ToD3D11(PrimitiveTopology t) {
    switch (t) {
    case PrimitiveTopology::TriangleList:
        return D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
    case PrimitiveTopology::TriangleStrip:
        return D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP;
    case PrimitiveTopology::LineList:
        return D3D11_PRIMITIVE_TOPOLOGY_LINELIST;
    default:
        return D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
    }
}

inline D3D11_CULL_MODE ToD3D11(CullMode c) {
    switch (c) {
    case CullMode::None:
        return D3D11_CULL_NONE;
    case CullMode::Back:
        return D3D11_CULL_BACK;
    case CullMode::Front:
        return D3D11_CULL_FRONT;
    default:
        return D3D11_CULL_BACK;
    }
}

inline D3D11_FILL_MODE ToD3D11(FillMode f) {
    switch (f) {
    case FillMode::Solid:
        return D3D11_FILL_SOLID;
    case FillMode::Wireframe:
        return D3D11_FILL_WIREFRAME;
    default:
        return D3D11_FILL_SOLID;
    }
}

inline D3D11_COMPARISON_FUNC ToD3D11(CompareOp op) {
    switch (op) {
    case CompareOp::Never:
        return D3D11_COMPARISON_NEVER;
    case CompareOp::Less:
        return D3D11_COMPARISON_LESS;
    case CompareOp::LessEqual:
        return D3D11_COMPARISON_LESS_EQUAL;
    case CompareOp::Equal:
        return D3D11_COMPARISON_EQUAL;
    case CompareOp::Greater:
        return D3D11_COMPARISON_GREATER;
    case CompareOp::GreaterEqual:
        return D3D11_COMPARISON_GREATER_EQUAL;
    case CompareOp::Always:
        return D3D11_COMPARISON_ALWAYS;
    case CompareOp::NotEqual:
        return D3D11_COMPARISON_NOT_EQUAL;
    default:
        return D3D11_COMPARISON_LESS_EQUAL;
    }
}

inline D3D11_STENCIL_OP ToD3D11(StencilOp op) {
    switch (op) {
    case StencilOp::Zero:
        return D3D11_STENCIL_OP_ZERO;
    case StencilOp::Replace:
        return D3D11_STENCIL_OP_REPLACE;
    case StencilOp::IncrementClamp:
        return D3D11_STENCIL_OP_INCR_SAT;
    case StencilOp::DecrementClamp:
        return D3D11_STENCIL_OP_DECR_SAT;
    case StencilOp::Invert:
        return D3D11_STENCIL_OP_INVERT;
    case StencilOp::IncrementWrap:
        return D3D11_STENCIL_OP_INCR;
    case StencilOp::DecrementWrap:
        return D3D11_STENCIL_OP_DECR;
    case StencilOp::Keep:
    default:
        return D3D11_STENCIL_OP_KEEP;
    }
}

inline D3D11_BLEND ToD3D11(BlendFactor bf) {
    switch (bf) {
    case BlendFactor::Zero:
        return D3D11_BLEND_ZERO;
    case BlendFactor::One:
        return D3D11_BLEND_ONE;
    case BlendFactor::SrcAlpha:
        return D3D11_BLEND_SRC_ALPHA;
    case BlendFactor::InvSrcAlpha:
        return D3D11_BLEND_INV_SRC_ALPHA;
    case BlendFactor::SrcColor:
        return D3D11_BLEND_SRC_COLOR;
    case BlendFactor::DstColor:
        return D3D11_BLEND_DEST_COLOR;
    case BlendFactor::InvSrcColor:
        return D3D11_BLEND_INV_SRC_COLOR;
    case BlendFactor::InvDstColor:
        return D3D11_BLEND_INV_DEST_COLOR;
    case BlendFactor::DstAlpha:
        return D3D11_BLEND_DEST_ALPHA;
    case BlendFactor::InvDstAlpha:
        return D3D11_BLEND_INV_DEST_ALPHA;
    case BlendFactor::SecondOutput:
        return D3D11_BLEND_SRC1_COLOR;
    default:
        return D3D11_BLEND_ONE;
    }
}

inline D3D11_BLEND_OP ToD3D11(BlendOp op) {
    switch (op) {
    case BlendOp::Add:
        return D3D11_BLEND_OP_ADD;
    case BlendOp::Subtract:
        return D3D11_BLEND_OP_SUBTRACT;
    default:
        return D3D11_BLEND_OP_ADD;
    }
}

inline D3D11_FILTER ToD3D11Filter(Filter minF, Filter magF) {
    if (minF == Filter::Point && magF == Filter::Point)
        return D3D11_FILTER_MIN_MAG_MIP_POINT;
    if (minF == Filter::Linear && magF == Filter::Linear)
        return D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    if (minF == Filter::Point && magF == Filter::Linear)
        return D3D11_FILTER_MIN_POINT_MAG_MIP_LINEAR;

    return D3D11_FILTER_MIN_LINEAR_MAG_MIP_POINT;
}

inline D3D11_FILTER ToD3D11FilterComparison(Filter minF, Filter magF) {
    if (minF == Filter::Point && magF == Filter::Point)
        return D3D11_FILTER_COMPARISON_MIN_MAG_MIP_POINT;
    if (minF == Filter::Linear && magF == Filter::Linear)
        return D3D11_FILTER_COMPARISON_MIN_MAG_MIP_LINEAR;
    if (minF == Filter::Point && magF == Filter::Linear)
        return D3D11_FILTER_COMPARISON_MIN_POINT_MAG_MIP_LINEAR;
    return D3D11_FILTER_COMPARISON_MIN_LINEAR_MAG_MIP_POINT;
}

inline D3D11_TEXTURE_ADDRESS_MODE ToD3D11(AddressMode a) {
    switch (a) {
    case AddressMode::Wrap:
        return D3D11_TEXTURE_ADDRESS_WRAP;
    case AddressMode::Clamp:
        return D3D11_TEXTURE_ADDRESS_CLAMP;
    case AddressMode::Mirror:
        return D3D11_TEXTURE_ADDRESS_MIRROR;
    default:
        return D3D11_TEXTURE_ADDRESS_WRAP;
    }
}

inline UINT FormatByteSize(Format f) {
    switch (f) {
    case Format::R16_UINT:
        return 2;
    case Format::R32_UINT:
        return 4;
    case Format::R32_FLOAT:
        return 4;
    case Format::R32G32_FLOAT:
        return 8;
    case Format::R32G32B32_FLOAT:
        return 12;
    case Format::R32G32B32A32_FLOAT:
        return 16;
    case Format::R8G8B8A8_UNORM:
        return 4;
    case Format::R8G8B8A8_UINT:
        return 4;
    case Format::B8G8R8A8_UNORM:
    case Format::B8G8R8A8_UNORM_SRGB:
        return 4;
    default:
        return 0;
    }
}

} // namespace whiteout::flakes::gfx::d3d11
