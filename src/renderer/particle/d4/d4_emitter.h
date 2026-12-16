#pragma once

// ============================================================================
// A Diablo IV particle system: `ParticleSystem_Spawn`'s accumulator, the
// birth (shape, velocity, state), `Particle_Update`'s motion in the game's
// order, and the billboard quads. The simulation is the game's; how a facing
// mode orients its quad is partly a reading, listed in D4_SUPPORT_PLAN.md §9.
// ============================================================================

#include "renderer/particle/base/particle_emitter.h"
#include "renderer/particle/d4/d4_emitter_desc.h"

#include <array>
#include <memory>
#include <vector>

namespace whiteout::flakes::renderer::particle::d4 {

/// A Hamilton quaternion (x, y, z, w), the game's layout.
struct Quat {
    f32 x = 0.0f, y = 0.0f, z = 0.0f, w = 1.0f;
};

Quat QuatMul(const Quat& a, const Quat& b);
Vector3f QuatRotate(const Quat& q, const Vector3f& v);
Quat QuatNormalize(const Quat& q);
/// `sub_1407F7480`: the shortest arc taking @p from onto @p to, both
/// normalised first.
Quat ArcBetween(const Vector3f& from, const Vector3f& to);
/// `sub_1422F0B10`, the game's sine and cosine.
void SinCos(f32 x, f32& s, f32& c);
/// `Quat_FromEulerRadians_q` (0x1407F7BB0): the turn by @p x, @p y and @p z
/// radians about X, Y and Z, each wrapped into [0, 2π] first. The game takes
/// them as (z, y, x).
Quat QuatFromEuler(f32 x, f32 y, f32 z);

/// What `ParticleSystem_BuildEmitterParams` (0x1407DD610) hands the sampler;
/// the comments are its offsets.
struct EmitterParams {
    ShapeKind kind = ShapeKind::Point; // +0
    Quat quat;                         // +4: the system's orientation
    Vector3f offset{0, 0, 0};          // +20: the birth position
    i32 facing = 0;                    // +32
    i32 distribution = 0;              // +36: the radius path's
    f32 radiusLo = 0.0f;               // +40
    f32 radiusRange = 0.0f;            // +44
    f32 arc = 3.1415927f;              // +48: the sphere's cone, the cylinder's wedge
    f32 heightLo = 0.0f;               // +56
    f32 heightRange = 0.0f;            // +60
    bool even = false;                 // +64
    f32 evenPhase = 0.0f;              // +76: Spawn's, set at index 0
    f32 edge = 0.0f;                   // +84
    bool outer = false;                // +88
    Vector3f boxLo{0, 0, 0};           // +120
    Vector3f boxHi{0, 0, 0};           // +132
};

/// `ParticleEmitter_SamplePosition` (0x140F5D2F0): particle @p index of the
/// @p count born this frame, its world position and normal. @p evenPhase is
/// the even cylinder's phase, drawn at index 0. False when an edge band
/// leaves nowhere to be born.
bool SampleEmitter(MwcRng& rng, const EmitterParams& p, i32 count, i32 index, f32& evenPhase, Vector3f& pos,
                   Vector3f& normal);

/// The noise model's block at P+504.
struct NoiseState {
    f32 timer = 0.0f, period = 0.0f;
    Vector3f target{0, 0, 0}, prev{0, 0, 0};
};

/// A scroll's state, `sub_140D55F20`'s block to +48 (Translation and
/// TranslationCurve).
struct ScrollState {
    f32 clock = 0.0f;                    // +0
    f32 u = 0.0f, uSpeed = 0.0f;         // +4, +8
    f32 uScale = 1.0f;                   // +12: the U scale scalar's
    f32 uRandom = 0.0f;                  // +16: the U curve's draw
    f32 v = 0.0f, vSpeed = 0.0f;         // +20, +24
    f32 vScale = 1.0f;                   // +28
    f32 vRandom = 0.0f;                  // +32
    f32 uSpeedBase = 0.0f;               // +36
    f32 vSpeedBase = 0.0f;               // +40
    f32 turn = 0.0f, turnSpeed = 0.0f;   // +44, +48
};

/// A texture's animation state, `sub_140D55F20`'s block from +56; the
/// comments are the frame kinds' offsets there.
struct TexAnimState {
    f32 prev = 0.0f;  // +0
    f32 frame = 0.0f; // +4: the frame; the curve's time
    i32 frameInt = 0; // +8: the frame drawn
    f32 limit = 0.0f; // +12: frames - 0.0001; the curve's duration
    f32 rate = 0.0f;  // +16
    f32 delay = 0.0f; // +20; the curve's frame count
    f32 start = 0.0f; // +24
    u32 seed = 0;     // +88: the curve's
    ScrollState scroll;
};

/// `sub_140D55F20`: a texture's state at birth off @p seed, the system
/// stream's word. @p global stands for the game's process-wide stream, which
/// a layer with its own random seed draws from; that layer's start also reads
/// the game's start time, taken as 0. @p c is the particle's texture context
/// (P+192) the scroll's scalars read; null skips them, as the game does.
void TexAnimInit(const TexAnim& t, u32 seed, MwcRng& global, TexAnimState& s, const EvalCtx* c = nullptr);
/// `sub_140D56710`: one step of @p dt. @p age and @p life are what an
/// over-life layer follows (ctx+4, ctx+8). @p clock is what a scroll with flag
/// 4 measures its step against; a billboard passes 0. Bit 0 when the frames
/// ended or wrapped.
u32 TexAnimStep(const TexAnim& t, TexAnimState& s, f32 dt, f32 age, f32 life, const EvalCtx* c = nullptr,
                f32 clock = 0.0f);

/// One texture's quad UVs, `sub_140FEA910` off `TexAnim_Evaluate` and then
/// `sub_140FEA830`'s flips: the corners in the game's order, (hi, hi),
/// (lo, hi), (hi, lo), (lo, lo), then the centre. A turned scroll leaves them
/// a parallelogram.
struct QuadUv {
    std::array<Vector2f, 4> corner{};
    Vector2f centre{0.0f, 0.0f};
};
/// @p rect is the quad's frame: the primary texture's (slot 1) current
/// frame for that texture, the whole texture for the others. @p c is the
/// texture context a TranslationCurve's paths read.
QuadUv TexAnimUv(const TexAnim& t, const TexAnimState& s, const TexFrame& rect, bool flipU, bool flipV,
                 const EvalCtx* c = nullptr);
/// `WrapAngle2Pi` (0x140751180): @p a into [0, 2π).
f32 Wrap2Pi(f32 a);
/// `ParticleBillboard_HalfSize`: the quad's half width and height, the height
/// stretched to the texel aspect of the primary texture's current frame.
/// @p frame becomes that frame, else stays the whole texture.
Vector2f BillboardHalfSize(f32 size, f32 axisX, f32 axisY, const TexAnim* primary, const TexAnimState* state,
                           TexFrame& frame);
/// `sub_140886850`: @p x as the particle vertex's half stores it (rounding
/// half up, a float denormal to zero), read back.
f32 VertexHalf(f32 x);

/// The view's fields a facing reads; the comments are their offsets in the
/// view `ParticleSystem_ApplyFacing_q` takes last.
struct FacingView {
    Quat quad;                 // +0x368: X right, Y up, Z toward the eye
    Quat actor;                // +0x388: X forward, Y left, Z up
    Vector3f forward{0, 0, 1}; // +0x398
};
/// The camera update's (0x140C47650) view fields off a camera's unit right,
/// up and forward; +0x388 is `sub_140B8FCF0`'s.
FacingView MakeFacingView(const Vector3f& right, const Vector3f& up, const Vector3f& forward);

/// What `ParticleSystem_ApplyFacing_q` reads besides the facing and the view,
/// as its billboard caller (`sub_140FEC1F0`) passes them.
struct FacingInput {
    /// sys+0x18 bit 18 or sys+0x14 bit 13: the frame is an actor's (X
    /// forward) rather than a quad's (Z toward the eye). @ref FacingActorFrame.
    bool actor = false;
    Vector3f sysPos{0, 0, 0}; // sys+0x178
    Quat spin;                // r9, turned in last: P+400
    Vector3f a{0, 0, 0};      // arg 5: P+216, the displacement
    Vector3f b{0, 0, 0};      // arg 6: P+240, the motion's direction
    Quat quat;                // arg 7: P+188, the birth turn
    Vector3f normal{0, 0, 1}; // arg 8: P+288, the ground's normal
    Vector3f pos{0, 0, 0};    // arg 9: where the particle is drawn
};
/// `ParticleSystem_ApplyFacing_q` (0x140FEA050): the frame of facing mode
/// @p facing, in the game's order of operations. @p out is what it starts
/// from (the caller's identity) and stays where a mode writes nothing: 8, a
/// degenerate direction, and the modes the game logs (9, 10, 16, 20).
Quat ApplyFacing(i32 facing, const FacingInput& in, const FacingView& view, Quat out = {});
/// The system bits @ref FacingInput::actor stands for: type 6, 9, or the
/// scale clamp's (types 1, 3, a type 8 under flag 0x4000).
bool FacingActorFrame(const EmitterDesc& d);
/// `Quat_Slerp` (0x1407D0D10): from @p a to @p b by @p t, the shorter way;
/// `Quat_NlerpShortest_q` when they are within 0.95.
Quat QuatSlerp(const Quat& a, const Quat& b, f32 t);

/// The particle program's maps in its vertex's order (`D4ParticleVertex::uv`):
/// distortion, noise 1, noise 2, colour, shape, dissolve.
inline constexpr std::array<i32, 6> kProgramSlots = {105, 97, 98, 11, 12, 94};

/// One live particle; the `P+n` comments are the game's offsets. The game
/// zeroes a particle before its birth.
struct Particle {
    u32 seed = 0;      // P+24
    MwcRng rng;        // P+28
    f32 age = 0.0f;    // P+16
    f32 life = 1.0f;   // P+20
    Vector3f pos{};    // P+204
    Vector3f vel{};    // P+96
    Vector3f explosion{};
    Vector3f normal{0, 0, 1}; // P+432
    Vector3f birthSysPos{};   // P+72
    Vector3f dir{1, 0, 0};    // P+240: the last motion's direction
    Vector3f disp{};          // P+216
    Vector3f surfaceNormal{0, 0, 1}; // P+288: the ground's under it; +Z with no ground
    Quat birthQuat;           // P+188
    Quat orient;              // P+384
    Quat orient2;             // P+400
    Vector3f axis{0, 0, 1}, axis2{0, 0, 1}; // P+360, P+372
    // Motion state.
    Vector2f cylDir{0, 0};      // P+60
    f32 cylRadial = 0.0f;       // P+68
    Vector3f sphereDir{0, 0, 0}; // P+108
    f32 sphereRadial = 0.0f;    // P+120
    Vector3f worldAccVel{};     // P+136
    Vector3f relPrev{};         // P+148
    Vector3f relAccVel{};       // P+164
    Vector3f relTravel{};       // P+176
    Vector3f worldPrev{};       // P+228
    Vector3f fieldSample{};     // P+252: the vector field's, eased in
    NoiseState noise;           // P+504
    f32 roll = 0.0f, rollPrev = 0.0f;
    f32 orientPrev = 0.0f, orientPrev2 = 0.0f;
    // Appearance.
    std::array<u8, 4> color{255, 255, 255, 255}; // P+316
    f32 intensity = 1.0f, distortion = 1.0f, extra6 = 1.0f;
    f32 alpha = 1.0f, alphaAux = 1.0f;
    f32 initScale = 1.0f; // P+344
    f32 scale = 1.0f;     // P+340
    Vector3f axisScale{1, 1, 1};
    f32 unitU = 0.0f; // P+468
    bool flipU = false, flipV = false;
    // The texture animations, one a desc texture; their context's age is the
    // last draw's (ctx+4) and their life ctx+8.
    std::array<TexAnimState, kMaxTexAnims> tex{};
    f32 texAge = 0.0f, texLife = -1.0f;
    // A mesh particle's model: its child handle (0 for none), the turn and
    // scale it was last placed with, where (P+124), and the offset
    // `alignmentOffset` put it at (P+456).
    u32 child = 0;
    Quat meshQuat;
    Vector3f meshScale{1, 1, 1};
    Vector3f actorPos{};
    Vector3f alignOff{};
};

/// A system's placed vector field, the pool entry `VectorFieldInstance_Init_q`
/// (0x140DC9F10) fills; the comments are its offsets.
struct VectorFieldInstance {
    Quat quat;                  // +8: the system's, turned by the rotation path
    Vector3f pos{0, 0, 0};      // +24
    Vector3f centre{0, 0, 0};   // +36
    Vector3f size{1, 1, 1};     // +48
    i32 mode = 0;               // +60: 0 clamp, 1 wrap, 2 border
    f32 scrollSpeed = 0.0f;     // +68
    f32 strength = 1.0f;        // +112
    f32 scroll = 0.0f;          // +116: added to w
};

/// `VectorField_SampleTrilinear` (0x141392480): the grid at @p uvw, each
/// coordinate addressed by @p mode first (`VectorField_AddressCoord`); zero
/// when the border mode leaves one outside [0, 1].
Vector3f SampleVectorField(const VectorFieldGrid& g, Vector3f uvw, i32 mode);

/// What the motion models read off the system (sys+n).
struct MotionSystem {
    const EmitterDesc* desc = nullptr;
    Vector3f pos{0, 0, 0}; // +376
    Quat quat;             // +412
    MwcRng* rng = nullptr; // +208: the noise's new targets
    f32 noiseFreq = 1.0f, noiseSmooth = 1.0f, noiseAmp = 0.0f; // +1116, +1120, +1124
    Vector3f noiseLo{-1, -1, -1}, noiseHi{1, 1, 1};           // +1128, +1140
    const VectorFieldInstance* field = nullptr;               // +1644's pool entry; null for none
};

/// `Particle_Update`'s motion models, each adding to @p disp off the
/// particle's position before the step: `Particle_MotionCylinder`
/// (0x140FE3770), `_MotionSphere` (0x140FE4050), `_MotionWorld`
/// (0x140FE4340), `_MotionRelativeCartesian` (0x140FE46E0) and `_MotionNoise`
/// (0x140FE3DE0). World and relative add their position path's z to @p zAcc;
/// @p local keeps a displacement out of the birth or system frame.
void MotionCylinder(const MotionSystem& s, const EvalCtx& c, Particle& p, Vector3f& disp, f32 dt);
void MotionSphere(const MotionSystem& s, const EvalCtx& c, Particle& p, Vector3f& disp, f32 dt);
void MotionWorld(const MotionSystem& s, const EvalCtx& c, Particle& p, Vector3f& disp, f32 dt, f32& zAcc);
void MotionRelative(const MotionSystem& s, const EvalCtx& c, Particle& p, Vector3f& disp, f32& zAcc, f32 dt,
                    bool local);
void MotionNoise(const MotionSystem& s, const EvalCtx& c, u32 seed, NoiseState& n, Vector3f& disp, f32 dt,
                 bool local);
/// `Particle_MotionVectorField` (0x140FE62F0): the field at the particle eased
/// into @p sample by @p dt, then added scaled by the magnitude and axis paths.
void MotionVectorField(const MotionSystem& s, const EvalCtx& c, u32 seed, const Vector3f& pos, Vector3f& sample,
                       Vector3f& disp, f32 dt);
/// `sub_1407F2640`: a new noise target once the period has run out.
void NoiseRegen(const MotionSystem& s, const EvalCtx& c, u32 seed, NoiseState& n);

class Emitter final : public ParticleEmitter {
public:
    Emitter(std::shared_ptr<const EmitterDesc> desc, u32 seed);

    void Update(f32 elapsed, f32 emissionScaler) override;
    i32 BuildGeometry(const BuildGeometryInput& in, std::vector<Vertex>& out) const override;
    void ResetParticles() override;
    EmitterDrawHeader DrawHeader() const override;
    i32 TotalAlive() const override {
        return static_cast<i32>(particles_.size());
    }
    /// A mesh system's models: births, deaths, then where each live one stands.
    void CollectOutputEvents(std::vector<ChildModelEvent>& out) override;

    /// Who a mesh system's models belong to, and what mints their handles.
    /// Without an allocator its particles run and spawn nothing.
    void SetChildOwner(u32 owner, i32 emitterId, std::function<u32()> alloc) {
        children_.Bind(owner, emitterId, std::move(alloc));
    }

    /// The system's world position and orientation this frame.
    void SetPlacement(const Vector3f& pos, const Quat& q);
    /// The camera's unit axes: a mesh system turns its models at update.
    void SetCamera(const Vector3f& right, const Vector3f& up, const Vector3f& forward) {
        view_ = MakeFacingView(right, up, forward);
    }
    /// Start the system over when it ends: a `.prt` opened alone.
    void SetRestartWhenDone(bool v) {
        restart_ = v;
    }
    /// Into its outro: no more spawns, and its particles end with it (an
    /// effect's `tDuration` or cleanup). One not yet started ends at once.
    void Stop();
    /// Ended, its outro and its particles with it.
    bool Finished() const {
        return started_ && done_ && particles_.empty();
    }

    /// What an effect hangs it on: a node of its actor (-1 the actor's
    /// origin), its frame there in game metres, and the attach scale. A
    /// detached one keeps the first placement it is given.
    struct Attach {
        i32 node = -1;
        Matrix44f offset = Matrix44f::identity();
        f32 scale = 1.0f;
        bool detached = false;
        /// Its event's `vecScalar`: scalar inputs 1 and 2 (sys+1020).
        Vector2f scalar{1.0f, 1.0f};
    };
    void SetAttach(const Attach& a) {
        attach_ = a;
    }
    const Attach& GetAttach() const {
        return attach_;
    }
    /// Stop following (cleanup 3): where it stands now.
    void Detach() {
        attach_.detached = true;
    }
    /// Placed, and detached: the host leaves it where it is.
    bool Holds() const {
        return attach_.detached && placed_;
    }

    const EmitterDesc& Desc() const {
        return *desc_;
    }
    const std::vector<Particle>& Particles() const {
        return particles_;
    }
    f32 SystemAge() const {
        return age_;
    }

private:
    EvalCtx SystemCtx() const;
    EvalCtx ParticleCtx(const Particle& p) const;
    /// The texture animations' context (P+192).
    EvalCtx TexCtx(const Particle& p) const;
    void StartSystem();
    void UpdateSystem(f32 dt);
    /// The vector field's turn and place off the system's and its rotation path.
    void PlaceField();
    i32 SpawnCount(f32 dt);
    void Spawn(f32 dt);
    bool Birth(EmitterParams& params, i32 index, i32 count, f32 dt);
    /// `ParticleSystem_BuildEmitterParams`, at outro weight 1.
    EmitterParams BuildParams() const;
    Vector3f InitialVelocity(const Particle& p);
    void InitState(Particle& p, f32 dt);
    /// `Particle_Update`; false when the particle dies.
    bool UpdateParticle(Particle& p, f32 dt, bool first);
    /// Every live particle's update; the dead leave, ending their models.
    void StepParticles(f32 dt);
    void Motion(Particle& p, const EvalCtx& c, f32 dt, Vector3f& disp);
    void Orientation(Particle& p, const EvalCtx& c, f32 dt);
    void Appearance(Particle& p, const EvalCtx& c, bool first);
    MotionSystem MotionFrame();
    /// The texture animations' step in `ParticleSystem_UpdateBillboards`;
    /// true when one ended or wrapped.
    bool StepTexAnims(Particle& p, f32 dt);
    /// A mesh particle's birth past its state (`sub_1407E4390`): the actor's
    /// scale draw, the first update, the turn, and its model; false when the
    /// first update ends it.
    bool MeshBirth(Particle& p, f32 dt);
    /// A type 1 model's place each frame (`sub_1407E9620`): turned, scaled,
    /// and moved off the particle by the alignment offset.
    void PlaceMesh(Particle& p);
    /// The model's rendered transform: its place in renderer units.
    Matrix44f MeshTransform(const Particle& p) const;
    void EndChild(Particle& p);

    std::shared_ptr<const EmitterDesc> desc_;
    // The desc textures the quad reads: its UVs' (`uvSlot`) and the
    // primary's (slot 1), whose frame sizes the quad; -1 for none.
    i32 uvTex_ = -1, primaryTex_ = -1;
    // The desc texture each of the particle program's maps (kProgramSlots)
    // takes its UVs from; -1 for the whole quad.
    std::array<i32, kProgramSlots.size()> mapTex_{-1, -1, -1, -1, -1, -1};
    std::vector<Particle> particles_;
    u32 baseSeed_ = 0;
    bool restart_ = false;
    Attach attach_;
    FacingView view_;
    bool started_ = false;

    // The system (sys+n).
    MwcRng rng_;       // +208
    MwcRng global_;    // the game's process-wide stream: the texture animations and the bursts
    u32 seed_ = 0;     // +220
    f32 age_ = 0.0f;   // +868
    bool stopping_ = false;
    bool done_ = false;
    f32 outroElapsed_ = 0.0f, outroFraction_ = 0.0f;
    f32 spawnAcc_ = 0.0f;      // +1152
    f32 speedFraction_ = 0.0f; // +1156
    f32 lastDt_ = 1.0f / 60.0f;
    Vector3f pos_{}, prevPos_{}; // +376, +400
    Quat quat_;                  // +412
    bool placed_ = false;
    f32 sysScale_ = 1.0f, sysAlpha_ = 1.0f, sysAlphaAux_ = 1.0f;
    f32 sysIntensity_ = 1.0f, sysDistortion_ = 1.0f, sysExtra_ = 1.0f;
    // The system's noise (+1116..+1148), read in place of a particle's under flagsEx 0x2000000-0x10000000.
    f32 noiseFreq_ = 1.0f, noiseSmooth_ = 1.0f, noiseAmp_ = 0.0f;
    Vector3f noiseLo_{-1, -1, -1}, noiseHi_{1, 1, 1};
    // The vector field's pool entry (+1644), when the desc has one.
    VectorFieldInstance field_;
    bool hasField_ = false;
    // A mesh system's models: their handles live in the particles; births
    // and deaths queue here until drained.
    ChildOutputChannel children_;
    std::vector<ChildModelEvent> childEvents_;
};

} // namespace whiteout::flakes::renderer::particle::d4
