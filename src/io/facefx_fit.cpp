#include "facefx_fit.h"

#include "facefx_actor.h"

#include <algorithm>
#include <cmath>
#include <unordered_set>

namespace whiteout::flakes::io {

namespace {

// ---- Affine frames: v' = v . m + t (tools/facefx_oracle/ffx_edit.py) ----

struct Affine {
    f64 m[3][3];
    f64 t[3];
};

Affine FromFrame(const FaceFxBindFrame& f) {
    Affine a{};
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c)
            a.m[r][c] = f[static_cast<usize>(r * 3 + c)];
    for (int c = 0; c < 3; ++c)
        a.t[c] = f[static_cast<usize>(9 + c)];
    return a;
}

FaceFxBindFrame ToFrame(const Affine& a) {
    FaceFxBindFrame f{};
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c)
            f[static_cast<usize>(r * 3 + c)] = a.m[r][c];
    for (int c = 0; c < 3; ++c)
        f[static_cast<usize>(9 + c)] = a.t[c];
    return f;
}

/// @p a, then @p b.
Affine Then(const Affine& a, const Affine& b) {
    Affine out{};
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c)
            for (int k = 0; k < 3; ++k)
                out.m[r][c] += a.m[r][k] * b.m[k][c];
    for (int c = 0; c < 3; ++c) {
        out.t[c] = b.t[c];
        for (int k = 0; k < 3; ++k)
            out.t[c] += a.t[k] * b.m[k][c];
    }
    return out;
}

f64 Det(const f64 m[3][3]) {
    return m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
           m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
}

/// The 3x3's inverse by its adjugate; a singular one gives the identity.
void Invert3(const f64 m[3][3], f64 out[3][3]) {
    const f64 det = Det(m);
    if (std::fabs(det) < 1e-30) {
        for (int r = 0; r < 3; ++r)
            for (int c = 0; c < 3; ++c)
                out[r][c] = r == c ? 1.0 : 0.0;
        return;
    }
    const f64 inv = 1.0 / det;
    out[0][0] = (m[1][1] * m[2][2] - m[1][2] * m[2][1]) * inv;
    out[0][1] = (m[0][2] * m[2][1] - m[0][1] * m[2][2]) * inv;
    out[0][2] = (m[0][1] * m[1][2] - m[0][2] * m[1][1]) * inv;
    out[1][0] = (m[1][2] * m[2][0] - m[1][0] * m[2][2]) * inv;
    out[1][1] = (m[0][0] * m[2][2] - m[0][2] * m[2][0]) * inv;
    out[1][2] = (m[0][2] * m[1][0] - m[0][0] * m[1][2]) * inv;
    out[2][0] = (m[1][0] * m[2][1] - m[1][1] * m[2][0]) * inv;
    out[2][1] = (m[0][1] * m[2][0] - m[0][0] * m[2][1]) * inv;
    out[2][2] = (m[0][0] * m[1][1] - m[0][1] * m[1][0]) * inv;
}

Affine Inverse(const Affine& a) {
    Affine out{};
    Invert3(a.m, out.m);
    for (int c = 0; c < 3; ++c) {
        out.t[c] = 0.0;
        for (int k = 0; k < 3; ++k)
            out.t[c] -= a.t[k] * out.m[k][c];
    }
    return out;
}

/// The model vector (x, y, z) is the FaceFX (z, x, y): `kToFace` takes a model
/// row vector into FaceFX axes, `kToModel` back.
constexpr Affine kToFace{{{0, 0, 1}, {1, 0, 0}, {0, 1, 0}}, {0, 0, 0}};
constexpr Affine kToModel{{{0, 1, 0}, {0, 0, 1}, {1, 0, 0}}, {0, 0, 0}};

/// A model-axes frame change as the same change in FaceFX axes.
Affine InFaceAxes(const Affine& model) {
    return Then(Then(kToModel, model), kToFace);
}

/// Whether @p a is the identity to within what float bind frames carry.
bool NearIdentity(const Affine& a) {
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c)
            if (std::fabs(a.m[r][c] - (r == c ? 1.0 : 0.0)) > 1e-5)
                return false;
    return std::fabs(a.t[0]) <= 1e-4 && std::fabs(a.t[1]) <= 1e-4 && std::fabs(a.t[2]) <= 1e-4;
}

/// Whether the 3x3 is a rotation times a uniform scale @p k: m . m^T = k^2 I,
/// to the 1e-4 the gates hold a shipped bind frame to.
bool Rigid(const f64 m[3][3], f64 k) {
    if (std::fabs(k) < 1e-12)
        return false;
    const f64 k2 = k * k;
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c) {
            f64 dot = 0.0;
            for (int i = 0; i < 3; ++i)
                dot += m[r][i] * m[c][i];
            if (std::fabs(dot / k2 - (r == c ? 1.0 : 0.0)) > 2e-4)
                return false;
        }
    return true;
}

/// The rotation nearest @p m (its polar factor), by averaging with the
/// inverse transpose until it settles.
void NearestRotation(const f64 m[3][3], f64 out[3][3]) {
    f64 r[3][3];
    std::copy(&m[0][0], &m[0][0] + 9, &r[0][0]);
    for (int iteration = 0; iteration < 64; ++iteration) {
        f64 inv[3][3];
        Invert3(r, inv);
        f64 change = 0.0;
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j) {
                const f64 next = 0.5 * (r[i][j] + inv[j][i]);
                change = std::max(change, std::fabs(next - r[i][j]));
                r[i][j] = next;
            }
        if (change < 1e-14)
            break;
    }
    std::copy(&r[0][0], &r[0][0] + 9, &out[0][0]);
}

// ---- Quaternions, (w, x, y, z), as the oracle spells them ----

using Quat = std::array<f64, 4>;

Quat Mul(const Quat& a, const Quat& b) {
    return {a[0] * b[0] - a[1] * b[1] - a[2] * b[2] - a[3] * b[3],
            a[0] * b[1] + a[1] * b[0] + a[2] * b[3] - a[3] * b[2],
            a[0] * b[2] - a[1] * b[3] + a[2] * b[0] + a[3] * b[1],
            a[0] * b[3] + a[1] * b[2] - a[2] * b[1] + a[3] * b[0]};
}

Quat Conj(const Quat& q) {
    return {q[0], -q[1], -q[2], -q[3]};
}

Quat Normalized(Quat q) {
    const f64 n = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    if (n > 0.0)
        for (f64& v : q)
            v /= n;
    return q;
}

Quat MToQuat(const f64 m[3][3]) {
    const f64 trace = m[0][0] + m[1][1] + m[2][2];
    if (trace > 0) {
        const f64 s = std::sqrt(trace + 1.0) * 2;
        return {0.25 * s, (m[2][1] - m[1][2]) / s, (m[0][2] - m[2][0]) / s, (m[1][0] - m[0][1]) / s};
    }
    int i = 0;
    if (m[1][1] > m[i][i])
        i = 1;
    if (m[2][2] > m[i][i])
        i = 2;
    const int j = (i + 1) % 3, k = (i + 2) % 3;
    const f64 s = std::sqrt(1.0 + m[i][i] - m[j][j] - m[k][k]) * 2;
    Quat q{};
    q[0] = (m[k][j] - m[j][k]) / s;
    q[static_cast<usize>(1 + i)] = 0.25 * s;
    q[static_cast<usize>(1 + j)] = (m[j][i] + m[i][j]) / s;
    q[static_cast<usize>(1 + k)] = (m[k][i] + m[i][k]) / s;
    return q;
}

/// The oracle's `quat_to_m`: the 3x3 a FaceFX rotation is used as, row vectors.
void QuatToM(const Quat& q, f64 m[3][3]) {
    const f64 w = q[0], x = q[1], y = q[2], z = q[3];
    m[0][0] = 1 - 2 * (y * y + z * z);
    m[0][1] = 2 * (x * y - w * z);
    m[0][2] = 2 * (x * z + w * y);
    m[1][0] = 2 * (x * y + w * z);
    m[1][1] = 1 - 2 * (x * x + z * z);
    m[1][2] = 2 * (y * z - w * x);
    m[2][0] = 2 * (x * z - w * y);
    m[2][1] = 2 * (y * z + w * x);
    m[2][2] = 1 - 2 * (x * x + y * y);
}

/// A frame change's 3x3 as a uniform scale and a rotation: exact for a rigid
/// one, the nearest rotation for the rest.
struct Split {
    f64 k = 1.0;
    Quat q{1, 0, 0, 0};
    bool rigid = true;
};

Split SplitFrame(const Affine& a) {
    Split s;
    s.k = std::cbrt(Det(a.m));
    s.rigid = Rigid(a.m, s.k);
    f64 r[3][3];
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            r[i][j] = std::fabs(s.k) > 1e-12 ? a.m[i][j] / s.k : (i == j ? 1.0 : 0.0);
    if (!s.rigid)
        NearestRotation(r, r);
    s.q = Normalized(MToQuat(r));
    return s;
}

std::array<f64, 3> Row(const std::array<f32, 3>& v, const f64 m[3][3]) {
    std::array<f64, 3> out{};
    for (int c = 0; c < 3; ++c)
        for (int k = 0; k < 3; ++k)
            out[static_cast<usize>(c)] += static_cast<f64>(v[static_cast<usize>(k)]) * m[k][c];
    return out;
}

template <usize N>
std::array<f64, N> Wide(const std::array<f32, N>& v) {
    std::array<f64, N> out{};
    for (usize i = 0; i < N; ++i)
        out[i] = v[i];
    return out;
}

template <usize N>
std::array<f32, N> Narrow(const std::array<f64, N>& v) {
    std::array<f32, N> out{};
    for (usize i = 0; i < N; ++i)
        out[i] = static_cast<f32>(v[i]);
    return out;
}

/// `rebase(entry, c)`: the bone re-expressed in another parent frame,
/// `L' = L . C` for every pose. Positions and their deltas turn with C
/// (exactly, whatever C is), rotation deltas are conjugated by its rotation,
/// scales and their deltas take its uniform scale.
void Rebase(FaceFxBone& bone, const Affine& c) {
    const Split s = SplitFrame(c);
    for (FaceFxTransform* part : {&bone.bind, &bone.weighted}) {
        std::array<f64, 3> pos = Row(part->pos, c.m);
        for (int i = 0; i < 3; ++i)
            pos[static_cast<usize>(i)] += c.t[i];
        part->pos = Narrow(pos);
        part->rot = Narrow(Mul(Wide(part->rot), s.q));
        for (f32& v : part->scale)
            v = static_cast<f32>(s.k * v);
    }
    const Quat back = Conj(s.q);
    for (FaceFxBoneLink& link : bone.links) {
        link.delta.pos = Narrow(Row(link.delta.pos, c.m));
        link.delta.rot = Narrow(Mul(Mul(back, Wide(link.delta.rot)), s.q));
        for (f32& v : link.delta.scale)
            v = static_cast<f32>(s.k * v);
    }
}

/// `L' = lead . L` for every pose: the bone's own bind frame turned under it.
/// The turn and a uniform scale are exact, a rotation delta riding after the
/// rest's own; the lead's place moves the bone along its rest turn, which a
/// pose's position delta cannot follow, so that part is the nearest fit at rest.
void Lead(FaceFxBone& bone, const Affine& lead) {
    const Split s = SplitFrame(lead);
    for (FaceFxTransform* part : {&bone.bind, &bone.weighted}) {
        f64 turn[3][3];
        QuatToM(Normalized(Wide(part->rot)), turn);
        const std::array<f64, 3> scaled = {lead.t[0] * part->scale[0], lead.t[1] * part->scale[1],
                                           lead.t[2] * part->scale[2]};
        std::array<f64, 3> pos = Wide(part->pos);
        for (int c = 0; c < 3; ++c)
            for (int k = 0; k < 3; ++k)
                pos[static_cast<usize>(c)] += scaled[static_cast<usize>(k)] * turn[k][c];
        part->pos = Narrow(pos);
        part->rot = Narrow(Mul(s.q, Wide(part->rot)));
        for (f32& v : part->scale)
            v = static_cast<f32>(s.k * v);
    }
    for (FaceFxBoneLink& link : bone.links)
        for (f32& v : link.delta.scale)
            v = static_cast<f32>(s.k * v);
}

const FaceFxBindFrame& BindOf(const FaceFxRig& rig, u32 node) {
    return node < rig.nodes.size() ? rig.nodes[node].bind : kFaceFxIdentityFrame;
}

/// The frame @p node was fitted at: its `fitted` where the rig remembers one,
/// else its bind.
const FaceFxBindFrame& FitOf(const FaceFxRig& rig, u32 node) {
    if (node >= rig.nodes.size())
        return kFaceFxIdentityFrame;
    const FaceFxRigNode& n = rig.nodes[node];
    return n.fitted ? *n.fitted : n.bind;
}

u32 ParentOf(const FaceFxRig& rig, u32 node) {
    return node < rig.nodes.size() ? rig.nodes[node].parent : kFaceFxNoParent;
}

/// The one node of @p rig holding @p id, or none when no node or several do
/// (a model merged from two files numbers both from 0).
u32 FindId(const FaceFxRig& rig, i64 id) {
    if (id < 0)
        return kFaceFxNoParent;
    u32 found = kFaceFxNoParent;
    for (u32 n = 0; n < rig.nodes.size(); ++n) {
        if (rig.nodes[n].id != id)
            continue;
        if (found != kFaceFxNoParent)
            return kFaceFxNoParent;
        found = n;
    }
    return found;
}


/// @p node of another rig in @p rig: by name, or by id across a rename.
u32 Match(const FaceFxRig& rig, const FaceFxRigNode& node) {
    const u32 named = rig.Find(node.name);
    return named != kFaceFxNoParent ? named : FindId(rig, node.id);
}

std::string NameOf(const FaceFxRig& rig, u32 node) {
    return node < rig.nodes.size() ? rig.nodes[node].name : std::string();
}

/// C for a bone whose parent went from @p oldParent (of @p before) to
/// @p newParent (of @p after): the one frame in the other's, read from the
/// latest rig that holds both, so that nothing else that moved since leaks in.
/// The root is in both, at the identity. With @p rebinds, the frames of
/// @p after are those it was fitted at, and the new parent's re-bind since is
/// carried after: `Fit[old] . Bind'[new]^-1`.
Affine ParentChange(const FaceFxRig& before, u32 oldParent, const FaceFxRig& after, u32 newParent,
                    bool rebinds) {
    const bool oldRoot = oldParent >= before.nodes.size();
    const bool newRoot = newParent >= after.nodes.size();
    const u32 oldNow = oldRoot ? kFaceFxNoParent : Match(after, before.nodes[oldParent]);
    const u32 newThen = newRoot ? kFaceFxNoParent : Match(before, after.nodes[newParent]);
    const auto now = [&](u32 node) -> const FaceFxBindFrame& {
        return rebinds ? FitOf(after, node) : BindOf(after, node);
    };
    FaceFxBindFrame from, to;
    if (oldRoot || oldNow != kFaceFxNoParent) {
        from = now(oldNow);
        to = now(newParent);
    } else if (newRoot || newThen != kFaceFxNoParent) {
        from = BindOf(before, oldParent);
        to = BindOf(before, newThen);
    } else {
        from = BindOf(before, oldParent);
        to = now(newParent);
    }
    const Affine change = Then(FromFrame(from), Inverse(FromFrame(to)));
    return rebinds ? Then(change, Then(FromFrame(FitOf(after, newParent)), Inverse(FromFrame(BindOf(after, newParent)))))
                   : change;
}

} // namespace

u32 FaceFxRig::Find(std::string_view name) const {
    for (u32 n = 0; n < nodes.size(); ++n)
        if (nodes[n].name == name)
            return n;
    return kFaceFxNoParent;
}

bool FaceFxFit::Fits() const {
    return std::none_of(bones.begin(), bones.end(), [](const FaceFxBoneFit& b) { return b.Changes(); });
}

u32 FaceFxFit::Missing() const {
    return static_cast<u32>(std::count_if(bones.begin(), bones.end(), [](const auto& b) { return b.missing; }));
}

u32 FaceFxFit::Renamed() const {
    return static_cast<u32>(std::count_if(bones.begin(), bones.end(), [](const auto& b) { return b.renamed; }));
}

u32 FaceFxFit::Reparented() const {
    return static_cast<u32>(std::count_if(bones.begin(), bones.end(), [](const auto& b) { return b.reparented; }));
}

u32 FaceFxFit::Rebound() const {
    return static_cast<u32>(std::count_if(bones.begin(), bones.end(), [](const auto& b) { return b.rebound; }));
}

u32 FaceFxFit::TurnsWithBones() const {
    return static_cast<u32>(
        std::count_if(bones.begin(), bones.end(), [](const auto& b) { return b.turnsWithBone; }));
}

u32 FaceFxFit::Inexact() const {
    return static_cast<u32>(std::count_if(bones.begin(), bones.end(),
                                          [](const auto& b) { return (b.reparented || b.rebound) && !b.exact; }));
}

FaceFxFit PlanFaceFxFit(std::span<const std::string> actorBones, const FaceFxRig& before, const FaceFxRig& after,
                        bool rebinds) {
    FaceFxFit fit;
    fit.bones.reserve(actorBones.size());
    for (const std::string& bone : actorBones) {
        FaceFxBoneFit out;
        out.bone = bone;
        out.newName = bone;
        out.node = WarcraftFaceFxBoneName(bone);
        const u32 was = before.Find(out.node);
        u32 is = after.Find(out.node);
        if (is == kFaceFxNoParent && was != kFaceFxNoParent) {
            // Gone by name: renamed, when the node is still there by id and
            // its new name is one an actor bone can be spelled to.
            const u32 renamed = FindId(after, before.nodes[was].id);
            const usize scope = bone.rfind(':');
            const std::string spelled =
                (scope == std::string::npos ? std::string() : bone.substr(0, scope + 1)) + NameOf(after, renamed);
            if (renamed != kFaceFxNoParent && WarcraftFaceFxBoneName(spelled) == NameOf(after, renamed)) {
                is = renamed;
                out.renamed = true;
                out.renamedTo = after.nodes[renamed].name;
                out.newName = spelled;
            }
        }
        out.missing = is == kFaceFxNoParent;
        // Not in the rig it was fitted to, there is no frame to carry it from.
        if (!out.missing && was != kFaceFxNoParent) {
            const u32 oldParent = ParentOf(before, was);
            const u32 newParent = ParentOf(after, is);
            const bool same = oldParent >= before.nodes.size()
                                  ? newParent >= after.nodes.size()
                                  : Match(after, before.nodes[oldParent]) == newParent;
            // The bone's own frame and its parent's, re-bound since the fit:
            // carried for the model's own actor, counted for any other.
            const Affine lead = Then(FromFrame(BindOf(after, is)), Inverse(FromFrame(FitOf(after, is))));
            const Affine under =
                Then(FromFrame(FitOf(after, newParent)), Inverse(FromFrame(BindOf(after, newParent))));
            const bool moved = !NearIdentity(lead) || (same && !NearIdentity(under));
            out.turnsWithBone = !rebinds && moved;
            Affine c = same ? (rebinds ? under : Affine{{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}, {0, 0, 0}})
                            : ParentChange(before, oldParent, after, newParent, rebinds);
            // Two frames that coincide (a helper at its parent's bind)
            // leave nothing to carry.
            if (!same && !NearIdentity(c)) {
                out.reparented = true;
                out.oldParent = NameOf(before, oldParent);
                out.newParent = NameOf(after, newParent);
            }
            if (rebinds && moved)
                out.rebound = true;
            if (out.reparented || out.rebound) {
                const Affine face = InFaceAxes(c);
                out.carry = ToFrame(face);
                out.exact = Rigid(face.m, std::cbrt(Det(face.m)));
            }
            if (out.rebound) {
                const Affine face = InFaceAxes(lead);
                out.lead = ToFrame(face);
                // Exact while the bone's own origin stays.
                out.exact = out.exact && Rigid(face.m, std::cbrt(Det(face.m))) &&
                            std::fabs(face.t[0]) <= 1e-4 && std::fabs(face.t[1]) <= 1e-4 &&
                            std::fabs(face.t[2]) <= 1e-4;
            }
        }
        fit.bones.push_back(std::move(out));
    }

    // A bone that hung under another bound bone the model lost loses that
    // bone's share of the face, however it is carried.
    std::unordered_set<std::string> lost;
    for (const FaceFxBoneFit& b : fit.bones)
        if (b.missing)
            lost.insert(b.node);
    for (FaceFxBoneFit& b : fit.bones)
        if (b.reparented && lost.count(b.oldParent) != 0) {
            b.parentLost = true;
            b.exact = false;
        }
    return fit;
}

FaceFxBindFrame FaceFxRestInModel(const FaceFxBone& bone) {
    Affine rest{};
    QuatToM(Normalized(Wide(bone.bind.rot)), rest.m);
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c)
            rest.m[r][c] *= bone.bind.scale[static_cast<usize>(r)];
    for (int c = 0; c < 3; ++c)
        rest.t[c] = bone.bind.pos[static_cast<usize>(c)];
    // FaceFX axes back to the model's: `A . L . A^-1` in the oracle's terms.
    return ToFrame(Then(Then(kToFace, rest), kToModel));
}

bool ApplyFaceFxFit(FaceFxArchive& archive, const FaceFxFit& fit) {
    if (fit.bones.size() != archive.bones.size())
        return false;
    for (usize i = 0; i < fit.bones.size(); ++i)
        if (fit.bones[i].bone != archive.bones[i].name)
            return false;
    std::vector<FaceFxBone> kept;
    kept.reserve(archive.bones.size());
    for (usize i = 0; i < fit.bones.size(); ++i) {
        const FaceFxBoneFit& f = fit.bones[i];
        if (f.missing)
            continue;
        FaceFxBone bone = std::move(archive.bones[i]);
        bone.name = f.newName;
        if (f.reparented || f.rebound)
            Rebase(bone, FromFrame(f.carry));
        if (f.rebound)
            Lead(bone, FromFrame(f.lead));
        kept.push_back(std::move(bone));
    }
    archive.bones = std::move(kept);
    return true;
}

} // namespace whiteout::flakes::io
