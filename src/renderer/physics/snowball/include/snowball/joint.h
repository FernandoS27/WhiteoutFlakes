//===----------------------------------------------------------------------===//
// snowball/joint.h -- the joint families and the solver that runs them.
//
// Modern Domino's joints are Box2D 2.4's carried into three dimensions. Two shapes of def:
//
//   * **Point joints** (`distance`, `spherical`, `mouse`) join `localAnchorA` on A to
//     `localAnchorB` on B, each in its own body's frame.
//   * **Frame joints** (`prismatic`, `revolute`, `shoulder`, `weld`) join two frames,
//     `{localAnchor, localFrame}` per body, driving `xfA * frameA == xfB * frameB`. What each
//     leaves free is expressed in those frames: the revolute hinges and the shoulder twists
//     about z, the prismatic slides along z.
//
// The family numbers are the engine's and part of the contract: 1 position, 2 distance,
// 3 empty (no constraint), 4 mouse, 5 prismatic, 6 revolute, 7 shoulder, 8 spherical, 9 weld.
//
// Every joint solves before the contacts in both passes. Limits are real stops, motors come in
// two modes (1 springs toward zero at `motorHertz`, 2 drives a speed under a force ceiling),
// and the position pass is a full correction of what remains after the velocity pass.
//===----------------------------------------------------------------------===//
#pragma once


#include "snowball/common_types.h"
#include "snowball/math.h"
#include "snowball/transform.h"
#include "snowball/alloc.h"

namespace snowball {

struct Body;
struct SolverData;

enum class JointKind : i32 {
    Position = 1,
    Distance,
    Empty,
    Mouse,
    Prismatic,
    Revolute,
    Shoulder,
    Spherical,
    Weld,
};

inline constexpr i32 kJointKindCount = 9;

/// A shoulder's cone angle is clamped into this range on construction -- 10 and 170 degrees.
inline constexpr f32 kMinConeAngle = 0.17453294f;
inline constexpr f32 kMaxConeAngle = 2.9670599f;

/// A revolute's limits are clamped into [-2pi, 2pi] on construction.
inline constexpr f32 kMaxRevoluteAngle = 6.2831855f;

/// Motor modes: off, a spring toward zero, or a velocity drive.
enum class MotorMode : u8 { Off = 0, Spring = 1, Velocity = 2 };

struct JointDef {
    JointKind kind{JointKind::Spherical};
    i32 bodyA{-1};
    i32 bodyB{-1};
    bool collideConnected{false};

    Vec4 localAnchorA{};
    Vec4 localAnchorB{};
    /// Frame joints only: quaternions, scalar last, neutral (0,0,0,1).
    Vec4 localFrameA{constants::kQuatIdentity};
    Vec4 localFrameB{constants::kQuatIdentity};

    /// @name distance: a rod at min == max, a rope-like range otherwise, soft when hertz > 0.
    /// @{
    f32 minLength{0.0f};
    f32 maxLength{0.0f};
    f32 hertz{0.0f};
    f32 dampingRatio{0.0f};
    /// @}

    /// spherical: a torque ceiling on the relative spin. Zero is a frictionless ball joint.
    f32 frictionTorque{0.0f};

    /// @name limits -- revolute/shoulder twist (radians), prismatic translation
    /// @{
    f32 lower{0.0f};
    f32 upper{0.0f};
    bool enableLimit{false};
    f32 coneAngle{0.0f};   ///< shoulder only, clamped on construction
    /// @}

    /// @name motor -- revolute, shoulder, prismatic
    /// @{
    MotorMode motorMode{MotorMode::Off};
    f32 maxMotorTorque{0.0f};   ///< a force for the prismatic
    f32 motorHertz{0.0f};
    f32 motorDampingRatio{0.0f};
    f32 motorSpeed{0.0f};
    /// @}

    /// @name weld softness; zero hertz is rigid
    /// @{
    f32 angularHertz{0.0f};
    f32 linearHertz{0.0f};
    f32 angularDampingRatio{0.0f};
    f32 linearDampingRatio{0.0f};
    /// @}

    /// @name mouse -- drags B's `localAnchorB` (relative to B's origin) toward a world target,
    /// soft at hertz/dampingRatio
    /// @{
    Vec4 target{};
    f32 maxForce{0.0f};
    /// @}

    /// position: while B touches this fixture the spring runs at a tenth of `hertz`. -1 is none.
    i32 touchFixture{-1};
};

struct Joint {
    JointDef def{};
    i32 bodyA{-1};
    i32 bodyB{-1};
    bool collideConnected{false};
    f32 coneAngle{0.0f};   ///< as stored, after the clamp

    i32 next[2]{-1, -1};   ///< per side, the body's joint edge list
    i32 islandStamp{0};

    /// Solver state. Impulses persist between steps for the warm start; the rest is rebuilt
    /// each step. Only the joint's own family reads its slice.
    struct Distance {
        Vec4 axis{}, rAxU{}, rBxU{}, iArAxU{}, iBrBxU{};
        f32 lowerImpulse{0.0f}, upperImpulse{0.0f};
        f32 mass{0.0f}, gamma{0.0f}, lowerBias{0.0f}, upperBias{0.0f};
    } distance{};

    struct Mouse {
        Mtx cross{};    ///< `cross * x == x x rB`
        Mtx angular{};  ///< `angular * x == IB (rB x x)`
        Mtx mass{};
        Vec4 impulse{};
        Vec4 bias{};
        f32 gamma{0.0f};
    } mouse{};

    struct Position {
        f32 mass{0.0f}, gamma{0.0f};
        Vec4 bias{};
        Vec4 impulse{};
    } position{};

    /// Limit states shared by the revolute, shoulder twist and prismatic: 0 disabled, 1 inside,
    /// 2 at lower, 3 at upper, 4 equal limits.
    struct Prismatic {
        Vec4 localCentreA{}, localCentreB{};
        Vec4 perp1{}, perp2{}, axis{};
        Vec4 s1A{}, s1B{}, s2A{}, s2B{}, aA{}, aB{};
        f32 k11{0.0f}, k12{0.0f}, k22{0.0f};
        Vec4 perpImpulse{};
        Mtx angularMass{};
        Vec4 angularImpulse{};
        f32 motorMass{0.0f}, motorBias{0.0f}, motorGamma{0.0f}, maxMotor{0.0f};
        f32 motorImpulse{0.0f}, axialMass{0.0f}, limitImpulse{0.0f};
        f32 referenceTranslation{0.0f};
        u8 limitState{0};
    } prismatic{};

    struct Revolute {
        Vec4 localCentreA{}, localCentreB{};
        Mtx pointMass{};
        Vec4 axis{}, iAaxis{}, iBaxis{};
        Vec4 rA{}, rB{};
        Mtx gA{}, gB{};                    ///< `-I [r]x^T`: spin per unit point impulse
        Vec4 j0{}, j1{};                   ///< the swing Jacobian, from Init
        f32 s00{0.0f}, s01{0.0f}, s11{0.0f};   ///< inverse swing mass
        Vec4 swingImpulse{};
        Vec4 linearImpulse{};
        f32 motorImpulse{0.0f}, limitImpulse{0.0f};
        f32 motorBias{0.0f}, motorGamma{0.0f}, motorMass{0.0f}, maxMotor{0.0f};
        f32 axialMass{0.0f};
        f32 springTarget{0.0f};
        f32 mid{0.0f}, halfRange{0.0f};
        u8 limitState{0};
    } revolute{};

    struct Shoulder {
        Vec4 localCentreA{}, localCentreB{};
        Vec4 rA{}, rB{};
        Mtx gA{}, gB{};                    ///< as the revolute's
        Mtx pointMass{};
        Vec4 linearImpulse{};
        Mtx motorMass{};
        Vec4 motorImpulse{}, motorBias{}, motorGamma{};
        f32 maxMotor{0.0f};
        Vec4 motorVelocity{};                          ///< mode 2's target, in A's frame
        Vec4 motorTarget{constants::kQuatIdentity};    ///< mode 1's relative body rotation
        Vec4 twistAxis{}, iAtwist{}, iBtwist{};        ///< the twist axis is not unit length
        Vec4 swingAxis{}, iAswing{}, iBswing{};
        f32 twistMass{0.0f}, swingMass{0.0f};
        f32 twistImpulse{0.0f}, swingImpulse{0.0f};
        u8 limitState{0};   ///< the twist's
        u8 swingState{1};   ///< 1 inside the cone, 3 at it
    } shoulder{};

    struct Weld {
        Vec4 localCentreA{}, localCentreB{};
        Vec4 rA{}, rB{};
        Mtx angularMass{}, linearMass{};
        Vec4 angularImpulse{}, linearImpulse{};
        Vec4 angularGamma{}, angularBias{}, linearGamma{}, linearBias{};
        f32 maxAngular{0.0f}, maxAngularSquared{0.0f};
    } weld{};

    struct Spherical {
        Vec4 rA{}, rB{};
        Mtx linearMass{};    ///< inverse of the point constraint's K
        Mtx angularMass{};   ///< inverse of IA + IB, when friction applies
        Vec4 linearImpulse{};
        Vec4 angularImpulse{};
    } spherical{};
};

/// @brief Make a joint from its def, applying the construction-time clamps.
Joint MakeJoint(const JointDef& def);

/// @brief Point a spring motor (mode 1) at the bodies' relative rotation when A is turned `qA`
/// and B `qB`: a revolute's as its twist from the limit middle, a shoulder's as the rotation
/// itself. Other families are left alone.
void SetSpringTarget(Joint& joint, const Vec4& qA, const Vec4& qB);

/// A joint and the island-local indices of its two bodies.
struct IslandJoint {
    Joint* joint{nullptr};
    i32 indexA{-1};
    i32 indexB{-1};
    bool touching{false};   ///< position joints: B touches `touchFixture` this step
};

/// @brief Sequential impulses over the joints of one island.
class JointSolver {
public:
    /// @brief Build every joint's constraint and apply its warm start.
    JointSolver(const Vector<Body>& bodies, const Vector<IslandJoint>& joints,
                const SolverData& data);

    void SolveVelocityConstraints();
    void SolvePositionConstraints();

private:
    const Vector<Body>* bodies_{nullptr};
    Vector<IslandJoint> joints_;
    const SolverData* data_{nullptr};
};

}  // namespace snowball
