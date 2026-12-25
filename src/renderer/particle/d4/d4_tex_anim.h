#pragma once

// A texture's animation (`ptTexAnim`): its state from birth to step, and the
// UV transform it stands at. Particles, sub-objects, trails and ropes share it.

#include "renderer/particle/d4/d4_emitter_desc.h"
#include "renderer/particle/d4/d4_path.h"

#include <array>

namespace whiteout::flakes::renderer::particle::d4 {

/// A scroll's state, `sub_140D55F20`'s block to +48 (Translation and
/// TranslationCurve).
struct ScrollState {
    f32 clock = 0.0f;                    // +0
    f32 u = 0.0f, uSpeed = 0.0f;         // +4, +8
    f32 uScale = 1.0f;                   // +12: the U scale scalar's
    f32 uRandom = 0.0f;                  // +16: the U curve's draw
    f32 v = 0.0f, vSpeed = 0.0f;         // +20, +24
    f32 vScale = 1.0f;                   // +28
    f32 vRandom = 0.0f;                  // +32
    f32 uSpeedBase = 0.0f;               // +36
    f32 vSpeedBase = 0.0f;               // +40
    f32 turn = 0.0f, turnSpeed = 0.0f;   // +44, +48
};

/// A texture's animation state, `sub_140D55F20`'s block from +56; the
/// comments are the frame kinds' offsets there.
struct TexAnimState {
    f32 prev = 0.0f;  // +0
    f32 frame = 0.0f; // +4: the frame; the curve's time
    i32 frameInt = 0; // +8: the frame drawn
    f32 limit = 0.0f; // +12: frames - 0.0001; the curve's duration
    f32 rate = 0.0f;  // +16
    f32 delay = 0.0f; // +20; the curve's frame count
    f32 start = 0.0f; // +24
    u32 seed = 0;     // +88: the curve's
    ScrollState scroll;
};

/// `sub_140D55F20`: a texture's state at birth off @p seed, the system
/// stream's word. @p global stands for the game's process-wide stream, which
/// a layer with its own random seed draws from; that layer's start also reads
/// the game's start time, taken as 0. @p c is the particle's texture context
/// (P+192) the scroll's scalars read; null skips them, as the game does.
void TexAnimInit(const TexAnim& t, u32 seed, MwcRng& global, TexAnimState& s, const EvalCtx* c = nullptr);
/// `sub_140D56710`: one step of @p dt. @p age and @p life are what an
/// over-life layer follows (ctx+4, ctx+8). @p clock is what a scroll with flag
/// 4 measures its step against; a billboard passes 0. Bit 0 when the frames
/// ended or wrapped.
u32 TexAnimStep(const TexAnim& t, TexAnimState& s, f32 dt, f32 age, f32 life, const EvalCtx* c = nullptr,
                f32 clock = 0.0f);

/// `TexAnim_Evaluate`'s transform as rows: u' = (0)u + (1)v + (2), v' = (3)u + (4)v + (5).
std::array<f32, 6> TexAnimRows(const TexAnim& t, const TexAnimState& s, const EvalCtx* c);

} // namespace whiteout::flakes::renderer::particle::d4
