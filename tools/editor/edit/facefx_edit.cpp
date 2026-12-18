#include "edit/facefx_edit.h"

#include "edit/edit_session.h"

#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/optimize.h>

#include <algorithm>
#include <cctype>
#include <unordered_map>

namespace whiteout::flakes::edit {

namespace {

namespace wem = ::whiteout::models::wem;

/// The rigs actors were fitted to, by actor path as `ActorKey` spells it.
struct FaceFxRigs {
    std::unordered_map<std::string, face::BindModel> byActor;
};

/// A path as the game finds a file by it: case and slashes aside.
std::string ActorKey(std::string_view path) {
    std::string key(path);
    for (char& c : key)
        c = c == '\\' ? '/' : static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return key;
}

bool EndsWithNoCase(std::string_view text, std::string_view tail) {
    return text.size() >= tail.size() && ActorKey(text.substr(text.size() - tail.size())) == tail;
}

/// `FaceFxRigOf` over @p tree, the nodes @p written says the file holds.
face::BindModel RigOf(const wem::NodeTree* tree, const std::function<bool(u32)>& written) {
    face::BindModel rig;
    if (!tree)
        return rig;
    const u32 entry = tree->bindFrameEntry();
    u32 fit = wem::kInvalidIndex;
    for (u32 i = 0; i < tree->poseSchema.size(); ++i)
        if (tree->poseSchema[i].name == kFaceFxFitRow)
            fit = i;
    std::vector<u32> index(tree->size(), face::kNoNode);
    for (u32 n = 0; n < tree->size(); ++n) {
        const wem::Node& node = tree->nodes[n];
        if (!written(n) || node.kind == wem::NodeKind::Camera || node.kind == wem::NodeKind::Wc3FaceFx)
            continue;
        face::BindNode out;
        out.name = node.name;
        // Parents precede children, so the nearest written one is indexed.
        for (u32 p = node.parent; p < tree->size(); p = tree->nodes[p].parent)
            if (index[p] != face::kNoNode) {
                out.parent = index[p];
                break;
            }
        // The frame `toMdx` writes: the row's as it stands, else the identity
        // at the pivot. A carrier's turn goes to its keys, and its frame is
        // the identity.
        const auto frameOf = [&](u32 row) {
            Matrix44f frame =
                row < node.poses.size() ? tree->poseMatrixOf(n, row) : Matrix44f::translation(node.pivot);
            if (wem::IsBindFrameCarrier(node.kind))
                for (u32 r = 0; r < 3; ++r)
                    for (u32 c = 0; c < 3; ++c)
                        frame.data[r][c] = r == c ? 1.0f : 0.0f;
            face::BindFrame rows{};
            for (u32 r = 0; r < 3; ++r)
                for (u32 c = 0; c < 3; ++c)
                    rows[r * 3 + c] = frame.data[r][c];
            for (u32 c = 0; c < 3; ++c)
                rows[9 + c] = frame.data[3][c];
            return rows;
        };
        out.bind = frameOf(entry);
        if (fit < node.poses.size())
            out.fitted = frameOf(fit);
        if (const wem::NodeNative::Entry* id = node.native.find("objectId"))
            out.id = id->value;
        index[n] = static_cast<u32>(rig.nodes.size());
        rig.nodes.push_back(std::move(out));
    }
    return rig;
}

} // namespace

face::BindModel FaceFxRigOf(const EditSession& session) {
    return RigOf(session.Nodes(),
                 [&](u32 n) { return session.PresenceOf(n) != wem::NodePresence::Absent; });
}

face::BindModel FaceFxRigOf(const wem::NodeTree& tree) {
    return RigOf(&tree, [&](u32 n) { return !tree.nodes[n].removed; });
}

void NoteFaceFxRig(EditSession& session) {
    const wem::Document& document = session.Document();
    if (session.ModelIndex() >= document.models.size())
        return;
    const std::string path = wem::FaceFxActorPath(document.models[session.ModelIndex()]);
    if (!path.empty())
        NoteFaceFxRig(session, path);
}

void NoteFaceFxRig(EditSession& session, std::string_view path) {
    session.State<FaceFxRigs>().byActor[ActorKey(path)] = FaceFxRigOf(session);
}

const face::BindModel* FittedFaceFxRig(EditSession& session, std::string_view path) {
    const FaceFxRigs& rigs = session.State<FaceFxRigs>();
    const auto found = rigs.byActor.find(ActorKey(path));
    return found != rigs.byActor.end() ? &found->second : nullptr;
}

FaceFxFitModels FaceFxFitModelsOf(EditSession& session, std::string_view path) {
    FaceFxFitModels models;
    models.after = FaceFxRigOf(session);
    const face::BindModel* fitted = FittedFaceFxRig(session, path);
    models.before = fitted ? *fitted : models.after;
    return models;
}

void SeedFaceFxFit(wem::NodeTree& tree) {
    const u32 entry = tree.bindFrameEntry();
    if (entry == wem::kInvalidIndex)
        return;
    for (const wem::PoseSchema& row : tree.poseSchema)
        if (row.name == kFaceFxFitRow)
            return;
    tree.poseSchema.push_back(wem::PoseSchema{kFaceFxFitRow, wem::PoseSpace::Model, false, wem::PoseStorage::Trs});
    const usize fit = tree.poseSchema.size() - 1;
    for (wem::Node& node : tree.nodes) {
        if (node.poses.size() <= entry)
            continue;
        const wem::Transform bind = node.poses[entry];
        node.poses.resize(fit + 1, bind);
        node.poses[fit] = bind;
        if (!node.poseMatrices.empty())
            node.poseMatrices.resize(fit + 1, wem::ToMatrix(bind));
    }
}

NodeRestEdit ResetFaceFxFit(wem::NodeTree& tree) {
    const u32 entry = tree.bindFrameEntry();
    u32 fit = wem::kInvalidIndex;
    for (u32 i = 0; i < tree.poseSchema.size(); ++i)
        if (tree.poseSchema[i].name == kFaceFxFitRow)
            fit = i;
    if (entry == wem::kInvalidIndex || fit == wem::kInvalidIndex)
        return {};
    std::vector<u32> nodes;
    for (u32 n = 0; n < tree.size(); ++n)
        if (tree.nodes[n].poses.size() > std::max(entry, fit))
            nodes.push_back(n);
    std::vector<NodeRestState> before = CaptureNodeRests(tree, nodes);
    for (const u32 n : nodes)
        tree.nodes[n].poses[fit] = tree.nodes[n].poses[entry];
    return MakeRestEdit(std::move(before), tree);
}

bool IsOwnFaceFxActor(std::string_view modelStem, std::string_view actorPath) {
    const std::string path = ActorKey(actorPath);
    const std::string stem = ActorKey(modelStem.empty() ? std::string_view("actor") : modelStem);
    std::string_view ext;
    for (const std::string_view own : {std::string_view(".facefx"), std::string_view(".wfd.json"),
                                       std::string_view(".wfd")})
        if (ext.empty() && EndsWithNoCase(path, own))
            ext = own;
    // Beside the model: no folder, which every game path has. A WFD there was
    // written for this model, whatever it is named.
    if (path.find('/') != std::string::npos || ext.empty())
        return false;
    if (ext != ".facefx")
        return true;
    if (path.size() < stem.size() + ext.size() || path.compare(0, stem.size(), stem) != 0)
        return false;
    const std::string_view tail =
        std::string_view(path).substr(stem.size(), path.size() - ext.size() - stem.size());
    if (tail.empty())
        return true;
    if (tail.size() < 2 || tail[0] != '_')
        return false;
    return std::all_of(tail.begin() + 1, tail.end(), [](char c) { return c >= '0' && c <= '9'; });
}

NodeRestEdit AlignToFaceFxActor(EditSession& session, std::span<const face::BoneRest> rests,
                                FaceFxAlignment* report, bool apply) {
    FaceFxAlignment said;
    wem::NodeTree* tree = session.Nodes();
    if (!tree || tree->rig != wem::RigConvention::PivotRelative) {
        if (report)
            *report = said;
        return {};
    }
    // Model nodes the actor binds, each with the rest the actor gives it in its
    // model parent's frame.
    const face::BindModel rig = FaceFxRigOf(session);
    std::vector<std::pair<u32, face::BindFrame>> bound;
    for (const face::BoneRest& bone : rests) {
        for (u32 n = 0; n < tree->size(); ++n)
            if (tree->nodes[n].name == bone.bone && !tree->nodes[n].removed) {
                bound.emplace_back(n, bone.rest);
                break;
            }
    }
    // Parents first, so a child's target turns from its parent's new frame.
    std::sort(bound.begin(), bound.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<u32> nodes;
    for (const auto& [node, rest] : bound) {
        if (wem::IsWarcraftLookAtBoneName(tree->nodes[node].name)) {
            ++said.skipped;
            continue;
        }
        if (const char* refused = OrientRefusal(session.Document(), session.Profile(), *tree, node).refused) {
            said.refused = refused;
            if (report)
                *report = said;
            return {};
        }
        nodes.push_back(node);
    }
    if (!apply) {
        said.oriented = static_cast<u32>(nodes.size());
        if (report)
            *report = said;
        return {};
    }
    std::vector<NodeRestState> before = CaptureNodeRests(*tree, nodes);
    const auto turnOf = [](const Matrix44f& frame) { return wem::FromMatrix(frame).rotation; };
    for (const auto& [node, rest] : bound) {
        if (std::find(nodes.begin(), nodes.end(), node) == nodes.end())
            continue;
        // The model parent the game reads, the nearest written node above.
        u32 parent = wem::kInvalidNode;
        const u32 at = rig.Find(tree->nodes[node].name);
        if (at < rig.nodes.size() && rig.nodes[at].parent < rig.nodes.size())
            for (u32 n = 0; n < tree->size(); ++n)
                if (tree->nodes[n].name == rig.nodes[rig.nodes[at].parent].name) {
                    parent = n;
                    break;
                }
        Matrix44f local = Matrix44f::identity();
        for (u32 r = 0; r < 3; ++r)
            for (u32 c = 0; c < 3; ++c)
                local.data[r][c] = rest[r * 3 + c];
        // `Bind[X] = L . Bind[P]`, the turn alone.
        const Quaternion above = parent < tree->size() ? turnOf(tree->bindFrame(parent)) : Quaternion{0, 0, 0, 1};
        const Quaternion target = above * turnOf(local);
        const Quaternion was = turnOf(tree->bindFrame(node));
        wem::Transform turn;
        turn.rotation = target * was.inverse();
        const Vector3f pivot = tree->nodes[node].pivot;
        if (!TurnRests(*tree, {node},
                       Matrix44f::translation(pivot * -1.0f) * wem::ToMatrix(turn) * Matrix44f::translation(pivot),
                       TurnMode::Orient)
                 .empty())
            ++said.oriented;
    }
    if (report)
        *report = said;
    return MakeRestEdit(std::move(before), *tree);
}

std::string RegeneratedActorPath(std::string_view modelStem, std::string_view current,
                                 const std::function<bool(const std::string&)>& taken, std::string_view extension) {
    const std::string stem = modelStem.empty() ? std::string("actor") : std::string(modelStem);
    const std::string ext(extension);
    std::string candidate;
    for (u32 n = 1; n <= 999; ++n) {
        candidate = n == 1 ? stem + ext : stem + "_" + std::to_string(n) + ext;
        if (ActorKey(candidate) == ActorKey(current) || !taken(candidate))
            break;
    }
    return candidate;
}

bool PointFaceFxAt(EditSession& session, std::string_view path, std::string label) {
    wem::NodeTree* tree = session.Nodes();
    if (!tree)
        return false;
    for (u32 n = 0; n < tree->size(); ++n) {
        if (tree->nodes[n].kind != wem::NodeKind::Wc3FaceFx || tree->nodes[n].removed)
            continue;
        // The new file fits the model as it stands; the old one keeps the rig
        // it fitted, for an undo back to it.
        NoteFaceFxRig(session, path);
        session.BeginGroup(std::move(label));
        NodeProps before = CaptureNodeProps(*tree, n);
        std::get<wem::Wc3FaceFxPayload>(tree->nodes[n].payload).actor.path = std::string(path);
        session.Commit(MakePropsEdit(*tree, n, std::move(before)));
        session.Commit(ResetFaceFxFit(*tree));
        session.EndGroup();
        return true;
    }
    return false;
}

std::string StoredFaceFxPath(std::string_view picked) {
    for (const std::string_view ext : {std::string_view(".facefx_ingame"), std::string_view(".facefx")})
        if (EndsWithNoCase(picked, ext))
            return std::string(picked.substr(0, picked.size() - ext.size())) + ".facefx";
    return std::string(picked);
}

} // namespace whiteout::flakes::edit
