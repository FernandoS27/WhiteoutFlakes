#include "ui/texture_view.h"

#include "io/wem/wem_replaceables.h"
#include "localization.h"
#include "renderer/model/model_instance.h"
#include "renderer/model/model_source_utils.h"
#include "texture_thumbnail_cache.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <map>
#include <memory>
#include <optional>
#include <string_view>
#include <utility>

namespace whiteout::flakes {

namespace {

constexpr ReplaceableTexture kReplaceables[] = {
    {1, "tex.replaceable.team_colour"},     {2, "tex.replaceable.team_glow"},
    {11, "tex.replaceable.cliff"},          {31, "tex.replaceable.tree_lordaeron"},
    {32, "tex.replaceable.tree_ashenvale"}, {33, "tex.replaceable.tree_barrens"},
    {34, "tex.replaceable.tree_northrend"}, {35, "tex.replaceable.tree_mushroom"},
    {36, "tex.replaceable.tree_ruins"},     {37, "tex.replaceable.tree_outland"},
};

} // namespace

std::span<const ReplaceableTexture> KnownReplaceables() {
    return kReplaceables;
}

} // namespace whiteout::flakes

namespace whiteout::flakes::ui {

namespace {

/// What ShowReplaceables was last given, and the files found with it: finding
/// one reads the storage, and a panel asks every frame.
struct ShownReplaceables {
    std::optional<io::ReplaceableScene> scene;
    io::IContentProvider* provider = nullptr;
    std::shared_ptr<const io::ReplaceableTables> tables;
    std::map<std::pair<u32, io::ReplaceableMap>, std::string> keys;
};
ShownReplaceables g_shown;

} // namespace

void ShowReplaceables(const io::ReplaceableScene* scene, io::IContentProvider* provider) {
    auto tables = io::CurrentReplaceableTables();
    const bool same = scene ? g_shown.scene == *scene : !g_shown.scene;
    if (same && g_shown.provider == provider && g_shown.tables == tables)
        return;
    g_shown = {scene ? std::optional(*scene) : std::nullopt, provider, std::move(tables), {}};
}

std::string ImageKey(const ::whiteout::models::wem::Document& document, u32 texture) {
    if (texture >= document.textures.size())
        return {};
    const ::whiteout::models::wem::TextureRef& ref = document.textures[texture];
    if (ref.replaceableId == 0 || !g_shown.scene)
        return renderer::model::NormalizeTextureKey(std::string_view(ref.path));
    const auto [found, asked] =
        g_shown.keys.try_emplace({ref.replaceableId, io::MapOfTexture(document, texture)});
    if (asked)
        found->second = renderer::model::NormalizeTextureKey(
            std::string_view(io::ReplaceableFile(document, texture, *g_shown.scene, g_shown.provider)));
    return found->second;
}

bool IsTeamReplaceable(u32 id) {
    return id == 1 || id == 2;
}

std::string TextureLabel(const ::whiteout::models::wem::Document& document, u32 texture) {
    if (texture >= document.textures.size())
        return "-";
    const ::whiteout::models::wem::TextureRef& ref = document.textures[texture];
    char buffer[200];
    if (ref.replaceableId != 0) {
        const char* known = nullptr;
        for (const ReplaceableTexture& entry : KnownReplaceables())
            if (entry.id == ref.replaceableId)
                known = i18n::tr(entry.key);
        if (known)
            std::snprintf(buffer, sizeof(buffer), "[%u] %s", texture, known);
        else
            std::snprintf(buffer, sizeof(buffer), "[%u] %s %u", texture, i18n::tr("tex.field.replaceable"),
                          ref.replaceableId);
        return buffer;
    }
    const auto cut = ref.path.find_last_of("/\\");
    std::snprintf(buffer, sizeof(buffer), "[%u] %s", texture,
                  (cut == std::string::npos ? ref.path : ref.path.substr(cut + 1)).c_str());
    return buffer;
}

ImU32 TeamSwatch(const renderer::model::Actor* focus) {
    const u32 bgr = focus ? focus->teamColor : 0x000000FFu;
    return IM_COL32(bgr & 0xFF, (bgr >> 8) & 0xFF, (bgr >> 16) & 0xFF, 255);
}

void DrawCheckers(ImDrawList* dl, ImVec2 a, ImVec2 b, f32 cell) {
    const ImU32 dark = IM_COL32(60, 60, 60, 255);
    const ImU32 light = IM_COL32(100, 100, 100, 255);
    dl->AddRectFilled(a, b, dark);
    for (f32 y = a.y; y < b.y; y += cell)
        for (f32 x = a.x; x < b.x; x += cell) {
            const int ix = static_cast<int>((x - a.x) / cell);
            const int iy = static_cast<int>((y - a.y) / cell);
            if ((ix + iy) % 2 == 0)
                dl->AddRectFilled(ImVec2(x, y), ImVec2(std::min(x + cell, b.x), std::min(y + cell, b.y)),
                                  light);
        }
}

void FittedRect(int width, int height, ImVec2 a, ImVec2 b, ImVec2* lo, ImVec2* hi) {
    *lo = a;
    *hi = b;
    if (width <= 0 || height <= 0)
        return;
    const f32 boxW = b.x - a.x;
    const f32 boxH = b.y - a.y;
    const f32 scale = std::min(boxW / static_cast<f32>(width), boxH / static_cast<f32>(height));
    const f32 w = static_cast<f32>(width) * scale;
    const f32 h = static_cast<f32>(height) * scale;
    *lo = ImVec2(a.x + (boxW - w) * 0.5f, a.y + (boxH - h) * 0.5f);
    *hi = ImVec2(lo->x + w, lo->y + h);
}

void DrawFitted(ImDrawList* dl, gfx::TextureHandle texture, int width, int height, ImVec2 a, ImVec2 b) {
    if (width <= 0 || height <= 0)
        return;
    ImVec2 lo, hi;
    FittedRect(width, height, a, b, &lo, &hi);
    dl->AddImage(static_cast<ImTextureID>(static_cast<std::uint64_t>(texture)), lo, hi);
}

void DrawThumbnail(ImDrawList* dl, tools::TextureThumbnailCache* cache, u64 frame,
                   const ::whiteout::models::wem::Document& document, u32 texture,
                   const renderer::model::Actor* focus, ImVec2 a, ImVec2 b) {
    if (texture < document.textures.size() && cache) {
        const ::whiteout::models::wem::TextureRef& ref = document.textures[texture];
        if (IsTeamReplaceable(ref.replaceableId)) {
            dl->AddRectFilled(a, b, TeamSwatch(focus), 3.0f);
            return;
        }
        const std::string key = ImageKey(document, texture);
        if (!key.empty()) {
            const tools::TextureThumbnail& image = cache->Acquire(key, frame);
            if (image.ok) {
                DrawCheckers(dl, a, b, 4.0f);
                DrawFitted(dl, image.texture, image.width, image.height, a, b);
                return;
            }
        }
    }
    dl->AddRect(a, b, ImGui::GetColorU32(ImGuiCol_Border), 3.0f);
}

} // namespace whiteout::flakes::ui
