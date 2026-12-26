#include "io/m2/m2_model_adapter.h"

#include "io/m2/m2_animation.h"
#include "renderer/profiles/wow/m2_material.h"
#include "renderer/animation/anim_math.h"
#if WDX_HAS_PHYSICS
#include "renderer/profiles/wow/m2_lod.h"
#include "renderer/profiles/wow/m2_surface_table.h"
#include "renderer/profiles/wow/wow_light_buffer.h"
#include "renderer/profiles/wow/wow_physics.h"
#include "renderer/profiles/wow/wow_vegetation.h"
#include "renderer/profiles/wow/wow_wind.h"
#endif

#include <whiteout/models/m2/parser.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string>
#include <type_traits>
#include <unordered_map>

namespace whiteout::flakes::io {

using renderer::model::MeshBuffer;
using renderer::model::MeshData;
using renderer::model::SequenceInfo;
using renderer::model::SkinWeightData;
using renderer::model::SkeletonData;
using renderer::model::VertexAttribute;
using renderer::model::VertexInfluence;
using renderer::model::VertexSemantic;

namespace {

using M2Vertex = ::whiteout::m2::Vertex;

// M2Material::blendingMode → the renderer's FilterMode. The two enums are the
// same five states in a different order; anything unknown blends, which is what
// a ribbon almost always wants.
i32 M2BlendToFilterMode(u16 blendingMode) {
    switch (blendingMode) {
    case 0:
        return ::whiteout::flakes::FILTER_NONE;
    case 1:
        return ::whiteout::flakes::FILTER_TRANSPARENT;
    case 2:
        return ::whiteout::flakes::FILTER_BLEND;
    case 3:
        return ::whiteout::flakes::FILTER_ADDITIVE;
    case 4:
        return ::whiteout::flakes::FILTER_ADD_ALPHA;
    case 5:
        return ::whiteout::flakes::FILTER_MODULATE;
    case 6:
        return ::whiteout::flakes::FILTER_MODULATE_2X;
    default:
        return ::whiteout::flakes::FILTER_BLEND;
    }
}

// `whiteout::m2::Vertex` IS the on-disk record: 48 bytes, no padding, in the
// order the file stores them. That is what makes the M2 path a copy rather
// than a repack — but it is also invisible, so it is asserted. If WhiteoutLib
// ever reorders or pads that struct, every baked buffer silently becomes
// garbage and this is the only place that would catch it.
static_assert(std::is_standard_layout_v<M2Vertex>, "m2::Vertex must be memcpy-able");
static_assert(sizeof(M2Vertex) == 48, "m2::Vertex must match the on-disk record");
static_assert(offsetof(M2Vertex, position) == 0);
static_assert(offsetof(M2Vertex, boneWeights) == 12);
static_assert(offsetof(M2Vertex, boneIndices) == 16);
static_assert(offsetof(M2Vertex, normal) == 20);
static_assert(offsetof(M2Vertex, texCoords) == 32);

// A submesh's first index into `skin.indices`.
//
// `SkinSection::indexStart` is a u16 and a skin profile routinely holds more
// than 65535 indices, so the format carries the missing high word in the
// neighbouring `level` field rather than widening the struct. Reading
// `indexStart` alone silently draws another submesh's triangles: it is in
// bounds, so nothing faults — `humanmale_hd00.skin` has 147966 indices and 74
// of its 113 submeshes past the first wrap. Verified on that file: with the
// high word folded in, the submeshes tile [0, 147966) exactly and without it
// they collide at the 65536 boundary.
//
// `vertexStart` gets no such treatment. It tiles contiguously on its own in
// the same file, and a profile is capped below 65536 vertices for it.
std::size_t M2IndexStart(const ::whiteout::m2::SkinSection& sec) {
    return (static_cast<std::size_t>(sec.level) << 16) | sec.indexStart;
}

// The record above, described for the GPU. Fixed — unlike `.m3`, `.m2` has no
// per-model vertex format flags.
std::vector<VertexAttribute> DescribeM2Vertex() {
    return {
        {VertexSemantic::Position, 0, gfx::Format::R32G32B32_FLOAT, 0},
        {VertexSemantic::BoneWeights, 0, gfx::Format::R8G8B8A8_UNORM, 12},
        {VertexSemantic::BoneIndices, 0, gfx::Format::R8G8B8A8_UINT, 16},
        {VertexSemantic::Normal, 0, gfx::Format::R32G32B32_FLOAT, 20},
        {VertexSemantic::TexCoord, 0, gfx::Format::R32G32_FLOAT, 32},
        {VertexSemantic::TexCoord, 1, gfx::Format::R32G32_FLOAT, 40},
    };
}

// One bone's local transform, in the renderer's row-vector convention:
//
//     p' = ((p - pivot) · S · R) + pivot + t
//
// which is `AnimateMT`'s `M = R; M.Scale(s); M.row3 += pivot + t;
// M.Translate(-pivot)` read back out — C44Matrix::Translate and ::Scale both
// *pre*-multiply, so the sequence composes to `T(-pivot) · S · R · T(pivot+t)`.
// Warcraft III's node transform is the same expression, so both now call one
// kernel: `renderer::animation::ComposePivotSRT`. The copies existed only
// because MDX's version took `mdx::` types and pulled that format's structure
// header in behind it.
// Where a skin profile's vertex indices start in the model's vertex array: its
// own block when the model sets PerSkinVertexBlocks, the array's start
// otherwise — the eight sites in 12.1 that apply `48 * lodVertexBase` all test it.
std::size_t M2VertexBase(const ::whiteout::m2::Model& model,
                         const ::whiteout::m2::SkinProfile& skin) {
    return hasFlag(model.globalFlags.value, ::whiteout::m2::GlobalFlag::PerSkinVertexBlocks)
               ? skin.lodVertexBase
               : 0;
}

Matrix44f M2BoneLocal(const Vector3f& t, const Quaternion& r, const Vector3f& s,
                      const Vector3f& pivot) {
    return renderer::animation::ComposePivotSRT(t, r, s, pivot);
}

// The five billboard bits, as one value. Not a bitmask any more: the client
// dispatches on `flags & 0x4000078` with a switch that has no `default`, so a
// bone setting two of them billboards not at all. Six corpus bones do (two
// 0x18, four 0x48) and this is why they are inert rather than picking a winner.
// 12.1 widened 6.0.1's `0x78` by the aim-at-camera bit.
enum class M2Billboard { None, Spherical, LockX, LockY, LockZ, AimAtCamera };

M2Billboard M2BillboardOf(u32 flags) {
    using ::whiteout::m2::BoneFlag;
    switch (flags & ::whiteout::m2::kBoneBillboardMask) {
    case static_cast<u32>(BoneFlag::SphericalBillboard):
        return M2Billboard::Spherical;
    case static_cast<u32>(BoneFlag::CylindricalBillboardX):
        return M2Billboard::LockX;
    case static_cast<u32>(BoneFlag::CylindricalBillboardY):
        return M2Billboard::LockY;
    case static_cast<u32>(BoneFlag::CylindricalBillboardZ):
        return M2Billboard::LockZ;
    case static_cast<u32>(BoneFlag::BillboardAimAtCamera):
        return M2Billboard::AimAtCamera;
    default:
        return M2Billboard::None;
    }
}

Vector3f RowOf(const Matrix44f& m, i32 r) {
    return {m.data[r][0], m.data[r][1], m.data[r][2]};
}

void SetRow(Matrix44f& m, i32 r, const Vector3f& v) {
    m.data[r][0] = v.x;
    m.data[r][1] = v.y;
    m.data[r][2] = v.z;
}

// C3Vector::SafeNormalize: unit length, or left alone when there is no length
// to divide by. The client billboards through it three times per bone and never
// checks the result, so a degenerate row has to survive as-is.
Vector3f SafeNormalize(const Vector3f& v) {
    const f32 lenSq = v.x * v.x + v.y * v.y + v.z * v.z;
    if (lenSq <= 1e-12f)
        return v;
    return v * (1.0f / std::sqrt(lenSq));
}

// The camera's ORIENTATION in model space, and its inverse — the basis a
// billboarded bone is aligned against.
//
// Orthonormalised, not just de-translated. An actor's world transform carries
// the profile's unit scale (40x for a WoW creature) and its axis rebase, and
// neither belongs in a rotation: the bone's row lengths are measured through
// this basis and mapped back through its inverse, so any scale left in it gets
// SQUARED — measured at 1600 on a 40x actor, which is a sprite covering the
// screen. Orthonormal also makes the inverse a transpose, exactly.
//
// Then forced left-handed. The basis the client installs for an unrotated bone
// is rows `(0,0,-1) (1,0,0) (0,1,0)`, whose determinant is -1; a billboard
// cannot mirror a model, so the view basis those constants are written against
// is left-handed too and the two cancel. Ours is `look_at_rh` composed with a
// rebase of unknown handedness, so the sign is normalised here rather than
// assumed — feeding the client's constants a right-handed basis inverts every
// billboarded bone's frame, which flips its skinned normals and blows the
// shading out to white.
bool M2CameraBasis(const Matrix44f& world, const Matrix44f& view, Matrix44f& basis,
                   Matrix44f& inverse) {
    const Matrix44f mv = world * view;
    Vector3f r[3] = {RowOf(mv, 0), RowOf(mv, 1), RowOf(mv, 2)};

    // Gram-Schmidt, which keeps the handedness the input had.
    for (i32 k = 0; k < 3; ++k) {
        for (i32 j = 0; j < k; ++j)
            r[k] = r[k] - r[j] * r[k].dot(r[j]);
        const f32 len = r[k].length();
        if (len <= 1e-8f)
            return false;  // degenerate world transform: nothing to align to
        r[k] = r[k] * (1.0f / len);
    }
    if (r[0].dot(whiteout::cross(r[1], r[2])) > 0.0f) {
        for (i32 k = 0; k < 3; ++k)
            r[k].z = -r[k].z;
    }

    basis = Matrix44f::identity();
    inverse = Matrix44f::identity();
    for (i32 k = 0; k < 3; ++k) {
        SetRow(basis, k, r[k]);
        // Orthonormal, so the inverse is the transpose.
        inverse.data[0][k] = r[k].x;
        inverse.data[1][k] = r[k].y;
        inverse.data[2][k] = r[k].z;
    }
    return true;
}

// Screen-align one bone. `world` is the bone's model-space matrix as the parent
// chain left it, `local` the local transform that produced it, and `viewBasis`
// the model→view 3x3 with `viewBasisInv` its inverse.
//
// The client (`AnimateMT`, the `flags & 0x78` block) does this with no camera
// vector at all, because it composes the whole palette in VIEW space: a root
// bone's parent is `model x view`, so overwriting a bone's basis with one that
// is constant in view space *is* the billboard. Ours is a model-space palette,
// so the same three steps have to be conjugated through `viewBasis` — the axes
// are read in view space, replaced there, and mapped back.
//
// Both halves of the client's fix-up are kept because both are load-bearing:
// the row lengths are restored from the composed matrix (a billboard must not
// also rescale the bone), and the translation is rebuilt so the pivot lands
// where the pre-billboard matrix put it (a billboard rotates in place).
Matrix44f M2BillboardBone(const Matrix44f& world, const Matrix44f& local, M2Billboard mode,
                          const Matrix44f& viewBasis, const Matrix44f& viewBasisInv,
                          const Vector3f& pivot, const Vector3f& eye) {
    // The bone's axes as the camera sees them.
    const Matrix44f viewSpace = world * viewBasis;
    const f32 len[3] = {RowOf(viewSpace, 0).length(), RowOf(viewSpace, 1).length(),
                        RowOf(viewSpace, 2).length()};
    const Vector3f anchor = whiteout::transform_point(pivot, world);

    Matrix44f bb = Matrix44f::identity();
    switch (mode) {
    case M2Billboard::Spherical: {
        // Every axis replaced, from the bone's own LOCAL rotation with its
        // columns permuted: row k becomes `(local[k][1], local[k][2],
        // -local[k][0])`. Reinterpreting a local basis as a view-space one is
        // the client's, not a reading of it — and it is what lets a bone that
        // animates its own rotation spin in the screen plane instead of
        // freezing. An unsampled bone's local transform is identity, which
        // constant-folds to the fixed basis the client keeps in a literal.
        for (i32 r = 0; r < 3; ++r)
            SetRow(bb, r,
                   SafeNormalize({local.data[r][1], local.data[r][2], -local.data[r][0]}));
        break;
    }
    case M2Billboard::LockX: {
        // Cylindrical: the named axis survives, the other two swing to face the
        // camera. `(y, -x, 0)` is the locked axis turned a quarter turn inside
        // the screen plane, which is what puts the third axis nearest the eye.
        const Vector3f x = SafeNormalize(RowOf(viewSpace, 0));
        const Vector3f y = SafeNormalize({x.y, -x.x, 0.0f});
        SetRow(bb, 0, x);
        SetRow(bb, 1, y);
        SetRow(bb, 2, whiteout::cross(y, x));
        break;
    }
    case M2Billboard::LockY: {
        const Vector3f y = SafeNormalize(RowOf(viewSpace, 1));
        const Vector3f x = SafeNormalize({-y.y, y.x, 0.0f});
        SetRow(bb, 0, x);
        SetRow(bb, 1, y);
        SetRow(bb, 2, whiteout::cross(y, x));
        break;
    }
    case M2Billboard::LockZ: {
        const Vector3f z = SafeNormalize(RowOf(viewSpace, 2));
        const Vector3f y = SafeNormalize({z.y, -z.x, 0.0f});
        SetRow(bb, 0, whiteout::cross(z, y));
        SetRow(bb, 1, y);
        SetRow(bb, 2, z);
        break;
    }
    case M2Billboard::AimAtCamera: {
        // X points from the bone at the eye rather than down the view axis. The
        // client (AnimateBoneMT's 0x4000000 case) then takes Y as the view's X
        // axis and Z as its Y, both signed by the eye direction's depth alone:
        // at the centre of the screen that is the spherical frame, and off it the
        // frame shears a little rather than staying square.
        const Vector3f x = SafeNormalize(whiteout::transform_normal(eye - anchor, viewBasis));
        const Vector3f y = SafeNormalize({-x.z, 0.0f, 0.0f});
        SetRow(bb, 0, x);
        SetRow(bb, 1, y);
        SetRow(bb, 2, SafeNormalize({0.0f, -x.z * y.x, 0.0f}));
        break;
    }
    case M2Billboard::None:
        return world;
    }

    for (i32 r = 0; r < 3; ++r)
        SetRow(bb, r, RowOf(bb, r) * len[r]);

    Matrix44f out = bb * viewBasisInv;
    const Vector3f rebased = whiteout::transform_normal(pivot, out);
    out.data[3][0] = anchor.x - rebased.x;
    out.data[3][1] = anchor.y - rebased.y;
    out.data[3][2] = anchor.z - rebased.z;
    return out;
}

// The parent matrix bone `i` composes against, after its three "ignore parent"
// flags have had their say (12.1 `CM2Model_AnimateBoneMT` 0x1418CA879): `0x2`
// alone normalises the parent's basis rows; `0x4`, with or without `0x2`, puts
// the identity basis every caller passes in their place, dropping the parent's
// rotation and scale alike; `0x1` drops its translation.
Matrix44f M2ParentFor(const Matrix44f& parent, u32 flags, const Vector3f& pivot) {
    using ::whiteout::m2::BoneFlag;
    constexpr u32 kIgnoreMask = static_cast<u32>(BoneFlag::IgnoreParentTranslate) |
                                static_cast<u32>(BoneFlag::IgnoreParentScale) |
                                static_cast<u32>(BoneFlag::IgnoreParentRotation);
    if ((flags & kIgnoreMask) == 0)
        return parent;

    Matrix44f m = parent;
    const u32 basis = flags & (static_cast<u32>(BoneFlag::IgnoreParentScale) |
                               static_cast<u32>(BoneFlag::IgnoreParentRotation));
    if (basis == static_cast<u32>(BoneFlag::IgnoreParentScale)) {
        for (i32 row = 0; row < 3; ++row) {
            Vector3f v{m.data[row][0], m.data[row][1], m.data[row][2]};
            const f32 len = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
            if (len > 1e-6f)
                v *= 1.0f / len;
            m.data[row][0] = v.x;
            m.data[row][1] = v.y;
            m.data[row][2] = v.z;
        }
    } else if (basis != 0) {
        for (i32 row = 0; row < 3; ++row)
            for (i32 col = 0; col < 3; ++col)
                m.data[row][col] = (row == col) ? 1.0f : 0.0f;
    }

    if (flags & static_cast<u32>(BoneFlag::IgnoreParentTranslate)) {
        m.data[3][0] = m.data[3][1] = m.data[3][2] = 0.0f;
    } else {
        // Keep the pivot where the unmodified parent put it, so replacing the
        // basis rotates the bone in place instead of flinging it.
        const Vector3f anchored = whiteout::transform_point(pivot, parent);
        const Vector3f rebased = whiteout::transform_normal(pivot, m);
        m.data[3][0] = anchored.x - rebased.x;
        m.data[3][1] = anchored.y - rebased.y;
        m.data[3][2] = anchored.z - rebased.z;
    }
    return m;
}

} // namespace

std::vector<::whiteout::u8> ContentProviderCascFs::readFile(::whiteout::u32 fileId) const {
    if (!provider_)
        return {};
    auto bytes = provider_->ReadFile(ContentRef::FromFileId(fileId));
    if (!bytes)
        return {};
    return std::move(*bytes);
}

bool ContentProviderCascFs::fileExists(::whiteout::u32 fileId) const {
    // No cheaper probe than a read: IContentProvider has no existence query,
    // and adding one for this would push a CASC-shaped concept into an
    // interface three unrelated hosts implement. The parser calls this rarely.
    return !readFile(fileId).empty();
}

std::vector<::whiteout::u8> ContentProviderPathFs::readFile(const std::string& path) const {
    if (!provider_)
        return {};
    auto bytes = provider_->ReadFile(path);
    if (!bytes)
        return {};
    return std::move(*bytes);
}

bool ContentProviderPathFs::fileExists(const std::string& path) const {
    return !readFile(path).empty();
}

std::shared_ptr<M2ModelAdapter> M2ModelAdapter::Load(const ContentRef& ref,
                                                     std::span<const ::whiteout::u8> bytes,
                                                     IContentProvider* provider,
                                                     bool lazyAnimations) {
    if (bytes.empty())
        return nullptr;
    ::whiteout::m2::Parser parser;
    parser.setLazyAnimations(lazyAnimations);
    ::whiteout::m2::Model model;
    // Heap-allocated rather than a local, because a lazy parse reads `.anim`
    // siblings through this wrapper long after Load returns.
    std::shared_ptr<void> fsKeepAlive;
    // The ref's discriminant picks the route, because it is the same question:
    // a model named by id has id-named siblings, a model named by path has its
    // siblings on disk beside it.
    //
    // The web build compiles -fno-exceptions, where `try` is a hard error. The
    // parser collects issues rather than throwing, so the handler only ever
    // sees what the STL raised on malformed input; same guard as
    // m3_model_adapter.cpp.
    auto parsePrimary = [&] {
        if (ref.IsFileId()) {
            auto fs = std::make_shared<ContentProviderCascFs>(provider);
            model = parser.parse(*fs, bytes);
            fsKeepAlive = std::move(fs);
        } else {
            auto fs = std::make_shared<ContentProviderPathFs>(provider);
            model = parser.parse(*fs, ref.path);
            fsKeepAlive = std::move(fs);
        }
    };
#if defined(__cpp_exceptions)
    try {
        parsePrimary();
    } catch (const std::exception& e) {
        std::fprintf(stderr, "[m2] parse failed for '%s': %s\n", ref.Describe().c_str(), e.what());
        return nullptr;
    }
#else
    parsePrimary();
#endif
    if (parser.hasIssues()) {
        // Issues are not necessarily fatal — the parser reports what it
        // skipped. Surface them rather than letting a half-read model look
        // like a clean one.
        for (const auto& issue : parser.getIssues())
            std::fprintf(stderr, "[m2] %s\n", issue.c_str());
    }
    if (model.skinProfiles.empty() && !ref.IsFileId() && provider) {
        // A path-addressed model is not necessarily a model with path-addressed
        // siblings. Anything Legion or later names its skins by fileDataID in
        // SFID, so a loose `.m2` sitting on disk beside no `.skin` at all is
        // normal — those skins live in the install's CASC and are reachable by
        // id, which is the route this retry takes. Pre-Legion models never get
        // here: their positional `<name>NN.skin` siblings resolved above.
        ::whiteout::m2::Parser byId;
        byId.setLazyAnimations(lazyAnimations);
        auto parseById = [&] {
            auto fs = std::make_shared<ContentProviderCascFs>(provider);
            ::whiteout::m2::Model retry = byId.parse(*fs, bytes);
            if (!retry.skinProfiles.empty()) {
                model = std::move(retry);
                fsKeepAlive = std::move(fs);
            }
        };
#if defined(__cpp_exceptions)
        try {
            parseById();
        } catch (const std::exception& e) {
            std::fprintf(stderr, "[m2] id-route retry failed for '%s': %s\n",
                         ref.Describe().c_str(), e.what());
        }
#else
        parseById();
#endif
    }
    if (model.skinProfiles.empty()) {
        // Both routes are exhausted: the skins are named by id and no storage
        // could resolve them. A configuration problem, not a malformed model.
        std::fprintf(stderr, "[m2] no skin profile resolved for '%s'; is a WoW CASC configured?\n",
                     model.modelName.c_str());
        return nullptr;
    }
    if (model.parentSkeleton && !model.parentSkeleton->loaded && provider) {
        // A path parse cannot reach the SKPD parent, which is named by id. A lazy
        // parent reads its `.anim`s through this file system for the adapter's life.
        auto parentFs = std::make_shared<ContentProviderCascFs>(provider);
        if (::whiteout::m2::loadParentSkeleton(model, *parentFs, lazyAnimations) && lazyAnimations) {
            fsKeepAlive = std::make_shared<std::pair<std::shared_ptr<void>, std::shared_ptr<void>>>(
                std::move(fsKeepAlive), std::move(parentFs));
        }
    }
    if (!lazyAnimations)
        fsKeepAlive.reset();
    return std::make_shared<M2ModelAdapter>(std::move(model), std::move(fsKeepAlive));
}

namespace {

// `CM2Model_InitializeLoaded`'s one-bone fast path (0x1418BA1E4): bone 0 stays
// identity and is never animated. It tests the 16-bit runtime copy of the root's
// flags, so its 0x4000000 part never matches and a lone aim-at-camera root takes
// the path; the `.skel` twin tests the whole word.
bool M2TakesRootFastPath(const ::whiteout::m2::Model& m) {
    if (m.bones.size() != 1 || m.sequences.size() != 1 || !m.lights.empty() ||
        !m.cameras.empty() || !m.ribbonEmitters.empty() || !m.particleEmitters.empty() ||
        !m.colors.empty())
        return false;
    const bool skeleton =
        hasFlag(m.globalFlags.value, ::whiteout::m2::GlobalFlag::ExternalSkeleton);
    const u32 word = skeleton ? m.bones[0].flags : (m.bones[0].flags & 0xFFFFu);
    return (word & 0x40002F8u) == 0;
}

// The non-root bones 12.1 evaluates in a frame, in its order. The per-frame
// pre-pass (`sub_1418CD240`) walks the LOD bone order over the bones a loaded
// skin references (and their ancestors, `0x100000`) and those with `0x80000` or
// `0x2000000`; a bone an emitter, ribbon or light rides is then animated on
// request. Every LOD skin is loaded, so every profile counts.
std::vector<u32> M2WindEvaluationOrder(const ::whiteout::m2::Model& m) {
    const usize n = m.bones.size();
    std::vector<u8> prepass(n, 0), onDemand(n, 0);
    const auto chain = [&](std::vector<u8>& set, i64 bone) {
        while (bone >= 0 && static_cast<usize>(bone) < n && !set[static_cast<usize>(bone)]) {
            set[static_cast<usize>(bone)] = 1;
            bone = m.bones[static_cast<usize>(bone)].parentBoneId;
        }
    };
    for (const auto* profiles : {&m.skinProfiles, &m.lodProfiles}) {
        for (const auto& skin : *profiles) {
            for (const auto& section : skin.submeshes) {
                for (u32 k = 0; k < section.boneCount; ++k) {
                    const usize combo = static_cast<usize>(section.boneComboIndex) + k;
                    if (combo < m.boneCombos.size())
                        chain(prepass, m.boneCombos[combo]);
                }
            }
        }
    }
    for (usize i = 0; i < n; ++i) {
        if (m.bones[i].flags & (0x80000u | 0x2000000u))
            chain(prepass, static_cast<i64>(i));
    }
    for (const auto& e : m.particleEmitters)
        chain(onDemand, e.boneId);
    for (const auto& r : m.ribbonEmitters)
        chain(onDemand, r.boneId);
    for (const auto& l : m.lights)
        chain(onDemand, l.boneId);

    // `CM2Shared_Initialize`'s bone order: untiered, then 0x40000, 0x20000 and
    // 0x10000 last (the tiers nest).
    const auto tier = [&](usize i) {
        const u32 f = m.bones[i].flags;
        return (f & 0x10000u) ? 3 : (f & 0x20000u) ? 2 : (f & 0x40000u) ? 1 : 0;
    };
    std::vector<u32> out;
    for (int t = 0; t < 4; ++t) {
        for (usize i = 1; i < n; ++i) {
            if (prepass[i] && tier(i) == t)
                out.push_back(static_cast<u32>(i));
        }
    }
    for (usize i = 1; i < n; ++i) {
        if (onDemand[i] && !prepass[i])
            out.push_back(static_cast<u32>(i));
    }
    return out;
}

} // namespace

M2ModelAdapter::M2ModelAdapter(::whiteout::m2::Model model, std::shared_ptr<void> fsKeepAlive)
    : model_(std::move(model)), fsKeepAlive_(std::move(fsKeepAlive)) {
    // Profile 0 is the highest detail level. LOD selection is a later phase;
    // taking one and saying so beats taking whichever happens to be first
    // without noticing there were others.
    profileIndex_ = 0;
    if (profileIndex_ < model_.skinProfiles.size())
        submeshCount_ = model_.skinProfiles[profileIndex_].submeshes.size();
    globalLoops_.reserve(model_.globalLoops.size());
    for (const auto& g : model_.globalLoops)
        globalLoops_.push_back(g.timestamp);
    BuildSequenceTable();
    rootFastPath_ = M2TakesRootFastPath(model_);
    boneWind_ = hasFlag(model_.globalFlags.value, ::whiteout::m2::GlobalFlag::BoneWind);
    groundSnap_ =
        !hasFlag(model_.globalFlags.value, ::whiteout::m2::GlobalFlag::ExternalSkeleton) &&
        std::any_of(model_.bones.begin(), model_.bones.end(), [](const ::whiteout::m2::Bone& b) {
            return (b.flags & static_cast<u32>(::whiteout::m2::BoneFlag::GroundSnap)) != 0;
        });
    if (boneWind_)
        windBones_ = M2WindEvaluationOrder(model_);
    BuildBoneSpawnSources();

    lodInfo_.levels = static_cast<u32>(
        (std::max)(renderer::profiles::wow::M2LodSkins(model_, profileIndex_).size(), usize{1}));
    if (model_.lodProfile) {
        lodInfo_.lodDistance = model_.lodProfile->lodDistance;
        lodInfo_.lambda = model_.lodProfile->lodScale();
        // `M2InitChunkedData` sets 4 when `D` is a real distance.
        lodInfo_.flags = model_.lodProfile->flags |
                         (lodInfo_.lodDistance >= std::numeric_limits<f32>::min() ? 4 : 0);
    }
    // `sub_1418DE2A0`: the Stand sequence's bounds, else the first sequence's.
    const ::whiteout::m2::Sequence* stand = nullptr;
    for (const auto& seq : model_.sequences)
        if (seq.id == 0 && (!stand || seq.variationIndex < stand->variationIndex))
            stand = &seq;
    if (!stand && !model_.sequences.empty())
        stand = &model_.sequences.front();
    if (stand) {
        lodInfo_.radius = stand->bounding.sphereRadius;
        lodInfo_.center = {(stand->bounding.minimum.x + stand->bounding.maximum.x) * 0.5f,
                           (stand->bounding.minimum.y + stand->bounding.maximum.y) * 0.5f,
                           (stand->bounding.minimum.z + stand->bounding.maximum.z) * 0.5f};
    }
}

void M2ModelAdapter::BuildSequenceTable() {
    sequenceTable_.clear();
    for (u32 i = 0; i < static_cast<u32>(model_.sequences.size()); ++i)
        sequenceTable_.push_back({false, i});
    if (!model_.parentSkeleton || !model_.parentSkeleton->loaded)
        return;
    // 12.1 looks an animation up in the child first and plays it from the parent
    // only when the child lacks the id and the model's PABC list does not block it
    // (`sub_1419148C0`), so an id the child has never reaches the parent's table.
    const auto& own = model_.sequences;
    const auto& blocked = model_.parentSequenceReplacements;
    const auto& parent = model_.parentSkeleton->sequences;
    for (u32 i = 0; i < static_cast<u32>(parent.size()); ++i) {
        const u16 id = parent[i].id;
        const auto sameId = [id](const ::whiteout::m2::Sequence& s) { return s.id == id; };
        if (std::any_of(own.begin(), own.end(), sameId) ||
            std::find(blocked.begin(), blocked.end(), id) != blocked.end())
            continue;
        sequenceTable_.push_back({true, i});
    }
}

const ::whiteout::m2::Sequence* M2ModelAdapter::SequenceOf(const SequenceRef& ref) const {
    if (!ref.parent)
        return ref.index < model_.sequences.size() ? &model_.sequences[ref.index] : nullptr;
    if (!model_.parentSkeleton)
        return nullptr;
    const auto& parent = model_.parentSkeleton->sequences;
    return ref.index < parent.size() ? &parent[ref.index] : nullptr;
}

std::vector<MeshData> M2ModelAdapter::GetMeshes() {
    std::vector<MeshData> out;
    // Every LOD skin, each geoset tagged with its level: the draw picks one.
    emittedSections_.clear();
    const auto skins = renderer::profiles::wow::M2LodSkins(model_, profileIndex_);
    for (usize lod = 0; lod < skins.size(); ++lod)
        AppendSkinMeshes(*skins[lod], static_cast<u32>(lod), out);
    RebuildGeosetVisibility();
    return out;
}

void M2ModelAdapter::AppendSkinMeshes(const ::whiteout::m2::SkinProfile& skin, u32 lod,
                                      std::vector<MeshData>& out) {
    const std::size_t vertexBase = M2VertexBase(model_, skin);
    out.reserve(out.size() + skin.submeshes.size());

    // Two levels of indirection, which is the whole trick of the format:
    //   skin.indices[i]            → an index into skin.vertices
    //   skin.vertices[thatIndex]   → an index into model_.vertices
    // A submesh names a contiguous run of both. We flatten each submesh into
    // its own mesh with indices rebased to zero, because MeshData is one
    // vertex array per mesh and the renderer's geoset upload assumes that.
    emittedSections_.reserve(emittedSections_.size() + skin.submeshes.size());
    // The client draws batches, so a section none of them names is not drawn:
    // the hidden ones of an opened .wem.
    std::vector<bool> batched(skin.submeshes.size(), skin.batches.empty());
    for (const auto& batch : skin.batches)
        if (batch.skinSectionIndex < batched.size())
            batched[batch.skinSectionIndex] = true;
    for (std::size_t s = 0; s < skin.submeshes.size(); ++s) {
        const auto& sec = skin.submeshes[s];
        if (sec.vertexCount == 0 || sec.indexCount == 0 || !batched[s])
            continue;

        const std::size_t vBegin = sec.vertexStart;
        const std::size_t vEnd = vBegin + sec.vertexCount;
        const std::size_t iBegin = M2IndexStart(sec);
        const std::size_t iEnd = iBegin + sec.indexCount;
        if (vEnd > skin.vertices.size() || iEnd > skin.indices.size())
            continue; // truncated skin; skip rather than read out of bounds

        MeshData mesh;
        mesh.geosetId = static_cast<i32>(lod) * renderer::profiles::wow::kM2LodGeosetStride +
                        static_cast<i32>(s);
        mesh.materialId = -1; // no materials in this phase; UnlitShading draws it
        mesh.lod = lod;
        // A gather, not a slice: the skin indirection means a submesh's
        // vertices are scattered through the global array. Still verbatim —
        // what moves is whole 48-byte records, never a decoded attribute.
        mesh.positions.reserve(sec.vertexCount);
        mesh.baked.stride = sizeof(M2Vertex);
        mesh.baked.attributes = DescribeM2Vertex();
        mesh.baked.data.resize(sec.vertexCount * sizeof(M2Vertex));
        u8* dst = mesh.baked.data.data();
        for (std::size_t v = vBegin; v < vEnd; ++v, dst += sizeof(M2Vertex)) {
            const std::size_t gv = vertexBase + skin.vertices[v];
            if (gv >= model_.vertices.size()) {
                // Out-of-range index: a zeroed record, matching the zeroed
                // position the CPU copy gets. Degenerate, but in-bounds.
                std::memset(dst, 0, sizeof(M2Vertex));
                mesh.positions.push_back({0.0f, 0.0f, 0.0f});
                continue;
            }
            const M2Vertex& src = model_.vertices[gv];
            std::memcpy(dst, &src, sizeof(M2Vertex));
            mesh.positions.push_back(src.position);
        }

        mesh.indices.reserve(sec.indexCount);
        for (std::size_t i = iBegin; i < iEnd; ++i) {
            const std::size_t local = skin.indices[i];
            // skin.indices is profile-global; rebase into this submesh.
            mesh.indices.push_back(static_cast<u32>(local - vBegin));
        }
        emittedSections_.push_back(sec.skinSectionId);
        out.push_back(std::move(mesh));
    }
}

void M2ModelAdapter::SetVisibleGeosets(std::vector<u16> skinSectionIds) {
    visibleSections_ = std::move(skinSectionIds);
    std::sort(visibleSections_.begin(), visibleSections_.end());
    visibleSections_.erase(std::unique(visibleSections_.begin(), visibleSections_.end()),
                           visibleSections_.end());
    hasVisibleSet_ = true;
    RebuildGeosetVisibility();
}

void M2ModelAdapter::SetClosedHands(std::array<bool, 2> closed) {
    // `unk_1438D0968` and `unk_1438D0948`: the finger key bones of each hand.
    constexpr std::array<std::array<i32, 7>, 2> kFingers{{
        {8, 9, 10, 11, 12, 86, 87},
        {13, 14, 15, 16, 17, 88, 89},
    }};
    closedFingers_.clear();
    handsClosed_ = -1;
    for (usize i = 0; i < sequenceTable_.size() && handsClosed_ < 0; ++i)
        if (const auto* seq = SequenceOf(sequenceTable_[i]); seq && seq->id == kHandsClosed)
            handsClosed_ = static_cast<i32>(i);
    if (handsClosed_ < 0)
        return;
    for (usize hand = 0; hand < closed.size(); ++hand)
        for (usize i = 0; closed[hand] && i < model_.bones.size(); ++i)
            if (std::find(kFingers[hand].begin(), kFingers[hand].end(), model_.bones[i].keyBoneId) !=
                kFingers[hand].end())
                closedFingers_.push_back(static_cast<i32>(i));
}

void M2ModelAdapter::RebuildGeosetVisibility() {
    geosetHidden_.clear();
    // No selection is the common case — a creature, a prop, a doodad. Leaving
    // the vector empty is what keeps Evaluate from writing geosetHidden at all,
    // so nothing pays for a feature only character models use.
    if (!hasVisibleSet_ || emittedSections_.empty())
        return;
    geosetHidden_.reserve(emittedSections_.size());
    for (const u16 section : emittedSections_) {
        const bool on = std::binary_search(visibleSections_.begin(), visibleSections_.end(),
                                           section);
        // A flag rather than a skip: the geoset stays uploaded, so a host can
        // switch hairstyle without re-spawning the actor.
        geosetHidden_.push_back(on ? u8{0} : u8{1});
    }
}

std::vector<TextureData> M2ModelAdapter::GetTextures() {
    std::vector<TextureData> out;
    out.reserve(model_.textures.size());
    for (usize i = 0; i < model_.textures.size(); ++i) {
        const auto& tex = model_.textures[i];
        TextureData td;
        td.textureId = static_cast<i32>(i);
        // Zero, not the M2 texture *type*: replaceableId is WC3's
        // team-colour/glow slot space, nothing maps the two, and AddModel reads
        // *any* non-zero value as "hand this slot to the replaceable manager",
        // which then owns the binding. M2's own customisation slots are carried
        // by the empty sharedKey below instead.
        td.replaceableId = 0;
        // Bit 0 wrap-U, bit 1 wrap-V — the same encoding StagedTexture uses.
        td.wrapFlags = tex.flags & 0x3u;

        // A composited slot outranks everything below it. Nothing names these
        // pixels — the game built them this load — so they ride the staging
        // path, which uploads a texture with no `sharedKey` from its own bytes.
        // First, so a character body whose type also has a TXID entry (an
        // authoring leftover on some models) takes the composite rather than
        // whatever that entry points at.
        const auto composite =
            std::find_if(composed_.begin(), composed_.end(),
                         [&](const M2ComposedTexture& c) { return c.textureType == tex.type; });
        if (composite != composed_.end() && !composite->rgba.empty()) {
            td.width = static_cast<i32>(composite->width);
            td.height = static_cast<i32>(composite->height);
            td.mipLevels = 1;
            td.format = gfx::Format::R8G8B8A8_UNORM;
            td.pixels = composite->rgba;
            out.push_back(std::move(td));
            continue;
        }

        if (!tex.filename.empty()) {
            td.sharedKey = tex.filename;
        } else if (i < model_.texture_ids.size() && model_.texture_ids[i] != 0) {
            // Chunked models name their textures by fileDataID in TXID and
            // leave `filename` a lone NUL. `#<id>` is ContentRef::Describe's
            // own spelling, which UploadStagedTextures reverses.
            td.sharedKey = "#" + std::to_string(model_.texture_ids[i]);
        } else if (tex.type < replaceableByType_.size() && !replaceableByType_[tex.type].empty()) {
            // A replaceable slot the game filled in. TXID carries a 0 for these
            // — the file that belongs here is a property of what the model was
            // spawned as, not of the model — so this branch is reached only
            // once the WoW profile has said what it is.
            td.sharedKey = replaceableByType_[tex.type];
        }
        // Anything left with an empty key is a slot nothing resolved (character
        // customisation, or a creature opened without the client databases in
        // reach) or a genuinely nameless texture; both bind the white default.
        out.push_back(std::move(td));
    }
    return out;
}

::whiteout::flakes::ModelBounds M2ModelAdapter::GetBounds() {
    ::whiteout::flakes::ModelBounds b;
    const auto& e = model_.bounding;
    const bool degenerate = e.maximum.x <= e.minimum.x && e.maximum.y <= e.minimum.y &&
                            e.maximum.z <= e.minimum.z;
    if (!degenerate) {
        b.min = {e.minimum.x, e.minimum.y, e.minimum.z};
        b.max = {e.maximum.x, e.maximum.y, e.maximum.z};
        b.valid = true;
        return b;
    }
    // Fall through to the interface's union-over-positions default when the
    // model carries no usable box of its own.
    return IModelSource::GetBounds();
}

namespace {

// Finite, the right way round and not empty: not the inverted ±FLT_MAX box a
// particle-only model's sequences carry, nor the ±1e7 one in its header.
bool Frameable(const ::whiteout::m2::Extent& e) {
    const f32 corners[6] = {e.minimum.x, e.minimum.y, e.minimum.z, e.maximum.x, e.maximum.y, e.maximum.z};
    for (const f32 c : corners)
        if (!std::isfinite(c) || std::abs(c) > 1e6f)
            return false;
    if (e.maximum.x < e.minimum.x || e.maximum.y < e.minimum.y || e.maximum.z < e.minimum.z)
        return false;
    return e.maximum.x > e.minimum.x || e.maximum.y > e.minimum.y || e.maximum.z > e.minimum.z;
}

::whiteout::flakes::ModelBounds BoundsOf(const ::whiteout::m2::Extent& e) {
    ::whiteout::flakes::ModelBounds b;
    b.min = {e.minimum.x, e.minimum.y, e.minimum.z};
    b.max = {e.maximum.x, e.maximum.y, e.maximum.z};
    b.valid = true;
    return b;
}

} // namespace

::whiteout::flakes::ModelBounds M2ModelAdapter::GetFramingBounds(i32 sequence) {
    if (sequence >= 0 && static_cast<usize>(sequence) < sequenceTable_.size()) {
        const ::whiteout::m2::Sequence* seq = SequenceOf(sequenceTable_[static_cast<usize>(sequence)]);
        if (seq && Frameable(seq->bounding))
            return BoundsOf(seq->bounding);
    }
    // The header's holds a particle-only model's spray, which no sequence does.
    if (Frameable(model_.bounding))
        return BoundsOf(model_.bounding);
    return IModelSource::GetBounds();
}

std::vector<renderer::model::CameraPreset> M2ModelAdapter::GetCameraPresets() {
    std::vector<renderer::model::CameraPreset> out;
    // The first key of the first table, on top of its base. 4.0 moved the field
    // of view into a track; both are diagonal, as an MDX camera's is.
    const auto firstKey = [](const auto& track, auto fallback) {
        return !track.values.empty() && !track.values[0].empty() ? track.values[0][0] : fallback;
    };
    for (usize i = 0; i < model_.cameras.size(); ++i) {
        const ::whiteout::m2::Camera& cam = model_.cameras[i];
        renderer::model::CameraPreset cp;
        const char* kind = cam.type == 0 ? "Portrait" : cam.type == 1 ? "CharacterInfo" : "Camera";
        cp.name = kind;
        for (usize j = 0; j < i; ++j)
            if (model_.cameras[j].type == cam.type) {
                cp.name += " " + std::to_string(i);
                break;
            }
        const ::whiteout::m2::CameraSpline rest{};
        cp.position = cam.positionBase + firstKey(cam.positions, rest).value;
        cp.target = cam.targetPositionBase + firstKey(cam.targetPositions, rest).value;
        const f32 fov = cam.fieldOfView > 0.0f ? cam.fieldOfView : firstKey(cam.fieldOfViewTrack, 0.0f);
        if (fov > 0.0f)
            cp.fovDiagonal = fov;
        cp.staticRoll = firstKey(cam.roll, 0.0f);
        // In yards, as the pose is; a camera without planes gets a centimetre to
        // a kilometre.
        const bool planes = cam.farClip > cam.nearClip && cam.nearClip > 0.0f;
        cp.zNear = planes ? cam.nearClip : 0.01f;
        cp.zFar = planes ? cam.farClip : 1000.0f;
        const Vector3f back = cp.position - cp.target;
        cp.distance = back.length();
        if (cp.distance > 1e-4f) {
            cp.pitch = std::asin(std::clamp(back.z / cp.distance, -1.0f, 1.0f));
            cp.yaw = std::atan2(back.y, back.x);
        }
        out.push_back(std::move(cp));
    }
    return out;
}

SkeletonData M2ModelAdapter::GetSkeleton() {
    SkeletonData sk;
    // Every `.m2` has at least one bone — the client asserts `data->bones.count
    // > 0` before it animates anything. Synthesising one for a model that
    // somehow has none keeps the invariant total, so the draw path never has to
    // handle a skinned geoset with no palette behind it.
    const usize boneCount = std::max<usize>(model_.bones.size(), 1);
    sk.nodeCount = static_cast<i32>(boneCount);
    sk.inverseBindMatrices.assign(boneCount, Matrix44f::identity());
    sk.nodePivots.assign(boneCount, Vector3f{0.0f, 0.0f, 0.0f});
    sk.nodeParents.assign(boneCount, -1);
    sk.billboardFlags.assign(boneCount, BONE_BILLBOARD_NONE);

    using ::whiteout::m2::BoneFlag;
    for (usize i = 0; i < model_.bones.size(); ++i) {
        const auto& b = model_.bones[i];
        sk.nodePivots[i] = b.pivot;
        sk.nodeParents[i] =
            (b.parentBoneId >= 0 && static_cast<usize>(b.parentBoneId) < model_.bones.size())
                ? static_cast<i32>(b.parentBoneId)
                : -1;
        // Routed through the same decode `Evaluate` billboards with, so what
        // this publishes is what the bone actually does — a bone setting two
        // bits reads as NONE here because that is how it renders.
        switch (M2BillboardOf(b.flags)) {
        case M2Billboard::Spherical: sk.billboardFlags[i] = BONE_BILLBOARD_FULL; break;
        case M2Billboard::LockX: sk.billboardFlags[i] = BONE_BILLBOARD_LOCK_X; break;
        case M2Billboard::LockY: sk.billboardFlags[i] = BONE_BILLBOARD_LOCK_Y; break;
        case M2Billboard::LockZ: sk.billboardFlags[i] = BONE_BILLBOARD_LOCK_Z; break;
        case M2Billboard::AimAtCamera: sk.billboardFlags[i] = BONE_BILLBOARD_FULL; break;
        case M2Billboard::None: break;
        }
    }
    return sk;
}

std::vector<SkinWeightData> M2ModelAdapter::GetSkinWeights() {
    std::vector<SkinWeightData> out;
    const auto skins = renderer::profiles::wow::M2LodSkins(model_, profileIndex_);
    for (usize lod = 0; lod < skins.size(); ++lod)
        AppendSkinWeights(*skins[lod], static_cast<u32>(lod), out);
    return out;
}

void M2ModelAdapter::AppendSkinWeights(const ::whiteout::m2::SkinProfile& skin, u32 lod,
                                       std::vector<SkinWeightData>& out) const {
    const std::size_t vertexBase = M2VertexBase(model_, skin);
    const i32 boneCount = static_cast<i32>(model_.bones.size());
    out.reserve(out.size() + skin.submeshes.size());

    for (usize s = 0; s < skin.submeshes.size(); ++s) {
        const auto& sec = skin.submeshes[s];
        // Same skips GetMeshes takes, so geoset ids line up one for one.
        if (sec.vertexCount == 0 || sec.indexCount == 0)
            continue;
        const usize vBegin = sec.vertexStart;
        const usize vEnd = vBegin + sec.vertexCount;
        if (vEnd > skin.vertices.size())
            continue;

        SkinWeightData sw;
        sw.geosetId = static_cast<i32>(lod) * renderer::profiles::wow::kM2LodGeosetStride +
                      static_cast<i32>(s);
        sw.influences.resize(sec.vertexCount);

        // Bone 0 always occupies slot 0, so a submesh whose vertices are all
        // unweighted still has a palette to point at.
        std::unordered_map<i32, i32> globalToLocal;
        sw.subsetNodeIndices.push_back(0);
        globalToLocal.emplace(0, 0);

        for (usize v = vBegin; v < vEnd; ++v) {
            VertexInfluence& inf = sw.influences[v - vBegin];
            const usize gv = vertexBase + skin.vertices[v];
            if (gv >= model_.vertices.size())
                continue; // zeroed record, matching GetMeshes
            const M2Vertex& src = model_.vertices[gv];
            for (i32 k = 0; k < 4; ++k) {
                const f32 w = static_cast<f32>(src.boneWeights[k]) * (1.0f / 255.0f);
                inf.weight[k] = w;
                if (w <= 0.0f)
                    continue;
                // The `.m2` vertex names its bones globally — what
                // CM2Model::TransformVerticesNoUVSelect_cpp indexes the bone
                // matrix array with directly. (The `.skin`'s own `bones` array
                // is the *section-local* twin the client's shader path
                // substitutes, resolved through boneCombos; either reaches the
                // same bone, and the global one needs no second table.)
                i32 g = static_cast<i32>(src.boneIndices[k]);
                if (g < 0 || g >= boneCount)
                    g = 0;
                auto [it, inserted] = globalToLocal.emplace(g, 0);
                if (inserted) {
                    it->second = static_cast<i32>(sw.subsetNodeIndices.size());
                    sw.subsetNodeIndices.push_back(g);
                }
                inf.boneIdx[k] = it->second;
            }
        }
        out.push_back(std::move(sw));
    }
}

std::vector<u32> M2ModelAdapter::GetGlobalSequences() {
    std::vector<u32> out;
    out.reserve(model_.globalLoops.size());
    for (const auto& g : model_.globalLoops)
        out.push_back(g.timestamp);
    return out;
}

std::vector<SequenceInfo> M2ModelAdapter::GetSequences() const {
    std::vector<SequenceInfo> out;
    out.reserve(sequenceTable_.size());
    for (const SequenceRef& ref : sequenceTable_) {
        const ::whiteout::m2::Sequence* entry = SequenceOf(ref);
        if (!entry)
            continue;
        const auto& seq = *entry;
        SequenceInfo s;
        const std::string_view name = M2AnimationName(seq.id);
        s.name = name.empty() ? ("Anim" + std::to_string(seq.id)) : std::string(name);
        // Variations share an id and are distinguished only by their index, so
        // the number has to be in the name or a host's list reads as duplicates.
        if (seq.variationIndex != 0)
            s.name += " (" + std::to_string(seq.variationIndex) + ")";
        // Each `.m2` sequence is its own timeline from zero — unlike MDX, where
        // every sequence is a window into one global one.
        s.startMs = 0;
        s.endMs = static_cast<i32>(seq.duration);
        s.moveSpeed = seq.movespeed * 100.0f;
        // `rarity` stays 0. M2's `frequency` is a selection *probability* and
        // MDX's rarity runs the other way, so feeding one to the other would
        // make a host's random pick prefer exactly the wrong variations.
        //
        // Bit 0, not WhiteoutLib's `SequenceFlag::Looping` (0x20): 0x20 is part
        // of the `flags & 0x130` mask that says where a sequence's *keys* live
        // and is set on Stand and Attack1H alike. What decides looping is bit 0
        // — `CM2Model::AnimateMTSimple` clamps the clock to the sequence's
        // window when it is set and wraps `now % duration` when it is not.
        s.nonLooping = (static_cast<u32>(seq.flags) & 0x1u) != 0;
        out.push_back(std::move(s));
    }
    if (out.empty()) {
        // A model with no sequence table still needs one entry: the actor's
        // clock advances against it, and global-sequence tracks run regardless.
        SequenceInfo s;
        s.name = "Stand";
        s.endMs = 1000;
        out.push_back(std::move(s));
    }
    return out;
}

TransitionPolicy M2ModelAdapter::DefaultTransition() const {
    TransitionPolicy p;
    p.crossFade = true;
    p.style = TransitionStyle::TwoSlot;
    p.sequenceBlendInMs.reserve(sequenceTable_.size());
    for (const SequenceRef& ref : sequenceTable_) {
        const ::whiteout::m2::Sequence* seq = SequenceOf(ref);
        p.sequenceBlendInMs.push_back(seq ? static_cast<i32>(seq->blendTimeIn) : -1);
    }
    return p;
}

M2Clocks M2ModelAdapter::BuildClocks(const PoseRequest& req) const {
    // A host's sequence index names an entry of sequenceTable_; the tracks are
    // indexed by the entry's own table.
    const auto resolve = [&](i32 listed, bool& fromParent) -> i32 {
        fromParent = false;
        if (listed < 0 || static_cast<usize>(listed) >= sequenceTable_.size())
            return listed;
        fromParent = sequenceTable_[static_cast<usize>(listed)].parent;
        return static_cast<i32>(sequenceTable_[static_cast<usize>(listed)].index);
    };
    // A lazily parsed model has not read this sequence's `.anim` yet. Asking
    // first keeps a model whose siblings are missing from re-reading them every
    // frame — sequenceKeysPending is false once a load has been tried.
    const auto ensureKeys = [&](i32 sequence, bool fromParent) {
        if (sequence < 0)
            return;
        const u32 s = static_cast<u32>(sequence);
        if (fromParent) {
            if (::whiteout::m2::parentSequenceKeysPending(model_, s))
                ::whiteout::m2::loadParentSequence(model_, s);
        } else if (::whiteout::m2::sequenceKeysPending(model_, s)) {
            ::whiteout::m2::loadSequence(model_, s);
        }
    };
    const auto durationOf = [&](i32 sequence, bool fromParent) -> u32 {
        if (sequence < 0)
            return 0;
        const auto& table = fromParent ? model_.parentSkeleton->sequences : model_.sequences;
        return static_cast<usize>(sequence) < table.size() ? table[static_cast<usize>(sequence)].duration
                                                            : 0u;
    };

    // Each key bone a clip roots owns a clock (`-1` is the model's, bone 0):
    // its first clip is the primary, its second the secondary.
    const usize boneCount = model_.bones.size();
    std::vector<i32> roots{0};
    std::vector<i32> primaryOf{-1};
    std::vector<i32> secondaryOf{-1};
    for (usize c = 0; c < req.clips.size(); ++c) {
        const i32 root = req.clips[c].rootNode < 0 ? 0 : req.clips[c].rootNode;
        if (root != 0 && static_cast<usize>(root) >= boneCount)
            continue;
        const auto it = std::find(roots.begin(), roots.end(), root);
        const usize k = static_cast<usize>(it - roots.begin());
        if (it == roots.end()) {
            roots.push_back(root);
            primaryOf.push_back(static_cast<i32>(c));
            secondaryOf.push_back(-1);
        } else if (primaryOf[k] < 0) {
            primaryOf[k] = static_cast<i32>(c);
        } else if (secondaryOf[k] < 0) {
            secondaryOf[k] = static_cast<i32>(c);
        }
    }
    // A hand that holds something: its fingers' clip goes after the host's own,
    // and gives way to one the host roots at the same bone.
    std::span<const ClipRef> clips = req.clips;
    std::vector<ClipRef> withHands;
    if (!closedFingers_.empty() && primaryOf[0] >= 0 && clips[static_cast<usize>(primaryOf[0])].sequence >= 0) {
        ClipRef closed;
        closed.sequence = handsClosed_;
        bool fromParent = false;
        const u32 length = durationOf(resolve(handsClosed_, fromParent), fromParent);
        const i32 now = (std::max)(req.globalTimeMs, 0);
        closed.timeMs = length > 0 ? static_cast<i32>(static_cast<u32>(now) % length) : 0;
        for (const i32 finger : closedFingers_) {
            if (std::find(roots.begin(), roots.end(), finger) != roots.end())
                continue;
            roots.push_back(finger);
            primaryOf.push_back(static_cast<i32>(clips.size()));
            secondaryOf.push_back(-1);
        }
        withHands.assign(clips.begin(), clips.end());
        withHands.push_back(closed);
        clips = withHands;
    }

    M2Clocks clocks;
    const usize owners = roots.size();
    clocks.at.resize(owners);
    clocks.modelAt.resize(owners);
    clocks.bindPose.assign(owners, 1);
    for (usize k = 0; k < owners; ++k) {
        M2AnimTime& at = clocks.at[k];
        at.globalLoops = std::span<const u32>(globalLoops_);
        const ClipRef clip = primaryOf[k] >= 0 ? clips[static_cast<usize>(primaryOf[k])] : ClipRef{};
        at.sequence = resolve(clip.sequence, at.primaryFromParent);
        ensureKeys(at.sequence, at.primaryFromParent);
        at.timeMs = clip.timeMs;
        at.globalTimeMs = (req.globalTimeMs >= 0) ? req.globalTimeMs : clip.timeMs;
        // `sequence < 0` is the bind pose: no clip, so every track answers with
        // its animref default and every local transform is identity. That
        // reproduces the stored vertex positions exactly, because an `.m2`
        // stores them posed.
        const bool bindPose = clip.sequence < 0;
        clocks.bindPose[k] = bindPose ? 1 : 0;

        // The secondary: the sequence a switch left, weighed by
        // `smoothstep(remaining / blendTime)` off the primary's ramp, or a
        // one-shot overlay at 0.75 fading over its own duration.
        if (!bindPose && secondaryOf[k] >= 0) {
            const ClipRef& sec = clips[static_cast<usize>(secondaryOf[k])];
            if (sec.sequence >= 0) {
                at.secondarySequence = resolve(sec.sequence, at.secondaryFromParent);
                at.secondaryTimeMs = sec.timeMs;
                ensureKeys(at.secondarySequence, at.secondaryFromParent);
                f32 x = 1.0f - std::clamp(clip.weight, 0.0f, 1.0f);
                f32 w2Start = 1.0f;
                if (sec.overlay) {
                    const u32 duration = durationOf(at.secondarySequence, at.secondaryFromParent);
                    const f32 elapsed = sec.speed != 0.0f ? static_cast<f32>(sec.elapsedMs) / sec.speed
                                                          : static_cast<f32>(sec.elapsedMs);
                    x = duration > 0 ? std::clamp(1.0f - elapsed / static_cast<f32>(duration), 0.0f, 1.0f)
                                     : 0.0f;
                    w2Start = 0.75f;
                }
                // The same sequence at the same time is no blend at all.
                const bool same = at.secondarySequence == at.sequence &&
                                  at.secondaryFromParent == at.primaryFromParent &&
                                  at.secondaryTimeMs == at.timeMs;
                at.secondaryWeight = same ? 0.0f : (x * -2.0f + 3.0f) * (x * x) * w2Start;
            }
        }

        // The model's own tracks are indexed by its own sequences: under a clip
        // from the parent table 12.1 samples them at their defaults, and a
        // secondary clip from there is not blended in.
        M2AnimTime& modelAt = clocks.modelAt[k];
        modelAt = at;
        modelAt.defaultsOnly = at.primaryFromParent;
        if (at.secondaryFromParent)
            modelAt.secondaryWeight = 0.0f;
    }

    // `PropagateBoneSequences`: one forward pass; a bone owning no clip takes
    // its parent's, a parentless one bone 0's.
    clocks.ownerOf.assign(boneCount, 0);
    clocks.owns.assign(boneCount, 0);
    if (boneCount > 0)
        clocks.owns[0] = 1;
    for (usize k = 1; k < owners; ++k)
        clocks.owns[static_cast<usize>(roots[k])] = 1;
    for (usize i = 0; i < boneCount; ++i) {
        if (clocks.owns[i]) {
            clocks.ownerOf[i] = static_cast<u16>(
                std::find(roots.begin(), roots.end(), static_cast<i32>(i)) - roots.begin());
            continue;
        }
        const i16 parent = model_.bones[i].parentBoneId;
        clocks.ownerOf[i] =
            (parent >= 0 && static_cast<usize>(parent) < i) ? clocks.ownerOf[static_cast<usize>(parent)] : 0;
    }
    return clocks;
}

renderer::model::FrameState M2ModelAdapter::Evaluate(const PoseRequest& req) const {
    renderer::model::FrameState fs;
    const M2Clocks clocks = BuildClocks(req);

    EvaluateBones(clocks, req, fs);
    EvaluateTextureTransforms(clocks, fs);
    // Colours and texture weights run on bone 0's clock.
    EvaluateSurfaces(clocks.modelAt[0], clocks.at[0], clocks.bindPose[0] != 0, fs);
    // Positional, and it has to be: RenderModel::ApplyGeosetStates pairs
    // `geosetHidden[i]` with `gpuGeosets[i]`, and that vector is drained from a
    // map keyed by the ids GetMeshes handed out — which ascend in emission
    // order. So the i-th entry here is the i-th mesh GetMeshes emitted, not the
    // i-th submesh of the profile; the two differ whenever a submesh is skipped.
    if (!geosetHidden_.empty())
        fs.geosetHidden = geosetHidden_;
    // Lights are evaluated at the bind pose too, unlike surfaces: nothing about
    // an `.m2` stores them pre-posed, so there is no constant to fall back to.
    EvaluateLights(clocks, req.world, fs);
    EvaluateAttachments(clocks, req.world, fs);
    EvaluateRibbons(clocks, req.world, fs);
    EvaluateParticles(clocks, req.world, static_cast<u32>((std::max)(req.requestedLod, 0)), fs);
    return fs;
}

void M2ModelAdapter::EvaluateBones(const M2Clocks& clocks, const PoseRequest& req,
                                   renderer::model::FrameState& fs) const {
    using ::whiteout::m2::BoneFlag;
    const usize boneCount = std::max<usize>(model_.bones.size(), 1);
    fs.boneWorldMatrices.assign(boneCount, Matrix44f::identity());
    if (rootFastPath_)
        return;

    // `externallyDriven` + a `replace` override is the host saying "this bone's
    // model-space matrix is mine, do not sample it and do not compose the parent
    // chain into it". That is what a collections model needs: its thirteen-bone
    // rig is posed bone-for-bone from the character it rides, by key bone, and
    // the matrices arriving are already in the character's model space.
    //
    // A driven bone still acts as a parent for the bones below it, so an
    // undriven one in the middle of the chain (there is one) composes onto a
    // driven ancestor exactly as it would onto a sampled one.
    std::vector<const ::whiteout::flakes::NodeOverride*> driven;
    // A composing override is 12.1's procedural bone matrix: bone bit 0x80, and
    // 0x1000000 with it for the model-space kind (`SetBoneProceduralTransform`).
    std::vector<const ::whiteout::flakes::NodeOverride*> procedural;
    if (!req.overrides.empty()) {
        driven.assign(boneCount, nullptr);
        procedural.assign(boneCount, nullptr);
        for (const auto& o : req.overrides) {
            if (o.node < 0 || static_cast<usize>(o.node) >= boneCount)
                continue;
            (o.replace ? driven : procedural)[static_cast<usize>(o.node)] = &o;
        }
    }
    // The blend modificator's inheritance (`0x1418CA842`): a bone owning its
    // sequence (bone 0, the model's) or carrying the absolute bit keeps its own.
    std::vector<f32> weight(boneCount, 1.0f);


    // Built once per pose; false means the caller's world transform is
    // degenerate, and a bone with no camera basis to align to keeps the one the
    // parent chain gave it.
    Matrix44f viewBasis;
    Matrix44f viewBasisInv;
    const bool canBillboard = M2CameraBasis(req.world, req.view, viewBasis, viewBasisInv);
    // The eye in model space, for the bones that aim at it: the translation of
    // `(world * view)`'s inverse.
    const Matrix44f modelView = Matrix44f::inverse(req.world * req.view);
    const Vector3f eye{modelView.data[3][0], modelView.data[3][1], modelView.data[3][2]};

    // A clip from the SKPD parent's table samples the parent's bone of the same
    // index (`AnimateBoneST`: no name or key-bone remap); pivot and parent stay
    // the model's own.
    const ::whiteout::m2::ParentSkeleton* parentSkeleton =
        (model_.parentSkeleton && model_.parentSkeleton->loaded) ? &*model_.parentSkeleton
                                                                 : nullptr;
    const auto trackSource = [&](bool fromParent, usize i) -> const ::whiteout::m2::Bone* {
        if (!fromParent)
            return &model_.bones[i];
        return (parentSkeleton && i < parentSkeleton->bones.size()) ? &parentSkeleton->bones[i]
                                                                    : nullptr;
    };

    const GroundSnapInputs& gs = req.groundSnap;
    const bool snapped = groundSnap_ && gs.latched && *gs.latched && gs.offsets;
    // The LOD's bone tier (§4.5): the client stops at the first tiered bone in its
    // order and leaves those after it as they were. The viewer holds them on
    // their parent.
    const u32 tierMask =
        renderer::profiles::wow::M2BoneTierMask(model_, static_cast<u32>((std::max)(req.lod, 0)));

    for (usize i = 0; i < model_.bones.size(); ++i) {
        if (!driven.empty() && driven[i]) {
            fs.boneWorldMatrices[i] = driven[i]->m;
            continue;
        }
        const auto& b = model_.bones[i];
        // Its owner's clock (`PropagateBoneSequences`).
        const M2AnimTime& at = clocks.At(i);
        const bool bindPose = clocks.BindPose(i);
        const ::whiteout::m2::Bone* src = trackSource(at.primaryFromParent, i);
        // 12.1's `rec.flags | bone.flags`: the playing record's word and the
        // model's own 16-bit runtime copy.
        const ::whiteout::flakes::NodeOverride* proc =
            procedural.empty() ? nullptr : procedural[i];
        // The vegetation push (bone 0x200000) is no procedural matrix: it adds a
        // translation to the local transform and drops the parent.
        const ::whiteout::flakes::NodeOverride* push = nullptr;
        if (proc && proc->space == ::whiteout::flakes::NodeOverride::Space::Offset) {
            push = proc;
            proc = nullptr;
        }
        u32 flags =
            at.primaryFromParent ? ((src ? src->flags : 0u) | (b.flags & 0xFFFFu)) : b.flags;
        if (proc) {
            flags |= static_cast<u32>(BoneFlag::ProceduralTransform);
            if (proc->space == ::whiteout::flakes::NodeOverride::Space::Model)
                flags |= static_cast<u32>(BoneFlag::ProceduralModelSpace);
        }
        if (push)
            flags |= static_cast<u32>(BoneFlag::VegetationPush);
        if (i < req.nodeAbsoluteWeights.size() && req.nodeAbsoluteWeights[i])
            flags |= static_cast<u32>(BoneFlag::AbsoluteBlendWeight);
        if (clocks.owns[i])
            flags |= static_cast<u32>(BoneFlag::PrimarySequenceAttached);
        const i32 parent = b.parentBoneId;
        const f32 own = i < req.nodeWeights.size()          ? req.nodeWeights[i]
                        : i < blendModificators_.size() ? blendModificators_[i]
                                                        : 1.0f;
        const f32 inherited =
            (parent >= 0 && static_cast<usize>(parent) < i) ? weight[static_cast<usize>(parent)] : 1.0f;
        weight[i] = (flags & 0x802000u) ? own : inherited * own;
        // `parentIndex < boneIndex` is the client's own assertion, so one
        // forward pass suffices; a violation would read a matrix this pass has
        // not written, which the bounds test below turns into "no parent".
        const Matrix44f parentM =
            (parent >= 0 && static_cast<usize>(parent) < i)
                ? M2ParentFor(fs.boneWorldMatrices[static_cast<usize>(parent)], flags, b.pivot)
                : Matrix44f::identity();

        // Only a bone the file marks `Transformed` is sampled; one without it
        // inherits its parent, which is what an identity local transform
        // composes to anyway. `Kinematic` does not stop it: 12.1 replaces a
        // bone's animation only when that bit meets the runtime one a live
        // dynamic body sets (`0x400400`), and that bone arrives above as the
        // physics stage's claim. The kinematic anchors that carry the bit —
        // ten in `moargbrute_boss` — animate, and drive their bodies.
        // 12.1's static path (`0x1418CAAB7`): neither the animation bit nor a
        // procedural matrix, a claimed physics bone, no weight left, or a wind
        // model, which reads no keyframes at all.
        const bool culled = (b.flags & tierMask) != 0;
        const bool sampled = !bindPose && !boneWind_ && !culled && src && (flags & 0x280u) != 0 &&
                             (flags & 0x400400u) != 0x400400u && weight[i] > 0.0f;
        Matrix44f local = Matrix44f::identity();
        if (sampled) {
            // Each clip reads its own table's record; a secondary from a table
            // with no such bone is dropped.
            M2AnimTime boneAt = at;
            const ::whiteout::m2::Bone* src2 = trackSource(at.secondaryFromParent, i);
            if (!src2) {
                boneAt.secondaryWeight = 0.0f;
                src2 = src;
            }
            const Vector3f t =
                SampleM2Vec3(src->translation, src2->translation, boneAt, {0.0f, 0.0f, 0.0f});
            const Quaternion r = SampleM2Quat(src->rotation, src2->rotation, boneAt,
                                              Quaternion{0.0f, 0.0f, 0.0f, 1.0f});
            Vector3f s = SampleM2Vec3(src->scale, src2->scale, boneAt, {1.0f, 1.0f, 1.0f});
            Vector3f tw = t;
            Quaternion rw = r;
            // The deviation from rest, scaled by the bone's weight.
            if (weight[i] < 1.0f) {
                rw = M2Slerp(Quaternion{0.0f, 0.0f, 0.0f, 1.0f}, r, weight[i]);
                s = {1.0f + (s.x - 1.0f) * weight[i], 1.0f + (s.y - 1.0f) * weight[i],
                     1.0f + (s.z - 1.0f) * weight[i]};
                tw = {t.x * weight[i], t.y * weight[i], t.z * weight[i]};
            }
            // A local procedural matrix goes after the scale and rotation, its
            // translation joining the pivot sum: T(-pivot)·S·R·proc·T(pivot+t).
            local = (proc && proc->space == ::whiteout::flakes::NodeOverride::Space::Local)
                        ? Matrix44f::translation({-b.pivot.x, -b.pivot.y, -b.pivot.z}) *
                              Matrix44f::scaling(s) * Matrix44f::rotation(rw).transpose() *
                              proc->m *
                              Matrix44f::translation(
                                  {b.pivot.x + tw.x, b.pivot.y + tw.y, b.pivot.z + tw.z})
                        : M2BoneLocal(tw, rw, s, b.pivot);
        }
        Matrix44f world = sampled ? (local * parentM) : parentM;
        // A model-space procedural matrix rotates the posed bone about its
        // current pivot and loses its translation.
        if (sampled && proc && proc->space == ::whiteout::flakes::NodeOverride::Space::Model) {
            const Vector3f wp = whiteout::transform_point(b.pivot, world);
            world = world * proc->m;
            const Vector3f rebased = whiteout::transform_normal(b.pivot, world);
            world.data[3][0] = wp.x - rebased.x;
            world.data[3][1] = wp.y - rebased.y;
            world.data[3][2] = wp.z - rebased.z;
        }

        // `palette = local + offset` (§4.8), after wind and before billboards.
        if (push) {
            world = local;
            world.data[3][0] += push->m.data[3][0];
            world.data[3][1] += push->m.data[3][1];
            world.data[3][2] += push->m.data[3][2];
        }

        // Outside the sampled test on purpose, matching the client: four bones
        // in five that billboard are not `Transformed` at all, and they still
        // billboard — off an identity local transform. Applied here rather than
        // downstream so a billboarded bone carries its whole subtree with it,
        // which is what makes one flagged helper reorient a model's every
        // attached sprite.
        const M2Billboard bb = M2BillboardOf(flags);
        if (bb != M2Billboard::None && canBillboard)
            world = M2BillboardBone(world, local, bb, viewBasis, viewBasisInv, b.pivot, eye);

        // Ground snap, last (`0x1418CC09A`): the latched model-space offset
        // comes off the final entry, so the bone's children inherit it.
        if (snapped && (flags & static_cast<u32>(BoneFlag::GroundSnap)) &&
            i < req.groundSnap.offsets->size()) {
            const Vector3f& off = (*req.groundSnap.offsets)[i];
            world.data[3][0] -= off.x;
            world.data[3][1] -= off.y;
            world.data[3][2] -= off.z;
        }

        fs.boneWorldMatrices[i] = world;
    }

    // Ground snap's one trace (`sub_1418D72C0`), after the first frame's pose:
    // that frame renders unsnapped, as 12.1's does. Every bone is traced, a
    // flagged one at its animated pivot and the rest at their init palette
    // (the pivot itself); the offsets apply to flagged bones only, and every
    // one grows the pad.
    if (groundSnap_ && !clocks.BindPose(0) && gs.latched && !*gs.latched && gs.offsets && gs.ground &&
        *gs.ground) {
        const f32 scale = gs.worldScale > 0.0f ? gs.worldScale : 1.0f;
        const Matrix44f toModel = Matrix44f::inverse(req.world);
        gs.offsets->assign(model_.bones.size(), Vector3f{0.0f, 0.0f, 0.0f});
        for (usize i = 0; i < model_.bones.size(); ++i) {
            const auto& b = model_.bones[i];
            const bool flagged = (b.flags & static_cast<u32>(BoneFlag::GroundSnap)) != 0;
            const Vector3f p =
                flagged ? whiteout::transform_point(b.pivot, fs.boneWorldMatrices[i]) : b.pivot;
            const Vector3f wp = whiteout::transform_point(p, req.world) * (1.0f / scale);
            // From 3.5 yd above to 11.5 below; a miss with the ground above the
            // start retraces from the ground, so an effect buried deeper snaps up.
            f32 groundZ = 0.0f;
            if (!(*gs.ground)(wp, std::numeric_limits<f32>::max(), 11.5f, groundZ))
                continue;
            const Vector3f hit =
                whiteout::transform_point(Vector3f{wp.x, wp.y, groundZ} * scale, toModel);
            const Vector3f off{p.x - hit.x, p.y - hit.y, p.z - hit.z};
            (*gs.offsets)[i] = off;
            if (gs.pad)
                *gs.pad = std::max(std::abs(2.0f * off.z), *gs.pad);
        }
        *gs.latched = true;
    }

    // Bone wind: the pose above is what the CPU sees (picking, bounds), and the
    // palette the shader gets carries sway parameters in every non-root slot
    // the frame evaluates. Without the world's wind hook they stay static.
    if (boneWind_) {
        fs.paletteOverride = fs.boneWorldMatrices;
        const BoneWindInputs& w = req.wind;
        if (w.active && w.phase) {
            namespace ww = renderer::profiles::wow;
            ww::WowWindPhase phase;
            std::copy(w.phase, w.phase + 3, phase.p);
            const f32 increment =
                static_cast<f32>(w.dtMs) * w.speed / windParams_.period;
            for (const u32 bone : windBones_) {
                if (w.falloff > 0.0f)
                    phase.Advance(increment);
                fs.paletteOverride[bone] =
                    ww::WowWindPaletteEntry(w.scale, w.falloff, windParams_.multiplier, phase);
            }
            std::copy(phase.p, phase.p + 3, w.phase);
        }
    }

    // Place the `.phys` wireframes on their bones for the Collisions view. The palette is a
    // *skinning* matrix, so a shape's model-space placement is `T(pivot) * palette` — the same
    // conversion the physics stage does, and the reason a shape drawn straight from the palette
    // sits at the origin.
    //
    // These are one frame behind the solver: physics runs after `Evaluate` and its result
    // arrives here through the next frame's claim overrides. That is invisible in an overlay
    // and keeps the fill in one place.
    if (!physicsShapeBones_.empty()) {
        fs.collisionTransforms.resize(physicsShapeBones_.size());
        for (usize k = 0; k < physicsShapeBones_.size(); ++k) {
            const auto bone = static_cast<usize>(physicsShapeBones_[k]);
            if (bone >= fs.boneWorldMatrices.size()) {
                fs.collisionTransforms[k] = Matrix44f::identity();
                continue;
            }
            const Matrix44f& m = fs.boneWorldMatrices[bone];
            const Vector3f& p = model_.bones[bone].pivot;
            Matrix44f placed = m;
            placed.data[3][0] = p.x * m.data[0][0] + p.y * m.data[1][0] + p.z * m.data[2][0] +
                                m.data[3][0];
            placed.data[3][1] = p.x * m.data[0][1] + p.y * m.data[1][1] + p.z * m.data[2][1] +
                                m.data[3][1];
            placed.data[3][2] = p.x * m.data[0][2] + p.y * m.data[1][2] + p.z * m.data[2][2] +
                                m.data[3][2];
            // A `BOXS` keeps its orientation in its own frame rather than in its corners,
            // so that frame goes on the inside of the placement.
            fs.collisionTransforms[k] =
                k < physicsShapeLocals_.size() ? physicsShapeLocals_[k] * placed : placed;
        }
    }
}

std::vector<renderer::model::AttachmentConfig> M2ModelAdapter::GetAttachmentConfigs() {
    std::vector<renderer::model::AttachmentConfig> out;
    out.reserve(model_.attachments.size());
    for (const auto& att : model_.attachments) {
        renderer::model::AttachmentConfig cfg;
        cfg.attachmentId = static_cast<i32>(att.id);
        out.push_back(cfg);
    }
    return out;
}

void M2ModelAdapter::EvaluateAttachments(const M2Clocks& clocks, const Matrix44f& world,
                                         renderer::model::FrameState& fs) const {
    // `sub_1418C9750`: `T(position) · palette[bone] · world`. The `animate`
    // track shows or hides whatever hangs there.
    fs.attachmentStates.reserve(model_.attachments.size());
    for (usize i = 0; i < model_.attachments.size(); ++i) {
        const auto& att = model_.attachments[i];
        const M2AnimTime& at = clocks.ModelAt(att.boneId);
        Matrix44f bone = Matrix44f::identity();
        if (att.boneId < fs.boneWorldMatrices.size())
            bone = fs.boneWorldMatrices[att.boneId];
        const f32 visible = SampleM2U8(att.animate, at, 1) != 0 ? 1.0f : 0.0f;
        fs.attachmentStates.push_back(
            {static_cast<i32>(i), Matrix44f::translation(att.position) * bone * world, visible});
    }
}

void M2ModelAdapter::CreatePoseStages(renderer::animation::PoseStageList& out) const {
#if WDX_HAS_PHYSICS
    // Physics is last in the list by contract: solvers correct the animated
    // pose and physics consumes the corrected one (`pose_stage.h`). Nothing
    // else appends here yet, so "last" costs nothing to honour today and is
    // the ordering to keep when something does.
    if (auto stage = renderer::profiles::wow::CreateWowPhysicsStage(model_)) {
        out.push_back(std::move(stage));
    }
#endif
    // A PHYT-2 phantom is no rigid body: it needs no physics world at all.
    if (auto stage = renderer::profiles::wow::CreateWowVegetationStage(model_))
        out.push_back(std::move(stage));
}

void M2ModelAdapter::EvaluateTextureTransforms(const M2Clocks& clocks,
                                               renderer::model::FrameState& fs) const {
    fs.texAnimMatrices.reserve(model_.textureTransforms.size());
    // Global 0x800: transform i runs on the clock of bone `map[i]`; without it
    // every one runs on bone 0's (`0x1418CF420`).
    const bool byBone = hasFlag(model_.globalFlags.value,
                                ::whiteout::m2::GlobalFlag::TextureTransformsUsesBoneSequences);
    for (usize i = 0; i < model_.textureTransforms.size(); ++i) {
        const auto& tt = model_.textureTransforms[i];
        const usize clockBone = byBone && i < model_.textureTransformBoneMap.size()
                                    ? model_.textureTransformBoneMap[i]
                                    : 0;
        const M2AnimTime& at = clocks.ModelAt(clockBone);
        const bool bindPose = clocks.BindPose(clockBone);
        Vector3f t{0.0f, 0.0f, 0.0f};
        Quaternion r{0.0f, 0.0f, 0.0f, 1.0f};
        Vector3f s{1.0f, 1.0f, 1.0f};
        if (!bindPose) {
            t = SampleM2Vec3(tt.translation, at, t);
            r = SampleM2Quat(tt.rotation, at, r);
            s = SampleM2Vec3(tt.scaling, at, s);
        }

        // CM2Model::AnimateTextureTransformMT composes, in order, a rotation
        // about (0.5, 0.5), a scale about the same pivot, and a translation —
        // all three *pre*-multiplied, which flattens to
        //
        //     uv' = ((uv + t - 0.5) · S · R) + 0.5
        //
        // the same shape WC3's texture animation takes, which is why the two
        // share FrameState::TexAnimMatrix. Only rows 0 and 1 matter: the
        // shader feeds (u, v, 0, 1) and reads .xy back, so the third column and
        // row can never reach the output.
        const Matrix44f rot = Matrix44f::rotation(r).transpose();
        const f32 a = s.x * rot.data[0][0];
        const f32 bb = s.y * rot.data[1][0];
        const f32 d = s.x * rot.data[0][1];
        const f32 e = s.y * rot.data[1][1];
        const f32 px = t.x - 0.5f;
        const f32 py = t.y - 0.5f;

        renderer::model::FrameState::TexAnimMatrix m{};
        m.textureAnimId = static_cast<i32>(i);
        m.row0[0] = a;
        m.row0[1] = bb;
        m.row0[2] = 0.0f;
        m.row0[3] = a * px + bb * py + 0.5f;
        m.row1[0] = d;
        m.row1[1] = e;
        m.row1[2] = 0.0f;
        m.row1[3] = d * px + e * py + 0.5f;
        fs.texAnimMatrices.push_back(m);
    }
}

void M2ModelAdapter::EvaluateSurfaces(const M2AnimTime& at, const M2AnimTime& boneAt,
                                      bool bindPose, renderer::model::FrameState& fs) const {
    // Nothing at the bind pose: an empty channel is what makes the draw path
    // read M2SurfaceTable's own constants, and those *are* each track's first
    // key. Filling this with animref defaults instead would quietly override
    // them with 1.0.
    if (bindPose)
        return;
    i32 surfaceBase = 0;
    for (const auto* skin : renderer::profiles::wow::M2LodSkins(model_, profileIndex_)) {
        EvaluateSkinSurfaces(*skin, surfaceBase, at, boneAt, fs);
        surfaceBase += static_cast<i32>(skin->batches.size());
    }
}

void M2ModelAdapter::EvaluateSkinSurfaces(const ::whiteout::m2::SkinProfile& skin, i32 surfaceBase,
                                          const M2AnimTime& at, const M2AnimTime& boneAt,
                                          renderer::model::FrameState& fs) const {
    fs.surfaceStates.reserve(fs.surfaceStates.size() + skin.batches.size());

    // `surface` is the batch's index in this profile, which is exactly what
    // BuildM2SurfaceTable numbers its entries by. The two walk the same array in
    // the same order; that is the whole of the contract between them.
    for (usize i = 0; i < skin.batches.size(); ++i) {
        const auto& batch = skin.batches[i];
        renderer::model::FrameState::SurfaceState st;
        st.surface = surfaceBase + static_cast<i32>(i);

        const u32 units = std::clamp<u32>(batch.textureCount, 1u, 4u);
        for (u32 u = 0; u < units; ++u) {
            const u64 ci = static_cast<u64>(batch.textureWeightComboIndex) + u;
            if (ci >= model_.textureWeightCombos.size())
                continue;
            const u32 w = model_.textureWeightCombos[ci];
            if (w >= model_.textureWeights.size())
                continue;
            // Under a clip from the SKPD parent the weights come from the
            // model's PADC tracks, which are indexed by the parent's sequences.
            if (boneAt.primaryFromParent) {
                if (w < model_.parentTextureWeights.size())
                    st.unitWeights[u] =
                        SampleM2Fixed16(model_.parentTextureWeights[w].weight, boneAt, 1.0f);
                continue;
            }
            st.unitWeights[u] = SampleM2Fixed16(model_.textureWeights[w].weight, at, 1.0f);
        }

        // Whole-element alpha takes unit 0's weight whatever the texture count;
        // the rest reach the shader as the per-unit float4. Batch flag 0x40
        // drops the weight from the product entirely.
        st.alpha = (batch.flags & 0x40u) ? 1.0f : st.unitWeights[0];
        if (batch.colorIndex >= 0 && static_cast<usize>(batch.colorIndex) < model_.colors.size()) {
            const auto& c = model_.colors[static_cast<usize>(batch.colorIndex)];
            st.color = SampleM2Vec3(c.color, at, {1.0f, 1.0f, 1.0f});
            st.alpha *= SampleM2Fixed16(c.alpha, at, 1.0f);
        }
        st.alpha = std::clamp(st.alpha, 0.0f, 1.0f);
        fs.surfaceStates.push_back(st);
    }
}

void M2ModelAdapter::EvaluateLights(const M2Clocks& clocks, const Matrix44f& world,
                                    renderer::model::FrameState& fs) const {
    using LightKind = renderer::model::FrameState::LightKind;
    if (model_.lights.empty())
        return;
    fs.lights.reserve(model_.lights.size());
    // 12.1's flicker phase is the model's address / 2³²: per instance, and as
    // arbitrary as this one.
    const f32 phase = static_cast<f32>(static_cast<u32>(reinterpret_cast<uintptr_t>(this))) *
                      2.3283064e-10f;

    for (usize li = 0; li < model_.lights.size(); ++li) {
        const auto& L = model_.lights[li];
        const M2AnimTime& at = clocks.ModelAt(L.boneId >= 0 ? static_cast<usize>(L.boneId) : 0);
        renderer::model::FrameState::LightState st;
        // Type 1 is the positional one, in the file and at runtime alike:
        // CM2Model::AnimateST calls SetPosition on `type == 1` and SetDirection
        // otherwise, and CM2Lighting::AddLight routes on the same value.
        st.kind = (L.type == 1) ? LightKind::Omni : LightKind::Directional;

        Matrix44f bone = Matrix44f::identity();
        if (L.boneId >= 0 && static_cast<usize>(L.boneId) < fs.boneWorldMatrices.size())
            bone = fs.boneWorldMatrices[static_cast<usize>(L.boneId)];
        const Matrix44f toWorld = bone * world;

        st.worldPos = whiteout::transform_point(L.position, toWorld);
        // A directional light aims along its bone's *negative* Z. AnimateST
        // negates the bone matrix's third row and rotates it out to world; the
        // result is the direction the light travels, which is the sign
        // CM2Lighting keeps and GLDevice::SetLight flips on the way to
        // GL_POSITION.
        const Vector3f boneZ{toWorld.data[2][0], toWorld.data[2][1], toWorld.data[2][2]};
        st.worldDir = {-boneZ.x, -boneZ.y, -boneZ.z};

        // `colour × intensity`, the product CM2Model::AnimateMT forms before
        // handing either to CM2Light. Both default to zero, so a light whose
        // intensity track is absent contributes nothing — the client's own
        // behaviour, not a fallback.
        const f32 ambI = SampleM2Float(L.ambientIntensity, at, 0.0f);
        const f32 diffI = SampleM2Float(L.diffuseIntensity, at, 0.0f);
        const Vector3f ambC = SampleM2Vec3(L.ambientColor, at, {0.0f, 0.0f, 0.0f});
        const Vector3f diffC = SampleM2Vec3(L.diffuseColor, at, {0.0f, 0.0f, 0.0f});

        st.ambientColor = ambC;
        st.ambIntensity = ambI;
        st.diffuse = {diffC.x * diffI, diffC.y * diffI, diffC.z * diffI};
        st.dirIntensity = diffI;
        // The light's TEXL entry flickers the diffuse, which both the light
        // buffer and the clusters then take; the frame clock stands in for
        // `FrameTime_GetCurTimeMs`.
        if (li < model_.texturedLightEntries.size()) {
            const auto& t = model_.texturedLightEntries[li];
            const renderer::profiles::wow::WowLightFlicker flicker{
                static_cast<u16>(static_cast<u32>(t.unknown2) & 0xFFFFu), t.unknown0, t.unknown1};
            st.diffuse = renderer::profiles::wow::WowFlickerLight(
                st.diffuse, flicker, static_cast<u32>(at.globalTimeMs), phase);
        }

        // 12.1 reads this pair only for a point light, and only from a model
        // that sets LightAttenuationTracks; any other point light gets the
        // client's constants. An end before the start is pushed a unit past
        // it. Model units, as every product's LightState carries them: the
        // consumer scales them (CollectWowPointLights).
        if (st.kind == LightKind::Omni) {
            if (hasFlag(model_.globalFlags.value,
                        ::whiteout::m2::GlobalFlag::LightAttenuationTracks)) {
                st.attenStart = SampleM2Float(L.attenuationStart, at, 0.0f);
                st.attenEnd = SampleM2Float(L.attenuationEnd, at, 0.0f);
                if (st.attenEnd < st.attenStart)
                    st.attenEnd = st.attenStart + 1.0f;
            } else {
                st.attenStart = 1.6666f;
                st.attenEnd = 5.2666602f;
            }
        }

        st.enabled = SampleM2U8(L.visibility, at, 1) != 0;
        fs.lights.push_back(st);
    }
}

std::vector<renderer::effects::RibbonEmitterConfig> M2ModelAdapter::GetRibbonConfigs() {
    std::vector<renderer::effects::RibbonEmitterConfig> out;
    out.reserve(model_.ribbonEmitters.size());

    for (const auto& r : model_.ribbonEmitters) {
        renderer::effects::RibbonEmitterConfig cfg;
        // `textureIndices` indexes the model's texture array directly, which is
        // the same space GetTextures numbers its output in. Only the FIRST is
        // drawn, and the rest are deliberately dropped.
        //
        // 6.0.1's loader disagrees: CM2Model::InitializeLoaded sizes the
        // emitter's CRibbonMat / CTexture / replaces arrays to
        // `textureIndices.count` (`lea r14,[rec+0x14]`, then SetCount([r14]) on
        // all three) and Render @0x100e7e1d0 loops that count, rebinding
        // texture and blend over the same strip. It pairs layer i with
        // `materialIndices[i]` unbounded — every shipped ribbon has exactly one
        // material index, and the u16 it reads past the end is a literal 0 on
        // all 5926 such layers in the corpus, so it lands on material 0.
        //
        // Drawing those extra passes is wrong on the content we have, and the
        // textures say why: across this model every layer-0 texture's alpha
        // reaches 0 (a shaped mask) while every layer-1/2 texture has a high
        // alpha FLOOR — 118, 128, 50, 30, 40 — and two are 8x8/32x32 tiles that
        // are opaque everywhere. Those are combiner inputs, not coverage masks;
        // alpha-compositing them over the strip buries the base under a solid
        // band. 6.0.1 is Warlords and this content is Legion+, the same version
        // gap that made the record's zSource look live, so the pass loop is
        // recorded here rather than acted on.
        renderer::effects::RibbonLayer layer;
        layer.textureId = r.textureIndices.empty() ? -1 : static_cast<i32>(r.textureIndices[0]);
        layer.filterMode = ::whiteout::flakes::FILTER_BLEND;
        layer.unshaded = true;
        layer.unfogged = true;
        if (!r.materialIndices.empty() && r.materialIndices[0] < model_.materials.size()) {
            const auto& mat = model_.materials[r.materialIndices[0]];
            layer.filterMode = M2BlendToFilterMode(mat.blendingMode);
            // 12.1 draws a ribbon through `gpuribbon`, which neither lights nor
            // fogs whatever the material says (M2_FLAGS_RE.md §5.1f). Two-sided
            // still comes from it: 178 of the corpus's ribbon materials are not.
            layer.twoSided = (mat.flags & renderer::profiles::wow::kM2TwoSided) != 0;
        }
        cfg.layers.push_back(layer);

        cfg.textureId = layer.textureId;
        cfg.filterMode = layer.filterMode;
        cfg.rows = (r.textureRows > 0) ? r.textureRows : 1;
        cfg.cols = (r.textureCols > 0) ? r.textureCols : 1;
        cfg.emission = r.edgesPerSecond;
        cfg.life = r.edgeLifetime;
        // 12.1 lifts an edge by 1.5 g t^2 (CRibbonEmitter_Update, 0x1419B5D70).
        cfg.gravity = r.gravity * 1.5f;
        cfg.priorityPlane = r.priorityPlane;
        cfg.unshaded = layer.unshaded;
        cfg.twoSided = layer.twoSided;
        out.push_back(cfg);
    }
    return out;
}

void M2ModelAdapter::EvaluateRibbons(const M2Clocks& clocks, const Matrix44f& world,
                                     renderer::model::FrameState& fs) const {
    if (model_.ribbonEmitters.empty())
        return;
    fs.ribbonStates.reserve(model_.ribbonEmitters.size());

    // Same factor the particle path reads, for the same reason: the record's
    // heights are model units (0.04..6.9 across the corpus, mean 0.6) while the
    // edges this feeds live in renderer units. Unscaled they draw a sub-pixel
    // sliver — WC3's own authored half-widths are ~20, which is what 0.22 model
    // units becomes at the wow profile's 100.
    const f32 unitScale = std::sqrt(world.data[0][0] * world.data[0][0] +
                                    world.data[0][1] * world.data[0][1] +
                                    world.data[0][2] * world.data[0][2]);

    for (usize i = 0; i < model_.ribbonEmitters.size(); ++i) {
        const auto& r = model_.ribbonEmitters[i];
        const M2AnimTime& at = clocks.ModelAt(r.boneId);
        renderer::model::FrameState::RibbonFrameState st;
        st.emitterId = static_cast<i32>(i);

        Matrix44f bone = Matrix44f::identity();
        if (r.boneId < model_.bones.size() && r.boneId < fs.boneWorldMatrices.size())
            bone = fs.boneWorldMatrices[static_cast<usize>(r.boneId)];
        // The emitter's frame IS the bone's, translated by the record's own
        // offset. RibbonEmitter::SetState reads position from the translation,
        // forward from row 2 and vertical from row 1 — the same decomposition
        // CRibbonEmitter::SetPos does on the orientation it is handed.
        Matrix44f local = Matrix44f::identity();
        local.data[3][0] = r.position.x;
        local.data[3][1] = r.position.y;
        local.data[3][2] = r.position.z;
        st.transform = local * bone * world;

        st.above = SampleM2Float(r.heightAbove, at, 0.0f);
        st.below = SampleM2Float(r.heightBelow, at, 0.0f);
        st.color = SampleM2Vec3(r.colorTrack, at, {1.0f, 1.0f, 1.0f});
        st.alpha = SampleM2Fixed16(r.alphaTrack, at, 1.0f);
        st.visibility = SampleM2U8(r.visibility, at, 1) != 0 ? 1.0f : 0.0f;
        // CM2Model::AnimateST feeds this straight to CRibbonEmitter::SetTexSlot
        // every frame. No corpus ribbon is anything but 1x1 with slot 0, so
        // this is correctness rather than a visible change.
        st.slot = static_cast<i32>(SampleM2U16(r.texSlot, at, 0));
        st.unitScale = (unitScale > 0.0f) ? unitScale : 1.0f;

        // The record's index is into textureTransformCombos, not into
        // textureTransforms: over the corpus's 5293 ribbons every non-zero
        // index is in range for the combos array and 278 are not for the direct
        // one. Both misses below are silent by design — 1353 of those indices
        // resolve to the combos array's 0xFFFF "no transform" sentinel, which
        // leaves the identity the state already holds. 213 name a real one.
        //
        // 12.1 reads the index only from a model that sets RibbonTextureTransforms
        // (`0x1418D0720`, which the IDB misnames CM2Model_AnimateParticles); without it the index is
        // 0 on every corpus ribbon, and 0 would name a real combo.
        if (hasFlag(model_.globalFlags.value, ::whiteout::m2::GlobalFlag::RibbonTextureTransforms) &&
            static_cast<u8>(r.textureTransformIndex) < model_.textureTransformCombos.size()) {
            const u16 combo = model_.textureTransformCombos[static_cast<u8>(r.textureTransformIndex)];
            if (combo < fs.texAnimMatrices.size()) {
                const auto& m = fs.texAnimMatrices[combo];
                std::copy(std::begin(m.row0), std::end(m.row0), std::begin(st.texAnimRow0));
                std::copy(std::begin(m.row1), std::end(m.row1), std::begin(st.texAnimRow1));
            }
        }
        fs.ribbonStates.push_back(st);
    }
}

namespace {

using ::whiteout::m2::ParticleFlag;

bool HasParticleFlag(ParticleFlag flags, ParticleFlag bit) {
    return (static_cast<u32>(flags) & static_cast<u32>(bit)) != 0;
}

// An M2 string array counts its terminator, so every name the parser hands back
// ends in a NUL that std::string keeps as a character. Left in, it reaches the
// content provider as part of the path and nothing ever resolves.
std::string TrimTrailingNuls(std::string s) {
    while (!s.empty() && s.back() == '\0')
        s.pop_back();
    return s;
}

// The `.m2` emitter @p index spawns instead of quads, empty when it spawns
// quads. A pre-Legion record names it inline; a chunked one leaves the name
// empty and puts a fileDataID in GPID, one entry per emitter — the same
// substitution TXID makes for texture names, spelled the same way
// (`ContentRef::Describe`). No record in the corpus uses the inline form.
//
// One function because two callers have to agree exactly: the config decides
// which emitter class gets built, and the frame state decides which id space
// its animated values are sent to.
std::string GeometryModelKey(const ::whiteout::m2::Model& model, usize index) {
    if (index >= model.particleEmitters.size())
        return {};
    std::string name = TrimTrailingNuls(model.particleEmitters[index].particleModelFilename);
    if (!name.empty())
        return name;
    if (index < model.geometryParticleModelIds.size() &&
        model.geometryParticleModelIds[index] != 0) {
        return "#" + std::to_string(model.geometryParticleModelIds[index]);
    }
    return {};
}

// The same lookup for RPID — the `.m2` whose emitters trail every particle of
// this one. Same two forms as GeometryModelKey and the same trailing-NUL trap:
// both strings come out of the file with their terminator inside the field.
std::string RecursionModelKey(const ::whiteout::m2::Model& model, usize index) {
    if (index >= model.particleEmitters.size())
        return {};
    std::string name = TrimTrailingNuls(model.particleEmitters[index].childEmittersModelFilename);
    if (!name.empty())
        return name;
    if (index < model.recursiveParticleModelIds.size() &&
        model.recursiveParticleModelIds[index] != 0) {
        return "#" + std::to_string(model.recursiveParticleModelIds[index]);
    }
    return {};
}

// A particle track's 16-bit fields are the client's `fixed16`: raw * 1/32767,
// so a full-scale key is 0x7FFF and not 0xFFFF. WhiteoutLib types them
// `unorm16`, whose float conversion divides by 65535 — half of what the client
// reads (`InterpolateAllTracks` @0x1016a1b70 multiplies by 0.000030518509).
// Taking `.value` and rescaling here is what keeps a track that ends at 1.0
// from ending at 0.5.
constexpr f32 kFixed16 = 1.0f / 32767.0f;

template <class U>
inline f32 Fixed16(U v) {
    return static_cast<f32>(v.value) * kFixed16;
}

// Copy one M2 particle lifetime track. Times are fixed16 over [0,1] and the
// last one is asserted to be 1.0 by the client, so they need no rescaling.
template <class Track, class Out, class Conv>
void CopyParticleTrack(const Track& track, std::vector<f32>& times, Out& values, Conv conv) {
    const usize n = track.values.size();
    times.reserve(n);
    values.reserve(n);
    for (usize i = 0; i < n; ++i) {
        times.push_back(i < track.timestamps.size() ? Fixed16(track.timestamps[i])
                                                    : (n > 1 ? static_cast<f32>(i) / (n - 1) : 0.0f));
        values.push_back(conv(track.values[i]));
    }
}

} // namespace

std::vector<renderer::M2ParticleEmitterConfig> M2ModelAdapter::GetM2ParticleConfigs() {
    std::vector<renderer::M2ParticleEmitterConfig> out;
    out.reserve(model_.particleEmitters.size());

    for (usize ei = 0; ei < model_.particleEmitters.size(); ++ei) {
        const auto& p = model_.particleEmitters[ei];
        renderer::M2ParticleEmitterConfig cfg;
        const auto has = [&p](ParticleFlag bit) { return HasParticleFlag(p.flags, bit); };

        // A plain emitter indexes the model's texture array with the whole
        // 16-bit field (`InitializeLoaded` @0x100f57c29 loads it and indexes
        // CM2Shared's handle array directly). A MultiTexture one packs three
        // 5-bit indices into the same field and binds all three
        // (@0x100f57aa8, three `SetTexture` calls at slots 0, 1 and 2).
        if (has(ParticleFlag::MultiTexture)) {
            cfg.textureId = static_cast<i32>(p.textureId & 0x1Fu);
            cfg.textureId2 = static_cast<i32>((p.textureId >> 5) & 0x1Fu);
            cfg.textureId3 = static_cast<i32>((p.textureId >> 10) & 0x1Fu);
        } else {
            cfg.textureId = static_cast<i32>(p.textureId);
        }
        cfg.filterMode = static_cast<i32>(p.blendingType);
        cfg.rows = (p.rows > 0) ? p.rows : 1;
        cfg.cols = (p.columns > 0) ? p.columns : 1;
        // Both lighting bits of CParticleMat are INVERSIONS of a record flag,
        // and both are built in one place (`InitializeLoaded` @0x100f57a39 for
        // the fog bit, @0x100f57a6b for the lighting one). A multi-texture or
        // refraction emitter has the lighting bit masked off outright — those
        // two branches do `and cl, 6` and never OR it back.
        const bool multiTex = has(ParticleFlag::MultiTexture);
        cfg.refraction = has(ParticleFlag::Refraction) && !multiTex;
        cfg.unshaded = has(ParticleFlag::Unlit) || multiTex || cfg.refraction;
        cfg.unfogged = has(ParticleFlag::Unfogged);

        // CParticleMat bits 4 and 3, and only a MultiTexture emitter reaches
        // the branch that ORs them in (@0x100f57a89 / @0x100f57a98). All four
        // combinations ship, so neither implies the other.
        cfg.multiTexture = multiTex;
        cfg.multiTexUse3Colors = multiTex && has(ParticleFlag::MultitexUse3Colors);
        cfg.multiTexModx4 = multiTex && has(ParticleFlag::MultitexUseModx4);

        // The two extra texture layers. Both fixed-point forms are the
        // client's, not the container's: the scale byte is UNSIGNED 3.5
        // (`(b>>5) + (b&0x1F)/32`, i.e. b/32), and each scroll word is
        // SIGN-MAGNITUDE — bit 15 picks ±1 and the remaining 15 bits are 6.9
        // fixed point. Reading either through the generic `to_float()` would
        // turn a negative scroll rate into a large positive one.
        auto scrollValue = [](u16 raw) {
            const f32 mag = static_cast<f32>(raw & 0x7FFFu) * (1.0f / 512.0f);
            return (raw & 0x8000u) ? -mag : mag;
        };
        for (usize layer = 0; layer < 2; ++layer) {
            cfg.multiTexScale[layer] =
                static_cast<f32>(static_cast<u8>(p.multiTexScale[layer].raw)) * (1.0f / 32.0f);
            cfg.multiTexScrollMid[layer] = {scrollValue(p.multiTexScrollMid[layer][0].raw),
                                            scrollValue(p.multiTexScrollMid[layer][1].raw)};
            cfg.multiTexScrollRange[layer] = {scrollValue(p.multiTexScrollRange[layer][0].raw),
                                              scrollValue(p.multiTexScrollRange[layer][1].raw)};
        }

        cfg.generator = static_cast<renderer::M2ParticleEmitterConfig::Generator>(
            static_cast<u8>(p.emitterType));
        cfg.boneId = static_cast<i32>(p.boneId);
        cfg.position = p.position;

        cfg.lifespanVariation = p.lifespanVariation;
        cfg.emissionRateVariation = p.emissionRateVariation;
        cfg.tailLength = p.tailLength;

        // HeadStyle / TailStyle. A record with neither draws nothing, which is
        // faithful — SetParticleStyle leaves both quad flags clear.
        cfg.hasHead = has(ParticleFlag::HeadStyle);
        cfg.hasTail = has(ParticleFlag::TailStyle);
        if (!cfg.hasHead && !cfg.hasTail)
            cfg.hasHead = true;

        // Despite the name, file 0x10 is what makes a particle RIDE its
        // emitter. It maps to runtime 0x200 (`InitializeLoaded` @0x100f553d0:
        // set on 0x10, explicitly cleared otherwise), and 0x200 is the bit
        // `CreateParticle` @0x1016a0640 tests to decide whether to bake the
        // spawn into world space — it bakes when the bit is CLEAR. So set means
        // "stay local, transform at draw", which is exactly modelSpace here,
        // and clear means the particle is stamped into the world at birth and
        // trails behind a moving emitter.
        cfg.modelSpace = has(ParticleFlag::WorldSpace);
        cfg.sortZ = has(ParticleFlag::SortParticles);
        cfg.xyQuad = has(ParticleFlag::XYQuad);
        cfg.squirt = has(ParticleFlag::Squirt);
        cfg.hemisphereUp = has(ParticleFlag::HemisphereUpDirection);
        cfg.boneSegments = has(ParticleFlag::BoneGeneratorBone);
        cfg.followPosition = has(ParticleFlag::FollowPosition);
        cfg.randomEmissionSpacing = has(ParticleFlag::InheritPosition);
        cfg.inheritVelocity = has(ParticleFlag::InheritVelocity);
        cfg.lodIgnoreDistance = has(ParticleFlag::LodIgnoreDistance);
        // A sphere with the record's 0x80, in retail (`CM2Model_InitializeLoaded`
        // 0x1418B9272 sets runtime 0x1000, which `MoveParticle` 0x141962F60
        // tests) and in 6.0.1 alike (0x100F5789E). The sign bit is DynamicWind
        // and nothing else; reading it here was a misreading of 6.0.1.
        cfg.implosionFilter =
            cfg.generator == renderer::M2ParticleEmitterConfig::Generator::Sphere &&
            has(ParticleFlag::ImplosionFilter);
        cfg.inheritVelocityScale = p.inheritVelocityScale;

        // Appearance. The file→runtime flag map is the loader's own
        // (`InitializeLoaded` @0x100f553d0); the runtime bit numbers differ from
        // the file ones, which is why these are read by file bit here and
        // carried as named booleans rather than as a flag word.
        cfg.velocityOrient = has(ParticleFlag::VelocityOrient);
        cfg.inheritBoneScale = has(ParticleFlag::InheritBoneScale);
        cfg.negateSpinRandom = has(ParticleFlag::NegateSpinRandom);
        cfg.clampTailToAge = has(ParticleFlag::ClampTailToAge);
        cfg.chooseRandomTexture = has(ParticleFlag::ChooseRandomTexture);
        cfg.unscaledSizeVariation = has(ParticleFlag::UnscaledSizeVariation);
        cfg.randFlipbookStart = has(ParticleFlag::RandFlipbookStart);
        cfg.offsetHeadBySpin = has(ParticleFlag::OffsetHeadBySpin);
        // Render bit 3 (`CM2Model_InitializeLoaded` 0x1418B9473); the soft
        // permutation also skips an emitter with both runtime 0x4000|0x40000.
        cfg.softEdge = hasFlag(model_.globalFlags.value, ::whiteout::m2::GlobalFlag::SoftParticles);
        cfg.softExempt = has(ParticleFlag::XYQuad) && has(ParticleFlag::ProjectParticle);

        cfg.baseSpin = p.baseSpin;
        cfg.baseSpinVariation = p.baseSpinVariation;
        cfg.spinSpeed = p.spinSpeed;
        cfg.spinSpeedVariation = p.spinSpeedVariation;
        cfg.twinkleSpeed = p.twinkleSpeed;
        cfg.twinklePercent = p.twinklePercent;
        cfg.twinkleScale = p.twinkleScale;

        cfg.drag = p.drag;
        // The static wind vector applies only when DynamicWind is clear.
        if (!has(ParticleFlag::DynamicWind))
            cfg.windVector = p.windVector;
        cfg.followSpeed1 = p.followSpeed1;
        cfg.followScale1 = p.followScale1;
        cfg.followSpeed2 = p.followSpeed2;
        cfg.followScale2 = p.followScale2;
        cfg.splinePoints = p.splinePoints;
        cfg.priorityPlane = p.textureTilerotation;

        cfg.geometryModelPath = GeometryModelKey(model_, ei);
        cfg.recursionModelPath = RecursionModelKey(model_, ei);
        cfg.tumbleMin = p.tumble.minimum;
        cfg.tumbleMax = p.tumble.maximum;

        // Sampled through the same sampler the animated path uses, at the start
        // of sequence 0. Only a trail emitter reads these: it belongs to a model
        // nothing animates, so the tracks are never walked for it.
        {
            const M2AnimTime at0{};
            cfg.initial.emissionRate = (std::max)(SampleM2Float(p.emissionRate, at0, 0.0f), 0.0f);
            cfg.initial.speed = SampleM2Float(p.emissionSpeed, at0, 0.0f);
            cfg.initial.variation = SampleM2Float(p.speedVariation, at0, 0.0f);
            cfg.initial.coneAngle = SampleM2Float(p.verticalRange, at0, 0.0f);
            cfg.initial.horizontalRange = SampleM2Float(p.horizontalRange, at0, 0.0f);
            cfg.initial.width = SampleM2Float(p.emissionAreaWidth, at0, 0.0f);
            cfg.initial.length = SampleM2Float(p.emissionAreaLength, at0, 0.0f);
            cfg.initial.zSource =
                p.extension ? p.extension->zSource : SampleM2Float(p.zSource, at0, 0.0f);
            cfg.initial.lifeSpan = (std::max)(SampleM2Float(p.lifespan, at0, 0.0f), 0.0f);
            cfg.initial.gravityVector = SampleM2ParticleGravity(
                p.gravity, at0,
                HasParticleFlag(p.flags, ParticleFlag::CompressedGravity));
        }

        CopyParticleTrack(p.colorTrack, cfg.colorTimes, cfg.colorValues, [](const Vector3f& v) {
            // Record colours are 0..255 display-referred.
            return Vector3f{v.x / 255.0f, v.y / 255.0f, v.z / 255.0f};
        });
        // The skin's recolour, if this emitter asked for one. Values only: the
        // key TIMES stay the model's, because the client keeps sampling the
        // model's own track and swaps nothing but the array the two bracketing
        // keys are read from (`InterpolateColorTrack` @0x10169fd80). Alpha is
        // untouched for the same reason — the replacement is RGB.
        //
        // Exactly three keys or nothing, which is the client's own rule: its
        // replacement array is three entries indexed by the track's key
        // indices, and it fatals on any other count
        // (`ReplaceParticleColor` @0x100f5a940, M2Model.cpp:3143). Six shipped
        // emitters break it — all in `spells/fotf_wings_slow.m2`, with four
        // keys — and retail reads past the array for them. Skipping is the one
        // deliberate divergence.
        if (const i32 slot =
                hasParticleColors_
                    ? renderer::M2ParticleColorOverride::SlotOf(p.particleColorIndex)
                    : -1;
            slot >= 0 && cfg.colorValues.size() == renderer::M2ParticleColorOverride::kKeys) {
            for (u32 k = 0; k < renderer::M2ParticleColorOverride::kKeys; ++k)
                cfg.colorValues[k] = particleColors_.key[slot][k];
        }
        CopyParticleTrack(p.alphaTrack, cfg.alphaTimes, cfg.alphaValues,
                          [](auto v) { return Fixed16(v); });
        // The EXP2 record (retail `M2InitExtendedParticleArray` 0x1418E2790;
        // an EXPT one carries no cutoff): the cutoff reaches every vertex, and
        // colorMult the multi-texture shader alone (`SetupMaterial`).
        if (p.extension) {
            cfg.colorMult = p.extension->colorMult;
            CopyParticleTrack(p.extension->alphaCutoff, cfg.alphaCutoffTimes, cfg.alphaCutoffValues,
                              [](auto v) { return Fixed16(v); });
        }
        CopyParticleTrack(p.scaleTrack, cfg.scaleTimes, cfg.scaleValues,
                          [](const Vector2f& v) { return v; });
        cfg.scaleVariation = p.scaleVary;
        // Despite their `unorm16` type and their name, the two cell tracks hold
        // raw sprite-sheet cell indices — the client reads them as plain u16 and
        // masks them into the sheet. Normalising them would make every cell 0.
        CopyParticleTrack(p.headUVScroll, cfg.headCellTimes, cfg.headCellValues,
                          [](auto v) { return static_cast<f32>(v.value); });
        CopyParticleTrack(p.tailUVScroll, cfg.tailCellTimes, cfg.tailCellValues,
                          [](auto v) { return static_cast<f32>(v.value); });

        out.push_back(std::move(cfg));
    }
    return out;
}

// The bone-emitter table, per model rather than per emitter — exactly as
// `CBoneGeneratorBase::CreateBoneEmitterTable` @0x10169d1a0 builds it.
//
// Membership is "every bone the rendered geometry actually uses, minus the ones
// flagged 0x800". The client walks the skin's submeshes and maps their bone
// ranges through the bone-combo table rather than taking every bone in the
// model, which is what keeps attachment and helper bones out of the spray.
void M2ModelAdapter::BuildBoneSpawnSources() {
    // `sub_141970E40`: every bone the sections of the skin's BATCHES reference,
    // less the 0x800 ones, in bone order, into a 512-bit set.
    boneSpawnSources_.clear();
    if (profileIndex_ >= model_.skinProfiles.size())
        return;
    const auto& skin = model_.skinProfiles[profileIndex_];
    constexpr u32 kExcluded = static_cast<u32>(::whiteout::m2::BoneFlag::NoBodySpawn);
    const usize count = (std::min)(model_.bones.size(), usize{512});
    std::vector<u8> used(count, 0);
    for (const auto& batch : skin.batches) {
        if (batch.skinSectionIndex >= skin.submeshes.size())
            continue;
        const auto& sec = skin.submeshes[batch.skinSectionIndex];
        for (u32 k = 0; k < sec.boneCount; ++k) {
            const usize combo = static_cast<usize>(sec.boneComboIndex) + k;
            if (combo >= model_.boneCombos.size())
                continue;
            const u16 bone = model_.boneCombos[combo];
            if (bone < count && (model_.bones[bone].flags & kExcluded) == 0)
                used[bone] = 1;
        }
    }
    // Both axes across the bone, from the REST pivots, each falling back when
    // its length² is at most 2^-22.
    auto safeNormalize = [](const Vector3f& v, const Vector3f& fallback) {
        const f32 l2 = v.x * v.x + v.y * v.y + v.z * v.z;
        if (l2 <= 2.3841858e-7f)
            return fallback;
        const f32 inv = 1.0f / std::sqrt(l2);
        return Vector3f{v.x * inv, v.y * inv, v.z * inv};
    };
    for (usize b = 0; b < count; ++b) {
        if (!used[b])
            continue;
        BoneSpawnSource e;
        e.bone = static_cast<u16>(b);
        const i16 parent = model_.bones[b].parentBoneId;
        if (parent >= 0 && static_cast<usize>(parent) < model_.bones.size()) {
            e.parent = parent;
            const Vector3f& pb = model_.bones[b].pivot;
            const Vector3f& pp = model_.bones[static_cast<usize>(parent)].pivot;
            const Vector3f d{pb.x - pp.x, pb.y - pp.y, pb.z - pp.z};
            e.axisA = safeNormalize({d.z, 0.0f, -d.x}, {1.0f, 0.0f, 0.0f});
            const Vector3f& a = e.axisA;
            e.axisB = safeNormalize({d.y * a.z - d.z * a.y, d.z * a.x - d.x * a.z,
                                     d.x * a.y - d.y * a.x},
                                    {0.0f, 0.0f, 1.0f});
        }
        boneSpawnSources_.push_back(e);
    }
}

bool M2ModelAdapter::GroundAlignment(const ClipRef& clip,
                                     renderer::model::GroundAlignInfo& out) const {
    out = {};
    out.globalBits = static_cast<u32>(model_.globalFlags.value) & 3u;
    if (clip.sequence < 0 || static_cast<usize>(clip.sequence) >= sequenceTable_.size())
        return true;
    const SequenceRef& ref = sequenceTable_[static_cast<usize>(clip.sequence)];
    const auto& table = ref.parent ? model_.parentSkeleton->sequences : model_.sequences;
    if (ref.index >= table.size())
        return true;
    const auto& seq = table[ref.index];
    out.sequenceBits = static_cast<u32>(seq.flags) & 0xEu;
    out.durationMs = seq.duration;
    out.animationId = seq.id;
    return true;
}

bool M2ModelAdapter::BoneSpawnTable(std::span<const Matrix44f> bones, const Matrix44f& world,
                                    std::vector<renderer::model::FrameState::BoneSpawn>& out) const {
    out.clear();
    out.reserve(boneSpawnSources_.size());
    // `0x1418C60F0`: the pivot through the bone's matrix and the model's world.
    auto place = [&](u16 bone) {
        Matrix44f m = world;
        if (bone < bones.size())
            m = bones[bone] * world;
        return whiteout::transform_point(model_.bones[bone].pivot, m);
    };
    for (const BoneSpawnSource& src : boneSpawnSources_) {
        renderer::model::FrameState::BoneSpawn e;
        e.pos = place(src.bone);
        e.hasParent = src.parent >= 0;
        e.parentPos = e.hasParent ? place(static_cast<u16>(src.parent)) : e.pos;
        e.axisA = src.axisA;
        e.axisB = src.axisB;
        out.push_back(e);
    }
    return true;
}

void M2ModelAdapter::EvaluateParticles(const M2Clocks& clocks, const Matrix44f& world,
                                       u32 requestedLod, renderer::model::FrameState& fs) const {
    if (model_.particleEmitters.empty())
        return;
    fs.particleStates.reserve(model_.particleEmitters.size());

    // `world` is the actor's scaled transform, so the length of its first basis
    // row is exactly the model-unit → renderer-unit factor (100 under the wow
    // profile). Read off the actor rather than the bone: the emitter's own bone
    // scale is a separate, opt-in effect (InheritBoneScale).
    const f32 unitScale = std::sqrt(world.data[0][0] * world.data[0][0] +
                                    world.data[0][1] * world.data[0][1] +
                                    world.data[0][2] * world.data[0][2]);

    const bool relinks = hasFlag(model_.globalFlags.value,
                                 ::whiteout::m2::GlobalFlag::ParentLinkedParticles);
    const u32 particleTier = renderer::profiles::wow::M2BoneTierMask(model_, requestedLod);

    for (usize i = 0; i < model_.particleEmitters.size(); ++i) {
        const auto& p = model_.particleEmitters[i];
        const M2AnimTime& at = clocks.ModelAt(p.boneId);
        renderer::model::FrameState::ParticleFrameState st{};
        st.emitterId = static_cast<i32>(i);
        st.boneGenerator = p.emitterType == ::whiteout::m2::ParticleEmitterType::Bone;
        st.boneSourceRelinks = relinks;
        st.modelParticle = !GeometryModelKey(model_, i).empty();

        Matrix44f bone = Matrix44f::identity();
        if (p.boneId < model_.bones.size() && p.boneId < fs.boneWorldMatrices.size())
            bone = fs.boneWorldMatrices[static_cast<usize>(p.boneId)];
        Matrix44f local = Matrix44f::identity();
        local.data[3][0] = p.position.x;
        local.data[3][1] = p.position.y;
        local.data[3][2] = p.position.z;

        // CM2Model::AnimateParticleST pre-multiplies by a constant 90-degree
        // rotation about Z before the bone chain. Without it every generator's
        // azimuth-zero points the wrong way and emitters spray sideways — and
        // no unit test can catch that, only looking at the model.
        Matrix44f baseFlip = Matrix44f::identity();
        baseFlip.data[0][0] = 0.0f;
        baseFlip.data[0][1] = 1.0f;
        baseFlip.data[1][0] = -1.0f;
        baseFlip.data[1][1] = 0.0f;
        st.transform = baseFlip * local * bone * world;

        st.worldPosition = {st.transform.data[3][0], st.transform.data[3][1],
                            st.transform.data[3][2]};

        // 12.1 sorts the emitter at its position plus the bone's translation,
        // leaving the bone's rotation out (M2_FLAGS_RE.md §3.3).
        constexpr u8 kGxBlend[8] = {0, 1, 2, 10, 3, 4, 5, 13};
        st.m2Sort.valid = true;
        st.m2Sort.point = whiteout::transform_point(
            {p.position.x + bone.data[3][0], p.position.y + bone.data[3][1],
             p.position.z + bone.data[3][2]},
            world);
        const auto blend = static_cast<u8>(p.blendingType);
        st.m2Sort.gxBlend = blend < 8 ? kGxBlend[blend] : u8{0};
        st.m2Sort.additive = blend == 3 || blend == 4;

        st.emissionRate = SampleM2Float(p.emissionRate, at, 0.0f);
        st.speed = SampleM2Float(p.emissionSpeed, at, 0.0f);
        st.variation = SampleM2Float(p.speedVariation, at, 0.0f);
        st.coneAngle = SampleM2Float(p.verticalRange, at, 0.0f);
        st.horizontalRange = SampleM2Float(p.horizontalRange, at, 0.0f);
        st.width = SampleM2Float(p.emissionAreaWidth, at, 0.0f);
        st.length = SampleM2Float(p.emissionAreaLength, at, 0.0f);
        // The record track is dead once EXPT/EXP2 is present — it holds the
        // sentinel 255 on 30718 corpus emitters, which aims them down a virtual
        // source overhead and discards the authored cone. The record field is
        // the pre-Legion fallback. See M2_PARTICLE_PLAN.md.
        st.zSource = p.extension ? p.extension->zSource : SampleM2Float(p.zSource, at, 0.0f);
        // A sequence without keys reads 0, and a negative key is clamped to 0
        // (`AnimateParticlesMT` 0x1418CEE6C, `AnimateParticleST` 0x1418D1464):
        // such particles live only their variation, at least 1 ms.
        st.lifeSpan = (std::max)(SampleM2Float(p.lifespan, at, 0.0f), 0.0f);

        // Gravity is a direction in M2, not just a magnitude — but only when
        // the emitter says so. Both forms arrive as f32 keys; the compressed
        // one is four packed bytes wearing a float's clothes.
        st.gravityVector = SampleM2ParticleGravity(
            p.gravity, at,
            HasParticleFlag(p.flags, ParticleFlag::CompressedGravity));
        st.gravity = -st.gravityVector.z;
        st.hasGravityVector = true;

        // Two distinct gates: `enabledIn` drives emission (and clamps a
        // negative rate to zero), while visibility decides whether the emitter
        // is simulated at all. Model alpha is neither — it scales the drawn
        // particle and never stops emission.
        st.enabled = SampleM2U8(p.enabledIn, at, 1) != 0;
        // The requested LOD, unclamped: an emitter on a bone its tier masks stops
        // emitting and runs out what it has.
        if (p.boneId < model_.bones.size() && (model_.bones[p.boneId].flags & particleTier) != 0)
            st.enabled = false;
        if (!st.enabled || st.emissionRate < 0.0f)
            st.emissionRate = 0.0f;
        st.visibility = 1.0f;
        // The client drives this from the model's own fade (`m_alphaScale`,
        // written by CM2Model::AnimateParticleST). Nothing in the viewer fades a
        // model, so it stays 1 — the multiply lives in the builder either way,
        // so a host that does fade one gets the behaviour for free.
        st.modelAlpha = 1.0f;
        st.unitScale = (unitScale > 0.0f) ? unitScale : 1.0f;
        // The emitter's static Squirt property, exactly as the MDX adapter
        // reports it: "this emitter bursts rather than streams". The rate's
        // rising edge is detected at the actor layer, shared by both formats.
        st.squirting = (static_cast<u32>(p.flags) & 0x8000u) != 0;

        fs.particleStates.push_back(st);
    }
}

std::vector<renderer::model::CollisionShapeData> M2ModelAdapter::GetCollisionShapes() {
    physicsShapeBones_.clear();
    physicsShapeLocals_.clear();
    std::vector<renderer::model::CollisionShapeData> out;
#if WDX_HAS_PHYSICS
    // "Debug -> Collision Markers is on and nothing draws" has three causes that look
    // identical on screen: physics compiled out, no `.phys` in the model, every shape
    // skipped. One gated line separates them.
    const bool physDebug = std::getenv("WDX_PHYSICS_DEBUG") != nullptr;
    if (!model_.physics.has_value()) {
        if (physDebug)
            std::fprintf(stderr, "[phys] collision draw: model has no .phys\n");
        return out;
    }
    namespace w2 = ::whiteout::m2;
    const w2::PhysicsData& phys = *model_.physics;

    for (const w2::PhysicsBody& pb : phys.bodies) {
        if (pb.boneIndex >= model_.bones.size())
            continue;
        const usize first = static_cast<usize>(std::max(0, pb.shapeIndex));
        const usize count = static_cast<usize>(std::max(0, pb.shapeCount));
        for (usize s = first; s < first + count && s < phys.shapes.size(); ++s) {
            const w2::PhysicsShape& ps = phys.shapes[s];
            const usize idx = static_cast<usize>(std::max<i16>(0, ps.shapeIndex));
            renderer::model::CollisionShapeData d{};
            Matrix44f local = Matrix44f::identity();
            bool ok = false;
            switch (ps.shapeType) {
            case w2::PhysicsShapeType::Capsule:
                if (idx < phys.capsuleShapes.size()) {
                    const w2::CapsuleShape& c = phys.capsuleShapes[idx];
                    // The two fields are the **cap centres**, which is what
                    // `CollisionShapeType::Capsule` wants — so the hemisphere the fixture
                    // reaches past each of them is drawn rather than left implied.
                    d.type = static_cast<i32>(renderer::model::CollisionShapeType::Capsule);
                    d.vertices[0] = c.localPosition1;
                    d.vertices[1] = c.localPosition2;
                    d.radius = c.radius;
                    ok = true;
                }
                break;
            case w2::PhysicsShapeType::Sphere:
                if (idx < phys.sphereShapes.size()) {
                    const w2::SphereShape& sp = phys.sphereShapes[idx];
                    d.type = static_cast<i32>(renderer::model::CollisionShapeType::Sphere);
                    d.vertices[0] = sp.localPosition;
                    d.radius = sp.radius;
                    ok = true;
                }
                break;
            case w2::PhysicsShapeType::Box:
                if (idx < phys.boxShapes.size()) {
                    // Half extents about the frame's origin with the frame carried in `local` —
                    // the same `MakeBox(halfExtents, frame)` the fixture is built from. Spanning
                    // the corners in bone space instead, which is what this did, throws the
                    // rotation away, and a `.phys` box is turned onto the limb it wraps rather
                    // than aligned to it.
                    const w2::BoxShape& b = phys.boxShapes[idx];
                    d.type = static_cast<i32>(renderer::model::CollisionShapeType::Box);
                    d.vertices[0] = {-b.halfExtents.x, -b.halfExtents.y, -b.halfExtents.z};
                    d.vertices[1] = b.halfExtents;
                    // Axes down the **rows**: a `PhysicsFrame` axis is the image of a basis
                    // vector, and in a row-vector matrix that is a row. Down the columns instead
                    // transposes the frame, which on an orthonormal basis is its inverse — a box
                    // rotated the wrong way, and right-looking at rest (`wow_physics.cpp`).
                    local.data[0][0] = b.frame.axisX.x;
                    local.data[0][1] = b.frame.axisX.y;
                    local.data[0][2] = b.frame.axisX.z;
                    local.data[1][0] = b.frame.axisY.x;
                    local.data[1][1] = b.frame.axisY.y;
                    local.data[1][2] = b.frame.axisY.z;
                    local.data[2][0] = b.frame.axisZ.x;
                    local.data[2][1] = b.frame.axisZ.y;
                    local.data[2][2] = b.frame.axisZ.z;
                    local.data[3][0] = b.frame.origin.x;
                    local.data[3][1] = b.frame.origin.y;
                    local.data[3][2] = b.frame.origin.z;
                    ok = true;
                }
                break;
            case w2::PhysicsShapeType::Polytope:
                if (idx < phys.polytopeShapes.size()) {
                    const w2::PolytopeShape& hull = phys.polytopeShapes[idx];
                    if (!hull.vertices.empty()) {
                        // The hull itself, from the `PLYT` half-edges: twins sit at adjacent
                        // indices, so taking only the ones that step *forward* walks every
                        // undirected edge exactly once. Drawn as the box it spans — which is
                        // what this did — a torso plate and a shoulder plate are the same
                        // picture, and both far larger than the collider.
                        d.type = static_cast<i32>(renderer::model::CollisionShapeType::Hull);
                        d.hullPoints = hull.vertices;
                        d.hullEdges = renderer::profiles::wow::WowPolytopeEdges(hull);
                        ok = true;
                    }
                }
                break;
            }
            if (ok) {
                // `.phys` encodes only these two — there is no static body in any
                // version of the format, so the Static overlay stays empty for `.m2`.
                d.bodyKind = static_cast<i32>(pb.type == w2::PhysicsBodyType::Dynamic
                                                  ? renderer::model::CollisionBodyKind::Dynamic
                                                  : renderer::model::CollisionBodyKind::Kinematic);
                out.push_back(d);
                physicsShapeBones_.push_back(static_cast<i32>(pb.boneIndex));
                physicsShapeLocals_.push_back(local);
            }
        }
    }
    if (physDebug) {
        std::fprintf(stderr, "[phys] collision draw: %zu shapes from %zu bodies\n", out.size(),
                     phys.bodies.size());
    }
#endif
    return out;
}

} // namespace whiteout::flakes::io
