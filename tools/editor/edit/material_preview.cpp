#include "edit/material_preview.h"

#include "edit/edit_units.h"
#include "renderer/camera.h"

#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/geometry/builder.h>
#include <whiteout/models/wem/materials/looks.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <utility>
#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;
namespace geom = ::whiteout::models::wem::geom;

namespace {

constexpr f32 kPi = 3.14159265358979323846f;

/// One corner's shading: what a face's three corners each carry.
struct Corner {
    Vector3f normal;
    Vector2f uv;
    Vector4f tangent;
};

/// Faces and their corners for one section, every UV set identical and tiled
/// about the sample's UV centre (§9.2).
class Sampler {
public:
    Sampler(geom::MeshBuilder& builder, u32 section, u32 uvSets, u32 tiling)
        : builder_(builder), section_(section), uvSets_(std::max(1u, uvSets)),
          tiling_(static_cast<f32>(std::max(1u, tiling))) {}

    geom::VertexId Vertex(const Vector3f& position) {
        return builder_.addVertex(position);
    }

    /// A triangle, counter-clockwise seen from where its normal points.
    void Triangle(geom::VertexId a, geom::VertexId b, geom::VertexId c, const Corner& ca,
                  const Corner& cb, const Corner& cc) {
        const geom::FaceId face = builder_.addTriangle(a, b, c, section_);
        const Corner* corners[3] = {&ca, &cb, &cc};
        for (u32 i = 0; i < 3; ++i) {
            builder_.setCornerAttr(face, i, geom::names::kNormal, corners[i]->normal);
            builder_.setCornerAttr(face, i, geom::names::kTangent, corners[i]->tangent);
            const Vector2f uv = Tiled(corners[i]->uv);
            for (u32 set = 0; set < uvSets_; ++set)
                builder_.setCornerAttr(face, i, geom::names::uv(set), uv);
        }
    }

private:
    Vector2f Tiled(Vector2f uv) const {
        return Vector2f{0.5f + (uv.x - 0.5f) * tiling_, 0.5f + (uv.y - 0.5f) * tiling_};
    }

    geom::MeshBuilder& builder_;
    u32 section_;
    u32 uvSets_;
    f32 tiling_;
};

/// 48 × 24, equirectangular, smooth normals, the tangent along +u. Tessellated
/// that finely because SD lighting is per vertex (§13).
void Sphere(Sampler& out, f32 r) {
    constexpr u32 kColumns = 48;
    constexpr u32 kRows = 24;
    const auto point = [&](u32 i, u32 j) {
        const f32 theta = kPi * static_cast<f32>(j) / kRows;
        const f32 phi = 2.0f * kPi * static_cast<f32>(i) / kColumns;
        return Vector3f{std::sin(theta) * std::cos(phi), std::sin(theta) * std::sin(phi),
                        std::cos(theta)};
    };
    const auto corner = [&](u32 i, u32 j, f32 uOffset = 0.0f) {
        const f32 phi = 2.0f * kPi * (static_cast<f32>(i) + uOffset) / kColumns;
        Corner c;
        c.normal = j == 0 ? Vector3f{0, 0, 1} : (j == kRows ? Vector3f{0, 0, -1} : point(i, j));
        c.uv = Vector2f{(static_cast<f32>(i) + uOffset) / kColumns, static_cast<f32>(j) / kRows};
        c.tangent = Vector4f{-std::sin(phi), std::cos(phi), 0.0f, 1.0f};
        return c;
    };
    const geom::VertexId top = out.Vertex(Vector3f{0, 0, r});
    const geom::VertexId bottom = out.Vertex(Vector3f{0, 0, -r});
    std::vector<geom::VertexId> ring((kRows - 1) * kColumns);
    for (u32 j = 1; j < kRows; ++j)
        for (u32 i = 0; i < kColumns; ++i)
            ring[(j - 1) * kColumns + i] = out.Vertex(point(i, j) * r);
    const auto at = [&](u32 i, u32 j) { return ring[(j - 1) * kColumns + (i % kColumns)]; };

    for (u32 i = 0; i < kColumns; ++i) {
        // South cross east points out, so (a, south, east) is outward.
        out.Triangle(top, at(i, 1), at(i + 1, 1), corner(i, 0, 0.5f), corner(i, 1), corner(i + 1, 1));
        for (u32 j = 1; j + 1 < kRows; ++j) {
            out.Triangle(at(i, j), at(i, j + 1), at(i + 1, j), corner(i, j), corner(i, j + 1),
                         corner(i + 1, j));
            out.Triangle(at(i + 1, j), at(i, j + 1), at(i + 1, j + 1), corner(i + 1, j),
                         corner(i, j + 1), corner(i + 1, j + 1));
        }
        out.Triangle(at(i, kRows - 1), bottom, at(i + 1, kRows - 1), corner(i, kRows - 1),
                     corner(i, kRows, 0.5f), corner(i + 1, kRows - 1));
    }
}

/// Six faces, each its own 0..1 UV square: a tiling texture's seams, a decal.
void Box(Sampler& out, f32 r) {
    struct Face {
        Vector3f n, t, down;
    };
    // `down × t == n` for each, so (0,0), (0,1), (1,0) winds outward.
    constexpr Face kFaces[] = {
        {{1, 0, 0}, {0, 1, 0}, {0, 0, -1}},  {{-1, 0, 0}, {0, -1, 0}, {0, 0, -1}},
        {{0, 1, 0}, {-1, 0, 0}, {0, 0, -1}}, {{0, -1, 0}, {1, 0, 0}, {0, 0, -1}},
        {{0, 0, 1}, {1, 0, 0}, {0, -1, 0}},  {{0, 0, -1}, {1, 0, 0}, {0, 1, 0}},
    };
    // Split once more than a quad: SD lighting is per vertex.
    constexpr u32 kSteps = 4;
    for (const Face& face : kFaces) {
        std::vector<geom::VertexId> grid((kSteps + 1) * (kSteps + 1));
        const auto uvAt = [&](u32 i, u32 j) {
            return Vector2f{static_cast<f32>(i) / kSteps, static_cast<f32>(j) / kSteps};
        };
        for (u32 j = 0; j <= kSteps; ++j)
            for (u32 i = 0; i <= kSteps; ++i) {
                const Vector2f uv = uvAt(i, j);
                grid[j * (kSteps + 1) + i] = out.Vertex(face.n * r + face.t * (r * (2.0f * uv.x - 1.0f)) +
                                                        face.down * (r * (2.0f * uv.y - 1.0f)));
            }
        const auto corner = [&](u32 i, u32 j) {
            return Corner{face.n, uvAt(i, j), Vector4f{face.t.x, face.t.y, face.t.z, 1.0f}};
        };
        for (u32 j = 0; j < kSteps; ++j)
            for (u32 i = 0; i < kSteps; ++i) {
                const auto v = [&](u32 x, u32 y) { return grid[y * (kSteps + 1) + x]; };
                out.Triangle(v(i, j), v(i, j + 1), v(i + 1, j), corner(i, j), corner(i, j + 1),
                             corner(i + 1, j));
                out.Triangle(v(i + 1, j), v(i, j + 1), v(i + 1, j + 1), corner(i + 1, j),
                             corner(i, j + 1), corner(i + 1, j + 1));
            }
    }
}

/// The side unrolled once around, and two capped discs: a scroll along U or V.
void Cylinder(Sampler& out, f32 r) {
    constexpr u32 kColumns = 48;
    constexpr u32 kRows = 8;
    const auto side = [&](u32 i, u32 j) {
        const f32 phi = 2.0f * kPi * static_cast<f32>(i) / kColumns;
        const f32 z = r - 2.0f * r * static_cast<f32>(j) / kRows;
        return Vector3f{r * std::cos(phi), r * std::sin(phi), z};
    };
    const auto sideCorner = [&](u32 i, u32 j) {
        const f32 phi = 2.0f * kPi * static_cast<f32>(i) / kColumns;
        return Corner{Vector3f{std::cos(phi), std::sin(phi), 0.0f},
                      Vector2f{static_cast<f32>(i) / kColumns, static_cast<f32>(j) / kRows},
                      Vector4f{-std::sin(phi), std::cos(phi), 0.0f, 1.0f}};
    };
    std::vector<geom::VertexId> grid((kRows + 1) * kColumns);
    for (u32 j = 0; j <= kRows; ++j)
        for (u32 i = 0; i < kColumns; ++i)
            grid[j * kColumns + i] = out.Vertex(side(i, j));
    const auto at = [&](u32 i, u32 j) { return grid[j * kColumns + (i % kColumns)]; };
    for (u32 j = 0; j < kRows; ++j)
        for (u32 i = 0; i < kColumns; ++i) {
            out.Triangle(at(i, j), at(i, j + 1), at(i + 1, j), sideCorner(i, j), sideCorner(i, j + 1),
                         sideCorner(i + 1, j));
            out.Triangle(at(i + 1, j), at(i, j + 1), at(i + 1, j + 1), sideCorner(i + 1, j),
                         sideCorner(i, j + 1), sideCorner(i + 1, j + 1));
        }
    // The caps: their own vertices, since their normals are the axis.
    for (const f32 sign : {1.0f, -1.0f}) {
        const Vector3f normal{0, 0, sign};
        const geom::VertexId centre = out.Vertex(Vector3f{0, 0, sign * r});
        std::vector<geom::VertexId> rim(kColumns);
        const auto capCorner = [&](f32 phi, bool middle) {
            const Vector2f uv = middle ? Vector2f{0.5f, 0.5f}
                                       : Vector2f{0.5f + 0.5f * std::cos(phi), 0.5f - 0.5f * sign * std::sin(phi)};
            return Corner{normal, uv, Vector4f{1, 0, 0, 1}};
        };
        for (u32 i = 0; i < kColumns; ++i) {
            const f32 phi = 2.0f * kPi * static_cast<f32>(i) / kColumns;
            rim[i] = out.Vertex(Vector3f{r * std::cos(phi), r * std::sin(phi), sign * r});
        }
        for (u32 i = 0; i < kColumns; ++i) {
            const u32 next = (i + 1) % kColumns;
            const f32 a = 2.0f * kPi * static_cast<f32>(i) / kColumns;
            const f32 b = 2.0f * kPi * static_cast<f32>(i + 1) / kColumns;
            if (sign > 0)
                out.Triangle(centre, rim[i], rim[next], capCorner(0, true), capCorner(a, false),
                             capCorner(b, false));
            else
                out.Triangle(centre, rim[next], rim[i], capCorner(0, true), capCorner(b, false),
                             capCorner(a, false));
        }
    }
}

/// The default camera's eye direction: 30 degrees above, 35 around (§9.4).
Vector3f DefaultViewDirection() {
    const f32 yaw = renderer::Camera::kDefaultYaw + kPreviewYawOffset;
    const f32 pitch = kPreviewPitch;
    return Vector3f{std::cos(pitch) * std::cos(yaw), std::cos(pitch) * std::sin(yaw), std::sin(pitch)};
}

/// One quad square to the default camera, 0..1: the texture as authored — the
/// right shape for an atlas, which no other shape can show.
void Plane(Sampler& out, f32 r) {
    const Vector3f n = DefaultViewDirection();
    Vector3f t = cross(Vector3f{0, 0, 1}, n);
    t = t / std::max(1e-6f, t.length());
    const Vector3f down = cross(n, t) * -1.0f;
    constexpr u32 kSteps = 8;
    std::vector<geom::VertexId> grid((kSteps + 1) * (kSteps + 1));
    const auto uvAt = [&](u32 i, u32 j) {
        return Vector2f{static_cast<f32>(i) / kSteps, static_cast<f32>(j) / kSteps};
    };
    for (u32 j = 0; j <= kSteps; ++j)
        for (u32 i = 0; i <= kSteps; ++i) {
            const Vector2f uv = uvAt(i, j);
            grid[j * (kSteps + 1) + i] =
                out.Vertex(t * (r * (2.0f * uv.x - 1.0f)) + down * (r * (2.0f * uv.y - 1.0f)));
        }
    const auto v = [&](u32 x, u32 y) { return grid[y * (kSteps + 1) + x]; };
    const auto corner = [&](u32 i, u32 j) { return Corner{n, uvAt(i, j), Vector4f{t.x, t.y, t.z, 1.0f}}; };
    for (u32 j = 0; j < kSteps; ++j)
        for (u32 i = 0; i < kSteps; ++i) {
            out.Triangle(v(i, j), v(i, j + 1), v(i + 1, j), corner(i, j), corner(i, j + 1), corner(i + 1, j));
            out.Triangle(v(i + 1, j), v(i, j + 1), v(i + 1, j + 1), corner(i + 1, j), corner(i, j + 1),
                         corner(i + 1, j + 1));
        }
}

/// The checker (§9.3): an inward box of 8 x 8 squares on every face, around
/// the sample — whichever way the orbit looks, the checker is what is behind
/// it. Two sections, one per grey, the tint a static geoset colour.
void Backdrop(geom::MeshBuilder& builder, u32 dark, u32 light, f32 r) {
    struct Face {
        Vector3f n, t, down;
    };
    // Normals point IN, so each face winds the other way round.
    constexpr Face kFaces[] = {
        {{-1, 0, 0}, {0, 1, 0}, {0, 0, -1}}, {{1, 0, 0}, {0, -1, 0}, {0, 0, -1}},
        {{0, -1, 0}, {-1, 0, 0}, {0, 0, -1}}, {{0, 1, 0}, {1, 0, 0}, {0, 0, -1}},
        {{0, 0, -1}, {1, 0, 0}, {0, -1, 0}}, {{0, 0, 1}, {1, 0, 0}, {0, 1, 0}},
    };
    constexpr u32 kSquares = 8;
    for (const Face& face : kFaces) {
        const Vector3f centre = face.n * -r;
        for (u32 j = 0; j < kSquares; ++j)
            for (u32 i = 0; i < kSquares; ++i) {
                const u32 section = (i + j) % 2 == 0 ? dark : light;
                const auto p = [&](u32 x, u32 y) {
                    const f32 u = 2.0f * static_cast<f32>(x) / kSquares - 1.0f;
                    const f32 w = 2.0f * static_cast<f32>(y) / kSquares - 1.0f;
                    return centre + face.t * (r * u) + face.down * (r * w);
                };
                const geom::VertexId a = builder.addVertex(p(i, j));
                const geom::VertexId b = builder.addVertex(p(i, j + 1));
                const geom::VertexId c = builder.addVertex(p(i + 1, j));
                const geom::VertexId d = builder.addVertex(p(i + 1, j + 1));
                // Reversed against the outward rule: this box is seen from inside.
                for (const auto& tri : {std::array<geom::VertexId, 3>{a, c, b},
                                        std::array<geom::VertexId, 3>{c, d, b}}) {
                    const geom::FaceId f = builder.addTriangle(tri[0], tri[1], tri[2], section);
                    for (u32 k = 0; k < 3; ++k) {
                        builder.setCornerAttr(f, k, geom::names::kNormal, face.n);
                        builder.setCornerAttr(f, k, geom::names::uv(0), Vector2f{0.5f, 0.5f});
                    }
                }
            }
    }
}

/// The backdrop's material: one unshaded, unfogged layer over white, in the
/// fixed-function shader of whichever set it joins — `SD` in a classic preview,
/// `SD on HD` in a Reforged one (a Reforged model's to use), so it is never lit.
/// Assembled directly and attached `InSync`: it is part of a preview, not an
/// edit, so it has nothing for `setMaterialBlock`'s journal and remaps to do
/// (§9.3).
wem::Material BackdropMaterial(const wem::Document& document, wem::ProfileId profile, u32 white, u32 version,
                               f32 grey) {
    // StarCraft's: a fresh Standard over white, as the export makes one, drawn
    // unshaded and unfogged (EDIT_MODE_SC2_PROFILE_PLAN.md S4.10).
    if (wem::IsStarCraft(profile)) {
        wem::native::M3Material block =
            wem::M3Converter{}.defaultMaterialBlock(document, wem::kInvalidIndex, profile, white);
        block.sourceVersion = version;
        auto& standard = std::get<wem::native::M3Standard>(block.body);
        standard.name = "backdrop";
        // The grey the geoset colour gives a Warcraft III backdrop: an `.m3`
        // writes no static geoset colour, so its layer multiplies it in.
        standard.diffuseLayer->rgbMultiply.initValue = std::sqrt(grey); // it counts twice
        standard.flags = static_cast<wem::native::M3MaterialFlag>(
            static_cast<u32>(standard.flags) | static_cast<u32>(::whiteout::m3::MaterialFlag::Unshaded) |
            static_cast<u32>(::whiteout::m3::MaterialFlag::Unfogged));
        wem::Material material;
        material.name = "backdrop";
        wem::CommonMaterial& common = material.InitCommon();
        common.flags = wem::MaterialFlags::Unlit;
        wem::CompositeBody body;
        wem::CompositeLayer base;
        base.input.texture = white;
        body.layers.push_back(base);
        common.body = std::move(body);
        material.SetNativeInSync(std::move(block));
        return material;
    }
    wem::native::MdxMaterial block;
    block.sourceVersion = version;
    wem::native::MdxLayer layer;
    layer.filterMode = wem::native::MdxFilterMode::None;
    layer.shadingFlags = static_cast<wem::native::MdxShadingFlag>(0x1u | 0x20u);
    layer.alpha = 1.0f;
    layer.emissiveGain = 1.0f;
    layer.fresnelColor = Vector3f{1, 1, 1};
    layer.textureAnimationId = 0xFFFFFFFFu;
    layer.shaderType = wem::IsWc3Hd(profile) ? wem::native::MdxShaderType::SDOnHD
                                             : wem::native::MdxShaderType::SD;
    if (version >= 900) {
        wem::native::MdxSubTexture sub;
        sub.textureId = white;
        layer.subTextures.push_back(sub);
    } else {
        layer.textureId = white;
    }
    block.layers.push_back(layer);

    wem::Material material;
    material.name = "backdrop";
    wem::CommonMaterial& common = material.InitCommon();
    common.flags = wem::MaterialFlags::Unlit;
    wem::CompositeBody body;
    wem::CompositeLayer base;
    base.input.texture = white;
    body.layers.push_back(base);
    common.body = std::move(body);
    material.SetNativeInSync(std::move(block));
    return material;
}

u32 WidestUvSets(const wem::Model& model) {
    u32 widest = 1;
    for (const wem::Mesh& mesh : model.meshes) {
        u32 sets = 0;
        while (sets < 8 && (mesh.attributes.has(geom::names::uv(sets), geom::Domain::Halfedge) ||
                            mesh.attributes.has(geom::names::uv(sets), geom::Domain::Vertex)))
            ++sets;
        widest = std::max(widest, sets);
    }
    return widest;
}

} // namespace

wem::Mesh BuildPreviewSample(PreviewShape shape, u32 uvSets, u32 tiling, wem::ProfileId profile, f32 radius) {
    geom::MeshBuilder builder;
    wem::MeshSection section;
    section.name = "sample";
    section.materialSlot = 0;
    section.profiles = wem::ProfileBit(profile);
    section.rigidNode = 0;
    const u32 index = builder.addSection(section);
    Sampler sampler(builder, index, uvSets, tiling);
    switch (shape) {
    case PreviewShape::Box:
        Box(sampler, radius);
        break;
    case PreviewShape::Cylinder:
        Cylinder(sampler, radius);
        break;
    case PreviewShape::Plane:
        Plane(sampler, radius);
        break;
    case PreviewShape::Sphere:
    case PreviewShape::Count:
        Sphere(sampler, radius);
        break;
    }
    geom::MeshBuilder::BuildOutcome outcome = builder.build();
    outcome.mesh.name = "sample";
    return std::move(outcome.mesh);
}

void AppendCheckerBackdrop(wem::Document& document, wem::Model& model, wem::ProfileId profile, u32 version,
                           f32 radius, u32 rigidNode) {
    // A StarCraft backdrop has a material per grey (`BackdropMaterial`).
    const bool starcraft = wem::IsStarCraft(profile);
    const u32 slot = static_cast<u32>(model.materialSlots.size());
    model.materialSlots.push_back("backdrop");
    if (starcraft)
        model.materialSlots.push_back("backdrop light");

    geom::MeshBuilder builder;
    u32 sections[2];
    for (u32 s = 0; s < 2; ++s) {
        wem::MeshSection section;
        section.name = s == 0 ? "checker dark" : "checker light";
        section.materialSlot = starcraft ? slot + s : slot;
        section.profiles = wem::ProfileBit(profile);
        section.rigidNode = rigidNode;
        // A static geoset colour, which `toMdx` writes as a GEOA.
        const f32 grey = s == 0 ? kCheckerDark : kCheckerLight;
        static const wem::MdxConverter converter;
        wem::GeosetTint tint;
        tint.color = Vector3f{grey, grey, grey};
        converter.setGeosetTint(section, tint);
        sections[s] = builder.addSection(std::move(section));
    }
    Backdrop(builder, sections[0], sections[1], radius);
    geom::MeshBuilder::BuildOutcome outcome = builder.build();
    outcome.mesh.name = "backdrop";
    model.meshes.push_back(std::move(outcome.mesh));

    wem::TextureRef white;
    white.path = kBackdropTexture;
    white.flags = 0x3u;
    document.textures.push_back(white);
    wem::ProfileMaterialSet* set = model.setFor(profile);
    if (!set) {
        wem::ProfileMaterialSet fresh;
        fresh.profile = profile;
        fresh.looks = wem::LookTable::Single();
        model.profileSets.push_back(std::move(fresh));
        set = &model.profileSets.back();
    }
    set->resizeBindings(model.materialSlots.size());
    const u32 whiteIndex = static_cast<u32>(document.textures.size() - 1);
    for (u32 s = 0; s < (starcraft ? 2u : 1u); ++s) {
        const u32 material = static_cast<u32>(set->materials.size());
        set->materials.push_back(BackdropMaterial(document, profile, whiteIndex, version,
                                                  s == 0 ? kCheckerDark : kCheckerLight));
        set->slotBindings[slot + s].byLook.assign(set->looks.size(), material);
    }
}

std::optional<wem::Document> BuildMaterialPreviewDocument(const wem::Document& source, u32 model,
                                                          wem::ProfileId profile, u32 slot,
                                                          const MaterialPreviewOptions& options) {
    if (model >= source.models.size())
        return std::nullopt;
    const wem::Model& from = source.models[model];
    const wem::Material* material = wem::Resolve(from, slot, profile);
    if (!material)
        return std::nullopt;

    wem::Document preview;
    preview.name = "material preview";
    preview.space = source.space;
    preview.unitScale = source.unitScale;
    preview.declare(profile);
    // `toMdx` keeps replaceable ids and wrap words only for an MDX-authored
    // default; Validate refuses a default the document does not declare.
    preview.defaultProfile =
        wem::Profile(source.defaultProfile).nativeMaterialKind == wem::NativeKind::Mdx ? profile
                                                                                       : source.defaultProfile;
    if (preview.defaultProfile != profile)
        preview.declare(preview.defaultProfile);
    preview.textures = source.textures;

    wem::Model target;
    target.name = "preview";
    wem::Node root;
    root.name = "root";
    root.kind = wem::NodeKind::Bone;
    root.payload = wem::BonePayload{};
    target.nodes.add(root);

    // Warcraft III's size, in the document's units.
    const f32 radius = EditSize(source, kPreviewRadius);
    target.materialSlots = {from.materialSlots[slot]};
    target.meshes.push_back(BuildPreviewSample(options.shape, WidestUvSets(from), options.tiling, profile, radius));

    wem::ProfileMaterialSet set;
    set.profile = profile;
    set.looks = wem::LookTable::Single();
    // A copy, not a re-derive: the preview shows the document, not a second
    // reading of it.
    set.materials.push_back(*material);
    // The model's slot -> the preview's, for the slot and what it draws.
    std::vector<std::pair<u32, u32>> slots = {{slot, 0u}};
    // A StarCraft composite draws other materials of the model by slot: they
    // come too, after it, and its sections name them there.
    if (const auto* block = std::get_if<wem::native::M3Material>(&material->Native())) {
        if (std::holds_alternative<wem::native::M3Composite>(block->body)) {
            wem::native::M3Material moved = *block;
            for (wem::native::M3CompositeSection& section :
                 std::get<wem::native::M3Composite>(moved.body).sections) {
                const wem::Material* drawn = section.materialIndex != slot && section.materialIndex < from.materialSlots.size()
                                                 ? wem::Resolve(from, section.materialIndex, profile)
                                                 : nullptr;
                if (!drawn)
                    continue;
                const auto known = std::find_if(slots.begin(), slots.end(),
                                                [&](const auto& pair) { return pair.first == section.materialIndex; });
                if (known != slots.end()) {
                    section.materialIndex = known->second;
                    continue;
                }
                const u32 at = static_cast<u32>(target.materialSlots.size());
                target.materialSlots.push_back(from.materialSlots[section.materialIndex]);
                set.materials.push_back(*drawn);
                slots.emplace_back(section.materialIndex, at);
                section.materialIndex = at;
            }
            set.materials[0].SetNativeInSync(std::move(moved));
        }
    }
    set.resizeBindings(target.materialSlots.size());
    for (u32 s = 0; s < set.materials.size(); ++s)
        set.slotBindings[s].byLook.assign(set.looks.size(), s);
    target.profileSets.push_back(std::move(set));
    if (options.backdrop == PreviewBackdrop::Checker) {
        u32 version = 800;
        if (const auto* block = std::get_if<wem::native::MdxMaterial>(&material->Native()))
            version = block->sourceVersion;
        if (const auto* block = std::get_if<wem::native::M3Material>(&material->Native()))
            version = block->sourceVersion;
        AppendCheckerBackdrop(preview, target, profile, version, radius * 6.0f, 0);
    }

    // The channels on the slots, retargeted to the preview's. Nothing else in
    // this document has a channel for an id to collide with.
    std::vector<u32> kept;
    for (const wem::AnimChannel& channel : from.animChannels.channels) {
        const wem::TrackTarget& t = channel.target;
        const auto to = std::find_if(slots.begin(), slots.end(),
                                     [&](const auto& pair) { return pair.first == t.material.slot; });
        if (!wem::IsMaterialTarget(t.kind) || t.material.profile != profile || to == slots.end() ||
            t.material.look != 0)
            continue;
        wem::AnimChannel copy = channel;
        copy.target.material.slot = to->second;
        target.animChannels.add(copy);
        kept.push_back(channel.id);
    }

    target.bounds.minimum = Vector3f{-radius, -radius, -radius};
    target.bounds.maximum = Vector3f{radius, radius, radius};
    target.bounds.sphereRadius = radius * 1.7320508f;
    preview.bounds = target.bounds;
    preview.models.push_back(std::move(target));

    // Every clip that drives the model, so sequence n is the model's sequence n
    // and a global-sequence clip still loops; each keeps only the sub-tracks of
    // the copied channels, and no events — an event names a node this document
    // does not have.
    for (const wem::Clip& clip : source.clips) {
        if (clip.model != model)
            continue;
        // Field by field rather than a copy then a filter: on a cinematic the
        // clips are megabytes of node tracks, and this runs per rebuild.
        wem::Clip copy;
        copy.name = clip.name;
        copy.model = 0;
        copy.duration = clip.duration;
        copy.looping = clip.looping;
        copy.flags = clip.flags;
        copy.native = clip.native;
        copy.bounds = clip.bounds;
        for (const wem::SubTrackContainer& container : clip.containers) {
            wem::SubTrackContainer& shell = copy.containers.emplace_back();
            shell.name = container.name;
            shell.priority = container.priority;
            shell.concurrent = container.concurrent;
            shell.native = container.native;
            for (const wem::SubTrack& track : container.subTracks)
                if (std::find(kept.begin(), kept.end(), track.channel) != kept.end())
                    shell.subTracks.push_back(track);
        }
        preview.clips.push_back(std::move(copy));
    }
    return preview;
}

} // namespace whiteout::flakes::edit
