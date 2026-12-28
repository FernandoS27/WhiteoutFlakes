#include "renderer/profiles/overwatch/ow_game_gbuffer.h"

#include "io/ow/ow_material.h"
#include "renderer/types.h" // BoneVertex

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <cstring>

namespace whiteout::flakes::renderer::profiles::overwatch {

namespace ow = ::whiteout::models::ow;

using BF = gfx::BlendFactor;
using Stage = gfx::ShaderStage;

namespace {

constexpr u32 kMaxBones = 256;
constexpr u32 kZeroBytes = 64 * 1024;
/// What a register's constants are made up to: some programs index theirs.
constexpr usize kMinConstantBytes = 4096;

using Group = ow::ShaderGroup;

/// The client's fixed samplers, by register; the rest repeat both ways, and
/// filter as ours does: the client has it from its settings.
std::array<gfx::NativeSampler, 39> Samplers(u32 anisotropy) {
    using A = gfx::NativeAddress;
    std::array<gfx::NativeSampler, 39> out;
    for (u32 i = 0; i < out.size(); ++i)
        out[i] = {.reg = i, .anisotropy = anisotropy};
    const auto set = [&](u32 reg, A u, A v) { out[reg] = {reg, u, v}; };
    set(2, A::Clamp, A::Clamp);
    set(7, A::Border, A::Border);
    set(8, A::Border, A::Clamp);
    set(10, A::Border, A::Wrap);
    set(11, A::Clamp, A::Border);
    set(12, A::Clamp, A::Clamp);
    set(13, A::Clamp, A::Mirror);
    set(14, A::Clamp, A::Wrap);
    set(15, A::Mirror, A::Border);
    set(17, A::Mirror, A::Mirror);
    set(18, A::Mirror, A::Wrap);
    set(19, A::Wrap, A::Border);
    set(20, A::Wrap, A::Clamp);
    set(21, A::Wrap, A::Mirror);
    set(25, A::Clamp, A::Clamp);
    return out;
}

gfx::NativeShape ShapeOf(ow::ShaderReflection::Shape shape) {
    using S = ow::ShaderReflection::Shape;
    using N = gfx::NativeShape;
    switch (shape) {
    case S::Buffer:
        return N::Buffer;
    case S::Line:
        return N::Line;
    case S::Volume:
        return N::Volume;
    case S::Cube:
        return N::Cube;
    case S::Planes:
        return N::Planes;
    case S::Cubes:
        return N::Cubes;
    case S::RawBuffer:
        return N::RawBuffer;
    case S::Plane:
        break;
    }
    return N::Plane;
}

void SetDecalBlend(gfx::GraphicsPipelineDesc& desc, u32 flags) {
    const auto on = [&](u32 bit, u32 channels) { return (flags & bit) != 0 ? channels : 0u; };
    desc.independentBlend = true;
    // Twice the product: a grey of a half leaves the colour as it is.
    desc.blend = (flags & Group::kDecalMultiplies) != 0 ? OwBlend(BF::DstColor, BF::SrcColor, 7)
                                                      : OwBlend(BF::SrcAlpha, BF::InvSrcAlpha, on(Group::kDecalColor, 7));
    desc.extraBlend[0] = (flags & Group::kDecalBlendsOcclusion) != 0
                             ? OwBlend(BF::SrcAlpha, BF::InvSrcAlpha, on(Group::kDecalOcclusion, 2))
                             : OwBlend(BF::DstColor, BF::Zero, on(Group::kDecalOcclusion, 2));
    desc.extraBlend[1] = OwBlend(BF::SrcAlpha, BF::InvSrcAlpha, on(Group::kDecalNormal, 3));
    desc.extraBlend[2] =
        OwBlend(BF::SrcAlpha, BF::InvSrcAlpha,
             on(Group::kDecalReflectance, 1) | on(Group::kDecalEmission, 2) | on(Group::kDecalRoughness, 4));
}

/// Over the lit scene, in the order the client asks.
gfx::BlendDesc OverScene(u32 flags) {
    if ((flags & Group::kAlpha) != 0)
        return OwBlend(BF::SrcAlpha, BF::InvSrcAlpha, 7);
    if ((flags & Group::kAdditive) != 0)
        return OwBlend(BF::One, BF::One, 7);
    if ((flags & Group::kPremultiplied) != 0)
        return OwBlend(BF::One, BF::InvSrcAlpha, 7);
    if ((flags & Group::kTwoColors) != 0)
        return OwBlend(BF::One, BF::SecondOutput, 7);
    return {};
}

/// The base stream's @p input, as the game's vertices have it.
struct Input {
    core::VertexSemantic semantic;
    u8 index = 0;
    gfx::Format format = gfx::Format::Unknown; ///< The attribute's own.
    u16 offset = 0;                            ///< Into the attribute.
};
bool BaseInput(const ow::ShaderSignature::Element& input, Input& out) {
    using VS = core::VertexSemantic;
    const std::string& name = input.name;
    if (name == "TEXCOORD" && input.index < 3) {
        // The second and the third share one attribute.
        const bool first = input.index == 0;
        out = {VS::TexCoord, static_cast<u8>(first ? 0 : 1), gfx::Format::R32G32_FLOAT,
               static_cast<u16>(input.index == 2 ? 8 : 0)};
        return true;
    }
    if (input.index != 0)
        return false;
    if (name == "POSITION")
        out = {VS::Position};
    else if (name == "NORMAL")
        out = {VS::Normal};
    else if (name == "TANGENT")
        out = {VS::Tangent};
    else if (name == "COLOR")
        out = {VS::Color};
    else
        return false;
    return true;
}

template <typename T>
bool Write(gfx::IGFXDevice& device, gfx::BufferHandle buffer, const T& value) {
    void* p = device.MapBuffer(buffer);
    if (!p)
        return false;
    std::memcpy(p, &value, sizeof(T));
    device.UnmapBuffer(buffer);
    return true;
}

void Drop(gfx::IGFXDevice& device, gfx::BufferHandle& b) {
    if (b != gfx::BufferHandle::Invalid)
        device.Destroy(b);
    b = gfx::BufferHandle::Invalid;
}

void Drop(gfx::IGFXDevice& device, gfx::TextureHandle& t) {
    if (t != gfx::TextureHandle::Invalid)
        device.Destroy(t);
    t = gfx::TextureHandle::Invalid;
}

} // namespace

void OwGameGBuffer::DestroyTargets(gfx::IGFXDevice& device) {
    for (gfx::TextureHandle& t : targets_)
        Drop(device, t);
    Drop(device, decalTarget_);
    width_ = height_ = 0;
}

void OwGameGBuffer::DropPipelines(gfx::IGFXDevice& device) {
    for (auto& [key, pso] : psos_)
        if (pso != gfx::PipelineHandle::Invalid)
            device.Destroy(pso);
    psos_.clear();
}

void OwGameGBuffer::ReleaseGpu(gfx::IGFXDevice& device) {
    DestroyTargets(device);
    DropPipelines(device);
    for (gfx::PipelineHandle* pso : {&decalsPso_, &resolvePso_}) {
        if (*pso != gfx::PipelineHandle::Invalid)
            device.Destroy(*pso);
        *pso = gfx::PipelineHandle::Invalid;
    }
    for (auto& [guid, shader] : shaders_)
        if (shader != gfx::ShaderHandle::Invalid)
            device.Destroy(shader);
    shaders_.clear();
    for (auto& [game, material] : materials_) {
        Drop(device, material.constants);
        Drop(device, material.runtime);
    }
    materials_.clear();
    for (gfx::BufferHandle* b : {&camera_, &frame_, &object_, &bones_, &zeros_})
        Drop(device, *b);
    layout_ = gfx::NativeLayoutHandle::Invalid;
    vsScreen_ = psDecals_ = psResolve_ = gfx::ShaderHandle::Invalid;
}

bool OwGameGBuffer::Prepare(gfx::IGFXDevice& device, i32 width, i32 height, u32 anisotropy) {
    if (!Runs(device) || width <= 0 || height <= 0)
        return false;
    if (layout_ == gfx::NativeLayoutHandle::Invalid || anisotropy_ != anisotropy) {
        // The pipelines hold the layout they were made with.
        DropPipelines(device);
        layout_ = device.NativeDxil()->CreateStagedLayout(Samplers(anisotropy));
        anisotropy_ = anisotropy;
    }
    if (camera_ == gfx::BufferHandle::Invalid) {
        const auto constants = [&](usize size) {
            return device.CreateBuffer(
                {.size = size, .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable});
        };
        camera_ = constants(sizeof(OwGameCamera));
        frame_ = constants(sizeof(OwGameFrame));
        object_ = constants(sizeof(OwGameObject));
        // One map per draw, so the ring needs room for a busy frame.
        bones_ = device.CreateBuffer({.size = kMaxBones * sizeof(OwGameBone(Matrix44f{})),
                                      .usage = gfx::BufferUsage::ShaderResource | gfx::BufferUsage::CpuWritable,
                                      .ringSlotsHint = 1024});
        const std::vector<u8> zeros(kZeroBytes, 0);
        zeros_ = device.CreateBuffer({.size = zeros.size(), .usage = gfx::BufferUsage::Constant}, zeros.data());
    }
    if (layout_ == gfx::NativeLayoutHandle::Invalid)
        return false;
    if (width_ != width || height_ != height) {
        DestroyTargets(device);
        for (u32 i = 0; i < kTargets; ++i)
            targets_[i] = device.CreateColorTarget(width, height, kFormats[i]);
        decalTarget_ = device.CreateColorTarget(width, height, kDecalFormat);
        if (decalTarget_ == gfx::TextureHandle::Invalid ||
            std::ranges::find(targets_, gfx::TextureHandle::Invalid) != targets_.end()) {
            DestroyTargets(device);
            return false;
        }
        width_ = width;
        height_ = height;
    }
    DropDeadMaterials(device);
    return true;
}

void OwGameGBuffer::CoverTargets(gfx::IGFXDevice& device) const {
    auto* cmd = device.GetImmediateContext();
    cmd->SetViewport({0.0f, 0.0f, static_cast<f32>(width_), static_cast<f32>(height_), 0.0f, 1.0f});
    cmd->SetScissor({0, 0, width_, height_});
}

void OwGameGBuffer::BeginSolids(gfx::IGFXDevice& device, gfx::TextureHandle depth) {
    decals_ = false;
    // Where nothing is, all is far away, for what fades before what lies behind it.
    static constexpr f32 kClear[kTargets][4] = {{}, {}, {0.0f, 0.0f, 60000.0f, 0.0f}, {}};
    device.GetImmediateContext()->BeginRenderPass(targets_.data(), kTargets, depth, kClear, 1.0f, 0);
    CoverTargets(device);
}

void OwGameGBuffer::BeginDecals(gfx::IGFXDevice& device, gfx::TextureHandle depth) {
    auto* cmd = device.GetImmediateContext();
    if (decalsPso_ == gfx::PipelineHandle::Invalid) {
        gfx::GraphicsPipelineDesc desc{};
        desc.vs = vsScreen_;
        desc.ps = psDecals_;
        desc.rasterizer.cull = gfx::CullMode::None;
        desc.depthStencil.depthTest = desc.depthStencil.depthWrite = false;
        desc.rtvFormat = kDecalFormat;
        desc.dsvFormat = gfx::Format::Unknown;
        decalsPso_ = device.CreateGraphicsPipeline(desc);
    }
    static constexpr f32 kClear[4] = {};
    cmd->BeginRenderPass(decalTarget_, gfx::TextureHandle::Invalid, kClear, 1.0f, 0);
    CoverTargets(device);
    FullScreen(device, decalsPso_, std::span(targets_).first(3));
    cmd->EndRenderPass();

    decals_ = true;
    const std::array over{targets_[0], targets_[1], targets_[2], decalTarget_};
    cmd->BeginRenderPassLoadMrt(over.data(), static_cast<u32>(over.size()), depth, true);
    CoverTargets(device);
}

void OwGameGBuffer::Resolve(gfx::IGFXDevice& device) {
    if (resolvePso_ == gfx::PipelineHandle::Invalid) {
        gfx::GraphicsPipelineDesc desc{};
        desc.vs = vsScreen_;
        desc.ps = psResolve_;
        desc.rasterizer.cull = gfx::CullMode::None;
        desc.depthStencil.depthTest = desc.depthStencil.depthWrite = false;
        desc.rtvFormat = OwGBuffer::kFormats[0];
        for (u32 i = 1; i < OwGBuffer::kTargets; ++i)
            desc.extraRtvFormats[i - 1] = OwGBuffer::kFormats[i];
        desc.extraRtvCount = OwGBuffer::kTargets - 1;
        desc.extraColorWrite = true;
        desc.dsvFormat = OwGBuffer::kDepthFormat;
        resolvePso_ = device.CreateGraphicsPipeline(desc);
    }
    const std::array from{targets_[0], targets_[1], targets_[2], targets_[3], decalTarget_};
    FullScreen(device, resolvePso_, from);
}

void OwGameGBuffer::FullScreen(gfx::IGFXDevice& device, gfx::PipelineHandle pso,
                               std::span<const gfx::TextureHandle> textures) {
    if (pso == gfx::PipelineHandle::Invalid)
        return;
    auto* cmd = device.GetImmediateContext();
    cmd->BindPipeline(pso);
    for (u32 i = 0; i < textures.size(); ++i)
        cmd->BindShaderResource(Stage::Pixel, i, textures[i]);
    cmd->Draw(3);
    // The next pass may draw into them.
    for (u32 i = 0; i < textures.size(); ++i)
        cmd->BindShaderResource(Stage::Pixel, i, gfx::TextureHandle::Invalid);
}

void OwGameGBuffer::SetView(gfx::IGFXDevice& device, const OwGameView& view) {
    view_ = view;
    Write(device, camera_, BuildOwGameCamera(view));
    Write(device, frame_, BuildOwGameFrame(view));
}

void OwGameGBuffer::DropDeadMaterials(gfx::IGFXDevice& device) {
    for (auto it = materials_.begin(); it != materials_.end();) {
        if (!it->second.of.expired()) {
            ++it;
            continue;
        }
        Drop(device, it->second.constants);
        Drop(device, it->second.runtime);
        it = materials_.erase(it);
    }
}

const OwGameGBuffer::Material& OwGameGBuffer::MaterialOf(gfx::IGFXDevice& device,
                                                         const std::shared_ptr<const io::OwGameMaterial>& game) {
    Material& m = materials_[game.get()];
    if (!m.of.expired())
        return m;
    // New, or another one where a dead one was.
    Drop(device, m.constants);
    Drop(device, m.runtime);
    m.of = game;
    const ow::MaterialData& data = game->material->data;
    const std::array<const io::OwGameCode*, 3> codes{&game->program->pixel, &game->program->vertex,
                                                     &game->program->skinned};
    std::vector<u8> bytes;
    for (u32 c = 0; c < codes.size(); ++c) {
        const OwGameBlocks blocks = OwGameMaterialBlocks(codes[c]->reads, data, c == kPixel);
        for (u32 reg = 0; reg < blocks.size(); ++reg) {
            m.offsets[c][reg] = Material::kNone;
            if (blocks[reg].empty())
                continue;
            m.offsets[c][reg] = static_cast<u32>(bytes.size());
            const usize size = std::max(blocks[reg].size(), kMinConstantBytes);
            bytes.insert(bytes.end(), blocks[reg].begin(), blocks[reg].end());
            bytes.resize(m.offsets[c][reg] + (size + 255) / 256 * 256, 0);
        }
    }
    if (!bytes.empty())
        m.constants =
            device.CreateBuffer({.size = bytes.size(), .usage = gfx::BufferUsage::Constant}, bytes.data());
    if (const std::vector<Vector4f> rows = OwGameRuntimeRows(data); !rows.empty())
        m.runtime = device.CreateBuffer(
            {.size = rows.size() * sizeof(Vector4f), .usage = gfx::BufferUsage::ShaderResource}, rows.data());
    return m;
}

gfx::ShaderHandle OwGameGBuffer::ShaderOf(gfx::IGFXDevice& device, Stage stage, const io::OwGameCode& code) {
    const auto [it, fresh] = shaders_.try_emplace(code.shader, gfx::ShaderHandle::Invalid);
    if (fresh)
        it->second = device.CreateShader(stage, code.code.data(), code.code.size());
    return it->second;
}

gfx::PipelineHandle OwGameGBuffer::PipelineOf(gfx::IGFXDevice& device, const Surface& surface,
                                              const io::OwGameCode& vertex,
                                              const OwGBuffer::SceneTarget* scene, const char*& why) {
    using Pass = io::OwGameProgram::Pass;
    const io::OwGameProgram& program = *(*surface.game)->program;
    PsoKey key{.vs = vertex.shader,
               .ps = program.pixel.shader,
               .layoutId = surface.layoutId,
               .twoSided = surface.twoSided,
               .pass = scene ? Pass::Forward : decals_ ? Pass::Decal : Pass::Solid,
               .blend = program.flags & (scene ? Group::kOver : decals_ ? Group::kDecalChanges : 0)};
    if (scene)
        key.scene = {scene->color, scene->extra[0], scene->extra[1], scene->extra[2], scene->depth};
    if (const auto it = psos_.find(key); it != psos_.end())
        return it->second;

    using Component = ow::ShaderSignature::Component;
    const auto& outputs = program.pixel.signature.outputs;
    if (!scene && (outputs.size() < kTargets ||
                   outputs[kTargets - 1].component != (decals_ ? Component::Float : Component::Uint))) {
        why = "its pixel program's outputs are not those of this pass";
        return gfx::PipelineHandle::Invalid;
    }
    std::vector<gfx::InputElement> elements;
    for (const ow::ShaderSignature::Element& input : vertex.signature.inputs) {
        if (input.name.starts_with("SV_"))
            continue;
        if (input.name.starts_with("BLENDWEIGHT") && input.index == 0) {
            elements.push_back({input.name.c_str(), 0, gfx::Format::R8G8B8A8_UNORM, offsetof(BoneVertex, weights), 1});
            continue;
        }
        if (input.name == "BLENDINDICES" && input.index == 0) {
            elements.push_back({input.name.c_str(), 0, gfx::Format::R8G8B8A8_UINT, offsetof(BoneVertex, indices), 1});
            continue;
        }
        Input from;
        const core::VertexAttribute* attribute = nullptr;
        if (BaseInput(input, from))
            for (const core::VertexAttribute& a : surface.attributes)
                if (a.semantic == from.semantic && a.semanticIndex == from.index)
                    attribute = &a;
        if (attribute) {
            elements.push_back({input.name.c_str(), input.index,
                                from.format != gfx::Format::Unknown ? from.format : attribute->format,
                                u32{attribute->offset} + from.offset, 0});
            continue;
        }
        // Nothing is bound there, which reads zeros.
        elements.push_back({input.name.c_str(), input.index,
                            input.component == Component::Float ? gfx::Format::R32G32B32A32_FLOAT
                                                                : gfx::Format::R32_UINT,
                            0, 2});
    }

    gfx::GraphicsPipelineDesc desc{};
    desc.vs = ShaderOf(device, Stage::Vertex, vertex);
    desc.ps = ShaderOf(device, Stage::Pixel, program.pixel);
    if (desc.vs == gfx::ShaderHandle::Invalid || desc.ps == gfx::ShaderHandle::Invalid) {
        why = "the device refuses its programs";
        return gfx::PipelineHandle::Invalid;
    }
    desc.inputLayout = elements;
    desc.inputSlotStrides[0] = surface.stride;
    desc.inputSlotStrides[1] = sizeof(BoneVertex);
    desc.topology = gfx::PrimitiveTopology::TriangleList;
    desc.rasterizer.cull = surface.twoSided ? gfx::CullMode::None : gfx::CullMode::Back;
    desc.rasterizer.frontCCW = true;
    desc.depthStencil.depthTest = true;
    desc.depthStencil.depthCompare = gfx::CompareOp::LessEqual;
    if (scene) {
        desc.blend = OverScene(program.flags);
        desc.depthStencil.depthWrite = !desc.blend.enable;
        desc.rtvFormat = scene->color;
        std::ranges::copy(scene->extra, desc.extraRtvFormats);
        // A second colour is the first target's, and there can be no second target.
        desc.extraRtvCount = (program.flags & Group::kTwoColors) != 0 ? 0 : scene->extraCount;
        desc.extraColorWrite = false;
        desc.dsvFormat = scene->depth;
    } else {
        desc.depthStencil.depthWrite = !decals_;
        desc.rtvFormat = kFormats[0];
        for (u32 i = 1; i < kTargets; ++i)
            desc.extraRtvFormats[i - 1] = kFormats[i];
        desc.extraRtvCount = kTargets - 1;
        desc.extraColorWrite = true;
        desc.dsvFormat = OwGBuffer::kDepthFormat;
        if (decals_) {
            desc.extraRtvFormats[kTargets - 2] = kDecalFormat;
            SetDecalBlend(desc, program.flags);
        }
    }
    const gfx::PipelineHandle pso = device.NativeDxil()->CreateStagedPipeline(desc, layout_);
    if (pso == gfx::PipelineHandle::Invalid)
        why = "the device makes no pipeline of its programs";
    else
        psos_.emplace(key, pso);
    return pso;
}

bool OwGameGBuffer::Draw(gfx::IGFXDevice& device, const Surface& surface, const OwGBuffer::SceneTarget* scene) {
    if (!surface.game || !*surface.game)
        return false;
    const io::OwGameMaterial& game = **surface.game;
    const io::OwGameProgram& program = *game.program;
    if (refused_.contains(program.group))
        return false;
    const bool skinned = surface.boneVb != gfx::BufferHandle::Invalid;
    const io::OwGameCode& vertex = skinned ? program.skinned : program.vertex;
    const char* why = "it has no program for vertices that follow bones";
    const gfx::PipelineHandle pso =
        vertex ? PipelineOf(device, surface, vertex, scene, why) : gfx::PipelineHandle::Invalid;
    if (pso == gfx::PipelineHandle::Invalid) {
        std::fprintf(stderr, "[ow] shader group %016llx is drawn by our shaders: %s\n",
                     static_cast<unsigned long long>(program.group), why);
        refused_.insert(program.group);
        return false;
    }

    auto* cmd = device.GetImmediateContext();
    auto* native = cmd->NativeDxil();
    const Material& material = MaterialOf(device, *surface.game);
    Write(device, object_, BuildOwGameObject(view_, surface.world));
    if (skinned) {
        if (auto* rows = static_cast<Vector4f*>(device.MapBuffer(bones_))) {
            for (usize b = 0; b < std::min<usize>(surface.palette.size(), kMaxBones); ++b) {
                const auto bone = OwGameBone(surface.palette[b]);
                std::ranges::copy(bone, rows + b * bone.size());
            }
            device.UnmapBuffer(bones_);
        }
    }

    native->Reset();
    for (const Stage stage : {Stage::Vertex, Stage::Pixel}) {
        const auto& offsets = material.offsets[stage == Stage::Pixel ? kPixel : skinned ? kSkinned : kVertex];
        for (u32 reg = 0; reg < kOwGameConstantRegs; ++reg) {
            if (offsets[reg] != Material::kNone)
                native->SetStageConstants(stage, reg, material.constants, offsets[reg]);
            else
                native->SetStageConstants(stage, reg, zeros_);
        }
        native->SetStageConstants(stage, kOwGameObjectReg, object_);
        native->SetStageConstants(stage, kOwGameCameraReg, camera_);
        native->SetStageConstants(stage, kOwGameFrameReg, frame_);
    }
    // The two stages share the table, and where both have a register the pixel
    // program's shape stands.
    for (const io::OwGameCode* code : {&vertex, &program.pixel})
        for (const ow::ShaderReflection::Texture& read : code->reads.textures) {
            if (!read.reg)
                continue;
            // Over the scene, two of the targets it was drawn into: they have its depth.
            if (scene && (*read.reg == 2 || *read.reg == 3)) {
                native->SetStagedTexture(*read.reg, ShapeOf(read.shape), targets_[*read.reg]);
                continue;
            }
            const auto bound =
                std::ranges::find(surface.textures, *read.reg, &std::pair<u32, gfx::TextureHandle>::first);
            native->SetStagedTexture(*read.reg, ShapeOf(read.shape),
                                     bound != surface.textures.end() ? bound->second : gfx::TextureHandle::Invalid);
        }
    if (skinned)
        native->SetStagedBuffer(kOwGameBonesReg, bones_);
    if (material.runtime != gfx::BufferHandle::Invalid)
        native->SetStagedBuffer(kOwGameRuntimeReg, material.runtime);

    cmd->BindPipeline(pso);
    cmd->BindVertexBuffer(0, surface.vb, surface.stride);
    cmd->BindVertexBuffer(1, surface.boneVb, sizeof(BoneVertex));
    cmd->BindVertexBuffer(2, gfx::BufferHandle::Invalid, 0);
    cmd->BindIndexBuffer(surface.ib, gfx::Format::R32_UINT);
    cmd->DrawIndexed(surface.indexCount);
    return true;
}

} // namespace whiteout::flakes::renderer::profiles::overwatch
