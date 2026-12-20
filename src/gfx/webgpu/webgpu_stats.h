#pragma once

/// @file webgpu_stats.h
/// @brief Process-wide creation counters of the WebGPU backend, read by the
///        web viewer's boot gate (packages/whiteout-js-viewer/native). Two
///        clock reads per created object; nothing else.

#include "whiteout/flakes/types.h"

namespace whiteout::flakes::gfx::webgpu {

struct CreationStats {
    u64 shaderModules = 0;
    u64 renderPipelines = 0;
    // Time spent inside CreateShader / CreateGraphicsPipeline on the calling
    // thread: the module and pipeline calls plus the WGSL scans.
    u64 shaderMicros = 0;
    u64 pipelineMicros = 0;
    // Render pipelines the browser is compiling in the background.
    u64 pendingPipelines = 0;
};

CreationStats GetCreationStats();

} // namespace whiteout::flakes::gfx::webgpu
