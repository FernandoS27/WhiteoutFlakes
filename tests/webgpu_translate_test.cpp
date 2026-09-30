// The WebGPU backend's pure format rules: header-only, no device.

#include <catch2/catch_test_macros.hpp>

#include "gfx/webgpu/webgpu_translate.h"

using whiteout::flakes::gfx::webgpu::DepthAspectFormat;

TEST_CASE("a depth-only view of a depth-stencil texture names the depth format", "[webgpu]") {
    // Dawn rejects the combined format on a DepthOnly view, which is what the
    // depth copy samples; every bind group holding it, and the frame, is lost.
    CHECK(DepthAspectFormat(wgpu::TextureFormat::Depth24PlusStencil8) ==
          wgpu::TextureFormat::Depth24Plus);
    CHECK(DepthAspectFormat(wgpu::TextureFormat::Depth32FloatStencil8) ==
          wgpu::TextureFormat::Depth32Float);
    CHECK(DepthAspectFormat(wgpu::TextureFormat::Depth32Float) == wgpu::TextureFormat::Depth32Float);
}
