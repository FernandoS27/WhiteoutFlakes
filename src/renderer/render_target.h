#pragma once

#include "gfx/gfx.h"
#include "whiteout/flakes/display.h"
#include "whiteout/flakes/enums.h"
#include "whiteout/flakes/types.h"

#include <memory>

namespace whiteout::flakes::renderer {

namespace core {
class IRenderProfile;
}
namespace profiles::diablo4 {
class D4PoseHistory;
}

// Public-API value types are re-imported into the renderer-internal namespace
// so existing code that says `whiteout::flakes::renderer::Rect` /
// `whiteout::flakes::renderer::RenderMode` / etc. keeps compiling. The
// canonical definitions live in include/whiteout/flakes/{types,enums,display}.h.
using ::whiteout::flakes::DebugView;
using ::whiteout::flakes::DebugViewFamily;
using ::whiteout::flakes::DisplayFlags;
using ::whiteout::flakes::IblMode;
using ::whiteout::flakes::LightingMode;
using ::whiteout::flakes::Rect;
using ::whiteout::flakes::RenderMode;
using ::whiteout::flakes::RenderTargetId;

struct RenderTarget {
    RenderTargetId id = 0;
    gfx::SwapChainHandle swap = gfx::SwapChainHandle::Invalid;

    gfx::TextureHandle color = gfx::TextureHandle::Invalid;

    gfx::TextureHandle colorLinear = gfx::TextureHandle::Invalid;

    // The format `color` was actually created with — the swap chain's real
    // back-buffer format, or the offscreen colour format the host asked for.
    // The composite PSOs have to be built against it: an offscreen target is
    // not always kSdSceneFormat, and guessing that is how a tonemap ends up
    // writing through a PSO whose RTV format is not the view's.
    gfx::Format colorFormat = gfx::Format::Unknown;

    // The offscreen scene. Float for every HDR profile; a profile that renders
    // a gamma scene offscreen (IRenderProfile::OffscreenScene) gets it in its
    // own format, and `hdrColorFormat` says which this one is.
    gfx::TextureHandle hdrColor = gfx::TextureHandle::Invalid;
    gfx::Format hdrColorFormat = gfx::Format::Unknown;
    gfx::TextureHandle depth = gfx::TextureHandle::Invalid;

    // G-buffer auxiliary color attachments. The HD opaque scene pass binds
    // `hdrColor` (slot 0), `linearDepth` (slot 1, R32F view-space Z), and
    // `normalBuffer` (slot 2, RGBA8 encoded world normal) as a single MRT
    // render pass — mirrors W3 Reforged's `s_worldFBHD` layout (depth +
    // 3 colors). Consumed by later post-process passes (SSAO, fog,
    // distortion). SD mode leaves these `Invalid` — its single-RT pass
    // never references them.
    gfx::TextureHandle linearDepth = gfx::TextureHandle::Invalid;
    gfx::TextureHandle normalBuffer = gfx::TextureHandle::Invalid;
    // Slot 3 of the M3 sidecar (.rgb linear albedo, .a mono spec intensity),
    // bound only when the frame profile declares TargetSlot::GBufferDiffuse.
    // Read by the DeferredLights pass. Created for every target like the two
    // above — the WC3 frames simply never bind it.
    gfx::TextureHandle gbufDiffuse = gfx::TextureHandle::Invalid;
    // World of Warcraft 12.1's light buffer (t11): the `.m2` point lights'
    // squared sum per pixel, RGBA16F. Created for every target like the ones
    // above; only a WoW frame with its prepass writes it.
    gfx::TextureHandle lightBuffer = gfx::TextureHandle::Invalid;
    // World of Warcraft 12.1's shadow mask (t12), RGBA8, likewise.
    gfx::TextureHandle shadowMask = gfx::TextureHandle::Invalid;
    // World of Warcraft 12.1's ASSAO output, R16Unorm, likewise.
    gfx::TextureHandle wowAo = gfx::TextureHandle::Invalid;
    // The depth copy without the grid's ground, R32F, likewise: what the soft
    // fades read, so nothing fades into or hides under a floor that is only lines.
    gfx::TextureHandle softDepth = gfx::TextureHandle::Invalid;
    // See-Through's face pass (MeshOverlayRenderer::BeginFacePass): its colour,
    // RGBA16F, and a depth of its own. Made on first use.
    gfx::TextureHandle faceColor = gfx::TextureHandle::Invalid;
    gfx::TextureHandle faceDepth = gfx::TextureHandle::Invalid;

    // Previous frame's linearDepth. Written at the end of GTAO's temporal
    // pass (copy of the current frame's linearDepth) and sampled at the
    // top of next frame's temporal pass to detect disocclusion: a large
    // delta between the depth here at prevUv and the depth a static
    // reprojection predicts means the prev-frame surface is no longer
    // visible, so the history sample is rejected.
    gfx::TextureHandle linearDepthHistory = gfx::TextureHandle::Invalid;

    // GTAO ambient-occlusion buffers. Four R8_UNORM scalars + an RGBA8
    // bent normal, all full-res, HD-only.
    //   aoBufferRaw      — noisy GTAO output from the main pass.
    //   aoBufferDenoised — spatial-denoised, pre-temporal.
    //   aoBuffer         — final factor read by the apply pass that
    //                      modulates hdrColor via Zero/SrcColor blend.
    //   aoBufferHistory  — previous frame's final factor; GtaoService
    //                      ping-pongs (`aoBuffer`, `aoBufferHistory`)
    //                      role each frame to avoid a copy.
    //   bentNormalBuffer — view-space bent normal (xyz = n*0.5+0.5,
    //                      w = visibility). MRT slot 1 of the main pass.
    // SD mode leaves all five Invalid.
    gfx::TextureHandle aoBufferRaw = gfx::TextureHandle::Invalid;
    gfx::TextureHandle aoBufferDenoised = gfx::TextureHandle::Invalid;
    gfx::TextureHandle aoBuffer = gfx::TextureHandle::Invalid;
    gfx::TextureHandle aoBufferHistory = gfx::TextureHandle::Invalid;
    gfx::TextureHandle bentNormalBuffer = gfx::TextureHandle::Invalid;

    // GTAO temporal bookkeeping, per-target. This used to live on GtaoService
    // as single members, which silently broke once more than one viewport
    // renders into its own target in a frame: viewport B's temporal pass would
    // reproject against viewport A's camera (prevViewProj) and sample A's last
    // AO texture, smearing one view's occlusion across the other. Keeping it
    // here — beside the ping-pong textures it indexes — makes each target carry
    // its own history. `historyGen` is matched against GtaoService's reset
    // generation so a global ResetHistory() (render-mode flip, resize)
    // invalidates every target's history without enumerating them.
    struct GtaoTemporalState {
        Matrix44f prevViewProj = Matrix44f::identity();
        gfx::TextureHandle lastAoOutput = gfx::TextureHandle::Invalid;
        u32 pingPong = 0; // even/odd selects aoBuffer vs aoBufferHistory as "current"
        u32 historyGen = 0;
        bool prevValid = false;
        // The profile THIS target last rendered with. A profile change
        // invalidates GTAO history — the G-buffer isn't populated by every
        // frame shape, and the previous-camera matrices map onto a
        // now-different opaque scene. Detected per target, not globally:
        // history is per-target, so a different viewport (e.g. an embedded HD
        // thumbnail while the main view is SD) must NOT reset ours.
        //
        // Keyed on the profile rather than the render mode because since P5
        // the profile is what decides the frame's shape, and a scene whose
        // ProductId changes swaps profiles without touching the mode. Null
        // until the first render, so the first frame doesn't spuriously
        // invalidate.
        const core::IRenderProfile* lastProfile = nullptr;
    } gtao;

    // Bloom scratch buffers. Full-res HDR scratch the bloom pass ping-pongs
    // between for extract → blur-H → blur-V → combine. After the combine
    // pass the composited HDR scene+bloom lives in `bloomScratchB`; the
    // service blits it back over `hdrColor` so the tonemap downstream is
    // unaware of bloom. Both formats match `hdrColor`'s HDR format.
    gfx::TextureHandle bloomScratchA = gfx::TextureHandle::Invalid;
    gfx::TextureHandle bloomScratchB = gfx::TextureHandle::Invalid;

    // Diablo II Resurrected's SMAA (profiles/diablo2r/d2r_antialiasing.h): its
    // passes' targets and the temporal history, per target as GTAO's is. Made
    // on first use at the target's size; not part of any other frame.
    struct D2rSmaaState {
        gfx::TextureHandle edges = gfx::TextureHandle::Invalid;
        gfx::TextureHandle neighbour = gfx::TextureHandle::Invalid;
        gfx::TextureHandle output = gfx::TextureHandle::Invalid;
        // Ping-ponged by `frame`: this frame's, then the last one's.
        gfx::TextureHandle velocity[2] = {gfx::TextureHandle::Invalid, gfx::TextureHandle::Invalid};
        gfx::TextureHandle depth[2] = {gfx::TextureHandle::Invalid, gfx::TextureHandle::Invalid};
        gfx::TextureHandle history[2] = {gfx::TextureHandle::Invalid, gfx::TextureHandle::Invalid};
        // The game's four, written in turn.
        gfx::TextureHandle luma[4] = {gfx::TextureHandle::Invalid, gfx::TextureHandle::Invalid,
                                      gfx::TextureHandle::Invalid, gfx::TextureHandle::Invalid};
        i32 width = 0;
        i32 height = 0;
        // Counts the temporal frames: its low bit picks the jitter and the
        // ping-pong, its low two bits the luma history written.
        u32 frame = 0;
        // How many frames in a row the temporal pass has run, so the history
        // it reads was written; any other frame resets it.
        u32 run = 0;
        Matrix44f prevViewProj = Matrix44f::identity();

        void Release(gfx::IGFXDevice& gfx) {
            for (gfx::TextureHandle* t : {&edges, &neighbour, &output, &velocity[0], &velocity[1], &depth[0],
                                          &depth[1], &history[0], &history[1], &luma[0], &luma[1], &luma[2],
                                          &luma[3]}) {
                if (*t != gfx::TextureHandle::Invalid)
                    gfx.Destroy(*t);
                *t = gfx::TextureHandle::Invalid;
            }
            width = height = 0;
            run = 0;
        }
    } d2rSmaa;

    // Diablo IV's temporal anti-aliasing (profiles/diablo4/d4_antialiasing.h),
    // per target as the SMAA's state is, and made as it is.
    struct D4TaaState {
        gfx::TextureHandle weight = gfx::TextureHandle::Invalid;
        // Ping-ponged by `frame`: this frame's result, then the last one's.
        gfx::TextureHandle history[2] = {gfx::TextureHandle::Invalid, gfx::TextureHandle::Invalid};
        i32 width = 0;
        i32 height = 0;
        // Counts the frames resolved: the jitter's phase and the ping-pong.
        u32 frame = 0;
        // How many in a row, so the last result is there to read.
        u32 run = 0;
        // What the last one showed; another scene starts over.
        const void* scene = nullptr;
        Matrix44f prevViewProj = Matrix44f::identity();

        void Release(gfx::IGFXDevice& gfx) {
            for (gfx::TextureHandle* t : {&weight, &history[0], &history[1]}) {
                if (*t != gfx::TextureHandle::Invalid)
                    gfx.Destroy(*t);
                *t = gfx::TextureHandle::Invalid;
            }
            width = height = 0;
            run = 0;
        }
    } d4Taa;

    // Diablo IV's last frame here, its velocities' other end. Made on first use.
    std::shared_ptr<profiles::diablo4::D4PoseHistory> d4Poses;

    /// The scene's size: every texture here but `color`. Over the output's in a
    /// supersampled Warcraft III HD frame, the same in all others.
    i32 width = 0;
    i32 height = 0;
    /// `color`'s, which is the window's.
    i32 outputWidth = 0;
    i32 outputHeight = 0;
};

} // namespace whiteout::flakes::renderer
