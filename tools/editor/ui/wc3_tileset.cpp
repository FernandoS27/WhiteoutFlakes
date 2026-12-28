#include "ui/wc3_tileset.h"

#include "app/viewer_app.h"
#include "documents/document.h"
#include "documents/document_loader.h"
#include "documents/document_manager.h"
#include "io/wc3/replaceable_resolver.h"
#include "localization.h"
#include "renderer/assets/replaceable_texture_manager.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"
#include "ui/ui_context.h"
#include "whiteout/flakes/content_provider.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <imgui.h>

#include <algorithm>
#include <array>
#include <vector>

namespace whiteout::flakes::ui {

namespace {

/// In `io::Tileset`'s order.
constexpr std::array<const char*, static_cast<usize>(io::Tileset::Count)> kTilesetKeys = {
    "tileset.lordaeron_summer", "tileset.ashenvale",       "tileset.barrens",
    "tileset.northrend",        "tileset.felwood",         "tileset.dungeon",
    "tileset.cityscape",        "tileset.lordaeron_fall",  "tileset.lordaeron_winter",
    "tileset.outland",          "tileset.sunken_ruins",    "tileset.icecrown",
    "tileset.dalaran_ruins",    "tileset.black_citadel",   "tileset.underground",
    "tileset.village",          "tileset.dalaran",         "tileset.village_fall",
    "tileset.cityscape_ruins",  "tileset.lordaeron_capital", "tileset.lordaeron_capital_ruins",
    "tileset.undercity",
};

io::ReplaceableScene Shown(ViewerApp& app) {
    return ReplaceablesShown(app.Service(), app.Documents().ActiveState());
}

std::string_view FileName(std::string_view path) {
    const auto slash = path.find_last_of("/\\");
    return slash == std::string_view::npos ? path : path.substr(slash + 1);
}

} // namespace

const char* TilesetLabel(io::Tileset tileset) {
    const auto i = static_cast<usize>(tileset);
    return i < kTilesetKeys.size() ? i18n::tr(kTilesetKeys[i]) : "";
}

std::string TilesetLabels(std::string_view letters) {
    std::string out;
    for (const char letter : letters) {
        const auto tileset = io::TilesetOfLetter(letter);
        if (!tileset)
            continue;
        if (!out.empty())
            out += ", ";
        out += TilesetLabel(*tileset);
    }
    return out;
}

void Wc3TilesetMenus::Build() {
    BuildTilesets();
    BuildTextures();
    BuildBlight();
}

void Wc3TilesetMenus::BuildTilesets() {
    if (!ImGui::BeginMenu(i18n::tr("menu.view.tileset")))
        return;
    ViewerApp& app = ctx_.app;
    const io::Tileset current = io::GetCurrentTileset();
    for (u8 i = 0; i < static_cast<u8>(io::Tileset::Count); ++i) {
        const auto tileset = static_cast<io::Tileset>(i);
        if (!ImGui::MenuItem(TilesetLabel(tileset), nullptr, tileset == current) || tileset == current)
            continue;
        app.Service().SetTileset(tileset);
        ctx_.MarkSettingsDirty();
        // The model itself may be one the tileset has another copy of. An edit
        // session's buffer is no file, and keeps what it has.
        const DocumentState& state = app.Documents().ActiveState();
        const io::IContentProvider* provider = app.Service().Scene().ActiveContentProvider();
        if (state.mode != ViewerMode::Edit && provider &&
            provider->VariesByTileset(io::PathToUtf8(state.modelPath)))
            app.Loader().ReloadActiveModel();
    }
    ImGui::EndMenu();
}

void Wc3TilesetMenus::BuildTextures() {
    const io::ReplaceableScene shown = Shown(ctx_.app);
    const auto tables = io::CurrentReplaceableTables();
    std::vector<io::ReplaceableRow> rows;
    for (io::ReplaceableRow& row : tables->RowsFor(shown.Of(0)))
        // One bridge has a destructable for each way it lies: they look alike.
        if (std::none_of(rows.begin(), rows.end(),
                         [&](const io::ReplaceableRow& other) { return other.texture == row.texture; }))
            rows.push_back(std::move(row));
    if (rows.size() < 2 || !ImGui::BeginMenu(i18n::tr("menu.view.tileset.texture")))
        return;
    renderer::RenderService& service = ctx_.app.Service();
    const auto pick = [&](std::string row) {
        service.Scene().SetReplaceableRow(std::move(row));
        service.Replaceables().RereadFiles();
    };
    const bool followed = std::none_of(rows.begin(), rows.end(),
                                       [&](const io::ReplaceableRow& row) { return row.id == shown.row; });
    if (ImGui::MenuItem(i18n::tr("menu.view.tileset.follow"), nullptr, followed) && !followed)
        pick({});
    ImGui::Separator();
    for (const io::ReplaceableRow& row : rows) {
        ImGui::PushID(row.id.c_str());
        const std::string file(FileName(row.texture));
        const bool picked = row.id == shown.row;
        if (ImGui::MenuItem(row.name.empty() ? row.id.c_str() : row.name.c_str(), file.c_str(), picked) && !picked)
            pick(row.id);
        if (const std::string tilesets = TilesetLabels(row.tilesets); !tilesets.empty())
            ImGui::SetItemTooltip("%s", tilesets.c_str());
        ImGui::PopID();
    }
    ImGui::EndMenu();
}

void Wc3TilesetMenus::BuildBlight() {
    io::ReplaceableScene shown = Shown(ctx_.app);
    const auto tables = io::CurrentReplaceableTables();
    const std::vector<io::ReplaceableRow> rows = tables->RowsFor(shown.Of(0));
    if (rows.empty())
        return;
    renderer::RenderService& service = ctx_.app.Service();
    bool blighted = shown.blighted;
    shown.blighted = true;
    const io::ReplaceableMap map =
        shown.tier == Wc3ArtTier::Classic ? io::ReplaceableMap::Plain : io::ReplaceableMap::Diffuse;
    std::string file = tables->Resolve(shown.Of(rows.front().replaceableId, map)).files.front();
    if (file != blightFile_) {
        io::IContentProvider* provider = service.Scene().ActiveContentProvider();
        blightThere_ = provider && provider->ReadFile(file).has_value();
        blightFile_ = std::move(file);
    }
    if (!blightThere_)
        return;
    if (ImGui::MenuItem(i18n::tr("menu.view.blighted"), nullptr, &blighted)) {
        service.Scene().SetBlighted(blighted);
        service.Replaceables().RereadFiles();
    }
    ImGui::SetItemTooltip("%s", i18n::tr("menu.view.blighted.tip"));
}

} // namespace whiteout::flakes::ui
