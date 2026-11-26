// G-P (EDIT_MODE_PHYSICS_REDESIGN.md §15, plan R9): Problems. Each check fires
// on a case made for it, its Fix clears it, and adds no other problem; and a
// ragdoll made from the rig, its masses balanced and its overlaps cleared, has
// none but one: the sword the rig welds to the hand lies in the forearm, and
// no radius parts them without making a needle of it.
#include "edit/physics_create.h"
#include "edit/physics_problems.h"
#include "edit/physics_ragdoll.h"
#include "edit/physics_tune.h"
#include "physics_humanoid.h"

#include <catch2/catch_test_macros.hpp>

#include <functional>
#include <map>
#include <string>
#include <vector>

using namespace whiteout;
using namespace physics_fixture;
namespace edit = whiteout::flakes::edit;
using edit::ProblemKind;

namespace {

struct Ragdolled {
    Document document = Humanoid();
    Ragdolled() {
        REQUIRE_FALSE(edit::RagdollFromRig(document, 0, "Ragdoll", nullptr).empty());
        const std::vector<u32> bodies = document.models[0].physics.rigs.front().bodies;
        edit::BalanceMasses(document, 0, bodies);
        edit::ClearOverlaps(document, 0, bodies);
    }
    Model& Get() {
        return document.models[0];
    }
    PhysicsJoint& Above(u32 node) {
        const u32 body = Get().physics.firstBodyOn(node)->id;
        for (PhysicsJoint& joint : Get().physics.joints)
            if (joint.bodyB == body)
                return joint;
        FAIL("no joint above");
        return Get().physics.joints.front();
    }
    PhysicsBody& On(u32 node) {
        return *Get().physics.body(Get().physics.firstBodyOn(node)->id);
    }
};

std::map<ProblemKind, u32> Counts(const Document& document) {
    std::map<ProblemKind, u32> counts;
    for (const edit::PhysicsProblem& problem : edit::FindProblems(document, 0))
        ++counts[problem.kind];
    return counts;
}

std::string Listed(const Document& document) {
    std::string out;
    for (const edit::PhysicsProblem& problem : edit::FindProblems(document, 0))
        out += std::to_string(static_cast<int>(problem.kind)) + " " + problem.key + " " + problem.subject + "\n";
    return out;
}

} // namespace

TEST_CASE("a ragdoll from the rig, balanced and its overlaps cleared, has no problems", "[physics][problems]") {
    Ragdolled rig;
    INFO(Listed(rig.document));
    // But the one no radius parts without making a needle: the sword, welded
    // along the hand, lying in the forearm.
    const std::vector<edit::PhysicsProblem> problems = edit::FindProblems(rig.document, 0);
    REQUIRE(problems.size() == 1);
    CHECK(problems.front().kind == ProblemKind::Overlap);
    CHECK(problems.front().subject.find("sword") != std::string::npos);
}

TEST_CASE("each check fires, its Fix clears it, and adds no other", "[physics][problems]") {
    struct Case {
        ProblemKind kind;
        std::function<void(Ragdolled&)> make;
    };
    const std::vector<Case> cases = {
        {ProblemKind::FramesDisagree, [](Ragdolled& r) { r.Above(kShinL).frameB.data[3][0] += 3.0f; }},
        {ProblemKind::PivotOutside,
         [](Ragdolled& r) {
             PhysicsJoint& joint = r.Above(kShinL);
             Matrix44f frame = edit::JointFrame(r.Get(), joint);
             frame.data[3][2] += 30.0f;
             edit::fit::PlaceJoint(joint, r.Get().nodes, frame, r.Get().physics.body(joint.bodyA)->node,
                                   r.Get().physics.body(joint.bodyB)->node);
         }},
        {ProblemKind::MassRatio,
         [](Ragdolled& r) {
             for (PhysicsShape& shape : r.On(kFootL).shapes)
                 shape.material.density *= 1000.0f;
         }},
        {ProblemKind::Overlap,
         [](Ragdolled& r) {
             // The left thigh reaching a little into the right one, which is
             // made the heavier, so the left one gives way.
             const auto [la, lb] = edit::fit::AxisOf(r.Get(), r.On(kThighL));
             const auto [ra, rb] = edit::fit::AxisOf(r.Get(), r.On(kThighR));
             const auto [p, q] = edit::fit::Closest(la, lb, ra, rb);
             r.On(kThighL).shapes.front().radius = (p - q).length() - r.On(kThighR).shapes.front().radius + 0.3f;
             r.On(kThighR).shapes.front().material.density *= 5.0f;
         }},
        {ProblemKind::Unjoined,
         [](Ragdolled& r) {
             const u32 id = r.Above(kFootL).id;
             std::erase_if(r.Get().physics.joints, [id](const PhysicsJoint& j) { return j.id == id; });
         }},
        {ProblemKind::HingeFree, [](Ragdolled& r) { r.Above(kShinL).limitEnabled = false; }},
        {ProblemKind::Needle, [](Ragdolled& r) { r.On(kShinL).shapes.front().radius = 0.01f; }},
        {ProblemKind::NoSc2Material,
         [](Ragdolled& r) {
             r.document.declare(ProfileId::Sc2);
             r.On(kHead).sc2.reset();
             // Only the head is without one.
             for (PhysicsBody& body : r.Get().physics.bodies)
                 if (body.node != kHead && !body.sc2)
                     body.sc2 = Sc2BodyExtension{};
         }},
    };
    for (const Case& c : cases) {
        INFO("kind " << static_cast<int>(c.kind));
        Ragdolled rig;
        const std::map<ProblemKind, u32> start = Counts(rig.document);
        const u32 was = start.count(c.kind) != 0 ? start.at(c.kind) : 0u;
        c.make(rig);
        const std::map<ProblemKind, u32> made = Counts(rig.document);
        INFO(Listed(rig.document));
        REQUIRE(made.count(c.kind) != 0);
        REQUIRE(made.at(c.kind) > was);
        const auto rows = edit::FindProblems(rig.document, 0);
        const auto row = std::find_if(rows.begin(), rows.end(), [&](const edit::PhysicsProblem& p) { return p.kind == c.kind; });
        REQUIRE(row != rows.end());
        CHECK_FALSE(row->picks.empty());
        CHECK_FALSE(row->key.empty());
        REQUIRE_FALSE(edit::FixProblem(rig.document, 0, *row).empty());
        const std::map<ProblemKind, u32> fixed = Counts(rig.document);
        INFO("after: " << Listed(rig.document));
        CHECK((fixed.count(c.kind) != 0 ? fixed.at(c.kind) : 0u) == was);
        // A Fix may clear what its problem caused -- a needle's light shin is
        // a mass ratio too -- but never makes another.
        for (const auto& [kind, count] : fixed)
            CHECK(count <= (made.count(kind) != 0 ? made.at(kind) : 0u));
    }
}

TEST_CASE("a kind's rows fixed together clear every one of them", "[physics][problems]") {
    // Both feet far too heavy: two mass-ratio rows, the Edit tab's one header.
    Ragdolled rig;
    for (const u32 node : {kFootL, kFootR})
        for (PhysicsShape& shape : rig.On(node).shapes)
            shape.material.density *= 1000.0f;
    std::vector<edit::PhysicsProblem> rows;
    for (const edit::PhysicsProblem& problem : edit::FindProblems(rig.document, 0))
        if (problem.kind == ProblemKind::MassRatio)
            rows.push_back(problem);
    REQUIRE(rows.size() == 2);
    REQUIRE(edit::FixesTogether(rows.front().fix));
    const edit::PhysicsProblem merged = edit::MergedProblem(rows);
    CHECK(merged.picks.size() == edit::ProblemPicks(rows).size());
    REQUIRE_FALSE(edit::FixProblem(rig.document, 0, merged).empty());
    CHECK(Counts(rig.document).count(ProblemKind::MassRatio) == 0);
    // Join's never run together.
    CHECK_FALSE(edit::FixesTogether(edit::ProblemFix::Join));
    CHECK_FALSE(edit::FixesTogether(edit::ProblemFix::None));
    for (u8 k = 0; k < static_cast<u8>(ProblemKind::Target); ++k)
        CHECK(edit::ProblemKindKey(static_cast<ProblemKind>(k)) != nullptr);
}

// ---- StarCraft II (EDIT_MODE_SC2_PHYSICS_PLAN.md S8d) ------------------------

TEST_CASE("a StarCraft II body that switches itself is no loose dynamic body", "[physics][problems][sc2]") {
    Ragdolled rig;
    // Out of every ragdoll, as an .m3 import has its bodies.
    rig.Get().physics.rigs.clear();
    CHECK(Counts(rig.document)[ProblemKind::LooseDynamic] > 0);
    rig.document.declare(ProfileId::Sc2);
    rig.document.defaultProfile = ProfileId::Sc2;
    CHECK(Counts(rig.document).count(ProblemKind::LooseDynamic) == 0);
}

TEST_CASE("a Heroes target asks each body for its StarCraft II material", "[physics][problems][sc2]") {
    Ragdolled rig;
    for (PhysicsBody& body : rig.Get().physics.bodies)
        body.sc2.reset();
    CHECK(Counts(rig.document).count(ProblemKind::NoSc2Material) == 0);
    rig.document.declare(ProfileId::Heroes);
    CHECK(Counts(rig.document)[ProblemKind::NoSc2Material] == rig.Get().physics.bodies.size());
}

TEST_CASE("G-M5c StarCraft II's loose bodies are one group: two that overlap are a problem", "[physics][problems][sc2][modes]") {
    // EDIT_MODE_PHYSICS_MODES_REDESIGN.md §5.6: a shipped unit's bodies no
    // ragdoll holds still meet each other.
    Ragdolled rig;
    const auto [la, lb] = edit::fit::AxisOf(rig.Get(), rig.On(kThighL));
    const auto [ra, rb] = edit::fit::AxisOf(rig.Get(), rig.On(kThighR));
    const auto [p, q] = edit::fit::Closest(la, lb, ra, rb);
    rig.On(kThighL).shapes.front().radius = (p - q).length() - rig.On(kThighR).shapes.front().radius + 0.3f;
    rig.Get().physics.rigs.clear();
    // Under Warcraft III no group holds them: nothing to compare.
    CHECK(Counts(rig.document).count(ProblemKind::Overlap) == 0);
    rig.document.declare(ProfileId::Sc2);
    rig.document.defaultProfile = ProfileId::Sc2;
    const std::vector<edit::PhysicsProblem> rows = edit::FindProblems(rig.document, 0);
    const auto overlap = std::find_if(rows.begin(), rows.end(), [](const edit::PhysicsProblem& row) {
        return row.kind == ProblemKind::Overlap && row.subject.find("thigh") != std::string::npos;
    });
    INFO(Listed(rig.document));
    CHECK(overlap != rows.end());
}
