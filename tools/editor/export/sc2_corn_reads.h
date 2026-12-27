#pragma once

// ============================================================================
// How a StarCraft II writer reads the properties its lane plan placed
// (SC2_CORN_EXPORT_DESIGN.md §4.3): a constant folded into the code, a lane read
// from its `Game.*` attribute, a clocked one from its curve over the clock.
// The particle writer and the ribbon writer share it.
// ============================================================================

#include "cfx_program.h"
#include "cfx_text.h"
#include "m2_corn_writer.h"
#include "sc2_corn_lanes.h"
#include "sc2_corn_sheet.h"

#include "renderer/sc2/sc2_element.h"

#include <algorithm>
#include <cmath>
#include <set>
#include <string>
#include <vector>

namespace whiteout::flakes::cfx {

/// The vertex colour that shows @p rgb as StarCraft II does over a sheet of
/// @p level (`Sc2CornSheet::level`): the display's curve there, less what the
/// sheet's own power makes of that shade.
inline std::string Sc2Shown(const std::string& rgb, f32 level) {
    if (level >= 1.0f)
        return "sc2.shown(" + rgb + ")";
    return "sc2.shown((" + rgb + ") * " + CfxFloat(level) + ".xxx) * " + CfxFloat(std::pow(level, -kSc2SheetPower)) +
           ".xxx";
}

/// What a renderer that draws @p s calls its texture. The game bends the scene
/// by a renderer with a distortion map and none for its colour.
inline std::string Sc2MapOf(const Sc2CornSheet& s) {
    return s.distorts ? "Distortion.DistortionMap" : "Diffuse.DiffuseMap";
}

/// The material line of a @p geometry that bends the scene, "Billboard" or
/// "Ribbon". A geometry's default material always names a colour map, and the
/// game draws the renderer by that one.
inline std::string Sc2DistortionMaterial(const std::string& geometry) {
    return "material = \"Popcorn/Library/PopcornFXCore/Materials/Distortion_" + geometry + ".pkma\";";
}

/// How much of the scene a blend that multiplies it leaves under @p rgb.
inline std::string Sc2Leaves(const std::string& rgb) {
    const auto& w = kSc2MultiplyWeights;
    return "dot(" + rgb + ", #f32x3(" + CfxFloat(w[0]) + ", " + CfxFloat(w[1]) + ", " + CfxFloat(w[2]) + "))";
}

/// The renderer of @p s reads its alpha through a map: for what its masks have
/// past 1, for its alpha test, or because it multiplies the scene.
inline bool Sc2Remaps(const Sc2CornSheet& s) {
    return (s.alphaTest > 0.0f || s.alphaSteps != 0 || s.multiplies()) && s.transparentType != "AdditiveNoAlpha";
}
inline CornGeneratedTexture Sc2AlphaMap(const Sc2CornSheet& s) {
    if (s.multiplies())
        return s.blend == 5 ? CornGeneratedTexture::Sc2MultiplyLut2x : CornGeneratedTexture::Sc2MultiplyLut;
    return Sc2AlphaLutFor(s.alphaSteps, s.alphaTest > 0.0f);
}

class Sc2Reads {
public:
    /// @p samplers gains the clocked curves, each once: a child's reads share
    /// its parent's (@p shared).
    Sc2Reads(const Sc2CornLanePlan& lanes, CfxWriter& samplers, Sc2Reads* shared = nullptr)
        : lanes_(lanes), samplers_(samplers), written_(shared != nullptr ? shared->written_ : &curves_) {}
    Sc2Reads(const Sc2Reads&) = delete;
    Sc2Reads& operator=(const Sc2Reads&) = delete;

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
        if (written_->insert(handle).second) {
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

    /// StarCraft II's noise table on @p L, for the functions of sc2/noise.cfx
    /// that take @p dimensions.
    void Noise(Layer& L, int dimensions) {
        const auto& table = renderer::sc2::GlobalNoiseTable();
        const auto add = [&](const std::string& handle, const std::string& name, u32 channels, auto value) {
            if (written_->insert(handle).second) {
                std::vector<CfxCurveKey> keys;
                for (u32 i = 0; i < 256; ++i)
                    keys.push_back({static_cast<f32>(i), value(i)});
                samplers_.Blank();
                for (const std::string& line : Lines(CfxCurve(handle, channels, keys)))
                    samplers_.Line(line);
            }
            if (std::none_of(L.samplers.begin(), L.samplers.end(), [&](const auto& s) { return s.first == name; }))
                L.samplers.emplace_back(name, handle);
        };
        add("w_hnp", "w_snp", 1, [&](u32 i) { return std::vector<f32>{static_cast<f32>(table.PermEntry(i))}; });
        if (dimensions == 1)
            add("w_hn1", "w_sn1", 1, [&](u32 i) { return std::vector<f32>{table.Grad1Entry(i)}; });
        if (dimensions == 2)
            add("w_hn2", "w_sn2", 2, [&](u32 i) {
                const Vector2f g = table.Grad2Entry(i);
                return std::vector<f32>{g.x, g.y};
            });
        if (dimensions == 3)
            add("w_hng", "w_sng", 3, [&](u32 i) {
                const Vector3f g = table.Grad3Entry(i);
                return std::vector<f32>{g.x, g.y, g.z};
            });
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

    /// @p value times each of @p factors.
    std::string Times(Layer& L, Program& p, const std::string& value, const std::vector<Sc2CornProperty>& factors) {
        std::string out = value;
        for (const Sc2CornProperty factor : factors)
            out += " * " + Comp(L, p, factor);
        return out;
    }

    /// @p value while every visibility of @p gates shows the emitter, else 0.
    std::string Gated(Layer& L, Program& p, const std::string& value, const std::vector<Sc2CornProperty>& gates) {
        std::string out = value;
        for (const Sc2CornProperty gate : gates)
            out += " * select(" + Comp(L, p, gate) + " > 0.5, 1.0, 0.0)";
        return gates.empty() ? out : "(" + out + ")";
    }

private:
    const Sc2CornLanePlan& lanes_;
    CfxWriter& samplers_;
    std::set<std::string> curves_;
    std::set<std::string>* written_;
};

/// The emitter's velocity an element inherits (`PushParentVelocity`): its
/// travel over StarCraft II's last eight steps, over their time. A step is a
/// frame here, or the frames that make a sixtieth of a second. `RingInit` arms
/// the emitter layer's @p in; `Ring` pushes the frame and leaves `w_pvel`. The
/// layer has `w_now`, `w_dt` and `w_first`, its first frame, which steps nothing.
inline constexpr int kSc2RingSteps = 8;

inline void RingInit(Program& in) {
    in.Let("w_z4", "f32x4", "#f32x4(w_o0.x - w_o0.x, w_o0.x - w_o0.x, w_o0.x - w_o0.x, w_o0.x - w_o0.x)");
    in.Store("w_era", "f32x4", "w_z4");
    for (int k = 0; k < kSc2RingSteps; ++k)
        in.Store("w_er" + std::to_string(k), "f32x4", "w_z4");
}

inline void Ring(Program& ev, const std::string& last) {
    const std::string open = ev.Read("w_era", "f32x4");
    std::string steps[kSc2RingSteps];
    for (int k = 0; k < kSc2RingSteps; ++k)
        steps[k] = ev.Read("w_er" + std::to_string(k), "f32x4");
    ev.Let("w_rm", "f32x3", "w_now - " + last);
    ev.Let("w_ro", "f32x4", "select(w_first, " + open + ", " + open + " + #f32x4(w_rm.x, w_rm.y, w_rm.z, w_dt))");
    ev.Let("w_rtap", "bool", "w_ro.w > 0.016");
    ev.Store("w_era", "f32x4", "select(w_rtap, w_ro - w_ro, w_ro)");
    std::string kept = steps[0];
    for (int k = 1; k + 1 < kSc2RingSteps; ++k)
        kept += " + " + steps[k];
    ev.Let("w_rs", "f32x4", kept + " + select(w_rtap, w_ro, " + steps[kSc2RingSteps - 1] + ")");
    for (int k = kSc2RingSteps - 1; k > 0; --k)
        ev.Store("w_er" + std::to_string(k), "f32x4", "select(w_rtap, " + steps[k - 1] + ", " + steps[k] + ")");
    ev.Store("w_er0", "f32x4", "select(w_rtap, w_ro, " + steps[0] + ")");
    ev.Let("w_pvel", "f32x3", "#f32x3(w_rs.x, w_rs.y, w_rs.z) / max(w_rs.w, 0.000001).xxx");
}

inline constexpr const char* kSc2RingNote = "it inherits the whole of its emitter's speed, where StarCraft II loses "
                                            "about half of it near 60 frames a second";

} // namespace whiteout::flakes::cfx
