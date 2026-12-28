#pragma once

#include <algorithm>
#include <cmath>
#include <optional>
#include "types.h"
#include "whiteout/flakes/display.h"
#include "whiteout/flakes/types.h"
#include "whiteout/flakes/util/coordinate_system.h"

namespace whiteout::flakes::renderer {

struct CameraMatrices {
    Matrix44f viewLH, viewRH;
    Matrix44f projLH, projRH;
};

class Camera {
public:
    enum class Mode {
        Orbital,
        Direct,
    };

    static constexpr f32 kDefaultPitch = 0.3f;
    static inline const f32 kDefaultYaw = [] {
        Vector3f frontMax{0.0f, -1.0f, 0.0f};
        Vector3f frontDefault = CoordinateSystem::ConvertDirection(
            CoordSpace::Max, CoordinateSystem::Default(), frontMax);
        return std::atan2(frontDefault.y, frontDefault.x);
    }();
    static constexpr f32 kDefaultDistance = 350.0f;
    static constexpr f32 kMinPitch = -1.5607963f;
    static constexpr f32 kMaxPitch = 1.5607963f;
    static constexpr f32 kHalfTurnPitch = 1.5707963f; ///< Straight down: an axis view's alone.
    static constexpr f32 kMinDistance = 15.0f;
    static constexpr f32 kMaxDistance = 8000.0f;
    static constexpr f32 kFactorPitch = 0.02f;
    static constexpr f32 kFactorYaw = 0.02f;
    static constexpr f32 kFactorDistance = 0.002f;
    static constexpr f32 kFactorMove = 0.004f;
    static constexpr f32 kFactorRelDist = 500.0f;
    static constexpr f32 kFactorRelMove = 500.0f;

    static constexpr f32 kDefaultFovDiagonal = 1.30f;
    static constexpr f32 kDefaultNearZ = 1.0f;
    static constexpr f32 kDefaultFarZ = 10000.0f;

    Camera() {
        Reset();
    }

    void Reset() {
        mode_ = Mode::Orbital;
        pitch_ = kDefaultPitch;
        yaw_ = kDefaultYaw;
        distance_ = kDefaultDistance;
        minDistance_ = kMinDistance;
        maxDistance_ = kMaxDistance;
        subjectRadius_ = 0.0f;
        target_ = {0.f, 0.f, 50.f};
        roll_ = 0.0f;
        localYaw_ = localPitch_ = localRoll_ = 0.0f;
        fovDiagonal_ = kDefaultFovDiagonal;
        fovVertical_ = 0.0f;
        fovHorizontal_ = 0.0f;
        zNear_ = kDefaultNearZ;
        zFar_ = kDefaultFarZ;
        directPosition_ = {0.f, 0.f, 0.f};
        directTarget_ = {0.f, 0.f, 0.f};
        ClearDepthOfField();
    }

    void SetFromModel(f32 boundsRadius) {
        distance_ = (std::max)(boundsRadius * 2.0f, kDefaultDistance);
        distance_ = std::clamp(distance_, minDistance_, maxDistance_);
    }

    void Rotate(i32 dx, i32 dy) {
        RotateBy(static_cast<f32>(dx), static_cast<f32>(dy));
    }
    /// Rotate by fractional pixels, for a host that scales the pointer's motion.
    void RotateBy(f32 dx, f32 dy) {
        yaw_ -= dx * kFactorYaw;
        pitch_ += dy * kFactorPitch;
        pitch_ = std::clamp(pitch_, kMinPitch, kMaxPitch);
    }
    void Pan(i32 dx, i32 dy) {
        const f32 speed = distance_ * 0.003f;
        PanBy(dx * speed, dy * speed);
    }
    /// Move the target along the view's right and up, in world units.
    void PanBy(f32 right, f32 up) {
        f32 cosP = cosf(pitch_), sinP = sinf(pitch_);
        f32 cosY = cosf(yaw_), sinY = sinf(yaw_);
        f32 rx = -sinY, ry = cosY;
        f32 ux = -sinP * cosY, uy = -sinP * sinY, uz = cosP;
        target_.x += rx * right + ux * up;
        target_.y += ry * right + uy * up;
        target_.z += uz * up;
    }
    void Zoom(i32 delta) {
        f32 factor = distance_ / kFactorRelDist;
        distance_ -= delta * factor;
        distance_ = std::clamp(distance_, minDistance_, maxDistance_);
    }
    void ZoomSmooth(f32 amount) {
        distance_ -= amount;
        distance_ = std::clamp(distance_, minDistance_, maxDistance_);
    }
    /// Move the eye and the target together, in world units: along the view's
    /// right and forward, and straight up.
    void Fly(f32 right, f32 forward, f32 up) {
        const f32 cosP = cosf(pitch_), sinP = sinf(pitch_);
        const f32 cosY = cosf(yaw_), sinY = sinf(yaw_);
        target_.x += -sinY * right - cosP * cosY * forward;
        target_.y += cosY * right - cosP * sinY * forward;
        target_.z += -sinP * forward + up;
    }
    /// Rotate's turn, about the eye instead of the target.
    void Look(i32 dx, i32 dy) {
        LookBy(static_cast<f32>(dx), static_cast<f32>(dy));
    }
    void LookBy(f32 dx, f32 dy) {
        const Vector3f eye = GetOrbitSource();
        RotateBy(dx, dy);
        const f32 cosP = cosf(pitch_);
        target_ = {eye.x - distance_ * cosP * cosf(yaw_), eye.y - distance_ * cosP * sinf(yaw_),
                   eye.z - distance_ * sinf(pitch_)};
    }
    /// Rotate's turn about @p pivot instead of the target: the eye and the
    /// target swing round it together, so it holds still on the screen. The
    /// eye keeps its place along the view's own axes as seen from the pivot.
    void OrbitAboutBy(const Vector3f& pivot, f32 dx, f32 dy) {
        Vector3f right, up, back;
        Axes(right, up, back);
        const Vector3f from = OrbitEye(distance_) - pivot;
        const f32 r = from.dot(right), u = from.dot(up), b = from.dot(back);
        RotateBy(dx, dy);
        Axes(right, up, back);
        const Vector3f eye = pivot + right * r + up * u + back * b;
        target_ = eye - back * distance_;
    }

    /// Where the free orbit stands, apart from its lens and its limits.
    struct OrbitPose {
        Vector3f target{0.0f, 0.0f, 0.0f};
        f32 yaw = 0.0f;
        f32 pitch = 0.0f;
        f32 distance = 0.0f;

        bool operator==(const OrbitPose&) const = default;
    };
    OrbitPose GetOrbitPose() const {
        return {target_, yaw_, pitch_, distance_};
    }
    void SetOrbitPose(const OrbitPose& pose) {
        target_ = pose.target;
        yaw_ = pose.yaw;
        // As far as a pose can stand: an orthographic plan's straight down too.
        pitch_ = std::clamp(pose.pitch, -kHalfTurnPitch, kHalfTurnPitch);
        distance_ = std::clamp(pose.distance, minDistance_, maxDistance_);
    }
    /// @p t of the way from @p a to @p b: the yaw the short way round, and the
    /// distance by ratio, so a long pull-back is not over in its first frames.
    static OrbitPose BlendOrbitPose(const OrbitPose& a, const OrbitPose& b, f32 t) {
        constexpr f32 kTurn = 6.28318531f;
        f32 turn = std::fmod(b.yaw - a.yaw, kTurn);
        if (turn > 0.5f * kTurn)
            turn -= kTurn;
        else if (turn < -0.5f * kTurn)
            turn += kTurn;
        OrbitPose out;
        out.target = a.target + (b.target - a.target) * t;
        out.yaw = a.yaw + turn * t;
        out.pitch = a.pitch + (b.pitch - a.pitch) * t;
        out.distance = a.distance > 0.0f && b.distance > 0.0f ? a.distance * std::pow(b.distance / a.distance, t)
                                                              : a.distance + (b.distance - a.distance) * t;
        return out;
    }

    f32 GetPitch() const {
        return pitch_;
    }
    f32 GetYaw() const {
        return yaw_;
    }
    f32 GetDistance() const {
        return distance_;
    }
    Vector3f GetTarget() const {
        if (mirror_)
            return mirror_->target;
        return (mode_ == Mode::Direct) ? directTarget_ : target_;
    }
    /// Where the view is drawn from. Orthographic, that is further back than
    /// the orbit's own eye, by the framed subject's width: the distance there
    /// is the view's scale and nothing else, and an eye that came in with a
    /// zoom would put its near plane through the subject.
    Vector3f GetSource() const {
        if (mirror_)
            return mirror_->eye;
        if (mode_ == Mode::Direct)
            return directPosition_;
        return OrbitEye(IsOrthographic() ? distance_ + 2.0f * subjectRadius_ : distance_);
    }
    /// Where lines of sight come from, as a homogeneous point: the way to it
    /// from p is xyz - p * w. The eye with w 1, or, orthographic, the one
    /// direction back along the view, w 0.
    Vector4f SightOrigin() const {
        const Vector3f eye = GetSource();
        if (!IsOrthographic())
            return {eye.x, eye.y, eye.z, 1.0f};
        const Vector3f back = (eye - GetTarget()).normalized();
        return {back.x, back.y, back.z, 0.0f};
    }
    /// The eye a billboard turns to: the camera's, or, orthographic, one so
    /// far back that every card faces the same way.
    Vector3f BillboardEye() const {
        constexpr f32 kFar = 1.0e6f;
        const Vector4f from = SightOrigin();
        const Vector3f to{from.x, from.y, from.z};
        return from.w > 0.0f ? to : GetTarget() + to * kFar;
    }
    /// The orbit's own eye, `GetDistance()` from its target: what a host
    /// navigates by, and takes a camera's place from.
    Vector3f GetOrbitSource() const {
        return mode_ == Mode::Direct ? directPosition_ : OrbitEye(distance_);
    }

    void SetPitch(f32 p) {
        pitch_ = std::clamp(p, kMinPitch, kMaxPitch);
    }
    void SetYaw(f32 y) {
        yaw_ = y;
    }
    void SetDistance(f32 d) {
        distance_ = std::clamp(d, minDistance_, maxDistance_);
    }
    /// How close the orbit may come to its target: kMinDistance, unless a host
    /// sized it to what it framed.
    f32 GetMinDistance() const {
        return minDistance_;
    }
    void SetMinDistance(f32 d) {
        minDistance_ = std::clamp(d, 1e-4f, maxDistance_);
        distance_ = std::clamp(distance_, minDistance_, maxDistance_);
    }
    /// How far the orbit may pull back: kMaxDistance, or more for a model too
    /// big to see whole from there.
    f32 GetMaxDistance() const {
        return maxDistance_;
    }
    void SetMaxDistance(f32 d) {
        maxDistance_ = (std::max)(d, kMaxDistance);
        minDistance_ = (std::min)(minDistance_, maxDistance_);
        distance_ = std::clamp(distance_, minDistance_, maxDistance_);
    }
    /// The radius of what a host last framed the orbit on, in world units; 0
    /// when nothing has. The camera never reads it: it is what a host sizes its
    /// zoom steps and clip planes by.
    f32 GetSubjectRadius() const {
        return subjectRadius_;
    }
    void SetSubjectRadius(f32 r) {
        subjectRadius_ = (std::max)(r, 0.0f);
    }
    /// Orbit @p target from @p eye: the same view, as yaw, pitch and distance.
    void SetOrbitFromPose(const Vector3f& eye, const Vector3f& target) {
        const Vector3f back = eye - target;
        const f32 d = back.length();
        target_ = target;
        if (d < 1e-4f)
            return;
        yaw_ = std::atan2(back.y, back.x);
        pitch_ = std::clamp(std::asin(std::clamp(back.z / d, -1.0f, 1.0f)), kMinPitch, kMaxPitch);
        distance_ = std::clamp(d, minDistance_, maxDistance_);
    }
    void SetTarget(f32 x, f32 y, f32 z) {
        target_ = {x, y, z};
    }
    void SetTarget(const Vector3f& t) {
        target_ = t;
    }

    f32 GetFovDiagonal() const {
        return fovDiagonal_;
    }
    /// The diagonal field of view the projection has at @p aspect, which is
    /// the fixed vertical or horizontal one's when either is set.
    f32 DiagonalFovAt(f32 aspect) const {
        return fovVertical_ > 0.0f || fovHorizontal_ > 0.0f ? VerticalFovAt(aspect) * std::sqrt(aspect * aspect + 1.0f)
                                                            : fovDiagonal_;
    }
    f32 GetNearZ() const {
        return zNear_;
    }
    f32 GetFarZ() const {
        return zFar_;
    }
    void SetFovDiagonal(f32 rad) {
        fovDiagonal_ = rad;
        fovVertical_ = fovHorizontal_ = 0.0f;
    }
    /// A vertical field of view that holds at every aspect, where a diagonal
    /// one narrows as the view widens: a Warcraft III 3.0 `CAM_` camera's.
    void SetFovVertical(f32 rad) {
        fovVertical_ = rad;
        fovHorizontal_ = 0.0f;
    }
    /// One across the view's width, whose height follows the aspect: a
    /// StarCraft II `CAM_` camera's that is not marked vertical.
    void SetFovHorizontal(f32 rad) {
        fovHorizontal_ = rad;
        fovVertical_ = 0.0f;
    }
    void SetClip(f32 nearZ, f32 farZ) {
        zNear_ = nearZ;
        zFar_ = farZ;
    }

    /// An orthographic view for the free orbit: as tall as the perspective one
    /// is at the target, so the subject keeps its size across the switch and a
    /// zoom is still the distance. A model's own camera (`SetDirectPose`) is
    /// its lens, whatever this says.
    void SetOrthographic(bool on) {
        orthographic_ = on;
    }
    bool IsOrthographic() const {
        return orthographic_ && mode_ == Mode::Orbital;
    }
    /// Half the orthographic view's height, in world units.
    f32 OrthographicHalfHeight(f32 aspect) const {
        return distance_ * std::tan(0.5f * VerticalFovAt(aspect));
    }

    // A model camera's own depth of field, carried on the camera as Warcraft
    // III's HCAMERA carries it: while set, the DoF pass focuses here instead of
    // on RenderSettings' Dof* knobs, and a 0 in either turns it off.
    void SetDepthOfField(f32 focusDistance, f32 focusScale) {
        hasDepthOfField_ = true;
        dofFocusDistance_ = focusDistance;
        dofFocusScale_ = focusScale;
    }
    void ClearDepthOfField() {
        hasDepthOfField_ = false;
        focus_ = {};
    }
    /// A StarCraft II model camera's own, which its frame alone draws.
    void SetFocus(const CameraFocus& focus) {
        focus_ = focus;
    }
    const CameraFocus& Focus() const {
        return focus_;
    }
    bool HasDepthOfField() const {
        return hasDepthOfField_;
    }
    f32 DofFocusDistance() const {
        return dofFocusDistance_;
    }
    f32 DofFocusScale() const {
        return dofFocusScale_;
    }

    f32 GetRoll() const {
        return roll_;
    }
    void SetRoll(f32 r) {
        roll_ = r;
    }

    void SetLocalEuler(f32 yaw, f32 pitch, f32 roll) {
        localYaw_ = yaw;
        localPitch_ = pitch;
        localRoll_ = roll;
    }

    Mode GetMode() const {
        return mode_;
    }

    /// A planar mirror's view of this camera (StarCraft II's REF_,
    /// sc2/sc2_mirror.h): every view and projection query answers with these,
    /// whatever aspect it asks at, and the eye and target are reflected. The
    /// rest (lens, clip, mode) stays the camera's own.
    struct Mirror {
        CameraMatrices views;
        Vector3f eye{0.0f, 0.0f, 0.0f};
        Vector3f target{0.0f, 0.0f, 0.0f};
    };
    void SetMirror(const Mirror& mirror) {
        mirror_ = mirror;
    }
    bool IsMirror() const {
        return mirror_.has_value();
    }
    /// @brief Shift every projection by @p ndc in clip space, as a temporal
    ///        anti-aliasing frame does (a quarter pixel is 0.5 / width).
    void SetProjectionJitter(const Vector2f& ndc) {
        jitter_ = ndc;
    }
    Vector2f ProjectionJitter() const {
        return jitter_;
    }
    void SetOrbitalMode() {
        mode_ = Mode::Orbital;
        // A model camera's roll and lens leave with its pose.
        roll_ = 0.0f;
        ClearDepthOfField();
    }
    void SetDirectPose(const Vector3f& pos, const Vector3f& target, f32 rollRad = 0.0f) {
        mode_ = Mode::Direct;
        directPosition_ = pos;
        directTarget_ = target;
        roll_ = rollRad;
    }

    Matrix44f ViewLH() const {
        if (mirror_)
            return mirror_->views.viewLH;
        Matrix44f view = Matrix44f::look_at_lh_sgcompat(GetSource(), GetTarget(), ViewUp());
        if (localYaw_ != 0.0f || localPitch_ != 0.0f || localRoll_ != 0.0f) {
            view = view * LocalEulerMatrix();
        }
        return view;
    }

    // The same view as `ViewLH` with z mirrored: the same up, so the roll too.
    Matrix44f ViewRH() const {
        if (mirror_)
            return mirror_->views.viewRH;
        return Matrix44f::look_at_rh(GetSource(), GetTarget(), ViewUp());
    }

    Matrix44f ProjectionLH(f32 aspect) const {
        if (mirror_)
            return mirror_->views.projLH;
        if (IsOrthographic())
            return Jittered(Orthographic(aspect, 1.0f));
        if (fovVertical_ > 0.0f || fovHorizontal_ > 0.0f)
            return Jittered(Matrix44f::perspective_fov_lh(VerticalFovAt(aspect), aspect, zNear_, zFar_));
        return Jittered(Matrix44f::perspective_diag_sgcompat(fovDiagonal_, aspect, zNear_, zFar_));
    }

    /// The vertical field of view the projection has at @p aspect.
    f32 VerticalFovAt(f32 aspect) const {
        if (fovHorizontal_ > 0.0f)
            return 2.0f * std::atan(std::tan(0.5f * fovHorizontal_) / aspect);
        const f32 invDiag = 1.0f / std::sqrt(aspect * aspect + 1.0f);
        return fovVertical_ > 0.0f ? fovVertical_ : 2.0f * std::atan(std::tan(0.5f * fovDiagonal_ * invDiag));
    }
    Matrix44f ProjectionRH(f32 aspect) const {
        if (mirror_)
            return mirror_->views.projRH;
        if (IsOrthographic())
            return Jittered(Orthographic(aspect, -1.0f));
        return Jittered(Matrix44f::perspective_fov_rh(VerticalFovAt(aspect), aspect, zNear_, zFar_));
    }

    CameraMatrices Compute(f32 aspect) const {
        CameraMatrices m;
        m.viewLH = ViewLH();
        m.viewRH = ViewRH();
        m.projLH = ProjectionLH(aspect);
        m.projRH = ProjectionRH(aspect);
        return m;
    }

    Matrix44f GetViewMatrix() const {
        return ViewRH();
    }
    Vector3f GetUp() const {
        return Vector3f(0.f, 0.f, 1.f);
    }
    /// The up the view matrices are built with: rolled, and never along the
    /// look direction.
    Vector3f GetViewUp() const {
        return ViewUp();
    }

    // Snap to a standard axis view. `viewDir` is the outward direction the
    // camera should look in from, in the renderer's native space (e.g. a
    // host orientation gizmo passes a cube-face normal).
    void SnapToAxisView(const Vector3f& viewDir) {
        constexpr f32 kTopBottomPitch = 1.55f;
        if (std::abs(viewDir.z) > 0.99f) {
            SetYaw(kDefaultYaw);
            SetPitch(viewDir.z > 0 ? kTopBottomPitch : -kTopBottomPitch);
            // Straight down or up where the view is orthographic, and a plan:
            // the up is the yaw's there, so the pole is no degenerate view.
            if (IsOrthographic())
                pitch_ = viewDir.z > 0 ? kHalfTurnPitch : -kHalfTurnPitch;
        } else {
            SetYaw(std::atan2(viewDir.y, viewDir.x));
            SetPitch(0.0f);
        }
    }

private:
    Vector3f OrbitEye(f32 distance) const {
        const f32 cosP = cosf(pitch_);
        return Vector3f(target_.x + distance * cosP * cosf(yaw_), target_.y + distance * cosP * sinf(yaw_),
                        target_.z + distance * sinf(pitch_));
    }
    /// The orbit's screen right and up, and back from the target to the eye:
    /// PanBy's two and OrbitEye's one.
    void Axes(Vector3f& right, Vector3f& up, Vector3f& back) const {
        const f32 cosP = cosf(pitch_), sinP = sinf(pitch_);
        const f32 cosY = cosf(yaw_), sinY = sinf(yaw_);
        right = {-sinY, cosY, 0.0f};
        up = {-sinP * cosY, -sinP * sinY, cosP};
        back = {cosP * cosY, cosP * sinY, sinP};
    }

    // Clip x and y gain the jitter times w (row vectors: P * T).
    Matrix44f Jittered(Matrix44f p) const {
        if (jitter_.x == 0.0f && jitter_.y == 0.0f)
            return p;
        for (int r = 0; r < 4; ++r) {
            p.data[r][0] += jitter_.x * p.data[r][3];
            p.data[r][1] += jitter_.y * p.data[r][3];
        }
        return p;
    }

    // Clip z runs 0 at the near plane to 1 at the far one, as the perspective
    // matrices have it; @p forward is the sign of view z ahead of the eye, +1
    // for the left-handed view and -1 for the right-handed one.
    Matrix44f Orthographic(f32 aspect, f32 forward) const {
        const f32 halfHeight = (std::max)(OrthographicHalfHeight(aspect), 1e-6f);
        const f32 depth = zFar_ - zNear_;
        Matrix44f r{};
        r.data[0][0] = 1.0f / (halfHeight * aspect);
        r.data[1][1] = 1.0f / halfHeight;
        r.data[2][2] = forward / depth;
        r.data[3][2] = -zNear_ / depth;
        r.data[3][3] = 1.0f;
        return r;
    }

    Vector3f ViewUp() const {
        return mode_ == Mode::Direct ? ComputeUpFromLookDirection() : ComputeUpFromAngles();
    }

    // Warcraft III 3.0's `CCineCamera` (SetupWorldProjection): world up made
    // perpendicular to the line of sight, then turned by the roll away from the
    // right, which is also the roll Blizzard's own MDX-to-M3 conversions bake.
    Vector3f ComputeUpFromLookDirection() const {
        Vector3f forward = GetTarget() - GetSource();
        const f32 fLen = forward.length();
        if (fLen < 1e-4f)
            return {0.0f, 0.0f, 1.0f};
        forward = forward / fLen;

        Vector3f worldUp{0.0f, 0.0f, 1.0f};
        Vector3f right = cross(forward, worldUp);

        if (right.length_squared() < 1e-6f) {
            right = cross(forward, Vector3f{1.0f, 0.0f, 0.0f});
        }
        right = right.normalized();
        Vector3f upBase = cross(right, forward).normalized();

        if (roll_ == 0.0f)
            return upBase;
        const f32 c = std::cos(roll_), s = std::sin(roll_);
        return {
            c * upBase.x - s * right.x,
            c * upBase.y - s * right.y,
            c * upBase.z - s * right.z,
        };
    }

    Vector3f ComputeUpFromAngles() const {
        const f32 sinDir = std::sin(yaw_), cosDir = std::cos(yaw_);
        const f32 sinAoa = std::sin(pitch_), cosAoa = std::cos(pitch_);
        const f32 sinRoll = std::sin(roll_), cosRoll = std::cos(roll_);
        Vector3f noRoll(-cosDir * sinAoa, -sinDir * sinAoa, cosAoa);
        Vector3f allRoll(sinDir, -cosDir, 0.0f);
        return {cosRoll * noRoll.x + sinRoll * allRoll.x, cosRoll * noRoll.y + sinRoll * allRoll.y,
                cosRoll * noRoll.z + sinRoll * allRoll.z};
    }

    Matrix44f LocalEulerMatrix() const {
        const f32 cz = std::cos(localYaw_), sz = std::sin(localYaw_);
        const f32 cy = std::cos(localPitch_), sy = std::sin(localPitch_);
        const f32 cx = std::cos(localRoll_), sx = std::sin(localRoll_);
        Matrix44f r{};
        r.data[0][0] = cz * cy;
        r.data[0][1] = cz * sy * sx - sz * cx;
        r.data[0][2] = cz * sy * cx + sz * sx;
        r.data[0][3] = 0.0f;
        r.data[1][0] = sz * cy;
        r.data[1][1] = sz * sy * sx + cz * cx;
        r.data[1][2] = sz * sy * cx - cz * sx;
        r.data[1][3] = 0.0f;
        r.data[2][0] = -sy;
        r.data[2][1] = cy * sx;
        r.data[2][2] = cy * cx;
        r.data[2][3] = 0.0f;
        r.data[3][0] = 0.0f;
        r.data[3][1] = 0.0f;
        r.data[3][2] = 0.0f;
        r.data[3][3] = 1.0f;
        return r;
    }

    f32 pitch_;
    f32 yaw_;
    f32 distance_;
    f32 minDistance_ = kMinDistance;
    f32 maxDistance_ = kMaxDistance;
    f32 subjectRadius_ = 0.0f;
    Vector3f target_;

    Mode mode_ = Mode::Orbital;
    Vector3f directPosition_;
    Vector3f directTarget_;

    f32 roll_ = 0.0f;
    f32 localYaw_ = 0.0f, localPitch_ = 0.0f, localRoll_ = 0.0f;
    f32 fovDiagonal_ = kDefaultFovDiagonal;
    f32 fovVertical_ = 0.0f;   // above 0 it replaces fovDiagonal_ (SetFovVertical)
    f32 fovHorizontal_ = 0.0f; // so does this one (SetFovHorizontal)
    // How the host draws the orbit, not part of a pose: Reset leaves it.
    bool orthographic_ = false;
    f32 zNear_ = kDefaultNearZ;
    f32 zFar_ = kDefaultFarZ;

    bool hasDepthOfField_ = false;
    std::optional<Mirror> mirror_;
    Vector2f jitter_{0.0f, 0.0f};
    f32 dofFocusDistance_ = 0.0f;
    f32 dofFocusScale_ = 0.0f;
    CameraFocus focus_;
};

} // namespace whiteout::flakes::renderer
