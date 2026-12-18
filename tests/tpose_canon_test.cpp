// ============================================================================
// The canon, measured (EDIT_MODE_TPOSE_REDESIGN.md §1, §5; the PLAN's R1).
//
// Over the Warcraft III install, through the shared CASC storage — the only
// place the `_de.w3mod` rigs exist; every case skips without it. HD is the
// answer key (the user's rule: HD binds are correct, only DE lost its pose),
// so:
//
//   - "HD is the canon" pins `TPoseCanon`'s defaults to the HD medians;
//   - "a correct rig is left alone" measures what the solve does to a rig that
//     is already right (G-HD);
//   - "the broken rigs reach the twin" scores the DE rigs whose bind differs
//     from their HD twin's, after the solve, against that twin (G-twin).
//
// Every case prints its table; what is asserted is what the plan's phase map
// has landed. One sweep serves all three (`InstallSweep`), read once.
// `WDX_TPOSE_SWEEP_STEP=n` reads every n-th unit of each layer, for a quick
// look.
// ============================================================================

#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/rigging/detect.h>
#include <whiteout/models/wem/optimize.h>
#include <whiteout/models/wem/rigging/limbs.h>
#include <whiteout/models/wem/rigging/tpose.h>

#include "io/file_content_provider.h"
#include "io/storage/casc_registry.h"

#include "edit/anim_sample.h"

#if WDX_HAVE_FACE
#include "face/face_fit.h"
#endif

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;

namespace {

std::string Lower(std::string s) {
    for (char& c : s)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool Has(const std::string& text, const char* part) {
    return text.find(part) != std::string::npos;
}

bool EndsWith(const std::string& text, const char* suffix) {
    const usize n = std::strlen(suffix);
    return text.size() >= n && text.compare(text.size() - n, n, suffix) == 0;
}

f32 SideSign(wem::RigSide side) {
    return side == wem::RigSide::Right ? -1.0f : 1.0f;
}

bool Have(const Vector3f& v) {
    return v.length_squared() > 0;
}

struct Unit {
    std::string key;  ///< The path under its layer, lower-case: what pairs a DE unit with its twin.
    std::string name; ///< The file name.
    bool hd = false;
    wem::RigDirections bind;
    wem::RigDirections solved;
    u32 joints = 0;
    f32 maxTurnDeg = 0;
    /// Against the table, every unit: as the file ships, and after the solve.
    wem::TPoseScore tableAtBind;
    wem::TPoseScore tableAfter;
    /// A DE unit with an HD twin: how many limbs the two records share, whether
    /// the binds differ (R§1.2's split, recomputed), and the scores against the
    /// twin's bind — as the file ships, and after the solve.
    bool twin = false;
    u32 common = 0;
    bool differs = false;
    wem::TPoseScore atBind;
    wem::TPoseScore afterSolve;
    /// An HD unit solved as its own twin (R2: what the viewer hands the solve
    /// for a Reforged rig): what it looks like after, and the largest turn on
    /// an Upper or Lower, and on an End, of any limb.
    wem::RigDirections selfSolved;
    f32 selfMaxJointTurnDeg = 0;
    f32 selfMaxEndTurnDeg = 0;
    /// Every joint, frame and trunk included (G-HD complete, R6).
    f32 selfMaxAnyTurnDeg = 0;
    /// The preview against the solve (the preview drawing `PoseNodes` over the
    /// stored deltas, the solve `TPoseRest`): the largest gap any node shows,
    /// in units and degrees — stored as test-pose deltas, and stored as the
    /// raw rows the viewer used to write.
    f32 previewMove = 0, previewTurn = 0, rawMove = 0, rawTurn = 0;
    /// Q1, measured: the trunk rule on. An HD unit as its own twin, its
    /// largest turn; a DE unit with a twin, its head against the twin's.
    f32 trunkSelfMaxTurnDeg = 0;
    f32 trunkHeadDeg = -1;
    f32 headDeg = -1;
    /// The Upper and Lower of every leg the solve bent further to level its
    /// ankle with its partner's (R§3.5), and by how much.
    std::set<u32> raisedJoints;
    std::vector<f32> raised;

    // ---- EDIT_MODE_TPOSE_NEXT_PLAN.md N0 ----
    /// The bind read with each trunk sampling.
    wem::RigDirections bindLength, bindRise;
    /// An HD unit's bind scored against itself: every row relative to a twin reads 0.
    wem::TPoseScore selfAtBind;
    /// A DE unit with a twin, solved with the twin withheld — as a model with
    /// no twin is — and scored against it; and both solves with the trunk rule
    /// off, which shows what the rule does.
    wem::TPoseScore noTwin, trunkOffTwin, trunkOffNoTwin;
    /// The test-local face: the trunk tip to the middle of its face joints. An
    /// HD unit's at its bind; a DE unit's gap to its twin's, at the bind and
    /// after each solve (-1 for none).
    Vector3f face{0, 0, 0};
    f32 faceBind = -1, faceTwin = -1, faceNoTwin = -1, faceOffTwin = -1, faceOffNoTwin = -1;
    /// Solved with no twin, the trunk rule on: the largest turn on a trunk
    /// joint, and the trunk's curvature at the bind and after.
    f32 trunkNoTwinTurnDeg = 0, curvatureBind = -1, curvatureAfter = -1;
    /// Solved with no twin, the rules as they stand: each hand's own turn, and
    /// the largest turn on any of its digits' joints.
    std::vector<f32> handTurnDeg, digitTurnDeg;
    /// Hands whose thumb a name says, and of those, how many the shape agrees on.
    u32 thumbNamed = 0, thumbAgree = 0;
    /// A DE unit's hands (by End) with as many digits as their twin's.
    std::set<u32> sameDigits;
};

struct Sweep {
    bool install = false;
    std::vector<Unit> units;
    std::map<std::string, usize> hdByKey;
};

/// The units of one layer, once per distinct content, portraits left out.
std::vector<std::string> LayerPaths(const io::SharedCasc& casc, const char* layer) {
    std::vector<std::string> paths;
    std::set<std::array<u8, 16>> seen;
    casc.Storage().enumerate([&](const whiteout::storages::casc::EnumerateEntry& e) {
        const std::string low = Lower(std::string(e.path));
        if (Has(low, layer) && EndsWith(low, ".mdx") && !Has(low, "portrait") && seen.insert(e.cKey).second)
            paths.push_back(std::string(e.path));
        return true;
    });
    std::sort(paths.begin(), paths.end());
    return paths;
}

/// A DE bind against its twin's: how many limbs they share, and whether any
/// shared role is more than 2 degrees apart or the hip axis more than 0.5.
u32 Compare(const wem::RigDirections& de, const wem::RigDirections& hd, bool& differs) {
    u32 common = 0;
    differs = false;
    const std::vector<const wem::LimbDirections*> paired = wem::PairLimbs(de.limbs, hd);
    for (usize i = 0; i < de.limbs.size(); ++i) {
        const wem::LimbDirections& d = de.limbs[i];
        const wem::LimbDirections* t = paired[i];
        if (t == nullptr)
            continue;
        ++common;
        if (wem::AngleDeg(d.upperDir, t->upperDir) > 2.0f || wem::AngleDeg(d.lowerDir, t->lowerDir) > 2.0f)
            differs = true;
        if (Have(d.bone) && Have(t->bone) && wem::AngleDeg(d.bone, t->bone) > 2.0f)
            differs = true;
    }
    if (Have(de.hips) && Have(hd.hips) && wem::LineAngleDeg(de.hips, hd.hips) > 0.5f)
        differs = true;
    return common;
}

/// How far the preview stands @p model from @p rest when the pose is stored
/// as @p turns (one per node): the largest gap in position and in rotation,
/// each measured as the change from the unposed rest, both ways.
std::pair<f32, f32> PreviewGap(const wem::Document& doc, const std::vector<Quaternion>& turns,
                               const std::vector<wem::Transform>& rest,
                               const std::vector<wem::Transform>& bindRest) {
    const wem::Model& model = doc.models[0];
    // Every delta the store writes (`StoreTPose`), however small: a row the
    // trunk rule composes down to a few hundredths of a degree is still a turn,
    // and on a 300-unit turtle dropping it moved a toe 0.05 units.
    std::vector<edit::NodeDelta> deltas;
    for (u32 n = 0; n < model.nodes.size(); ++n)
        if (turns[n].x != 0.0f || turns[n].y != 0.0f || turns[n].z != 0.0f)
            deltas.push_back({n, turns[n], Vector3f{0, 0, 0}});
    const edit::NodePose posed = edit::PoseNodes(doc, 0, edit::PoseTime{}, deltas);
    const edit::NodePose unposed = edit::PoseNodes(doc, 0, edit::PoseTime{}, {});
    const auto origin = [](const Matrix44f& m) { return Vector3f{m.data[3][0], m.data[3][1], m.data[3][2]}; };
    f32 move = 0, turn = 0;
    for (u32 n = 0; n < model.nodes.size(); ++n) {
        const Vector3f shown = origin(posed.frame[n]) - origin(unposed.frame[n]);
        const Vector3f solved = rest[n].translation - bindRest[n].translation;
        move = std::max(move, (shown - solved).length());
        const Quaternion a =
            wem::FromMatrix(Matrix44f::inverse(unposed.frame[n]) * posed.frame[n]).rotation.normalized();
        const Quaternion b =
            wem::FromMatrix(Matrix44f::inverse(wem::ToMatrix(bindRest[n])) * wem::ToMatrix(rest[n]))
                .rotation.normalized();
        const f32 dot = std::min(1.0f, std::fabs(a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w));
        turn = std::max(turn, 2.0f * std::acos(dot) * 180.0f / 3.14159265358979323846f);
    }
    return {move, turn};
}

/// Which way a face looks (N0's test-local measure): from the trunk's tip to
/// the middle of the face joints under it. Zero with fewer than two. DE and HD
/// face rigs differ, so only its change is read.
Vector3f FaceOf(const wem::NodeTree& tree, const std::vector<u32>& chain, const std::vector<wem::Transform>& rest) {
    if (chain.empty())
        return {0, 0, 0};
    const u32 tip = chain.back();
    Vector3f sum{0, 0, 0};
    u32 count = 0;
    for (const u32 n : tree.subtree(tip)) {
        const std::string low = Lower(tree.nodes[n].name);
        bool face = false;
        for (const char* word : {"jaw", "eye", "brow", "lip", "mouth", "nose", "cheek", "teeth", "tongue"})
            face = face || Has(low, word);
        if (n != tip && wem::IsJoint(tree, n) && face) {
            sum = sum + rest[n].translation;
            ++count;
        }
    }
    if (count < 2)
        return {0, 0, 0};
    const Vector3f d = sum * (1.0f / static_cast<f32>(count)) - rest[tip].translation;
    return d.length() > 1e-6f ? d * (1.0f / d.length()) : Vector3f{0, 0, 0};
}

/// How much a chain bends: the angles between its segments, summed.
f32 Curvature(const std::vector<u32>& chain, const std::vector<wem::Transform>& rest) {
    std::vector<Vector3f> segments;
    for (usize i = 0; i + 1 < chain.size(); ++i) {
        const Vector3f d = rest[chain[i + 1]].translation - rest[chain[i]].translation;
        if (d.length() > 1e-4f)
            segments.push_back(d);
    }
    f32 sum = 0;
    for (usize i = 0; i + 1 < segments.size(); ++i)
        sum += wem::AngleDeg(segments[i], segments[i + 1]);
    return sum;
}

const Sweep& InstallSweep() {
    static const Sweep sweep = [] {
        Sweep s;
        io::FileContentProvider p;
        if (p.GamePath(ProductId::Wc3).empty())
            return s;
        p.SetGame(ProductId::Wc3);
        if (!p.HasCasc())
            return s;
        io::CascOpenKey key;
        key.root = p.InstallPath();
        std::string err;
        const auto casc = io::AcquireSharedCasc(key, err);
        if (!casc)
            return s;
        s.install = true;
        usize step = 1;
        if (const char* v = std::getenv("WDX_TPOSE_SWEEP_STEP"); v && *v)
            step = std::max<usize>(1, std::strtoul(v, nullptr, 10));
        const wem::TPoseCanon canon;
        // HD first, so a DE unit's twin is there when it is read.
        for (const char* layer : {"_hd.w3mod:units", "_de.w3mod:units"}) {
            const std::vector<std::string> paths = LayerPaths(*casc, layer);
            for (usize i = 0; i < paths.size(); i += step) {
                const std::string& path = paths[i];
                const auto bytes = p.ReadFile(path);
                if (!bytes || bytes->empty())
                    continue;
                const wem::MdxConverter converter;
                wem::Result<wem::Document> imported =
                    converter.importFromBytes(std::span<const u8>(bytes->data(), bytes->size()));
                if (!imported.ok() || imported.value->models.empty())
                    continue;
                wem::Document doc = std::move(*imported.value);
                wem::Model& model = doc.models[0];
                wem::EnsureRig(model);
                Unit u;
                const std::string low = Lower(path);
                u.key = low.substr(low.find(layer) + std::strlen(layer));
                u.name = low.substr(low.rfind('\\') + 1);
                u.hd = layer[1] == 'h';
                u.bind = wem::DirectionsAtBind(model);
                const wem::TPoseRules rules; // every rule on, the trunk and the fingers among them
                // A DE unit with a twin solves against it (R§3.0), as the viewer
                // does; every other unit against the table.
                const wem::RigDirections* hd = nullptr;
                if (!u.hd) {
                    const auto twin = s.hdByKey.find(u.key);
                    if (twin != s.hdByKey.end())
                        hd = &s.units[twin->second].bind;
                }
                wem::TPoseInputs inputs;
                inputs.donor = hd;
                const wem::TPoseResult result = wem::SolveTPose(doc, 0, rules, inputs);
                const std::vector<wem::Transform> rest = wem::TPoseRest(model, result);
                const std::vector<wem::Transform> bindRest = wem::TPoseRest(model, wem::TPoseResult{});
                u.solved = wem::DirectionsOf(model, rest);
                u.joints = static_cast<u32>(result.joints.size());
                for (const wem::TPoseLimb& row : result.limbs) {
                    if (row.raised <= 0)
                        continue;
                    u.raised.push_back(row.raised);
                    if (const std::optional<wem::Limb> limb = wem::LimbOf(model.nodes, row.end)) {
                        u.raisedJoints.insert(limb->upper);
                        u.raisedJoints.insert(limb->lower);
                    }
                }
                for (const wem::TPoseJoint& j : result.joints)
                    u.maxTurnDeg = std::max(u.maxTurnDeg, j.turnDeg);
                if (!result.joints.empty()) {
                    std::tie(u.previewMove, u.previewTurn) =
                        PreviewGap(doc, wem::TPoseDeltaTurns(model.nodes, result), rest, bindRest);
                    std::vector<Quaternion> raw(model.nodes.size(), Quaternion::identity());
                    for (const wem::TPoseJoint& j : result.joints)
                        raw[j.node] = j.turn;
                    std::tie(u.rawMove, u.rawTurn) = PreviewGap(doc, raw, rest, bindRest);
                }
                u.tableAtBind = wem::MeasureTPose(model, bindRest, canon, nullptr);
                u.tableAfter = wem::MeasureTPose(model, rest, canon, nullptr);
                if (hd != nullptr) {
                    u.twin = true;
                    u.common = Compare(u.bind, *hd, u.differs);
                    u.atBind = wem::MeasureTPose(model, bindRest, canon, hd);
                    u.afterSolve = wem::MeasureTPose(model, rest, canon, hd);
                }
                if (u.hd) {
                    // As its own twin: the Reforged rig the viewer hands over
                    // with its own bind as the donor (R2), and the solve must
                    // then turn no limb joint.
                    wem::TPoseInputs self;
                    self.donor = &u.bind;
                    const wem::TPoseResult own = wem::SolveTPose(doc, 0, rules, self);
                    u.selfSolved = wem::DirectionsOf(model, wem::TPoseRest(model, own));
                    for (const wem::TPoseJoint& j : own.joints) {
                        u.selfMaxAnyTurnDeg = std::max(u.selfMaxAnyTurnDeg, j.turnDeg);
                        const wem::NodeRig& rig = model.nodes.nodes[j.node].rig;
                        if (rig.limb == wem::RigLimb::Other)
                            continue;
                        if (rig.role == wem::RigRole::Upper || rig.role == wem::RigRole::Lower)
                            u.selfMaxJointTurnDeg = std::max(u.selfMaxJointTurnDeg, j.turnDeg);
                        if (rig.role == wem::RigRole::End)
                            u.selfMaxEndTurnDeg = std::max(u.selfMaxEndTurnDeg, j.turnDeg);
                    }
                    s.hdByKey[u.key] = s.units.size();
                    wem::TPoseRules trunk = rules;
                    trunk.spineAndHead = true;
                    for (const wem::TPoseJoint& j : wem::SolveTPose(doc, 0, trunk, self).joints)
                        u.trunkSelfMaxTurnDeg = std::max(u.trunkSelfMaxTurnDeg, j.turnDeg);
                }
                if (hd != nullptr) {
                    for (const wem::TPoseScoreRow& r : u.afterSolve.rows)
                        if (r.kind == wem::TPoseScoreKind::Head)
                            u.headDeg = r.value;
                    wem::TPoseRules trunk = rules;
                    trunk.spineAndHead = true;
                    const wem::TPoseResult withTrunk = wem::SolveTPose(doc, 0, trunk, inputs);
                    const wem::TPoseScore scored =
                        wem::MeasureTPose(model, wem::TPoseRest(model, withTrunk), canon, hd);
                    for (const wem::TPoseScoreRow& r : scored.rows)
                        if (r.kind == wem::TPoseScoreKind::Head)
                            u.trunkHeadDeg = r.value;
                }

                // ---- EDIT_MODE_TPOSE_NEXT_PLAN.md N0 ----
                const wem::NodeTree& tree = model.nodes;
                u.bindLength = wem::DirectionsOf(model, bindRest, wem::TrunkSampling::Length);
                u.bindRise = wem::DirectionsOf(model, bindRest, wem::TrunkSampling::Rise);
                wem::TPoseRules trunkOn = rules;
                trunkOn.spineAndHead = true;
                wem::TPoseRules trunkOff = rules;
                trunkOff.spineAndHead = false;
                for (u32 n = 0; n < tree.size(); ++n) {
                    if (tree.nodes[n].rig.role != wem::RigRole::End || tree.nodes[n].rig.limb != wem::RigLimb::Arm)
                        continue;
                    const wem::HandDigits hand = wem::DigitsOf(tree, n);
                    if (hand.thumbByName >= 0) {
                        ++u.thumbNamed;
                        u.thumbAgree += hand.thumbByShape == hand.thumbByName ? 1u : 0u;
                    }
                }
                if (u.hd) {
                    u.selfAtBind = wem::MeasureTPose(model, bindRest, canon, &u.bind);
                    u.face = FaceOf(tree, u.bind.trunkChain, bindRest);
                    // Solved with no twin (`result`): each hand's own turn and
                    // its digits'.
                    std::vector<f32> turnOf(tree.size(), 0.0f);
                    for (const wem::TPoseJoint& j : result.joints)
                        turnOf[j.node] = j.turnDeg;
                    for (const wem::LimbDirections& d : u.bind.limbs) {
                        if (d.limb != wem::RigLimb::Arm || d.digits.empty())
                            continue;
                        u.handTurnDeg.push_back(turnOf[d.end]);
                        f32 worst = 0;
                        for (const wem::Digit& digit : wem::DigitsOf(tree, d.end).digits)
                            for (const u32 j : digit.joints)
                                worst = std::max(worst, turnOf[j]);
                        u.digitTurnDeg.push_back(worst);
                    }
                    // And with the trunk rule on: what it turns, and whether
                    // the spine keeps its curve.
                    const wem::TPoseResult trunk = wem::SolveTPose(doc, 0, trunkOn, wem::TPoseInputs{});
                    for (const wem::TPoseJoint& j : trunk.joints)
                        if (std::find(u.bind.trunkChain.begin(), u.bind.trunkChain.end(), j.node) !=
                            u.bind.trunkChain.end())
                            u.trunkNoTwinTurnDeg = std::max(u.trunkNoTwinTurnDeg, j.turnDeg);
                    if (u.bind.trunkChain.size() >= 3) {
                        u.curvatureBind = Curvature(u.bind.trunkChain, bindRest);
                        u.curvatureAfter = Curvature(u.bind.trunkChain, wem::TPoseRest(model, trunk));
                    }
                }
                if (hd != nullptr) {
                    const Unit& twinUnit = s.units[s.hdByKey.at(u.key)];
                    const auto faceGap = [&](const std::vector<wem::Transform>& at) {
                        const Vector3f f = FaceOf(tree, u.bind.trunkChain, at);
                        return Have(f) && Have(twinUnit.face) ? wem::AngleDeg(f, twinUnit.face) : -1.0f;
                    };
                    const auto scored = [&](const wem::TPoseRules& r, const wem::TPoseInputs& in, f32& faceOut) {
                        const std::vector<wem::Transform> at = wem::TPoseRest(model, wem::SolveTPose(doc, 0, r, in));
                        faceOut = faceGap(at);
                        return wem::MeasureTPose(model, at, canon, hd);
                    };
                    const wem::TPoseInputs none;
                    const std::vector<const wem::LimbDirections*> paired = wem::PairLimbs(u.bind.limbs, *hd);
                    for (usize i = 0; i < u.bind.limbs.size(); ++i)
                        if (paired[i] != nullptr && paired[i]->digits.size() == u.bind.limbs[i].digits.size())
                            u.sameDigits.insert(u.bind.limbs[i].end);
                    u.faceBind = faceGap(bindRest);
                    u.faceTwin = faceGap(rest);
                    u.noTwin = scored(rules, none, u.faceNoTwin);
                    u.trunkOffTwin = scored(trunkOff, inputs, u.faceOffTwin);
                    u.trunkOffNoTwin = scored(trunkOff, none, u.faceOffNoTwin);
                }
                s.units.push_back(std::move(u));
            }
        }
        return s;
    }();
    return sweep;
}

/// A score row's name for a table: the kind, and the role for the rows that have one.
std::string RowLabel(const wem::TPoseScoreRow& r);

/// One row of a table: the median, the tenth and ninetieth percentiles, and the
/// share within @p within of zero.
struct Stat {
    u32 n = 0;
    f32 median = 0;
    f32 p10 = 0;
    f32 p90 = 0;
    f32 within = 0; ///< Per cent.
};

Stat StatOf(std::vector<f32> xs, f32 within) {
    Stat s;
    s.n = static_cast<u32>(xs.size());
    if (xs.empty())
        return s;
    u32 inside = 0;
    for (const f32 x : xs)
        inside += std::fabs(x) <= within ? 1u : 0u;
    std::sort(xs.begin(), xs.end());
    const auto at = [&](f32 q) { return xs[std::min(xs.size() - 1, static_cast<usize>(q * xs.size()))]; };
    s.median = at(0.5f);
    s.p10 = at(0.1f);
    s.p90 = at(0.9f);
    s.within = 100.0f * static_cast<f32>(inside) / static_cast<f32>(xs.size());
    return s;
}

std::string Line(const char* label, const Stat& s, f32 within, const char* unit = "deg") {
    char buf[256];
    std::snprintf(buf, sizeof buf, "\n  %-46s median %7.2f %s  (p10 %7.2f, p90 %7.2f)  %5.1f%% within %g  n=%u",
                  label, static_cast<double>(s.median), unit, static_cast<double>(s.p10),
                  static_cast<double>(s.p90), static_cast<double>(s.within), static_cast<double>(within), s.n);
    return buf;
}

std::string RoleName(wem::RigLimb limb, wem::RigRole role) {
    const char* which = limb == wem::RigLimb::Leg ? "leg" : limb == wem::RigLimb::Arm ? "arm" : "other";
    return std::string(which) + " " + wem::ToString(role);
}

std::string RowLabel(const wem::TPoseScoreRow& r) {
    std::string out = wem::ToString(r.kind);
    if (r.kind == wem::TPoseScoreKind::Aim || r.kind == wem::TPoseScoreKind::Heading ||
        r.kind == wem::TPoseScoreKind::Mirror || r.kind == wem::TPoseScoreKind::Level ||
        r.kind == wem::TPoseScoreKind::AnkleHeight)
        out += ": " + RoleName(r.limb, r.role);
    return out;
}

/// The rows of two scores over many units, as a table: each label at the bind
/// and after the solve.
std::string ScoreTable(const std::map<std::string, std::vector<f32>>& before,
                       const std::map<std::string, std::vector<f32>>& after) {
    std::string rows;
    for (const auto& [what, xs] : after) {
        const bool units = what.rfind("AnkleHeight", 0) == 0;
        const f32 within = units ? 0.5f : 5.0f;
        const auto b = before.find(what);
        if (b != before.end())
            rows += Line((what + ", at the bind").c_str(), StatOf(b->second, within), within, units ? "units" : "deg");
        rows += Line((what + ", after the solve").c_str(), StatOf(xs, within), within, units ? "units" : "deg");
    }
    return rows;
}

} // namespace

TEST_CASE("the preview stands every solved unit where the solve scored it", "[canon][corpus]") {
    // The stored pose is a test pose, drawn by `PoseNodes`; the solve, the
    // score and the re-bind read it through `TPoseRest`. Every node of every
    // solved unit has to stand in one place both ways — the raw rows the
    // viewer used to store are the failure this gates.
    const Sweep& s = InstallSweep();
    if (!s.install)
        SKIP("no Warcraft III install with a CASC storage");
    std::vector<f32> move, turn, rawMove, rawTurn;
    std::string worst;
    for (const Unit& u : s.units) {
        if (u.joints == 0)
            continue;
        move.push_back(u.previewMove);
        turn.push_back(u.previewTurn);
        rawMove.push_back(u.rawMove);
        rawTurn.push_back(u.rawTurn);
        if ((u.previewMove > 0.01f || u.previewTurn > 0.1f) && worst.size() < 2000)
            worst += u.name + " " + std::to_string(u.previewMove).substr(0, 5) + "u " +
                     std::to_string(u.previewTurn).substr(0, 5) + "deg, ";
    }
    std::string table;
    table += Line("preview off the solve, moved", StatOf(move, 0.01f), 0.01f, "units");
    table += Line("preview off the solve, turned", StatOf(turn, 0.1f), 0.1f);
    table += Line("as the raw rows were stored, moved", StatOf(rawMove, 0.01f), 0.01f, "units");
    table += Line("as the raw rows were stored, turned", StatOf(rawTurn, 0.1f), 0.1f);
    UNSCOPED_INFO("solved units: " << move.size() << table << "\n  off: " << worst);
    CHECK(!move.empty());
    CHECK(StatOf(move, 0.01f).within == 100.0f);
    CHECK(StatOf(turn, 0.1f).within == 100.0f);
    WARN("preview" << table);
}

TEST_CASE("HD is the canon", "[canon][corpus]") {
    const Sweep& s = InstallSweep();
    if (!s.install)
        SKIP("no Warcraft III install with a CASC storage");
    // The HD rigs shaped like a person: two arms, two legs, hips on +Y.
    std::vector<f32> droop, back, elbow, legOut, legForward, legOutward, knee, kneeHumanoid, footOut, footPitch;
    std::map<std::string, std::vector<f32>> offTable; // per role: the direction off the table's
    std::map<std::string, std::vector<f32>> bendOff;  // per limb: the Lower off the table's, carried by the Upper
    std::vector<f32> anklesLevel, feetMirrored, armsMirrored, hipsOffY, headOffZ;
    u32 people = 0;
    for (const Unit& u : s.units) {
        if (!u.hd)
            continue;
        const wem::RigDirections& b = u.bind;
        const wem::LimbDirections* aL = b.Find(wem::RigLimb::Arm, wem::RigSide::Left);
        const wem::LimbDirections* aR = b.Find(wem::RigLimb::Arm, wem::RigSide::Right);
        const wem::LimbDirections* lL = b.Find(wem::RigLimb::Leg, wem::RigSide::Left);
        const wem::LimbDirections* lR = b.Find(wem::RigLimb::Leg, wem::RigSide::Right);
        if (!aL || !aR || !lL || !lR || !Have(b.hips) || wem::LineAngleDeg(b.hips, Vector3f{0, 1, 0}) > 0.5f)
            continue;
        ++people;
        for (const wem::LimbDirections* a : {aL, aR}) {
            droop.push_back(wem::DroopDeg(a->upperDir));
            back.push_back(-wem::SweepDeg(a->upperDir, a->side));
            elbow.push_back(wem::AngleDeg(a->upperDir, a->lowerDir));
        }
        for (const wem::LimbDirections* l : {lL, lR}) {
            const f32 out = wem::AngleDeg(l->upperDir, Vector3f{0, 0, -1});
            const f32 bend = wem::AngleDeg(l->upperDir, l->lowerDir);
            legOut.push_back(out);
            legForward.push_back(std::atan2(l->upperDir.x, -l->upperDir.z) * 180.0f / 3.14159265f);
            legOutward.push_back(std::atan2(SideSign(l->side) * l->upperDir.y, -l->upperDir.z) * 180.0f / 3.14159265f);
            knee.push_back(bend);
            if (out <= 20.0f)
                kneeHumanoid.push_back(bend);
            if (Have(l->bone)) {
                footOut.push_back(SideSign(l->side) * wem::HeadingDeg(l->bone));
                footPitch.push_back(wem::PitchDeg(l->bone));
            }
        }
        anklesLevel.push_back(100.0f * (lL->endHeight - lR->endHeight) / std::max(b.height, 1e-3f));
        // The band's second bone: each Lower against the table's, carried by
        // the turn that stands the table's Upper where this one stands — for
        // the limbs whose Upper the band already admits.
        for (const wem::LimbDirections* d : {aL, aR, lL, lR}) {
            const wem::TPoseCanon table;
            const Vector3f upper = table.Direction(d->limb, d->side, wem::RigRole::Upper);
            const Vector3f lower = table.Direction(d->limb, d->side, wem::RigRole::Lower);
            if (wem::AngleDeg(d->upperDir, upper) > table.spreadDeg)
                continue;
            const Vector3f axis = ::whiteout::cross(upper, d->upperDir);
            const f32 angle = wem::AngleDeg(upper, d->upperDir) * 3.14159265f / 180.0f;
            const Vector3f carried = axis.length() > 1e-9f
                                         ? Quaternion::from_axis_angle(axis.normalized(), angle).rotate_vector(lower)
                                         : lower;
            bendOff[d->limb == wem::RigLimb::Arm ? "arm" : "leg"].push_back(wem::AngleDeg(d->lowerDir, carried));
        }
        for (const wem::TPoseScoreRow& r : u.tableAtBind.rows)
            if (r.kind == wem::TPoseScoreKind::Aim)
                offTable[RowLabel(r)].push_back(r.value);
        if (Have(lL->bone) && Have(lR->bone))
            feetMirrored.push_back(wem::HeadingDeg(lL->bone) + wem::HeadingDeg(lR->bone));
        armsMirrored.push_back(wem::DroopDeg(aL->upperDir) - wem::DroopDeg(aR->upperDir));
        hipsOffY.push_back(wem::LineAngleDeg(b.hips, Vector3f{0, 1, 0}));
        if (Have(b.headBone))
            headOffZ.push_back(wem::AngleDeg(b.headBone, Vector3f{0, 0, 1}));
    }
    const wem::TPoseCanon canon;
    const Stat sDroop = StatOf(droop, 5), sBack = StatOf(back, 5), sElbow = StatOf(elbow, 5);
    const Stat sLegOut = StatOf(legOut, 5), sKnee = StatOf(knee, 5), sKneeHumanoid = StatOf(kneeHumanoid, 5);
    const Stat sFootOut = StatOf(footOut, 5), sFootPitch = StatOf(footPitch, 5);
    std::string spread;
    for (const auto& [what, xs] : offTable)
        spread += Line((what + ", off the table at the bind").c_str(), StatOf(xs, 20), 20);
    std::map<std::string, f32> bendP95;
    for (const auto& [what, xs] : bendOff) {
        std::vector<f32> sorted = xs;
        std::sort(sorted.begin(), sorted.end());
        const auto at = [&](f32 q) { return sorted[std::min(sorted.size() - 1, static_cast<usize>(q * sorted.size()))]; };
        bendP95[what] = at(0.95f);
        spread += Line((what + " lower off the table's, carried by its upper").c_str(), StatOf(xs, 20), 20);
        char tail[96];
        std::snprintf(tail, sizeof tail, "  (p75 %.1f, p95 %.1f, p99 %.1f)", static_cast<double>(at(0.75f)),
                      static_cast<double>(at(0.95f)), static_cast<double>(at(0.99f)));
        spread += tail;
    }
    WARN("HD, two arms two legs hips on +Y: "
         << people << " rigs (the canon)" << Line("upper arm below level", sDroop, 5)
         << Line("upper arm behind the Y axis", sBack, 5) << Line("elbow bend", sElbow, 5)
         << Line("upper leg off vertical", sLegOut, 5)
         << Line("upper leg forward of vertical (+X)", StatOf(legForward, 5), 5)
         << Line("upper leg outward of vertical", StatOf(legOutward, 5), 5)
         << Line("knee bend, every leg", sKnee, 5)
         << Line("knee bend, legs within 20 deg of vertical", sKneeHumanoid, 5)
         << Line("foot heading, toe-out", sFootOut, 5) << Line("foot bone pitch (- is down)", sFootPitch, 5)
         << Line("ankles level L-R, % of height", StatOf(anklesLevel, 0.5f), 0.5f, "%")
         << Line("feet headings L+R (0 = mirrored)", StatOf(feetMirrored, 5), 5)
         << Line("arms droop L-R (0 = mirrored)", StatOf(armsMirrored, 5), 5)
         << Line("hip axis off +Y", StatOf(hipsOffY, 0.5f), 0.5f)
         << Line("head bone off +Z", StatOf(headOffZ, 5), 5)
         << "\nThe person rigs, each role against the table (the spread a band must cover):" << spread);
    REQUIRE(people > 100u);
    // The defaults ARE these medians: a constant cannot drift from the
    // measurement it came from.
    CHECK(std::fabs(sDroop.median - canon.armDownDeg) <= 2.0f);
    CHECK(std::fabs(sBack.median - canon.armBackDeg) <= 2.0f);
    CHECK(std::fabs(sElbow.median - canon.elbowDeg) <= 2.0f);
    CHECK(std::fabs(StatOf(legOutward, 5).median - canon.legOutDeg) <= 2.0f);
    CHECK(std::fabs(StatOf(legForward, 5).median - canon.legForwardDeg) <= 2.0f);
    CHECK(std::fabs(sKneeHumanoid.median - canon.kneeDeg) <= 2.0f);
    CHECK(std::fabs(sFootOut.median - canon.footOutDeg) <= 2.0f);
    // And the band's second bone is HD's own 95th percentile.
    CHECK(std::fabs(bendP95["arm"] - canon.elbowSpreadDeg) <= 2.0f);
    CHECK(std::fabs(bendP95["leg"] - canon.kneeSpreadDeg) <= 2.0f);
}

TEST_CASE("a correct rig is left alone", "[canon][corpus]") {
    // G-HD (R§5): over every HD unit with a rig, what the solve turns and how
    // far the ankles move. Reported here; asserted at 2 degrees and 0.5 units
    // when R6 lands.
    const Sweep& s = InstallSweep();
    if (!s.install)
        SKIP("no Warcraft III install with a CASC storage");
    std::map<std::string, std::vector<f32>> turned; // per role: bind direction vs solved
    std::vector<f32> maxTurn, ankleMove, footUpAfter, elbowAfter, kneeAfter, footPitchAfter;
    std::map<int, std::vector<f32>> ankleByKnee; // knee bend band at the bind -> ankle z move
    // The same, solved as its own twin.
    std::vector<f32> selfJoint, selfEnd, selfAnkle, selfAny, trunkSelf;
    std::map<int, std::vector<f32>> selfAnkleByKnee;
    std::vector<std::string> selfTurned; // the units whose Upper or Lower turned 2 degrees
    u32 rigged = 0, untouched = 0, left = 0;
    for (const Unit& u : s.units) {
        if (!u.hd)
            continue;
        if (u.bind.limbs.empty()) {
            ++untouched;
            continue;
        }
        ++rigged;
        left += u.joints == 0 ? 1u : 0u;
        maxTurn.push_back(u.maxTurnDeg);
        selfJoint.push_back(u.selfMaxJointTurnDeg);
        selfAny.push_back(u.selfMaxAnyTurnDeg);
        trunkSelf.push_back(u.trunkSelfMaxTurnDeg);
        selfEnd.push_back(u.selfMaxEndTurnDeg);
        if (u.selfMaxJointTurnDeg >= 2.0f)
            selfTurned.push_back(u.name);
        for (const wem::LimbDirections& b : u.bind.limbs) {
            const wem::LimbDirections* a = nullptr;
            const wem::LimbDirections* own = nullptr;
            for (const wem::LimbDirections& d : u.solved.limbs)
                if (d.end == b.end)
                    a = &d;
            for (const wem::LimbDirections& d : u.selfSolved.limbs)
                if (d.end == b.end)
                    own = &d;
            if (own != nullptr && b.limb == wem::RigLimb::Leg) {
                const f32 bend = wem::AngleDeg(b.upperDir, b.lowerDir);
                selfAnkle.push_back(own->endHeight - b.endHeight);
                selfAnkleByKnee[bend < 10 ? 0 : bend < 20 ? 1 : bend < 40 ? 2 : 3].push_back(own->endHeight -
                                                                                              b.endHeight);
            }
            if (a == nullptr)
                continue;
            turned[RoleName(b.limb, wem::RigRole::Upper)].push_back(wem::AngleDeg(b.upperDir, a->upperDir));
            turned[RoleName(b.limb, wem::RigRole::Lower)].push_back(wem::AngleDeg(b.lowerDir, a->lowerDir));
            if (Have(b.bone) && Have(a->bone))
                turned[RoleName(b.limb, wem::RigRole::End) + " bone"].push_back(wem::AngleDeg(b.bone, a->bone));
            if (b.limb == wem::RigLimb::Leg) {
                ankleMove.push_back(a->endHeight - b.endHeight);
                footUpAfter.push_back(wem::AngleDeg(a->up, Vector3f{0, 0, 1}));
                kneeAfter.push_back(wem::AngleDeg(a->upperDir, a->lowerDir));
                if (Have(a->bone))
                    footPitchAfter.push_back(wem::PitchDeg(a->bone));
                const f32 bend = wem::AngleDeg(b.upperDir, b.lowerDir);
                const int band = bend < 10 ? 0 : bend < 20 ? 1 : bend < 40 ? 2 : 3;
                ankleByKnee[band].push_back(a->endHeight - b.endHeight);
            } else {
                elbowAfter.push_back(wem::AngleDeg(a->upperDir, a->lowerDir));
            }
        }
    }
    std::string rows;
    for (const auto& [role, xs] : turned)
        rows += Line((role + " turned by the solve").c_str(), StatOf(xs, 5), 5);
    static const char* const kBands[] = {"0-10", "10-20", "20-40", "40-90"};
    std::string bands;
    for (const auto& [band, xs] : ankleByKnee)
        bands += Line((std::string("knee bent ") + kBands[band] + " at the bind: ankle moved in z").c_str(),
                      StatOf(xs, 0.5f), 0.5f, "units");
    std::string selfBands;
    for (const auto& [band, xs] : selfAnkleByKnee)
        selfBands += Line((std::string("as its own twin, knee bent ") + kBands[band] + ": ankle moved in z").c_str(),
                          StatOf(xs, 0.5f), 0.5f, "units");
    std::string turnedList;
    for (usize i = 0; i < selfTurned.size() && i < 12; ++i)
        turnedList += (i ? ", " : "") + selfTurned[i];
    // The same rigs against the table: how far a correct rig sits from the
    // medians (the spread a table-aimed solve has to leave alone), and where
    // the solve puts it.
    std::map<std::string, std::vector<f32>> tableBefore, tableAfter;
    for (const Unit& u : s.units) {
        if (!u.hd || u.bind.limbs.empty())
            continue;
        for (const wem::TPoseScoreRow& r : u.tableAtBind.rows)
            tableBefore[RowLabel(r)].push_back(r.value);
        for (const wem::TPoseScoreRow& r : u.tableAfter.rows)
            tableAfter[RowLabel(r)].push_back(r.value);
    }
    WARN("HD units with a rig " << rigged << ", without one " << untouched << ", left whole by the band " << left << rows
                                << Line("largest joint turn in the model", StatOf(maxTurn, 2), 2)
                                << Line("ankle moved in z", StatOf(ankleMove, 0.5f), 0.5f, "units")
                                << Line("foot up off +Z after", StatOf(footUpAfter, 2), 2)
                                << Line("elbow bend after", StatOf(elbowAfter, 3), 3)
                                << Line("knee bend after", StatOf(kneeAfter, 3), 3)
                                << Line("foot bone pitch after", StatOf(footPitchAfter, 5), 5) << bands
                                << Line("as its own twin: largest Upper/Lower turn", StatOf(selfJoint, 2), 2)
                                << Line("as its own twin: largest End turn", StatOf(selfEnd, 2), 2)
                                << Line("as its own twin: ankle moved in z", StatOf(selfAnkle, 0.5f), 0.5f, "units")
                                << selfBands << "\n  turned 2 deg or more as its own twin (" << selfTurned.size()
                                << "): " << turnedList
                                << "\nHD, scored against the table (the canon's spread):"
                                << ScoreTable(tableBefore, tableAfter));
    CHECK(rigged > 400u);
    // R3 (G-HD): a Reforged rig handed over as its own twin has no Upper or
    // Lower turned by 2 degrees, and its ankles stay where they were in every
    // band of knee bend — the bend is kept, not straightened. The Ends are
    // R4's row.
    CHECK(selfTurned.empty());
    // R4: nor any End — a foot turns about +Z to its own heading, a hand
    // rolls onto its own fingers — and every foot stays flat.
    CHECK(StatOf(selfEnd, 2).within == 100.0f);
    // R6 (G-HD complete): no joint at all — the frame, the trunk, the limbs.
    CHECK(StatOf(selfAny, 2).within == 100.0f);
    WARN("Q1, the trunk rule on:" << Line("HD as its own twin: largest turn", StatOf(trunkSelf, 2), 2));
    CHECK(StatOf(footUpAfter, 2).within == 100.0f);
    for (const auto& [band, xs] : selfAnkleByKnee) {
        INFO("knee bent " << kBands[band] << " at the bind");
        CHECK(std::fabs(StatOf(xs, 0.5f).median) < 0.5f);
    }
}

TEST_CASE("the broken rigs reach the twin", "[canon][corpus]") {
    // G-twin (R§5): the DE units whose bind differs from their HD twin's, scored
    // role by role against that twin — as the file ships and after the solve.
    // Reported here; each phase asserts its own rows (R2 the upper arm, R3 the
    // rest of the limbs, R4 the feet, R5 the ankles, R6 the head and hips).
    const Sweep& s = InstallSweep();
    if (!s.install)
        SKIP("no Warcraft III install with a CASC storage");
    u32 twins = 0, identical = 0, differs = 0, unmatched = 0, deOnly = 0;
    std::string legMisses;
    std::vector<f32> heads, trunkHeads;
    std::string ankleMisses;
    std::map<std::string, std::vector<f32>> atBind, afterSolve, onlyBefore, onlyAfter;
    // The legs levelling bent, apart: their aim is traded for a level stance.
    std::vector<f32> raisedBy, raisedAim, notRaisedLegUpper, notRaisedLegLower;
    // Ankles on two-legged rigs, and on rigs with more legs a side: the second
    // pair their legs with the twin's by order, and DE and HD number a
    // spider's legs differently (an open item).
    std::vector<f32> anklesBiped, anklesMany;
    const auto label = RowLabel;
    for (const Unit& u : s.units) {
        if (u.hd)
            continue;
        if (!u.twin) {
            ++deOnly;
            continue;
        }
        ++twins;
        if (u.common == 0) {
            ++unmatched;
            continue;
        }
        if (!u.differs) {
            ++identical;
            continue;
        }
        ++differs;
        f32 worstLeg = 0;
        for (const wem::TPoseScoreRow& r : u.afterSolve.rows)
            if (r.kind == wem::TPoseScoreKind::Aim && r.limb == wem::RigLimb::Leg && r.role != wem::RigRole::End)
                worstLeg = std::max(worstLeg, r.value);
        for (const wem::TPoseScoreRow& r : u.afterSolve.rows)
            if (r.kind == wem::TPoseScoreKind::AnkleHeight && r.value > 0.5f && ankleMisses.size() < 2000)
                ankleMisses += u.name + " " + std::to_string(r.value).substr(0, 4) + ", ";
        if (worstLeg > 5.0f && legMisses.size() < 2000)
            legMisses += u.name + " " + std::to_string(static_cast<int>(worstLeg)) + ", ";
        for (const wem::TPoseScoreRow& r : u.atBind.rows)
            atBind[label(r)].push_back(r.value);
        for (const wem::TPoseScoreRow& r : u.afterSolve.rows) {
            afterSolve[label(r)].push_back(r.value);
            if (r.kind == wem::TPoseScoreKind::Aim && r.limb == wem::RigLimb::Leg && r.role != wem::RigRole::End) {
                if (u.raisedJoints.count(r.node))
                    raisedAim.push_back(r.value);
                else
                    (r.role == wem::RigRole::Upper ? notRaisedLegUpper : notRaisedLegLower).push_back(r.value);
            }
        }
        raisedBy.insert(raisedBy.end(), u.raised.begin(), u.raised.end());
        if (u.headDeg >= 0)
            heads.push_back(u.headDeg);
        if (u.trunkHeadDeg >= 0)
            trunkHeads.push_back(u.trunkHeadDeg);
        u32 leftLegs = 0;
        for (const wem::LimbDirections& d : u.bind.limbs)
            leftLegs += d.limb == wem::RigLimb::Leg && d.side == wem::RigSide::Left ? 1u : 0u;
        for (const wem::TPoseScoreRow& r : u.afterSolve.rows)
            if (r.kind == wem::TPoseScoreKind::AnkleHeight)
                (leftLegs > 1 ? anklesMany : anklesBiped).push_back(r.value);
    }
    // The DE units with no twin at all, against the table: what the canon
    // alone does for them.
    for (const Unit& u : s.units) {
        if (u.hd || u.twin || u.bind.limbs.empty())
            continue;
        for (const wem::TPoseScoreRow& r : u.tableAtBind.rows)
            onlyBefore[label(r)].push_back(r.value);
        for (const wem::TPoseScoreRow& r : u.tableAfter.rows)
            onlyAfter[label(r)].push_back(r.value);
    }
    WARN("DE units with an HD twin " << twins << ": identical " << identical << ", differs " << differs
                                     << ", no role in common " << unmatched << "; DE-only " << deOnly
                                     << "\nThe differing twins, scored against the HD twin's bind:"
                                     << ScoreTable(atBind, afterSolve)
                                     << "\nThe DE-only units, scored against the table:"
                                     << ScoreTable(onlyBefore, onlyAfter)
                                     << "\nLegs more than 5 deg off the twin: " << legMisses
                                     << "\nAnkles off the twin's gap: " << ankleMisses
                                     << Line("legs raised to level, by", StatOf(raisedBy, 0.5f), 0.5f, "units")
                                     << Line("  and their joints then off the twin", StatOf(raisedAim, 5), 5)
                                     << Line("leg upper off the twin, not raised", StatOf(notRaisedLegUpper, 5), 5)
                                     << Line("leg lower off the twin, not raised", StatOf(notRaisedLegLower, 5), 5)
                                     << Line("ankles off the twin's gap, two legs", StatOf(anklesBiped, 0.5f), 0.5f, "units")
                                     << Line("ankles off the twin's gap, more legs a side", StatOf(anklesMany, 0.5f), 0.5f, "units")
                                     << "\nQ1:" << Line("head off the twin's, the rules as they stand", StatOf(heads, 5), 5)
                                     << Line("head off the twin's, trunk rule on", StatOf(trunkHeads, 5), 5));
    CHECK(differs > 100u);
    // R3 (G-twin): with the twin's directions as the targets, the limbs land
    // on them — nine in ten within 5 degrees, for the upper arm R2 deferred
    // and the three joints R3 owns.
    // R4 (G-twin): the hand aims along the twin's and rolls onto its
    // fingers, the feet head where the twin's do, mirrored and flat.
    for (const char* row : {"Aim: arm upper", "Aim: arm lower", "Aim: arm end", "Roll", "Heading: leg end",
                            "Mirror: leg end", "Level: leg end"}) {
        INFO(row);
        REQUIRE(afterSolve.count(row) == 1u);
        CHECK(StatOf(afterSolve[row], 5).within >= 90.0f);
    }
    // A leg lands on the twin unless levelling bent it: two legs of unequal
    // length cannot both hold the twin's directions and stand level, and the
    // stance wins (R5; the row says how far it was raised).
    CHECK(StatOf(notRaisedLegUpper, 5).within >= 90.0f);
    CHECK(StatOf(notRaisedLegLower, 5).within >= 90.0f);
    // R5 (G-twin): the ankles stand as the twin's do, on every rig that
    // stands on two legs.
    CHECK(StatOf(anklesBiped, 0.5f).within >= 95.0f);
}

// ---- EDIT_MODE_TPOSE_NEXT_PLAN.md: fingers, hands, trunk and head ----------

namespace {

using Rows = std::map<std::string, std::vector<f32>>;

void Collect(Rows& into, const wem::TPoseScore& score) {
    for (const wem::TPoseScoreRow& r : score.rows)
        into[RowLabel(r)].push_back(r.value);
}

/// The rows of several columns side by side: each row's median and its share
/// within @p within, one column a stage.
std::string Columns(const std::vector<std::pair<const char*, const Rows*>>& columns,
                    std::initializer_list<const char*> labels, f32 within) {
    std::string out = "\n  " + std::string(28, ' ');
    char cell[128];
    for (const auto& [name, rows] : columns) {
        std::snprintf(cell, sizeof cell, " | %-22s", name);
        out += cell;
    }
    for (const char* label : labels) {
        std::snprintf(cell, sizeof cell, "\n  %-28s", label);
        out += cell;
        for (const auto& [name, rows] : columns) {
            const auto it = rows->find(label);
            if (it == rows->end()) {
                std::snprintf(cell, sizeof cell, " | %-22s", "-");
            } else {
                const Stat st = StatOf(it->second, within);
                std::snprintf(cell, sizeof cell, " | %6.1f %5.1f%% n=%-6u", static_cast<double>(st.median),
                              static_cast<double>(st.within), st.n);
            }
            out += cell;
        }
    }
    return out;
}

f32 Wrapped(f32 deg) {
    while (deg > 180.0f)
        deg -= 360.0f;
    while (deg <= -180.0f)
        deg += 360.0f;
    return deg;
}

bool PersonShaped(const wem::RigDirections& b) {
    return b.Find(wem::RigLimb::Arm, wem::RigSide::Left) && b.Find(wem::RigLimb::Arm, wem::RigSide::Right) &&
           b.Find(wem::RigLimb::Leg, wem::RigSide::Left) && b.Find(wem::RigLimb::Leg, wem::RigSide::Right);
}

/// The DE units whose bind differs from their twin's.
bool Differing(const Unit& u) {
    return !u.hd && u.twin && u.common > 0 && u.differs;
}

} // namespace

TEST_CASE("the next round's rows", "[canon][corpus]") {
    // N0: the hand's palm and its fingers' curl, the trunk's shape, its twist
    // and its facing, at the bind and after each solve. Printed for the
    // phases after it to move; asserted only where they read 0 by construction.
    const Sweep& s = InstallSweep();
    if (!s.install)
        SKIP("no Warcraft III install with a CASC storage");

    // HD as its own twin: every row against a twin reads 0.
    Rows self;
    for (const Unit& u : s.units)
        if (u.hd)
            Collect(self, u.selfAtBind);

    // The differing DE units, five ways, and the face beside them.
    Rows bind, twin, none, twinOff, noneOff;
    std::vector<f32> faceBind, faceTwin, faceNone, faceTwinOff, faceNoneOff;
    std::vector<f32> lengthGap, riseGap, curlSame, curlOther, headNoTwinChange;
    for (const Unit& u : s.units) {
        if (!Differing(u))
            continue;
        Collect(bind, u.atBind);
        Collect(twin, u.afterSolve);
        Collect(none, u.noTwin);
        Collect(twinOff, u.trunkOffTwin);
        Collect(noneOff, u.trunkOffNoTwin);
        // N5 reads a hand with its twin's digit count apart from one without.
        for (const wem::TPoseScoreRow& r : u.afterSolve.rows)
            if (r.kind == wem::TPoseScoreKind::Curl)
                (u.sameDigits.count(r.node) != 0 ? curlSame : curlOther).push_back(r.value);
        // N2's one row read unit by unit: the head bone with no twin, the
        // trunk rule on, against where it was bound.
        f32 headBind = -1, headNone = -1;
        for (const wem::TPoseScoreRow& r : u.atBind.rows)
            headBind = r.kind == wem::TPoseScoreKind::Head ? r.value : headBind;
        for (const wem::TPoseScoreRow& r : u.noTwin.rows)
            headNone = r.kind == wem::TPoseScoreKind::Head ? r.value : headNone;
        if (headBind >= 0 && headNone >= 0)
            headNoTwinChange.push_back(headNone - headBind);
        for (const auto& [from, to] : {std::pair{u.faceBind, &faceBind}, std::pair{u.faceTwin, &faceTwin},
                                       std::pair{u.faceNoTwin, &faceNone}, std::pair{u.faceOffTwin, &faceTwinOff},
                                       std::pair{u.faceOffNoTwin, &faceNoneOff}})
            if (from >= 0)
                to->push_back(from);
        // The two samplings, at the bind: the one kept is the one that pairs
        // the same parts of two bodies.
        const Unit& hd = s.units[s.hdByKey.at(u.key)];
        if (!u.bind.trunkChain.empty() && !hd.bind.trunkChain.empty()) {
            f32 a = 0, b = 0;
            for (u32 k = 0; k < wem::kTrunkSamples; ++k) {
                a += wem::AngleDeg(u.bindLength.tangent[k], hd.bindLength.tangent[k]);
                b += wem::AngleDeg(u.bindRise.tangent[k], hd.bindRise.tangent[k]);
            }
            lengthGap.push_back(a / wem::kTrunkSamples);
            riseGap.push_back(b / wem::kTrunkSamples);
        }
    }
    const auto faces = [&](const char* label, const std::vector<f32>& xs) { return Line(label, StatOf(xs, 5), 5); };

    // The canon's candidates, from the HD rigs shaped like a person.
    std::map<std::string, std::vector<f32>> bends;
    std::vector<f32> palmOff, palmOffCanon, palmFlex, palmDeviate, roll, knuckleLine, handCurl, curlOffCanon;
    std::vector<f32> handTurn, digitTurn, trunkTurn, curveKept;
    u32 people = 0, named = 0, agree = 0;
    const wem::TPoseCanon canon;
    for (const Unit& u : s.units) {
        named += u.thumbNamed;
        agree += u.thumbAgree;
        if (!u.hd || !PersonShaped(u.bind))
            continue;
        ++people;
        handTurn.insert(handTurn.end(), u.handTurnDeg.begin(), u.handTurnDeg.end());
        digitTurn.insert(digitTurn.end(), u.digitTurnDeg.begin(), u.digitTurnDeg.end());
        trunkTurn.push_back(u.trunkNoTwinTurnDeg);
        if (u.curvatureBind >= 0)
            curveKept.push_back(u.curvatureAfter - u.curvatureBind);
        for (const wem::LimbDirections& d : u.bind.limbs) {
            if (d.limb != wem::RigLimb::Arm || !Have(d.palm))
                continue;
            std::vector<f32> curls;
            for (const wem::DigitDirections& g : d.digits) {
                curls.push_back(g.curl);
                for (usize i = 0; i < g.bends.size() && i < 3; ++i)
                    bends[std::string(g.thumb ? "thumb" : "finger") + " bend " + std::to_string(i)].push_back(
                        g.bends[i]);
            }
            // The curl the canon asks of the same digits, as `MeasureTPose`'s
            // Curl reads it: how far a correct hand sits from the canon.
            std::vector<f32> asked;
            for (const wem::DigitDirections& g : d.digits) {
                const std::array<f32, 3>& bend = g.thumb ? canon.thumbBendDeg : canon.fingerBendDeg;
                f32 sum = 0;
                for (usize i = 0; i < g.bends.size(); ++i)
                    sum += std::fabs(bend[std::min<usize>(i, 2)]);
                asked.push_back(sum);
            }
            std::sort(curls.begin(), curls.end());
            std::sort(asked.begin(), asked.end());
            handCurl.push_back(curls[curls.size() / 2]);
            curlOffCanon.push_back(std::fabs(curls[curls.size() / 2] - asked[asked.size() / 2]));
            const Vector3f f = d.lowerDir;
            const auto square = [&](const Vector3f& v) {
                const Vector3f o = v - f * f.dot(v);
                return o.length() > 1e-6f ? o * (1.0f / o.length()) : Vector3f{0, 0, 0};
            };
            palmOff.push_back(wem::AngleDeg(d.palm, f));
            palmOffCanon.push_back(wem::AngleDeg(d.palm, canon.Palm(f, d.normal, d.knuckles, d.side)));
            palmFlex.push_back(std::atan2(d.palm.dot(square(d.normal)), d.palm.dot(f)) * 180.0f / 3.14159265f);
            palmDeviate.push_back(SideSign(d.side) * std::atan2(d.palm.dot(square(d.knuckles)), d.palm.dot(f)) *
                                  180.0f / 3.14159265f);
            if (const std::optional<f32> r = wem::HandRollDeg(d))
                roll.push_back(*r);
            const Vector3f hinge = ::whiteout::cross(d.upperDir, d.lowerDir);
            if (hinge.length() > 0.09f)
                knuckleLine.push_back(wem::LineAngleDeg(square(d.knuckles), square(hinge)));
        }
    }
    std::string candidates;
    for (const auto& [what, xs] : bends) {
        const Stat st = StatOf(xs, 15);
        char tail[96];
        std::snprintf(tail, sizeof tail, " (p10 %.1f, p90 %.1f)", static_cast<double>(st.p10),
                      static_cast<double>(st.p90));
        candidates += Line(what.c_str(), st, 15) + tail;
    }
    // A correct hand's curl and palm off the canon's: the 95th percentile is
    // the band a hand is left inside, as the limbs' bands are HD's own.
    const auto p95Of = [](std::vector<f32> xs) {
        std::sort(xs.begin(), xs.end());
        return xs.empty() ? 0.0f : xs[std::min(xs.size() - 1, xs.size() * 95 / 100)];
    };
    const f32 curlP95 = p95Of(curlOffCanon);
    const f32 palmP95 = p95Of(palmOffCanon);
    {
        char tail[64];
        std::snprintf(tail, sizeof tail, " (p95 %.1f)", static_cast<double>(palmP95));
        candidates += Line("palm off the canon's palm", StatOf(palmOffCanon, canon.palmSpreadDeg), canon.palmSpreadDeg) +
                      tail;
    }
    candidates += Line("hand's curl off the canon's", StatOf(curlOffCanon, canon.fingerSpreadDeg), canon.fingerSpreadDeg);
    char p95[64];
    std::snprintf(p95, sizeof p95, " (p95 %.1f)", static_cast<double>(curlP95));
    candidates += p95;
    // The roll's go or no-go (N4): its share within 15 of the signed median.
    const f32 rollMedian = StatOf(roll, 15).median;
    std::vector<f32> rollOff;
    for (const f32 r : roll)
        rollOff.push_back(Wrapped(r - rollMedian));
    const Stat rollWithin = StatOf(rollOff, 15);

    WARN("N0 (EDIT_MODE_TPOSE_NEXT_PLAN.md): the differing twins, against the HD twin" << Columns(
             {{"bind", &bind}, {"twin", &twin}, {"no twin", &none}, {"twin, trunk off", &twinOff},
              {"no twin, trunk off", &noneOff}},
             {"Curl", "Palm", "Roll", "Aim: arm end", "Trunk", "Twist", "Facing", "Head"}, 5)
         << Columns({{"bind", &bind}, {"twin", &twin}, {"no twin", &none}, {"twin, trunk off", &twinOff},
                     {"no twin, trunk off", &noneOff}},
                    {"Curl", "Palm", "Roll", "Trunk"}, 10)
         << Columns({{"bind", &bind}, {"twin", &twin}, {"no twin", &none}, {"twin, trunk off", &twinOff},
                     {"no twin, trunk off", &noneOff}},
                    {"Curl", "Roll", "Trunk"}, 15)
         << "\nThe face (test-local; its floor is the two face rigs' own difference):"
         << faces("face off the twin's, at the bind", faceBind) << faces("  solved with the twin", faceTwin)
         << faces("  solved with no twin", faceNone) << faces("  with the twin, trunk off", faceTwinOff)
         << faces("  with no twin, trunk off", faceNoneOff)
         << "\nCurl solved with the twin:" << Line("hands with the twin's digit count", StatOf(curlSame, 10), 10)
         << Line("hands with another count", StatOf(curlOther, 20), 20)
         << "\nThe head bone with no twin:"
         << Line("off the twin's, less the bind's (+ is worse)", StatOf(headNoTwinChange, 2), 2)
         << "\nThe trunk's two samplings, off the twin's at the bind:"
         << Line("by share of the chain's length", StatOf(lengthGap, 5), 5)
         << Line("by share of the rise from the hips", StatOf(riseGap, 5), 5)
         << "\nThe canon's candidates, from " << people << " HD rigs shaped like a person:" << candidates
         << Line("hand's median curl", StatOf(handCurl, 15), 15) << Line("palm off the forearm", StatOf(palmOff, 10), 10)
         << Line("  toward the palm's normal", StatOf(palmFlex, 10), 10)
         << Line("  along the knuckles, thumb side mirrored", StatOf(palmDeviate, 10), 10)
         << Line("hand roll, signed (HandRollDeg)", StatOf(roll, 15), 15)
         << Line("  off its median: the go or no-go", rollWithin, 15)
         << Line("knuckle line off the elbow's axis, unsigned", StatOf(knuckleLine, 15), 15)
         << "\nThumbs named " << named << ", the shape agreeing on " << agree
         << "\nHD solved with no twin:" << Line("a hand's own turn", StatOf(handTurn, 2), 2)
         << Line("a hand's largest digit turn", StatOf(digitTurn, 2), 2)
         << Line("trunk rule on: largest trunk turn", StatOf(trunkTurn, 2), 2)
         << Line("trunk rule on: curvature after less the bind's", StatOf(curveKept, 1), 1));

    REQUIRE(people > 100u);
    // N0's gate: each row against a twin reads 0 on a rig scored against
    // itself — to the arccosine's rounding, which reads two copies of one unit
    // vector as up to 0.02 degrees apart.
    for (const char* row : {"Curl", "Palm", "Trunk", "Facing", "Roll"}) {
        INFO(row);
        REQUIRE(self.count(row) == 1u);
        CHECK(StatOf(self[row], 0.1f).within == 100.0f);
    }
    // N5's canon IS these medians (as "HD is the canon" pins the limbs'): a
    // finger's and a thumb's first two bends, and the band a hand is left in.
    for (u32 i = 0; i < 2; ++i) {
        INFO("bend " << i);
        CHECK(std::fabs(StatOf(bends["finger bend " + std::to_string(i)], 5).median - canon.fingerBendDeg[i]) <= 2.0f);
        CHECK(std::fabs(StatOf(bends["thumb bend " + std::to_string(i)], 5).median - canon.thumbBendDeg[i]) <= 2.0f);
    }
    CHECK(std::fabs(curlP95 - canon.fingerSpreadDeg) <= 2.0f);
    // N4's: the palm off its forearm, as two angles, and its band.
    CHECK(std::fabs(StatOf(palmFlex, 5).median - canon.palmFlexDeg) <= 2.0f);
    CHECK(std::fabs(StatOf(palmDeviate, 5).median - canon.palmDeviateDeg) <= 2.0f);
    CHECK(std::fabs(palmP95 - canon.palmSpreadDeg) <= 2.0f);

    // ---- The plan's gates, on its thresholds, where they hold (§12 says
    // which do not, and by how much; those are printed above). ----
    // N2, the trunk rule on, with the twin and without: the head faces as the
    // twin's and the trunk stands in the figure's middle plane.
    for (const Rows* rows : {&twin, &none}) {
        CHECK(StatOf(rows->at("Facing"), 5).within >= 90.0f);
        CHECK(StatOf(rows->at("Twist"), 5).median <= 1.0f);
    }
    // HD with no twin: a trunk joint turned on at most 3% of people, the curve
    // kept to a degree on 97%. Without a twin the face is no worse than bound.
    CHECK(100.0f - StatOf(trunkTurn, 2).within <= 3.0f);
    CHECK(StatOf(curveKept, 1).within >= 97.0f);
    CHECK(StatOf(faceNone, 5).median <= StatOf(faceBind, 5).median);
    // N3, with the twin: its shape, its head, and a face no worse than bound.
    CHECK(StatOf(twin.at("Trunk"), 10).median <= 6.0f);
    CHECK(StatOf(twin.at("Trunk"), 10).within >= 70.0f);
    CHECK(StatOf(twin.at("Head"), 5).within >= 80.0f);
    CHECK(StatOf(faceTwin, 5).median <= StatOf(faceBind, 5).median + 2.0f);
    // And every limb row R7 holds, the trunk rule on.
    for (const char* row : {"Aim: arm upper", "Aim: arm lower", "Aim: arm end", "Roll", "Heading: leg end",
                            "Mirror: leg end", "Level: leg end"}) {
        INFO(row);
        REQUIRE(twin.count(row) == 1u);
        CHECK(StatOf(twin.at(row), 5).within >= 90.0f);
    }
    // N4: the palm with the twin; without one, the palm no further off than
    // HD's own forearm plus 5; HD with no twin turns a hand on at most 5%.
    CHECK(StatOf(twin.at("Palm"), 10).within >= 90.0f);
    CHECK(StatOf(none.at("Palm"), 5).median <= StatOf(palmOff, 10).median + 5.0f);
    CHECK(100.0f - StatOf(handTurn, 2).within <= 5.0f);
    // N5: a hand with its twin's digit count takes its twin's curl.
    CHECK(StatOf(curlSame, 10).within >= 90.0f);
}

// ---- G-optimize (EDIT_MODE_REPOSING_PLAN.md P0, the DESIGN's §1.8 and Q8) ----

namespace {

/// The DE footman and its HD twin's bytes, or nothing without an install. One
/// with a CASC storage but no footman fails rather than passing unmeasured.
std::optional<std::pair<std::vector<u8>, std::vector<u8>>> FootmanPair() {
    io::FileContentProvider p;
    if (p.GamePath(ProductId::Wc3).empty())
        return std::nullopt;
    p.SetGame(ProductId::Wc3);
    if (!p.HasCasc())
        return std::nullopt;
    io::CascOpenKey key;
    key.root = p.InstallPath();
    std::string err;
    const auto casc = io::AcquireSharedCasc(key, err);
    INFO(err);
    REQUIRE(casc != nullptr);
    std::string de;
    for (const std::string& path : LayerPaths(*casc, "_de.w3mod:units"))
        if (de.empty() && EndsWith(Lower(path), "\\footman.mdx"))
            de = path;
    REQUIRE_FALSE(de.empty());
    std::string hd = de;
    hd.replace(Lower(hd).find("_de.w3mod:"), 10, "_hd.w3mod:");
    const auto a = p.ReadFile(de);
    const auto b = p.ReadFile(hd);
    REQUIRE((a && !a->empty() && b && !b->empty()));
    return std::pair{std::vector<u8>(a->begin(), a->end()), std::vector<u8>(b->begin(), b->end())};
}

wem::Document Opened(const std::vector<u8>& bytes, const std::optional<wem::OptimizeOptions>& optimize) {
    const wem::MdxConverter converter;
    wem::Result<wem::Document> imported = converter.importFromBytes(std::span<const u8>(bytes));
    REQUIRE(imported.ok());
    wem::Document doc = std::move(*imported.value);
    if (optimize) {
        // The footman names a FaceFX actor, and the pass leaves a model's
        // nodes alone unless it is told which bones the actor binds: read, as
        // the viewer reads it, through the tier the model is of.
        io::FileContentProvider storage;
        storage.SetGame(ProductId::Wc3);
        storage.SetArtTier(Wc3ArtTier::Definitive);
        wem::OptimizeOptions options = *optimize;
#if WDX_HAVE_FACE
        options.boundBones = face::BoundBonesThrough(storage);
#endif
        const wem::OptimizeReport report = wem::OptimizeDocument(doc, options);
        REQUIRE_FALSE(report.models[0].nodesKeptForActor);
    }
    wem::EnsureRig(doc.models[0]);
    return doc;
}

/// @p de solved against @p twin, and each End's turn in the model's space.
std::map<std::string, Quaternion> EndTurns(wem::Document& de, const wem::RigDirections& twin) {
    wem::TPoseInputs inputs;
    inputs.donor = &twin;
    const wem::TPoseResult result = wem::SolveTPose(de, 0, wem::TPoseRules{}, inputs);
    const std::vector<wem::Transform> rest = wem::TPoseRest(de.models[0], result);
    std::map<std::string, Quaternion> out;
    const wem::NodeTree& tree = de.models[0].nodes;
    for (u32 n = 0; n < tree.size(); ++n)
        if (tree.nodes[n].rig.role == wem::RigRole::End)
            out[tree.nodes[n].name] = rest[n].rotation.normalized();
    return out;
}

/// An arctangent of the turn between them: an arccosine of their dot reads a
/// rounding in one unit quaternion's length as 0.04 degrees.
f32 TurnApartDeg(const Quaternion& a, const Quaternion& b) {
    const Quaternion d = a.conjugate() * b;
    const f32 sine = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
    return 2.0f * std::atan2(sine, std::fabs(d.w)) * 180.0f / 3.14159265358979323846f;
}

} // namespace

TEST_CASE("the optimize on import leaves the solved hands alone", "[canon][optimize][corpus]") {
    const auto pair = FootmanPair();
    if (!pair)
        SKIP("no Warcraft III install with a CASC storage: G-optimize not measured");
#if !WDX_HAVE_FACE
    SKIP("built without FrostFace: the footman's actor cannot be read");
#endif
    // The viewer's defaults, and those plus what Edit Mode's import keeps.
    const wem::OptimizeOptions plain;
    wem::OptimizeOptions import;
    import.keepNodes = wem::TPoseNodes;
    wem::Document raw = Opened(pair->first, std::nullopt);
    wem::Document optimized = Opened(pair->first, plain);
    wem::Document imported = Opened(pair->first, import);
    const wem::RigDirections twin = wem::DirectionsAtBind(Opened(pair->second, std::nullopt).models[0]);

    const std::map<std::string, Quaternion> reference = EndTurns(raw, twin);
    const std::map<std::string, Quaternion> withoutKeep = EndTurns(optimized, twin);
    const std::map<std::string, Quaternion> onImport = EndTurns(imported, twin);
    REQUIRE_FALSE(reference.empty());
    f32 worstPlain = 0, worstImport = 0;
    for (const auto& [name, turn] : reference) {
        const auto a = withoutKeep.find(name);
        const auto b = onImport.find(name);
        REQUIRE(b != onImport.end());
        // The plain optimize is the comparison, not the gate.
        const f32 degPlain = a != withoutKeep.end() ? TurnApartDeg(turn, a->second) : -1.0f;
        const f32 degImport = TurnApartDeg(turn, b->second);
        std::printf("[g-optimize] %-18s optimized: %6.1f deg; on import: %6.3f deg\n", name.c_str(),
                    static_cast<double>(degPlain), static_cast<double>(degImport));
        worstPlain = std::max(worstPlain, degPlain);
        worstImport = std::max(worstImport, degImport);
        // Every node the solve reads is kept, the fingers the hand rolls by
        // among them: exact.
        CHECK(degImport < 0.001f);
    }
    const u32 rawNodes = raw.models[0].nodes.size();
    const u32 importNodes = imported.models[0].nodes.size();
    const u32 plainNodes = optimized.models[0].nodes.size();
    std::printf("[g-optimize] worst End: %.1f deg optimized, %.3f deg on import; nodes %u raw, %u on import, "
                "%u optimized\n",
                static_cast<double>(worstPlain), static_cast<double>(worstImport), rawNodes, importNodes,
                plainNodes);
    // The import still optimizes, and keeps only a few more than the plain one:
    // 129 of 134 on the DE footman, against 119. Both keep what its FaceFX
    // actor binds.
    CHECK(importNodes < rawNodes);
    CHECK(importNodes > plainNodes);
    CHECK(importNodes - plainNodes <= 12u);
}
