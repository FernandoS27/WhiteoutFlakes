#include "ui/workspaces/effects/effect_backdrop.h"

#include "edit/effect_view.h"

#include <whiteout/models/wem/model.h>
#include <whiteout/models/wem/native/m3_native.h>
#include <whiteout/models/wem/native/mdx_native.h>

#include <variant>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;
namespace native = ::whiteout::models::wem::native;

namespace {

/// What a StarCraft material's blend does to the pixels under it.
edit::EffectBackdrop M3Backdrop(const wem::Document& document, u32 model, wem::ProfileId profile, u32 slot) {
    const wem::Material* material =
        slot != wem::kInvalidIndex ? wem::Resolve(document.models[model], slot, profile) : nullptr;
    const auto* block = material ? std::get_if<native::M3Material>(&material->Native()) : nullptr;
    const auto* standard = block ? std::get_if<native::M3Standard>(&block->body) : nullptr;
    if (!standard)
        return edit::EffectBackdrop::Dark;
    switch (standard->blendMode) {
    case native::M3BlendMode::Opaque:
    case native::M3BlendMode::AlphaBlend:
        return edit::EffectBackdrop::Checker;
    case native::M3BlendMode::Mod:
    case native::M3BlendMode::Mod2x:
        return edit::EffectBackdrop::Grey;
    default:
        return edit::EffectBackdrop::Dark;
    }
}

} // namespace

edit::EffectBackdrop AutoBackdrop(const wem::Document& document, u32 model, wem::ProfileId profile, const wem::Node& node) {
    if (const auto* sc2 = std::get_if<wem::Sc2ParticleEmitterPayload>(&node.payload))
        return M3Backdrop(document, model, profile, sc2->materialSlot);
    if (const auto* sc2 = std::get_if<wem::Sc2RibbonEmitterPayload>(&node.payload))
        return M3Backdrop(document, model, profile, sc2->materialSlot);
    if (const auto* pre2 = std::get_if<wem::Wc3ParticleEmitter2Payload>(&node.payload)) {
        switch (pre2->filter) {
        case wem::Wc3ParticleFilter::Blend:
        case wem::Wc3ParticleFilter::AlphaKey:
            return edit::EffectBackdrop::Checker;
        case wem::Wc3ParticleFilter::Modulate:
            return edit::EffectBackdrop::Grey;
        default:
            return edit::EffectBackdrop::Dark;
        }
    }
    if (const auto* ribbon = std::get_if<wem::Wc3RibbonEmitterPayload>(&node.payload)) {
        const wem::Material* material =
            ribbon->materialSlot != wem::kInvalidIndex ? wem::Resolve(document.models[model], ribbon->materialSlot, profile)
                                                       : nullptr;
        const auto* block = material ? std::get_if<native::MdxMaterial>(&material->Native()) : nullptr;
        if (block && !block->layers.empty()) {
            switch (block->layers.front().filterMode) {
            case native::MdxFilterMode::None:
            case native::MdxFilterMode::Transparent:
            case native::MdxFilterMode::Blend:
                return edit::EffectBackdrop::Checker;
            case native::MdxFilterMode::Modulate:
                return edit::EffectBackdrop::Grey;
            default:
                return edit::EffectBackdrop::Dark;
            }
        }
        return edit::EffectBackdrop::Dark;
    }
    if (std::holds_alternative<wem::Wc3ParticleEmitter1Payload>(node.payload))
        return edit::EffectBackdrop::Grey;
    return edit::EffectBackdrop::Dark;
}

} // namespace whiteout::flakes
