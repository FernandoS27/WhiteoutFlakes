// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Fernando Sahmkow

#include "pbr_surface.h"

#include "color_math.h"
#include "texture_io.h"

#include "io/ow/ow_wem_maps.h"
#include "whiteout/flakes/content_provider.h"
#if WDX_ENABLE_D4
#include "io/d4/d4_paths.h"
#endif

#include <whiteout/models/wem/geometry/render_view.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace whiteout::flakes {

namespace {

namespace tx = ::whiteout::textures;
namespace wem = ::whiteout::models::wem;

/// What a dielectric reflects head-on where nothing says: 4 percent, the
/// convention of metallic-roughness and within a hair of both games' own.
constexpr f32 kDielectricF0 = 0.04f;

/// Decoded textures kept past the material that read them: a hero's maps are
/// shared by a few materials in a row.
constexpr usize kKeptBytes = usize{384} << 20;

/// How much of a surface may be drawn over itself before what it reads by
/// another UV set is worth a word.
constexpr f32 kSharedSaid = 0.1f;

const std::array<f32, 256>& LinearOfByte() {
    static const std::array<f32, 256> table = [] {
        std::array<f32, 256> t{};
        for (u32 i = 0; i < 256; ++i)
            t[i] = color::SrgbToLinear(static_cast<f32>(i) / 255.0f);
        return t;
    }();
    return table;
}

/// @p i as a texel of a row of @p n.
u32 Wrapped(i64 i, u32 n, wem::WrapMode mode) {
    switch (mode) {
    case wem::WrapMode::Clamp:
        return static_cast<u32>(std::clamp<i64>(i, 0, n - 1));
    case wem::WrapMode::Mirror: {
        const i64 period = i64{n} * 2;
        const i64 at = ((i % period) + period) % period;
        return static_cast<u32>(at < n ? at : period - 1 - at);
    }
    case wem::WrapMode::Repeat:
        break;
    }
    return static_cast<u32>(((i % n) + n) % n);
}

Vector4f Lerp(const Vector4f& a, const Vector4f& b, f32 t) {
    return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, a.w + (b.w - a.w) * t};
}

/// @p a after @p b.
wem::Matrix3x2f Joined(const wem::Matrix3x2f& a, const wem::Matrix3x2f& b) {
    wem::Matrix3x2f out;
    for (int r = 0; r < 2; ++r) {
        for (int c = 0; c < 3; ++c)
            out.m[r][c] = a.m[r][0] * b.m[0][c] + a.m[r][1] * b.m[1][c];
        out.m[r][2] += a.m[r][2];
    }
    return out;
}

/// Whether a map repeated under @p m repeats by the tile it is read from.
bool KeepsTiles(const wem::Matrix3x2f& m) {
    for (int r = 0; r < 2; ++r)
        for (int c = 0; c < 2; ++c)
            if (std::fabs(m.m[r][c] - std::round(m.m[r][c])) > 1e-3f)
                return false;
    return true;
}

const wem::TextureInput* Textured(const wem::PbrDeferredBody& body, wem::PbrSlot slot) {
    const wem::TextureInput* input = body.find(slot);
    return input != nullptr && input->hasTexture() ? input : nullptr;
}

std::string Describe(const wem::TextureInput& input) {
    char text[192];
    const auto& m = input.uvTransform.m;
    std::snprintf(text, sizeof(text), "%u/%u/%u%u/%g,%g,%g,%g,%g,%g;", input.texture, input.uvSet,
                  static_cast<u32>(input.wrapU), static_cast<u32>(input.wrapV), m[0][0], m[0][1], m[0][2], m[1][0],
                  m[1][1], m[1][2]);
    return text;
}

} // namespace

// ----------------------------------------------------------------------------
// PbrImage
// ----------------------------------------------------------------------------

PbrImage::PbrImage(std::shared_ptr<const tx::Texture> texture, u32 mip, bool srgb)
    : texture_(std::move(texture)), srgb_(srgb) {
    texels_ = texture_->mipData(mip).data();
    width_ = std::max(texture_->width() >> mip, 1u);
    height_ = std::max(texture_->height() >> mip, 1u);
}

std::shared_ptr<const PbrImage> PbrImage::Halved() const {
    std::shared_ptr<PbrImage> half(new PbrImage);
    half->width_ = std::max(width_ / 2, 1u);
    half->height_ = std::max(height_ / 2, 1u);
    half->srgb_ = srgb_;
    half->own_.resize(static_cast<usize>(half->width_) * half->height_ * 4);
    for (u32 y = 0; y < half->height_; ++y)
        for (u32 x = 0; x < half->width_; ++x) {
            const u32 x0 = std::min(x * 2, width_ - 1), x1 = std::min(x * 2 + 1, width_ - 1);
            const u32 y0 = std::min(y * 2, height_ - 1), y1 = std::min(y * 2 + 1, height_ - 1);
            const Vector4f sum = (Texel(x0, y0) + Texel(x1, y0) + Texel(x0, y1) + Texel(x1, y1)) * 0.25f;
            u8* out = half->own_.data() + (static_cast<usize>(y) * half->width_ + x) * 4;
            const f32 colour[3] = {sum.x, sum.y, sum.z};
            for (int c = 0; c < 3; ++c)
                out[c] = color::UnitToByte(srgb_ ? color::LinearToSrgb(colour[c]) : colour[c]);
            out[3] = color::UnitToByte(sum.w);
        }
    half->texels_ = half->own_.data();
    return half;
}

Vector4f PbrImage::Texel(u32 x, u32 y) const {
    const u8* t = texels_ + (static_cast<usize>(y) * width_ + x) * 4;
    if (srgb_) {
        const std::array<f32, 256>& linear = LinearOfByte();
        return {linear[t[0]], linear[t[1]], linear[t[2]], t[3] / 255.0f};
    }
    return {t[0] / 255.0f, t[1] / 255.0f, t[2] / 255.0f, t[3] / 255.0f};
}

Vector4f PbrImage::At(Vector2f uv, wem::WrapMode u, wem::WrapMode v) const {
    const f32 x = uv.x * static_cast<f32>(width_) - 0.5f, y = uv.y * static_cast<f32>(height_) - 0.5f;
    const f32 x0 = std::floor(x), y0 = std::floor(y);
    const f32 fx = x - x0, fy = y - y0;
    const i64 i = static_cast<i64>(x0), j = static_cast<i64>(y0);
    // A map read at its own size is read whole.
    constexpr f32 kOn = 1.0f / 256.0f;
    if ((fx < kOn || fx > 1.0f - kOn) && (fy < kOn || fy > 1.0f - kOn))
        return Texel(Wrapped(i + (fx > 0.5f), width_, u), Wrapped(j + (fy > 0.5f), height_, v));
    const u32 left = Wrapped(i, width_, u), right = Wrapped(i + 1, width_, u);
    const u32 top = Wrapped(j, height_, v), bottom = Wrapped(j + 1, height_, v);
    return Lerp(Lerp(Texel(left, top), Texel(right, top), fx), Lerp(Texel(left, bottom), Texel(right, bottom), fx), fy);
}

// ----------------------------------------------------------------------------
// PbrSurface
// ----------------------------------------------------------------------------

Vector4f PbrSurface::Map::At(Vector2f place) const {
    return image->At(io::ApplyUv(to, raster ? raster->At(place).uv1 : place), wrapU, wrapV);
}

PbrTexel PbrSurface::At(Vector2f place) const {
    PbrTexel out;
    Vector4f base = base_ ? base_.At(place) : Vector4f{1, 1, 1, 1};
    base = {base.x * baseFactor_.x, base.y * baseFactor_.y, base.z * baseFactor_.z, base.w * baseFactor_.w};
    out.albedo = {base.x, base.y, base.z};
    out.coverage = std::clamp(base.w, 0.0f, 1.0f);

    f32 roughness = roughnessFactor_, metal = metallicFactor_, dielectric = kDielectricF0;
    if (orm_) {
        const Vector4f orm = orm_.At(place);
        out.occlusion = orm.x;
        roughness *= orm.y;
        metal *= orm.z;
        if (reflectanceInAlpha_)
            dielectric = orm.w * io::kOwReflectanceRange;
    }
    if (roughness_)
        roughness *= roughness_.At(place).x;
    if (metallic_) {
        const f32 stored = metallic_.At(place).x;
        // The three bits the game's G-buffer keeps of it.
        metal *= steppedMetal_ ? std::round(std::clamp(stored * 1.2f, 0.0f, 1.0f) * 7.0f) / 7.0f : stored;
    }
    if (occlusion_)
        out.occlusion *= occlusion_.At(place).x;
    out.roughness = std::clamp(roughness, 0.0f, 1.0f);
    metal = std::clamp(metal, 0.0f, 1.0f);
    out.diffuse = out.albedo * (1.0f - metal);
    out.f0 = out.albedo * metal + Vector3f{dielectric, dielectric, dielectric} * (1.0f - metal);
    return out;
}

Vector3f PbrSurface::EmissionAt(Vector2f place) const {
    if (!emissive_)
        return emissiveFactor_;
    const Vector4f glow = emissive_.At(place);
    return {glow.x * emissiveFactor_.x, glow.y * emissiveFactor_.y, glow.z * emissiveFactor_.z};
}

Vector2f PbrSurface::NormalAt(Vector2f place) const {
    const Vector4f n = normal_.At(place);
    return {n.x, n.y};
}

// ----------------------------------------------------------------------------
// PbrSurfaceReader
// ----------------------------------------------------------------------------

PbrSurfaceReader::PbrSurfaceReader(const wem::Document& document, io::IContentProvider* provider,
                                   const std::map<u32, BakedTexture>& baked, u32 maxSize,
                                   wem::Diagnostics& diagnostics)
    : document_(document), provider_(provider), baked_(baked), maxSize_(std::max(maxSize, 4u)),
      diagnostics_(diagnostics) {}

PbrSurfaceReader::Decoded PbrSurfaceReader::Decode(u32 index) {
    for (auto it = decoded_.begin(); it != decoded_.end(); ++it)
        if (it->first == index) {
            decoded_.splice(decoded_.begin(), decoded_, it);
            return it->second;
        }
    Decoded out;
    std::optional<tx::Texture> read;
    if (const auto made = baked_.find(index); made != baked_.end()) {
        // Its chain is only built when it is written.
        if (made->second.texture.format() == tx::PixelFormat::RGBA8) {
            out.texture = {std::shared_ptr<const void>(), &made->second.texture};
            return out;
        }
        read = made->second.texture.copyAsFormat(tx::PixelFormat::RGBA8);
    } else if (provider_ != nullptr && index < document_.textures.size()) {
        TextureDecode decode = ReadDecodedTexture(*provider_, ContentRefOf(document_.textures[index]));
        read = std::move(decode.texture);
        if (!read)
            diagnostics_.warn(wem::DiagCode::TextureUnresolved,
                              "texture '" + document_.textures[index].path + "' did not read" +
                                  (decode.problem.empty() ? std::string() : ": " + decode.problem) +
                                  "; what it says is left out");
    }
    if (read && read->width() != 0 && read->height() != 0) {
        read->format(tx::PixelFormat::RGBA8);
        const bool made = baked_.contains(index);
        out.levels = made ? 1 : read->mipCount();
        while (out.first + 1 < out.levels && std::max(read->width(), read->height()) >> out.first > maxSize_)
            ++out.first;
        for (u32 mip = 0; mip < read->mipCount(); ++mip)
            out.bytes += read->mipData(mip).size();
        out.texture = std::make_shared<const tx::Texture>(std::move(*read));
    }
    decoded_.emplace_front(index, out);
    usize kept = 0;
    for (auto it = decoded_.begin(); it != decoded_.end();)
        if ((kept += it->second.bytes) > kKeptBytes && it != decoded_.begin())
            it = decoded_.erase(it);
        else
            ++it;
    return out;
}

std::shared_ptr<const PbrImage> PbrSurfaceReader::Level(const Decoded& decoded, u32 down, bool srgb) const {
    const u32 last = decoded.levels - 1;
    auto image = std::make_shared<const PbrImage>(decoded.texture, std::min(decoded.first + down, last), srgb);
    for (u32 level = last; level < decoded.first + down && (image->width() > 1 || image->height() > 1); ++level)
        image = image->Halved();
    return image;
}

const PbrSurfaceReader::Corners& PbrSurfaceReader::CornersOf(const wem::Model& model, u32 setA, u32 setB) {
    namespace geom = wem::geom;
    const u32 at = static_cast<u32>(&model - document_.models.data());
    const auto [it, fresh] = corners_.try_emplace({at, setA, setB});
    if (!fresh)
        return it->second;
    for (const wem::Mesh& mesh : model.meshes) {
        geom::RenderMeshDesc desc;
        desc.attributes = {{geom::names::uv(setA), utils::AttributeClass::UV},
                           {geom::names::uv(setB), utils::AttributeClass::UV}};
        const geom::RenderMesh view = geom::BuildRenderMesh(mesh, desc);
        // Less when the mesh has not both.
        if (view.vertices.vertex_stride != 2 * sizeof(Vector2f))
            continue;
        for (const geom::RenderRange& range : view.ranges) {
            std::vector<io::UvCorner>& to = it->second[range.materialSlot];
            to.reserve(to.size() + range.indexCount);
            for (u32 i = 0; i < range.indexCount - range.indexCount % 3; ++i) {
                Vector2f uvs[2];
                std::memcpy(uvs, view.vertices.data.data() + usize{view.indices[range.firstIndex + i]} * sizeof(uvs),
                            sizeof(uvs));
                to.push_back({.uv0 = uvs[0], .uv1 = uvs[1], .normal = {0, 0, 1}, .tangent = {1, 0, 0, 1}});
            }
        }
    }
    return it->second;
}

std::string PbrSurfaceReader::RecipeOf(const wem::Material& material, u32 index) const {
    const wem::CommonMaterial& common = material.Common();
    const wem::PbrDeferredBody* body = common.pbr();
    if (body == nullptr)
        return {};
    std::string recipe;
    bool flat = true;
    const wem::TextureInput* base = Textured(*body, wem::PbrSlot::BaseColor);
    for (const auto& [slot, input] : body->slots) {
        if (!input.hasTexture() || slot == wem::PbrSlot::Environment || slot == wem::PbrSlot::TeamColorMask)
            continue;
        recipe += std::to_string(static_cast<u32>(slot)) + ":" + Describe(input);
        flat = flat && input.uvSet == (base != nullptr ? base->uvSet : 0);
    }
    char factors[256];
    std::snprintf(factors, sizeof(factors), "|%g,%g,%g,%g|%g|%g|%g,%g,%g|%u|%g|%u", body->baseColorFactor.x,
                  body->baseColorFactor.y, body->baseColorFactor.z, body->baseColorFactor.w, body->roughnessFactor,
                  body->metallicFactor, body->emissiveFactor.x, body->emissiveFactor.y, body->emissiveFactor.z,
                  static_cast<u32>(common.blend), common.alphaTestThreshold, static_cast<u32>(common.flags));
    recipe += factors;
    // Two UV sets are joined by the mesh, which is this material's own.
    return flat ? recipe : recipe + "|" + std::to_string(index);
}

std::optional<PbrSurface> PbrSurfaceReader::Read(const wem::Model& model, const wem::ProfileMaterialSet& set,
                                                 u32 material) {
    using Slot = wem::PbrSlot;
    const wem::Material& source = set.materials[material];
    const wem::PbrDeferredBody* body = source.Common().pbr();
    if (body == nullptr)
        return std::nullopt;
    const wem::ElementRef where(wem::ElementKind::Material, material);

    PbrSurface out;
    out.recipe = RecipeOf(source, material);
    out.baseFactor_ = body->baseColorFactor;
    out.roughnessFactor_ = body->roughnessFactor;
    out.metallicFactor_ = body->metallicFactor;
    out.emissiveFactor_ = body->emissiveFactor;

    struct Wanted {
        Slot slot;
        PbrSurface::Map* map;
        PbrSurface::Size* size;
        bool srgb;
        const TextureInput* input = nullptr;
        Decoded decoded;
        wem::Matrix3x2f to;
        f32 across = 0, down = 0; ///< Its texels over one tile of the layout.
    };
    Wanted wanted[] = {{Slot::BaseColor, &out.base_, &out.size, true},
                       {Slot::Normal, &out.normal_, &out.normalSize, false},
                       {Slot::Orm, &out.orm_, &out.size, false},
                       {Slot::Roughness, &out.roughness_, &out.size, false},
                       {Slot::Metallic, &out.metallic_, &out.size, false},
                       {Slot::AmbientOcclusion, &out.occlusion_, &out.size, false},
                       {Slot::Emissive, &out.emissive_, &out.emissiveSize, true}};
    const bool glows = body->emissiveFactor.x > 0 || body->emissiveFactor.y > 0 || body->emissiveFactor.z > 0;
    std::vector<Wanted*> read;
    for (Wanted& w : wanted) {
        w.input = Textured(*body, w.slot);
        if (w.input == nullptr || (w.slot == Slot::Emissive && !glows))
            continue;
        w.decoded = Decode(w.input->texture);
        if (w.decoded.texture != nullptr)
            read.push_back(&w);
        else
            w.input = nullptr;
    }
    if (const TextureInput* base = Textured(*body, Slot::BaseColor))
        out.named = base->texture;
    else if (!read.empty())
        out.named = read.front()->input->texture;

    // The layout every slot is read by: the first of theirs, or none at all,
    // under which each map still repeats a whole number of times over a tile.
    const TextureInput* first = nullptr;
    if (!read.empty()) {
        first = read.front()->input;
        out.layout = *first;
        out.layout.texture = wem::kInvalidIndex;
        out.layout.colorSpace = wem::ColorSpace::Auto;
        const auto fits = [&](const wem::Matrix3x2f& candidate) {
            const wem::Matrix3x2f back = io::InverseUv(candidate);
            return std::all_of(read.begin(), read.end(), [&](const Wanted* w) {
                return w->input->uvSet != out.layout.uvSet || KeepsTiles(Joined(w->input->uvTransform, back));
            });
        };
        std::vector<wem::Matrix3x2f> candidates;
        for (const Wanted* w : read)
            if (w->input->uvSet == out.layout.uvSet)
                candidates.push_back(w->input->uvTransform);
        candidates.push_back({});
        const auto found = std::find_if(candidates.begin(), candidates.end(), fits);
        if (found != candidates.end())
            out.layout.uvTransform = *found;
        else
            diagnostics_.info(wem::DiagCode::LossyKindConversion,
                              source.name + ": its maps repeat at rates no one map holds; they are laid out as its " +
                                  wem::ToString(read.front()->slot),
                              where);
    }
    const wem::Matrix3x2f back = io::InverseUv(out.layout.uvTransform);

    // What another UV set lays out is found through the surface itself.
    std::map<u32, std::shared_ptr<const io::UvRaster>> rasters;
    const auto rasterOf = [&](u32 uvSet) -> std::shared_ptr<const io::UvRaster> {
        const auto [it, fresh] = rasters.try_emplace(uvSet);
        if (!fresh)
            return it->second;
        std::vector<io::UvCorner> corners;
        const Corners& bySlot = CornersOf(model, out.layout.uvSet, uvSet);
        for (u32 slot = 0; slot < set.slotBindings.size(); ++slot)
            if (set.slotBindings[slot].bound(set.defaultLook) &&
                set.slotBindings[slot].byLook[set.defaultLook] == material)
                if (const auto own = bySlot.find(slot); own != bySlot.end())
                    corners.insert(corners.end(), own->second.begin(), own->second.end());
        auto raster = std::make_shared<io::UvRaster>(corners, out.layout.uvTransform);
        if (raster->empty())
            return nullptr;
        if (raster->shared() > kSharedSaid)
            diagnostics_.info(wem::DiagCode::LossyKindConversion,
                              source.name + ": parts of it share their colours but not what UV set " +
                                  std::to_string(uvSet + 1) + " lays out; one part's is written for all",
                              where);
        it->second = std::move(raster);
        return it->second;
    };

    for (Wanted* w : read) {
        const f32 width = static_cast<f32>(std::max(w->decoded.texture->width() >> w->decoded.first, 1u));
        const f32 height = static_cast<f32>(std::max(w->decoded.texture->height() >> w->decoded.first, 1u));
        w->map->wrapU = w->input->wrapU;
        w->map->wrapV = w->input->wrapV;
        if (w->input->uvSet != out.layout.uvSet) {
            w->map->raster = rasterOf(w->input->uvSet);
            w->to = w->input->uvTransform;
            w->across = width;
            w->down = height;
        } else {
            w->to = Joined(w->input->uvTransform, back);
            w->across = std::hypot(w->to.m[0][0] * width, w->to.m[1][0] * height);
            w->down = std::hypot(w->to.m[0][1] * width, w->to.m[1][1] * height);
        }
        w->map->to = w->to;
    }
    // A size holds the finest of the maps that go into it.
    for (PbrSurface::Size* size : {&out.size, &out.normalSize, &out.emissiveSize}) {
        f32 across = 4.0f, down = 4.0f;
        for (const Wanted* w : read)
            if (w->size == size) {
                across = std::max(across, w->across);
                down = std::max(down, w->down);
            }
        const f32 over = std::max(1.0f, std::max(across, down) / static_cast<f32>(maxSize_));
        const auto side = [&](f32 texels) {
            return std::clamp(std::bit_ceil(static_cast<u32>(std::ceil(texels / over - 0.01f))), 4u,
                              std::bit_floor(maxSize_));
        };
        *size = {side(across), side(down)};
    }
    for (Wanted* w : read) {
        const f32 ratio = std::max(w->across / static_cast<f32>(w->size->width),
                                   w->down / static_cast<f32>(w->size->height));
        const u32 down = ratio > 1.0f ? static_cast<u32>(std::lround(std::log2(ratio))) : 0;
        // Laid out on a UV set the mesh has no more: all of it is its mean.
        const bool lost = w->input->uvSet != out.layout.uvSet && w->map->raster == nullptr;
        w->map->image = Level(w->decoded, lost ? 31 : down, w->srgb);
    }

    out.hasNormal = static_cast<bool>(out.normal_);
    out.hasEmission = glows;
    if (out.hasNormal) {
        out.normalRecipe = Describe(*wanted[1].input) + Describe(out.layout);
        if (out.normal_.raster)
            out.normalRecipe += "|" + std::to_string(material);
    }
    if (out.orm_)
        if (const auto made = baked_.find(wanted[2].input->texture); made != baked_.end())
            out.reflectanceInAlpha_ =
                made->second.texture.channelKind(tx::Channel::A) == tx::TextureKind::Specular;
#if WDX_ENABLE_D4
    if (out.metallic_)
        out.steppedMetal_ = !baked_.contains(wanted[4].input->texture) &&
                            io::D4IsCascPath(document_.textures[wanted[4].input->texture].path);
#endif
    return out;
}

} // namespace whiteout::flakes
