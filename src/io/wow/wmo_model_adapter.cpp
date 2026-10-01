#include "io/wow/wmo_model_adapter.h"

#include "io/m2/m2_model_adapter.h"
#include "renderer/profiles/wow/m2_shader_select.h"

#include <whiteout/models/m2/parser.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <unordered_map>

namespace whiteout::flakes::io {

namespace wmo = ::whiteout::models::wow::wmo;
using renderer::model::MeshData;
using renderer::model::TextureData;
using renderer::model::VertexAttribute;
using renderer::model::VertexSemantic;

namespace {

std::vector<VertexAttribute> DescribeWmoVertex() {
    return {
        {VertexSemantic::Position, 0, gfx::Format::R32G32B32_FLOAT, offsetof(WmoVertex, position)},
        {VertexSemantic::Normal, 0, gfx::Format::R32G32B32_FLOAT, offsetof(WmoVertex, normal)},
        {VertexSemantic::TexCoord, 0, gfx::Format::R32G32_FLOAT, offsetof(WmoVertex, uv) + 0},
        {VertexSemantic::TexCoord, 1, gfx::Format::R32G32_FLOAT, offsetof(WmoVertex, uv) + 8},
        {VertexSemantic::TexCoord, 2, gfx::Format::R32G32_FLOAT, offsetof(WmoVertex, uv) + 16},
        {VertexSemantic::TexCoord, 3, gfx::Format::R32G32_FLOAT, offsetof(WmoVertex, uv) + 24},
        {VertexSemantic::Color, 0, gfx::Format::R8G8B8A8_UNORM, offsetof(WmoVertex, color0)},
        {VertexSemantic::Color, 1, gfx::Format::R8G8B8A8_UNORM, offsetof(WmoVertex, color1)},
        {VertexSemantic::Color, 2, gfx::Format::R8G8B8A8_UNORM, offsetof(WmoVertex, color2)},
    };
}

std::vector<VertexAttribute> DescribeWmoLiquidVertex() {
    return {
        {VertexSemantic::Position, 0, gfx::Format::R32G32B32_FLOAT,
         offsetof(WmoLiquidVertex, position)},
        {VertexSemantic::Color, 0, gfx::Format::R8G8B8A8_UNORM, offsetof(WmoLiquidVertex, color)},
        {VertexSemantic::TexCoord, 0, gfx::Format::R32G32_FLOAT, offsetof(WmoLiquidVertex, uv)},
        {VertexSemantic::TexCoord, 1, gfx::Format::R32G32_FLOAT,
         offsetof(WmoLiquidVertex, colorWeight)},
    };
}

std::vector<VertexAttribute> DescribeWmoDetailVertex() {
    return {
        {VertexSemantic::Position, 0, gfx::Format::R32G32B32_FLOAT,
         offsetof(WmoDetailVertex, position)},
        {VertexSemantic::TexCoord, 0, gfx::Format::R32G32_FLOAT, offsetof(WmoDetailVertex, uv0)},
        {VertexSemantic::TexCoord, 1, gfx::Format::R32G32_FLOAT, offsetof(WmoDetailVertex, sway)},
        {VertexSemantic::TexCoord, 2, gfx::Format::R32G32_FLOAT, offsetof(WmoDetailVertex, uv1)},
    };
}

// The instance record, as the VS reads it (RE_DETAIL_DOODAD_DRAW §3.2).
std::vector<VertexAttribute> DescribeWmoDetailInstance() {
    using Inst = wmo::DetailDoodadInstance;
    return {
        {VertexSemantic::Normal, 0, gfx::Format::R8G8B8A8_UNORM, offsetof(Inst, normal)},
        {VertexSemantic::Color, 1, gfx::Format::R8G8B8A8_UNORM, offsetof(Inst, color)},
        {VertexSemantic::TexCoord, 3, gfx::Format::R32G32B32_FLOAT, offsetof(Inst, position)},
        {VertexSemantic::TexCoord, 4, gfx::Format::R8G8B8A8_UNORM, offsetof(Inst, axis)},
        {VertexSemantic::TexCoord, 5, gfx::Format::R8G8B8A8_UNORM, offsetof(Inst, scale)},
    };
}

// A detail doodad kind's model (`CDetailDoodadModel`): its first skin in bind
// pose as format 19, the two textures the draw binds and the mode its first
// batch's material draws in.
struct DetailModel {
    std::vector<WmoDetailVertex> vertices;
    std::vector<u32> indices;
    std::array<u32, 2> textures{}; ///< FileDataIDs; [1] 0 for white
    u8 mode = 0;
    f32 radius = 0.0f;
};

std::optional<DetailModel> LoadDetailModel(IContentProvider& provider, u32 fileId,
                                           f32 swayAmplitude) {
    const auto bytes = provider.ReadFile(ContentRef::FromFileId(fileId));
    if (!bytes || bytes->empty())
        return std::nullopt;
    ContentProviderCascFs fs(&provider);
    ::whiteout::m2::Parser parser;
    parser.setLazyAnimations(true);
    const ::whiteout::m2::Model model = parser.parse(fs, *bytes);
    if (model.skinProfiles.empty() || model.textures.empty())
        return std::nullopt;
    const ::whiteout::m2::SkinProfile& skin = model.skinProfiles[0];
    if (skin.batches.empty() || skin.vertices.empty() || skin.indices.empty())
        return std::nullopt;
    const ::whiteout::m2::Batch& batch = skin.batches[0];
    const u32 base = ::whiteout::m2::hasFlag(model.globalFlags.value,
                                             ::whiteout::m2::GlobalFlag::PerSkinVertexBlocks)
                         ? skin.lodVertexBase
                         : 0u;

    DetailModel out;
    out.radius = model.bounding.sphereRadius;
    // The sway amplitude stays only where some vertex stands above half a yard.
    bool tall = false;
    for (const u16 v : skin.vertices) {
        if (base + v < model.vertices.size() && model.vertices[base + v].position.z > 0.5f)
            tall = true;
    }
    const f32 amplitude = tall ? swayAmplitude : 0.0f;
    // Texture 2 reads coordinate 0 when both units of the first batch do.
    const bool bothT1 =
        renderer::profiles::wow::M2VertexShaderFor(batch.textureCount, batch.shaderId) ==
        renderer::profiles::wow::M2VertexShader::Diffuse_T1_T1;
    out.vertices.reserve(skin.vertices.size());
    for (const u16 v : skin.vertices) {
        WmoDetailVertex dv;
        if (base + v < model.vertices.size()) {
            const ::whiteout::m2::Vertex& src = model.vertices[base + v];
            const f32 z = src.position.z;
            dv.position = src.position;
            dv.uv0 = src.texCoords[0];
            dv.uv1 = bothT1 ? src.texCoords[0] : src.texCoords[1];
            dv.sway = std::clamp(z * 0.66666669f, 0.0f, 1.0f) * amplitude;
            dv.height = (z > 0.0f && 1.25f / z <= 1.0f) ? 1.25f / z : 1.0f;
        }
        out.vertices.push_back(dv);
    }
    out.indices.assign(skin.indices.begin(), skin.indices.end());

    const auto textureFile = [&](u32 i) -> u32 {
        return i < model.texture_ids.size() ? model.texture_ids[i] : 0u;
    };
    out.textures[0] = textureFile(0);
    // Texture 1 where the first batch samples two, else white.
    if (batch.textureCount > 1)
        out.textures[1] =
            model.textures.size() > 1 && textureFile(1) ? textureFile(1) : textureFile(0);

    if (batch.materialIndex < model.materials.size()) {
        const ::whiteout::m2::Material& m = model.materials[batch.materialIndex];
        if (m.blendingMode == 4 || m.blendingMode == 7)
            out.mode = 2;
        else if ((m.flags & 1u) != 0 || m.blendingMode == 5 || m.blendingMode == 6)
            out.mode = 1;
    }
    return out;
}

// log2 of a ramp distance as 12.1 takes it (`CDetailDoodadModel_LoadColorRamp`).
f32 RampLog(i32 distance) {
    return std::log2(std::max(static_cast<f32>(distance), 6.1035156e-05f));
}

} // namespace

std::shared_ptr<WmoModelAdapter> WmoModelAdapter::Load(const ContentRef& ref,
                                                       std::span<const ::whiteout::u8> bytes,
                                                       IContentProvider* provider) {
    if (bytes.empty())
        return nullptr;
    // Groups by id first, whatever named the root: that is 12.1's only route,
    // and the provider resolves ids whenever it has an install behind it.
    wmo::Parser parser;
    ContentProviderCascFs byId(provider);
    std::optional<wmo::Model> model = parser.parse(byId, bytes);
    std::vector<std::string> issues = parser.getIssues();
    bool byPathFiles = false;
    const auto anyGroup = [](const wmo::Model& m) {
        return std::any_of(m.groups.begin(), m.groups.end(),
                           [](const auto& g) { return g.has_value(); });
    };
    if (model && !anyGroup(*model) && ref.IsPath()) {
        // A loose extraction has no ids to resolve: its groups sit beside it
        // under the listfile's names.
        ContentProviderPathFs byPath(provider);
        wmo::Parser pathParser;
        if (auto retry = pathParser.parse(byPath, ref.path); retry && anyGroup(*retry)) {
            model = std::move(retry);
            issues = pathParser.getIssues();
            byPathFiles = true;
        }
    }
    for (const auto& issue : issues)
        std::fprintf(stderr, "[wmo] %s\n", issue.c_str());
    if (!model) {
        std::fprintf(stderr, "[wmo] '%s' is not a root 12.1 would load\n", ref.Describe().c_str());
        return nullptr;
    }
    if (!anyGroup(*model)) {
        std::fprintf(stderr, "[wmo] no group of '%s' could be read; is a WoW CASC configured?\n",
                     ref.Describe().c_str());
        return nullptr;
    }
    // Every LOD level up front: a group switches level with the camera's
    // distance (WmoSurfaceTable::StepLod), and nothing streams.
    for (u32 lod = 1; lod <= wmo::maxLodLevel(model->root); ++lod) {
        wmo::Parser lodParser;
        if (byPathFiles) {
            ContentProviderPathFs byPath(provider);
            lodParser.loadLod(*model, lod, byPath, ref.path);
        } else {
            lodParser.loadLod(*model, lod, byId);
        }
    }
    auto adapter = std::make_shared<WmoModelAdapter>(std::move(*model));
    adapter->rootFileId_ =
        ref.IsFileId() ? ref.fileId : (provider ? provider->FileIdForPath(ref.path) : 0);
    adapter->provider_ = provider;
    return adapter;
}

WmoModelAdapter::WmoModelAdapter(wmo::Model model) : model_(std::move(model)) {}

u32 WmoModelAdapter::MaterialShader(u32 material) const {
    if (material >= model_.root.materials.size())
        return 0;
    return wmo::effectiveShader(model_.root, model_.root.materials[material]);
}

std::vector<MeshData> WmoModelAdapter::GetMeshes() {
    std::vector<MeshData> out;
    batches_.clear();
    const wmo::Root& root = model_.root;
    // LOD 0's groups, then each loaded level's: a geoset per batch per level.
    for (u32 lod = 0; lod <= model_.lodGroups.size(); ++lod) {
        const auto& groups = lod == 0 ? model_.groups : model_.lodGroups[lod - 1];
        for (u32 g = 0; g < groups.size(); ++g) {
            if (!groups[g])
                continue;
            const wmo::Group& group = *groups[g];
            if (!wmo::groupDraws(root, group) || group.positions.empty())
                continue;
            const wmo::VertexColors colors = wmo::vertexColors(root, group);
            const std::size_t vertexCount = group.positions.size();

            // One mesh from an index range: the vertices it reaches, sliced out.
            // Batches lay their vertices out in runs, so a slice shares nothing
            // with a neighbour.
            const auto emit = [&](u32 start, u32 indexCount, const WmoBatchRef& ref) {
                const u64 end = static_cast<u64>(start) + indexCount;
                if (indexCount == 0 || end > group.indices.size())
                    return;
                u32 lo = 0xFFFFFFFFu, hi = 0;
                for (u64 i = start; i < end; ++i) {
                    lo = std::min(lo, group.indices[i]);
                    hi = std::max(hi, group.indices[i]);
                }
                if (hi >= vertexCount)
                    return;

                MeshData mesh;
                mesh.geosetId = static_cast<i32>(out.size());
                mesh.materialId = -1;
                mesh.lod = 0;
                const u32 count = hi - lo + 1;
                mesh.positions.reserve(count);
                mesh.baked.stride = sizeof(WmoVertex);
                mesh.baked.attributes = DescribeWmoVertex();
                mesh.baked.data.resize(static_cast<std::size_t>(count) * sizeof(WmoVertex));
                u8* dst = mesh.baked.data.data();
                for (u32 v = lo; v <= hi; ++v, dst += sizeof(WmoVertex)) {
                    WmoVertex vert;
                    vert.position = group.positions[v];
                    vert.normal = v < group.normals.size() ? group.normals[v] : Vector3f{0, 0, 1};
                    for (u32 s = 0; s < 4 && s < group.uvSets.size(); ++s) {
                        if (v < group.uvSets[s].size())
                            vert.uv[s] = group.uvSets[s][v];
                    }
                    vert.color0 = colors.color0[v];
                    vert.color1 = colors.color1[v];
                    vert.color2 = colors.color2[v];
                    std::memcpy(dst, &vert, sizeof(WmoVertex));
                    mesh.positions.push_back(vert.position);
                }
                mesh.indices.reserve(indexCount);
                for (u64 i = start; i < end; ++i)
                    mesh.indices.push_back(group.indices[i] - lo);

                WmoBatchRef tagged = ref;
                tagged.lod = lod;
                batches_.push_back(tagged);
                out.push_back(std::move(mesh));
            };

            for (u32 b = 0; b < group.batches.size(); ++b) {
                const wmo::Batch& batch = group.batches[b];
                // Shaders 10, 14 and 16 draw through the window and terrain-blend paths.
                if (!wmo::batchDraws(root, batch))
                    continue;
                emit(batch.startIndex, batch.indexCount, {g, b, batch.material()});
            }

            // The sun's casters: exterior groups only (MOGI 0x48), their own
            // meshes, as the shadow list runs over batches no colour pass draws.
            if (g < root.groups.size() && (root.groups[g].flags & 0x48u)) {
                const auto casters = wmo::shadowBatches(root, group);
                for (u32 c = 0; c < casters.size(); ++c) {
                    const wmo::Batch& r = casters[c];
                    emit(r.startIndex, r.indexCount,
                         {g, c, r.material(), true, (r.flags & 0x80u) == 0});
                }
            }
        }
    }

    // The liquids, a geoset each (`CMapObjGroup_CreateLiquid`). The viewer has
    // no map, so no world-space UVs (Map.Flags[1] 0x400).
    liquids_.clear();
    for (u32 g = 0; tables_ && g < model_.groups.size(); ++g) {
        if (!model_.groups[g] || !model_.groups[g]->liquid || !wmo::hasLiquid(*model_.groups[g]))
            continue;
        const wmo::Group& group = *model_.groups[g];
        const u32 fileType = wmo::groupLiquidType(root, group);
        const io::wow::LiquidTypeRow* fileRow = tables_->FindLiquidType(fileType);
        const bool exterior = wmo::liquidExterior(group, fileRow ? fileRow->flags : 0u);
        u32 type = wmo::liquidDrawType(fileType, exterior);
        // A type without a row draws as 8, 12.1's "debug liquid".
        const io::wow::LiquidTypeRow* row = tables_->FindLiquidType(type);
        if (!row) {
            type = 8;
            row = tables_->FindLiquidType(type);
        }
        if (!row)
            continue;
        const bool magma = row->materialId == 2 || row->materialId == 4;
        const wmo::LiquidMesh m =
            wmo::buildLiquidMesh(model_, g, magma, false,
                                 wmo::liquidDepthCurve(row->lvf, row->ints[0], row->coefficients));
        if (m.indices.empty())
            continue;
        // Indoors the liquid takes its material's diffuse colour, at weight 1.
        u32 color = 0xFFFFFFFFu;
        const u16 material = group.liquid->material;
        if (!exterior && material < root.materials.size()) {
            const wmo::Color c = root.materials[material].diffuseColor;
            color = static_cast<u32>(c.r) | static_cast<u32>(c.g) << 8 |
                    static_cast<u32>(c.b) << 16 | static_cast<u32>(c.a) << 24;
        }
        MeshData mesh;
        mesh.geosetId = static_cast<i32>(out.size());
        mesh.materialId = -1;
        mesh.lod = 0;
        mesh.baked.stride = sizeof(WmoLiquidVertex);
        mesh.baked.attributes = DescribeWmoLiquidVertex();
        mesh.baked.data.resize(m.vertices.size() * sizeof(WmoLiquidVertex));
        u8* dst = mesh.baked.data.data();
        mesh.positions.reserve(m.vertices.size());
        for (const wmo::LiquidMeshVertex& v : m.vertices) {
            WmoLiquidVertex lv;
            lv.position = v.position;
            lv.color = color;
            lv.uv = v.uv;
            lv.colorWeight = exterior ? 0.0f : 1.0f;
            lv.depth = v.depth;
            std::memcpy(dst, &lv, sizeof(lv));
            dst += sizeof(lv);
            mesh.positions.push_back(v.position);
        }
        mesh.indices = m.indices;
        WmoBatchRef ref;
        ref.group = g;
        ref.batch = static_cast<u32>(liquids_.size());
        ref.liquid = true;
        batches_.push_back(ref);
        liquids_.push_back({g, type, exterior, row->materialId, (row->materialFlags & 1) != 0, {}});
        out.push_back(std::move(mesh));
    }
    EmitDetailDoodads(out);
    return out;
}

void WmoModelAdapter::EmitDetailDoodads(std::vector<MeshData>& out) {
    details_.clear();
    if (!tables_ || !provider_)
        return;
    const wmo::Root& root = model_.root;
    const std::optional<wmo::DetailDoodadData> data = wmo::parseDetailDoodads(root);
    if (!data)
        return;
    std::unordered_map<u32, std::optional<DetailModel>> models;
    // The LOD-0 groups alone make a detail set (`CMapObjGroup_InitDetailDoodadData`).
    for (u32 g = 0; g < model_.groups.size(); ++g) {
        if (!model_.groups[g])
            continue;
        const wmo::Group& group = *model_.groups[g];
        std::vector<wmo::DetailDoodadLoc> locs = wmo::detailDoodadLocs(root, *data, group, g);
        if (locs.empty())
            continue;
        const f32 detailScale =
            wmo::capDetailDoodads(locs, data->density, tables_->WmoMaxScale(rootFileId_));
        const std::vector<wmo::Color> colors = wmo::loadedColorSet0(root, group);
        // A batch per run of one id (`CDetailDoodadSet_BuildBatches`).
        for (std::size_t start = 0; start < locs.size();) {
            std::size_t end = start;
            while (end < locs.size() && locs[end].id == locs[start].id)
                ++end;
            const u32 doodad = locs[start].id & 0xFFFFFFu;
            const io::wow::GroundEffectDoodadRow* kind = tables_->FindGroundEffectDoodad(doodad);
            auto [it, fresh] = models.try_emplace(doodad);
            if (fresh && kind && kind->modelFileId)
                it->second = LoadDetailModel(*provider_, kind->modelFileId, kind->sway);
            if (!kind || !it->second) {
                start = end;
                continue;
            }
            const DetailModel& m = *it->second;
            const wmo::DetailDoodadModel params{
                (kind->flags & 1u) != 0, kind->bend,   kind->minScale,
                kind->maxScale,          kind->yawMin, kind->yawMax};
            // A triangle past MOVI stops the batch; its later slots stay zero.
            std::vector<wmo::DetailDoodadInstance> instances(end - start);
            for (std::size_t i = start; i < end; ++i) {
                const auto inst = wmo::detailDoodadInstance(group, g, colors, locs[i], params);
                if (!inst)
                    break;
                instances[i - start] = *inst;
            }

            MeshData mesh;
            mesh.geosetId = static_cast<i32>(out.size());
            mesh.materialId = -1;
            mesh.lod = 0;
            mesh.baked.stride = sizeof(WmoDetailVertex);
            mesh.baked.attributes = DescribeWmoDetailVertex();
            mesh.baked.data.resize(m.vertices.size() * sizeof(WmoDetailVertex));
            std::memcpy(mesh.baked.data.data(), m.vertices.data(), mesh.baked.data.size());
            mesh.positions.reserve(m.vertices.size());
            for (const WmoDetailVertex& v : m.vertices)
                mesh.positions.push_back(v.position);
            mesh.indices = m.indices;
            mesh.instances.stride = sizeof(wmo::DetailDoodadInstance);
            mesh.instances.attributes = DescribeWmoDetailInstance();
            mesh.instances.data.resize(instances.size() * sizeof(wmo::DetailDoodadInstance));
            std::memcpy(mesh.instances.data.data(), instances.data(), mesh.instances.data.size());

            WmoDetailRef ref;
            ref.group = g;
            ref.doodad = doodad;
            ref.mode = m.mode;
            ref.upright = !(kind->flags & 1u) && !(data->flags & 1u);
            ref.radius = m.radius;
            ref.detailScale = detailScale;
            ref.textureFiles = m.textures;
            if (const io::wow::ColorGradingRampRow* ramp =
                    kind->colorRamp ? tables_->FindColorGradingRamp(kind->colorRamp) : nullptr) {
                const f32 n = RampLog(ramp->nearDistance);
                const f32 f = RampLog(ramp->farDistance);
                ref.rampScale = f == n ? 16384.0f : 1.0f / (f - n);
                ref.rampBias = -ref.rampScale * n;
                ref.rampFiles = {ramp->lutFileId, ramp->rampFileId};
            }
            WmoBatchRef batchRef;
            batchRef.group = g;
            batchRef.batch = static_cast<u32>(details_.size());
            batchRef.detail = true;
            batches_.push_back(batchRef);
            details_.push_back(ref);
            out.push_back(std::move(mesh));
            start = end;
        }
    }
}

std::string WmoModelAdapter::TextureKey(u32 value) const {
    if (model_.root.textureNames)
        return std::string(model_.root.textureName(value));
    return value ? "#" + std::to_string(value) : std::string{};
}

std::vector<TextureData> WmoModelAdapter::GetTextures() {
    std::vector<TextureData> out;
    std::unordered_map<std::string, i32> ids;
    const wmo::Root& root = model_.root;
    materialTextures_.assign(root.materials.size(), {});
    for (u32 m = 0; m < root.materials.size(); ++m) {
        auto& slots = materialTextures_[m];
        slots.fill(-1);
        const wmo::Material& material = root.materials[m];
        // The slots the file's own shader asks for: the fallback to shader 4
        // keeps every texture that is there loaded (`CMapObj_CreateMaterial`).
        const u32 needed = wmo::shaderInfo(material.shader).textureCount;
        for (u32 s = 0; s < needed && s < 9; ++s) {
            if (!wmo::hasTexture(root, material, s))
                continue;
            std::string key = TextureKey(material.texture(s));
            // Shader 8 reads its second texture's `_s` twin — by name only.
            if (material.shader == 8 && s == 1 && root.textureNames && key.size() > 4)
                key = key.substr(0, key.size() - 4) + "_s.blp";
            if (key.empty())
                continue;
            auto [it, fresh] = ids.try_emplace(key, static_cast<i32>(out.size()));
            if (fresh) {
                TextureData td;
                td.textureId = it->second;
                td.replaceableId = 0;
                td.width = 0;
                td.height = 0;
                td.sharedKey = key;
                out.push_back(std::move(td));
            }
            slots[s] = it->second;
        }
    }
    // Each liquid's frames by FileDataID, slot by slot; a procedural row (0)
    // makes no texture.
    for (WmoLiquidRef& l : liquids_) {
        const io::wow::LiquidTypeRow* row = tables_ ? tables_->FindLiquidType(l.type) : nullptr;
        for (u32 slot = 0; row && slot < 6; ++slot) {
            for (const u32 fileId : row->slotFiles[slot]) {
                if (fileId == 0)
                    continue;
                const std::string key = "#" + std::to_string(fileId);
                auto [it, fresh] = ids.try_emplace(key, static_cast<i32>(out.size()));
                if (fresh) {
                    TextureData td;
                    td.textureId = it->second;
                    td.replaceableId = 0;
                    td.width = 0;
                    td.height = 0;
                    td.sharedKey = key;
                    out.push_back(std::move(td));
                }
                l.textures[slot].push_back(it->second);
            }
        }
    }
    // The detail doodads' model textures and colour ramps, by FileDataID.
    const auto byFile = [&](u32 fileId) -> i32 {
        if (fileId == 0)
            return -1;
        const std::string key = "#" + std::to_string(fileId);
        auto [it, fresh] = ids.try_emplace(key, static_cast<i32>(out.size()));
        if (fresh) {
            TextureData td;
            td.textureId = it->second;
            td.replaceableId = 0;
            td.width = 0;
            td.height = 0;
            td.sharedKey = key;
            out.push_back(std::move(td));
        }
        return it->second;
    };
    for (WmoDetailRef& d : details_) {
        d.textures = {byFile(d.textureFiles[0]), byFile(d.textureFiles[1])};
        d.ramp = {byFile(d.rampFiles[0]), byFile(d.rampFiles[1])};
    }
    return out;
}

renderer::model::SkeletonData WmoModelAdapter::GetSkeleton() {
    renderer::model::SkeletonData sk;
    sk.nodeCount = 0;
    return sk;
}

::whiteout::flakes::ModelBounds WmoModelAdapter::GetBounds() {
    ::whiteout::flakes::ModelBounds b;
    const wmo::Box& box = model_.root.header.bounds;
    if (box.maximum.x > box.minimum.x || box.maximum.y > box.minimum.y ||
        box.maximum.z > box.minimum.z) {
        b.min = {box.minimum.x, box.minimum.y, box.minimum.z};
        b.max = {box.maximum.x, box.maximum.y, box.maximum.z};
        b.valid = true;
        return b;
    }
    return IModelSource::GetBounds();
}

renderer::model::FrameState WmoModelAdapter::Evaluate(const PoseRequest& req) const {
    (void)req;
    return {};
}

} // namespace whiteout::flakes::io
