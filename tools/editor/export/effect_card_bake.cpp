#include "effect_card_bake.h"

#include "card_atlas.h"
#include "d3_surface_bake.h"
#include "premultiplied_bake.h"
#include "smooth_flipbook.h"
#include "texture_bakes.h"

#include "io/wem/wem_import.h"
#include "whiteout/flakes/content_provider.h"

#include <whiteout/models/wem/materials/ops.h>
#include <whiteout/models/wem/model.h>
#include <whiteout/textures/texture.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <map>
#include <numeric>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace whiteout::flakes {

namespace {

namespace tx = ::whiteout::textures;
namespace wem = ::whiteout::models::wem;
namespace geom = ::whiteout::models::wem::geom;
using wem::kInvalidIndex;

/// A flipbook steps at about this rate through one cycle of its picture, in a
/// power of two of frames between these (at `FlipbookRate::Medium`; see
/// `RateFactor`)...
constexpr f32 kFramesPerSecond = 12.0f;
constexpr u32 kMinFrames = 8;
constexpr u32 kMaxFrames = 64;
/// ...laid out in a grid no wider or taller than this...
constexpr u32 kMaxSheetSide = 4096;
/// ...and every frame of every effect of one model stays inside about this
/// many texels (one 4096 sheet, 22 MB of BC3 with mips), shared evenly between
/// its effects, though never so thin that one gets less than the first. A soft
/// smoke loses nothing at half the source's texel density; a flipbook cut to
/// fewer frames loses its motion: Hope's wings at a quarter of theirs stepped
/// twice a second and read as slow.
constexpr u64 kModelTexelBudget = 1u << 24;
constexpr u64 kMinMaterialTexels = 1u << 20;
constexpr u64 kMaxMaterialTexels = 1u << 24;
/// A picture that moves less than this over half its cycle (RMS of the stored
/// texels) bakes as a still...
constexpr f64 kStillDifference = 0.004;
/// ...and one whose frames do not follow each other — half the step leaves
/// more than this share of the difference, where a steady slide leaves about
/// half — averages each frame over its own slice of the cycle, at enough
/// instants (up to this many) that one differs from the next by no more than
/// the last: a fast scroll inside a slow loop blurs, as the eye sees it,
/// instead of flickering between unrelated pictures. A slide stays sharp.
constexpr f64 kCoherentShare = 0.8;
constexpr u32 kMaxInstants = 8;
constexpr f64 kInstantDifference = 0.03;
/// ...shrinking the resolution no further than this share of the source's
/// texel density before it halves the frames instead: a soft glow keeps its
/// look at a quarter, and its motion only in its frames.
constexpr f32 kMinScale = 0.25f;
/// How far a card's colour is grown past its rim for filtering.
constexpr u32 kDilateTexels = 4;

/// What the frame rate, the frame bounds and the texel budget are multiplied
/// by at @p rate: twice the frames at the same resolution cost twice the texels.
f32 RateFactor(FlipbookRate rate) {
    switch (rate) {
    case FlipbookRate::Low: return 0.5f;
    case FlipbookRate::High: return 2.0f;
    default: return 1.0f;
    }
}

using Rgba = std::array<f32, 4>;

/// The chain's register for one texel, stage samples in hand, unclamped: a
/// `Mod2x` stage takes both colour and alpha past one. The vertex / batch
/// colour stays out: it is a per-draw tint the target keeps (a geoset
/// animation) and a bake would freeze, but for `Chain::tint`. @p gains, where
/// given, are each
/// stage's modulate gains {colour, alpha} in place of the ops' own.
Rgba Evaluate(const std::vector<wem::CombinerStage>& stages, const std::vector<Rgba>& samples,
              const std::vector<std::array<f32, 2>>& gains) {
    using Op = wem::CombinerOp;
    f32 rgb[3] = {1, 1, 1};
    f32 alpha = 1.0f;
    f32 seedAlpha = 1.0f;
    for (std::size_t i = 0; i < stages.size(); ++i) {
        const Rgba& t = samples[i];
        const Op op = stages[i].rgb;
        const f32 rgbGain = i < gains.size() ? gains[i][0] : op == Op::Mod2x ? 2.0f : 1.0f;
        const f32 alphaGain = i < gains.size() ? gains[i][1] : stages[i].alpha == Op::Mod2x ? 2.0f : 1.0f;
        for (int c = 0; c < 3; ++c) {
            // A Pass seeding the chain leaves the register white: Diablo III's
            // wings take their colour from the stages after their shape.
            if (op == Op::Pass) {
                continue;
            }
            if (i == 0 || op == Op::Opaque) {
                rgb[c] = t[c];
                continue;
            }
            switch (op) {
            case Op::Mod:
            case Op::Mod2x: rgb[c] *= rgbGain * t[c]; break;
            case Op::Add: rgb[c] += t[c]; break;
            case Op::AddAlpha: rgb[c] += t[c] * t[3]; break;
            case Op::Decal:
            case Op::Fade: rgb[c] += (t[c] - rgb[c]) * t[3]; break;
            case Op::MaskedMod: rgb[c] *= t[c] + (1.0f - t[c]) * seedAlpha; break;
            case Op::MaskedMod2x: rgb[c] *= 2.0f * t[c] + (1.0f - 2.0f * t[c]) * seedAlpha; break;
            default: break;
            }
        }
        switch (stages[i].alpha) {
        case Op::Opaque: alpha = t[3]; break;
        case Op::Mod:
        case Op::Mod2x: alpha = (i == 0 ? 1.0f : alpha) * alphaGain * t[3]; break;
        case Op::Add: alpha = i == 0 ? t[3] : alpha + t[3]; break;
        default: break; // Pass: the stage leaves alpha alone
        }
        if (i == 0) {
            seedAlpha = t[3];
        }
    }
    return {rgb[0], rgb[1], rgb[2], alpha};
}

bool IsEnv(const wem::CombinerStage& stage) {
    return stage.input.mapping != wem::UVMappingMode::ExplicitUV;
}

/// Whether the chain is one no MDX pass stack draws: a second textured stage
/// that multiplies, over a base whose framebuffer is still the scene (a
/// Modulate pass there multiplies the world through the card). An opaque or
/// keyed base is left alone — there the framebuffer IS the chain's colour.
bool NeedsBake(const wem::CommonMaterial& common, const wem::CombinersBody& body) {
    switch (common.blend) {
    case wem::BlendMode::AlphaBlend:
    case wem::BlendMode::Additive:
    case wem::BlendMode::AdditiveAlpha:
    case wem::BlendMode::BlendAdd:
    case wem::BlendMode::PremultipliedAlpha:
        break;
    default:
        return false;
    }
    u32 textured = 0;
    bool multiplies = false;
    for (std::size_t i = 0; i < body.stages.size(); ++i) {
        const wem::CombinerStage& stage = body.stages[i];
        if (IsEnv(stage)) {
            return false; // view-dependent: no texture holds it
        }
        if (!stage.input.hasTexture()) {
            continue;
        }
        ++textured;
        const auto mod = [](wem::CombinerOp op) {
            return op == wem::CombinerOp::Mod || op == wem::CombinerOp::Mod2x;
        };
        multiplies = multiplies || (i > 0 && (mod(stage.rgb) || mod(stage.alpha)));
    }
    return textured >= 2 && multiplies;
}

/// One channel of a stage's UV transform: its keys on a global loop, or a
/// single value when every key it has agrees.
struct Keys {
    std::vector<f32> times;
    std::vector<std::array<f32, 4>> values;
    bool stepped = false;
    f32 period = 0.0f; ///< the loop the keys repeat on; 0 for a single value

    std::array<f32, 4> at(f32 t, const std::array<f32, 4>& rest) const {
        if (values.empty()) {
            return rest;
        }
        if (period > 0.0f) {
            t = std::fmod(t, period);
        }
        if (times.size() < 2 || t <= times.front()) {
            return values.front();
        }
        for (std::size_t k = 1; k < times.size(); ++k) {
            if (t < times[k]) {
                if (stepped) {
                    return values[k - 1];
                }
                const f32 s = (t - times[k - 1]) / std::max(times[k] - times[k - 1], 1e-6f);
                std::array<f32, 4> out;
                for (int c = 0; c < 4; ++c) {
                    out[c] = values[k - 1][c] + (values[k][c] - values[k - 1][c]) * s;
                }
                return out;
            }
        }
        return values.back();
    }
};

/// How one stage's UVs move: the keyed translation, rotation and scale of a
/// World of Warcraft texture transform, plus a constant scroll rate.
struct Motion {
    Keys translate;
    Keys rotate; ///< a quaternion
    Keys scale;
    Vector2f rate{0, 0};
    f32 period = 0.0f;        ///< seconds of the longest moving loop; 0 when the stage is still
    u32 clip = kInvalidIndex; ///< the global loop that period rides
    bool perSequence = false; ///< moves only inside sequences: no loop to flip through
    bool turns = false;       ///< rotates or scales at a rate, which a flipbook here does not follow

    /// The client's composition (`CM2Model::AnimateTextureTransformMT`, as
    /// `M2ModelAdapter::EvaluateTextureTransforms` draws it):
    /// `uv' = ((uv + t - 0.5) * S * R) + 0.5`.
    Vector2f apply(Vector2f uv, f32 t) const {
        const std::array<f32, 4> tr = translate.at(t, {0, 0, 0, 0});
        const std::array<f32, 4> q = rotate.at(t, {0, 0, 0, 1});
        const std::array<f32, 4> sc = scale.at(t, {1, 1, 1, 0});
        const f32 len = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
        const Quaternion r = len > 1e-6f ? Quaternion{q[0] / len, q[1] / len, q[2] / len, q[3] / len}
                                         : Quaternion{0, 0, 0, 1};
        const Matrix44f rot = Matrix44f::rotation(r).transpose();
        const f32 px = uv.x + tr[0] + rate.x * t - 0.5f;
        const f32 py = uv.y + tr[1] + rate.y * t - 0.5f;
        return {sc[0] * rot.data[0][0] * px + sc[1] * rot.data[1][0] * py + 0.5f,
                sc[0] * rot.data[0][1] * px + sc[1] * rot.data[1][1] * py + 0.5f};
    }
};

bool IsGlobalLoop(const wem::Clip& clip) {
    return wem::hasFlag(clip.flags, wem::ClipFlags::AutoPlay) &&
           wem::hasFlag(clip.flags, wem::ClipFlags::WorldClocked);
}

/// @p track's values as up to four floats a key, or nothing when its type is
/// not one a UV channel keys.
std::optional<std::vector<std::array<f32, 4>>> KeyValues(const wem::AnimChannel& channel,
                                                         const wem::SubTrack& track) {
    u32 components = 0;
    switch (channel.valueType) {
    case geom::AttrType::F32: components = 1; break;
    case geom::AttrType::F32x2: components = 2; break;
    case geom::AttrType::F32x3: components = 3; break;
    case geom::AttrType::F32x4:
    case geom::AttrType::Quat: components = 4; break;
    default: return std::nullopt;
    }
    if (!track.wellSized(channel.valueType)) {
        return std::nullopt;
    }
    const u32 stride = wem::ValuesPerKey(track.interp) * components;
    const auto* values = reinterpret_cast<const f32*>(track.values.data());
    std::vector<std::array<f32, 4>> out;
    for (std::size_t k = 0; k < track.keyCount(); ++k) {
        std::array<f32, 4> v{0, 0, 0, 0};
        for (u32 c = 0; c < components; ++c) {
            v[c] = values[k * stride + c];
        }
        if (channel.target.channel == wem::Channel::UvRotate && components == 1) {
            // An angle about the UV centre, as a quaternion about +Z.
            v = {0.0f, 0.0f, std::sin(v[0] * 0.5f), std::cos(v[0] * 0.5f)};
        }
        out.push_back(v);
    }
    return out;
}

bool AllEqual(const std::vector<std::array<f32, 4>>& values, const std::array<f32, 4>& to) {
    return std::all_of(values.begin(), values.end(), [&](const std::array<f32, 4>& v) {
        for (int c = 0; c < 4; ++c) {
            if (std::abs(v[c] - to[c]) > 1e-5f) {
                return false;
            }
        }
        return true;
    });
}

Motion MotionOf(const wem::Document& document, u32 modelIndex, const wem::CommonMaterial& common,
                wem::ProfileId profile, u32 slot, u32 look, u32 ordinal) {
    Motion motion;
    const wem::Model& model = document.models[modelIndex];
    for (const wem::MaterialFeature& feature : common.features) {
        const wem::UvAnimationFeature* uv = feature.uvAnimation();
        if (uv == nullptr || feature.layer != ordinal) {
            continue;
        }
        if (uv->scrollRate.x != 0.0f || uv->scrollRate.y != 0.0f) {
            motion.rate = uv->scrollRate;
            // The time the slowest axis takes to cover one tile.
            for (const f32 r : {uv->scrollRate.x, uv->scrollRate.y}) {
                if (r != 0.0f) {
                    motion.period = std::max(motion.period, 1.0f / std::abs(r));
                }
            }
        }
        motion.turns = motion.turns || uv->rotateRate != 0.0f || uv->scaleRate.x != 0.0f ||
                       uv->scaleRate.y != 0.0f;
        for (const wem::AnimChannel& channel : model.animChannels.channels) {
            const wem::TrackTarget& target = channel.target;
            if (target.kind != wem::TrackTarget::Kind::MaterialFeature ||
                target.material.profile != profile || target.material.slot != slot ||
                target.material.look != look || target.sub != feature.id) {
                continue;
            }
            Keys* keys = target.channel == wem::Channel::UvTranslate ? &motion.translate
                         : target.channel == wem::Channel::UvRotate  ? &motion.rotate
                         : target.channel == wem::Channel::UvScale   ? &motion.scale
                                                                     : nullptr;
            if (keys == nullptr) {
                continue;
            }
            for (std::size_t c = 0; c < document.clips.size(); ++c) {
                const wem::Clip& clip = document.clips[c];
                if (clip.model != modelIndex) {
                    continue;
                }
                for (const wem::SubTrackContainer& container : clip.containers) {
                    const wem::SubTrack* track = container.find(channel.id);
                    if (track == nullptr || track->keyCount() == 0) {
                        continue;
                    }
                    const std::optional<std::vector<std::array<f32, 4>>> values =
                        KeyValues(channel, *track);
                    if (!values) {
                        continue;
                    }
                    // A value every key of every clip agrees on is a constant,
                    // whichever clips key it: Blizzard writes a scale of 1 on a
                    // loop of two equal keys, and a one-array track reaches
                    // every sequence. Neither moves anything.
                    const bool still = AllEqual(*values, values->front());
                    if (still && keys->period == 0.0f &&
                        (keys->values.empty() || AllEqual(*values, keys->values.front()))) {
                        keys->values = {values->front()};
                        continue;
                    }
                    if (!IsGlobalLoop(clip)) {
                        motion.perSequence = true;
                        continue;
                    }
                    if (still) {
                        continue;
                    }
                    keys->times = track->times;
                    keys->values = *values;
                    keys->stepped = track->interp == wem::Interpolation::Step;
                    keys->period = clip.duration;
                    if (clip.duration > motion.period) {
                        motion.period = clip.duration;
                        motion.clip = static_cast<u32>(c);
                    }
                }
            }
        }
    }
    return motion;
}

/// How a card's texels reach the screen, and so what of them averages.
enum class Drawn : u8 {
    Straight, ///< colour and alpha, each its own
    /// Colour times alpha is added (`SRC_ALPHA, ONE`), so what counts is that
    /// product, clamped once: clamping each on its own darkens every texel
    /// where one passes one and the other does not (colour 1.5 at alpha 0.5
    /// adds 0.75, not 0.5).
    Weighted,
    Over,  ///< blend 7: the colour is added whole and the alpha hides
    Added, ///< blend 7 where it is mostly glow: the alpha is left out
};

/// What a material's chain reads: its stages, each one's picture (or its
/// constant) and how each one's UVs move.
struct Chain {
    std::vector<wem::CombinerStage> stages;
    std::vector<std::optional<tx::Texture>> images;
    std::vector<Motion> motions;
    /// The modulate gains the source states past its ops (`D3StageGains`);
    /// empty where the ops say it all.
    std::vector<std::array<f32, 2>> gains;
    /// What the texels take of the draw's own tint (`FoldTint`).
    Rgba tint{1, 1, 1, 1};
    Drawn drawn = Drawn::Straight;

    /// Whether a texel is written as light: a colour at full strength, and its
    /// strength in the alpha.
    bool adds() const {
        return drawn == Drawn::Weighted || drawn == Drawn::Added;
    }

    /// What the chain's register @p v puts on screen, in the terms texels
    /// average in.
    Rgba store(const Rgba& v) const {
        if (adds()) {
            const f32 a = drawn == Drawn::Added ? 1.0f : std::max(v[3], 0.0f);
            return {std::clamp(v[0] * a, 0.0f, 1.0f), std::clamp(v[1] * a, 0.0f, 1.0f),
                    std::clamp(v[2] * a, 0.0f, 1.0f), 1.0f};
        }
        return {std::clamp(v[0], 0.0f, 1.0f), std::clamp(v[1], 0.0f, 1.0f),
                std::clamp(v[2], 0.0f, 1.0f), std::clamp(v[3], 0.0f, 1.0f)};
    }

    /// The texel written for @p v (as `store` gives it). An added colour is
    /// split back into a colour at full strength and its strength in alpha:
    /// their product is the same, and a faint glow kept as colour alone falls
    /// under BC3's five bits a channel (0.03 a step) where its alpha has eight.
    /// Blend 7's the same way, where its light is no less than what it hides.
    Rgba encode(const Rgba& v) const {
        if (drawn == Drawn::Straight) {
            return v;
        }
        const f32 strength = StraightAlpha(v, adds());
        if (strength <= 0.0f) {
            return {0.0f, 0.0f, 0.0f, 0.0f};
        }
        return {v[0] / strength, v[1] / strength, v[2] / strength, strength};
    }

    /// The texel stored for a point whose UV in each set @p uvOf gives, at time @p t.
    template <class UvOf>
    Rgba shade(UvOf&& uvOf, f32 t, std::vector<Rgba>& samples) const {
        samples.resize(stages.size());
        for (std::size_t i = 0; i < stages.size(); ++i) {
            const wem::TextureInput& input = stages[i].input;
            if (!images[i]) {
                samples[i] = {input.constant.x, input.constant.y, input.constant.z,
                              input.constant.w};
                continue;
            }
            const Vector2f uv = motions[i].apply(input.uvTransform.apply(uvOf(input.uvSet)), t);
            samples[i] = SampleBilinear(*images[i], uv, input.wrapU != wem::WrapMode::Clamp,
                                        input.wrapV != wem::WrapMode::Clamp);
        }
        Rgba v = Evaluate(stages, samples, gains);
        for (std::size_t c = 0; c < v.size(); ++c) {
            v[c] *= tint[c];
        }
        return store(v);
    }
};

/// One corner of a face the cards are made of, and the triangle corner it
/// draws through (an index into `Cards::triangles`).
struct Corner {
    u32 mesh;
    u32 halfedge;
    u32 triangleCorner;
};

struct Gathered {
    card_atlas::Cards cards;
    std::vector<Corner> corners;
    /// Triangles (each its polygon's first) whose faces meet at an edge of the
    /// model: a seam the picture has to agree across.
    std::vector<std::pair<u32, u32>> seams;
};

/// @p ring turned to start at its least vertex and run towards the lesser of
/// that vertex's neighbours, so a face and its mirror image read alike.
std::vector<u32> CanonicalRing(const std::vector<u32>& ring) {
    const std::size_t n = ring.size();
    const std::size_t least =
        static_cast<std::size_t>(std::min_element(ring.begin(), ring.end()) - ring.begin());
    const bool backwards = n > 2 && ring[(least + n - 1) % n] < ring[(least + 1) % n];
    std::vector<u32> out(n);
    for (std::size_t k = 0; k < n; ++k) {
        out[k] = ring[backwards ? (least + n - k) % n : (least + k) % n];
    }
    return out;
}

/// Every base-level face drawn by @p slot, as cards over the UV sets 0..@p sets-1.
///
/// What a point of a card shows is a function of its UVs alone, so corners
/// weld on the UVs of every set — not on position, not on the mesh's own
/// vertex — and a face whose corners are another's draws through the other's
/// triangles. The one rule takes in triangle soup (Dimensius' nebula disc is
/// 820 triangles over 2,366 vertices, and a card per triangle bakes it as
/// grain), a mirrored half and a double-sided card, each of which otherwise
/// bakes the same texels again: the fire owl's 2,096 triangles are 1,501 shapes.
/// Over the meshes that cross into @p options' Warcraft III (`io::CrossesTo`):
/// a skin profile the export leaves out has no card worth baking.
std::optional<Gathered> GatherCards(const wem::Model& model, u32 slot, u32 sets,
                                    const MdxExportOptions& options, std::string& whyNot) {
    Gathered out;
    out.cards.uvSets.resize(sets);
    std::map<std::vector<f32>, u32> vertexOf;
    // Per distinct polygon: each of its vertices' triangle corner.
    std::map<std::vector<u32>, std::vector<std::pair<u32, u32>>> polygonOf;
    // Each model edge (mesh, both ends' positions) and the polygons meeting there.
    std::map<std::array<f32, 7>, std::vector<u32>> byEdge;
    u32 polygons = 0;
    for (std::size_t m = 0; m < model.meshes.size(); ++m) {
        const wem::Mesh& mesh = model.meshes[m];
        if (!io::CrossesTo(mesh, options.profile, options.skinProfile)) {
            continue;
        }
        const std::span<const Vector3f> position =
            mesh.attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
        std::vector<std::span<const Vector2f>> uv(sets);
        for (u32 s = 0; s < sets; ++s) {
            uv[s] = mesh.attributes.get<Vector2f>(geom::names::uv(s), geom::Domain::Halfedge);
        }
        const geom::Topology& topology = mesh.topology();
        for (u32 section = 0; section < mesh.sections.size(); ++section) {
            if (mesh.sections[section].materialSlot != slot) {
                continue;
            }
            for (u32 s = 0; s < sets; ++s) {
                if (uv[s].empty()) {
                    whyNot = "a mesh drawing it has no uv" + std::to_string(s);
                    return std::nullopt;
                }
            }
            if (!mesh.hasConnectivity()) {
                whyNot = "a mesh drawing it is not manifold";
                return std::nullopt;
            }
            for (const u32 face : mesh.facesOfSection(section)) {
                std::vector<u32> ring;
                std::vector<u32> halfedges;
                std::vector<u32> vertices;
                for (const geom::HalfedgeId h : topology.fh(geom::FaceId(face))) {
                    std::vector<f32> key;
                    for (u32 s = 0; s < sets; ++s) {
                        key.push_back(uv[s][h.index()].x);
                        key.push_back(uv[s][h.index()].y);
                    }
                    const auto [it, fresh] =
                        vertexOf.emplace(std::move(key), static_cast<u32>(vertexOf.size()));
                    if (fresh) {
                        for (u32 s = 0; s < sets; ++s) {
                            out.cards.uvSets[s].push_back(uv[s][h.index()]);
                        }
                    }
                    ring.push_back(it->second);
                    halfedges.push_back(static_cast<u32>(h.index()));
                    vertices.push_back(topology.from(h).index());
                }
                const auto [it, fresh] = polygonOf.try_emplace(CanonicalRing(ring));
                if (fresh && ring.size() >= 3) {
                    // The fan's corners: ring corner 0 and 1 in the first
                    // triangle, corner k in triangle k-2's third slot.
                    const u32 firstTriangle = static_cast<u32>(out.cards.triangles.size() / 3);
                    for (std::size_t k = 2; k < ring.size(); ++k) {
                        out.cards.triangles.insert(out.cards.triangles.end(),
                                                   {ring[0], ring[k - 1], ring[k]});
                        out.cards.faces.push_back(polygons);
                    }
                    for (std::size_t k = 0; k < ring.size(); ++k) {
                        it->second.emplace_back(
                            ring[k], k < 2 ? firstTriangle * 3 + static_cast<u32>(k)
                                           : (firstTriangle + static_cast<u32>(k) - 2) * 3 + 2);
                    }
                    ++polygons;
                }
                for (std::size_t k = 0; k < ring.size(); ++k) {
                    u32 corner = kInvalidIndex;
                    for (const auto& [vertex, at] : it->second) {
                        if (vertex == ring[k]) {
                            corner = at;
                            break;
                        }
                    }
                    out.corners.push_back({static_cast<u32>(m), halfedges[k], corner});
                }
                if (it->second.empty()) {
                    continue;
                }
                const u32 first = it->second.front().second / 3;
                for (std::size_t k = 0; k < vertices.size(); ++k) {
                    const u32 a = vertices[k];
                    const u32 b = vertices[(k + 1) % vertices.size()];
                    if (a >= position.size() || b >= position.size()) {
                        continue;
                    }
                    std::array<f32, 3> p{position[a].x, position[a].y, position[a].z};
                    std::array<f32, 3> q{position[b].x, position[b].y, position[b].z};
                    if (q < p) {
                        std::swap(p, q);
                    }
                    byEdge[{static_cast<f32>(m), p[0], p[1], p[2], q[0], q[1], q[2]}].push_back(
                        first);
                }
            }
        }
    }
    if (out.cards.triangles.empty()) {
        whyNot.clear(); // only a finer level draws it, and staging drops those
        return std::nullopt;
    }
    for (const auto& [edge, meeting] : byEdge) {
        for (std::size_t k = 1; k < meeting.size(); ++k) {
            if (meeting[k] != meeting[0]) {
                out.seams.emplace_back(meeting[0], meeting[k]);
            }
        }
    }
    return out;
}

/// Which card — connected part, over shared vertices — each triangle is in.
std::vector<u32> CardOf(const card_atlas::Cards& cards, u32& count) {
    std::vector<u32> parent(cards.uvSets.empty() ? 0 : cards.uvSets[0].size());
    std::iota(parent.begin(), parent.end(), 0u);
    const auto find = [&](u32 v) {
        while (parent[v] != v) {
            parent[v] = parent[parent[v]];
            v = parent[v];
        }
        return v;
    };
    const std::size_t triangles = cards.triangles.size() / 3;
    for (std::size_t t = 0; t < triangles; ++t) {
        const u32 root = find(cards.triangles[t * 3]);
        parent[find(cards.triangles[t * 3 + 1])] = root;
        parent[find(cards.triangles[t * 3 + 2])] = root;
    }
    std::map<u32, u32> idOf;
    std::vector<u32> out(triangles);
    for (std::size_t t = 0; t < triangles; ++t) {
        out[t] = idOf.emplace(find(cards.triangles[t * 3]), static_cast<u32>(idOf.size()))
                     .first->second;
    }
    count = static_cast<u32>(idOf.size());
    return out;
}

/// Points spread over the cards — four in every triangle, thinned to a few
/// thousand in all — where the analyses read the chain.
struct Probe {
    std::vector<std::vector<Vector2f>> points; ///< [point][set]

    explicit Probe(const card_atlas::Cards& cards) {
        const std::size_t triangles = cards.triangles.size() / 3;
        const std::size_t stride = std::max<std::size_t>(1, triangles / 1024);
        for (std::size_t t = 0; t < triangles; t += stride) {
            for (const std::array<f32, 3> l : {std::array<f32, 3>{1.0f / 3, 1.0f / 3, 1.0f / 3},
                                               std::array<f32, 3>{0.5f, 0.25f, 0.25f},
                                               std::array<f32, 3>{0.25f, 0.5f, 0.25f},
                                               std::array<f32, 3>{0.25f, 0.25f, 0.5f}}) {
                std::vector<Vector2f> point(cards.uvSets.size());
                for (std::size_t s = 0; s < cards.uvSets.size(); ++s) {
                    const Vector2f& a = cards.uvSets[s][cards.triangles[t * 3]];
                    const Vector2f& b = cards.uvSets[s][cards.triangles[t * 3 + 1]];
                    const Vector2f& c = cards.uvSets[s][cards.triangles[t * 3 + 2]];
                    point[s] = {l[0] * a.x + l[1] * b.x + l[2] * c.x,
                                l[0] * a.y + l[1] * b.y + l[2] * c.y};
                }
                points.push_back(std::move(point));
            }
        }
    }

    /// How far the stored texels move over @p shift seconds: their RMS
    /// difference between t and t + shift, at three times through @p period.
    f64 difference(const Chain& chain, f32 period, f32 shift) const {
        std::vector<Rgba> samples;
        f64 sum = 0.0;
        for (const f32 phase : {0.0f, 0.37f, 0.71f}) {
            for (const std::vector<Vector2f>& point : points) {
                const auto uvOf = [&](u32 set) { return point[set]; };
                const Rgba a = chain.shade(uvOf, phase * period, samples);
                const Rgba b = chain.shade(uvOf, phase * period + shift, samples);
                for (int c = 0; c < 4; ++c) {
                    sum += static_cast<f64>(a[c] - b[c]) * (a[c] - b[c]);
                }
            }
        }
        return std::sqrt(sum / static_cast<f64>(3 * 4 * std::max<std::size_t>(points.size(), 1)));
    }
};

/// Steady scrolls that come round only after longer than @p longest, or that
/// do not all come round in @p period, go round instead on a whole number of
/// the fastest axis's tile, as many as the error is least for up to
/// @p longest, each axis rounded to whole tiles in it. Malthael's wings scroll
/// 0.2 and 0.16 tiles a second one way and drift 0.05 and 0.08 the other, a
/// picture that comes round after 100 s, which a flipbook could only blur: in
/// 5 s both scroll one tile and the drifts, under half a tile, stand still.
/// Returns the new loop, or 0 where the chain keeps its own: a keyed or
/// turning motion, or rates that already fit.
f32 RetimeScrolls(Chain& chain, f32 period, f32 longest) {
    f32 fastest = 0.0f;
    bool fits = period <= longest;
    for (u32 i = 0; i < chain.stages.size(); ++i) {
        const Motion& motion = chain.motions[i];
        if (!chain.images[i]) {
            continue;
        }
        if (motion.translate.period > 0.0f || motion.rotate.period > 0.0f ||
            motion.scale.period > 0.0f || motion.perSequence || motion.turns) {
            return 0.0f;
        }
        for (const f32 r : {motion.rate.x, motion.rate.y}) {
            const f32 tiles = std::abs(r) * period;
            fastest = std::max(fastest, std::abs(r));
            fits = fits && std::abs(tiles - std::round(tiles)) < 1e-3f;
        }
    }
    if (fastest <= 0.0f || fits) {
        return 0.0f;
    }
    const auto rounded = [](f32 r, f32 loop) { return std::round(r * loop) / loop; };
    const f32 tile = 1.0f / fastest;
    f32 loop = tile;
    f32 least = std::numeric_limits<f32>::max();
    for (u32 k = 1; k == 1 || static_cast<f32>(k) * tile <= longest; ++k) {
        const f32 candidate = static_cast<f32>(k) * tile;
        f32 error = 0.0f;
        for (u32 i = 0; i < chain.stages.size(); ++i) {
            for (const f32 r : {chain.motions[i].rate.x, chain.motions[i].rate.y}) {
                error = std::max(error, std::abs(r - rounded(r, candidate)));
            }
        }
        if (error < least - 1e-6f) {
            least = error;
            loop = candidate;
        }
    }
    for (u32 i = 0; i < chain.stages.size(); ++i) {
        Motion& motion = chain.motions[i];
        motion.rate = {rounded(motion.rate.x, loop), rounded(motion.rate.y, loop)};
        motion.period = 0.0f;
        for (const f32 r : {motion.rate.x, motion.rate.y}) {
            if (r != 0.0f) {
                motion.period = std::max(motion.period, 1.0f / std::abs(r));
            }
        }
    }
    return loop;
}

/// How many times the chain's picture repeats inside one @p period: the
/// largest n for which the cards show the same colours period/n later, and
/// plainly so against half that shift, so a slow drift that barely changes
/// over a short step is not taken for a repeat. A scroll of three whole tiles
/// over its loop repeats three times; the flipbook bakes one repeat and plays
/// it three times over, three times as many frames a second for the same
/// texels.
u32 Repeats(const Chain& chain, const Probe& probe, f32 period) {
    constexpr u32 kMaxRepeats = 32;
    for (u32 n = kMaxRepeats; n > 1; --n) {
        const f32 cycle = period / static_cast<f32>(n);
        const f64 off = probe.difference(chain, period, cycle);
        if (off < 0.003 && off < 0.2 * probe.difference(chain, period, cycle * 0.5f)) {
            return n;
        }
    }
    return 1;
}

/// The one stage whose UVs slide at a steady rate, stated in its own UV set:
/// a card whose UVs in that set are another's moved along the slide shows the
/// other's picture a fixed time later. Nothing when no stage moves or two do,
/// when the motion turns, scales or eases, or when a still stage reads the
/// same set (it would see the move).
struct Slide {
    u32 set = 0;
    Vector2f velocity{0, 0}; ///< in the set's UV units per second
};

std::optional<Slide> SlideOf(const Chain& chain, f32 period) {
    u32 moving = kInvalidIndex;
    for (u32 i = 0; i < chain.stages.size(); ++i) {
        const Motion& motion = chain.motions[i];
        if (!chain.images[i] ||
            (motion.period <= 0.0f && motion.rate.x == 0.0f && motion.rate.y == 0.0f)) {
            continue;
        }
        if (moving != kInvalidIndex) {
            return std::nullopt;
        }
        moving = i;
    }
    if (moving == kInvalidIndex || period <= 0.0f) {
        return std::nullopt;
    }
    const Motion& motion = chain.motions[moving];
    const wem::TextureInput& input = chain.stages[moving].input;
    if (motion.turns || motion.perSequence || motion.rotate.period > 0.0f ||
        motion.scale.period > 0.0f) {
        return std::nullopt;
    }
    for (u32 i = 0; i < chain.stages.size(); ++i) {
        if (i != moving && chain.images[i] && chain.stages[i].input.uvSet == input.uvSet) {
            return std::nullopt;
        }
    }
    // The translation has to grow evenly through the loop.
    const auto offset = [&](f32 t) {
        const std::array<f32, 4> v = motion.translate.at(t, {0, 0, 0, 0});
        return Vector2f{v[0] + motion.rate.x * t, v[1] + motion.rate.y * t};
    };
    constexpr u32 kSteps = 16;
    const f32 step = period / kSteps;
    const Vector2f start = offset(0.0f);
    const Vector2f first = offset(step);
    const Vector2f w{(first.x - start.x) / step, (first.y - start.y) / step};
    for (u32 k = 2; k < kSteps; ++k) {
        const f32 t = step * static_cast<f32>(k);
        const Vector2f at = offset(t);
        if (std::abs(at.x - start.x - w.x * t) > 1e-4f || std::abs(at.y - start.y - w.y * t) > 1e-4f) {
            return std::nullopt;
        }
    }
    // Back through the stage's standing transform, into the set's own terms.
    const auto& l = input.uvTransform.m;
    const f32 det = l[0][0] * l[1][1] - l[0][1] * l[1][0];
    if (std::abs(det) < 1e-8f) {
        return std::nullopt;
    }
    Slide slide;
    slide.set = input.uvSet;
    slide.velocity = {(l[1][1] * w.x - l[0][1] * w.y) / det, (l[0][0] * w.y - l[1][0] * w.x) / det};
    if (std::hypot(slide.velocity.x, slide.velocity.y) < 1e-6f) {
        return std::nullopt;
    }
    return slide;
}

/// Which cards draw in another card's cells. A card is shared when its UVs
/// are another's in every set but the slide's, and there are the other's
/// moved along the slide: it runs the other's frames, some whole number of
/// them ahead. Never a card that meets another at a seam of the model, whose
/// picture has to agree across it to the texel — a lead rounds to a frame.
struct Sharing {
    /// Per triangle: the triangle whose texels it shows (itself unless shared)...
    std::vector<u32> representative;
    /// ...which of that triangle's corners each of its corners is...
    std::vector<std::array<u8, 3>> corner;
    /// ...and how many seconds ahead of it it runs.
    std::vector<f32> lead;
    u32 cards = 0;
    u32 shared = 0; ///< cards drawing in another's cells
};

Sharing Share(const Gathered& gathered, const std::optional<Slide>& slide) {
    const card_atlas::Cards& cards = gathered.cards;
    const std::size_t triangles = cards.triangles.size() / 3;
    Sharing out;
    out.representative.resize(triangles);
    std::iota(out.representative.begin(), out.representative.end(), 0u);
    out.corner.assign(triangles, {0, 1, 2});
    out.lead.assign(triangles, 0.0f);
    const std::vector<u32> cardOf = CardOf(cards, out.cards);
    if (!slide) {
        return out;
    }

    std::vector<std::vector<u32>> trianglesOf(out.cards);
    for (u32 t = 0; t < triangles; ++t) {
        trianglesOf[cardOf[t]].push_back(t);
    }
    std::vector<u8> seamed(out.cards, 0);
    for (const auto& [a, b] : gathered.seams) {
        if (cardOf[a] != cardOf[b]) {
            seamed[cardOf[a]] = seamed[cardOf[b]] = 1;
        }
    }
    const f32 speed = std::hypot(slide->velocity.x, slide->velocity.y);
    const Vector2f along{slide->velocity.x / speed, slide->velocity.y / speed};
    const auto alongOf = [&](u32 vertex) {
        const Vector2f& uv = cards.uvSets[slide->set][vertex];
        return uv.x * along.x + uv.y * along.y;
    };

    // Each card's UVs with its slide-set UVs moved back by their mean along the
    // slide, rounded, so two cards a slide apart read alike.
    using Key = std::vector<i64>;
    struct Shape {
        f32 mean = 0.0f;
        std::map<u32, Key> keyOf;           ///< per vertex
        std::vector<std::vector<Key>> tris; ///< per triangle: its vertices' keys, sorted
    };
    const auto shapeOf = [&](u32 card) {
        Shape shape;
        std::set<u32> vertices;
        for (const u32 t : trianglesOf[card]) {
            vertices.insert({cards.triangles[t * 3], cards.triangles[t * 3 + 1],
                             cards.triangles[t * 3 + 2]});
        }
        for (const u32 v : vertices) {
            shape.mean += alongOf(v);
        }
        shape.mean /= static_cast<f32>(std::max<std::size_t>(vertices.size(), 1));
        for (const u32 v : vertices) {
            Key key;
            for (u32 s = 0; s < cards.uvSets.size(); ++s) {
                Vector2f uv = cards.uvSets[s][v];
                if (s == slide->set) {
                    uv = {uv.x - shape.mean * along.x, uv.y - shape.mean * along.y};
                }
                key.push_back(std::llround(uv.x * 1e4));
                key.push_back(std::llround(uv.y * 1e4));
            }
            shape.keyOf.emplace(v, std::move(key));
        }
        for (const u32 t : trianglesOf[card]) {
            std::vector<Key> tri{shape.keyOf[cards.triangles[t * 3]],
                                 shape.keyOf[cards.triangles[t * 3 + 1]],
                                 shape.keyOf[cards.triangles[t * 3 + 2]]};
            std::sort(tri.begin(), tri.end());
            shape.tris.push_back(std::move(tri));
        }
        return shape;
    };

    std::vector<Shape> shapes;
    std::map<std::vector<std::vector<Key>>, u32> firstOf; // sorted triangle keys -> card
    for (u32 card = 0; card < out.cards; ++card) {
        shapes.push_back(shapeOf(card));
        std::vector<std::vector<Key>> signature = shapes.back().tris;
        std::sort(signature.begin(), signature.end());
        const auto [it, fresh] = firstOf.emplace(std::move(signature), card);
        if (fresh || seamed[card]) {
            continue;
        }
        // Each of this card's triangles to the one of the other's with the
        // same corners, and corner to corner.
        const u32 other = it->second;
        const Shape& a = shapes[other];
        const Shape& b = shapes[card];
        std::map<Key, u32> vertexOfKey;
        for (const auto& [vertex, key] : a.keyOf) {
            vertexOfKey.emplace(key, vertex);
        }
        std::map<std::array<u32, 3>, u32> triangleOf;
        for (const u32 t : trianglesOf[other]) {
            std::array<u32, 3> tri{cards.triangles[t * 3], cards.triangles[t * 3 + 1],
                                   cards.triangles[t * 3 + 2]};
            std::sort(tri.begin(), tri.end());
            triangleOf.emplace(tri, t);
        }
        std::vector<std::pair<u32, std::array<u8, 3>>> mapped;
        for (const u32 t : trianglesOf[card]) {
            std::array<u32, 3> corners{};
            bool found = true;
            for (u32 c = 0; c < 3 && found; ++c) {
                const auto v = vertexOfKey.find(b.keyOf.at(cards.triangles[t * 3 + c]));
                found = v != vertexOfKey.end();
                corners[c] = found ? v->second : 0;
            }
            std::array<u32, 3> sorted = corners;
            std::sort(sorted.begin(), sorted.end());
            const auto match = found ? triangleOf.find(sorted) : triangleOf.end();
            if (match == triangleOf.end()) {
                mapped.clear();
                break;
            }
            std::array<u8, 3> which{};
            for (u32 c = 0; c < 3; ++c) {
                for (u8 k = 0; k < 3; ++k) {
                    if (cards.triangles[match->second * 3 + k] == corners[c]) {
                        which[c] = k;
                    }
                }
            }
            mapped.emplace_back(match->second, which);
        }
        if (mapped.size() != trianglesOf[card].size()) {
            continue;
        }
        for (std::size_t k = 0; k < mapped.size(); ++k) {
            const u32 t = trianglesOf[card][k];
            out.representative[t] = mapped[k].first;
            out.corner[t] = mapped[k].second;
            out.lead[t] = (b.mean - a.mean) / speed;
        }
        ++out.shared;
    }
    return out;
}

/// Columns of the grid @p frames frames of @p layout lie in: the power of two
/// that leaves the squarest sheet inside `kMaxSheetSide`, or 0 when none does.
u32 SheetColumns(const card_atlas::Layout& layout, u32 frames) {
    u32 best = 0;
    u64 bestSide = ~u64{0};
    for (u32 columns = 1; columns <= frames; columns *= 2) {
        const u64 w = static_cast<u64>(layout.width) * columns;
        const u64 h = static_cast<u64>(layout.height) * (frames / columns);
        if (w <= kMaxSheetSide && h <= kMaxSheetSide && std::max(w, h) < bestSide) {
            bestSide = std::max(w, h);
            best = columns;
        }
    }
    return best;
}

/// How many of @p frames frames of @p layout one sheet holds: all of them, or
/// the most a power of two leaves in `kMaxSheetSide`; 0 when not one does.
u32 SheetFrames(const card_atlas::Layout& layout, u32 frames) {
    for (u32 n = frames; n >= 1; n /= 2) {
        if (SheetColumns(layout, n) != 0) {
            return n;
        }
    }
    return 0;
}

/// The largest resolution scale (up to the source's density) at which the
/// atlas of @p cards, @p frames times over, stays inside @p budget texels and
/// one sheet, or several where @p split. No larger than `options.scale`.
std::optional<card_atlas::Layout> Fit(const card_atlas::Cards& cards,
                                      card_atlas::Options options, u32 frames, u64 budget,
                                      bool split, f32& scale, std::string& whyNot) {
    const auto fits = [&](const std::optional<card_atlas::Layout>& layout) {
        return layout && static_cast<u64>(layout->width) * layout->height * frames <= budget &&
               (split ? SheetFrames(*layout, frames) : SheetColumns(*layout, frames)) != 0;
    };
    const f32 most = options.scale;
    std::optional<card_atlas::Layout> best = card_atlas::Build(cards, options, whyNot);
    if (fits(best)) {
        scale = most;
        return best;
    }
    f32 lo = std::min(1.0f / 64.0f, most);
    f32 hi = most;
    options.scale = lo;
    best = card_atlas::Build(cards, options, whyNot);
    if (!fits(best)) {
        if (best) {
            whyNot = "even at 1/64 of the source's texel density the frames outgrow the budget";
        }
        return std::nullopt;
    }
    for (int step = 0; step < 8; ++step) {
        options.scale = std::sqrt(lo * hi);
        std::optional<card_atlas::Layout> layout = card_atlas::Build(cards, options, whyNot);
        if (fits(layout)) {
            best = std::move(layout);
            lo = options.scale;
        } else {
            hi = options.scale;
        }
    }
    scale = lo;
    return best;
}

/// Keys' cubic with a = -0.5, the "bicubic" of image editors.
f32 Cubic(f32 x) {
    constexpr f32 a = -0.5f;
    x = std::abs(x);
    if (x < 1.0f) {
        return ((a + 2.0f) * x - (a + 3.0f)) * x * x + 1.0f;
    }
    if (x < 2.0f) {
        return ((a * x - 5.0f * a) * x + 8.0f * a) * x - 4.0f * a;
    }
    return 0.0f;
}

/// One frame's texels (@p width x @p height RGBA, as `BakeSheet` writes them)
/// at half the width and height: the cubic stretched over twice the texels,
/// eight taps an axis, the frame's own edge held. Colour is weighted by alpha
/// — for an added colour that is its strength, so the product filters as the
/// premultiplied value it is — and falls back to the plain mean where there
/// is next to no alpha, which keeps the colour grown into the gutter.
std::vector<f32> Halve(const std::vector<f32>& rgba, u32 width, u32 height, bool adds) {
    std::array<f32, 8> weight{};
    for (int k = 0; k < 8; ++k) {
        weight[k] = Cubic((static_cast<f32>(k) - 3.5f) * 0.5f) * 0.5f;
    }
    // Weighted colour, alpha, plain colour.
    constexpr int kLanes = 7;
    const u32 halfW = width / 2;
    const u32 halfH = height / 2;
    std::vector<f32> lanes(static_cast<std::size_t>(width) * height * kLanes);
    for (std::size_t at = 0; at < static_cast<std::size_t>(width) * height; ++at) {
        const f32* v = &rgba[at * 4];
        f32* l = &lanes[at * kLanes];
        l[0] = v[0] * v[3];
        l[1] = v[1] * v[3];
        l[2] = v[2] * v[3];
        l[3] = v[3];
        l[4] = v[0];
        l[5] = v[1];
        l[6] = v[2];
    }
    std::vector<f32> across(static_cast<std::size_t>(halfW) * height * kLanes, 0.0f);
    for (u32 y = 0; y < height; ++y) {
        for (u32 x = 0; x < halfW; ++x) {
            f32* out = &across[(static_cast<std::size_t>(y) * halfW + x) * kLanes];
            for (int k = 0; k < 8; ++k) {
                const i32 from = std::clamp(static_cast<i32>(2 * x) + k - 3, 0,
                                            static_cast<i32>(width) - 1);
                const f32* in = &lanes[(static_cast<std::size_t>(y) * width + from) * kLanes];
                for (int c = 0; c < kLanes; ++c) {
                    out[c] += weight[k] * in[c];
                }
            }
        }
    }
    std::vector<f32> out(static_cast<std::size_t>(halfW) * halfH * 4, 0.0f);
    for (u32 y = 0; y < halfH; ++y) {
        for (u32 x = 0; x < halfW; ++x) {
            f32 sum[kLanes] = {};
            for (int k = 0; k < 8; ++k) {
                const i32 from = std::clamp(static_cast<i32>(2 * y) + k - 3, 0,
                                            static_cast<i32>(height) - 1);
                const f32* in = &across[(static_cast<std::size_t>(from) * halfW + x) * kLanes];
                for (int c = 0; c < kLanes; ++c) {
                    sum[c] += weight[k] * in[c];
                }
            }
            f32* v = &out[(static_cast<std::size_t>(y) * halfW + x) * 4];
            v[3] = std::clamp(sum[3], 0.0f, 1.0f);
            for (int c = 0; c < 3; ++c) {
                v[c] = std::clamp(sum[3] > 1.0f / 512.0f ? sum[c] / sum[3] : sum[4 + c], 0.0f, 1.0f);
            }
            // An added colour goes back to full strength, as `Chain::encode` keeps it.
            const f32 top = std::max({v[0], v[1], v[2]});
            if (adds && v[3] > 0.0f && top > 0.0f) {
                v[3] = std::min(v[3] * top, 1.0f);
                v[0] /= top;
                v[1] /= top;
                v[2] /= top;
            }
        }
    }
    return out;
}

/// The @p count frames of one material from frame @p first of @p frames in a
/// grid, the k-th at column k % @p columns and row k / @p columns: each the
/// chain averaged over its slice of one cycle at @p instants evenly spread
/// instants. Straight colour averages weighted by alpha, so a texel fading out
/// does not drag its colour along. With @p halve each frame is baked at the
/// layout's size and shrunk to half its width and height (`Halve`).
tx::Texture BakeSheet(const card_atlas::Layout& layout, const Chain& chain, f32 cycle,
                      u32 frames, u32 first, u32 count, u32 columns, u32 instants, bool halve) {
    const u32 rows = count / columns;
    const u32 shrink = halve ? 2 : 1;
    const u32 cellW = layout.width / shrink;
    const u32 cellH = layout.height / shrink;
    const u32 width = cellW * columns;
    tx::Texture sheet = tx::Texture::create2D(tx::PixelFormat::RGBA8, width, cellH * rows);
    const std::span<u8> dst = sheet.mipData(0);
    const std::size_t texels = static_cast<std::size_t>(layout.width) * layout.height;
    const bool straight = chain.drawn == Drawn::Straight;
    std::vector<Rgba> samples;
    for (u32 frame = first; frame < first + count; ++frame) {
        std::vector<f32> rgba(texels * 4, 0.0f);
        for (std::size_t at = 0; at < texels; ++at) {
            if (!layout.covered[at]) {
                continue;
            }
            f32 sum[4] = {0, 0, 0, 0};
            f32 plain[3] = {0, 0, 0};
            for (u32 i = 0; i < instants; ++i) {
                const f32 t = cycle *
                              (static_cast<f32>(frame) + (static_cast<f32>(i) + 0.5f) /
                                                             static_cast<f32>(instants)) /
                              static_cast<f32>(frames);
                const Rgba v =
                    chain.shade([&](u32 set) { return layout.texelUv[set][at]; }, t, samples);
                for (int c = 0; c < 3; ++c) {
                    sum[c] += straight ? v[c] * v[3] : v[c];
                    plain[c] += v[c];
                }
                sum[3] += v[3];
            }
            const f32 n = static_cast<f32>(instants);
            Rgba mean{0.0f, 0.0f, 0.0f, sum[3] / n};
            for (int c = 0; c < 3; ++c) {
                mean[c] = !straight        ? sum[c] / n
                          : sum[3] > 1e-6f ? sum[c] / sum[3]
                                           : plain[c] / n;
            }
            const Rgba texel = chain.encode(mean);
            std::copy(texel.begin(), texel.end(), rgba.begin() + at * 4);
        }
        // Grown twice as far before a halving, so as far after it.
        card_atlas::Dilate(rgba, layout, kDilateTexels * shrink);
        if (halve) {
            rgba = Halve(rgba, layout.width, layout.height, chain.adds());
        }
        const u32 x0 = ((frame - first) % columns) * cellW;
        const u32 y0 = ((frame - first) / columns) * cellH;
        for (u32 y = 0; y < cellH; ++y) {
            for (u32 x = 0; x < cellW; ++x) {
                const std::size_t from = (static_cast<std::size_t>(y) * cellW + x) * 4;
                const std::size_t to = (static_cast<std::size_t>(y0 + y) * width + x0 + x) * 4;
                for (int c = 0; c < 4; ++c) {
                    dst[to + c] =
                        static_cast<u8>(std::clamp(rgba[from + c], 0.0f, 1.0f) * 255.0f + 0.5f);
                }
            }
        }
    }
    return sheet;
}

/// Whether blend 7's cards add more than they hide, over the texels of
/// @p layout at a few times through @p cycle (`BlendVote`).
bool MostlyGlow(const card_atlas::Layout& layout, const Chain& chain, f32 cycle) {
    constexpr std::size_t kSamples = 4096;
    const std::size_t stride = std::max<std::size_t>(layout.covered.size() / kSamples, 1);
    BlendVote vote;
    std::vector<Rgba> samples;
    for (const f32 phase : {0.0f, 0.37f, 0.71f}) {
        for (std::size_t at = 0; at < layout.covered.size(); at += stride) {
            if (layout.covered[at]) {
                vote.count(chain.shade([&](u32 set) { return layout.texelUv[set][at]; }, phase * cycle, samples));
            }
        }
    }
    return vote.adds();
}

/// The look the `.mdx` draws @p slot in: the default, the one the derive keeps
/// along with the tracks that name it.
u32 DrawnLook(const wem::ProfileMaterialSet& set, u32 slot) {
    return slot < set.slotBindings.size() && set.defaultLook < set.slotBindings[slot].byLook.size()
               ? set.defaultLook
               : 0;
}

/// The material @p slot draws in the `.mdx`: its default look's. An MDX has no
/// look table and the derive keeps that look alone, so the new unwrap breaks
/// no other look's UVs in the file (Diablo III binds a variant per look).
std::optional<u32> SoleMaterial(const wem::ProfileMaterialSet& set, u32 slot) {
    if (slot >= set.slotBindings.size()) {
        return std::nullopt;
    }
    const std::vector<u32>& byLook = set.slotBindings[slot].byLook;
    const u32 look = DrawnLook(set, slot);
    if (look >= byLook.size() || byLook[look] >= set.materials.size()) {
        return std::nullopt;
    }
    return byLook[look];
}

/// What @p chain shows, for the smooth flipbook to be planned on.
smooth_flipbook::Picture PictureOf(const Chain& chain, wem::BlendMode blend, f32 cycle) {
    smooth_flipbook::Picture picture;
    picture.cycle = cycle;
    picture.adds = chain.adds() || blend == wem::BlendMode::Additive;
    picture.shade = [&chain, samples = std::vector<Rgba>()](std::span<const Vector2f> uv, f32 t) mutable {
        return chain.shade([&](u32 set) { return uv[set]; }, t, samples);
    };
    for (std::size_t i = 0; i < chain.stages.size(); ++i) {
        const Motion& motion = chain.motions[i];
        if (!chain.images[i] || (motion.period <= 0.0f && motion.rate.x == 0.0f && motion.rate.y == 0.0f)) {
            continue;
        }
        const wem::TextureInput& input = chain.stages[i].input;
        picture.moving.push_back({input.uvSet, [&motion, &input](Vector2f uv, f32 t) {
                                      return motion.apply(input.uvTransform.apply(uv), t);
                                  }});
    }
    return picture;
}

/// Key @p values at @p times in @p clip on a new channel of @p model that
/// drives @p target.
template <class T>
void AddKeys(wem::Model& model, wem::Clip& clip, const wem::TrackTarget& target, geom::AttrType type,
             wem::Interpolation interp, const std::vector<f32>& times, const std::vector<T>& values) {
    wem::AnimChannel channel;
    channel.id = model.animChannels.nextFreeId();
    channel.target = target;
    channel.valueType = type;
    channel.initValue.resize(sizeof(T));
    std::memcpy(channel.initValue.data(), values.data(), sizeof(T));
    model.animChannels.add(channel);
    wem::SubTrack track;
    track.channel = channel.id;
    track.interp = interp;
    track.times = times;
    track.values.resize(values.size() * sizeof(T));
    std::memcpy(track.values.data(), values.data(), track.values.size());
    clip.containers.front().subTracks.push_back(std::move(track));
}

/// A flipbook's UV translation on layer 0 of @p common; the feature's id.
u32 AddFlipbookFeature(wem::CommonMaterial& common) {
    wem::MaterialFeature feature;
    feature.id = wem::NextFeatureId(common.features);
    feature.layer = 0;
    feature.payload = wem::UvAnimationFeature{};
    common.features.push_back(feature);
    return feature.id;
}

/// The power of two nearest @p frames, in ratio.
u32 NearestPow2(f32 frames) {
    return 1u << static_cast<u32>(std::max(0.0f, std::round(std::log2(std::max(frames, 1.0f)))));
}

} // namespace

void BakeEffectCards(wem::Document& document, io::IContentProvider* provider,
                     const MdxExportOptions& options, std::map<u32, BakedTexture>& baked,
                     SlotPasses& passes, wem::Diagnostics& diagnostics) {
    const EffectCardBake mode = options.effectCards;
    const bool flips = BakesFlipbooks(mode);
    if (provider == nullptr || mode == EffectCardBake::Off) {
        return;
    }
    const f32 rate = RateFactor(options.flipbookRate);
    const u32 minFrames = static_cast<u32>(static_cast<f32>(kMinFrames) * rate);
    const u32 maxFrames = static_cast<u32>(static_cast<f32>(kMaxFrames) * rate);
    const bool halve = options.bakeQuality == BakeQuality::Low;
    const wem::ProfileId profile = document.defaultProfile;
    const std::string stem = document.name.empty() ? std::string("effect") : document.name;

    // The model's budget, shared between the effects it bakes.
    u64 effects = 0;
    for (const wem::Model& model : document.models) {
        const wem::ProfileMaterialSet* set = model.setFor(profile);
        for (u32 slot = 0; set != nullptr && slot < model.materialSlots.size(); ++slot) {
            const std::optional<u32> material = SoleMaterial(*set, slot);
            const wem::CombinersBody* body =
                material ? set->materials[*material].Common().combiners() : nullptr;
            effects += body != nullptr && NeedsBake(set->materials[*material].Common(), *body);
        }
    }
    const auto rated = [&](u64 texels) {
        return static_cast<u64>(static_cast<f64>(texels) * rate);
    };
    const u64 budget = std::clamp(rated(kModelTexelBudget) / std::max<u64>(effects, 1),
                                  rated(kMinMaterialTexels), rated(kMaxMaterialTexels));
    // What a flipbook that would otherwise be a still may take: the model's
    // budget less the least each other effect gets.
    const u64 spare = std::max(budget, rated(kModelTexelBudget) -
                                           std::min(rated(kModelTexelBudget),
                                                    (std::max<u64>(effects, 1) - 1) *
                                                        rated(kMinMaterialTexels)));

    for (u32 modelIndex = 0; modelIndex < document.models.size(); ++modelIndex) {
        wem::Model& model = document.models[modelIndex];
        wem::ProfileMaterialSet* set = model.setFor(profile);
        if (set == nullptr) {
            continue;
        }
        for (u32 slot = 0; slot < model.materialSlots.size(); ++slot) {
            const std::optional<u32> materialIndex = SoleMaterial(*set, slot);
            if (!materialIndex) {
                continue;
            }
            const u32 look = DrawnLook(*set, slot);
            const wem::CommonMaterial& common = set->materials[*materialIndex].Common();
            const wem::CombinersBody* body = common.combiners();
            if (body == nullptr || !NeedsBake(common, *body)) {
                continue;
            }
            const std::string name = "material '" + set->materials[*materialIndex].name + "'";
            const auto refuse = [&](const std::string& why) {
                diagnostics.info(wem::DiagCode::LossyKindConversion,
                                 name + " multiplies two textures no MDX pass can; its cards "
                                        "were not baked: " + why);
            };

            Chain chain;
            chain.stages = body->stages;
            chain.gains = D3StageGains(set->materials[*materialIndex]);
            chain.drawn = common.blend == wem::BlendMode::AdditiveAlpha ? Drawn::Weighted
                          : common.blend == wem::BlendMode::BlendAdd      ? Drawn::Over
                                                                          : Drawn::Straight;
            u32 sets = 1;
            for (const wem::CombinerStage& stage : chain.stages) {
                if (stage.input.hasTexture()) {
                    sets = std::max(sets, stage.input.uvSet + 1);
                }
            }
            // A model read from a file holds face sets alone, and the cards are
            // found along the half-edges.
            for (wem::Mesh& mesh : model.meshes) {
                if (!mesh.hasConnectivity()) {
                    (void)mesh.ensureConnectivity();
                }
            }
            std::string whyNot;
            std::optional<Gathered> gathered = GatherCards(model, slot, sets, options, whyNot);
            if (!gathered) {
                if (!whyNot.empty()) {
                    refuse(whyNot);
                }
                continue;
            }

            // What each stage samples and how its UVs move.
            chain.images.resize(chain.stages.size());
            chain.motions.resize(chain.stages.size());
            std::vector<std::pair<u32, u32>> texels(sets, {0, 0});
            bool unreadable = false;
            f32 period = 0.0f;
            u32 loopClip = kInvalidIndex;
            bool frozen = false;
            for (u32 i = 0; i < chain.stages.size(); ++i) {
                const wem::TextureInput& input = chain.stages[i].input;
                chain.motions[i] = MotionOf(document, modelIndex, common, profile, slot, look, i);
                if (chain.motions[i].period > period) {
                    period = chain.motions[i].period;
                    loopClip = chain.motions[i].clip;
                }
                frozen = frozen || chain.motions[i].perSequence || chain.motions[i].turns;
                if (!input.hasTexture()) {
                    continue;
                }
                if (input.texture < document.textures.size()) {
                    chain.images[i] = DecodeRgba8(*provider, document.textures[input.texture]);
                }
                if (!chain.images[i]) {
                    unreadable = true;
                    break;
                }
                auto& size = texels[input.uvSet];
                size = {std::max(size.first, chain.images[i]->width()),
                        std::max(size.second, chain.images[i]->height())};
            }
            if (unreadable) {
                refuse("a texture did not decode");
                continue;
            }
            // An alpha a test reads stays where it is; blend 7's scales the
            // colour too (`M2Shade`).
            std::vector<Rgba> most(chain.stages.size(), Rgba{1, 1, 1, 1});
            for (std::size_t i = 0; i < chain.stages.size(); ++i) {
                if (const wem::TextureInput& input = chain.stages[i].input; !chain.images[i]) {
                    most[i] = {input.constant.x, input.constant.y, input.constant.z, input.constant.w};
                }
            }
            Rgba reach = Evaluate(chain.stages, most, chain.gains);
            const bool premultiplied = common.blend == wem::BlendMode::BlendAdd;
            if (premultiplied) {
                reach[3] = std::max({reach[0], reach[1], reach[2], reach[3]});
            } else if (common.blend != wem::BlendMode::AlphaBlend && common.blend != wem::BlendMode::AdditiveAlpha) {
                reach[3] = 1.0f;
            }
            const TintFold fold = FoldTint(
                document, modelIndex,
                [&](const wem::TrackTarget& target) {
                    return target.kind == wem::TrackTarget::Kind::MaterialLayer &&
                           target.material.profile == profile && target.material.slot == slot &&
                           target.material.look == look && (target.sub == wem::kWholeMaterial || target.sub == 0);
                },
                reach);
            chain.tint = fold.tint;
            for (int c = 0; premultiplied && c < 3; ++c) {
                chain.tint[c] *= fold.tint[3];
            }

            // No slower than half the frame rate at the most frames.
            const f32 retimed =
                flips && !frozen
                    ? RetimeScrolls(chain, period, 2.0f * static_cast<f32>(kMaxFrames) / kFramesPerSecond)
                    : 0.0f;
            if (retimed > 0.0f) {
                period = retimed;
            }

            // One cycle of the picture, however many times the loop repeats it,
            // in a power of two of frames so the sheet's sides stay powers of two.
            u32 repeats = 1;
            u32 frames = 1;
            f32 cycle = period;
            bool still = false;
            std::optional<Probe> probe;
            if (flips && period > 0.0f && !frozen) {
                probe.emplace(gathered->cards);
                repeats = Repeats(chain, *probe, period);
                cycle = period / static_cast<f32>(repeats);
                still = probe->difference(chain, cycle, cycle * 0.5f) < kStillDifference;
                if (!still) {
                    frames = std::clamp(NearestPow2(cycle * kFramesPerSecond * rate), minFrames,
                                        maxFrames);
                }
            }
            const Sharing sharing =
                Share(*gathered, frames > 1 ? SlideOf(chain, period) : std::nullopt);

            // The atlas holds the cards no other card stands in for.
            card_atlas::Cards drawn;
            drawn.uvSets = gathered->cards.uvSets;
            std::vector<u32> drawnAs(sharing.representative.size(), kInvalidIndex);
            for (u32 t = 0; t < sharing.representative.size(); ++t) {
                if (sharing.representative[t] == t) {
                    drawnAs[t] = static_cast<u32>(drawn.triangles.size() / 3);
                    drawn.triangles.insert(drawn.triangles.end(),
                                           gathered->cards.triangles.begin() + t * 3,
                                           gathered->cards.triangles.begin() + t * 3 + 3);
                    drawn.faces.push_back(gathered->cards.faces[t]);
                }
            }

            // Resolution first, down to a share of the source's density, then
            // halve the frames and try again; past the fewest a flipbook is
            // worth, again with the spare budget, and past that a sharp still
            // beats a blurred loop. Frames past one sheet go on in more (the
            // user's "texture sequence"), unless a card runs another's frames
            // some rows ahead, which one grid has to hold.
            card_atlas::Options options;
            options.texelsPerSet = texels;
            std::optional<card_atlas::Layout> layout;
            f32 scale = 0.0f;
            bool crowded = false;
            u64 room = budget;
            const u32 wanted = frames;
            const bool split = sharing.shared == 0;

            for (;;) {
                layout = Fit(drawn, options, frames, room, split, scale, whyNot);
                if ((layout && scale >= kMinScale) || frames == 1) {
                    break;
                }
                if (frames <= minFrames && room < spare) {
                    room = spare;
                    frames = wanted;
                    continue;
                }
                crowded = frames <= minFrames;
                frames = crowded ? 1 : frames / 2;
                room = crowded ? budget : room;
            }
            if (!layout) {
                refuse(whyNot);
                continue;
            }

            if (chain.drawn == Drawn::Over && MostlyGlow(*layout, chain, cycle)) {
                chain.drawn = Drawn::Added;
            }

            // Two passes that fade between fewer, smaller frames, as few and as
            // small as still play like the picture and never more texels than
            // the held ones take. Its layer's alpha has to be free for them, and
            // only the first model's sections are written once per pass.
            std::optional<smooth_flipbook::Plan> smooth;
            std::optional<f32> strength;
            bool folded = false;
            if (mode == EffectCardBake::Smooth && wanted > 1 && modelIndex == 0) {
                f32 fullScale = 0.0f;
                const std::optional<card_atlas::Layout> full =
                    Fit(drawn, options, 1, kMaxMaterialTexels, false, fullScale, whyNot);
                const u64 taken = static_cast<u64>(layout->width) * layout->height * frames;
                if (full) {
                    smooth = smooth_flipbook::Choose(*full, PictureOf(chain, common.blend, cycle),
                                                     {.held = crowded ? wanted : frames,
                                                      .minFrames = minFrames,
                                                      .maxFrames = maxFrames,
                                                      .texels = crowded ? spare : taken,
                                                      .scale = fullScale,
                                                      .minScale = kMinScale});
                }
                // A sharp still beats frames too few to play like the picture.
                if (smooth && crowded && !smooth->close) {
                    smooth.reset();
                }
                std::optional<card_atlas::Layout> blended;
                f32 blendedScale = 0.0f;
                if (smooth) {
                    card_atlas::Options margins = options;
                    margins.scale = fullScale * smooth->share;
                    margins.marginX = smooth->marginX;
                    margins.marginY = smooth->marginY;
                    // The margins come out of the frame, not out of the next
                    // power of two.
                    const u64 texelsAll = static_cast<u64>(static_cast<f64>(full->width) * full->height *
                                                           smooth->share * smooth->share * smooth->frames);
                    blended = Fit(drawn, margins, smooth->frames, texelsAll, split, blendedScale, whyNot);
                }
                if (blended) {
                    // The texels hold the fold's tint from here on, whichever way
                    // the frames play, and the fades are told apart by their keys.
                    ApplyFold(document, modelIndex, fold);
                    folded = true;
                    strength = smooth_flipbook::FreeLayerAlpha(document, modelIndex, profile, slot, look,
                                                               common.inputAt(0)->weight);
                    if (strength) {
                        layout = std::move(blended);
                        scale = blendedScale;
                        frames = smooth->frames;
                        crowded = false;
                    } else {
                        diagnostics.info(wem::DiagCode::LossyKindConversion,
                                         name + " fades on its layer and its geosets both, which leaves two "
                                                "blending passes no alpha of their own; its frames are held");
                    }
                }
            }

            // Frames that follow one another stay sharp, as do those that fade
            // into one another closely enough; frames that do not
            // each average as many instants as keep one from the next close.
            u32 instants = 1;
            if (frames > 1 && probe && !(strength && smooth->close)) {
                const auto step = [&](u32 perCycle) {
                    return probe->difference(chain, cycle, cycle / static_cast<f32>(perCycle));
                };
                if (step(frames * 2) > kCoherentShare * step(frames)) {
                    instants = 2;
                    while (instants < kMaxInstants && step(frames * instants) > kInstantDifference) {
                        instants *= 2;
                    }
                }
            }
            const u32 perSheet = std::max(split ? SheetFrames(*layout, frames) : frames, 1u);
            const u32 columns = std::max(SheetColumns(*layout, perSheet), 1u);
            const u32 rows = perSheet / columns;
            std::vector<u32> sheets;
            for (u32 first = 0; first < frames; first += perSheet) {
                const tx::Texture sheet =
                    BakeSheet(*layout, chain, cycle, frames, first, perSheet, columns, instants, halve);
                const std::string suffix = first == 0 ? "" : "_" + std::to_string(first / perSheet);
                sheets.push_back(AddBakedTexture(document, baked, stem + "_fx" + std::to_string(slot) + suffix,
                                                 sheet,
                                                 {tx::TextureKind::Diffuse, tx::TextureKind::TransparencyMask, true}));
            }
            const u32 texture = sheets.front();
            if (!folded) {
                ApplyFold(document, modelIndex, fold);
            }

            // The cards sample the sheet through uv0, a shared card its
            // original's cells some whole number of rows down: a row is a whole
            // number of frames, so the grid's wrap brings it round to frame 0.
            for (const Corner& corner : gathered->corners) {
                const auto uv0 = model.meshes[corner.mesh].attributes.edit<Vector2f>(
                    geom::names::uv(0), geom::Domain::Halfedge);
                if (corner.halfedge >= uv0.size() || corner.triangleCorner == kInvalidIndex) {
                    continue;
                }
                const u32 t = corner.triangleCorner / 3;
                const u32 original = sharing.representative[t];
                const u32 at = drawnAs[original] * 3 + sharing.corner[t][corner.triangleCorner % 3];
                if (at >= layout->cornerUv.size()) {
                    continue;
                }
                // A still has no frames to run ahead of, nor a cycle to divide by.
                const f32 down =
                    frames > 1 ? std::round(sharing.lead[t] / cycle * static_cast<f32>(rows)) : 0.0f;
                const f32 row = down - std::floor(down / static_cast<f32>(rows)) * rows;
                uv0[corner.halfedge] = {layout->cornerUv[at].x / static_cast<f32>(columns),
                                        (layout->cornerUv[at].y + row) / static_cast<f32>(rows)};
            }

            // One stage on the bake: the motion is in the frames, the product in
            // the texels. The unit-0 weight channel keeps driving ordinal 0.
            std::vector<u32> uvFeatures;
            for (const wem::MaterialFeature& feature : common.features) {
                if (feature.uvAnimation() != nullptr) {
                    uvFeatures.push_back(feature.id);
                }
            }
            for (const u32 id : uvFeatures) {
                (void)wem::RemoveFeature(model, profile, *materialIndex, id);
            }
            for (u32 ordinal = static_cast<u32>(chain.stages.size()); ordinal-- > 1;) {
                (void)wem::RemoveLayer(model, profile, *materialIndex, ordinal);
            }
            wem::CommonMaterial& baking = set->materials[*materialIndex].MutableCommon();
            wem::CombinerStage& seed = baking.combiners()->stages[0];
            const f32 weight = seed.input.weight;
            seed.input = wem::TextureInput{};
            seed.input.texture = texture;
            seed.input.uvSet = 0;
            // The sheet wraps, so the flipbook and a card running ahead come
            // round to frame 0 again.
            seed.input.wrapU = frames > 1 ? wem::WrapMode::Repeat : wem::WrapMode::Clamp;
            seed.input.wrapV = frames > 1 ? wem::WrapMode::Repeat : wem::WrapMode::Clamp;
            seed.input.weight = weight;
            seed.rgb = wem::CombinerOp::Opaque;
            seed.alpha = wem::CombinerOp::Mod;
            if (baking.blend == wem::BlendMode::BlendAdd) {
                baking.blend = chain.adds() ? wem::BlendMode::AdditiveAlpha : wem::BlendMode::AlphaBlend;
            }

            if (frames > 1 && loopClip == kInvalidIndex) {
                // A constant rate had no clip; the flipbook gets a loop of its own.
                wem::Clip clip;
                clip.name = "effectCards_" + std::to_string(slot);
                clip.model = modelIndex;
                clip.duration = period;
                clip.looping = true;
                clip.flags = wem::ClipFlags::AutoPlay | wem::ClipFlags::WorldClocked;
                clip.containers.emplace_back().concurrent = true;
                loopClip = static_cast<u32>(document.clips.size());
                document.clips.push_back(std::move(clip));
            }
            if (strength) {
                // Each pass a slot of its own over the same cards and sheets.
                std::optional<Vector2f> drift;
                if (smooth->follows) {
                    const Vector2f texelsASecond =
                        smooth_flipbook::Drift(*layout, PictureOf(chain, baking.blend, cycle), *smooth->follows);
                    drift = Vector2f{texelsASecond.x / static_cast<f32>(layout->width * columns),
                                     texelsASecond.y / static_cast<f32>(layout->height * rows)};
                }
                const u32 second = AddSlotLike(model, slot, " (blend)");
                CloneSlotChannels(document, modelIndex, slot, second, [](wem::TrackTarget&) { return true; });
                wem::Material copy = set->materials[*materialIndex];
                copy.name += " (blend)";
                const u32 secondMaterial = static_cast<u32>(set->materials.size());
                set->materials.push_back(std::move(copy));
                std::fill(set->slotBindings[second].byLook.begin(), set->slotBindings[second].byLook.end(),
                          secondMaterial);
                passes[slot] = {slot, second};
                const smooth_flipbook::Grid grid{frames, repeats, perSheet, columns, rows, period};
                for (u32 pass = 0; pass < 2; ++pass) {
                    const smooth_flipbook::PassKeys keys =
                        smooth_flipbook::KeysOf(pass, grid, drift, smooth->halfway, *strength);
                    wem::Clip& clip = document.clips[loopClip];
                    wem::TrackTarget target;
                    target.kind = wem::TrackTarget::Kind::MaterialFeature;
                    target.material = {profile, pass == 0 ? slot : second, look};
                    target.sub = AddFlipbookFeature(
                        set->materials[pass == 0 ? *materialIndex : secondMaterial].MutableCommon());
                    target.channel = wem::Channel::UvTranslate;
                    AddKeys(model, clip, target, geom::AttrType::F32x3,
                            drift ? wem::Interpolation::Linear : wem::Interpolation::Step, keys.moveTimes,
                            keys.moves);
                    target.kind = wem::TrackTarget::Kind::MaterialLayer;
                    target.sub = 0;
                    target.channel = wem::Channel::Alpha;
                    AddKeys(model, clip, target, geom::AttrType::F32, wem::Interpolation::Linear,
                            keys.weightTimes, keys.weights);
                    if (sheets.size() > 1) {
                        std::vector<u32> pages;
                        for (const u32 page : keys.sheets) {
                            pages.push_back(sheets[page]);
                        }
                        target.channel = wem::Channel::TextureIndex;
                        AddKeys(model, clip, target, geom::AttrType::U32, wem::Interpolation::Step,
                                keys.sheetTimes, pages);
                    }
                }
            } else if (frames > 1) {
                // The flipbook: a stepped UV translation, a frame's cell a step.
                wem::MaterialFeature feature;
                feature.id = wem::NextFeatureId(baking.features);
                feature.layer = 0;
                feature.payload = wem::UvAnimationFeature{};
                baking.features.push_back(feature);

                wem::AnimChannel channel;
                channel.id = model.animChannels.nextFreeId();
                channel.target.kind = wem::TrackTarget::Kind::MaterialFeature;
                channel.target.material = {profile, slot, look};
                channel.target.sub = feature.id;
                channel.target.channel = wem::Channel::UvTranslate;
                channel.valueType = geom::AttrType::F32x3;
                channel.initValue.assign(sizeof(Vector3f), 0);
                model.animChannels.add(channel);

                wem::SubTrack track;
                track.channel = channel.id;
                track.interp = wem::Interpolation::Step;
                const u32 keys = frames * repeats;
                track.values.resize(keys * sizeof(Vector3f));
                for (u32 k = 0; k < keys; ++k) {
                    track.times.push_back(period * static_cast<f32>(k) / static_cast<f32>(keys));
                    const u32 frame = k % frames % perSheet;
                    const Vector3f value{static_cast<f32>(frame % columns) / static_cast<f32>(columns),
                                         static_cast<f32>(frame / columns) / static_cast<f32>(rows),
                                         0.0f};
                    std::memcpy(track.values.data() + k * sizeof(Vector3f), &value,
                                sizeof(Vector3f));
                }
                // The sheet each frame is on, a KMTF on the layer, keyed with it.
                if (sheets.size() > 1) {
                    wem::AnimChannel flip;
                    flip.id = model.animChannels.nextFreeId();
                    flip.target.kind = wem::TrackTarget::Kind::MaterialLayer;
                    flip.target.material = {profile, slot, look};
                    flip.target.sub = 0;
                    flip.target.channel = wem::Channel::TextureIndex;
                    flip.valueType = geom::AttrType::U32;
                    flip.initValue.resize(sizeof(u32));
                    std::memcpy(flip.initValue.data(), &texture, sizeof(u32));
                    model.animChannels.add(flip);
                    wem::SubTrack paged;
                    paged.channel = flip.id;
                    paged.interp = wem::Interpolation::Step;
                    paged.times = track.times;
                    paged.values.resize(keys * sizeof(u32));
                    for (u32 k = 0; k < keys; ++k) {
                        const u32 sheet = sheets[k % frames / perSheet];
                        std::memcpy(paged.values.data() + k * sizeof(u32), &sheet, sizeof(u32));
                    }
                    document.clips[loopClip].containers.front().subTracks.push_back(std::move(paged));
                }
                document.clips[loopClip].containers.front().subTracks.push_back(std::move(track));
            }

            std::string what = name + ": " + std::to_string(sharing.cards) + " effect card(s)";
            if (sharing.shared > 0) {
                what += ", " + std::to_string(sharing.shared) + " of them running another's frames";
            }
            if (layout->charts > layout->cards) {
                what += ", cut into " + std::to_string(layout->charts) + " charts";
            }
            what += ", baked into " + std::to_string(layout->width / (halve ? 2 : 1)) + "x" +
                    std::to_string(layout->height / (halve ? 2 : 1));
            if (frames > 1) {
                char seconds[32];
                std::snprintf(seconds, sizeof(seconds), "%.2f", cycle);
                what += " x " + std::to_string(frames) + " frames over " + seconds + " s";
                if (sheets.size() > 1) {
                    what += " in " + std::to_string(sheets.size()) + " textures";
                }
                if (repeats > 1) {
                    what += ", played " + std::to_string(repeats) + " times a loop";
                }
                if (retimed > 0.0f) {
                    what += ", its scrolls rounded to whole tiles a loop";
                }
                if (strength) {
                    char off[96];
                    std::snprintf(off, sizeof(off), ", faded into one another%s (%.0f%% off the moving picture)",
                                  smooth->follows ? " as they slide" : "", smooth->error * 100.0f);
                    what += off;
                }
                if (instants > 1) {
                    what += ", each the mean of " + std::to_string(instants) + " instants";
                }
                if (room > budget) {
                    what += ", in the budget the model's other effects leave";
                }
            } else {
                what += still     ? ", one still (its picture barely moves)"
                        : crowded ? ", one still (a flipbook sharp enough outgrew the budget)"
                                  : ", one still";
            }
            const f32 density = halve ? scale * 0.5f : scale;
            if (density < 1.0f) {
                char share[32];
                std::snprintf(share, sizeof(share), "%.2f", density);
                what += std::string(" at ") + share + " of the source's texel density";
            }
            if (frozen && flips) {
                what += " (its UVs turn or move per sequence, which a flipbook does not follow)";
            }
            diagnostics.info(wem::DiagCode::LossyKindConversion, what);
        }
    }
}

} // namespace whiteout::flakes
