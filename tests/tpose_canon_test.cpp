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
#include <whiteout/models/wem/rigging/limbs.h>
#include <whiteout/models/wem/rigging/tpose.h>

#include "io/file_content_provider.h"
#include "io/storage/casc_registry.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <string>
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
    for (const wem::LimbDirections& d : de.limbs) {
        const wem::LimbDirections* t = hd.Find(d.limb, d.side);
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
                const wem::TPoseRules rules; // arms, legs, hands and feet, symmetry; the trunk off
                const wem::TPoseResult result = wem::SolveTPose(doc, 0, rules);
                const std::vector<wem::Transform> rest = wem::TPoseRest(model, result);
                u.solved = wem::DirectionsOf(model, rest);
                u.joints = static_cast<u32>(result.joints.size());
                for (const wem::TPoseJoint& j : result.joints)
                    u.maxTurnDeg = std::max(u.maxTurnDeg, j.turnDeg);
                u.tableAtBind = wem::MeasureTPose(model, wem::TPoseRest(model, wem::TPoseResult{}), canon, nullptr);
                u.tableAfter = wem::MeasureTPose(model, rest, canon, nullptr);
                if (!u.hd) {
                    const auto twin = s.hdByKey.find(u.key);
                    if (twin != s.hdByKey.end()) {
                        const wem::RigDirections& hd = s.units[twin->second].bind;
                        u.twin = true;
                        u.common = Compare(u.bind, hd, u.differs);
                        u.atBind = wem::MeasureTPose(model, wem::TPoseRest(model, wem::TPoseResult{}), canon, &hd);
                        u.afterSolve = wem::MeasureTPose(model, rest, canon, &hd);
                    }
                }
                if (u.hd)
                    s.hdByKey[u.key] = s.units.size();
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

TEST_CASE("HD is the canon", "[canon][corpus]") {
    const Sweep& s = InstallSweep();
    if (!s.install)
        SKIP("no Warcraft III install with a CASC storage");
    // The HD rigs shaped like a person: two arms, two legs, hips on +Y.
    std::vector<f32> droop, back, elbow, legOut, legForward, legOutward, knee, kneeHumanoid, footOut, footPitch;
    std::map<std::string, std::vector<f32>> offTable; // per role: the direction off the table's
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
        for (const wem::LimbDirections& b : u.bind.limbs) {
            const wem::LimbDirections* a = nullptr;
            for (const wem::LimbDirections& d : u.solved.limbs)
                if (d.end == b.end)
                    a = &d;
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
                                << "\nHD, scored against the table (the canon's spread):"
                                << ScoreTable(tableBefore, tableAfter));
    CHECK(rigged > 400u);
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
    std::map<std::string, std::vector<f32>> atBind, afterSolve, onlyBefore, onlyAfter;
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
        for (const wem::TPoseScoreRow& r : u.atBind.rows)
            atBind[label(r)].push_back(r.value);
        for (const wem::TPoseScoreRow& r : u.afterSolve.rows)
            afterSolve[label(r)].push_back(r.value);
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
                                     << ScoreTable(onlyBefore, onlyAfter));
    CHECK(differs > 100u);
}
