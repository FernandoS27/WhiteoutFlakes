#include "edit/portrait.h"

#include "whiteout/flakes/util/path_utf8.h"

#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/geometry/skin.h>
#include <whiteout/models/wem/nodes/node.h>
#include <whiteout/models/wem/nodes/remove.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <limits>
#include <numeric>
#include <string>
#include <utility>
#include <variant>

namespace whiteout::flakes::edit {

namespace {

/// Half a full frame's diagonal, in millimetres.
constexpr f32 kHalfFrameDiagonal = 21.6333f;
constexpr f32 kMaxPitch = 1.55f;

std::string Lower(std::string_view text) {
    std::string out(text);
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

/// The aspect's stretch on the stored angle (`GxuXformCreateProjection`).
f32 Stretch() {
    return std::sqrt(1.0f + kPortraitAspect * kPortraitAspect);
}

bool SameCamera(const wem::Node& a, const wem::Node& b) {
    const auto* pa = std::get_if<wem::CameraPayload>(&a.payload);
    const auto* pb = std::get_if<wem::CameraPayload>(&b.payload);
    if (!pa || !pb)
        return false;
    const auto same = [](const Vector3f& x, const Vector3f& y) { return x.x == y.x && x.y == y.y && x.z == y.z; };
    const Quaternion& qa = a.local.rotation;
    const Quaternion& qb = b.local.rotation;
    return a.name == b.name && same(a.local.translation, b.local.translation) && same(a.pivot, b.pivot) &&
           qa.x == qb.x && qa.y == qb.y && qa.z == qb.z && qa.w == qb.w && same(pa->target, pb->target) &&
           pa->fov == pb->fov && pa->nearClip == pb->nearClip && pa->farClip == pb->farClip;
}

i64 PlaceOf(const wem::NodeTree& tree, u32 node) {
    return tree.nodes[node].native.value(wem::kNodeM3Place, (i64{1} << 32) + node);
}

/// The axes `renderer::Camera` squares a view down @p forward to: right across
/// it and level, up square to both.
void LevelAxes(const Vector3f& forward, Vector3f& right, Vector3f& up) {
    right = ::whiteout::cross(forward, Vector3f{0, 0, 1});
    if (right.length_squared() < 1e-6f)
        right = ::whiteout::cross(forward, Vector3f{1, 0, 0});
    right = right.normalized();
    up = ::whiteout::cross(right, forward).normalized();
}

/// The rows a frame looking down @p forward with @p up stands on, as a
/// rotation of row vectors: forward, up, and the third square to both.
Matrix44f RowsOf(const Vector3f& forward, const Vector3f& up) {
    const Vector3f rows[3] = {forward, up, ::whiteout::cross(forward, up)};
    Matrix44f m = Matrix44f::identity();
    for (i32 r = 0; r < 3; ++r)
        for (i32 c = 0; c < 3; ++c)
            m.data[r][c] = rows[r].data[c];
    return m;
}

} // namespace

f32 PortraitVerticalFov(f32 fov) {
    return fov / Stretch();
}

f32 ViewVerticalFov(f32 frameVerticalFov, f32 share) {
    if (!(share > 0.0f))
        return frameVerticalFov;
    return 2.0f * std::atan(std::tan(0.5f * frameVerticalFov) / share);
}

f32 CameraFovForFrame(f32 viewVerticalFov, f32 share) {
    return 2.0f * std::atan(std::tan(0.5f * viewVerticalFov) * share) * Stretch();
}

f32 FocalLengthOf(f32 fov) {
    const f32 halfDiagonal = std::tan(0.5f * PortraitVerticalFov(fov)) * Stretch();
    return halfDiagonal > 0.0f ? kHalfFrameDiagonal / halfDiagonal : 0.0f;
}

f32 FovOfFocalLength(f32 millimetres) {
    if (!(millimetres > 0.0f))
        return 0.0f;
    return 2.0f * std::atan(kHalfFrameDiagonal / (millimetres * Stretch())) * Stretch();
}

PortraitFrame PortraitFrameOf(wem::ProfileId profile) {
    PortraitFrame frame;
    if (profile == wem::ProfileId::Sc2) {
        frame = {152.0f, 232.0f, false};
    } else if (profile == wem::ProfileId::Heroes) {
        frame = {196.0f, 186.0f, false};
    }
    return frame;
}

f32 FrameVerticalFov(wem::ProfileId profile, const wem::CameraPayload& camera, f32 fov) {
    const PortraitFrame frame = PortraitFrameOf(profile);
    if (frame.scalesAngle)
        return PortraitVerticalFov(fov);
    return VerticalFovOf(CameraConventionOf(profile), camera, fov, frame.Aspect());
}

f32 FrameStoredFov(wem::ProfileId profile, const wem::CameraPayload& camera, f32 vertical) {
    const PortraitFrame frame = PortraitFrameOf(profile);
    if (frame.scalesAngle)
        return vertical * Stretch();
    const CameraConvention convention = CameraConventionOf(profile);
    // Measured across the frame where the record does not say vertical.
    if (VerticalFovOf(convention, camera, 1.0f, 2.0f) != 1.0f)
        return 2.0f * std::atan(std::tan(0.5f * vertical) * frame.Aspect());
    return vertical;
}

f32 FrameFocalLength(wem::ProfileId profile, const wem::CameraPayload& camera, f32 fov) {
    const PortraitFrame frame = PortraitFrameOf(profile);
    const f32 diagonal = std::sqrt(1.0f + frame.Aspect() * frame.Aspect());
    const f32 halfDiagonal = std::tan(0.5f * FrameVerticalFov(profile, camera, fov)) * diagonal;
    return halfDiagonal > 0.0f ? kHalfFrameDiagonal / halfDiagonal : 0.0f;
}

f32 FrameFovOfFocalLength(wem::ProfileId profile, const wem::CameraPayload& camera, f32 millimetres) {
    if (!(millimetres > 0.0f))
        return 0.0f;
    const PortraitFrame frame = PortraitFrameOf(profile);
    const f32 diagonal = std::sqrt(1.0f + frame.Aspect() * frame.Aspect());
    return FrameStoredFov(profile, camera, 2.0f * std::atan(kHalfFrameDiagonal / (millimetres * diagonal)));
}

std::vector<u32> CameraNodes(const wem::NodeTree& tree, wem::ProfileId profile) {
    std::vector<u32> cameras;
    for (u32 i = 0; i < tree.size(); ++i) {
        const wem::Node& node = tree.nodes[i];
        if (!node.removed && node.kind == wem::NodeKind::Camera &&
            (profile == wem::ProfileId::Count || wem::HasProfile(node.profiles, profile)))
            cameras.push_back(i);
    }
    if (wem::IsStarCraft(profile))
        std::stable_sort(cameras.begin(), cameras.end(),
                         [&](u32 a, u32 b) { return PlaceOf(tree, a) < PlaceOf(tree, b); });
    return cameras;
}

CameraAim AimOf(const wem::Node& camera) {
    CameraAim aim;
    aim.eye = camera.local.translation;
    if (const auto* payload = std::get_if<wem::CameraPayload>(&camera.payload))
        aim.target = payload->target;
    return aim;
}

wem::Node Aimed(wem::Node camera, const CameraAim& aim) {
    camera.local.translation = aim.eye;
    camera.pivot = aim.eye;
    if (auto* payload = std::get_if<wem::CameraPayload>(&camera.payload))
        payload->target = aim.target;
    return camera;
}

CameraAim AimOf(const wem::Node& camera, wem::ProfileId profile, const Vector3f& subject) {
    const CameraConvention convention = CameraConventionOf(profile);
    if (convention.aimsAtTarget)
        return AimOf(camera);
    // A root, so its local is where it stands and how it is turned.
    const Matrix44f frame = wem::ToMatrix(camera.local);
    CameraAim aim;
    aim.eye = camera.local.translation;
    Vector3f forward = ::whiteout::transform_normal(convention.forward, frame);
    forward = forward.length_squared() > 1e-12f ? forward.normalized() : Vector3f{1, 0, 0};
    Vector3f right, level;
    LevelAxes(forward, right, level);
    const Vector3f up = ::whiteout::transform_normal(convention.up, frame);
    aim.roll = std::atan2(-up.dot(right), up.dot(level));
    const f32 along = (subject - aim.eye).dot(forward);
    aim.target = aim.eye + forward * (along > 1e-3f ? along : std::max((subject - aim.eye).length(), 1e-3f));
    return aim;
}

wem::Node Aimed(wem::Node camera, const CameraAim& aim, wem::ProfileId profile) {
    const CameraConvention convention = CameraConventionOf(profile);
    if (convention.aimsAtTarget)
        return Aimed(std::move(camera), aim);
    camera.local.translation = aim.eye;
    camera.pivot = aim.eye;
    const Vector3f toward = aim.target - aim.eye;
    if (toward.length_squared() < 1e-12f)
        return camera;
    // Turned so that its own axes run where the view does, its roll kept.
    const Vector3f forward = toward.normalized();
    Vector3f right, level;
    LevelAxes(forward, right, level);
    const Vector3f up = level * std::cos(aim.roll) - right * std::sin(aim.roll);
    const Matrix44f turn = RowsOf(convention.forward, convention.up).transpose() * RowsOf(forward, up);
    camera.local.rotation = wem::FromMatrix(turn).rotation.normalized();
    return camera;
}

wem::Node InModel(const wem::NodeTree& tree, u32 node, const wem::Node& shown) {
    if (node >= tree.size() || PlaceableCamera(tree, node))
        return shown;
    wem::Node placed = shown;
    placed.local = tree.worldBind(node);
    placed.parent = wem::kInvalidNode;
    return placed;
}

bool CameraAnimated(const wem::Model& model, u32 node) {
    for (const wem::AnimChannel& channel : model.animChannels.channels) {
        const wem::TrackTarget& target = channel.target;
        if (target.kind == wem::TrackTarget::Kind::Node && target.node == node &&
            (target.channel == wem::Channel::Translation || target.channel == wem::Channel::Target ||
             target.channel == wem::Channel::Rotation || target.channel == wem::Channel::Roll))
            return true;
    }
    return false;
}

bool PlaceableCamera(const wem::NodeTree& tree, u32 node) {
    if (node >= tree.size())
        return false;
    const wem::Node& camera = tree.nodes[node];
    if (camera.removed || camera.kind != wem::NodeKind::Camera || camera.parent != wem::kInvalidNode)
        return false;
    for (const wem::Node& other : tree.nodes)
        if (!other.removed && other.parent == node)
            return false;
    return true;
}

PortraitCameraEdit SetCamera(wem::NodeTree& tree, u32 node, wem::Node value) {
    if (!PlaceableCamera(tree, node))
        return {};
    wem::Node& camera = tree.nodes[node];
    // Only what the tool sets: never where it hangs or what it is.
    value.parent = camera.parent;
    value.kind = camera.kind;
    if (SameCamera(camera, value))
        return {};
    PortraitCameraEdit edit;
    edit.node = node;
    edit.before = camera;
    camera = std::move(value);
    edit.after = camera;
    return edit;
}

bool MakePortraitCamera(wem::Document& document, u32 model, u32 node, wem::ProfileId profile) {
    if (model >= document.models.size())
        return false;
    wem::Model& target = document.models[model];
    wem::NodeTree& tree = target.nodes;
    const std::vector<u32> cameras = CameraNodes(tree, profile);
    if (cameras.empty() || cameras.front() == node || !PlaceableCamera(tree, node) ||
        !PlaceableCamera(tree, cameras.front()))
        return false;
    const u32 first = cameras.front();
    // An `.m3` writes its records in their places' order: the two trade those.
    if (wem::IsStarCraft(profile)) {
        const i64 was = PlaceOf(tree, first);
        tree.nodes[first].native.set(wem::kNodeM3Place, PlaceOf(tree, node));
        tree.nodes[node].native.set(wem::kNodeM3Place, was);
        return true;
    }
    std::swap(tree.nodes[first], tree.nodes[node]);
    tree.invalidateHierarchy();

    std::vector<u32> remap(tree.size());
    std::iota(remap.begin(), remap.end(), 0u);
    std::swap(remap[first], remap[node]);
    wem::NodeReferencers referencers;
    referencers.meshes = std::span<wem::Mesh>(target.meshes);
    referencers.channels = &target.animChannels;
    referencers.stages = &target.poseStages;
    referencers.physics = &target.physics;
    referencers.poses = &target.poses;
    wem::Diagnostics diagnostics;
    wem::RemapNodeReferencers(tree, remap, referencers, diagnostics);
    for (wem::Clip& clip : document.clips) {
        if (clip.model != model)
            continue;
        for (wem::ClipEvent& event : clip.events)
            if (event.node < remap.size())
                event.node = remap[event.node];
        wem::RemapClipWorldNodes(clip, remap);
    }
    return true;
}

std::filesystem::path PortraitSiblingOf(const std::filesystem::path& model) {
    const std::string stem = Lower(io::PathToUtf8(model.stem()));
    constexpr std::string_view kSuffix = "_portrait";
    if (model.empty() || (stem.size() >= kSuffix.size() && stem.ends_with(kSuffix)))
        return {};
    std::error_code error;
    for (const char* suffix : {"_Portrait", "_portrait"})
        for (const char* ext : {".mdx", ".mdl"}) {
            std::filesystem::path sibling = model.parent_path() / model.stem();
            sibling += suffix;
            sibling += ext;
            if (std::filesystem::exists(sibling, error))
                return sibling;
        }
    return {};
}

namespace {

/// @p name's words, lower case, split where the game's tokenizer splits.
std::vector<std::string> Words(std::string_view name) {
    std::vector<std::string> words;
    std::string word;
    for (const char c : name) {
        if (std::isalnum(static_cast<unsigned char>(c))) {
            word.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
        } else if (!word.empty()) {
            words.push_back(std::move(word));
            word.clear();
        }
    }
    if (!word.empty())
        words.push_back(std::move(word));
    return words;
}

/// The best of @p names by @p rank, the first on a tie; -1 when none ranks.
i32 Best(std::span<const std::string> names, i32 (*rank)(const std::vector<std::string>&)) {
    i32 best = -1;
    i32 bestRank = 0;
    for (usize i = 0; i < names.size(); ++i) {
        const i32 r = rank(Words(names[i]));
        if (r > bestRank) {
            bestRank = r;
            best = static_cast<i32>(i);
        }
    }
    return best;
}

bool Has(const std::vector<std::string>& words, std::string_view word) {
    return std::find(words.begin(), words.end(), word) != words.end();
}

} // namespace

i32 PortraitSequenceOf(std::span<const std::string> names, wem::ProfileId profile) {
    if (wem::IsStarCraft(profile))
        return Best(names, [](const std::vector<std::string>& words) -> i32 {
            if (words.empty() || Has(words, "talk"))
                return 0;
            if (words.front() == "stand")
                return words.size() == 1 ? 4 : 2;
            if (words.front() == "portrait" && Has(words, "stand"))
                return words.size() == 2 ? 3 : 1;
            return 0;
        });
    return Best(names, [](const std::vector<std::string>& words) -> i32 {
        if (words.empty())
            return 0;
        if (words.front() == "portrait")
            return words.size() == 1 ? 4 : Has(words, "talk") ? 0 : 3;
        if (words.front() == "stand")
            return words.size() == 1 ? 2 : 1;
        return 0;
    });
}

i32 PortraitTalkSequenceOf(std::span<const std::string> names, wem::ProfileId profile) {
    if (wem::IsStarCraft(profile))
        return Best(names, [](const std::vector<std::string>& words) -> i32 {
            if (words.empty() || !Has(words, "talk"))
                return 0;
            if (words.front() == "talk")
                return words.size() == 1 ? 3 : 2;
            return words.front() == "portrait" ? 1 : 0;
        });
    return Best(names, [](const std::vector<std::string>& words) -> i32 {
        return !words.empty() && words.front() == "portrait" && Has(words, "talk") ? 1 : 0;
    });
}

Vector3f FrontOf(wem::CoordSpace space) {
    return space == wem::CoordSpace::Sc2 ? Vector3f{0, -1, 0} : Vector3f{1, 0, 0};
}

PortraitSubject SubjectOf(const wem::Model& model) {
    PortraitSubject subject;
    f32 lo = std::numeric_limits<f32>::max();
    f32 hi = -lo;
    Vector3f sum{0, 0, 0};
    usize count = 0;
    for (const wem::Mesh& mesh : model.meshes) {
        for (const Vector3f& p :
             mesh.attributes.get<const Vector3f>(wem::geom::names::kPosition, wem::geom::Domain::Vertex)) {
            lo = std::min(lo, p.z);
            hi = std::max(hi, p.z);
            sum = sum + p;
            ++count;
        }
    }
    if (count > 0) {
        subject.top = hi;
        subject.height = hi - lo;
        subject.head = sum * (1.0f / static_cast<f32>(count));
        subject.head.z = hi - 0.15f * subject.height;
    }

    // Best first: the attachment the game hangs head effects on, a bone named
    // for it, then anything naming a head that is not the slot above it.
    const wem::NodeTree& tree = model.nodes;
    i32 best = 0;
    u32 named = wem::kInvalidNode;
    for (u32 n = 0; n < tree.size(); ++n) {
        const wem::Node& node = tree.nodes[n];
        if (node.removed)
            continue;
        const std::string name = Lower(node.name);
        i32 rank = 0;
        if (node.kind == wem::NodeKind::Attachment && name == "head ref")
            rank = 4;
        else if (name == "head" || name == "bone_head")
            rank = 3;
        else if (name.find("head") != std::string::npos && name.find("overhead") == std::string::npos)
            rank = node.kind == wem::NodeKind::Bone ? 2 : 1;
        if (rank > best) {
            best = rank;
            named = n;
        }
    }
    if (named == wem::kInvalidNode)
        return subject;
    subject.head = tree.nodes[named].pivot;
    subject.named = true;

    // The bone it is, or hangs from, and the vertices that bone moves most.
    u32 bone = named;
    if (tree.nodes[bone].kind != wem::NodeKind::Bone && tree.nodes[bone].parent < tree.size())
        bone = tree.nodes[bone].parent;
    Vector3f low{std::numeric_limits<f32>::max(), std::numeric_limits<f32>::max(), std::numeric_limits<f32>::max()};
    Vector3f high = low * -1.0f;
    for (const wem::Mesh& mesh : model.meshes) {
        const std::span<const Vector3f> positions =
            mesh.attributes.get<const Vector3f>(wem::geom::names::kPosition, wem::geom::Domain::Vertex);
        const u32 skinned = std::min<u32>(mesh.skin.vertexCount(), static_cast<u32>(positions.size()));
        for (u32 v = 0; v < skinned; ++v) {
            const std::span<const wem::geom::Influence> influences = mesh.skin.forVertex(v);
            if (influences.empty() || influences.front().bone != bone)
                continue;
            const Vector3f& p = positions[v];
            low = Vector3f{std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)};
            high = Vector3f{std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)};
        }
    }
    if (low.z < high.z) {
        subject.headCentre = (low + high) * 0.5f;
        subject.headHeight = high.z - low.z;
    }
    return subject;
}

Vector3f PortraitLookPoint(const wem::Model& model) {
    const PortraitSubject subject = SubjectOf(model);
    return subject.headHeight > 0.0f ? subject.headCentre : subject.head;
}

const char* PortraitCameraName(wem::ProfileId profile) {
    return profile == wem::ProfileId::Heroes ? "Portrait_Camera" : "CameraPortrait";
}

PortraitShot DefaultPortraitShot(const wem::Model& model, wem::CoordSpace space, f32 fov, f32 vertical, f32 unit) {
    const PortraitSubject subject = SubjectOf(model);
    const f32 height = subject.height > 0.0f ? subject.height : 100.0f * unit;
    Vector3f target = subject.head;
    f32 half = 0.0f;
    if (subject.headHeight > 0.0f) {
        // The head half the frame, the shoulders below it.
        target = subject.headCentre;
        half = subject.headHeight;
    } else if (subject.named) {
        // A unit stands on the origin: a third of the head's height is about
        // its head and shoulders, whatever else the file holds.
        half = 0.3f * std::max(subject.head.z, 1.0f);
    } else {
        if (subject.height <= 0.0f)
            target = Vector3f{0, 0, 0.85f * height};
        const f32 above = subject.height > 0.0f ? subject.top - target.z : 0.0f;
        half = std::max(0.15f * height, 1.5f * above);
    }
    const f32 distance = half / std::tan(0.5f * (vertical > 0.0f ? vertical : PortraitVerticalFov(fov)));

    PortraitShot shot;
    shot.aim.target = target;
    shot.aim.eye = target + FrontOf(space) * distance;
    shot.fov = fov;
    // The game's own new camera clips at 8 and 1000; a small model or a far
    // shot widens them.
    shot.nearClip = std::min(8.0f * unit, std::max(distance * 0.05f, 0.01f * unit));
    shot.farClip = std::max(1000.0f * unit, 4.0f * (distance + height));
    return shot;
}

CameraAim OrbitAim(const CameraAim& aim, f32 yaw, f32 pitch) {
    const Vector3f back = aim.eye - aim.target;
    const f32 d = back.length();
    if (d < 1e-6f)
        return aim;
    const f32 yaw0 = std::atan2(back.y, back.x);
    const f32 pitch0 = std::asin(std::clamp(back.z / d, -1.0f, 1.0f));
    const f32 y = yaw0 + yaw;
    const f32 p = std::clamp(pitch0 + pitch, -kMaxPitch, kMaxPitch);
    CameraAim out = aim;
    out.eye = aim.target + Vector3f{std::cos(p) * std::cos(y), std::cos(p) * std::sin(y), std::sin(p)} * d;
    return out;
}

CameraAim DollyAim(const CameraAim& aim, f32 factor, f32 minDistance) {
    const Vector3f back = aim.eye - aim.target;
    const f32 d = back.length();
    if (d < 1e-6f || !(factor > 0.0f))
        return aim;
    CameraAim out = aim;
    out.eye = aim.target + back * (std::max(d * factor, minDistance) / d);
    return out;
}

} // namespace whiteout::flakes::edit
