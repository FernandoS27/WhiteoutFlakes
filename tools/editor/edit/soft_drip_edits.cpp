// The Drip's strands (EDIT_MODE_SOFTBODY_DESIGN.md): their sites, and their
// bones and mesh built and taken out again with the body. The rest of Soft
// Body is soft_edits.cpp.

#include "edit/node_edits.h"
#include "edit/scene_edits.h"
#include "edit/soft_edits.h"
#include "edit/soft_edits_shared.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/anim/channel.h>
#include <whiteout/models/wem/diagnostics.h>
#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/geometry/mesh.h>
#include <whiteout/models/wem/geometry/topology.h>
#include <whiteout/models/wem/meshes/remove.h>
#include <whiteout/models/wem/model.h>
#include <whiteout/models/wem/physics/soft.h>
#include <whiteout/models/wem/physics/soft_drip.h>
#include <whiteout/models/wem/physics/soft_fit.h>
#include <whiteout/models/wem/physics/soft_lumps.h>
#include <whiteout/models/wem/physics/soft_step.h>
#include <whiteout/models/wem/profile.h>
#include <whiteout/models/wem/reflect_bytes.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace whiteout::flakes::edit {

namespace geom = wem::geom;

using soft_detail::BodyOf;
using soft_detail::SwingsOf;
using soft_detail::ApplySwings;
using soft_detail::FreeEffectName;
using soft_detail::UnbakeFor;
using soft_detail::AddDripTo;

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

} // namespace

namespace soft_detail {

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

} // namespace soft_detail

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

} // namespace whiteout::flakes::edit
