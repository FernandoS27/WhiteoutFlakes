#include "edit/facefx_edit.h"

#include "edit/edit_session.h"

#include <whiteout/models/wem/converters.h>

#include <algorithm>
#include <cctype>
#include <unordered_map>

namespace whiteout::flakes::edit {

namespace {

namespace wem = ::whiteout::models::wem;

/// `BPOS`'s entry in the tree's pose schema (the `.mdx` converter's name).
constexpr const char* kBindPoseEntry = "mdxBindPose";

/// The rigs actors were fitted to, by actor path as `ActorKey` spells it.
struct FaceFxRigs {
    std::unordered_map<std::string, io::FaceFxRig> byActor;
};

/// A path as the game finds a file by it: case and slashes aside.
std::string ActorKey(std::string_view path) {
    std::string key(path);
    for (char& c : key)
        c = c == '\\' ? '/' : static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return key;
}

} // namespace

io::FaceFxRig FaceFxRigOf(const EditSession& session) {
    io::FaceFxRig rig;
    const wem::NodeTree* tree = session.Nodes();
    if (!tree)
        return rig;
    u32 entry = wem::kInvalidIndex;
    for (u32 i = 0; i < tree->poseSchema.size(); ++i)
        if (tree->poseSchema[i].name == kBindPoseEntry)
            entry = i;
    std::vector<u32> index(tree->size(), io::kFaceFxNoParent);
    for (u32 n = 0; n < tree->size(); ++n) {
        const wem::Node& node = tree->nodes[n];
        if (session.PresenceOf(n) == wem::NodePresence::Absent || node.kind == wem::NodeKind::Camera ||
            node.kind == wem::NodeKind::Wc3FaceFx)
            continue;
        io::FaceFxRigNode out;
        out.name = node.name;
        // Parents precede children, so the nearest written one is indexed.
        for (u32 p = node.parent; p < tree->size(); p = tree->nodes[p].parent)
            if (index[p] != io::kFaceFxNoParent) {
                out.parent = index[p];
                break;
            }
        if (entry != wem::kInvalidIndex) {
            const Matrix44f bind = tree->poseMatrixOf(n, entry);
            for (u32 r = 0; r < 3; ++r)
                for (u32 c = 0; c < 3; ++c)
                    out.bind[r * 3 + c] = bind.data[r][c];
            for (u32 c = 0; c < 3; ++c)
                out.bind[9 + c] = bind.data[3][c];
        }
        if (const wem::NodeNative::Entry* id = node.native.find("objectId"))
            out.id = id->value;
        index[n] = static_cast<u32>(rig.nodes.size());
        rig.nodes.push_back(std::move(out));
    }
    return rig;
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

const io::FaceFxRig* FittedFaceFxRig(EditSession& session, std::string_view path) {
    const FaceFxRigs& rigs = session.State<FaceFxRigs>();
    const auto found = rigs.byActor.find(ActorKey(path));
    return found != rigs.byActor.end() ? &found->second : nullptr;
}

io::FaceFxFit CheckFaceFxActor(EditSession& session, std::string_view path, std::span<const std::string> bones) {
    const io::FaceFxRig now = FaceFxRigOf(session);
    const io::FaceFxRig* fitted = FittedFaceFxRig(session, path);
    return io::PlanFaceFxFit(bones, fitted ? *fitted : now, now);
}

std::optional<FaceFxRegenerated> RegenerateFaceFxActor(EditSession& session, std::string_view path,
                                                       io::FaceFxArchive archive) {
    FaceFxRegenerated out;
    std::vector<std::string> bones;
    for (const io::FaceFxBone& bone : archive.bones)
        bones.push_back(bone.name);
    out.fit = CheckFaceFxActor(session, path, bones);
    if (!io::ApplyFaceFxFit(archive, out.fit))
        return std::nullopt;
    out.bytes = io::WriteFaceFxArchive(archive);
    return out;
}

std::string RegeneratedActorPath(std::string_view modelStem, std::string_view current,
                                 const std::function<bool(const std::string&)>& taken) {
    const std::string stem = modelStem.empty() ? std::string("actor") : std::string(modelStem);
    std::string candidate;
    for (u32 n = 1; n <= 999; ++n) {
        candidate = n == 1 ? stem + ".facefx" : stem + "_" + std::to_string(n) + ".facefx";
        if (ActorKey(candidate) == ActorKey(current) || !taken(candidate))
            break;
    }
    return candidate;
}

} // namespace whiteout::flakes::edit
