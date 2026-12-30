#include "m2_corn_emitters.h"

#include "export_clips.h"
#include "refraction_particle_bake.h"

#include "wow_birth_cfx.h"
#include "wow_emitter_cfx.h"
#include "wow_look_cfx.h"
#include "wow_motion_cfx.h"
#include "wow_root_cfx.h"

#include <whiteout/models/m2/structures/base.h>
#include <whiteout/models/wem/nodes/emitters.h>

#include <array>
#include <cctype>
#include <set>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;

namespace {

template <std::size_t N>
std::string_view Text(const uint8_t (&bytes)[N]) {
    return std::string_view(reinterpret_cast<const char*>(bytes), N);
}

/// A file-safe name for the emitter: lower-case ASCII letters, digits, `_`.
std::string BundleName(const std::string& nodeName, u32 node) {
    std::string out;
    for (const char c : nodeName) {
        const unsigned char u = static_cast<unsigned char>(c);
        if (std::isalnum(u) != 0 && u < 0x80) {
            out += static_cast<char>(std::tolower(u));
        } else if (!out.empty() && out.back() != '_') {
            out += '_';
        }
    }
    while (!out.empty() && out.back() == '_') {
        out.pop_back();
    }
    return out.empty() ? "emitter" + std::to_string(node) : out;
}

} // namespace

std::span<const CfxLibraryFile> WowCfxLibrary() {
    static const std::array<CfxLibraryFile, 5> kFiles = {{
        {"wow/root.cfx", Text(cfxlib::kWow_root_Cfx)},
        {"wow/emitter.cfx", Text(cfxlib::kWow_emitter_Cfx)},
        {"wow/birth.cfx", Text(cfxlib::kWow_birth_Cfx)},
        {"wow/motion.cfx", Text(cfxlib::kWow_motion_Cfx)},
        {"wow/look.cfx", Text(cfxlib::kWow_look_Cfx)},
    }};
    return kFiles;
}

M2CornPlan PlanM2CornEmitters(const wem::Document& staged, const M2CornOptions& options) {
    M2CornPlan plan;
    std::set<std::string> names;
    const std::vector<std::string> clipNames = WrittenClipNames(staged);
    for (u32 m = 0; m < staged.models.size(); ++m) {
        const wem::Model& model = staged.models[m];
        for (u32 n = 0; n < model.nodes.size(); ++n) {
            const wem::Node& node = model.nodes.nodes[n];
            if (node.kind != wem::NodeKind::M2ParticleEmitter || node.removed) {
                continue;
            }
            const auto& emitter = std::get<wem::M2ParticleEmitterPayload>(node.payload);
            const wem::ElementRef where(wem::ElementKind::Node, n);
            const std::string label = "particle emitter '" + node.name + "'";
            const bool bends = node.native.find(kM2CornBendNative) != nullptr;
            if (!bends && (emitter.flags & static_cast<u32>(::whiteout::m2::ParticleFlag::Refraction)) != 0) {
                continue; // Left out of the file (`io::DropDistortionEmitters`).
            }
            const std::string refusal = M2CornRefusal(emitter, bends);
            if (!refusal.empty()) {
                ++plan.refused;
                plan.diagnostics.info(wem::DiagCode::LossyKindConversion,
                                      label + " stays a PRE2: " + refusal, where);
                continue;
            }
            M2CornLanePlan lanes = PlanM2CornLanes(staged, m, n);
            if (lanes.overflow) {
                ++plan.refused;
                plan.diagnostics.info(wem::DiagCode::LossyKindConversion,
                                      label + " stays a PRE2: more animated tracks than lanes", where);
                continue;
            }
            M2CornBundleText text = WriteM2CornBundle(staged, m, n, lanes, options);
            std::string guide = M2CornVisibilityGuide(staged, m, n, text.notes, clipNames);
            for (const std::string& note : lanes.notes) {
                plan.diagnostics.info(wem::DiagCode::LossyKindConversion, label + ": " + note, where);
            }
            for (const std::string& note : text.notes) {
                plan.diagnostics.info(wem::DiagCode::LossyKindConversion, label + ": " + note, where);
            }

            const u64 hash = ContentHash(text.files);
            u32 bundle = static_cast<u32>(plan.bundles.size());
            for (u32 b = 0; b < plan.bundles.size(); ++b) {
                if (plan.bundles[b].contentHash == hash) {
                    bundle = b;
                    break;
                }
            }
            if (bundle == plan.bundles.size()) {
                CfxBundle out;
                const std::string base = BundleName(node.name, n);
                out.name = base;
                for (u32 k = 2; names.count(out.name) != 0; ++k) {
                    out.name = base + "_" + std::to_string(k);
                }
                names.insert(out.name);
                out.files = std::move(text.files);
                for (const u32 texture : text.textures) {
                    out.textures.push_back({texture});
                }
                out.generated = text.generated;
                out.contentHash = hash;
                plan.bundles.push_back(std::move(out));
            }
            plan.nodes.push_back({m, n, bundle, std::move(lanes), std::move(guide)});
        }
    }
    return plan;
}

void ApplyM2CornEmitters(wem::Document& staged, const M2CornPlan& plan,
                         std::span<const std::optional<CornEffectUse>> effects) {
    for (const M2CornNodePlan& np : plan.nodes) {
        if (np.bundle >= effects.size() || !effects[np.bundle]) {
            continue;
        }
        wem::Node& node = staged.models[np.model].nodes.nodes[np.node];
        const auto rest = [&](CornLane lane) { return np.lanes.rest[static_cast<std::size_t>(lane)]; };
        wem::Wc3CornEmitterPayload corn;
        // The node's scale reaches the effect as `Game.Scale` (§5), and the
        // statics are the lanes' rest values: the game reads them only where a
        // lane has no track, which no lane the effect reads is left without.
        corn.popcornScaling = true;
        corn.lifespan = rest(CornLane::Lifespan);
        corn.emissionRate = rest(CornLane::EmissionRate);
        corn.speed = rest(CornLane::Speed);
        corn.color = {rest(CornLane::ColorX), rest(CornLane::ColorY), rest(CornLane::ColorZ)};
        corn.alpha = rest(CornLane::Alpha);
        PlayCornEffect(corn, *effects[np.bundle]);
        // The game never samples KPPV, so the sequences the emitter is off in
        // have to be named for it.
        corn.animVisibilityGuide = np.visibilityGuide;
        node.kind = wem::NodeKind::Wc3CornEmitter;
        node.payload = corn;
        ApplyM2CornLanes(staged, np.model, np.node, np.lanes);
        HoldCornColour(staged, np.model, np.node, effects[np.bundle]->lane);
    }
}

} // namespace whiteout::flakes
