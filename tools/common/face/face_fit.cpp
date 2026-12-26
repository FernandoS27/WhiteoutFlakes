#include "face/face_fit.h"

#include "whiteout/flakes/content_provider.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <frostface/wfd/convert.h>
#include <frostface/wfd/document.h>
#include <frostface/wfd/writer.h>
#include <whiteout/models/wem/converters.h>

#include <algorithm>
#include <cmath>
#include <set>

namespace whiteout::flakes::face {

namespace wfd = frostface::wfd;

namespace {

wfd::Matrix34 ToMatrix(const BindFrame& f) {
    wfd::Matrix34 m;
    m.x = {f[0], f[1], f[2]};
    m.y = {f[3], f[4], f[5]};
    m.z = {f[6], f[7], f[8]};
    m.position = {f[9], f[10], f[11]};
    return m;
}

/// A rest as a bind frame: each row an axis's image, its scale times the
/// rotation's column, then the position. FrostFace turns column vectors.
BindFrame ToFrame(const wfd::Transform& t) {
    f64 x = t.rotation.x, y = t.rotation.y, z = t.rotation.z, w = t.rotation.w;
    const f64 n = std::sqrt(x * x + y * y + z * z + w * w);
    if (n > 0.0) {
        x /= n;
        y /= n;
        z /= n;
        w /= n;
    }
    const f64 r[3][3] = {{1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)},
                         {2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)},
                         {2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)}};
    const f64 s[3] = {t.scale.x, t.scale.y, t.scale.z};
    BindFrame f{};
    for (usize row = 0; row < 3; ++row)
        for (usize c = 0; c < 3; ++c)
            f[row * 3 + c] = static_cast<f32>(s[row] * r[c][row]);
    f[9] = t.position.x;
    f[10] = t.position.y;
    f[11] = t.position.z;
    return f;
}

/// The node every root hangs from, the model's own axes and unit
/// (`BindModel::space`): named so that no model node is it.
constexpr const char* kSpaceNode = "\x7Fspace";
/// Notes a written face's log takes, the rest counted.
constexpr usize kNotesShown = 10;

std::string FirstRefusal(const wfd::Report& report) {
    for (const wfd::ReportEntry& entry : report.entries)
        if (entry.kind == wfd::ReportKind::Refused)
            return entry.record.empty() ? entry.message : entry.record + ": " + entry.message;
    return "refused";
}

/// The one node of @p model holding @p id, or none when no node or several do
/// (a model merged from two files numbers both from 0).
u32 UniqueId(const BindModel& model, i64 id) {
    if (id < 0)
        return kNoNode;
    u32 found = kNoNode;
    for (u32 n = 0; n < model.nodes.size(); ++n) {
        if (model.nodes[n].id != id)
            continue;
        if (found != kNoNode)
            return kNoNode;
        found = n;
    }
    return found;
}

/// Which node of the model as it is each node of the model as it was is: by
/// name, the first of a name as the game takes it, else by an id across a
/// rename.
struct Matching {
    std::vector<u32> toAfter;
    std::vector<u32> toBefore;

    Matching(const BindModel& before, const BindModel& after)
        : toAfter(before.nodes.size(), kNoNode), toBefore(after.nodes.size(), kNoNode) {
        for (u32 a = 0; a < after.nodes.size(); ++a) {
            const u32 b = before.Find(after.nodes[a].name);
            if (b != kNoNode && toAfter[b] == kNoNode && after.Find(after.nodes[a].name) == a)
                Link(b, a);
        }
        for (u32 a = 0; a < after.nodes.size(); ++a) {
            if (toBefore[a] != kNoNode || before.Find(after.nodes[a].name) != kNoNode)
                continue;
            const u32 b = UniqueId(before, after.nodes[a].id);
            if (b != kNoNode && toAfter[b] == kNoNode && after.Find(before.nodes[b].name) == kNoNode &&
                UniqueId(after, after.nodes[a].id) == a)
                Link(b, a);
        }
    }

    void Link(u32 b, u32 a) {
        toAfter[b] = a;
        toBefore[a] = b;
    }
};

/// FrostFace's bone map between the two models. With @p fittedFrames, a node
/// was where the model's own actor was fitted at, which the model as it is
/// remembers (`fitted` follows a Make Rest); else at its bind then.
wfd::BoneMap MapOf(const BindModel& before, const BindModel& after, const Matching& match, bool fittedFrames,
                   wfd::MovedFrames moved) {
    // Each list ends with the space node its roots hang from.
    const u32 wasSpace = static_cast<u32>(before.nodes.size());
    std::vector<wfd::ModelNode> was(wasSpace + 1);
    was[wasSpace].name = kSpaceNode;
    was[wasSpace].frame = ToMatrix(before.space);
    for (u32 b = 0; b < before.nodes.size(); ++b) {
        const BindNode& node = before.nodes[b];
        was[b].name = node.name;
        was[b].parent = node.parent < before.nodes.size() ? node.parent : wasSpace;
        const BindFrame* frame = &node.bind;
        if (fittedFrames) {
            const u32 a = match.toAfter[b];
            frame = a != kNoNode && after.nodes[a].fitted ? &*after.nodes[a].fitted
                    : node.fitted                         ? &*node.fitted
                                                          : &node.bind;
        }
        was[b].frame = ToMatrix(*frame);
    }
    const u32 isSpace = static_cast<u32>(after.nodes.size());
    std::vector<wfd::ModelNode> is(isSpace + 1);
    is[isSpace].name = kSpaceNode;
    is[isSpace].frame = ToMatrix(after.space);
    for (u32 a = 0; a < after.nodes.size(); ++a) {
        const BindNode& node = after.nodes[a];
        is[a].name = node.name;
        is[a].parent = node.parent < after.nodes.size() ? node.parent : isSpace;
        is[a].frame = ToMatrix(node.bind);
        if (const u32 b = match.toBefore[a]; b != kNoNode && before.nodes[b].name != node.name)
            is[a].was = before.nodes[b].name;
    }
    return wfd::mapBones(was, is, moved);
}

bool Turns(const frostface::Quat& q) {
    return std::fabs(q.x) > 1e-6f || std::fabs(q.y) > 1e-6f || std::fabs(q.z) > 1e-6f;
}

bool Moves(const frostface::Vec3& v) {
    return v.x != 0.0f || v.y != 0.0f || v.z != 0.0f;
}

/// The parent's frame changed under the bone: A is not nothing.
bool ParentChanges(const wfd::BoneMapping& m) {
    return m.unit != 1.0f || Turns(m.parentFrame) || Moves(m.parentOrigin);
}

/// The bone's own frame changed: B is not nothing.
bool OwnChanges(const wfd::BoneMapping& m) {
    return Turns(m.frame) || Moves(m.origin) || m.scale != m.unit;
}

const wfd::BoneMapping* MappingOf(const wfd::BoneMap& map, const std::string& bone) {
    for (const wfd::BoneMapping& m : map.bones)
        if (m.from == bone)
            return &m;
    return nullptr;
}

struct Plan {
    wfd::BoneMap map;
    RigFit fit;
};

Plan PlanOf(const wfd::Document& document, const BindModel& before, const BindModel& after, bool own) {
    Plan plan;
    if (!document.rig)
        return plan;
    const wfd::Rig& rig = *document.rig;
    const Matching match(before, after);
    plan.map = MapOf(before, after, match, own, own ? wfd::MovedFrames::KeepFace : wfd::MovedFrames::KeepRig);
    // What would be carried were the actor the model's own: what a shipped one
    // turns with.
    std::optional<wfd::BoneMap> facing;
    if (!own)
        facing = MapOf(before, after, match, true, wfd::MovedFrames::KeepFace);
    std::set<std::string> rigBones;
    for (const wfd::Bone& bone : rig.bones)
        rigBones.insert(bone.name);

    for (const wfd::Bone& bone : rig.bones) {
        BoneFit out;
        out.bone = bone.name;
        const wfd::BoneMapping* m = MappingOf(plan.map, bone.name);
        if (!m) {
            out.missing = true;
            plan.fit.bones.push_back(std::move(out));
            continue;
        }
        if (m->to != m->from) {
            out.renamed = true;
            out.renamedTo = m->to;
        }
        out.parentLost = std::any_of(m->left.begin(), m->left.end(),
                                     [&](const std::string& name) { return rigBones.count(name) != 0; });
        // Not in the model it was fitted to: there is no frame to carry it from.
        const u32 b = before.Find(m->from);
        const u32 a = after.Find(m->to);
        if (b != kNoNode && a != kNoNode) {
            const u32 oldParent = before.nodes[b].parent;
            const u32 newParent = after.nodes[a].parent;
            const bool same = oldParent >= before.nodes.size()
                                  ? newParent >= after.nodes.size()
                                  : match.toAfter[oldParent] != kNoNode && match.toAfter[oldParent] == newParent;
            // Two frames that coincide (a helper at its parent's bind) leave
            // nothing to carry.
            if (!same && (ParentChanges(*m) || out.parentLost)) {
                out.reparented = true;
                out.oldParent = oldParent < before.nodes.size() ? before.nodes[oldParent].name : std::string();
                out.newParent = newParent < after.nodes.size() ? after.nodes[newParent].name : std::string();
            }
            if (own) {
                out.rebound = OwnChanges(*m) || (same && ParentChanges(*m));
            } else if (const wfd::BoneMapping* f = MappingOf(*facing, bone.name)) {
                out.turnsWithBone = OwnChanges(*f) || (same && ParentChanges(*f));
            }
        }
        out.exact = !out.parentLost;
        plan.fit.bones.push_back(std::move(out));
    }

    // What FrostFace says plays differently, bone by bone.
    if (plan.fit.Fits())
        return plan;
    const wfd::CarryResult carried = wfd::carryToModel(document, plan.map);
    for (const wfd::ReportEntry& entry : carried.report.entries) {
        if (entry.kind != wfd::ReportKind::PlaysDifferently)
            continue;
        for (BoneFit& fit : plan.fit.bones)
            if (entry.record == "rig/bones/" + fit.bone)
                fit.exact = false;
    }
    return plan;
}

std::optional<std::vector<std::string>> BonesOf(const wfd::ImportResult& imported) {
    if (!imported.document || !imported.document->rig)
        return std::nullopt;
    std::vector<std::string> bones;
    for (const wfd::Bone& bone : imported.document->rig->bones)
        bones.push_back(bone.name);
    return bones;
}

template <class Pred>
u32 CountOf(const std::vector<BoneFit>& bones, Pred pred) {
    return static_cast<u32>(std::count_if(bones.begin(), bones.end(), pred));
}

/// What @p report says beside a refusal, as a log's lines, into @p notes.
void NoteReport(const wfd::Report& report, std::vector<std::string>& notes, usize& more) {
    for (const wfd::ReportEntry& entry : report.entries) {
        if (entry.kind == wfd::ReportKind::Refused)
            continue;
        if (notes.size() < kNotesShown)
            notes.push_back(entry.record.empty() ? entry.message : entry.record + ": " + entry.message);
        else
            ++more;
    }
}

bool HasLines(const wfd::Document& document) {
    return std::any_of(document.groups.begin(), document.groups.end(),
                       [](const wfd::Group& group) { return !group.lines.empty(); });
}

/// The nodes of @p model that hang under one @p rig names and are not named
/// themselves, each the first of its name.
std::vector<u32> BranchesOf(const wfd::Rig& rig, const BindModel& model) {
    std::set<std::string> named;
    for (const wfd::Bone& bone : rig.bones)
        named.insert(bone.name);
    std::vector<u32> branches;
    std::vector<bool> moved(model.nodes.size(), false);
    for (u32 n = 0; n < model.nodes.size(); ++n) {
        const BindNode& node = model.nodes[n];
        const bool first = model.Find(node.name) == n;
        const bool names = first && named.count(node.name) != 0;
        moved[n] = names || (node.parent < n && moved[node.parent]);
        if (moved[n] && first && !names)
            branches.push_back(n);
    }
    return branches;
}

/// Names in @p document's rig, at the pose they stand in unkeyed, the bones of
/// @p before that hang under one it already names: StarCraft II moves a posed
/// bone's whole branch, Warcraft III only the bones its actor names. Only those
/// @p after can bind, since the game plays nothing once one is not found.
/// Returns their names.
std::vector<std::string> NameBranches(wfd::Document& document, const BindModel& before, const BindModel& after) {
    std::vector<std::string> added;
    for (const u32 n : BranchesOf(*document.rig, before)) {
        const BindNode& node = before.nodes[n];
        // The game cuts an actor's bone name through its last ':'.
        const u32 a = after.Find(node.name);
        if (!node.unkeyed || a == kNoNode || !after.nodes[a].nameable || node.name.find(':') != std::string::npos)
            continue;
        const BoneLocal& local = *node.unkeyed;
        wfd::Bone bone;
        bone.name = node.name;
        bone.rest.position = {local.position.x, local.position.y, local.position.z};
        bone.rest.rotation = {local.rotation.x, local.rotation.y, local.rotation.z, local.rotation.w};
        bone.rest.scale = {local.scale.x, local.scale.y, local.scale.z};
        document.rig->bones.push_back(std::move(bone));
        added.push_back(node.name);
    }
    return added;
}

/// Names in @p document's rig the `_stretch` bone an export put over one it
/// names (`RetargetSkeleton`, for a bone that shears), and stands it in
/// @p before at the node it hangs from. The body keys it, and Warcraft III
/// hangs a face's bone from its parent as the body left it. Returns those
/// @p after holds as no bone, which cannot be named.
std::vector<std::string> NameStretches(wfd::Document& document, BindModel& before, const BindModel& after) {
    std::vector<std::string> refused;
    const usize named = document.rig->bones.size();
    for (usize i = 0; i < named; ++i) {
        const wfd::Bone& bone = document.rig->bones[i];
        const u32 b = before.Find(bone.name);
        const u32 a = after.Find(bone.name);
        if (b == kNoNode || a == kNoNode || after.nodes[a].parent == kNoNode)
            continue;
        const BindNode& over = after.nodes[after.nodes[a].parent];
        if (over.name != bone.name + "_stretch" || before.Find(over.name) != kNoNode)
            continue;
        if (!over.nameable) {
            refused.push_back(bone.name);
            continue;
        }
        wfd::Bone stretch;
        stretch.name = over.name;
        stretch.weight = bone.weight;
        stretch.weightControl = bone.weightControl;

        BindNode node;
        node.name = over.name;
        node.parent = before.nodes[b].parent;
        node.bind = node.parent != kNoNode ? before.nodes[node.parent].bind : before.space;
        for (BindNode& other : before.nodes)
            if (other.parent != kNoNode && other.parent >= b)
                ++other.parent;
        before.nodes[b].parent = b;
        before.nodes.insert(before.nodes.begin() + b, std::move(node));
        document.rig->bones.push_back(std::move(stretch));
    }
    return refused;
}

/// @p names in a log's line, the ones past a few counted.
std::string ListOf(const std::vector<std::string>& names) {
    constexpr usize kShown = 6;
    std::string list;
    for (usize i = 0; i < names.size() && i < kShown; ++i)
        list += (i == 0 ? "" : ", ") + names[i];
    return names.size() > kShown ? list + " and " + std::to_string(names.size() - kShown) + " more" : list;
}

/// @p name without its extension: FrostFace names a set after its group.
std::string StemOf(std::string_view name) {
    const usize dot = name.find('.');
    return std::string(name.substr(0, dot));
}

} // namespace

bool RigFit::Fits() const {
    return std::none_of(bones.begin(), bones.end(), [](const BoneFit& b) { return b.Changes(); });
}

u32 RigFit::Missing() const {
    return CountOf(bones, [](const BoneFit& b) { return b.missing; });
}

u32 RigFit::Renamed() const {
    return CountOf(bones, [](const BoneFit& b) { return b.renamed; });
}

u32 RigFit::Reparented() const {
    return CountOf(bones, [](const BoneFit& b) { return b.reparented; });
}

u32 RigFit::Rebound() const {
    return CountOf(bones, [](const BoneFit& b) { return b.rebound; });
}

u32 RigFit::TurnsWithBones() const {
    return CountOf(bones, [](const BoneFit& b) { return b.turnsWithBone; });
}

u32 RigFit::Inexact() const {
    return CountOf(bones, [](const BoneFit& b) { return (b.reparented || b.rebound) && !b.exact; });
}

RigFit PlanFit(const FaceRigFile& rig, const BindModel& before, const BindModel& after, bool own) {
    return rig.document ? PlanOf(*rig.document, before, after, own).fit : RigFit{};
}

std::optional<Refitted> RefitActor(const FaceRigFile& rig, const BindModel& before, const BindModel& after, bool own,
                                   std::string* error) {
    std::optional<WrittenFace> written = WriteFace(rig, before, after, own, FaceTarget::Warcraft3, "actor", error);
    if (!written)
        return std::nullopt;
    return Refitted{std::move(written->files.front().bytes), std::move(written->fit)};
}

FrameGame FramesOf(const FaceRigFile& rig) {
    return rig.document && rig.document->rig && rig.document->rig->playback.space == wfd::Space::Trs
               ? FrameGame::StarCraft2
               : FrameGame::Warcraft3;
}

std::optional<WrittenFace> WriteFace(const FaceRigFile& rig, const BindModel& madeFor, const BindModel& after,
                                     bool own, FaceTarget target, std::string_view stem, std::string* error) {
    const auto fail = [&](std::string why) -> std::optional<WrittenFace> {
        if (error)
            *error = std::move(why);
        return std::nullopt;
    };
    if (!rig.document || !rig.document->rig)
        return fail("no rig");
    // Into the other game's frames the face is carried, whosever it is: the
    // other model's frames are not the ones its rig is in.
    const FrameGame frames = FramesOf(rig);
    const bool crosses = (target == FaceTarget::Warcraft3 && frames != FrameGame::Warcraft3) ||
                         (target == FaceTarget::StarCraft2 && frames != FrameGame::StarCraft2);
    wfd::Document source = *rig.document;
    BindModel before = madeFor;
    std::vector<std::string> branches, astray;
    if (crosses && target == FaceTarget::Warcraft3) {
        branches = NameBranches(source, before, after);
        astray = NameStretches(source, before, after);
    }
    Plan plan = PlanOf(source, before, after, own || crosses);
    const wfd::CarryResult carried = wfd::carryToModel(source, plan.map);
    if (!carried.document)
        return fail(FirstRefusal(carried.report));
    WrittenFace out;
    if (!branches.empty())
        out.notes.push_back("named with the face, so that they move with it, and held still while a line plays: " +
                            ListOf(branches));
    if (!astray.empty())
        out.notes.push_back("may stray while a line plays over an animation, the helper that stretches each being no bone: " +
                            ListOf(astray));
    out.fit = std::move(plan.fit);
    usize more = 0;
    NoteReport(carried.report, out.notes, more);
    const std::string base(stem);

    if (target == FaceTarget::Wfd) {
        wfd::Document document = *carried.document;
        document.generator = "WhiteoutFlakes";
        wfd::Writer writer;
        std::vector<u8> bytes = writer.write(document, wfd::Encoding::Binary);
        if (bytes.empty())
            return fail(writer.hasIssues() ? writer.getIssues().front() : std::string("not written"));
        out.files.push_back({base + ".wfd", std::move(bytes)});
    } else {
        wfd::ExportOptions options;
        // Warcraft III plays the lines of sets, not an actor's own.
        options.groupsAsSets = target == FaceTarget::Warcraft3 && HasLines(*carried.document);
        const wfd::ExportResult exported = wfd::exportToGame(
            *carried.document, target == FaceTarget::Warcraft3 ? wfd::Game::Warcraft3 : wfd::Game::StarCraft2,
            options);
        if (exported.files.empty())
            return fail(exported.report.refused() ? FirstRefusal(exported.report) : std::string("nothing written"));
        NoteReport(exported.report, out.notes, more);
        // The model stores the actor by the name the game falls back to, as
        // shipped models do; the sets keep their groups' names.
        for (const wfd::ExportedFile& file : exported.files) {
            switch (file.kind) {
            case wfd::GameFile::Warcraft3Actor:
                out.files.insert(out.files.begin(), {base + ".facefx", file.bytes});
                break;
            case wfd::GameFile::StarCraft2Actor:
                out.files.insert(out.files.begin(), {base + ".fxa", file.bytes});
                break;
            case wfd::GameFile::Warcraft3AnimSet:
                out.files.push_back({base + "_" + StemOf(file.name) + ".animset", file.bytes});
                break;
            case wfd::GameFile::StarCraft2AnimSet:
                out.files.push_back({base + "_" + StemOf(file.name) + ".fxe", file.bytes});
                break;
            }
        }
    }
    if (more != 0)
        out.notes.push_back("and " + std::to_string(more) + " more");
    return out;
}

std::vector<std::string> BonesOfFace(const FaceRigFile& rig, const BindModel& model) {
    std::vector<std::string> names;
    if (!rig.document || !rig.document->rig)
        return names;
    // What a face's bone hangs from holds the face: all under it stays.
    std::vector<bool> holds(model.nodes.size(), false);
    for (const wfd::Bone& bone : rig.document->rig->bones) {
        names.push_back(bone.name);
        if (const u32 n = model.Find(bone.name); n != kNoNode) {
            holds[n] = true;
            if (model.nodes[n].parent != kNoNode)
                holds[model.nodes[n].parent] = true;
        }
    }
    const std::set<std::string> named(names.begin(), names.end());
    for (u32 n = 0; n < model.nodes.size(); ++n) {
        const BindNode& node = model.nodes[n];
        if (node.parent >= n || !holds[node.parent])
            continue;
        holds[n] = true;
        if (named.count(node.name) == 0)
            names.push_back(node.name);
    }
    return names;
}

std::vector<BoneRest> RestsOf(const FaceRigFile& rig) {
    std::vector<BoneRest> rests;
    if (rig.document && rig.document->rig)
        for (const wfd::Bone& bone : rig.document->rig->bones)
            rests.push_back({bone.name, ToFrame(bone.rest)});
    return rests;
}

RigSummary Summarize(const FaceRigFile& rig) {
    RigSummary out;
    if (!rig.document || !rig.document->rig)
        return out;
    const wfd::Rig& r = *rig.document->rig;
    out.name = r.name;
    for (const wfd::Bone& bone : r.bones)
        out.bones.push_back(bone.name);
    out.controls = r.controls.size();
    out.poses = r.poses.size();
    for (const wfd::Group& group : rig.document->groups)
        for (const wfd::Line& line : group.lines)
            out.lines.push_back(line.name);
    for (const wfd::Map& map : r.maps)
        out.maps.push_back(map.vocabulary);
    return out;
}

std::optional<std::vector<std::string>> ActorBones(std::span<const u8> bytes, std::string_view path) {
    const std::optional<wfd::GameFile> kind = wfd::gameFileFromPath(std::string(path));
    if (!kind)
        return std::nullopt;
    return BonesOf(wfd::importGameFile(bytes, *kind));
}

std::optional<std::vector<std::string>> Warcraft3ActorBones(io::IContentProvider& provider,
                                                            std::string_view storedPath,
                                                            const std::filesystem::path& folder) {
    if (storedPath.empty())
        return std::nullopt;
    if (IsWfdPath(storedPath)) {
        if (folder.empty())
            return std::nullopt;
        const std::shared_ptr<const FaceRigFile> rig = ReadWfdRig(folder / io::FsPathFromUtf8(storedPath), nullptr);
        if (!rig || !rig->document || !rig->document->rig)
            return std::nullopt;
        std::vector<std::string> bones;
        for (const wfd::Bone& bone : rig->document->rig->bones)
            bones.push_back(bone.name);
        return bones;
    }
    // The first that opens is the one the game takes, read or not.
    for (const std::string& path : Warcraft3RigCandidates(storedPath))
        if (const std::optional<std::vector<u8>> bytes = provider.ReadFile(path))
            return ActorBones(*bytes, path);
    return std::nullopt;
}

std::function<std::optional<std::vector<std::string>>(const models::wem::Document&, u32)>
BoundBonesThrough(io::IContentProvider& provider, std::filesystem::path folder) {
    return [&provider, folder = std::move(folder)](const models::wem::Document& document, u32 model) {
        return Warcraft3ActorBones(provider, models::wem::FaceFxActorPath(document.models[model]), folder);
    };
}

} // namespace whiteout::flakes::face
