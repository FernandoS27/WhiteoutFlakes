#include "renderer/particle/d4/d4_material_anim.h"

#include <utility>

namespace whiteout::flakes::renderer::particle::d4 {

const MaterialMotion::Texture* MaterialMotion::TextureAt(i32 slot) const {
    for (const Texture& t : textures)
        if (t.slot == slot)
            return &t;
    return nullptr;
}

const Vector4f* MaterialMotion::ValueOf(i32 id) const {
    for (const Value& v : values)
        if (v.id == id)
            return &v.value;
    return nullptr;
}

MaterialAnim::MaterialAnim(std::shared_ptr<const MaterialAnimDesc> desc, u32 seed, const EvalCtx* c)
    : desc_(std::move(desc)), seed_(seed) {
    if (!desc_)
        return;
    // Stands for the game's process-wide stream, as an emitter's own does.
    MwcRng global = MwcRng::Seed(~seed);
    states_.resize(desc_->textures.size());
    motion_.textures.resize(desc_->textures.size());
    motion_.values.resize(desc_->values.size());
    for (usize i = 0; i < states_.size(); ++i) {
        TexAnimInit(desc_->textures[i], seed, global, states_[i], c);
        motion_.textures[i].slot = desc_->textures[i].slot;
        motion_.textures[i].flipbook = FlipbookRow(desc_->textures[i]);
    }
    for (usize i = 0; i < desc_->values.size(); ++i)
        motion_.values[i].id = desc_->values[i].id;
    Evaluate(c ? *c : EvalCtx{});
}

u32 MaterialAnim::Step(f32 dt, f32 clock, const EvalCtx* c) {
    // An over-life flipbook follows the context's time and period.
    const f32 age = c ? c->time : 0.0f, life = c ? c->period : 0.0f;
    u32 out = 0;
    for (usize i = 0; i < states_.size(); ++i) {
        const u32 step = TexAnimStep(desc_->textures[i], states_[i], dt, age, life, c, clock);
        if (i == 1)
            out = step;
    }
    return out;
}

void MaterialAnim::Evaluate(const EvalCtx& c) {
    for (usize i = 0; i < states_.size(); ++i) {
        motion_.textures[i].rows = TexAnimRows(desc_->textures[i], states_[i], &c);
        motion_.textures[i].frame = states_[i].frame;
    }
    for (usize i = 0; i < motion_.values.size(); ++i) {
        const MaterialAnimDesc::Value& v = desc_->values[i];
        motion_.values[i].value = v.vector ? DrawVec4(v.path, v.id, seed_, c, {})
                                           : Vector4f{DrawFloat(v.path, v.id, seed_, c, 0.0f), 0.0f, 0.0f, 0.0f};
    }
}

Vector4f FlipbookRow(const TexAnim& t) {
    const bool flipbook = t.kind == TexAnimKind::FrameByFrame || t.kind == TexAnimKind::FrameByFrameCurve;
    if (!flipbook || !t.bound || t.frames.empty())
        return {1.0f, 1.0f, 1.0f, 0.0f};
    return {t.frames[0].u1, t.frames[0].v1, static_cast<f32>(t.frames.size()), t.playbackMode == 2 ? 1.0f : 0.0f};
}

} // namespace whiteout::flakes::renderer::particle::d4
