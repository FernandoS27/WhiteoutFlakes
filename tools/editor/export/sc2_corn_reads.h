#pragma once

// ============================================================================
// How a StarCraft II writer reads the properties its lane plan placed
// (SC2_CORN_EXPORT_DESIGN.md §4.3): a constant folded into the code, a lane read
// from its `Game.*` attribute, a clocked one from its curve over the clock.
// The particle writer and the ribbon writer share it.
// ============================================================================

#include "cfx_program.h"
#include "cfx_text.h"
#include "sc2_corn_lanes.h"

#include <algorithm>
#include <set>
#include <string>

namespace whiteout::flakes::cfx {

class Sc2Reads {
public:
    /// @p samplers gains the clocked curves, each once.
    Sc2Reads(const Sc2CornLanePlan& lanes, CfxWriter& samplers) : lanes_(lanes), samplers_(samplers) {}

    /// @p lane's attribute in a local of @p p, once.
    std::string Attribute(Layer& L, Program& p, CornLane lane) const {
        L.attributes.insert(CornLaneAttribute(lane));
        const std::string key = "attr" + std::to_string(static_cast<int>(lane));
        const auto found = p.read.find(key);
        if (found != p.read.end())
            return found->second;
        const std::string local = "w_l" + std::to_string(static_cast<int>(lane));
        p.Let(local, "f32", CornLaneRead(lane));
        p.read[key] = local;
        return local;
    }

    /// A clocked property's curve, sampled at the clock into a local.
    std::string Curve(Layer& L, Program& p, u32 index) {
        const Sc2CornCurve& c = lanes_.curves[index];
        const std::string k = std::to_string(index);
        const std::string handle = "w_hc" + k;
        if (curves_.insert(handle).second) {
            samplers_.Blank();
            for (const std::string& line : Lines(CfxCurve(handle, c.components, c.keys)))
                samplers_.Line(line);
        }
        const std::string sampler = "w_sc" + k;
        if (std::none_of(L.samplers.begin(), L.samplers.end(), [&](const auto& s) { return s.first == sampler; }))
            L.samplers.emplace_back(sampler, handle);
        static constexpr const char* kTypes[] = {"f32", "f32", "f32x2", "f32x3", "f32x4"};
        static constexpr const char* kSamplers[] = {"samplerCurve1C", "samplerCurve1C", "samplerCurve2C",
                                                    "samplerCurve3C", "samplerCurve4C"};
        p.Need(sampler, kSamplers[std::min<u32>(c.components, 4)]);
        const std::string local = "w_vc" + k;
        if (p.read.insert({local, local}).second) {
            const std::string clock = Attribute(L, p, lanes_.clockLane);
            p.Let(local, kTypes[std::min<u32>(c.components, 4)], sampler + ".sample(" + clock + ")");
        }
        return local;
    }

    /// Component @p c of @p property, as CFX.
    std::string Comp(Layer& L, Program& p, u32 property, u32 c = 0) {
        const Sc2CornRead* read = lanes_.find(property);
        if (read == nullptr)
            return "0.0";
        if (!read->animated)
            return CfxFloat(read->value[c]);
        if (read->clocked) {
            const std::string v = Curve(L, p, read->curve);
            static constexpr const char* kLane[] = {".x", ".y", ".z", ".w"};
            return read->components == 1 ? v : v + kLane[c];
        }
        return Attribute(L, p, read->lanes[c]);
    }

    /// A three-component property as one f32x3.
    std::string Vec3(Layer& L, Program& p, u32 property) {
        const Sc2CornRead* read = lanes_.find(property);
        if (read == nullptr)
            return CfxVec3(0, 0, 0);
        if (!read->animated)
            return CfxVec3(read->value[0], read->value[1], read->value[2]);
        return "#f32x3(" + Comp(L, p, property, 0) + ", " + Comp(L, p, property, 1) + ", " +
               Comp(L, p, property, 2) + ")";
    }

private:
    const Sc2CornLanePlan& lanes_;
    CfxWriter& samplers_;
    std::set<std::string> curves_;
};

} // namespace whiteout::flakes::cfx
