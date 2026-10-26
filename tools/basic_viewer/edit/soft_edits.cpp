#include "edit/soft_edits.h"

#include "edit/anim_edits.h"
#include "edit/node_edits.h"
#include "edit/physics_edits.h"
#include "edit/physics_simulate.h"
#include "edit/pose_stage_edits.h"
#include "edit/scene_edits.h"

#include <whiteout/models/wem/anim/animator.h>
#include <whiteout/models/wem/anim/track_read.h>
#include <whiteout/models/wem/geometry/select.h>
#include <whiteout/models/wem/meshes/remove.h>
#include <whiteout/models/wem/physics/cloth_cage.h>
#include <whiteout/models/wem/physics/crossing.h>
#include <whiteout/models/wem/physics/soft_bake.h>
#include <whiteout/models/wem/physics/soft_drip.h>
#include <whiteout/models/wem/physics/soft_modes.h>
#include <whiteout/models/wem/physics/soft_run.h>
#include <whiteout/models/wem/profile.h>
#include <whiteout/models/wem/reflect_bytes.h>
#include <whiteout/models/wem/rigging/detect.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <limits>
#include <string_view>

namespace whiteout::flakes::edit {

namespace {

namespace geom = wem::geom;

constexpr const char* kSoftLayers[] = {geom::names::kSoftBody,     geom::names::kSoftSoftness,
                                       geom::names::kSoftPainted,  geom::names::kSoftJoined,
                                       geom::names::kSoftBindLump, geom::names::kSoftBindWeight};

wem::SoftBody* BodyOf(wem::Model& model, u32 id) {
    return model.physics.softBody(id);
}

/// A name no soft body of @p model has: @p wanted, or "Soft", then numbered.
std::string FreeName(const wem::Model& model, const std::string& wanted) {
    const std::string base = wanted.empty() ? std::string(kSoftDefaultName) : wanted;
    const auto taken = [&](const std::string& name) {
        return std::any_of(model.physics.soft.begin(), model.physics.soft.end(),
                           [&](const wem::SoftBody& body) { return body.name == name; });
    };
    if (!taken(base))
        return base;
    for (u32 n = 2;; ++n) {
        const std::string numbered = base + " " + std::to_string(n);
        if (!taken(numbered))
            return numbered;
    }
}

/// The soft layers of @p mesh, made when missing.
struct SoftLayers {
    std::span<u32> body;
    std::span<f32> softness;
    std::span<u8> painted;

    explicit SoftLayers(wem::Mesh& mesh)
        : body(mesh.attributes.getOrCreate<u32>(geom::names::kSoftBody, geom::Domain::Vertex, geom::AttrType::U32)),
          softness(mesh.attributes.getOrCreate<f32>(geom::names::kSoftSoftness, geom::Domain::Vertex,
                                                    geom::AttrType::F32)),
          painted(mesh.attributes.getOrCreate<u8>(geom::names::kSoftPainted, geom::Domain::Vertex,
                                                  geom::AttrType::Bool)) {}
};

/// Writes @p region's blend softness for body @p id: every point of it, or,
/// with @p keepPainted, only those no brush touched.
void WriteBlend(wem::Model& model, u32 id, std::span<const wem::SoftMeshPoints> region, f32 blend, bool keepPainted) {
    const std::vector<std::vector<f32>> softness = wem::SoftBlendSoftness(model, region, blend);
    for (usize r = 0; r < region.size(); ++r) {
        if (region[r].mesh >= model.meshes.size())
            continue;
        SoftLayers layers(model.meshes[region[r].mesh]);
        for (usize k = 0; k < region[r].vertices.size(); ++k) {
            const u32 v = region[r].vertices[k];
            if (v >= layers.body.size())
                continue;
            layers.body[v] = id;
            if (!keepPainted || layers.painted[v] == 0)
                layers.softness[v] = softness[r][k];
        }
    }
}

} // namespace

SoftTarget SoftTargetOf(wem::ProfileId profile) {
    SoftTarget target;
    target.cap = std::max<u32>(1, wem::Profile(profile).maxBoneInfluences);
    target.equalShares = profile == wem::ProfileId::Wc3Classic;
    return target;
}

const char* CanMakeSoft(const wem::Document& document, u32 model, std::span<const wem::SoftMeshPoints> region) {
    if (model >= document.models.size())
        return "soft.refused.empty";
    const wem::Model& owner = document.models[model];
    bool any = false;
    for (const wem::SoftMeshPoints& part : region) {
        if (part.mesh >= owner.meshes.size() || part.vertices.empty())
            continue;
        const wem::Mesh& mesh = owner.meshes[part.mesh];
        if (mesh.faceCount() == 0)
            return "soft.refused.no_faces";
        std::vector<u8> chosen(mesh.vertexCount(), 0);
        for (const u32 v : part.vertices)
            if (v < chosen.size())
                chosen[v] = 1;
        // A point one of a cloth's or a billboard's faces draws cannot be soft:
        // the cloth moves it, and a billboard has no surface to move.
        const geom::FaceSet& faces = mesh.faceSet();
        const std::span<const u32> sectionOf = mesh.faceSections();
        std::size_t corner = 0;
        for (std::size_t f = 0; f < faces.faceCount(); ++f) {
            const u32 section = f < sectionOf.size() ? sectionOf[f] : 0;
            const wem::SectionFlags flags =
                section < mesh.sections.size() ? mesh.sections[section].flags : wem::SectionFlags::None;
            const bool cloth = wem::hasFlag(flags, wem::SectionFlags::ClothSimulated) ||
                               wem::hasFlag(flags, wem::SectionFlags::ClothInfluenced);
            const bool billboard = wem::hasFlag(flags, wem::SectionFlags::Billboard);
            for (u32 k = 0; k < faces.faceValence[f]; ++k) {
                const u32 v = faces.cornerVertex[corner + k];
                if (v >= chosen.size() || chosen[v] == 0)
                    continue;
                any = true;
                if (cloth)
                    return "soft.refused.cloth";
                if (billboard)
                    return "soft.refused.billboard";
            }
            corner += faces.faceValence[f];
        }
        const std::span<const u32> bodyOf = mesh.attributes.get<u32>(geom::names::kSoftBody, geom::Domain::Vertex);
        for (const u32 v : part.vertices)
            if (v < bodyOf.size() && bodyOf[v] != 0)
                return "soft.refused.taken";
    }
    if (!any)
        return "soft.refused.empty";
    if (wem::CountSoftRegion(owner, region, 4).bones.empty())
        return "soft.refused.unskinned";
    return nullptr;
}

f32 SoftFoldLargestShift(const wem::Document& document, u32 model, const wem::SoftFoldPlan& plan) {
    if (plan.changes.empty() || model >= document.models.size())
        return 0.0f;
    const wem::Animator animator(document, model);
    f32 worst = 0.0f;
    for (u32 c = 0; c < document.clips.size(); ++c) {
        const wem::Clip& clip = document.clips[c];
        if (clip.model != model || clip.duration <= 0.0f)
            continue;
        const u32 frames = static_cast<u32>(std::ceil(clip.duration * 30.0f));
        for (u32 f = 0; f <= frames; ++f) {
            wem::Mix mix;
            mix.plays.push_back(wem::Play{c, std::min(static_cast<f32>(f) / 30.0f, clip.duration), 1.0f, false});
            wem::Pose pose;
            animator.evaluate(mix, pose);
            worst = std::max(worst, wem::SoftFoldShift(document.models[model], plan, pose.skinning));
        }
    }
    return worst;
}

u32 ProposedSoftDetail(const wem::SoftCount& count) {
    // Sixteen do most of it (§6.2), where five bones carry the bulk and each
    // lump has some thirty points to lie among.
    return count.largestShare(5) >= 0.4f && count.points >= 16u * 32u ? 16u : 0u;
}

namespace {

/// What @p count's bones say of why they are copied.
void CountCopies(const wem::SoftCount& count, SoftReadout& out) {
    for (const wem::SoftBoneCount& bone : count.bones) {
        out.ridden += bone.outside || bone.outsideBelow ? 1 : 0;
        out.below += !bone.outside && !bone.outsideBelow && bone.skinBelow ? 1 : 0;
        out.staged += !bone.outside && !bone.outsideBelow && !bone.skinBelow && bone.staged ? 1 : 0;
    }
}

u32 ModelPoints(const wem::Model& model) {
    u32 points = 0;
    for (u32 m = 0; m < model.meshes.size(); ++m)
        points += static_cast<u32>(wem::SoftPointsOfMesh(model, m).vertices.size());
    return points;
}

/// The share of @p count's area the bones in @p carriers carry.
f32 ShareOf(const wem::SoftCount& count, std::span<const u32> carriers) {
    f32 share = 0.0f;
    for (const wem::SoftBoneCount& bone : count.bones)
        if (std::find(carriers.begin(), carriers.end(), bone.node) != carriers.end())
            share += bone.share;
    return share;
}

} // namespace

SoftReadout ReadSoftBody(const wem::Document& document, u32 model, wem::ProfileId profile, u32 body) {
    SoftReadout out;
    if (model >= document.models.size())
        return out;
    const wem::Model& owner = document.models[model];
    const wem::SoftBody* record = owner.physics.softBody(body);
    if (record == nullptr)
        return out;
    const SoftTarget target = SoftTargetOf(profile);
    out.cap = target.cap;
    out.lanesForProfile = record->influences == target.cap && record->equalShares == target.equalShares;
    const std::vector<wem::SoftMeshPoints> region = SoftRegionOfBody(owner, body);
    out.count = wem::CountSoftRegion(owner, region, target.cap);
    out.size = wem::SoftRegionSize(owner, region);
    out.modelPoints = ModelPoints(owner);
    CountCopies(out.count, out);
    std::vector<u32> carriers;
    for (const wem::SoftLump& lump : record->lumps) {
        out.asTheyAre += lump.kind == wem::SoftLumpKind::Bone ? 1 : 0;
        out.copies += lump.kind == wem::SoftLumpKind::Copy ? 1 : 0;
        if (lump.kind != wem::SoftLumpKind::Surface)
            continue;
        if (lump.rider != 0) {
            ++out.riders;
            continue;
        }
        ++out.surface;
        out.claimed += lump.effect != 0 ? 1 : 0;
        if (lump.effect == 0 && std::find(carriers.begin(), carriers.end(), lump.carrier) == carriers.end())
            carriers.push_back(lump.carrier);
    }
    out.surfaceBones = static_cast<u32>(carriers.size());
    out.reach = ShareOf(out.count, carriers);
    for (const SoftOwnPart& part : SoftPartsOfBody(owner, body))
        out.riderPoints += part.rides ? part.points : 0;
    // An edge blend's points with no slot to spare.
    wem::SoftSkinSource skin(owner, target.cap);
    for (const wem::SoftMeshPoints& part : region) {
        const std::span<const f32> softness =
            owner.meshes[part.mesh].attributes.get<f32>(geom::names::kSoftSoftness, geom::Domain::Vertex);
        for (const u32 v : part.vertices)
            if (v < softness.size() && softness[v] > 0.0f && softness[v] < 1.0f &&
                wem::SoftAllOrNone(static_cast<u32>(skin.of(part.mesh, v).size()), target.cap))
                ++out.allOrNone;
    }
    return out;
}

SoftReadout ReadSoftRegion(const wem::Document& document, u32 model, wem::ProfileId profile,
                           std::span<const wem::SoftMeshPoints> region, const SoftMakeOptions& options) {
    SoftReadout out;
    if (model >= document.models.size())
        return out;
    const wem::Model& owner = document.models[model];
    const SoftTarget target = SoftTargetOf(profile);
    out.cap = target.cap;
    out.count = wem::CountSoftRegion(owner, region, target.cap);
    out.size = wem::SoftRegionSize(owner, region);
    out.modelPoints = ModelPoints(owner);
    CountCopies(out.count, out);
    // `MakeSurfaceLumps`' share: three each to the largest bones.
    const u32 bones = static_cast<u32>(out.count.bones.size());
    out.surface = bones == 0 ? 0 : std::min<u32>(options.detail, 96);
    out.surfaceBones = out.surface == 0 ? 0 : std::clamp<u32>(out.surface / 3, 1, bones);
    out.reach = out.count.largestShare(out.surfaceBones);
    // `BoneLumps`' rule, counted; and `MakeSoftLumps`': a bone a lump of the
    // surface hangs from is copied, which the largest are.
    std::vector<u32> largest(bones);
    for (u32 i = 0; i < bones; ++i)
        largest[i] = i;
    std::stable_sort(largest.begin(), largest.end(),
                     [&](u32 a, u32 b) { return out.count.bones[a].share > out.count.bones[b].share; });
    for (u32 place = 0; place < bones; ++place) {
        const wem::SoftBoneCount& bone = out.count.bones[largest[place]];
        const bool own = !options.copyAll && place >= out.surfaceBones &&
                         (bone.asItIs() || (options.chainsAsTheyAre && !bone.outside && !bone.outsideBelow));
        (own ? out.asTheyAre : out.copies) += 1;
    }
    return out;
}

std::vector<wem::SoftMeshPoints> SoftRegionOfMeshes(const wem::Model& model, std::span<const u32> meshes) {
    std::vector<wem::SoftMeshPoints> out;
    std::vector<u32> sorted(meshes.begin(), meshes.end());
    std::sort(sorted.begin(), sorted.end());
    sorted.erase(std::unique(sorted.begin(), sorted.end()), sorted.end());
    for (const u32 mesh : sorted) {
        wem::SoftMeshPoints part = wem::SoftPointsOfMesh(model, mesh);
        if (!part.vertices.empty())
            out.push_back(std::move(part));
    }
    return out;
}

std::vector<wem::SoftMeshPoints> SoftRegionOfMaterials(const wem::Model& model, std::span<const u32> slots) {
    std::vector<wem::SoftMeshPoints> out;
    for (u32 m = 0; m < model.meshes.size(); ++m) {
        const geom::ElementSet faces = geom::FacesOfMaterials(model.meshes[m], slots);
        if (faces.faces.empty())
            continue;
        wem::SoftMeshPoints part = wem::SoftPointsOfFaces(model, m, faces.faces);
        if (!part.vertices.empty())
            out.push_back(std::move(part));
    }
    return out;
}

std::vector<wem::SoftMeshPoints> SoftRegionOfBones(const wem::Model& model, std::span<const u32> bones) {
    std::vector<wem::SoftMeshPoints> out;
    wem::SoftSkinSource skin(model, 8);
    for (u32 m = 0; m < model.meshes.size(); ++m) {
        const wem::SoftMeshPoints drawn = wem::SoftPointsOfMesh(model, m);
        wem::SoftMeshPoints part;
        part.mesh = m;
        for (const u32 v : drawn.vertices) {
            f32 share = 0.0f;
            for (const geom::Influence& influence : skin.of(m, v))
                if (std::find(bones.begin(), bones.end(), influence.bone) != bones.end())
                    share += influence.weight;
            if (share >= 0.5f)
                part.vertices.push_back(v);
        }
        if (!part.vertices.empty())
            out.push_back(std::move(part));
    }
    return out;
}

namespace {

/// Whether a bone of @p role holds a figure up or moves it: the trunk, a limb,
/// a hand or a foot. One that does is not left to swing.
bool Structural(wem::RigRole role) {
    switch (role) {
    case wem::RigRole::Body:
    case wem::RigRole::Spine:
    case wem::RigRole::Neck:
    case wem::RigRole::Head:
    case wem::RigRole::Clavicle:
    case wem::RigRole::Upper:
    case wem::RigRole::Lower:
    case wem::RigRole::Hock:
    case wem::RigRole::End:
    case wem::RigRole::Toe:
    case wem::RigRole::Twist:
        return true;
    default:
        return false;
    }
}

/// Per node of @p owner, whether *Swings* is off for it by default (§8.3, the
/// plan's P12): by the rig's roles as the record holds them, or as a detection
/// on a copy finds them where nobody has detected the model. A finger is under
/// a hand: what hangs from an End is off with it.
std::vector<u8> StiffByRole(const wem::Model& owner) {
    const std::vector<wem::Node>& nodes = owner.nodes.nodes;
    std::vector<wem::RigRole> roles(nodes.size(), wem::RigRole::None);
    const bool recorded = std::any_of(nodes.begin(), nodes.end(), [](const wem::Node& node) { return !node.rig.empty(); });
    if (recorded) {
        for (usize n = 0; n < nodes.size(); ++n)
            roles[n] = nodes[n].rig.role;
    } else {
        wem::Model copy = owner;
        wem::DetectRig(copy);
        for (usize n = 0; n < nodes.size() && n < copy.nodes.nodes.size(); ++n)
            roles[n] = copy.nodes.nodes[n].rig.role;
    }
    std::vector<u8> stiff(nodes.size(), 0);
    for (usize n = 0; n < nodes.size(); ++n) {
        stiff[n] = Structural(roles[n]) ? 1 : 0;
        for (u32 up = nodes[n].parent, guard = 0; stiff[n] == 0 && up < nodes.size() && guard < nodes.size();
             up = nodes[up].parent, ++guard)
            stiff[n] = roles[up] == wem::RigRole::End || roles[up] == wem::RigRole::Toe ? 1 : 0;
    }
    return stiff;
}

/// The bones @p body uses as they are, each with its *Swings*: what a remake
/// keeps of the lumps it is about to make again.
std::vector<std::pair<u32, bool>> SwingsOf(const wem::SoftBody& body) {
    std::vector<std::pair<u32, bool>> out;
    for (const wem::SoftLump& lump : body.lumps)
        if (lump.kind == wem::SoftLumpKind::Bone)
            out.emplace_back(lump.node, lump.swings);
    return out;
}

/// *Swings* on @p body's new lumps: its default, then what @p kept says for a
/// bone that was one before. A copy and a surface lump always swing, but for
/// a strand's: its Drip poses it, and a Jiggle leaves it alone.
///
/// A bone that carries an attachment, an emitter or any node that is no bone
/// is off by default too (§5.4): what hangs from it stays where the animation
/// has it, unless the bone is marked.
void ApplySwings(const wem::Model& owner, wem::SoftBody& body, const std::vector<std::pair<u32, bool>>& kept) {
    const bool any = std::any_of(body.lumps.begin(), body.lumps.end(),
                                 [](const wem::SoftLump& lump) { return lump.kind == wem::SoftLumpKind::Bone; });
    if (any) {
        std::vector<u8> stiff = StiffByRole(owner);
        for (const wem::Node& node : owner.nodes.nodes)
            if (!node.removed && node.kind != wem::NodeKind::Bone && node.parent < stiff.size())
                stiff[node.parent] = 1;
        for (wem::SoftLump& lump : body.lumps) {
            if (lump.kind != wem::SoftLumpKind::Bone)
                continue;
            lump.swings = !(lump.node < stiff.size() && stiff[lump.node] != 0);
            for (const auto& [node, swings] : kept)
                if (node == lump.node)
                    lump.swings = swings;
        }
    }
    for (wem::SoftLump& lump : body.lumps)
        if (lump.kind != wem::SoftLumpKind::Surface && SoftIsStrandBone(body, lump.node))
            lump.swings = false;
}

} // namespace

namespace {

bool SamePart(const wem::SoftPart& a, const wem::SoftPart& b) {
    return a.mesh == b.mesh && a.material == b.material;
}

/// The vertices @p part's faces draw on @p owner, ascending.
std::vector<u32> PartVertices(const wem::Model& owner, const wem::SoftPart& part) {
    if (part.mesh >= owner.meshes.size())
        return {};
    if (part.material == wem::kInvalidIndex)
        return wem::SoftPointsOfMesh(owner, part.mesh).vertices;
    const u32 slots[] = {part.material};
    const geom::ElementSet faces = geom::FacesOfMaterials(owner.meshes[part.mesh], slots);
    if (faces.faces.empty())
        return {};
    return wem::SoftPointsOfFaces(owner, part.mesh, faces.faces).vertices;
}

/// A part made to ride (§5.4) joins the body: its points that no soft body
/// holds become @p id's. They are stiff in their layer and marked painted, so
/// a remake leaves them so; and marked as joined, so that let go they leave as
/// they came and a point the region held stays. False when the part then
/// holds no point of the body: it cannot ride.
bool JoinRider(wem::Document& document, u32 model, u32 id, const wem::SoftPart& part) {
    wem::Model& owner = document.models[model];
    wem::SoftMeshPoints free;
    free.mesh = part.mesh;
    bool holds = false;
    {
        const std::vector<u32> vertices = PartVertices(owner, part);
        if (vertices.empty())
            return false;
        const std::span<const u32> bodyOf =
            owner.meshes[part.mesh].attributes.get<u32>(geom::names::kSoftBody, geom::Domain::Vertex);
        for (const u32 v : vertices) {
            const u32 of = v < bodyOf.size() ? bodyOf[v] : 0;
            holds = holds || of == id;
            if (of == 0)
                free.vertices.push_back(v);
        }
    }
    if (free.vertices.empty() ||
        CanMakeSoft(document, model, std::span<const wem::SoftMeshPoints>(&free, 1)) != nullptr)
        return holds;
    SoftLayers layers(owner.meshes[part.mesh]);
    const std::span<u8> joined = owner.meshes[part.mesh].attributes.getOrCreate<u8>(
        geom::names::kSoftJoined, geom::Domain::Vertex, geom::AttrType::Bool);
    for (const u32 v : free.vertices) {
        if (v >= layers.body.size())
            continue;
        layers.body[v] = id;
        layers.softness[v] = 0.0f;
        layers.painted[v] = 1;
        joined[v] = 1;
    }
    return true;
}

/// A part let go (§5.4): its points that joined to ride, and that only its own
/// faces draw, leave the body. One the region held stays, painted stiff by
/// hand or not. A mesh no body holds a point of then has no soft layer, as
/// before any, and one no point joined has no layer of them.
void LeaveRider(wem::Model& owner, u32 id, const wem::SoftPart& part) {
    if (part.mesh >= owner.meshes.size())
        return;
    const std::vector<u32> vertices = PartVertices(owner, part);
    wem::Mesh& mesh = owner.meshes[part.mesh];
    const std::span<u32> bodyOf = mesh.attributes.get<u32>(geom::names::kSoftBody, geom::Domain::Vertex);
    const std::span<f32> softness = mesh.attributes.get<f32>(geom::names::kSoftSoftness, geom::Domain::Vertex);
    const std::span<u8> painted = mesh.attributes.get<u8>(geom::names::kSoftPainted, geom::Domain::Vertex);
    const std::span<u8> joined = mesh.attributes.get<u8>(geom::names::kSoftJoined, geom::Domain::Vertex);
    if (bodyOf.empty() || softness.size() != bodyOf.size() || painted.size() != bodyOf.size() ||
        joined.size() != bodyOf.size())
        return;
    // What another material's faces draw is the body's by them, and stays.
    std::vector<u8> shared(bodyOf.size(), 0);
    if (part.material != wem::kInvalidIndex) {
        const geom::FaceSet& faces = mesh.faceSet();
        const std::span<const u32> sectionOf = mesh.faceSections();
        std::size_t corner = 0;
        for (std::size_t f = 0; f < faces.faceCount(); ++f) {
            const u32 section = f < sectionOf.size() ? sectionOf[f] : 0;
            const u32 material =
                section < mesh.sections.size() ? mesh.sections[section].materialSlot : wem::kInvalidIndex;
            for (u32 k = 0; k < faces.faceValence[f]; ++k) {
                const u32 v = faces.cornerVertex[corner + k];
                if (material != part.material && v < shared.size())
                    shared[v] = 1;
            }
            corner += faces.faceValence[f];
        }
    }
    const auto lumps = mesh.attributes.get<std::array<u32, 4>>(geom::names::kSoftBindLump, geom::Domain::Vertex);
    const auto weights = mesh.attributes.get<std::array<f32, 4>>(geom::names::kSoftBindWeight, geom::Domain::Vertex);
    for (const u32 v : vertices) {
        if (v >= bodyOf.size() || bodyOf[v] != id || shared[v] != 0 || joined[v] == 0)
            continue;
        bodyOf[v] = 0;
        softness[v] = 0.0f;
        painted[v] = 0;
        joined[v] = 0;
        if (v < lumps.size())
            lumps[v] = {};
        if (v < weights.size())
            weights[v] = {};
    }
    if (std::all_of(bodyOf.begin(), bodyOf.end(), [](u32 of) { return of == 0; })) {
        for (const char* layer : kSoftLayers)
            mesh.attributes.remove(layer, geom::Domain::Vertex);
    } else if (std::all_of(joined.begin(), joined.end(), [](u8 mark) { return mark == 0; })) {
        mesh.attributes.remove(geom::names::kSoftJoined, geom::Domain::Vertex);
    }
}

/// The meshes that hold a point of body @p id, ascending.
std::vector<u32> MeshesOf(const wem::Model& owner, u32 id) {
    std::vector<u32> out;
    for (u32 m = 0; m < owner.meshes.size(); ++m) {
        const std::span<const u32> bodyOf =
            owner.meshes[m].attributes.get<u32>(geom::names::kSoftBody, geom::Domain::Vertex);
        if (std::find(bodyOf.begin(), bodyOf.end(), id) != bodyOf.end())
            out.push_back(m);
    }
    return out;
}

/// The body's riders become @p wanted (§5.4): a part no longer among them is
/// let go, each of the rest joins, and one that holds no point of the body is
/// left out. What rides is not kept clear of, and the body's meshes are those
/// that hold its points now.
void SetRiders(wem::Document& document, u32 model, u32 id, std::span<const wem::SoftPart> wanted) {
    wem::Model& owner = document.models[model];
    const std::vector<wem::SoftPart> were = BodyOf(owner, id)->riders;
    for (const wem::SoftPart& was : were)
        if (std::none_of(wanted.begin(), wanted.end(), [&](const wem::SoftPart& part) { return SamePart(part, was); }))
            LeaveRider(owner, id, was);
    std::vector<wem::SoftPart> riders;
    for (const wem::SoftPart& part : wanted) {
        const bool twice =
            std::any_of(riders.begin(), riders.end(), [&](const wem::SoftPart& has) { return SamePart(has, part); });
        if (!twice && JoinRider(document, model, id, part))
            riders.push_back(part);
    }
    wem::SoftBody& body = *BodyOf(owner, id);
    std::erase_if(body.inside, [&](const wem::SoftPart& kept) {
        return std::any_of(riders.begin(), riders.end(), [&](const wem::SoftPart& part) {
            return part.mesh == kept.mesh && (part.material == wem::kInvalidIndex || part.material == kept.material);
        });
    });
    body.riders = std::move(riders);
    body.meshes = MeshesOf(owner, id);
}

} // namespace

std::vector<SoftOwnPart> SoftPartsOfBody(const wem::Model& model, u32 body) {
    std::vector<SoftOwnPart> out;
    const wem::SoftBody* record = model.physics.softBody(body);
    if (record == nullptr)
        return out;
    for (u32 m = 0; m < model.meshes.size(); ++m) {
        if (m == record->drips)
            continue;
        const wem::Mesh& mesh = model.meshes[m];
        const std::span<const u32> bodyOf = mesh.attributes.get<u32>(geom::names::kSoftBody, geom::Domain::Vertex);
        if (std::find(bodyOf.begin(), bodyOf.end(), body) == bodyOf.end())
            continue;
        // Per material of the mesh, its vertices that are the body's.
        std::vector<std::pair<u32, std::vector<u8>>> byMaterial;
        const geom::FaceSet& faces = mesh.faceSet();
        const std::span<const u32> sectionOf = mesh.faceSections();
        std::size_t corner = 0;
        for (std::size_t f = 0; f < faces.faceCount(); ++f) {
            const u32 section = f < sectionOf.size() ? sectionOf[f] : 0;
            const u32 material =
                section < mesh.sections.size() ? mesh.sections[section].materialSlot : wem::kInvalidIndex;
            auto at = std::find_if(byMaterial.begin(), byMaterial.end(),
                                   [&](const auto& entry) { return entry.first == material; });
            if (at == byMaterial.end()) {
                byMaterial.emplace_back(material, std::vector<u8>(bodyOf.size(), 0));
                at = byMaterial.end() - 1;
            }
            for (u32 k = 0; k < faces.faceValence[f]; ++k) {
                const u32 v = faces.cornerVertex[corner + k];
                if (v < bodyOf.size() && bodyOf[v] == body)
                    at->second[v] = 1;
            }
            corner += faces.faceValence[f];
        }
        std::sort(byMaterial.begin(), byMaterial.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        for (const auto& [material, used] : byMaterial) {
            SoftOwnPart part;
            // A mesh of one material is named whole, as a part found beside the body is.
            part.part = wem::SoftPart{m, byMaterial.size() == 1 ? wem::kInvalidIndex : material};
            part.points = static_cast<u32>(std::count(used.begin(), used.end(), u8{1}));
            part.rides = std::any_of(record->riders.begin(), record->riders.end(), [&](const wem::SoftPart& rider) {
                return rider.mesh == m && (rider.material == wem::kInvalidIndex || rider.material == material);
            });
            if (part.points != 0)
                out.push_back(part);
        }
    }
    return out;
}

std::vector<wem::SoftMeshPoints> SoftRegionOfBody(const wem::Model& model, u32 body) {
    std::vector<wem::SoftMeshPoints> out;
    for (u32 m = 0; m < model.meshes.size(); ++m) {
        const std::span<const u32> bodyOf =
            model.meshes[m].attributes.get<u32>(geom::names::kSoftBody, geom::Domain::Vertex);
        wem::SoftMeshPoints part;
        part.mesh = m;
        for (u32 v = 0; v < bodyOf.size(); ++v)
            if (bodyOf[v] == body)
                part.vertices.push_back(v);
        if (!part.vertices.empty())
            out.push_back(std::move(part));
    }
    return out;
}

bool SoftCopiesEveryBone(wem::ProfileId profile) {
    return wem::Profile(profile).physics.switches;
}

PhysicsEdit MakeSoft(wem::Document& document, u32 model, wem::ProfileId profile,
                     std::span<const wem::SoftMeshPoints> region, const SoftMakeOptions& options, u32* made,
                     wem::SoftMakeReport* report) {
    if (CanMakeSoft(document, model, region) != nullptr)
        return {};
    PhysicsState before = CapturePhysics(document, model, false, true);
    wem::Model& owner = document.models[model];
    wem::SoftBody body;
    body.id = owner.physics.allocateId();
    body.name = FreeName(owner, options.name);
    body.blend = std::clamp(options.blend, 0.0f, 0.5f);
    body.detail = std::min<u32>(options.detail, 96);
    body.copyAll = options.copyAll;
    body.chainsAsTheyAre = options.chainsAsTheyAre;
    body.inside = options.inside;
    // It meets every collider the model offers (§8.3), as a cloth made here would.
    for (const wem::ClothCollider& collider : owner.physics.colliders)
        body.colliders.push_back(collider.id);
    for (const wem::SoftMeshPoints& part : region)
        if (part.mesh < owner.meshes.size() && !part.vertices.empty())
            body.meshes.push_back(part.mesh);
    std::sort(body.meshes.begin(), body.meshes.end());
    body.meshes.erase(std::unique(body.meshes.begin(), body.meshes.end()), body.meshes.end());
    WriteBlend(owner, body.id, region, body.blend, false);
    const u32 id = body.id;
    owner.physics.soft.push_back(std::move(body));
    const SoftTarget target = SoftTargetOf(profile);
    SetRiders(document, model, id, options.riders);
    if (options.insideFound) {
        std::vector<wem::SoftPart>& inside = owner.physics.soft.back().inside;
        inside.clear();
        for (const wem::SoftInside& found : wem::SoftPartsInside(owner, wem::GatherSoftPoints(owner, id, target.cap)))
            inside.push_back(found.part);
    }
    const wem::SoftMakeReport done =
        wem::MakeSoftLumps(owner, owner.physics.soft.back(), target.cap, target.equalShares);
    ApplySwings(owner, owner.physics.soft.back(), {});
    if (report)
        *report = done;
    if (made)
        *made = id;
    return FinishPhysics(document, model, std::move(before));
}

namespace {

/// Whether @p clip's bake carried soft body @p body.
bool BakedWith(const wem::Clip& clip, u32 body) {
    return clip.physics.has_value() && clip.physics->baked.has_value() &&
           std::find(clip.physics->baked->softIds.begin(), clip.physics->baked->softIds.end(), body) !=
               clip.physics->baked->softIds.end();
}

/// Whether @p channel is one of body @p body's lumps' tracks.
bool IsLumpChannelOf(const wem::AnimChannel& channel, u32 body) {
    return channel.target.kind == wem::TrackTarget::Kind::Physics && wem::SoftBodyOfSub(channel.target.sub) == body &&
           (channel.target.channel == wem::Channel::SoftLumpTranslation ||
            channel.target.channel == wem::Channel::SoftLumpRotation ||
            channel.target.channel == wem::Channel::SoftLumpScale);
}

/// Whether numbering @p body's lumps again touches a clip: one is baked with
/// it, or a bake since undone left its lumps' channels declared.
bool KeysLumps(const wem::Document& document, u32 model, u32 body) {
    const std::vector<wem::AnimChannel>& channels = document.models[model].animChannels.channels;
    return std::any_of(document.clips.begin(), document.clips.end(),
                       [&](const wem::Clip& clip) { return clip.model == model && BakedWith(clip, body); }) ||
           std::any_of(channels.begin(), channels.end(),
                       [&](const wem::AnimChannel& channel) { return IsLumpChannelOf(channel, body); });
}

/// Every clip of @p model baked with body @p body put back to its source,
/// and the body's lump channels gone with what was left of their keys: one a
/// bake since undone left declared would name a lump by a number it lost.
u32 UnbakeSoftClips(wem::Document& document, u32 model, u32 body) {
    u32 undone = 0;
    for (u32 c = 0; c < document.clips.size(); ++c)
        if (document.clips[c].model == model && BakedWith(document.clips[c], body)) {
            wem::UnbakeClip(document, c, false);
            ++undone;
        }
    std::vector<u32> channels;
    for (const wem::AnimChannel& channel : document.models[model].animChannels.channels)
        if (IsLumpChannelOf(channel, body))
            channels.push_back(channel.id);
    if (!channels.empty())
        wem::EraseChannels(document, model, channels);
    return undone;
}

/// The tail of a remake: body @p id's riders set to @p riders, its blend
/// written where no brush has been, its lumps and lanes made again and its
/// *Swings* kept. Made again as it stood, a bake of it holds, and with nothing
/// else moved there is nothing to journal: empty. A clip baked with lumps
/// since numbered again goes back to its source, and @p unbaked is how many.
PhysicsEdit FinishRemake(wem::Document& document, u32 model, wem::ProfileId profile, u32 id,
                         const std::vector<wem::SoftPart>& riders, const std::vector<wem::SoftLump>& lumpsBefore,
                         bool keyed, PhysicsState before, wem::SoftMakeReport* report, u32* unbaked) {
    wem::Model& owner = document.models[model];
    SetRiders(document, model, id, riders);
    wem::SoftBody& body = *BodyOf(owner, id);
    WriteBlend(owner, id, SoftRegionOfBody(owner, id), body.blend, true);
    const SoftTarget target = SoftTargetOf(profile);
    const std::vector<std::pair<u32, bool>> kept = SwingsOf(body);
    const wem::SoftMakeReport done = wem::MakeSoftLumps(owner, body, target.cap, target.equalShares);
    ApplySwings(owner, body, kept);
    if (report)
        *report = done;
    const bool renumbered = !wem::SameReflected(lumpsBefore, body.lumps);
    if (!renumbered && wem::SameReflected(before.physics, owner.physics) &&
        wem::SameReflected(before.meshes, owner.meshes))
        return {};
    if (keyed && renumbered) {
        const u32 undone = UnbakeSoftClips(document, model, id);
        if (unbaked)
            *unbaked = undone;
    }
    return FinishPhysics(document, model, std::move(before));
}

} // namespace

PhysicsEdit RemakeSoft(wem::Document& document, u32 model, wem::ProfileId profile, const wem::SoftBody& settings,
                       wem::SoftMakeReport* report, u32* unbaked) {
    if (model >= document.models.size() || BodyOf(document.models[model], settings.id) == nullptr)
        return {};
    // A remake that numbers the lumps again sends a clip baked with the body
    // back to its source, and the lumps' channels go: the bake is asked for
    // again (§11.4). The clips are journalled only when one holds them.
    const bool keyed = KeysLumps(document, model, settings.id);
    PhysicsState before = CapturePhysics(document, model, false, true, keyed);
    if (unbaked)
        *unbaked = 0;
    wem::Model& owner = document.models[model];
    wem::SoftBody& body = *BodyOf(owner, settings.id);
    const std::vector<wem::SoftLump> lumpsBefore = body.lumps;
    body.name = settings.name.empty() ? body.name : settings.name;
    body.blend = std::clamp(settings.blend, 0.0f, 0.5f);
    body.detail = std::min<u32>(settings.detail, 96);
    body.copyAll = settings.copyAll;
    body.chainsAsTheyAre = settings.chainsAsTheyAre;
    body.inside = settings.inside;
    return FinishRemake(document, model, profile, settings.id, settings.riders, lumpsBefore, keyed, std::move(before),
                        report, unbaked);
}

SoftDetailTrial TrySoftDetail(const wem::Document& document, u32 model, wem::ProfileId profile, u32 body, u32 clip,
                              u32 detail) {
    SoftDetailTrial out;
    if (model >= document.models.size() || clip >= document.clips.size() || document.clips[clip].model != model ||
        document.models[model].physics.softBody(body) == nullptr)
        return out;
    // The poses the clip plays, as a bake steps the body on them.
    const wem::Animator animator(document, model);
    const wem::SoftPoseAt poseAt = [&](f32 seconds, std::vector<Matrix44f>& skin) {
        wem::Pose pose;
        wem::SoftSourcePose(document, animator, clip, seconds, pose);
        skin = std::move(pose.skinning);
    };
    const f32 duration = document.clips[clip].duration;
    constexpr u32 kSamples = 6;
    const auto follows = [&](const wem::Document& in, u32 inModel, u32 inClip, f32* worst) {
        const wem::SoftStepper stepper(in, inModel, body);
        if (stepper.empty())
            return 0.0f;
        std::vector<Matrix44f> skin;
        wem::SoftStepResult step;
        f32 missed = 0.0f, largest = 0.0f, farthest = 0.0f;
        u32 asked = 0;
        for (u32 s = 0; s < kSamples; ++s) {
            const f32 seconds = duration * (static_cast<f32>(s) + 0.5f) / static_cast<f32>(kSamples);
            poseAt(seconds, skin);
            stepper.step(skin, wem::SoftClock{inClip, seconds}, poseAt, step);
            largest = std::max(largest, step.fit.largestMove);
            farthest = std::max(farthest, step.fit.worstMiss);
            if (step.fit.largestMove > 0.0f) {
                missed += step.fit.meanMiss;
                ++asked;
            }
        }
        if (asked == 0 || !(largest > 1e-9f))
            return 0.0f;
        if (worst)
            *worst = farthest / largest;
        return missed / static_cast<f32>(asked) / largest;
    };
    out.now = follows(document, model, clip, &out.worst);
    // The model and the clip alone, apart: the remake is of a copy. Its bones
    // are the document's, so the document's poses carry it.
    wem::Document apart;
    apart.profiles = document.profiles;
    apart.defaultProfile = document.defaultProfile;
    apart.space = document.space;
    apart.unitScale = document.unitScale;
    apart.models.push_back(document.models[model]);
    apart.clips.push_back(document.clips[clip]);
    apart.clips.front().model = 0;
    wem::SoftBody& remade = *apart.models.front().physics.softBody(body);
    remade.detail = std::min<u32>(detail, 96);
    const SoftTarget target = SoftTargetOf(profile);
    wem::MakeSoftLumps(apart.models.front(), remade, target.cap, target.equalShares);
    out.remade = follows(apart, 0, 0, nullptr);
    return out;
}

namespace {

/// What a change of a body's region comes to, a part a mesh.
struct RegionChange {
    std::vector<wem::SoftMeshPoints> joins;   ///< Free points that become the body's.
    std::vector<wem::SoftMeshPoints> settles; ///< Points that rode it and are its own now.
    std::vector<wem::SoftMeshPoints> leaves;
    /// Per mesh and vertex: 1 named to add, 2 to remove. A point named by both is added.
    std::vector<std::vector<u8>> asked;
    bool taken = false; ///< A point to add is another body's.
    u32 left = 0;       ///< The body's own points after it, its strands aside.

    bool empty() const {
        return joins.empty() && settles.empty() && leaves.empty();
    }
};

RegionChange PlanRegionChange(const wem::Model& owner, const wem::SoftBody& record,
                              std::span<const wem::SoftMeshPoints> add, std::span<const wem::SoftMeshPoints> remove) {
    RegionChange out;
    out.asked.resize(owner.meshes.size());
    const auto mark = [&](std::span<const wem::SoftMeshPoints> parts, u8 as) {
        for (const wem::SoftMeshPoints& part : parts) {
            // A strand is its Drip's making: no choice takes it or lets it go.
            if (part.mesh >= owner.meshes.size() || part.mesh == record.drips)
                continue;
            std::vector<u8>& asked = out.asked[part.mesh];
            asked.resize(owner.meshes[part.mesh].vertexCount(), 0);
            for (const u32 v : part.vertices)
                if (v < asked.size())
                    asked[v] = as;
        }
    };
    mark(remove, 2);
    mark(add, 1);
    for (u32 m = 0; m < owner.meshes.size(); ++m) {
        if (m == record.drips)
            continue;
        const geom::AttributeSet& attributes = owner.meshes[m].attributes;
        const std::span<const u32> bodyOf = attributes.get<u32>(geom::names::kSoftBody, geom::Domain::Vertex);
        const std::span<const u8> joined = attributes.get<u8>(geom::names::kSoftJoined, geom::Domain::Vertex);
        const std::vector<u8>& asked = out.asked[m];
        wem::SoftMeshPoints joins, settles, leaves;
        joins.mesh = settles.mesh = leaves.mesh = m;
        const usize count = std::max<usize>(asked.size(), bodyOf.size());
        for (u32 v = 0; v < count; ++v) {
            const u32 of = v < bodyOf.size() ? bodyOf[v] : 0;
            const bool rides = of == record.id && v < joined.size() && joined[v] != 0;
            const u8 as = v < asked.size() ? asked[v] : 0;
            bool own = of == record.id && !rides;
            if (as == 1 && of == 0) {
                joins.vertices.push_back(v);
                own = true;
            } else if (as == 1 && rides) {
                settles.vertices.push_back(v);
                own = true;
            } else if (as == 1 && of != record.id) {
                out.taken = true;
            } else if (as == 2 && of == record.id) {
                leaves.vertices.push_back(v);
                own = false;
            }
            out.left += own ? 1 : 0;
        }
        if (!joins.vertices.empty())
            out.joins.push_back(std::move(joins));
        if (!settles.vertices.empty())
            out.settles.push_back(std::move(settles));
        if (!leaves.vertices.empty())
            out.leaves.push_back(std::move(leaves));
    }
    return out;
}

/// Whether a corner of @p place's face is body @p id's: a place on a mesh
/// that left the body is no place of it.
bool PlaceHeld(const wem::Model& owner, u32 id, const wem::SoftPlace& place) {
    if (place.mesh >= owner.meshes.size())
        return false;
    const wem::Mesh& mesh = owner.meshes[place.mesh];
    const geom::FaceSet& faces = mesh.faceSet();
    if (place.face >= faces.faceCount())
        return false;
    const std::span<const u32> bodyOf = mesh.attributes.get<u32>(geom::names::kSoftBody, geom::Domain::Vertex);
    usize corner = 0;
    for (u32 f = 0; f < place.face; ++f)
        corner += faces.faceValence[f];
    for (u32 k = 0; k < faces.faceValence[place.face]; ++k)
        if (const u32 v = faces.cornerVertex[corner + k]; v < bodyOf.size() && bodyOf[v] == id)
            return true;
    return false;
}

} // namespace

std::vector<SoftMeshRow> SoftMeshRows(const wem::Document& document, u32 model, u32 body) {
    std::vector<SoftMeshRow> out;
    if (model >= document.models.size())
        return out;
    const wem::Model& owner = document.models[model];
    for (u32 m = 0; m < owner.meshes.size(); ++m) {
        if (std::any_of(owner.physics.soft.begin(), owner.physics.soft.end(),
                        [&](const wem::SoftBody& each) { return each.drips == m; }))
            continue;
        const wem::Mesh& mesh = owner.meshes[m];
        const std::span<const u32> bodyOf = mesh.attributes.get<u32>(geom::names::kSoftBody, geom::Domain::Vertex);
        const std::span<const u8> joined = mesh.attributes.get<u8>(geom::names::kSoftJoined, geom::Domain::Vertex);
        SoftMeshRow row;
        row.mesh = m;
        wem::SoftMeshPoints free;
        free.mesh = m;
        for (const u32 v : wem::SoftPointsOfMesh(owner, m).vertices) {
            ++row.points;
            const u32 of = v < bodyOf.size() ? bodyOf[v] : 0;
            if (of == 0)
                free.vertices.push_back(v);
            else if (of != body)
                row.other = row.other == 0 ? of : row.other;
            else if (v < joined.size() && joined[v] != 0)
                ++row.rides;
            else
                ++row.held;
        }
        row.free = static_cast<u32>(free.vertices.size());
        if (!free.vertices.empty())
            row.refusal = CanMakeSoft(document, model, std::span<const wem::SoftMeshPoints>(&free, 1));
        out.push_back(row);
    }
    return out;
}

const char* CanChangeSoftRegion(const wem::Document& document, u32 model, u32 body,
                                std::span<const wem::SoftMeshPoints> add,
                                std::span<const wem::SoftMeshPoints> remove) {
    const wem::SoftBody* record = model < document.models.size() ? document.models[model].physics.softBody(body) : nullptr;
    if (record == nullptr)
        return "soft.refused.empty";
    const RegionChange change = PlanRegionChange(document.models[model], *record, add, remove);
    if (change.taken)
        return "soft.refused.taken";
    if (!change.joins.empty())
        if (const char* refusal = CanMakeSoft(document, model, change.joins))
            return refusal;
    return change.left == 0 ? "soft.refused.last" : nullptr;
}

PhysicsEdit ChangeSoftRegion(wem::Document& document, u32 model, wem::ProfileId profile, u32 body,
                             std::span<const wem::SoftMeshPoints> add, std::span<const wem::SoftMeshPoints> remove,
                             wem::SoftMakeReport* report, u32* unbaked) {
    if (unbaked)
        *unbaked = 0;
    if (CanChangeSoftRegion(document, model, body, add, remove) != nullptr)
        return {};
    wem::Model& owner = document.models[model];
    const RegionChange change = PlanRegionChange(owner, *BodyOf(owner, body), add, remove);
    if (change.empty())
        return {};
    const bool keyed = KeysLumps(document, model, body);
    PhysicsState before = CapturePhysics(document, model, false, true, keyed);
    const std::vector<wem::SoftLump> lumpsBefore = BodyOf(owner, body)->lumps;
    // In: a point's softness is the blend's, written with the rest below.
    for (const wem::SoftMeshPoints& part : change.joins) {
        SoftLayers layers(owner.meshes[part.mesh]);
        for (const u32 v : part.vertices) {
            layers.body[v] = body;
            layers.softness[v] = 0.0f;
            layers.painted[v] = 0;
        }
    }
    for (const wem::SoftMeshPoints& part : change.settles) {
        geom::AttributeSet& attributes = owner.meshes[part.mesh].attributes;
        const std::span<u8> painted = attributes.get<u8>(geom::names::kSoftPainted, geom::Domain::Vertex);
        const std::span<u8> joined = attributes.get<u8>(geom::names::kSoftJoined, geom::Domain::Vertex);
        for (const u32 v : part.vertices) {
            joined[v] = 0;
            if (v < painted.size())
                painted[v] = 0;
        }
        if (std::all_of(joined.begin(), joined.end(), [](u8 mark) { return mark == 0; }))
            attributes.remove(geom::names::kSoftJoined, geom::Domain::Vertex);
    }
    // Out: the point is its own skin's again, and a mesh no body holds a
    // point of has no soft layer, as before any.
    for (const wem::SoftMeshPoints& part : change.leaves) {
        geom::AttributeSet& attributes = owner.meshes[part.mesh].attributes;
        const std::span<u32> bodyOf = attributes.get<u32>(geom::names::kSoftBody, geom::Domain::Vertex);
        const std::span<f32> softness = attributes.get<f32>(geom::names::kSoftSoftness, geom::Domain::Vertex);
        const std::span<u8> painted = attributes.get<u8>(geom::names::kSoftPainted, geom::Domain::Vertex);
        const std::span<u8> joined = attributes.get<u8>(geom::names::kSoftJoined, geom::Domain::Vertex);
        const auto lumps = attributes.get<std::array<u32, 4>>(geom::names::kSoftBindLump, geom::Domain::Vertex);
        const auto weights = attributes.get<std::array<f32, 4>>(geom::names::kSoftBindWeight, geom::Domain::Vertex);
        for (const u32 v : part.vertices) {
            bodyOf[v] = 0;
            if (v < softness.size())
                softness[v] = 0.0f;
            if (v < painted.size())
                painted[v] = 0;
            if (v < joined.size())
                joined[v] = 0;
            if (v < lumps.size())
                lumps[v] = {};
            if (v < weights.size())
                weights[v] = {};
        }
        if (std::all_of(bodyOf.begin(), bodyOf.end(), [](u32 of) { return of == 0; })) {
            for (const char* layer : kSoftLayers)
                attributes.remove(layer, geom::Domain::Vertex);
        } else if (!joined.empty() && std::all_of(joined.begin(), joined.end(), [](u8 mark) { return mark == 0; })) {
            attributes.remove(geom::names::kSoftJoined, geom::Domain::Vertex);
        }
    }
    wem::SoftBody& record = *BodyOf(owner, body);
    record.meshes = MeshesOf(owner, body);
    // A part named whole is the region's to say: it no longer rides.
    std::vector<wem::SoftPart> riders;
    for (const wem::SoftPart& part : record.riders) {
        if (part.mesh >= change.asked.size())
            continue;
        const std::vector<u32> vertices = PartVertices(owner, part);
        const std::vector<u8>& asked = change.asked[part.mesh];
        if (!std::all_of(vertices.begin(), vertices.end(), [&](u32 v) { return v < asked.size() && asked[v] != 0; }))
            riders.push_back(part);
    }
    // What is the body's own is not what it keeps clear of.
    std::erase_if(record.inside, [&](const wem::SoftPart& part) {
        if (part.mesh >= owner.meshes.size())
            return false;
        const std::span<const u32> bodyOf =
            owner.meshes[part.mesh].attributes.get<u32>(geom::names::kSoftBody, geom::Domain::Vertex);
        const std::vector<u32> vertices = PartVertices(owner, part);
        return std::any_of(vertices.begin(), vertices.end(),
                           [&](u32 v) { return v < bodyOf.size() && bodyOf[v] == body; });
    });
    // A place on a face that left starts again where its kind starts.
    for (wem::SoftEffect& effect : record.effects) {
        if (effect.place.mesh == wem::kInvalidIndex || PlaceHeld(owner, body, effect.place))
            continue;
        const f32 radius = effect.place.radius;
        effect.place = SoftDefaultPlace(document, model, body, effect.kind);
        effect.place.radius = radius;
    }
    return FinishRemake(document, model, profile, body, riders, lumpsBefore, keyed, std::move(before), report,
                        unbaked);
}

PhysicsEdit RemoveSoft(wem::Document& document, u32 model, u32 body) {
    if (model >= document.models.size() || BodyOf(document.models[model], body) == nullptr)
        return {};
    // Strands are bones and a mesh, which this entry does not hold.
    if (const wem::SoftEffect* drip = SoftDripOf(*BodyOf(document.models[model], body));
        drip != nullptr && !drip->drip->strandNodes.empty())
        return {};
    PhysicsState before = CapturePhysics(document, model, false, true, true);
    // A clip baked with it goes back to its source first: a bone it keyed in
    // place has its hand keys again.
    UnbakeSoftClips(document, model, body);
    // Its channels, and their keys in every clip.
    std::vector<u32> channels;
    for (const wem::AnimChannel& channel : document.models[model].animChannels.channels)
        if (channel.target.kind == wem::TrackTarget::Kind::Physics && wem::IsSoftChannel(channel.target.channel) &&
            wem::SoftBodyOfSub(channel.target.sub) == body)
            channels.push_back(channel.id);
    if (!channels.empty())
        wem::EraseChannels(document, model, channels);
    wem::Model& owner = document.models[model];
    for (wem::Mesh& mesh : owner.meshes) {
        const std::span<u32> bodyOf = mesh.attributes.get<u32>(geom::names::kSoftBody, geom::Domain::Vertex);
        if (bodyOf.empty())
            continue;
        const std::span<f32> softness = mesh.attributes.get<f32>(geom::names::kSoftSoftness, geom::Domain::Vertex);
        const std::span<u8> painted = mesh.attributes.get<u8>(geom::names::kSoftPainted, geom::Domain::Vertex);
        const std::span<u8> joined = mesh.attributes.get<u8>(geom::names::kSoftJoined, geom::Domain::Vertex);
        const auto lumps = mesh.attributes.get<std::array<u32, 4>>(geom::names::kSoftBindLump, geom::Domain::Vertex);
        const auto weights =
            mesh.attributes.get<std::array<f32, 4>>(geom::names::kSoftBindWeight, geom::Domain::Vertex);
        bool others = false;
        for (u32 v = 0; v < bodyOf.size(); ++v) {
            if (bodyOf[v] != body) {
                others = others || bodyOf[v] != 0;
                continue;
            }
            bodyOf[v] = 0;
            if (v < softness.size())
                softness[v] = 0.0f;
            if (v < painted.size())
                painted[v] = 0;
            if (v < joined.size())
                joined[v] = 0;
            if (v < lumps.size())
                lumps[v] = {};
            if (v < weights.size())
                weights[v] = {};
        }
        // The last body's layers go with it: the mesh is as it was before any.
        if (!others)
            for (const char* layer : kSoftLayers)
                mesh.attributes.remove(layer, geom::Domain::Vertex);
    }
    std::erase_if(owner.physics.soft, [&](const wem::SoftBody& each) { return each.id == body; });
    // Nothing names the id any more, so the next record may take it again.
    if (body + 1 == owner.physics.nextId)
        owner.physics.nextId = body;
    return FinishPhysics(document, model, std::move(before));
}

PhysicsEdit SetSoft(wem::Document& document, u32 model, const wem::SoftBody& value) {
    if (model >= document.models.size() || BodyOf(document.models[model], value.id) == nullptr)
        return {};
    PhysicsState before = CapturePhysics(document, model);
    *BodyOf(document.models[model], value.id) = value;
    return FinishPhysics(document, model, std::move(before));
}

namespace {

/// Per section of @p mesh, its faces with a point of @p body; and whether the
/// section is one to split: it draws faces with none as well, and is no
/// cloth's.
struct RegionFaces {
    std::vector<std::vector<u32>> inside;
    std::vector<u8> splits;
};

RegionFaces RegionFacesOf(const wem::Mesh& mesh, u32 body) {
    RegionFaces out;
    out.inside.resize(mesh.sections.size());
    out.splits.assign(mesh.sections.size(), 0);
    std::vector<u32> outside(mesh.sections.size(), 0);
    const std::span<const u32> bodyOf = mesh.attributes.get<u32>(geom::names::kSoftBody, geom::Domain::Vertex);
    const std::span<const u32> sectionOf = mesh.faceSections();
    const geom::FaceSet& faces = mesh.faceSet();
    usize corner = 0;
    for (u32 f = 0; f < faces.faceCount(); ++f) {
        const u32 valence = faces.faceValence[f];
        const u32 section = f < sectionOf.size() ? sectionOf[f] : 0;
        bool held = false;
        for (u32 k = 0; k < valence; ++k) {
            const u32 v = faces.cornerVertex[corner + k];
            held = held || (v < bodyOf.size() && bodyOf[v] == body);
        }
        corner += valence;
        if (section >= out.inside.size())
            continue;
        if (held)
            out.inside[section].push_back(f);
        else
            ++outside[section];
    }
    for (usize s = 0; s < out.splits.size(); ++s)
        out.splits[s] = !out.inside[s].empty() && outside[s] != 0 &&
                        !wem::hasFlag(mesh.sections[s].flags, wem::SectionFlags::ClothInfluenced) &&
                        !wem::hasFlag(mesh.sections[s].flags, wem::SectionFlags::ClothSimulated);
    return out;
}

} // namespace

u32 SoftSplitSections(const wem::Document& document, u32 model, u32 body) {
    if (model >= document.models.size() || document.models[model].physics.softBody(body) == nullptr)
        return 0;
    const wem::Model& owner = document.models[model];
    u32 count = 0;
    for (const u32 m : owner.physics.softBody(body)->meshes)
        if (m < owner.meshes.size())
            for (const u8 splits : RegionFacesOf(owner.meshes[m], body).splits)
                count += splits;
    return count;
}

PhysicsEdit SplitSoftRegion(wem::Document& document, u32 model, u32 body, u32* made) {
    if (made)
        *made = 0;
    if (SoftSplitSections(document, model, body) == 0)
        return {};
    // The meshes' sections and face layers, and the channels and keys a
    // section's own take with them.
    PhysicsState before = CapturePhysics(document, model, false, true, true);
    wem::Model& owner = document.models[model];
    const std::vector<u32> meshes = BodyOf(owner, body)->meshes;
    const std::string name = BodyOf(owner, body)->name;
    u32 count = 0;
    for (const u32 m : meshes) {
        if (m >= owner.meshes.size())
            continue;
        wem::Mesh& mesh = owner.meshes[m];
        const RegionFaces faces = RegionFacesOf(mesh, body);
        const u32 countBefore = count;
        for (u32 s = 0; s < faces.splits.size(); ++s) {
            if (faces.splits[s] == 0)
                continue;
            const u32 bound = static_cast<u32>(mesh.sections.size());
            wem::MeshSection split = mesh.sections[s];
            split.name = (split.name.empty() ? name : split.name) + " (soft)";
            mesh.sections.push_back(std::move(split));
            const std::span<u32> sectionOf = mesh.faceSections();
            for (const u32 f : faces.inside[s])
                if (f < sectionOf.size())
                    sectionOf[f] = bound;
            wem::CloneSectionChannels(document, model, m, s, bound);
            ++count;
        }
        // A mesh no section of which was split is left as it is.
        if (count != countBefore)
            mesh.recomputeBounds();
    }
    if (made)
        *made = count;
    return FinishPhysics(document, model, std::move(before));
}

PhysicsEdit FoldSoftWeights(wem::Document& document, u32 model, wem::ProfileId profile, u32 body, f32 under,
                            wem::SoftFoldPlan* plan, u32* unbaked) {
    if (unbaked)
        *unbaked = 0;
    if (model >= document.models.size() || BodyOf(document.models[model], body) == nullptr)
        return {};
    wem::Model& owner = document.models[model];
    const SoftTarget target = SoftTargetOf(profile);
    const wem::SoftFoldPlan planned = wem::PlanSoftFold(owner, SoftRegionOfBody(owner, body), under, target.cap);
    if (plan)
        *plan = planned;
    if (planned.changes.empty())
        return {};
    const bool keyed = KeysLumps(document, model, body);
    PhysicsState before = CapturePhysics(document, model, false, true, keyed);
    const std::vector<wem::SoftLump> lumpsBefore = BodyOf(owner, body)->lumps;
    wem::ApplySoftFold(owner, planned);
    // The bones the region rides may be fewer now: its lumps are made again.
    const std::vector<std::pair<u32, bool>> kept = SwingsOf(*BodyOf(owner, body));
    wem::MakeSoftLumps(owner, *BodyOf(owner, body), target.cap, target.equalShares);
    ApplySwings(owner, *BodyOf(owner, body), kept);
    // Numbered again, a clip baked with the body holds tracks of other lumps:
    // it goes back to its source, as a remake sends it (§11.4).
    if (keyed && !wem::SameReflected(lumpsBefore, BodyOf(owner, body)->lumps)) {
        const u32 undone = UnbakeSoftClips(document, model, body);
        if (unbaked)
            *unbaked = undone;
    }
    return FinishPhysics(document, model, std::move(before));
}

PhysicsState CaptureSoftStroke(const wem::Document& document, u32 model, u32 body) {
    PhysicsState state = CapturePhysics(document, model);
    if (model >= document.models.size())
        return state;
    const wem::SoftBody* record = document.models[model].physics.softBody(body);
    if (record == nullptr)
        return state;
    for (const u32 mesh : record->meshes)
        for (const char* layer : {geom::names::kSoftSoftness, geom::names::kSoftPainted, geom::names::kSoftBindLump,
                                  geom::names::kSoftBindWeight})
            KeepLayer(state, document, model, mesh, layer);
    return state;
}

u32 PaintSoftness(wem::Model& model, u32 body, u32 mesh, std::span<const u32> vertices,
                  std::span<const f32> strengths, SoftBrushMode mode, f32 value) {
    if (mesh >= model.meshes.size() || model.physics.softBody(body) == nullptr)
        return 0;
    // A mesh no body holds a point of has no layer to paint, and a stroke
    // makes none: its journal keeps the body's own meshes' layers.
    if (model.meshes[mesh].attributes.get<u32>(geom::names::kSoftBody, geom::Domain::Vertex).empty())
        return 0;
    SoftLayers layers(model.meshes[mesh]);
    // Smooth pulls each point toward the middle of what the dab covers.
    f32 mean = 0.0f;
    u32 covered = 0;
    for (const u32 v : vertices)
        if (v < layers.body.size() && layers.body[v] == body) {
            mean += layers.softness[v];
            ++covered;
        }
    mean = covered != 0 ? mean / static_cast<f32>(covered) : 0.0f;
    u32 changed = 0;
    for (usize k = 0; k < vertices.size(); ++k) {
        const u32 v = vertices[k];
        if (v >= layers.body.size() || layers.body[v] != body)
            continue;
        const f32 strength = std::clamp(k < strengths.size() ? strengths[k] : 1.0f, 0.0f, 1.0f);
        const f32 was = layers.softness[v];
        f32 now = was;
        switch (mode) {
        case SoftBrushMode::Add:
            now = was + strength * value;
            break;
        case SoftBrushMode::Subtract:
            now = was - strength * value;
            break;
        case SoftBrushMode::Set:
            now = was + (value - was) * strength;
            break;
        case SoftBrushMode::Smooth:
            now = was + (mean - was) * strength;
            break;
        }
        now = std::clamp(now, 0.0f, 1.0f);
        if (now != was || layers.painted[v] == 0) {
            layers.softness[v] = now;
            layers.painted[v] = 1;
            ++changed;
        }
    }
    return changed;
}

PhysicsEdit FinishSoftStroke(wem::Document& document, u32 model, wem::ProfileId profile, u32 body,
                             PhysicsState before, u32* unbaked) {
    if (unbaked)
        *unbaked = 0;
    if (model >= document.models.size() || BodyOf(document.models[model], body) == nullptr)
        return {};
    wem::Model& owner = document.models[model];
    wem::SoftBody& record = *BodyOf(owner, body);
    const SoftTarget target = SoftTargetOf(profile);
    const std::vector<std::pair<u32, bool>> kept = SwingsOf(record);
    // A bone a point was painted down on becomes a copy, and one painted up
    // again a bone used as it is. A clip baked with the body holds keys of
    // the one or tracks of the other: it goes back to its source, and the
    // stroke, which wrote no clip, takes them into its entry here.
    if (wem::SettleSoftLumps(owner, record, target.cap, target.equalShares)) {
        ApplySwings(owner, record, kept);
        if (KeysLumps(document, model, body)) {
            before.keepsClips = true;
            for (u32 c = 0; c < document.clips.size(); ++c)
                if (document.clips[c].model == model)
                    before.clips.emplace_back(c, document.clips[c]);
            const u32 undone = UnbakeSoftClips(document, model, body);
            if (unbaked)
                *unbaked = undone;
        }
    }
    return FinishPhysics(document, model, std::move(before));
}

} // namespace whiteout::flakes::edit

namespace whiteout::flakes::edit {

bool SoftActsIn(const wem::Document& document, u32 model, u32 clip) {
    return clip < document.clips.size() && document.clips[clip].model == model && wem::SoftActsIn(document, clip);
}

SoftBakeState SoftBakeStateOf(const wem::Document& document, u32 model, u32 clip) {
    if (model >= document.models.size() || clip >= document.clips.size() || document.clips[clip].model != model)
        return SoftBakeState::None;
    const wem::Clip& target = document.clips[clip];
    const bool baked = target.physics.has_value() && target.physics->baked.has_value();
    const bool acts = SoftActsIn(document, model, clip);
    if (!baked)
        return acts ? SoftBakeState::Unbaked : SoftBakeState::None;
    // A bake that carried no soft body and has none to carry is the bodies' and
    // the cloths' own business.
    if (!acts && target.physics->baked->softIds.empty())
        return SoftBakeState::None;
    return wem::BakeInDate(document, clip) ? SoftBakeState::Baked : SoftBakeState::OutOfDate;
}

std::vector<u32> SoftClipsToBake(const wem::Document& document, u32 model) {
    std::vector<u32> clips;
    for (const u32 clip : SoftClips(document, model)) {
        const SoftBakeState state = SoftBakeStateOf(document, model, clip);
        if (state == SoftBakeState::Unbaked || state == SoftBakeState::OutOfDate)
            clips.push_back(clip);
    }
    return wem::BakeOrder(document, std::move(clips));
}

std::vector<u32> SoftBonesKeyedInPlace(const wem::Document& document, u32 model, u32 body) {
    std::vector<u32> bones;
    const wem::SoftBody* record = model < document.models.size() ? document.models[model].physics.softBody(body) : nullptr;
    if (record == nullptr || record->effects.empty())
        return bones;
    for (const wem::SoftLump& lump : record->lumps)
        if (lump.kind == wem::SoftLumpKind::Bone && lump.node < document.models[model].nodes.size() &&
            !SoftIsStrandBone(*record, lump.node))
            bones.push_back(lump.node);
    // And the bones a chain used as it is holds in place below its own (§6.5).
    for (const u32 held : wem::SoftBonesHeldBelow(document.models[model], body))
        bones.push_back(held);
    std::sort(bones.begin(), bones.end());
    return bones;
}

const char* SoftEffectKey(wem::SoftEffectKind kind) {
    static constexpr const char* kKeys[] = {"soft.kind.inflate", "soft.kind.bulge",  "soft.kind.jiggle",
                                            "soft.kind.wobble",  "soft.kind.blobify", "soft.kind.drip",
                                            "soft.kind.squash",  "soft.kind.melt",    "soft.kind.ripple"};
    return kind < wem::SoftEffectKind::Count ? kKeys[static_cast<usize>(kind)] : "soft.kind.inflate";
}

const char* SoftEffectName(wem::SoftEffectKind kind) {
    static constexpr const char* kNames[] = {"Inflate", "Bulge", "Jiggle",           "Wobble", "Blobify",
                                             "Drip",    "Squash & stretch", "Melt", "Ripple"};
    return kind < wem::SoftEffectKind::Count ? kNames[static_cast<usize>(kind)] : "";
}

namespace {

/// @p base, or @p base numbered: a second effect of a name is.
std::string FreeEffectName(const wem::SoftBody& body, const std::string& base) {
    const auto taken = [&](const std::string& tried) {
        return std::any_of(body.effects.begin(), body.effects.end(),
                           [&](const wem::SoftEffect& other) { return other.name == tried; });
    };
    std::string name = base;
    for (u32 n = 2; taken(name); ++n)
        name = base + " " + std::to_string(n);
    return name;
}

u32 AddDripTo(wem::Document& document, u32 model, wem::ProfileId profile, u32 body, const wem::SoftEffect* from,
              SoftDripReport& done);
u32 ClaimAgain(wem::Document& document, u32 model, u32 body);

} // namespace

PhysicsEdit AddSoftEffect(wem::Document& document, u32 model, u32 body, wem::SoftEffectKind kind, u32* made,
                          const std::string& name, u32* unbaked) {
    if (unbaked)
        *unbaked = 0;
    if (model >= document.models.size() || document.models[model].physics.softBody(body) == nullptr ||
        kind >= wem::SoftEffectKind::Count)
        return {};
    // A Drip adds bones and a mesh, which a physics entry does not hold.
    if (kind == wem::SoftEffectKind::Drip)
        return {};
    // One model for the body (§8.3): a second Jiggle would be a second.
    if (kind == wem::SoftEffectKind::Jiggle && SoftJiggleOf(*document.models[model].physics.softBody(body)) != nullptr)
        return {};
    wem::SoftEffect effect = wem::DefaultSoftEffect(kind);
    // A body that jiggles does so wherever it is not told otherwise.
    if (kind == wem::SoftEffectKind::Jiggle)
        effect.everywhere = true;
    // A swell is said in the terms the body's lumps can carry (§8.1): along
    // the surface where lumps are spread over it, along the bones where the
    // lumps are its bones.
    const std::vector<wem::SoftLump>& lumps = document.models[model].physics.softBody(body)->lumps;
    const bool spread = std::any_of(lumps.begin(), lumps.end(), [](const wem::SoftLump& lump) {
        return lump.kind == wem::SoftLumpKind::Surface && lump.effect == 0 && lump.rider == 0;
    });
    if (effect.inflate)
        effect.inflate->along = spread ? wem::SoftAlong::Surface : wem::SoftAlong::Bones;
    if (effect.bulge)
        effect.bulge->along = spread ? wem::SoftAlong::Surface : wem::SoftAlong::Bones;
    if (effect.ripple) {
        effect.ripple->along = spread ? wem::SoftAlong::Surface : wem::SoftAlong::Bones;
        // And no shorter than its lumps can draw (§8.9): five to a wave, the
        // Problems row's own count. A body of few lumps starts a region long.
        const f32 waves = 1.0f / std::max(effect.ripple->wavelength, 0.5f);
        if (lumps.size() < static_cast<usize>(std::ceil(5.0f * std::max(waves, 1.0f))))
            effect.ripple->wavelength = 1.0f;
    }
    // One that acts from a place starts with one, so it is seen at once: its
    // handle in the view moves it. A place of no size takes the default
    // radius where it is read (§8.2).
    effect.place = SoftDefaultPlace(document, model, body, kind);
    // What a place claims of the lumps is in the meshes' lanes, and in the
    // tracks of a clip baked with the body (§6.2).
    const bool claims = wem::SoftEffectClaims(effect);
    PhysicsState before = CapturePhysics(document, model, false, claims, claims);
    wem::SoftBody& owner = *document.models[model].physics.softBody(body);
    effect.id = owner.nextEffect++;
    // Named for its kind; a second of a name is numbered.
    effect.name = FreeEffectName(owner, name.empty() ? std::string(SoftEffectName(kind)) : name);
    if (made)
        *made = effect.id;
    owner.effects.push_back(std::move(effect));
    if (claims) {
        const u32 undone = ClaimAgain(document, model, body);
        if (unbaked)
            *unbaked = undone;
    }
    return FinishPhysics(document, model, std::move(before));
}

SceneImageEdit SoftToBones(wem::Document& document, u32 model, wem::ProfileId profile, SoftBonesReport* report) {
    if (model >= document.models.size() || document.models[model].physics.soft.empty())
        return {};
    SceneImageEdit made;
    made.model = model;
    made.before = std::make_shared<const wem::Document>(document);
    SoftBonesReport done;
    done.bodies = static_cast<u32>(document.models[model].physics.soft.size());
    done.unbaked = static_cast<u32>(SoftClipsToBake(document, model).size());
    // A clip's bake record names the bodies it carried and holds a stamp of
    // what went in and what it wrote: which of them were in date is asked
    // before the bodies go.
    std::vector<std::pair<u32, std::pair<bool, bool>>> stamped;
    for (u32 c = 0; c < document.clips.size(); ++c)
        if (const wem::Clip& clip = document.clips[c]; clip.model == model && clip.physics && clip.physics->baked)
            stamped.push_back({c, {wem::BakeInDate(document, c), !wem::BakedKeysEdited(document, c)}});
    // What an export does to its copy, done to the document itself: the lumps
    // bones with their skin and their keys, then the records taken away.
    wem::Diagnostics diagnostics;
    const wem::SoftExpansion expansion = wem::ExpandSoftToBones(document, profile, diagnostics);
    wem::DropSoftForProfile(document, profile, diagnostics);
    // The records as they stand without the bodies: no line of a body that is
    // gone, and a clip that was in date still is. Its Unbake gives its bones
    // their hand keys back; the made bones' keys are the document's own now.
    for (const auto& [c, was] : stamped) {
        wem::PhysicsBake& record = *document.clips[c].physics->baked;
        record.softIds.clear();
        record.softLumps.clear();
        record.softKeys.clear();
        record.softWithin.clear();
        record.softFollows.clear();
        record.softPush.clear();
        record.softAtEnd.clear();
        record.softChannels.clear();
        const std::vector<wem::AnimChannel>& table = document.models[model].animChannels.channels;
        const auto gone = [&](u32 id) {
            return std::none_of(table.begin(), table.end(), [&](const wem::AnimChannel& each) { return each.id == id; });
        };
        std::erase_if(record.channels, gone);
        std::erase_if(record.appended, gone);
    }
    // Where the model is left with nothing a bake carries, a record left
    // holding nothing goes: no key to hand back, nothing it carried. Kept, its
    // stamp of the model would read every later edit as an animation out of
    // date, with nothing a bake again could bake. The clip's settings go with
    // it where they say nothing: a bake made them to hold its record, or a
    // span placed in the clip did and no one has set them since.
    const wem::PhysicsSet& left = document.models[model].physics;
    const std::vector<u8> plain = wem::ReflectBytes(wem::ClipPhysics{});
    std::erase_if(stamped, [&](const auto& each) {
        wem::Clip& clip = document.clips[each.first];
        const wem::PhysicsBake& record = *clip.physics->baked;
        const auto empty = [](const std::vector<wem::SubTrackContainer>& containers) {
            return std::all_of(containers.begin(), containers.end(),
                               [](const wem::SubTrackContainer& container) { return container.subTracks.empty(); });
        };
        if (!left.bodies.empty() || !left.cloths.empty() || !empty(record.source) || !empty(record.softSource) ||
            !record.channels.empty() || !record.appended.empty() || !record.clothIds.empty())
            return false;
        const bool made = record.madeSettings;
        clip.physics->baked.reset();
        if (made || wem::ReflectBytes(*clip.physics) == plain)
            clip.physics.reset();
        return true;
    });
    // Stamped once every record is as it will stand, and in the bake's own
    // order: a clip played once reads the record of the clip it goes to.
    std::vector<u32> order;
    for (const auto& each : stamped)
        order.push_back(each.first);
    for (const u32 c : wem::BakeOrder(document, order)) {
        const auto at = std::find_if(stamped.begin(), stamped.end(), [c](const auto& each) { return each.first == c; });
        if (at == stamped.end())
            continue;
        wem::PhysicsBake& record = *document.clips[c].physics->baked;
        if (at->second.second)
            wem::StampBakeWritten(document, c);
        if (at->second.first)
            record.inputs = wem::BakeInputs(document, c);
    }
    done.bones = expansion.bones;
    done.keys = expansion.keys;
    made.after = std::make_shared<const wem::Document>(document);
    made.addsNodes = expansion.bones > 0;
    if (report)
        *report = done;
    return made;
}

const char* SoftQuickStartKey(SoftQuickStart start) {
    static constexpr const char* kKeys[] = {"soft.quick.jelly_belly",     "soft.quick.slime",
                                            "soft.quick.balloon",         "soft.quick.cartoon_bounce",
                                            "soft.quick.melt_away",       "soft.quick.heartbeat",
                                            "soft.quick.water_elemental", "soft.quick.slime_on_skeleton"};
    return start < SoftQuickStart::Count ? kKeys[static_cast<usize>(start)] : kKeys[0];
}

const char* SoftQuickStartName(SoftQuickStart start) {
    static constexpr const char* kNames[] = {"jelly_belly", "slime",     "balloon",         "cartoon_bounce",
                                             "melt_away",   "heartbeat", "water_elemental", "slime_on_skeleton"};
    return start < SoftQuickStart::Count ? kNames[static_cast<usize>(start)] : kNames[0];
}

SceneImageEdit SoftQuickStartEdit(wem::Document& document, u32 model, wem::ProfileId profile, u32 body,
                                  SoftQuickStart start, SoftQuickReport* report) {
    if (model >= document.models.size() || document.models[model].physics.softBody(body) == nullptr ||
        start >= SoftQuickStart::Count)
        return {};
    SceneImageEdit made;
    made.model = model;
    made.before = std::make_shared<const wem::Document>(document);
    SoftQuickReport done;
    std::vector<u32> placedIn;
    const auto owner = [&]() -> wem::SoftBody& { return *document.models[model].physics.softBody(body); };
    // The model's clips whose name begins with @p word, whatever its case.
    const auto named = [&](const char* word) {
        std::vector<u32> clips;
        const std::string_view want(word);
        for (const u32 clip : SoftClips(document, model)) {
            const std::string& name = document.clips[clip].name;
            bool begins = name.size() >= want.size();
            for (usize i = 0; begins && i < want.size(); ++i)
                begins = std::tolower(static_cast<unsigned char>(name[i])) == want[i];
            if (begins)
                clips.push_back(clip);
        }
        return clips;
    };
    // An effect of @p kind, or the body's Jiggle where it has one.
    const auto add = [&](wem::SoftEffectKind kind) -> wem::SoftEffect* {
        if (kind == wem::SoftEffectKind::Jiggle && SoftJiggleOf(owner()) != nullptr) {
            ++done.effects;
            return owner().effect(SoftJiggleOf(owner())->id);
        }
        u32 id = 0;
        if (AddSoftEffect(document, model, body, kind, &id).empty())
            return nullptr;
        ++done.effects;
        return owner().effect(id);
    };
    const auto jiggle = [&](wem::SoftJigglePreset preset) {
        if (wem::SoftEffect* effect = add(wem::SoftEffectKind::Jiggle)) {
            const wem::SoftJiggle from = wem::SoftJigglePresetOf(preset);
            effect->jiggle->preset = preset;
            effect->jiggle->looseness = from.looseness;
            effect->jiggle->bounce = from.bounce;
            effect->jiggle->weight = from.weight;
            effect->jiggle->holdShape = from.holdShape;
            effect->jiggle->keepVolume = from.keepVolume;
            return effect;
        }
        return static_cast<wem::SoftEffect*>(nullptr);
    };
    // A Drip of @p preset, where the body has none: its strands with it.
    SoftDripReport dripped;
    const auto drip = [&](wem::SoftDripPreset preset) -> wem::SoftEffect* {
        wem::SoftEffect from = wem::DefaultSoftEffect(wem::SoftEffectKind::Drip);
        *from.drip = wem::SoftDripPresetOf(preset, *from.drip);
        const u32 id = AddDripTo(document, model, profile, body, &from, dripped);
        if (id == 0)
            return nullptr;
        ++done.effects;
        return owner().effect(id);
    };
    // The whole of each clip, for effect @p id.
    const auto place = [&](u32 id, const std::vector<u32>& clips) {
        for (const u32 clip : clips) {
            const wem::SoftSpan whole{0.0f, document.clips[clip].duration, 0.0f, 0.0f};
            wem::SetSoftSpans(document, model, clip, body, id, {&whole, 1});
            // A clip an effect is placed in is set up for the bake.
            wem::SetUpClip(document.clips[clip]);
            if (std::find(placedIn.begin(), placedIn.end(), clip) == placedIn.end())
                placedIn.push_back(clip);
        }
    };
    const auto first = [](std::vector<u32> clips) {
        clips.resize(std::min<usize>(clips.size(), 1));
        return clips;
    };
    std::vector<u32> stands = named("stand");

    switch (start) {
    case SoftQuickStart::JellyBelly:
        // Fat swings little: half as much again, so a belly is seen to.
        if (wem::SoftEffect* belly = jiggle(wem::SoftJigglePreset::Fat))
            belly->amount = 1.5f;
        break;
    case SoftQuickStart::SlimeOnSkeleton: {
        // A copy for each bone the skeleton rides too, and lumps on the surface.
        wem::SoftBody settings = owner();
        settings.copyAll = true;
        settings.detail = std::max<u32>(settings.detail, 16);
        u32 undone = 0;
        RemakeSoft(document, model, profile, settings, nullptr, &undone);
        done.unbaked += undone;
        stands = named("stand");
        [[fallthrough]];
    }
    case SoftQuickStart::Slime:
        jiggle(wem::SoftJigglePreset::Slime);
        if (wem::SoftEffect* wobble = add(wem::SoftEffectKind::Wobble)) {
            wobble->wobble->pattern = wem::SoftWobblePattern::Jelly;
            wobble->everywhere = true;
        }
        // It hangs in the Stands; with none, wherever nothing places it.
        if (wem::SoftEffect* strands = drip(wem::SoftDripPreset::Slime)) {
            strands->everywhere = stands.empty();
            place(strands->id, stands);
        }
        break;
    case SoftQuickStart::Balloon: {
        jiggle(wem::SoftJigglePreset::Rubber);
        std::vector<u32> over = first(named("spell"));
        if (over.empty())
            over = first(named("birth"));
        if (wem::SoftEffect* inflate = add(wem::SoftEffectKind::Inflate)) {
            // With neither, it is on wherever nothing places it.
            inflate->everywhere = over.empty();
            place(inflate->id, over);
        }
        break;
    }
    case SoftQuickStart::CartoonBounce: {
        std::vector<u32> moving = named("walk");
        const std::vector<u32> attacks = named("attack");
        moving.insert(moving.end(), attacks.begin(), attacks.end());
        if (wem::SoftEffect* squash = add(wem::SoftEffectKind::SquashStretch)) {
            squash->squash->mode = wem::SoftSquashMode::Auto;
            place(squash->id, moving);
        }
        if (wem::SoftEffect* swing = jiggle(wem::SoftJigglePreset::Jelly)) {
            swing->everywhere = moving.empty();
            place(swing->id, moving);
        }
        break;
    }
    case SoftQuickStart::MeltAway:
        if (wem::SoftEffect* melt = add(wem::SoftEffectKind::Melt)) {
            melt->melt->staysInDecay = true;
            place(melt->id, first(named("death")));
        }
        // It runs as it melts. With no Death there is nowhere for it to.
        if (const std::vector<u32> deaths = first(named("death")); !deaths.empty())
            if (wem::SoftEffect* strands = drip(wem::SoftDripPreset::Wax))
                place(strands->id, deaths);
        break;
    case SoftQuickStart::Heartbeat:
        if (wem::SoftEffect* inflate = add(wem::SoftEffectKind::Inflate)) {
            inflate->inflate->pulse = wem::SoftPulse::Heartbeat;
            inflate->inflate->rate = 1.2f;
            inflate->amount = 0.15f;
            inflate->everywhere = stands.empty();
            place(inflate->id, stands);
        }
        break;
    case SoftQuickStart::WaterElemental: {
        // Water that holds a creature's shape. The preset's own slosh is a
        // pool's: under a swing a second it leaves an arm that strikes behind
        // by all its *Limit*, and its weight lays a crest flat. Seen on the
        // creature (the plan's *The elemental, animated*): quicker, lighter,
        // and a fraction of the reach.
        if (wem::SoftEffect* slosh = jiggle(wem::SoftJigglePreset::Water)) {
            slosh->jiggle->preset = wem::SoftJigglePreset::Custom;
            slosh->jiggle->looseness = 2.2f;
            slosh->jiggle->bounce = 0.6f;
            slosh->jiggle->weight = 0.1f;
            slosh->jiggle->limit = 0.07f;
        }
        // It is never still (§23.4): a slow S through its column, in the Stands.
        // Not *Random*: a creature's slowest ways of swinging are its fins'
        // and its fingers', and the trunk barely stirs for them.
        if (wem::SoftEffect* wobble = add(wem::SoftEffectKind::Wobble)) {
            wobble->wobble->pattern = wem::SoftWobblePattern::Roll;
            wobble->wobble->speed = 0.5f;
            wobble->amount = 0.012f;
            wobble->everywhere = stands.empty();
            place(wobble->id, stands);
        }
        if (wem::SoftEffect* ripple = add(wem::SoftEffectKind::Ripple)) {
            ripple->ripple->plays = wem::SoftRipplePlays::Loops;
            ripple->ripple->along = wem::SoftAlong::Bones;
            // Rings that climb, three to the body: low enough that a waist
            // keeps its width.
            ripple->ripple->wavelength = 0.35f;
            ripple->ripple->speed = 0.7f;
            ripple->amount = 0.008f;
            // From the base.
            ripple->place = SoftDefaultPlace(document, model, body, wem::SoftEffectKind::Ripple);
            ripple->everywhere = stands.empty();
            place(ripple->id, stands);
        }
        if (wem::SoftEffect* melt = add(wem::SoftEffectKind::Melt))
            place(melt->id, first(named("death")));
        if (const std::vector<u32> births = first(named("birth")); !births.empty()) {
            if (wem::SoftEffect* rise = add(wem::SoftEffectKind::Melt)) {
                rise->melt->backward = true;
                rise->melt->staysInDecay = false;
                place(rise->id, births);
            }
        }
        break;
    }
    case SoftQuickStart::Count:
        break;
    }
    done.clips = static_cast<u32>(placedIn.size());
    done.unbaked += dripped.unbaked;
    if (report)
        *report = done;
    if (done.effects == 0) {
        document = *made.before;
        return {};
    }
    // Asked for again, it finds the body as it would leave it: no entry.
    if (wem::SameReflected(document, *made.before))
        return {};
    made.after = std::make_shared<const wem::Document>(document);
    made.addsNodes = dripped.bones != 0;
    made.addsMeshes = dripped.strands != 0;
    return made;
}

u32 SoftClipToShow(const wem::Document& document, u32 model, u32 body, u32 preferred) {
    const std::vector<u32> clips = SoftClips(document, model);
    if (clips.empty())
        return wem::kInvalidIndex;
    const wem::SoftBody* record = document.models[model].physics.softBody(body);
    const auto placed = [&](u32 clip) {
        return record != nullptr &&
               std::any_of(record->effects.begin(), record->effects.end(), [&](const wem::SoftEffect& effect) {
                   return !wem::SoftSpansOf(document, model, clip, body, effect.id).empty();
               });
    };
    const bool mine = std::find(clips.begin(), clips.end(), preferred) != clips.end();
    if (mine && placed(preferred))
        return preferred;
    for (const u32 clip : clips)
        if (placed(clip))
            return clip;
    if (mine)
        return preferred;
    for (const u32 clip : clips) {
        const std::string& name = document.clips[clip].name;
        const std::string_view stand("stand");
        bool begins = name.size() >= stand.size();
        for (usize i = 0; begins && i < stand.size(); ++i)
            begins = std::tolower(static_cast<unsigned char>(name[i])) == stand[i];
        if (begins)
            return clip;
    }
    return clips.front();
}

wem::SoftPlace SoftDefaultPlace(const wem::Document& document, u32 model, u32 body, wem::SoftEffectKind kind) {
    wem::SoftPlace place;
    const wem::SoftBody* record = model < document.models.size() ? document.models[model].physics.softBody(body) : nullptr;
    if (record == nullptr || (kind != wem::SoftEffectKind::Bulge && kind != wem::SoftEffectKind::Ripple))
        return place;
    const wem::Model& owner = document.models[model];
    // The body's own whole faces at the bind: where each is, which way it
    // looks, and how large it is. Not a Drip's strands.
    struct Face {
        u32 mesh = 0, face = 0;
        Vector3f at{0, 0, 0};
        Vector3f out{0, 0, 0}; ///< Its normal, as long as twice its area.
    };
    std::vector<Face> found;
    Vector3f weighed{0, 0, 0};
    f32 area = 0.0f;
    for (const u32 m : record->meshes) {
        if (m >= owner.meshes.size() || m == record->drips)
            continue;
        const wem::Mesh& mesh = owner.meshes[m];
        const std::span<const u32> bodyOf = mesh.attributes.get<u32>(geom::names::kSoftBody, geom::Domain::Vertex);
        const std::span<const Vector3f> positions =
            mesh.attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
        const geom::FaceSet& faces = mesh.faceSet();
        usize corner = 0;
        for (u32 face = 0; face < faces.faceCount(); corner += faces.faceValence[face], ++face) {
            const u32 valence = faces.faceValence[face];
            Vector3f sum{0, 0, 0}, out{0, 0, 0};
            bool whole = valence >= 3;
            for (u32 k = 0; whole && k < valence; ++k) {
                const u32 vertex = faces.cornerVertex[corner + k];
                const u32 next = faces.cornerVertex[corner + (k + 1) % valence];
                whole = vertex < bodyOf.size() && bodyOf[vertex] == body && vertex < positions.size() &&
                        next < positions.size();
                if (whole) {
                    sum = sum + positions[vertex];
                    out = out + cross(positions[vertex], positions[next]);
                }
            }
            if (!whole)
                continue;
            const Vector3f at = sum * (1.0f / static_cast<f32>(valence));
            found.push_back({m, face, at, out});
            weighed = weighed + at * out.length();
            area += out.length();
        }
    }
    // A Ripple runs up from the base. A Bulge sits where the body is thickest
    // to the eye: the face that looks forward (a model looks along +x)
    // nearest the middle of its surface, which is the front of its trunk.
    const Vector3f middle = area > 0.0f ? weighed * (1.0f / area) : Vector3f{0, 0, 0};
    const auto pick = [&](bool forward) {
        f32 best = -std::numeric_limits<f32>::max();
        for (const Face& face : found) {
            if (forward && !(face.out.x > 0.5f * face.out.length()))
                continue;
            const f32 score = kind == wem::SoftEffectKind::Ripple ? -face.at.z : -(face.at - middle).length();
            if (score > best) {
                best = score;
                place.mesh = face.mesh;
                place.face = face.face;
                place.weights = Vector3f{0.34f, 0.33f, 0.33f};
            }
        }
    };
    pick(kind == wem::SoftEffectKind::Bulge);
    // No face looks forward: the nearest of any.
    if (place.mesh == wem::kInvalidIndex)
        pick(false);
    return place;
}

namespace {

/// The point of triangle @p a @p b @p c nearest @p p, and its weights there.
Vector3f NearestOnTriangle(const Vector3f& p, const Vector3f& a, const Vector3f& b, const Vector3f& c,
                           Vector3f& weights) {
    const Vector3f ab = b - a, ac = c - a, ap = p - a;
    const f32 d1 = ab.dot(ap), d2 = ac.dot(ap);
    weights = Vector3f{1, 0, 0};
    if (d1 <= 0.0f && d2 <= 0.0f)
        return a;
    const Vector3f bp = p - b;
    const f32 d3 = ab.dot(bp), d4 = ac.dot(bp);
    if (d3 >= 0.0f && d4 <= d3) {
        weights = Vector3f{0, 1, 0};
        return b;
    }
    if (d1 * d4 - d3 * d2 <= 0.0f && d1 >= 0.0f && d3 <= 0.0f && d1 - d3 > 0.0f) {
        const f32 v = d1 / (d1 - d3);
        weights = Vector3f{1.0f - v, v, 0};
        return a + ab * v;
    }
    const Vector3f cp = p - c;
    const f32 d5 = ab.dot(cp), d6 = ac.dot(cp);
    if (d6 >= 0.0f && d5 <= d6) {
        weights = Vector3f{0, 0, 1};
        return c;
    }
    if (d5 * d2 - d1 * d6 <= 0.0f && d2 >= 0.0f && d6 <= 0.0f && d2 - d6 > 0.0f) {
        const f32 w = d2 / (d2 - d6);
        weights = Vector3f{1.0f - w, 0, w};
        return a + ac * w;
    }
    if (d3 * d6 - d5 * d4 <= 0.0f && d4 - d3 >= 0.0f && d5 - d6 >= 0.0f && (d4 - d3) + (d5 - d6) > 0.0f) {
        const f32 w = (d4 - d3) / ((d4 - d3) + (d5 - d6));
        weights = Vector3f{0, 1.0f - w, w};
        return b + (c - b) * w;
    }
    const f32 va = d3 * d6 - d5 * d4, vb = d5 * d2 - d1 * d6, vc = d1 * d4 - d3 * d2;
    const f32 sum = va + vb + vc;
    if (!(std::abs(sum) > 0.0f))
        return a; // no area: its first corner
    const f32 v = vb / sum, w = vc / sum;
    weights = Vector3f{1.0f - v - w, v, w};
    return a + ab * v + ac * w;
}

} // namespace

wem::SoftPlace SoftPlaceNear(const wem::Document& document, u32 model, u32 body, const Vector3f& point) {
    wem::SoftPlace place;
    const wem::SoftBody* record = model < document.models.size() ? document.models[model].physics.softBody(body) : nullptr;
    if (record == nullptr)
        return place;
    const wem::Model& owner = document.models[model];
    f32 nearest = std::numeric_limits<f32>::max();
    for (const u32 m : record->meshes) {
        if (m >= owner.meshes.size() || m == record->drips)
            continue;
        const wem::Mesh& mesh = owner.meshes[m];
        const std::span<const u32> bodyOf = mesh.attributes.get<u32>(geom::names::kSoftBody, geom::Domain::Vertex);
        const std::span<const Vector3f> positions =
            mesh.attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
        const geom::FaceSet& faces = mesh.faceSet();
        usize corner = 0;
        for (u32 face = 0; face < faces.faceCount(); corner += faces.faceValence[face], ++face) {
            const u32 valence = faces.faceValence[face];
            bool whole = valence >= 3;
            for (u32 k = 0; whole && k < valence; ++k) {
                const u32 vertex = faces.cornerVertex[corner + k];
                whole = vertex < bodyOf.size() && bodyOf[vertex] == body && vertex < positions.size();
            }
            if (!whole)
                continue;
            // A place is said on its face's first triangle.
            Vector3f weights;
            const Vector3f on = NearestOnTriangle(point, positions[faces.cornerVertex[corner]],
                                                  positions[faces.cornerVertex[corner + 1]],
                                                  positions[faces.cornerVertex[corner + 2]], weights);
            const f32 away = (on - point).length();
            if (away < nearest) {
                nearest = away;
                place.mesh = m;
                place.face = face;
                place.weights = weights;
            }
        }
    }
    return place;
}

std::vector<SoftLinkPlan> PlanSoftLinks(const wem::Document& document, u32 model, u32 body) {
    std::vector<SoftLinkPlan> out;
    if (model >= document.models.size())
        return out;
    const wem::Model& owner = document.models[model];
    const wem::SoftBody* record = owner.physics.softBody(body);
    if (record == nullptr)
        return out;
    const std::vector<wem::Node>& nodes = owner.nodes.nodes;
    const u32 count = static_cast<u32>(nodes.size());
    std::vector<u32> rootOf(count);
    for (u32 n = 0; n < count; ++n) {
        u32 at = n;
        for (u32 guard = 0; nodes[at].parent < count && guard < count; ++guard)
            at = nodes[at].parent;
        rootOf[n] = at;
    }
    const u32 cap = std::max<u32>(1, record->influences);
    const std::vector<wem::SoftMeshPoints> region = SoftRegionOfBody(owner, body);
    const wem::SoftCount counted = wem::CountSoftRegion(owner, region, cap);
    // The trunk: the tree that carries the most of the body.
    std::vector<f32> carried(count, 0.0f);
    for (const wem::SoftBoneCount& bone : counted.bones)
        if (bone.node < count)
            carried[rootOf[bone.node]] += bone.share;
    u32 trunk = wem::kInvalidNode;
    for (u32 n = 0; n < count; ++n)
        if (carried[n] > 0.0f && (trunk == wem::kInvalidNode || carried[n] > carried[trunk]))
            trunk = n;
    // What reaches the trunk: its own tree, and a tree whose root is linked.
    std::vector<u8> reaches(count, 0);
    if (trunk < count)
        reaches[trunk] = 1;
    for (const wem::PoseStage& stage : owner.poseStages)
        if (stage.kind == wem::StageKind::Link && !stage.driven.empty() && stage.driven[0] < count)
            reaches[stage.driven[0]] = 1;
    for (const wem::SoftBoneCount& bone : counted.bones)
        if (bone.node < count && bone.parentless && reaches[bone.node] == 0) {
            SoftLinkPlan plan;
            plan.bone = bone.node;
            out.push_back(plan);
        }
    std::sort(out.begin(), out.end(), [](const SoftLinkPlan& a, const SoftLinkPlan& b) { return a.bone < b.bone; });
    if (out.empty())
        return out;

    // The skin each of them shares with every other bone: what a point gives
    // both, summed over the body's points.
    std::vector<u32> placeOf(count, wem::kInvalidIndex);
    for (u32 i = 0; i < out.size(); ++i)
        placeOf[out[i].bone] = i;
    std::vector<std::vector<f32>> shared(out.size(), std::vector<f32>(count, 0.0f));
    wem::SoftSkinSource skin(owner, cap);
    u32 points = 0;
    for (const wem::SoftMeshPoints& part : region)
        for (const u32 v : part.vertices) {
            ++points;
            const std::span<const geom::Influence> influences = skin.of(part.mesh, v);
            for (const geom::Influence& a : influences) {
                if (a.bone >= count || placeOf[a.bone] == wem::kInvalidIndex)
                    continue;
                for (const geom::Influence& b : influences)
                    if (b.bone != a.bone && b.bone < count)
                        shared[placeOf[a.bone]][b.bone] += std::min(a.weight, b.weight);
            }
        }
    // From the trunk outward: the pair that shares the most skin, of a bone not
    // yet linked and one that reaches the trunk, until none shares any.
    std::vector<u8> planned(out.size(), 0);
    for (;;) {
        u32 best = wem::kInvalidIndex, to = wem::kInvalidNode;
        f32 most = 0.0f;
        for (u32 i = 0; i < out.size(); ++i) {
            if (planned[i] != 0)
                continue;
            for (u32 b = 0; b < count; ++b)
                if (shared[i][b] > most && reaches[rootOf[b]] != 0) {
                    most = shared[i][b];
                    best = i;
                    to = b;
                }
        }
        if (best == wem::kInvalidIndex)
            break;
        planned[best] = 1;
        out[best].to = to;
        out[best].shared = points > 0 ? most / static_cast<f32>(points) : 0.0f;
        reaches[out[best].bone] = 1;
    }
    return out;
}

StageEdit LinkSoftParentless(wem::Document& document, u32 model, u32 body, const char* name, u32* made) {
    if (made)
        *made = 0;
    const std::vector<SoftLinkPlan> plan = PlanSoftLinks(document, model, body);
    if (plan.empty())
        return {};
    StageState before = CaptureStages(document, model, false);
    u32 linked = 0;
    for (const SoftLinkPlan& link : plan)
        if (link.to != wem::kInvalidNode &&
            !AddStage(document, model, wem::StageKind::Link, {link.bone}, {link.to}, name).empty())
            ++linked;
    if (made)
        *made = linked;
    return FinishStages(document, model, std::move(before));
}

const wem::SoftEffect* SoftJiggleOf(const wem::SoftBody& body) {
    for (const wem::SoftEffect& effect : body.effects)
        if (effect.kind == wem::SoftEffectKind::Jiggle && effect.jiggle)
            return &effect;
    return nullptr;
}

namespace {

/// Whether a Jiggle's kicks' lists are of one length: what makes them kicks.
bool KicksWhole(const wem::SoftJiggle& jiggle) {
    const usize count = jiggle.kickIds.size();
    return jiggle.kickMesh.size() == count && jiggle.kickFace.size() == count && jiggle.kickWeights.size() == count &&
           jiggle.kickDirection.size() == count && jiggle.kickStrength.size() == count;
}

/// The body's Jiggle's settings to write, or null: with its kicks' lists whole.
wem::SoftJiggle* KicksIn(wem::Document& document, u32 model, u32 body) {
    wem::SoftBody* owner = model < document.models.size() ? document.models[model].physics.softBody(body) : nullptr;
    if (owner == nullptr)
        return nullptr;
    for (wem::SoftEffect& effect : owner->effects)
        if (effect.kind == wem::SoftEffectKind::Jiggle && effect.jiggle && KicksWhole(*effect.jiggle))
            return &*effect.jiggle;
    return nullptr;
}

} // namespace

std::vector<SoftKick> SoftKicksOf(const wem::SoftBody& body) {
    std::vector<SoftKick> out;
    const wem::SoftEffect* jiggle = SoftJiggleOf(body);
    if (jiggle == nullptr || !KicksWhole(*jiggle->jiggle))
        return out;
    const wem::SoftJiggle& held = *jiggle->jiggle;
    for (usize k = 0; k < held.kickIds.size(); ++k) {
        SoftKick kick;
        kick.id = held.kickIds[k];
        kick.place.mesh = held.kickMesh[k];
        kick.place.face = held.kickFace[k];
        kick.place.weights = held.kickWeights[k];
        kick.direction = held.kickDirection[k];
        kick.strength = held.kickStrength[k];
        out.push_back(kick);
    }
    return out;
}

bool SoftIsKick(const wem::SoftBody& body, u32 id) {
    const wem::SoftEffect* jiggle = SoftJiggleOf(body);
    return id != 0 && jiggle != nullptr &&
           std::find(jiggle->jiggle->kickIds.begin(), jiggle->jiggle->kickIds.end(), id) != jiggle->jiggle->kickIds.end();
}

PhysicsEdit AddSoftKick(wem::Document& document, u32 model, u32 body, const SoftKick& kick, u32* made) {
    if (KicksIn(document, model, body) == nullptr)
        return {};
    const wem::SoftPlace place = kick.place.mesh != wem::kInvalidIndex
                                     ? kick.place
                                     : SoftDefaultPlace(document, model, body, wem::SoftEffectKind::Bulge);
    PhysicsState before = CapturePhysics(document, model);
    wem::SoftBody& owner = *document.models[model].physics.softBody(body);
    wem::SoftJiggle& jiggle = *KicksIn(document, model, body);
    const u32 id = owner.nextEffect++;
    jiggle.kickIds.push_back(id);
    jiggle.kickMesh.push_back(place.mesh);
    jiggle.kickFace.push_back(place.face);
    jiggle.kickWeights.push_back(place.weights);
    jiggle.kickDirection.push_back(kick.direction);
    jiggle.kickStrength.push_back(kick.strength);
    if (made)
        *made = id;
    return FinishPhysics(document, model, std::move(before));
}

PhysicsEdit SetSoftKick(wem::Document& document, u32 model, u32 body, const SoftKick& kick) {
    wem::SoftJiggle* jiggle = KicksIn(document, model, body);
    if (jiggle == nullptr)
        return {};
    const usize at = static_cast<usize>(std::find(jiggle->kickIds.begin(), jiggle->kickIds.end(), kick.id) -
                                        jiggle->kickIds.begin());
    if (at >= jiggle->kickIds.size())
        return {};
    const auto same = [](const Vector3f& a, const Vector3f& b) { return a.x == b.x && a.y == b.y && a.z == b.z; };
    if (jiggle->kickMesh[at] == kick.place.mesh && jiggle->kickFace[at] == kick.place.face &&
        same(jiggle->kickWeights[at], kick.place.weights) && same(jiggle->kickDirection[at], kick.direction) &&
        jiggle->kickStrength[at] == kick.strength)
        return {};
    PhysicsState before = CapturePhysics(document, model);
    jiggle->kickMesh[at] = kick.place.mesh;
    jiggle->kickFace[at] = kick.place.face;
    jiggle->kickWeights[at] = kick.place.weights;
    jiggle->kickDirection[at] = kick.direction;
    jiggle->kickStrength[at] = kick.strength;
    return FinishPhysics(document, model, std::move(before));
}

PhysicsEdit RemoveSoftKick(wem::Document& document, u32 model, u32 body, u32 kick) {
    wem::SoftJiggle* jiggle = KicksIn(document, model, body);
    if (jiggle == nullptr || std::find(jiggle->kickIds.begin(), jiggle->kickIds.end(), kick) == jiggle->kickIds.end())
        return {};
    PhysicsState before = CapturePhysics(document, model, false, false, true);
    // Its marks, in every clip.
    if (const u32 channel = wem::SoftAmountChannel(document.models[model], body, kick); channel != wem::kInvalidIndex) {
        const u32 channels[] = {channel};
        wem::EraseChannels(document, model, channels);
    }
    jiggle = KicksIn(document, model, body);
    const auto at = std::find(jiggle->kickIds.begin(), jiggle->kickIds.end(), kick) - jiggle->kickIds.begin();
    jiggle->kickIds.erase(jiggle->kickIds.begin() + at);
    jiggle->kickMesh.erase(jiggle->kickMesh.begin() + at);
    jiggle->kickFace.erase(jiggle->kickFace.begin() + at);
    jiggle->kickWeights.erase(jiggle->kickWeights.begin() + at);
    jiggle->kickDirection.erase(jiggle->kickDirection.begin() + at);
    jiggle->kickStrength.erase(jiggle->kickStrength.begin() + at);
    return FinishPhysics(document, model, std::move(before));
}

std::vector<f32> SoftKickMarks(const wem::Document& document, u32 model, u32 clip, u32 body, u32 kick) {
    std::vector<f32> out;
    for (const wem::SoftSpan& span : wem::SoftSpansOf(document, model, clip, body, kick))
        out.push_back(span.start);
    return out;
}

AnimEdit SetSoftKickMarks(wem::Document& document, u32 model, u32 clip, u32 body, u32 kick,
                          std::span<const f32> seconds) {
    if (clip >= document.clips.size())
        return {};
    const f32 duration = document.clips[clip].duration;
    std::vector<f32> sorted(seconds.begin(), seconds.end());
    std::sort(sorted.begin(), sorted.end());
    std::vector<wem::SoftSpan> spans;
    for (const f32 at : sorted) {
        const f32 start = std::clamp(at, 0.0f, duration);
        // Two marks nearer than a mark's own span would read as one.
        if (!spans.empty() && start < spans.back().end + 0.01f)
            continue;
        spans.push_back(wem::SoftSpan{start, std::min(start + kSoftKickMarkSeconds, duration), 0.0f, 0.0f});
    }
    return SetSoftSpansIn(document, model, {clip}, body, kick, spans);
}

PhysicsEdit SetSoftColliders(wem::Document& document, u32 model, u32 body, std::vector<u32> colliders) {
    if (model >= document.models.size() || document.models[model].physics.softBody(body) == nullptr)
        return {};
    wem::Model& owner = document.models[model];
    std::vector<u32> wanted;
    for (const u32 id : colliders) {
        if (owner.physics.collider(id) == nullptr)
            return {};
        if (std::find(wanted.begin(), wanted.end(), id) == wanted.end())
            wanted.push_back(id);
    }
    if (owner.physics.softBody(body)->colliders == wanted)
        return {};
    PhysicsState before = CapturePhysics(document, model);
    owner.physics.softBody(body)->colliders = std::move(wanted);
    return FinishPhysics(document, model, std::move(before));
}

f32 SoftSwingReach(const wem::SoftEffect& jiggle, f32 over) {
    if (!jiggle.jiggle)
        return 0.0f;
    return std::clamp(over, 0.0f, 1.0f) * std::clamp(jiggle.jiggle->limit, 0.01f, 4.0f) *
           std::clamp(jiggle.amount, 0.0f, 4.0f);
}

void SoftSwingCount(const wem::SoftBody& body, u32& bones, u32& swinging) {
    bones = swinging = 0;
    for (const wem::SoftLump& lump : body.lumps) {
        if (lump.kind != wem::SoftLumpKind::Bone || SoftIsStrandBone(body, lump.node))
            continue;
        ++bones;
        swinging += lump.swings ? 1 : 0;
    }
}

PhysicsEdit SetSoftSwings(wem::Document& document, u32 model, u32 body, std::span<const u32> nodes, bool on) {
    if (model >= document.models.size() || document.models[model].physics.softBody(body) == nullptr)
        return {};
    const wem::SoftBody& record = *document.models[model].physics.softBody(body);
    const auto named = [&](const wem::SoftLump& lump) {
        return lump.kind == wem::SoftLumpKind::Bone && !SoftIsStrandBone(record, lump.node) &&
               std::find(nodes.begin(), nodes.end(), lump.node) != nodes.end();
    };
    const std::vector<wem::SoftLump>& lumps = record.lumps;
    if (std::none_of(lumps.begin(), lumps.end(), [&](const wem::SoftLump& lump) { return named(lump) && lump.swings != on; }))
        return {};
    PhysicsState before = CapturePhysics(document, model);
    for (wem::SoftLump& lump : document.models[model].physics.softBody(body)->lumps)
        if (named(lump))
            lump.swings = on;
    return FinishPhysics(document, model, std::move(before));
}

PhysicsEdit ResetSoftSwings(wem::Document& document, u32 model, u32 body) {
    if (model >= document.models.size() || document.models[model].physics.softBody(body) == nullptr)
        return {};
    wem::Model& owner = document.models[model];
    wem::SoftBody reset = *owner.physics.softBody(body);
    ApplySwings(owner, reset, {});
    const std::vector<wem::SoftLump>& lumps = owner.physics.softBody(body)->lumps;
    bool same = true;
    for (usize k = 0; k < lumps.size(); ++k)
        same = same && lumps[k].swings == reset.lumps[k].swings;
    if (same)
        return {};
    PhysicsState before = CapturePhysics(document, model);
    owner.physics.softBody(body)->lumps = std::move(reset.lumps);
    return FinishPhysics(document, model, std::move(before));
}

namespace {

u32 UnbakeFor(wem::Document& document, u32 model, u32 body);

/// What @p body's effects' places claim of its lumps made again (§6.2). Where
/// that changes a lump, a clip baked with the body goes back to its source,
/// and how many is returned. A bone the claimed lumps came to hang from is a
/// copy now, and one they left is used as it is again: *Swings* follows, a
/// bone that stayed one keeping its.
u32 ClaimAgain(wem::Document& document, u32 model, u32 body) {
    wem::Model& owner = document.models[model];
    wem::SoftBody& record = *BodyOf(owner, body);
    const std::vector<std::pair<u32, bool>> kept = SwingsOf(record);
    const auto kinds = [](const wem::SoftBody& of) {
        std::vector<u8> out;
        for (const wem::SoftLump& lump : of.lumps)
            if (lump.kind != wem::SoftLumpKind::Surface)
                out.push_back(static_cast<u8>(lump.kind));
        return out;
    };
    const std::vector<u8> before = kinds(record);
    if (!wem::ClaimSoftPlaces(owner, record))
        return 0;
    if (kinds(record) != before)
        ApplySwings(owner, record, kept);
    return UnbakeFor(document, model, body);
}

/// @p next with the strands @p was has: they are what is built, not a setting.
void KeepStrands(wem::SoftEffect& next, const wem::SoftEffect& was) {
    if (!next.drip || !was.drip)
        return;
    next.drip->strandNodes = was.drip->strandNodes;
    next.drip->strandAt = was.drip->strandAt;
    next.drip->strandWidth = was.drip->strandWidth;
    next.drip->dropNodes = was.drip->dropNodes;
}

} // namespace

PhysicsEdit SetSoftEffect(wem::Document& document, u32 model, u32 body, const wem::SoftEffect& value, u32* unbaked) {
    if (unbaked)
        *unbaked = 0;
    if (model >= document.models.size() || document.models[model].physics.softBody(body) == nullptr)
        return {};
    wem::SoftBody& owner = *document.models[model].physics.softBody(body);
    wem::SoftEffect* effect = owner.effect(value.id);
    if (effect == nullptr || effect->kind != value.kind || !value.settingsMatchKind())
        return {};
    // What its place claims of the body's lumps (§6.2) is made again when the
    // place changes: the lanes are in the meshes, and a clip baked with the
    // body holds tracks of the lumps as they were.
    const bool claims = wem::SoftClaimsDiffer(*effect, value);
    PhysicsState before = CapturePhysics(document, model, false, claims, claims);
    wem::SoftEffect next = value;
    KeepStrands(next, *effect);
    *effect = std::move(next);
    if (claims) {
        const u32 undone = ClaimAgain(document, model, body);
        if (unbaked)
            *unbaked = undone;
    }
    return FinishPhysics(document, model, std::move(before));
}

PhysicsEdit RemoveSoftEffect(wem::Document& document, u32 model, u32 body, u32 effect, u32* unbaked) {
    if (unbaked)
        *unbaked = 0;
    if (model >= document.models.size() || document.models[model].physics.softBody(body) == nullptr ||
        document.models[model].physics.softBody(body)->effect(effect) == nullptr)
        return {};
    // Its strands are bones and a mesh: `RemoveSoftDrip`.
    if (const wem::SoftEffect& going = *document.models[model].physics.softBody(body)->effect(effect);
        going.drip && !going.drip->strandNodes.empty())
        return {};
    // The lumps its place claimed go with it, and the lanes with them.
    const std::vector<wem::SoftLump>& held = document.models[model].physics.softBody(body)->lumps;
    const bool claimed =
        std::any_of(held.begin(), held.end(), [&](const wem::SoftLump& lump) { return lump.effect == effect; });
    PhysicsState before = CapturePhysics(document, model, false, claimed, true);
    // Its spans, in every clip; and a Jiggle's kicks' marks with it.
    std::vector<u32> ids{effect};
    if (const wem::SoftEffect& going = *document.models[model].physics.softBody(body)->effect(effect); going.jiggle)
        ids.insert(ids.end(), going.jiggle->kickIds.begin(), going.jiggle->kickIds.end());
    std::vector<u32> channels;
    for (const u32 id : ids)
        if (const u32 channel = wem::SoftAmountChannel(document.models[model], body, id); channel != wem::kInvalidIndex)
            channels.push_back(channel);
    if (!channels.empty())
        wem::EraseChannels(document, model, channels);
    wem::SoftBody& owner = *document.models[model].physics.softBody(body);
    std::erase_if(owner.effects, [&](const wem::SoftEffect& each) { return each.id == effect; });
    if (claimed) {
        const u32 undone = ClaimAgain(document, model, body);
        if (unbaked)
            *unbaked = undone;
    }
    return FinishPhysics(document, model, std::move(before));
}

const wem::SoftEffect* SoftDripOf(const wem::SoftBody& body) {
    for (const wem::SoftEffect& effect : body.effects)
        if (effect.kind == wem::SoftEffectKind::Drip && effect.drip)
            return &effect;
    return nullptr;
}

bool SoftIsStrandBone(const wem::SoftBody& body, u32 node) {
    for (const wem::SoftEffect& effect : body.effects) {
        if (!effect.drip)
            continue;
        // A droplet's bone is its strand's fourth.
        for (const std::vector<u32>* nodes : {&effect.drip->strandNodes, &effect.drip->dropNodes})
            if (std::find(nodes->begin(), nodes->end(), node) != nodes->end())
                return true;
    }
    return false;
}

bool SoftDripNeedsStrands(const wem::SoftEffect& before, const wem::SoftEffect& after) {
    if (!before.drip || !after.drip)
        return false;
    const wem::SoftDrip& a = *before.drip;
    const wem::SoftDrip& b = *after.drip;
    const auto same = [](const std::vector<Vector3f>& x, const std::vector<Vector3f>& y) {
        return x.size() == y.size() && std::equal(x.begin(), x.end(), y.begin(), [](const Vector3f& p, const Vector3f& q) {
                   return p.x == q.x && p.y == q.y && p.z == q.z;
               });
    };
    // A strand is named for its effect, so a new name is new bones. One that
    // lets droplets go has a bone and a ball more.
    return before.name != after.name || a.pinches() != b.pinches() || a.sitesByHand != b.sitesByHand ||
           a.sites != b.sites ||
           a.overhang != b.overhang || a.spacing != b.spacing || a.thickness != b.thickness ||
           a.material != b.material || a.siteMesh != b.siteMesh || a.siteFace != b.siteFace ||
           !same(a.siteWeights, b.siteWeights) || a.siteThickness != b.siteThickness;
}

namespace {

/// @p body's lumps made again for the points it holds now, its *Swings* kept.
void MakeLumpsAgain(wem::Model& owner, wem::SoftBody& body, wem::ProfileId profile) {
    const SoftTarget target = SoftTargetOf(profile);
    const std::vector<std::pair<u32, bool>> kept = SwingsOf(body);
    wem::MakeSoftLumps(owner, body, target.cap, target.equalShares);
    ApplySwings(owner, body, kept);
}

/// The clips baked with @p body put back to their source: its lumps are about
/// to be numbered again (§11.4). How many.
u32 UnbakeFor(wem::Document& document, u32 model, u32 body) {
    return KeysLumps(document, model, body) ? UnbakeSoftClips(document, model, body) : 0;
}

/// Whether strands of @p body's Drip stand in the model: a bone of one, or
/// their mesh. What `DropStrands` would take.
bool StrandsStand(const wem::Model& owner, u32 body) {
    const wem::SoftBody* record = owner.physics.softBody(body);
    if (record == nullptr)
        return false;
    if (record->drips < owner.meshes.size())
        return true;
    for (const wem::SoftEffect& effect : record->effects)
        if (effect.drip)
            for (const std::vector<u32>* built : {&effect.drip->strandNodes, &effect.drip->dropNodes})
                for (const u32 node : *built)
                    if (node < owner.nodes.size())
                        return true;
    return false;
}

/// The strands of @p body's Drip out of the model: their mesh, their bones,
/// the channels that name those, and the record of them. The lumps are not
/// made again here. Whether anything went.
bool DropStrands(wem::Document& document, u32 model, u32 body) {
    wem::Model& owner = document.models[model];
    std::vector<u32> nodes;
    for (wem::SoftEffect& effect : BodyOf(owner, body)->effects) {
        if (!effect.drip)
            continue;
        for (const std::vector<u32>* built : {&effect.drip->strandNodes, &effect.drip->dropNodes})
            for (const u32 node : *built)
                if (node < owner.nodes.size())
                    nodes.push_back(node);
        effect.drip->strandNodes.clear();
        effect.drip->strandAt.clear();
        effect.drip->strandWidth.clear();
        effect.drip->dropNodes.clear();
    }
    const u32 mesh = BodyOf(owner, body)->drips;
    if (nodes.empty() && mesh >= owner.meshes.size())
        return false;
    if (mesh < owner.meshes.size()) {
        std::vector<u8> drop(owner.meshes.size(), 0);
        drop[mesh] = 1;
        wem::Diagnostics ignored;
        wem::RemoveMeshes(document, model, drop, ignored);
    }
    std::sort(nodes.begin(), nodes.end());
    nodes.erase(std::unique(nodes.begin(), nodes.end()), nodes.end());
    if (nodes.empty())
        return true;
    std::vector<u32> channels;
    for (const wem::AnimChannel& channel : document.models[model].animChannels.channels)
        if (channel.target.kind == wem::TrackTarget::Kind::Node &&
            std::binary_search(nodes.begin(), nodes.end(), channel.target.node))
            channels.push_back(channel.id);
    if (!channels.empty())
        wem::EraseChannels(document, model, channels);
    RemoveNodes(document, model, nodes);
    return true;
}

/// Drip @p effect's strands built for its settings and the body as they
/// stand, and the body's lumps made again for them.
wem::SoftStrandsBuilt RaiseStrands(wem::Document& document, u32 model, wem::ProfileId profile, u32 body, u32 effect) {
    wem::Model& owner = document.models[model];
    if (BodyOf(owner, body) == nullptr)
        return {};
    wem::SoftBody& record = *BodyOf(owner, body);
    wem::SoftEffect* drip = record.effect(effect);
    if (drip == nullptr || !drip->drip)
        return {};
    // A strand takes its colour from the surface's UV under its site, which
    // is read through the half-edges: a mesh just read from a file has none.
    for (const u32 mesh : record.meshes)
        if (mesh < owner.meshes.size() && mesh != record.drips)
            owner.meshes[mesh].ensureConnectivity();
    const std::vector<wem::SoftDripSite> sites = wem::SoftDripSites(owner, wem::SoftRig(owner, body), *drip->drip);
    const wem::SoftStrandsBuilt built = wem::BuildSoftStrands(owner, record, *drip, sites);
    if (built.strands != 0)
        MakeLumpsAgain(owner, record, profile);
    return built;
}

/// A Drip on @p body, with its strands: `AddSoftDrip` without its images.
/// Returns its id, or 0 where the body has one.
u32 AddDripTo(wem::Document& document, u32 model, wem::ProfileId profile, u32 body, const wem::SoftEffect* from,
              SoftDripReport& done) {
    wem::SoftBody& owner = *BodyOf(document.models[model], body);
    if (SoftDripOf(owner) != nullptr)
        return 0;
    wem::SoftEffect effect =
        from != nullptr && from->kind == wem::SoftEffectKind::Drip && from->drip
            ? *from
            : wem::DefaultSoftEffect(wem::SoftEffectKind::Drip);
    effect.id = owner.nextEffect++;
    effect.name = FreeEffectName(owner, effect.name.empty() ? std::string(SoftEffectName(effect.kind)) : effect.name);
    effect.drip->strandNodes.clear();
    effect.drip->strandAt.clear();
    effect.drip->strandWidth.clear();
    effect.drip->dropNodes.clear();
    const u32 id = effect.id;
    owner.effects.push_back(std::move(effect));
    const wem::SoftStrandsBuilt built = RaiseStrands(document, model, profile, body, id);
    done.strands += built.strands;
    done.bones += built.bones;
    // Strands are bones of the body, and its lumps were made again for them:
    // a clip baked with it goes back to its source. With none built, none does.
    if (built.strands != 0)
        done.unbaked += UnbakeFor(document, model, body);
    return id;
}

} // namespace

SceneImageEdit AddSoftDrip(wem::Document& document, u32 model, wem::ProfileId profile, u32 body, u32* made,
                           SoftDripReport* report, const wem::SoftEffect* from) {
    if (model >= document.models.size() || BodyOf(document.models[model], body) == nullptr ||
        SoftDripOf(*BodyOf(document.models[model], body)) != nullptr)
        return {};
    SceneImageEdit step;
    step.model = model;
    step.before = std::make_shared<const wem::Document>(document);
    SoftDripReport done;
    const u32 id = AddDripTo(document, model, profile, body, from, done);
    if (made)
        *made = id;
    if (report)
        *report = done;
    step.after = std::make_shared<const wem::Document>(document);
    step.addsNodes = done.bones != 0;
    step.addsMeshes = done.strands != 0;
    return step;
}

namespace {

/// The rest of a Drip's remake, for a @p step that holds the document as it
/// was: clips baked with the body put back, its strands out, and built again
/// for its settings and the body as they now stand.
SceneImageEdit RemakeStrands(wem::Document& document, u32 model, wem::ProfileId profile, u32 body, u32 effect,
                             SceneImageEdit step, SoftDripReport* report) {
    SoftDripReport done;
    // A clip baked with the body keys the strands' bones in place: it goes
    // back to its source before they are taken out.
    const bool stood = StrandsStand(document.models[model], body);
    if (stood)
        done.unbaked = UnbakeFor(document, model, body);
    // Without them first: the sites are found on the body's own surface. A
    // body whose strands were its last mesh goes with them.
    const bool had = DropStrands(document, model, body);
    if (had && BodyOf(document.models[model], body) != nullptr)
        MakeLumpsAgain(document.models[model], *BodyOf(document.models[model], body), profile);
    const wem::SoftStrandsBuilt built = RaiseStrands(document, model, profile, body, effect);
    done.strands = built.strands;
    done.bones = built.bones;
    if (!stood && built.strands != 0)
        done.unbaked = UnbakeFor(document, model, body);
    // Built again as they stood, nothing changed: the bake holds, and there
    // is no entry.
    {
        const wem::Model& was = step.before->models[model];
        const wem::Model& now = document.models[model];
        if (wem::SameReflected(was.physics.soft, now.physics.soft) && wem::SameReflected(was.nodes, now.nodes) &&
            wem::SameReflected(was.meshes, now.meshes)) {
            document = *step.before;
            done.unbaked = 0;
            if (report)
                *report = done;
            return {};
        }
    }
    if (report)
        *report = done;
    step.after = std::make_shared<const wem::Document>(document);
    step.addsNodes = built.bones != 0;
    step.addsMeshes = had || built.strands != 0;
    step.renumbersNodes = had;
    return step;
}

/// @p point's weights on a, b, c, in their plane; past an edge they leave 0 to 1.
Vector3f WeightsOn(const Vector3f& point, const Vector3f& a, const Vector3f& b, const Vector3f& c) {
    const Vector3f ab = b - a;
    const Vector3f ac = c - a;
    const Vector3f ap = point - a;
    const f32 d00 = ab.dot(ab), d01 = ab.dot(ac), d11 = ac.dot(ac);
    const f32 d20 = ap.dot(ab), d21 = ap.dot(ac);
    const f32 det = d00 * d11 - d01 * d01;
    if (std::abs(det) < 1e-30f)
        return Vector3f{1, 0, 0};
    const f32 v = (d11 * d20 - d01 * d21) / det;
    const f32 w = (d00 * d21 - d01 * d20) / det;
    return Vector3f{1.0f - v - w, v, w};
}

} // namespace

SceneImageEdit RemakeSoftDrip(wem::Document& document, u32 model, wem::ProfileId profile, u32 body,
                              SoftDripReport* report) {
    if (model >= document.models.size() || BodyOf(document.models[model], body) == nullptr ||
        SoftDripOf(*BodyOf(document.models[model], body)) == nullptr)
        return {};
    const u32 effect = SoftDripOf(*BodyOf(document.models[model], body))->id;
    SceneImageEdit step;
    step.model = model;
    step.before = std::make_shared<const wem::Document>(document);
    return RemakeStrands(document, model, profile, body, effect, std::move(step), report);
}

std::vector<SoftSite> SoftSitesOf(const wem::Document& document, u32 model, u32 body) {
    std::vector<SoftSite> out;
    if (model >= document.models.size())
        return out;
    const wem::Model& owner = document.models[model];
    const wem::SoftBody* record = owner.physics.softBody(body);
    const wem::SoftEffect* effect = record != nullptr ? SoftDripOf(*record) : nullptr;
    if (effect == nullptr)
        return out;
    const wem::SoftDrip& drip = *effect->drip;
    if (drip.sitesByHand) {
        for (usize i = 0; i < drip.siteMesh.size() && i < drip.siteFace.size() && i < drip.siteWeights.size(); ++i) {
            SoftSite site;
            site.place.mesh = drip.siteMesh[i];
            site.place.face = drip.siteFace[i];
            site.place.weights = drip.siteWeights[i];
            site.thickness = i < drip.siteThickness.size() ? drip.siteThickness[i] : 0.0f;
            out.push_back(site);
        }
        return out;
    }
    // While it finds its own: each strand hangs from a point of the body's own
    // surface, which is the corner of a face nearest where it was built. Its
    // width is a share of the body's size without its strands: one that hangs
    // from the body's lowest edge reaches under it.
    Vector3f low{std::numeric_limits<f32>::max(), std::numeric_limits<f32>::max(), std::numeric_limits<f32>::max()};
    Vector3f high = low * -1.0f;
    for (const wem::SoftPoint& point : wem::GatherSoftPoints(owner, body, 4).points) {
        if (point.mesh == record->drips)
            continue;
        low = Vector3f{std::min(low.x, point.at.x), std::min(low.y, point.at.y), std::min(low.z, point.at.z)};
        high = Vector3f{std::max(high.x, point.at.x), std::max(high.y, point.at.y), std::max(high.z, point.at.z)};
    }
    const f32 size = std::max({high.x - low.x, high.y - low.y, high.z - low.z, 1e-9f});
    for (usize s = 0; s < drip.strandAt.size(); ++s) {
        SoftSite site;
        f32 least = std::numeric_limits<f32>::max();
        for (const u32 m : record->meshes) {
            if (m == record->drips || m >= owner.meshes.size())
                continue;
            const wem::Mesh& mesh = owner.meshes[m];
            const std::span<const u32> bodyOf = mesh.attributes.get<u32>(geom::names::kSoftBody, geom::Domain::Vertex);
            const std::span<const Vector3f> bind =
                mesh.attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
            const geom::FaceSet& faces = mesh.faceSet();
            usize corner = 0;
            for (u32 f = 0; f < faces.faceCount(); corner += faces.faceValence[f], ++f) {
                const u32 valence = faces.faceValence[f];
                if (valence < 3)
                    continue;
                const u32 first[3] = {faces.cornerVertex[corner], faces.cornerVertex[corner + 1],
                                      faces.cornerVertex[corner + 2]};
                if (first[0] >= bind.size() || first[1] >= bind.size() || first[2] >= bind.size())
                    continue;
                for (u32 k = 0; k < valence; ++k) {
                    const u32 v = faces.cornerVertex[corner + k];
                    if (v >= bind.size() || v >= bodyOf.size() || bodyOf[v] != body)
                        continue;
                    const f32 apart = (bind[v] - drip.strandAt[s]).length();
                    if (apart >= least)
                        continue;
                    least = apart;
                    site.place.mesh = m;
                    site.place.face = f;
                    // A place is stored in the face's first triangle.
                    site.place.weights = k < 3 ? Vector3f{k == 0 ? 1.0f : 0.0f, k == 1 ? 1.0f : 0.0f, k == 2 ? 1.0f : 0.0f}
                                               : WeightsOn(bind[v], bind[first[0]], bind[first[1]], bind[first[2]]);
                }
            }
        }
        if (site.place.mesh == wem::kInvalidIndex)
            continue;
        site.thickness = s < drip.strandWidth.size() ? drip.strandWidth[s] / size : 0.0f;
        out.push_back(site);
    }
    return out;
}

SceneImageEdit SetSoftSites(wem::Document& document, u32 model, wem::ProfileId profile, u32 body,
                            std::span<const SoftSite> sites, SoftDripReport* report) {
    if (model >= document.models.size() || BodyOf(document.models[model], body) == nullptr ||
        SoftDripOf(*BodyOf(document.models[model], body)) == nullptr)
        return {};
    const u32 effect = SoftDripOf(*BodyOf(document.models[model], body))->id;
    SceneImageEdit step;
    step.model = model;
    step.before = std::make_shared<const wem::Document>(document);
    wem::SoftDrip& drip = *BodyOf(document.models[model], body)->effect(effect)->drip;
    drip.sitesByHand = !sites.empty();
    drip.siteMesh.clear();
    drip.siteFace.clear();
    drip.siteWeights.clear();
    drip.siteThickness.clear();
    for (const SoftSite& site : sites) {
        drip.siteMesh.push_back(site.place.mesh);
        drip.siteFace.push_back(site.place.face);
        drip.siteWeights.push_back(site.place.weights);
        drip.siteThickness.push_back(std::max(site.thickness, 0.0f));
    }
    return RemakeStrands(document, model, profile, body, effect, std::move(step), report);
}

SceneImageEdit RemoveSoftDrip(wem::Document& document, u32 model, wem::ProfileId profile, u32 body, u32 effect,
                              u32* unbaked) {
    if (unbaked)
        *unbaked = 0;
    if (model >= document.models.size() || BodyOf(document.models[model], body) == nullptr)
        return {};
    const wem::SoftEffect* going = BodyOf(document.models[model], body)->effect(effect);
    if (going == nullptr || going->kind != wem::SoftEffectKind::Drip)
        return {};
    SceneImageEdit step;
    step.model = model;
    step.before = std::make_shared<const wem::Document>(document);
    // With no strand standing the lumps stay as they are, and so does a bake.
    if (StrandsStand(document.models[model], body)) {
        const u32 undone = UnbakeFor(document, model, body);
        if (unbaked)
            *unbaked = undone;
    }
    const bool had = DropStrands(document, model, body);
    // Its spans, in every clip.
    const u32 channel = wem::SoftAmountChannel(document.models[model], body, effect);
    if (channel != wem::kInvalidIndex) {
        const u32 channels[] = {channel};
        wem::EraseChannels(document, model, channels);
    }
    // A body whose own meshes were deleted held its strands' alone: it went
    // with them, and its effects with it.
    if (wem::SoftBody* owner = BodyOf(document.models[model], body)) {
        std::erase_if(owner->effects, [&](const wem::SoftEffect& each) { return each.id == effect; });
        if (had)
            MakeLumpsAgain(document.models[model], *owner, profile);
    }
    step.after = std::make_shared<const wem::Document>(document);
    step.addsMeshes = had;
    step.renumbersNodes = had;
    return step;
}

PhysicsEdit MoveSoftEffect(wem::Document& document, u32 model, u32 body, u32 effect, u32 before) {
    if (model >= document.models.size() || document.models[model].physics.softBody(body) == nullptr)
        return {};
    wem::SoftBody& owner = *document.models[model].physics.softBody(body);
    const auto at = std::find_if(owner.effects.begin(), owner.effects.end(),
                                 [&](const wem::SoftEffect& each) { return each.id == effect; });
    if (at == owner.effects.end())
        return {};
    PhysicsState captured = CapturePhysics(document, model);
    const usize from = static_cast<usize>(at - owner.effects.begin());
    wem::SoftEffect moved = std::move(*at);
    owner.effects.erase(at);
    const usize to = std::min<usize>(before > from ? before - 1 : before, owner.effects.size());
    owner.effects.insert(owner.effects.begin() + static_cast<std::ptrdiff_t>(to), std::move(moved));
    return FinishPhysics(document, model, std::move(captured));
}

bool SoftReadsProgress(const wem::SoftEffect& effect) {
    // A Bulge that travels and a Melt run from their span's start to its end.
    return (effect.kind == wem::SoftEffectKind::Bulge && effect.bulge && effect.bulge->travels) ||
           effect.kind == wem::SoftEffectKind::Melt;
}

bool TrySoftEffect(wem::Document& document, u32 model, u32 body, const wem::SoftEffect& value, SoftEffectHold& hold) {
    if (model >= document.models.size())
        return false;
    wem::SoftBody* owner = document.models[model].physics.softBody(body);
    wem::SoftEffect* effect = owner ? owner->effect(value.id) : nullptr;
    if (effect == nullptr || effect->kind != value.kind || !value.settingsMatchKind())
        return false;
    // One effect a hold: another's is put back first.
    if (hold.held() && (hold.body != body || hold.before.id != value.id))
        CancelSoftEffect(document, model, hold);
    if (!hold.held()) {
        hold.body = body;
        hold.before = *effect;
    }
    wem::SoftEffect next = value;
    KeepStrands(next, *effect);
    *effect = std::move(next);
    ++hold.serial;
    return true;
}

PhysicsEdit FinishSoftEffect(wem::Document& document, u32 model, SoftEffectHold& hold, u32* unbaked) {
    if (unbaked)
        *unbaked = 0;
    if (!hold.held())
        return {};
    const u32 body = hold.body;
    wem::SoftBody* owner = model < document.models.size() ? document.models[model].physics.softBody(body) : nullptr;
    wem::SoftEffect* effect = owner ? owner->effect(hold.before.id) : nullptr;
    hold.body = 0;
    ++hold.serial;
    if (effect == nullptr)
        return {};
    const wem::SoftEffect value = *effect;
    *effect = hold.before;
    return SetSoftEffect(document, model, body, value, unbaked);
}

void CancelSoftEffect(wem::Document& document, u32 model, SoftEffectHold& hold) {
    if (!hold.held())
        return;
    wem::SoftBody* owner = model < document.models.size() ? document.models[model].physics.softBody(hold.body) : nullptr;
    if (wem::SoftEffect* effect = owner ? owner->effect(hold.before.id) : nullptr)
        *effect = hold.before;
    hold.body = 0;
    ++hold.serial;
}

AnimEdit SetSoftSpansIn(wem::Document& document, u32 model, std::vector<u32> clips, u32 body, u32 effect,
                        std::span<const wem::SoftSpan> spans) {
    if (model >= document.models.size() || document.models[model].physics.softBody(body) == nullptr ||
        (document.models[model].physics.softBody(body)->effect(effect) == nullptr &&
         !SoftIsKick(*document.models[model].physics.softBody(body), effect)))
        return {};
    // A clip that holds these already is left as it is: clearing spans that are
    // not there would set it up for the bake and change nothing else.
    const auto same = [&](u32 clip) {
        const std::vector<wem::SoftSpan> held = wem::SoftSpansOf(document, model, clip, body, effect);
        return held.size() == spans.size() && std::equal(held.begin(), held.end(), spans.begin());
    };
    std::erase_if(clips, [&](u32 clip) {
        return clip >= document.clips.size() || document.clips[clip].model != model || same(clip);
    });
    if (clips.empty())
        return {};
    const std::vector<u32> written = clips;
    return SpanEdit(
        document, model, std::move(clips),
        [&] {
            for (const u32 clip : written)
                wem::SetSoftSpans(document, model, clip, body, effect, spans);
        },
        // A span is the tool's own key: it leaves the clip's window as it is.
        false);
}

std::vector<u32> SoftClips(const wem::Document& document, u32 model) {
    std::vector<u32> out;
    for (u32 c = 0; c < document.clips.size(); ++c)
        if (document.clips[c].model == model && !wem::IsGlobalLoop(document.clips[c]))
            out.push_back(c);
    return out;
}

} // namespace whiteout::flakes::edit
