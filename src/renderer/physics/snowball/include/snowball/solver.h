//===----------------------------------------------------------------------===//
// snowball/solver.h -- sequential impulses over one island's contact manifolds.
//
// Modern Domino's contact solver. It runs on the island's own copies of the bodies' poses and
// velocities (`SolverData`), which the island writes back when it is done; the bodies' stored
// velocities stay at their pre-step values meanwhile, and restitution reads those -- the
// approach speed the body arrived with, not the one gravity has already added to.
//
// Per manifold, in this order every iteration: rolling resistance (a torque clamped by the
// rolling coefficient times the manifold's total normal impulse), friction (one 2x2 block on
// the patch centre, clamped to a circle), twist friction (about the normal, clamped by friction
// times the patch's RMS radius), then each point's normal impulse. Three properties are pinned:
//
//   * **Softness is selective.** Dynamic against static is always rigid; dynamic against
//     kinematic uses the dynamic fixture's `softContactHertz`/`DampingRatio` when the Hz is
//     positive; dynamic against dynamic goes soft at 10 Hz, zeta 0.7, once one mass exceeds ten
//     times the other. Soft points use Catto's CFM/ERP form with the bias floored at -0.25.
//   * **Restitution needs 2 m/s of approach**, and the bias is `e * vn`.
//   * **The position pass is mass-weighted**: each body moves by `P * invMass * mass` and turns
//     through its body-frame inverse inertia scaled by its mass, so the correction a stack
//     receives does not depend on the ratio of its members' masses. It leaves linearSlop of
//     overlap behind and has no maximum correction.
//===----------------------------------------------------------------------===//
#pragma once


#include "snowball/common_types.h"
#include "snowball/contact.h"
#include "snowball/math.h"
#include "snowball/alloc.h"

namespace snowball {

struct Body;
struct Fixture;
struct StepContext;

inline constexpr f32 kBaumgarte = 0.2f;
inline constexpr f32 kVelocityThreshold = 2.0f;

/// One island body as the solvers see it: pose and velocity copies, and the world-frame inverse
/// inertia computed once for the step.
struct SolverBody {
    Vec4 c{};
    Vec4 q{constants::kQuatIdentity};
    Vec4 v{};
    Vec4 w{};
    Mtx invInertiaWorld{};
};

/// @brief `R L R^T` at orientation `q`, as dmIsland::Solve builds it (WoW 0x1434A8280).
Mtx WorldInverseInertia(const Vec4& q, const Mtx& local);

/// Everything a constraint needs of its island.
struct SolverData {
    const StepContext* step{nullptr};
    Vector<SolverBody>* bodies{nullptr};
};

/// A contact and the island-local indices of its two bodies.
struct IslandContact {
    Contact* contact{nullptr};
    i32 indexA{-1};
    i32 indexB{-1};
};

class ContactSolver {
public:
    /// @brief Build the constraints and apply the warm start.
    ContactSolver(const Vector<Body>& bodies, const Vector<Fixture>& fixtures,
                  const Vector<IslandContact>& contacts, const SolverData& data);

    void SolveVelocityConstraints();

    /// @brief Push the remaining overlap out. True when the worst separation is within 1.5 slops.
    bool SolvePositionConstraints(f32 baumgarte);

    /// @brief Write the accumulated impulses back onto the manifolds, for the next step to find.
    void StoreImpulses();

private:
    struct Point {
        Vec4 rAxN{};        ///< rA x n
        Vec4 iArAxN{};      ///< invIA * (rA x n)
        Vec4 rBxN{};
        Vec4 iBrBxN{};
        f32 normalMass{0.0f};
        f32 gamma{0.0f};    ///< soft-contact CFM, zero when rigid
        f32 bias{0.0f};     ///< restitution plus soft-contact ERP
        f32 impulse{0.0f};
    };

    struct PositionPoint {
        Vec4 localA{};
        Vec4 localB{};
        f32 separation{0.0f};
        f32 mass{0.0f};
    };

    struct Constraint {
        Manifold* manifold{nullptr};
        i32 indexA{-1};
        i32 indexB{-1};
        f32 invMassA{0.0f};
        f32 invMassB{0.0f};
        f32 massA{0.0f};
        f32 massB{0.0f};
        Mtx invIA{};        ///< world frame, for the velocity pass
        Mtx invIB{};
        Mtx localInvIA{};   ///< body frame, for the position pass
        Mtx localInvIB{};
        Vec4 normal{};
        i32 count{0};
        i32 positionCount{0};   ///< zero for a soft pair: the spring alone holds it
        Point points[4]{};
        PositionPoint positionPoints[4]{};

        Vec4 tangent1{};
        Vec4 tangent2{};
        Vec4 rAxT1{}, rBxT1{}, rAxT2{}, rBxT2{};
        Vec4 iArAxT1{}, iBrBxT1{}, iArAxT2{}, iBrBxT2{};
        f32 k11{0.0f}, k12{0.0f}, k22{0.0f};   ///< the inverted 2x2 friction mass
        f32 twistMass{0.0f};
        f32 friction{0.0f};
        f32 twistFriction{0.0f};
        f32 rollingResistance{0.0f};
        Mtx rollingMass{};                      ///< inverse of IA + IB, when rolling applies
        f32 frictionImpulse[2]{};
        f32 twistImpulse{0.0f};
        Vec4 rollingImpulse{};
    };

    Vector<SolverBody>* bodies_{nullptr};
    Vector<Constraint> constraints_;
};

}  // namespace snowball
