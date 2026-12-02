#include "renderer/corn_effects/d2r_fx_draw.h"

#include "renderer/assets/asset_manager.h"
#include "renderer/assets/sampler_asset_manager.h"
#include "renderer/assets/texture_asset_manager.h"
#include "renderer/corn_effects/corn_effects_resource_providers.h"
#include "renderer/corn_effects/corn_effects_vertex.h"
#include "renderer/corn_effects/d2r_fx_material.h"
#include "renderer/depth_copy/depth_copy_service.h"
#include "renderer/profiles/diablo2r/d2r_light_rig.h"
#if WDX_ENABLE_D2R
#include "io/d2r/d2r_animation.h"
#endif

#include "compiled_shaders.h"

#include <whiteout/models/d2r/parser.h>

#include <cstddef>
#include <cstring>
#include <vector>

namespace whiteout::flakes::renderer::corn_effects {

namespace {

// d2r_fx.slang's D2rFxDrawData.
struct D2rFxDrawCb {
    Matrix44f simToWorld;
    Matrix44f viewProj;
    Vector4f depthAxis;
    i32 modes[4];
    i32 maskFlags[4];
    i32 features[4];
    i32 features2[4];
    Vector4f params;
    i32 fresnel[4];
    i32 shading[4];
    Vector4f eye;
    Vector4f keyDir;
    Vector4f keyColor;
    i32 lighting[4];
    Vector4f lightParams;
};

// d2r_fx.slang's D2rFxLightData.
struct D2rFxLightCb {
    Vector4f keyDir;
    Vector4f keyColor;
    Vector4f fillDir;
    Vector4f fillColor;
    Vector4f skyColor;
    Vector4f groundColor;
    Vector4f info;
    Vector4f pos[D2rFxLights::kMax];
    Vector4f color[D2rFxLights::kMax];
    Vector4f falloff[D2rFxLights::kMax];
};

// d2r_fx.slang's D2rFxMeshDrawData.
struct D2rFxMeshDrawCb {
    Matrix44f modelToSim;
    Vector4f pivot;
    Vector4f color;
    Vector4f baseST;
    Vector4f blendST;
    Vector4f bmaskST;
    Vector4f amaskST;
    Vector4f contrib;
    Vector4f distBST;
    Vector4f distMST;
    Vector4f cursors;
    Vector4f dissolST;
    Vector4f misc;
    Vector4f flags;
    Vector4f displaceST;
    Vector4f displace;
};

// d2r_fx.slang's D2rFxDecalDrawData.
struct D2rFxDecalDrawCb {
    Matrix44f boxToWorld;
    Matrix44f worldToBox;
    Vector4f fade;
    Vector4f axis;
    Vector4f ground;
    Vector4f axisX;
    Vector4f angle;
    Vector4f emissive;
    i32 apply[4];
};

// vsD2rFxMesh's vertex.
struct D2rFxMeshVertex {
    Vector3f position;
    Vector3f normal;
    Vector2f uv;
    Vector4f color;
};
static_assert(sizeof(D2rFxMeshVertex) == 48);

// vsD2rFxMeshSkinned's second stream: four bones (into Model::bones) and weights.
struct D2rFxSkinVertex {
    u8 bones[4];
    Vector4f weights;
};
static_assert(sizeof(D2rFxSkinVertex) == 20);

// d2r_fx.slang's D2rFxBoneData: three transposed rows a bone.
constexpr u32 kMaxFxBones = 128;
struct D2rFxBonesCb {
    Vector4f rows[3 * kMaxFxBones];
};

using BF = gfx::BlendFactor;

gfx::BlendDesc BlendOf(u32 mode) {
    gfx::BlendDesc b;
    switch (mode) {
    case 0: // additive, colour already scaled
    case 1:
        b = {.enable = true, .srcColor = BF::One, .dstColor = BF::One, .srcAlpha = BF::Zero, .dstAlpha = BF::One};
        break;
    case 2: // premultiplied: the program scales the colour itself in mode 3
    case 3:
        b = {.enable = true,
             .srcColor = BF::One,
             .dstColor = BF::InvSrcAlpha,
             .srcAlpha = BF::Zero,
             .dstAlpha = BF::One};
        break;
    case 5: // the destination times what the program writes
        b = {.enable = true, .srcColor = BF::DstColor, .dstColor = BF::Zero, .srcAlpha = BF::Zero, .dstAlpha = BF::One};
        break;
    default:
        b = {.enable = false};
        break;
    }
    return b;
}

Vector3f EyeOf(const Matrix44f& v) {
    const Vector3f r{v.data[0][0], v.data[1][0], v.data[2][0]};
    const Vector3f u{v.data[0][1], v.data[1][1], v.data[2][1]};
    const Vector3f f{v.data[0][2], v.data[1][2], v.data[2][2]};
    return {-(v.data[3][0] * r.x + v.data[3][1] * u.x + v.data[3][2] * f.x),
            -(v.data[3][0] * r.y + v.data[3][1] * u.y + v.data[3][2] * f.y),
            -(v.data[3][0] * r.z + v.data[3][1] * u.z + v.data[3][2] * f.z)};
}

// The draw constants a material and the frame give.
void FillDrawCb(D2rFxDrawCb& c, const D2rFxMaterial& m, const CornEffectsGfxBackend& backend,
                const CornEffectsFrameInputs& frame, const Vector4f& depthAxis, bool soft) {
    c.simToWorld = backend.SimToWorld().transpose();
    c.viewProj = (frame.view * frame.projection).transpose();
    c.depthAxis = depthAxis;
    c.modes[0] = static_cast<i32>(m.mode);
    c.modes[1] = static_cast<i32>(m.blendOp);
    c.modes[2] = static_cast<i32>(m.blendMaskOp);
    c.modes[3] = static_cast<i32>(m.alphaMaskOp);
    c.maskFlags[0] = m.alphaOnly;
    c.maskFlags[1] = m.atlasAlphaOnly;
    c.maskFlags[2] = m.blendMaskInvert;
    c.maskFlags[3] = m.alphaMaskInvert;
    c.features[0] = m.blend;
    c.features[1] = m.blendMask;
    c.features[2] = m.uvDistortion;
    c.features[3] = m.alphaRemap;
    c.features2[0] = m.dissolve;
    c.features2[1] = m.gradient;
    c.features2[2] = soft;
    c.features2[3] = m.diffuse;
    c.params = {m.mipBias, soft ? 1.0f / (m.softness * backend.WorldUnitsPerSimUnit()) : 0.0f, m.opaqueCutoff,
                m.atlasBlending ? 1.0f : 0.0f};
    std::memset(c.fresnel, 0, sizeof(c.fresnel));
    std::memset(c.shading, 0, sizeof(c.shading));
    c.eye = {0, 0, 0, 1};
    c.keyDir = {0, 0, 1, 0};
    c.keyColor = {1, 1, 1, 1};
    c.lighting[0] = m.lit ? 1 : 0;
    c.lighting[1] = m.liquid;
    c.lighting[2] = static_cast<i32>(m.liquidBaseOp);
    c.lighting[3] = m.liquidBaseInvert;
    c.lightParams = {m.normalWrap, 0.0f, m.headlight.x, m.headlight.y};
}

// A map's texture, or @p fallback where it names none or has not loaded.
gfx::TextureHandle MapOf(const CornEffectsGfxBackend::D2rFxState& st, u32 map, const CornEffectsGfxBackend::Init& init,
                         gfx::TextureHandle fallback) {
    const gfx::TextureHandle tex = st.slots[map] != 0 ? init.assets->TextureOf(st.slots[map]) : gfx::TextureHandle::Invalid;
    return tex != gfx::TextureHandle::Invalid ? tex : fallback;
}

} // namespace

bool D2rFxDraw::Init(gfx::IGFXDevice* device) {
    if (tried_)
        return vs_ != gfx::ShaderHandle::Invalid && ps_ != gfx::ShaderHandle::Invalid;
    tried_ = true;
    using namespace whiteout::flakes::Shaders;
    const gfx::GfxApi api = device->GetApi();
    auto mk = [&](gfx::ShaderStage stage, const u8* dxbc, usize dxbcN, const u8* spv, usize spvN, const u8* wgsl,
                  usize wgslN, const u8* mtl, usize mtlN) {
        switch (api) {
        case gfx::GfxApi::Vulkan:
            return device->CreateShader(stage, spv, spvN);
        case gfx::GfxApi::WebGPU:
            return device->CreateShader(stage, wgsl, wgslN);
        case gfx::GfxApi::Metal:
            return device->CreateShader(stage, mtl, mtlN);
        default:
            return device->CreateShader(stage, dxbc, dxbcN);
        }
    };
#define WDX_D2R_FX_BLOB(name)                                                                      \
    k##name, sizeof(k##name), k##name##Spv, sizeof(k##name##Spv), k##name##Wgsl,                   \
        sizeof(k##name##Wgsl), k##name##Mtl, sizeof(k##name##Mtl)
    vs_ = mk(gfx::ShaderStage::Vertex, WDX_D2R_FX_BLOB(D2rFxVS));
    meshVs_ = mk(gfx::ShaderStage::Vertex, WDX_D2R_FX_BLOB(D2rFxMeshVS));
    meshSkinnedVs_ = mk(gfx::ShaderStage::Vertex, WDX_D2R_FX_BLOB(D2rFxMeshSkinnedVS));
    ps_ = mk(gfx::ShaderStage::Pixel, WDX_D2R_FX_BLOB(D2rFxPS));
    liquidPs_ = mk(gfx::ShaderStage::Pixel, WDX_D2R_FX_BLOB(D2rFxLiquidPS));
    decalVs_ = mk(gfx::ShaderStage::Vertex, WDX_D2R_FX_BLOB(D2rFxDecalVS));
    decalPs_ = mk(gfx::ShaderStage::Pixel, WDX_D2R_FX_BLOB(D2rFxDecalPS));
#undef WDX_D2R_FX_BLOB
    // One map per draw; a mesh particle maps both.
    cb_ = device->CreateBuffer({
        .size = sizeof(D2rFxDrawCb),
        .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
        .ringSlotsHint = 2048,
    });
    meshCb_ = device->CreateBuffer({
        .size = sizeof(D2rFxMeshDrawCb),
        .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
        .ringSlotsHint = 1024,
    });
    decalCb_ = device->CreateBuffer({
        .size = sizeof(D2rFxDecalDrawCb),
        .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
        .ringSlotsHint = 256,
    });
    lightCb_ = device->CreateBuffer({
        .size = sizeof(D2rFxLightCb),
        .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
        .ringSlotsHint = 256,
    });
    bonesCb_ = device->CreateBuffer({
        .size = sizeof(D2rFxBonesCb),
        .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
        .ringSlotsHint = 512,
    });
    return vs_ != gfx::ShaderHandle::Invalid && ps_ != gfx::ShaderHandle::Invalid;
}

void D2rFxDraw::ReleaseSlots(assets::AssetManager* assets) {
    for (auto& [path, model] : models_)
        for (auto& g : model.groups) {
            if (g.albedoSlot != 0 && assets)
                assets->Release(g.albedoSlot);
            g.albedoSlot = 0;
            g.albedoTried = false;
        }
}

void D2rFxDraw::Release(gfx::IGFXDevice* device) {
    if (!device)
        return;
    for (auto& [key, pso] : pipelines_)
        if (pso != gfx::PipelineHandle::Invalid)
            device->Destroy(pso);
    for (auto& [key, pso] : meshPipelines_)
        if (pso != gfx::PipelineHandle::Invalid)
            device->Destroy(pso);
    for (auto& [key, pso] : decalPipelines_)
        if (pso != gfx::PipelineHandle::Invalid)
            device->Destroy(pso);
    pipelines_.clear();
    meshPipelines_.clear();
    decalPipelines_.clear();
    for (auto& [path, model] : models_)
        for (gfx::BufferHandle b : {model.vb, model.ib, model.skinVb})
            if (b != gfx::BufferHandle::Invalid)
                device->Destroy(b);
    models_.clear();
    anims_.clear();
    for (gfx::BufferHandle* b : {&cb_, &meshCb_, &decalCb_, &lightCb_, &bonesCb_}) {
        if (*b != gfx::BufferHandle::Invalid)
            device->Destroy(*b);
        *b = gfx::BufferHandle::Invalid;
    }
    vs_ = meshVs_ = meshSkinnedVs_ = ps_ = liquidPs_ = decalVs_ = decalPs_ = gfx::ShaderHandle::Invalid;
    tried_ = false;
}

D2rFxDraw::Model* D2rFxDraw::ModelOf(gfx::IGFXDevice* device, const std::string& path,
                                     CornEffectsMeshProvider& meshes) {
    if (auto it = models_.find(path); it != models_.end())
        return it->second.ib != gfx::BufferHandle::Invalid ? &it->second : nullptr;
    Model& model = models_[path];
    const auto bytes = meshes.readMesh(path);
    if (bytes.empty())
        return nullptr;
    ::whiteout::models::d2r::Parser parser;
    const auto file =
        parser.parseModel(std::span<const u8>(reinterpret_cast<const u8*>(bytes.data()), bytes.size()));
    if (!file)
        return nullptr;
    std::vector<D2rFxMeshVertex> verts;
    std::vector<D2rFxSkinVertex> skin;
    std::vector<u32> indices;
    bool skinned = false;
    model.bones.assign(1, std::string()); // 0: the identity
    for (const auto& mesh : file->meshes) {
        const u32 base = static_cast<u32>(verts.size());
        model.colored = model.colored || !mesh.colors.empty();
        // The mesh's bones into the model's list, by name.
        std::vector<u8> toModel(mesh.boneNames.size(), 0);
        for (usize b = 0; b < mesh.boneNames.size(); ++b) {
            usize at = 0;
            while (at < model.bones.size() && model.bones[at] != mesh.boneNames[b])
                ++at;
            if (at == model.bones.size() && at < kMaxFxBones)
                model.bones.push_back(mesh.boneNames[b]);
            toModel[b] = static_cast<u8>(at < kMaxFxBones ? at : 0);
        }
        for (usize v = 0; v < mesh.positions.size(); ++v) {
            D2rFxMeshVertex out{};
            out.position = mesh.positions[v];
            out.normal = v < mesh.normals.size() ? mesh.normals[v] : Vector3f{0.0f, 1.0f, 0.0f};
            out.uv = v < mesh.uvs.size() ? mesh.uvs[v] : Vector2f{0.0f, 0.0f};
            out.color = v < mesh.colors.size() ? mesh.colors[v] : Vector4f{1.0f, 1.0f, 1.0f, 1.0f};
            verts.push_back(out);
            D2rFxSkinVertex sv{{0, 0, 0, 0}, {1.0f, 0.0f, 0.0f, 0.0f}};
            if (v < mesh.boneIndices.size() && v < mesh.boneWeights.size()) {
                skinned = true;
                for (int k = 0; k < 4; ++k) {
                    const u8 i = mesh.boneIndices[v][static_cast<usize>(k)];
                    sv.bones[k] = i < toModel.size() ? toModel[i] : 0;
                }
                sv.weights = mesh.boneWeights[v];
            } else if (!toModel.empty()) {
                // A rigid mesh follows its one bone binding.
                skinned = true;
                sv.bones[0] = toModel[0];
            }
            skin.push_back(sv);
        }
        for (const auto& g : mesh.groups) {
            Model::Group group;
            group.firstIndex = static_cast<u32>(indices.size());
            for (u32 t = g.firstTriangle; t < g.firstTriangle + g.triangleCount; ++t)
                for (u32 k = 0; k < 3; ++k)
                    if (3 * t + k < mesh.indices.size())
                        indices.push_back(base + mesh.indices[3 * t + k]);
            group.indexCount = static_cast<u32>(indices.size()) - group.firstIndex;
            if (g.material < mesh.materials.size() && mesh.materials[g.material] < file->materials.size())
                if (const std::string* albedo = file->materials[mesh.materials[g.material]].texture("AlbedoTexture"))
                    group.albedo = *albedo;
            if (group.indexCount > 0)
                model.groups.push_back(std::move(group));
        }
    }
    if (verts.empty() || indices.empty())
        return nullptr;
    model.vb = device->CreateBuffer({.size = sizeof(D2rFxMeshVertex) * verts.size(), .usage = gfx::BufferUsage::Vertex},
                                    verts.data());
    model.ib = device->CreateBuffer({.size = sizeof(u32) * indices.size(), .usage = gfx::BufferUsage::Index},
                                    indices.data());
    if (skinned)
        model.skinVb = device->CreateBuffer(
            {.size = sizeof(D2rFxSkinVertex) * skin.size(), .usage = gfx::BufferUsage::Vertex}, skin.data());
    if (model.vb == gfx::BufferHandle::Invalid || model.ib == gfx::BufferHandle::Invalid)
        return nullptr;
    return &model;
}

D2rFxDraw::Anim* D2rFxDraw::AnimOf(const std::string& skeleton, const std::string& file,
                                   CornEffectsMeshProvider& meshes) {
    const auto key = std::make_pair(skeleton, file);
    if (auto it = anims_.find(key); it != anims_.end())
        return it->second.ok ? &it->second : nullptr;
    Anim& anim = anims_[key];
    // The clip is the one of the file's name in its folder's
    // `combined.animations`, as a unit's are.
    const usize slash = file.find_last_of('/');
    const std::string folder = slash == std::string::npos ? std::string() : file.substr(0, slash + 1);
    std::string stem = slash == std::string::npos ? file : file.substr(slash + 1);
    if (const usize dot = stem.find_last_of('.'); dot != std::string::npos)
        stem.resize(dot);
    const auto skeletonBytes = meshes.readMesh(skeleton);
    const auto clipBytes = meshes.readMesh(folder + "combined.animations");
    if (skeletonBytes.empty() || clipBytes.empty())
        return nullptr;
    ::whiteout::models::d2r::Parser parser;
    auto parsedSkeleton = parser.parseSkeleton(
        std::span<const u8>(reinterpret_cast<const u8*>(skeletonBytes.data()), skeletonBytes.size()));
    auto parsedSet =
        parser.parseAnimations(std::span<const u8>(reinterpret_cast<const u8*>(clipBytes.data()), clipBytes.size()));
    if (!parsedSkeleton || !parsedSet || parsedSkeleton->bones.empty())
        return nullptr;
    const auto clip = parsedSet->find(stem);
    if (!clip)
        return nullptr;
    anim.skeleton = std::move(*parsedSkeleton);
    anim.set = std::move(*parsedSet);
    anim.clip = *clip;
    std::vector<std::string> names;
    names.reserve(anim.skeleton.bones.size());
    for (const auto& b : anim.skeleton.bones)
        names.push_back(b.name);
    anim.binding = anim.set.bind(anim.clip, names);
    anim.duration = anim.set.clips()[anim.clip].duration;
    anim.ok = true;
    return &anim;
}

bool D2rFxDraw::FillBones(gfx::IGFXDevice* device, Anim& anim, const std::string& modelPath, const Model& model,
                          f32 seconds, bool looping) {
#if !WDX_ENABLE_D2R
    (void)device, (void)anim, (void)modelPath, (void)model, (void)seconds, (void)looping;
    return false;
#else
    if (bonesCb_ == gfx::BufferHandle::Invalid)
        return false;
    // The model's bones in the skeleton, by name (then ignoring case), a
    // missing one on the root, as a unit's parts bind.
    auto& toSkeleton = anim.modelBones[modelPath];
    if (toSkeleton.size() != model.bones.size()) {
        toSkeleton.assign(model.bones.size(), 0);
        for (usize i = 1; i < model.bones.size(); ++i) {
            auto at = anim.skeleton.find(model.bones[i]);
            if (!at)
                at = anim.skeleton.findIgnoringCase(model.bones[i]);
            toSkeleton[i] = at.value_or(0);
        }
    }
    const auto& bones = anim.skeleton.bones;
    std::vector<::whiteout::models::d2r::BoneTransform> pose(bones.size());
    for (usize b = 0; b < bones.size(); ++b)
        pose[b] = bones[b].local;
    anim.set.sample(anim.clip, seconds, looping, anim.binding, pose);
    // Row vectors: a bone's world is its local times its parent's (parents
    // first), its skin the stored inverse bind times that.
    std::vector<Matrix44f> world(bones.size());
    for (usize b = 0; b < bones.size(); ++b) {
        const Matrix44f local = io::D2rLocalMatrix(pose[b]);
        const i32 parent = bones[b].parent;
        world[b] = parent >= 0 && static_cast<usize>(parent) < b ? local * world[static_cast<usize>(parent)] : local;
    }
    auto* c = static_cast<D2rFxBonesCb*>(device->MapBuffer(bonesCb_));
    if (!c)
        return false;
    for (usize i = 0; i < kMaxFxBones; ++i) {
        Matrix44f m = Matrix44f::identity();
        if (i > 0 && i < model.bones.size()) {
            const usize b = toSkeleton[i];
            Matrix44f inverseBind;
            std::memcpy(&inverseBind.data[0][0], bones[b].inverseWorld.data(), sizeof(f32) * 16);
            m = inverseBind * world[b];
        }
        for (int k = 0; k < 3; ++k)
            c->rows[3 * i + static_cast<usize>(k)] = {m.data[0][k], m.data[1][k], m.data[2][k], m.data[3][k]};
    }
    device->UnmapBuffer(bonesCb_);
    return true;
#endif
}

gfx::PipelineHandle D2rFxDraw::MeshPipeline(gfx::IGFXDevice* device, u32 mode, bool cull, bool liquid, bool skinned,
                                           const CornEffectsFrameInputs& frame) {
    const auto key =
        std::make_tuple(mode, cull, liquid, skinned, frame.rtvFormat, frame.dsvFormat, frame.extraRtvCount);
    if (auto it = meshPipelines_.find(key); it != meshPipelines_.end())
        return it->second;
    using F = gfx::Format;
    const gfx::InputElement elements[] = {
        {"POSITION", 0, F::R32G32B32_FLOAT, offsetof(D2rFxMeshVertex, position), 0},
        {"NORMAL", 0, F::R32G32B32_FLOAT, offsetof(D2rFxMeshVertex, normal), 0},
        {"TEXCOORD", 0, F::R32G32_FLOAT, offsetof(D2rFxMeshVertex, uv), 0},
        {"COLOR", 0, F::R32G32B32A32_FLOAT, offsetof(D2rFxMeshVertex, color), 0},
        {"BLENDINDICES", 0, F::R8G8B8A8_UINT, offsetof(D2rFxSkinVertex, bones), 1},
        {"BLENDWEIGHT", 0, F::R32G32B32A32_FLOAT, offsetof(D2rFxSkinVertex, weights), 1},
    };
    gfx::GraphicsPipelineDesc desc{};
    desc.vs = skinned ? meshSkinnedVs_ : meshVs_;
    desc.ps = liquid ? liquidPs_ : ps_;
    desc.inputLayout = std::span<const gfx::InputElement>(elements, skinned ? 6 : 4);
    desc.inputSlotStrides[0] = sizeof(D2rFxMeshVertex);
    desc.inputSlotStrides[1] = sizeof(D2rFxSkinVertex);
    desc.topology = gfx::PrimitiveTopology::TriangleList;
    desc.blend = BlendOf(mode);
    desc.depthStencil.depthTest = true;
    desc.depthStencil.depthWrite = mode == 4;
    desc.depthStencil.depthCompare = gfx::CompareOp::LessEqual;
    desc.rasterizer.cull = cull ? gfx::CullMode::Back : gfx::CullMode::None;
    desc.rtvFormat = frame.rtvFormat;
    desc.dsvFormat = frame.dsvFormat;
    for (u32 i = 0; i < frame.extraRtvCount && i < gfx::GraphicsPipelineDesc::kMaxExtraColorAttachments; ++i)
        desc.extraRtvFormats[i] = frame.extraRtvFormats[i];
    desc.extraRtvCount = frame.extraRtvCount;
    desc.extraColorWrite = false;
    const auto pso = desc.vs != gfx::ShaderHandle::Invalid && desc.ps != gfx::ShaderHandle::Invalid
                         ? device->CreateGraphicsPipeline(desc)
                         : gfx::PipelineHandle::Invalid;
    meshPipelines_.emplace(key, pso);
    return pso;
}

gfx::PipelineHandle D2rFxDraw::DecalPipeline(gfx::IGFXDevice* device, const CornEffectsFrameInputs& frame) {
    const auto key = std::make_tuple(frame.rtvFormat, frame.dsvFormat, frame.extraRtvCount);
    if (auto it = decalPipelines_.find(key); it != decalPipelines_.end())
        return it->second;
    gfx::GraphicsPipelineDesc desc{};
    desc.vs = decalVs_;
    desc.ps = decalPs_;
    desc.topology = gfx::PrimitiveTopology::TriangleList;
    desc.blend = BlendOf(3);
    // The box's far faces, so it draws with the eye inside it; the program
    // finds the depth itself.
    desc.depthStencil.depthTest = false;
    desc.depthStencil.depthWrite = false;
    desc.rasterizer.cull = gfx::CullMode::Front;
    desc.rtvFormat = frame.rtvFormat;
    desc.dsvFormat = frame.dsvFormat;
    for (u32 i = 0; i < frame.extraRtvCount && i < gfx::GraphicsPipelineDesc::kMaxExtraColorAttachments; ++i)
        desc.extraRtvFormats[i] = frame.extraRtvFormats[i];
    desc.extraRtvCount = frame.extraRtvCount;
    desc.extraColorWrite = false;
    const auto pso = decalVs_ != gfx::ShaderHandle::Invalid && decalPs_ != gfx::ShaderHandle::Invalid
                         ? device->CreateGraphicsPipeline(desc)
                         : gfx::PipelineHandle::Invalid;
    decalPipelines_.emplace(key, pso);
    return pso;
}

void D2rFxDraw::DrawDecals(const CornEffectsGfxBackend& backend, const CornEffectsFrameInputs& frame,
                           const CornEffectsGfxBackend::Init& init) {
    gfx::IGFXDevice* device = init.device;
    gfx::IGFXCommandList* cmd = frame.cmd;
    if (decalCb_ == gfx::BufferHandle::Invalid)
        return;
    const gfx::PipelineHandle pso = DecalPipeline(device, frame);
    if (pso == gfx::PipelineHandle::Invalid)
        return;
    const auto& defaults = init.textures->GetDefaults();
    const gfx::SamplerHandle wrap = init.samplers->WrapVariant(assets::kSamplerWrapBitsMask);
    const gfx::SamplerHandle clamp = init.samplers->WrapVariant(assets::WrapMode::ClampClamp);
    const Vector3f eye = EyeOf(frame.view);
    const Vector4f depthAxis = DepthCopyViewAxis(frame.view, frame.projection, eye);
    // About the instance's pivot, as its particles are drawn, then the world.
    const Vector4f pivot = backend.InstancePivot();
    const Matrix44f aboutPivot = Matrix44f::translation({-pivot.x, -pivot.y, -pivot.z}) *
                                 Matrix44f::scaling({pivot.w, pivot.w, pivot.w}) *
                                 Matrix44f::translation({pivot.x, pivot.y, pivot.z}) * backend.SimToWorld();
    const bool depth = frame.sceneDepth != gfx::TextureHandle::Invalid;
    cmd->BindPipeline(pso);
    for (const auto& d : backend.Pending().d2rDecals) {
        const CornEffectsGfxBackend::D2rFxState* st = backend.D2rState(d.layerIdx, d.rendererIdx);
        if (!st || !st->material.decal || st->slots[D2rFxMaterial::Base] == 0)
            continue;
        const gfx::TextureHandle map = init.assets->TextureOf(st->slots[D2rFxMaterial::Base]);
        if (map == gfx::TextureHandle::Invalid)
            continue;
        const Matrix44f boxToWorld = d.boxToSim * aboutPivot;
        // Its other maps, where the material lays them and they have loaded.
        struct {
            gfx::TextureHandle normal, orm, emissive;
        } maps{st->material.decalNormal
                     ? MapOf(*st, D2rFxMaterial::DecalNormal, init, gfx::TextureHandle::Invalid)
                     : gfx::TextureHandle::Invalid,
                 st->material.decalRoughness || st->material.decalMetalness || st->material.decalOcclusion
                     ? MapOf(*st, D2rFxMaterial::DecalOrm, init, gfx::TextureHandle::Invalid)
                     : gfx::TextureHandle::Invalid,
                 st->material.decalEmissive ? MapOf(*st, D2rFxMaterial::DecalEmissive, init, gfx::TextureHandle::Invalid)
                                            : gfx::TextureHandle::Invalid};
        if (auto* c = static_cast<D2rFxDrawCb*>(device->MapBuffer(cb_))) {
            FillDrawCb(*c, st->material, backend, frame, depthAxis, false);
            c->eye = {eye.x, eye.y, eye.z, 1.0f};
            device->UnmapBuffer(cb_);
        }
        if (auto* c = static_cast<D2rFxDecalDrawCb*>(device->MapBuffer(decalCb_))) {
            c->boxToWorld = boxToWorld.transpose();
            c->worldToBox = Matrix44f::inverse(boxToWorld).transpose();
            c->fade = d.fade;
            const auto axisOf = [&](int row) {
                Vector3f a{boxToWorld.data[row][0], boxToWorld.data[row][1], boxToWorld.data[row][2]};
                const f32 l = std::sqrt(a.x * a.x + a.y * a.y + a.z * a.z);
                return l > 0.0f ? Vector3f{a.x / l, a.y / l, a.z / l} : a;
            };
            const Vector3f up = axisOf(1);
            const Vector3f side = axisOf(0);
            c->axis = {up.x, up.y, up.z, depth ? 1.0f : 0.0f};
            c->ground = {0.0f, 0.0f, 1.0f, 0.0f}; // the grid, z = 0
            c->axisX = {side.x, side.y, side.z, 0.0f};
            c->angle = d.angle;
            // The game's emission in its units; its particles' exposure takes
            // 2000 of them to one (D2rFxStreams::Particle).
            c->emissive = {maps.emissive != gfx::TextureHandle::Invalid ? d.emissive.x / 2000.0f : 0.0f,
                           d.emissive.y, 0.0f, 0.0f};
            c->apply[0] = maps.normal != gfx::TextureHandle::Invalid;
            const bool orm = maps.orm != gfx::TextureHandle::Invalid;
            c->apply[1] = orm && st->material.decalRoughness;
            c->apply[2] = orm && st->material.decalMetalness;
            c->apply[3] = orm && st->material.decalOcclusion;
            device->UnmapBuffer(decalCb_);
        }
        for (const gfx::ShaderStage stage : {gfx::ShaderStage::Vertex, gfx::ShaderStage::Pixel}) {
            cmd->BindConstantBuffer(stage, 0, cb_);
            cmd->BindConstantBuffer(stage, 2, decalCb_);
            if (lightCb_ != gfx::BufferHandle::Invalid)
                cmd->BindConstantBuffer(stage, 3, lightCb_);
        }
        cmd->BindShaderResource(gfx::ShaderStage::Pixel, 0, map);
        cmd->BindShaderResource(gfx::ShaderStage::Pixel, 10,
                                maps.normal != gfx::TextureHandle::Invalid ? maps.normal : defaults.White);
        cmd->BindShaderResource(gfx::ShaderStage::Pixel, 12,
                                maps.orm != gfx::TextureHandle::Invalid ? maps.orm : defaults.White);
        cmd->BindShaderResource(gfx::ShaderStage::Pixel, 13,
                                maps.emissive != gfx::TextureHandle::Invalid ? maps.emissive : defaults.Black);
        cmd->BindShaderResource(gfx::ShaderStage::Pixel, 8, depth ? frame.sceneDepth : defaults.White);
        cmd->BindSampler(gfx::ShaderStage::Pixel, 0, wrap);
        cmd->BindSampler(gfx::ShaderStage::Pixel, 1, clamp);
        cmd->Draw(36, 0);
    }
}

gfx::PipelineHandle D2rFxDraw::Pipeline(gfx::IGFXDevice* device, u32 mode, bool liquid,
                                        const CornEffectsFrameInputs& frame) {
    const auto key = std::make_tuple(mode, liquid, frame.rtvFormat, frame.dsvFormat, frame.extraRtvCount);
    if (auto it = pipelines_.find(key); it != pipelines_.end())
        return it->second;
    using F = gfx::Format;
    constexpr u32 kQuad = 0;
    constexpr u32 kInputs = 1;
    // By hand in the VS input's order: Vulkan, WebGPU and Metal number the
    // locations by position here.
    const gfx::InputElement elements[] = {
        {"POSITION", 0, F::R32G32B32_FLOAT, offsetof(CornEffectsVertex, position), kQuad},
        {"COLOR", 0, F::R32G32B32A32_FLOAT, offsetof(CornEffectsVertex, color), kQuad},
        {"TEXCOORD", 0, F::R32G32B32A32_FLOAT, offsetof(CornEffectsVertex, uv0), kQuad},
        {"PIVOT", 0, F::R32G32B32A32_FLOAT, offsetof(CornEffectsVertex, pivot), kQuad},
        {"FRAMEB", 0, F::R32G32B32A32_FLOAT, offsetof(CornEffectsVertex, modeSlot4), kQuad},
        {"BASEST", 0, F::R32G32B32A32_FLOAT, offsetof(D2rFxVertex, baseST), kInputs},
        {"BLENDST", 0, F::R32G32B32A32_FLOAT, offsetof(D2rFxVertex, blendST), kInputs},
        {"BMASKST", 0, F::R32G32B32A32_FLOAT, offsetof(D2rFxVertex, blendMaskST), kInputs},
        {"AMASKST", 0, F::R32G32B32A32_FLOAT, offsetof(D2rFxVertex, alphaMaskST), kInputs},
        {"CONTRIB", 0, F::R32G32B32A32_FLOAT, offsetof(D2rFxVertex, contrib), kInputs},
        {"DISTBST", 0, F::R32G32B32A32_FLOAT, offsetof(D2rFxVertex, distortBlendST), kInputs},
        {"DISTMST", 0, F::R32G32B32A32_FLOAT, offsetof(D2rFxVertex, distortMaskST), kInputs},
        {"CURSORS", 0, F::R32G32B32A32_FLOAT, offsetof(D2rFxVertex, cursors), kInputs},
        {"DISSOLVEST", 0, F::R32G32B32A32_FLOAT, offsetof(D2rFxVertex, dissolveST), kInputs},
        {"FXMISC", 0, F::R32G32B32A32_FLOAT, offsetof(D2rFxVertex, misc), kInputs},
        {"NORMAL", 0, F::R32G32B32_FLOAT, offsetof(CornEffectsVertex, normal), kQuad},
        {"TANGENT", 0, F::R32G32B32A32_FLOAT, offsetof(CornEffectsVertex, tangent), kQuad},
    };
    gfx::GraphicsPipelineDesc desc{};
    desc.vs = vs_;
    desc.ps = liquid ? liquidPs_ : ps_;
    desc.inputLayout = std::span<const gfx::InputElement>(elements);
    desc.inputSlotStrides[kQuad] = sizeof(CornEffectsVertex);
    desc.inputSlotStrides[kInputs] = sizeof(D2rFxVertex);
    desc.topology = gfx::PrimitiveTopology::TriangleList;
    desc.blend = BlendOf(mode);
    desc.depthStencil.depthTest = true;
    desc.depthStencil.depthWrite = mode == 4;
    desc.depthStencil.depthCompare = gfx::CompareOp::LessEqual;
    desc.rasterizer.cull = gfx::CullMode::None;
    desc.rtvFormat = frame.rtvFormat;
    desc.dsvFormat = frame.dsvFormat;
    for (u32 i = 0; i < frame.extraRtvCount && i < gfx::GraphicsPipelineDesc::kMaxExtraColorAttachments; ++i)
        desc.extraRtvFormats[i] = frame.extraRtvFormats[i];
    desc.extraRtvCount = frame.extraRtvCount;
    desc.extraColorWrite = false;
    const auto pso = desc.ps != gfx::ShaderHandle::Invalid ? device->CreateGraphicsPipeline(desc)
                                                            : gfx::PipelineHandle::Invalid;
    pipelines_.emplace(key, pso);
    return pso;
}

void D2rFxDraw::SetLights(gfx::IGFXDevice* device, const CornEffectsFrameInputs& frame, const D2rFxLights& lights) {
    if (!device || !Init(device) || lightCb_ == gfx::BufferHandle::Invalid)
        return;
    const Vector3f eye = EyeOf(frame.view);
    const Vector3f forward{frame.view.data[0][2], frame.view.data[1][2], frame.view.data[2][2]};
    const auto rig = profiles::diablo2r::D2rViewerLightRig(eye, {eye.x + forward.x, eye.y + forward.y, eye.z + forward.z});
    const auto xyz0 = [](const Vector3f& v) { return Vector4f{v.x, v.y, v.z, 0.0f}; };
    if (auto* c = static_cast<D2rFxLightCb*>(device->MapBuffer(lightCb_))) {
        c->keyDir = xyz0(rig.keyDir);
        c->keyColor = xyz0(rig.keyColor);
        c->fillDir = xyz0(rig.fillDir);
        c->fillColor = xyz0(rig.fillColor);
        c->skyColor = xyz0(rig.skyColor);
        c->groundColor = xyz0(rig.groundColor);
        c->info = lights.info;
        std::memcpy(c->pos, lights.pos, sizeof(c->pos));
        std::memcpy(c->color, lights.color, sizeof(c->color));
        std::memcpy(c->falloff, lights.falloff, sizeof(c->falloff));
        device->UnmapBuffer(lightCb_);
    }
}

void D2rFxDraw::BindExtraMaps(gfx::IGFXCommandList* cmd, const CornEffectsGfxBackend::D2rFxState& st,
                              const CornEffectsGfxBackend::Init& init) const {
    const auto& defaults = init.textures->GetDefaults();
    cmd->BindShaderResource(gfx::ShaderStage::Pixel, 10, MapOf(st, D2rFxMaterial::LitNormal, init, defaults.White));
    cmd->BindShaderResource(gfx::ShaderStage::Pixel, 12, MapOf(st, D2rFxMaterial::LiquidMask, init, defaults.White));
    cmd->BindShaderResource(gfx::ShaderStage::Pixel, 13, MapOf(st, D2rFxMaterial::LiquidNormal, init, defaults.White));
    cmd->BindShaderResource(gfx::ShaderStage::Pixel, 14, MapOf(st, D2rFxMaterial::Speckle, init, defaults.Black));
    if (lightCb_ != gfx::BufferHandle::Invalid)
        for (const gfx::ShaderStage stage : {gfx::ShaderStage::Vertex, gfx::ShaderStage::Pixel})
            cmd->BindConstantBuffer(stage, 3, lightCb_);
}

void D2rFxDraw::Draw(const CornEffectsGfxBackend& backend, const Streams& streams,
                     const CornEffectsFrameInputs& frame, const CornEffectsGfxBackend::Init& init,
                     CornEffectsMeshProvider& meshes) {
    gfx::IGFXDevice* device = init.device;
    gfx::IGFXCommandList* cmd = frame.cmd;
    if (!device || !cmd || !Init(device) || cb_ == gfx::BufferHandle::Invalid)
        return;
    // The decals on what is drawn, then a mesh: its cores sit under the
    // sprites around them.
    if (!backend.Pending().d2rDecals.empty())
        DrawDecals(backend, frame, init);
    if (!backend.Pending().d2rMeshes.empty())
        DrawMeshes(backend, frame, init, meshes);
    if (backend.Pending().draws.empty())
        return;

    cmd->BindVertexBuffer(0, streams.quads, sizeof(CornEffectsVertex));
    cmd->BindVertexBuffer(1, streams.inputs, sizeof(D2rFxVertex));
    cmd->BindIndexBuffer(streams.indices, gfx::Format::R32_UINT);

    const auto& defaults = init.textures->GetDefaults();
    const gfx::SamplerHandle wrap = init.samplers->WrapVariant(assets::kSamplerWrapBitsMask);
    const gfx::SamplerHandle clamp = init.samplers->WrapVariant(assets::WrapMode::ClampClamp);
    const Vector3f eye = EyeOf(frame.view);
    const Vector4f depthAxis = DepthCopyViewAxis(frame.view, frame.projection, eye);

    for (const auto& d : backend.Pending().draws) {
        const CornEffectsGfxBackend::D2rFxState* st = backend.D2rState(d.layerIdx, d.rendererIdx);
        if (!st || !st->material.drawn)
            continue;
        const D2rFxMaterial& m = st->material;
        const bool soft = m.soft && frame.sceneDepth != gfx::TextureHandle::Invalid;
        const gfx::PipelineHandle pso = Pipeline(device, m.mode, m.liquid, frame);
        if (pso == gfx::PipelineHandle::Invalid)
            continue;

        if (auto* c = static_cast<D2rFxDrawCb*>(device->MapBuffer(cb_))) {
            FillDrawCb(*c, m, backend, frame, depthAxis, soft);
            c->eye = {eye.x, eye.y, eye.z, 1.0f};
            // The lit program with a normal map only where one loaded.
            if (m.lit && MapOf(*st, D2rFxMaterial::LitNormal, init, gfx::TextureHandle::Invalid) !=
                             gfx::TextureHandle::Invalid)
                c->lighting[0] = 2;
            device->UnmapBuffer(cb_);
        }

        cmd->BindPipeline(pso);
        for (const gfx::ShaderStage stage : {gfx::ShaderStage::Vertex, gfx::ShaderStage::Pixel}) {
            cmd->BindConstantBuffer(stage, 0, cb_);
            if (meshCb_ != gfx::BufferHandle::Invalid)
                cmd->BindConstantBuffer(stage, 1, meshCb_);
        }
        // A billboard's maps, the gradient last; the fresnel is a mesh's.
        for (u32 slot = 0; slot < D2rFxMaterial::Fresnel; ++slot) {
            gfx::TextureHandle tex = st->slots[slot] != 0 ? init.assets->TextureOf(st->slots[slot])
                                                          : gfx::TextureHandle::Invalid;
            if (tex == gfx::TextureHandle::Invalid)
                tex = defaults.White;
            cmd->BindShaderResource(gfx::ShaderStage::Pixel, slot, tex);
        }
        cmd->BindShaderResource(gfx::ShaderStage::Pixel, 8, soft ? frame.sceneDepth : defaults.White);
        cmd->BindShaderResource(gfx::ShaderStage::Pixel, 9, defaults.White);
        BindExtraMaps(cmd, *st, init);
        cmd->BindSampler(gfx::ShaderStage::Pixel, 0, wrap);
        cmd->BindSampler(gfx::ShaderStage::Pixel, 1, clamp);
        cmd->DrawIndexed(d.indexCount, streams.baseIndex + d.indexFirst, static_cast<i32>(streams.baseVertex));
    }
}

} // namespace whiteout::flakes::renderer::corn_effects

namespace whiteout::flakes::renderer::corn_effects {

void D2rFxDraw::DrawMeshes(const CornEffectsGfxBackend& backend, const CornEffectsFrameInputs& frame,
                           const CornEffectsGfxBackend::Init& init, CornEffectsMeshProvider& meshes) {
    gfx::IGFXDevice* device = init.device;
    gfx::IGFXCommandList* cmd = frame.cmd;
    if (meshCb_ == gfx::BufferHandle::Invalid)
        return;
    const auto& defaults = init.textures->GetDefaults();
    const gfx::SamplerHandle wrap = init.samplers->WrapVariant(assets::kSamplerWrapBitsMask);
    const gfx::SamplerHandle clamp = init.samplers->WrapVariant(assets::WrapMode::ClampClamp);
    const Vector3f eye = EyeOf(frame.view);
    const Vector4f depthAxis = DepthCopyViewAxis(frame.view, frame.projection, eye);
    // The models' own inspection key (D2rViewerLightRig), its radiance over pi
    // as a Lambert surface returns it.
    const Vector3f forward{frame.view.data[0][2], frame.view.data[1][2], frame.view.data[2][2]};
    const auto rig = profiles::diablo2r::D2rViewerLightRig(eye, {eye.x + forward.x, eye.y + forward.y, eye.z + forward.z});
    constexpr f32 kInvPi = 0.31830988618f;
    const Vector4f pivot = backend.InstancePivot();

    for (const auto& md : backend.Pending().d2rMeshes) {
        const CornEffectsGfxBackend::D2rFxState* st = backend.D2rState(md.layerIdx, md.rendererIdx);
        if (!st)
            continue;
        const D2rFxMaterial& m = st->material;
        Model* model = ModelOf(device, std::string(backend.MeshPath(md.layerIdx, md.rendererIdx)), meshes);
        if (!model)
            continue;
        // An animated instance: its pose this frame, from its birth.
        Anim* anim = m.animated && model->skinVb != gfx::BufferHandle::Invalid
                         ? AnimOf(m.animSkeleton, m.animFile, meshes)
                         : nullptr;
        bool skinned = false;
        if (anim) {
            f32 t = md.animTime * m.animSpeed;
            const bool looping = m.animLoops == 0;
            if (anim->duration > 0.0f && !looping && t >= anim->duration * static_cast<f32>(m.animLoops))
                t = anim->duration;
            else if (anim->duration > 0.0f)
                t = std::fmod(t, anim->duration);
            skinned = FillBones(device, *anim, std::string(backend.MeshPath(md.layerIdx, md.rendererIdx)), *model, t,
                                looping);
        }
        const gfx::PipelineHandle pso = MeshPipeline(device, m.mode, m.backfaceCulling, m.liquid, skinned, frame);
        if (pso == gfx::PipelineHandle::Invalid)
            continue;
        const bool standard = m.meshKind == D2rFxMaterial::MeshKind::Standard;
        const bool soft = m.soft && frame.sceneDepth != gfx::TextureHandle::Invalid;
        const gfx::TextureHandle displacement = MapOf(*st, D2rFxMaterial::Displacement, init, gfx::TextureHandle::Invalid);
        const bool displaced = m.displacement && displacement != gfx::TextureHandle::Invalid;
        cmd->BindPipeline(pso);
        cmd->BindVertexBuffer(0, model->vb, sizeof(D2rFxMeshVertex));
        if (skinned) {
            cmd->BindVertexBuffer(1, model->skinVb, sizeof(D2rFxSkinVertex));
            cmd->BindConstantBuffer(gfx::ShaderStage::Vertex, 4, bonesCb_);
        }
        cmd->BindIndexBuffer(model->ib, gfx::Format::R32_UINT);
        for (Model::Group& g : model->groups) {
            if (auto* c = static_cast<D2rFxDrawCb*>(device->MapBuffer(cb_))) {
                FillDrawCb(*c, m, backend, frame, depthAxis, soft);
                c->fresnel[0] = m.fresnel && !m.diffuse;
                c->fresnel[1] = static_cast<i32>(m.fresnelOp);
                c->fresnel[2] = m.fresnelToColor;
                c->fresnel[3] = m.fresnelToAlpha;
                c->shading[0] = m.fresnelDoubleSided;
                c->shading[1] = standard;
                c->shading[2] = 1;
                c->eye = {eye.x, eye.y, eye.z, 1.0f};
                c->keyDir = {rig.keyDir.x, rig.keyDir.y, rig.keyDir.z, 0.0f};
                c->keyColor = {rig.keyColor.x * kInvPi, rig.keyColor.y * kInvPi, rig.keyColor.z * kInvPi, 0.3f};
                if (m.lit && MapOf(*st, D2rFxMaterial::LitNormal, init, gfx::TextureHandle::Invalid) !=
                                 gfx::TextureHandle::Invalid)
                    c->lighting[0] = 2;
                device->UnmapBuffer(cb_);
            }
            if (auto* c = static_cast<D2rFxMeshDrawCb*>(device->MapBuffer(meshCb_))) {
                c->modelToSim = md.modelToSim.transpose();
                c->pivot = pivot;
                c->color = md.color;
                const D2rFxVertex& in = md.inputs;
                c->baseST = in.baseST;
                c->blendST = in.blendST;
                c->bmaskST = in.blendMaskST;
                c->amaskST = in.alphaMaskST;
                c->contrib = in.contrib;
                c->distBST = in.distortBlendST;
                c->distMST = in.distortMaskST;
                c->cursors = in.cursors;
                c->dissolST = in.dissolveST;
                c->misc = in.misc;
                c->flags = {model->colored ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f};
                c->displaceST = md.displaceST;
                c->displace = {md.displaceDistance, displaced ? 1.0f : 0.0f, 0.0f, 0.0f};
                device->UnmapBuffer(meshCb_);
            }
            for (const gfx::ShaderStage stage : {gfx::ShaderStage::Vertex, gfx::ShaderStage::Pixel}) {
                cmd->BindConstantBuffer(stage, 0, cb_);
                cmd->BindConstantBuffer(stage, 1, meshCb_);
            }
            if (standard && !g.albedoTried) {
                g.albedoTried = true;
                if (!g.albedo.empty() && init.slotAcquire)
                    g.albedoSlot = init.slotAcquire(g.albedo.starts_with("data/") ? "data:" + g.albedo : g.albedo, false);
            }
            for (u32 slot = 0; slot <= D2rFxMaterial::Fresnel; ++slot) {
                std::uint32_t id = st->slots[slot];
                if (standard && slot == D2rFxMaterial::Base)
                    id = g.albedoSlot;
                gfx::TextureHandle tex = id != 0 ? init.assets->TextureOf(id) : gfx::TextureHandle::Invalid;
                if (tex == gfx::TextureHandle::Invalid)
                    tex = defaults.White;
                // The fresnel gradient sits after the scene's depth.
                cmd->BindShaderResource(gfx::ShaderStage::Pixel, slot == D2rFxMaterial::Fresnel ? 9 : slot, tex);
            }
            cmd->BindShaderResource(gfx::ShaderStage::Pixel, 8, soft ? frame.sceneDepth : defaults.White);
            BindExtraMaps(cmd, *st, init);
            cmd->BindShaderResource(gfx::ShaderStage::Vertex, 11, displaced ? displacement : defaults.Black);
            cmd->BindSampler(gfx::ShaderStage::Pixel, 0, wrap);
            cmd->BindSampler(gfx::ShaderStage::Pixel, 1, clamp);
            cmd->DrawIndexed(g.indexCount, g.firstIndex, 0);
        }
    }
}

} // namespace whiteout::flakes::renderer::corn_effects
