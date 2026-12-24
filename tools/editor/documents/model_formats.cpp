#include "documents/model_formats.h"

#include "string_util.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <array>

namespace whiteout::flakes {

namespace {

#if WDX_ENABLE_M2
constexpr bool kM2 = true;
#else
constexpr bool kM2 = false;
#endif
#if WDX_ENABLE_M3
constexpr bool kM3 = true;
#else
constexpr bool kM3 = false;
#endif
#if WDX_ENABLE_D3
constexpr bool kD3 = true;
#else
constexpr bool kD3 = false;
#endif
#if WDX_ENABLE_D2R
constexpr bool kD2r = true;
#else
constexpr bool kD2r = false;
#endif
#if WDX_ENABLE_D4
constexpr bool kD4 = true;
#else
constexpr bool kD4 = false;
#endif
#if WDX_ENABLE_OVERWATCH
constexpr bool kOverwatch = true;
#else
constexpr bool kOverwatch = false;
#endif

constexpr std::string_view kWc3Group = "Warcraft III Model";
constexpr std::string_view kEffectGroup = "PKB Effect";
constexpr std::string_view kWemGroup = "WEM model";
constexpr std::string_view kForeignGroup = "Other Blizzard model";
constexpr std::string_view kD3Group = "Diablo III model";
constexpr std::string_view kD2rGroup = "Diablo II Resurrected model";
constexpr std::string_view kD2rEffectGroup = "Diablo II Resurrected effect";
constexpr std::string_view kD4Group = "Diablo IV model";
constexpr std::string_view kOverwatchGroup = "Overwatch model";

// Order is the order the extensions appear in "All supported".
constexpr std::array kFormats = {
    ModelFormat{".mdx", ModelKind::Wc3Model, ProductId::Wc3, kWc3Group, {}, true},
    ModelFormat{".mdl", ModelKind::Wc3Model, ProductId::Wc3, kWc3Group, {}, true},
    ModelFormat{".pkb", ModelKind::Effect, ProductId::Wc3, kEffectGroup, {}, true},
    ModelFormat{".pkfx", ModelKind::Effect, ProductId::Wc3, kEffectGroup, {}, true},
    // WEM and glTF are in the library whatever this build enables; which
    // profiles one file opens as is the file's answer at open time.
    ModelFormat{".wem", ModelKind::Wem, ProductId::Neutral, kWemGroup, {}, true},
    ModelFormat{".gltf", ModelKind::Gltf, ProductId::Neutral, {}, {}, true},
    ModelFormat{".glb", ModelKind::Gltf, ProductId::Neutral, {}, {}, true},
    ModelFormat{".obj", ModelKind::Dcc, ProductId::Neutral, {}, {}, true},
    ModelFormat{".fbx", ModelKind::Dcc, ProductId::Neutral, {}, {}, true},
    ModelFormat{".m2", ModelKind::ForeignModel, ProductId::Wow, kForeignGroup, "WDX_ENABLE_M2", kM2},
    ModelFormat{".wmo", ModelKind::ForeignModel, ProductId::Wow, kForeignGroup, "WDX_ENABLE_M2", kM2},
    ModelFormat{".m3", ModelKind::ForeignModel, ProductId::Sc2, kForeignGroup, "WDX_ENABLE_M3", kM3},
    ModelFormat{".acr", ModelKind::D3Actor, ProductId::D3, kD3Group, "WDX_ENABLE_D3", kD3},
    ModelFormat{".app", ModelKind::D3Actor, ProductId::D3, kD3Group, "WDX_ENABLE_D3", kD3},
    // A part, a prop or an item: drawn by its own profile, as `.m2` and `.m3` are.
    ModelFormat{".model", ModelKind::ForeignModel, ProductId::D2r, kD2rGroup, "WDX_ENABLE_D2R", kD2r},
    // A unit file, the whole character; the spawn tells it from other JSON.
    ModelFormat{".json", ModelKind::ForeignModel, ProductId::D2r, kD2rGroup, "WDX_ENABLE_D2R", kD2r, false},
    // Its effects: PopcornFX bakes, as `.pkb` is, opened alone the same way.
    ModelFormat{".particles", ModelKind::Effect, ProductId::D2r, kD2rEffectGroup, "WDX_ENABLE_D2R", kD2r},
    // Diablo IV's actors and appearances, under Diablo III's extensions, and
    // its animations, each on its own appearance. Only its storage names them
    // (`base:`), so the dialogs leave them out.
    ModelFormat{".acr", ModelKind::ForeignModel, ProductId::D4, kD4Group, "WDX_ENABLE_D4", kD4, false},
    ModelFormat{".app", ModelKind::ForeignModel, ProductId::D4, kD4Group, "WDX_ENABLE_D4", kD4, false},
    ModelFormat{".ani", ModelKind::ForeignModel, ProductId::D4, kD4Group, "WDX_ENABLE_D4", kD4, false},
    // Overwatch's models, under Diablo II Resurrected's extension, and its heroes
    // and entities: its storage alone names them too.
    ModelFormat{".model", ModelKind::ForeignModel, ProductId::Overwatch, kOverwatchGroup, "WDX_ENABLE_OVERWATCH",
                kOverwatch, false},
    ModelFormat{".stu", ModelKind::ForeignModel, ProductId::Overwatch, kOverwatchGroup, "WDX_ENABLE_OVERWATCH",
                kOverwatch, false},
};

// The game whose storage roots its names as @p path starts, which no other
// game's does; Neutral for any other path.
ProductId StorageGameOf(std::string path) {
    for (char& c : path)
        c = c == '\\' ? '/' : c;
    const auto startsWith = [&](std::string_view root) {
        return path.size() >= root.size() && tools::EqualsIgnoreCase(std::string_view(path).substr(0, root.size()), root);
    };
    if (startsWith("base:"))
        return ProductId::D4;
    if (startsWith("contentmanifestfiles/windows-"))
        return ProductId::Overwatch;
    return ProductId::Neutral;
}

} // namespace

std::span<const ModelFormat> ModelFormats() {
    return kFormats;
}

const ModelFormat* FindModelFormat(const std::filesystem::path& path) {
    const std::string ext = io::PathToUtf8(path.extension());
    // An extension two games share is the game whose storage names the path.
    const ProductId storage = StorageGameOf(io::PathToUtf8(path));
    const ModelFormat* any = nullptr;
    for (const ModelFormat& f : kFormats) {
        if (!tools::EqualsIgnoreCase(ext, f.extension))
            continue;
        const bool named = f.game == ProductId::D4 || f.game == ProductId::Overwatch;
        if (storage == (named ? f.game : ProductId::Neutral))
            return &f;
        if (!any)
            any = &f;
    }
    return any;
}

std::vector<FileFilter> OpenDialogFilters() {
    std::vector<FileFilter> filters;
    filters.push_back({"All supported", {}});
    for (const ModelFormat& f : kFormats) {
        if (!f.compiled || !f.offered)
            continue;
        const std::string_view bare = f.extension.substr(1);
        std::string& all = filters.front().extensions;
        if (!all.empty())
            all += ',';
        all += bare;
        if (f.filterGroup.empty())
            continue;
        FileFilter* group = nullptr;
        for (FileFilter& existing : filters)
            if (existing.name == f.filterGroup)
                group = &existing;
        if (!group)
            group = &filters.emplace_back(FileFilter{std::string(f.filterGroup), {}});
        if (!group->extensions.empty())
            group->extensions += ',';
        group->extensions += bare;
    }
    return filters;
}

SaveSuggestion SuggestSave(const std::filesystem::path& model, std::string_view title, std::string_view extension) {
    SaveSuggestion out;
    std::error_code ec;
    if (std::filesystem::is_regular_file(model, ec)) {
        const std::filesystem::path full = std::filesystem::absolute(model, ec);
        out.folder = full.parent_path().make_preferred();
    }
    // Overwatch's storage calls its files by GUID; the title has a hero's name.
    const bool titled = model.empty() || StorageGameOf(io::PathToUtf8(model)) == ProductId::Overwatch;
    out.name = titled ? std::string(title) : io::PathToUtf8(model.stem());
    for (char& c : out.name)
        if (static_cast<unsigned char>(c) < 0x20 || std::string_view("<>:\"/\\|?*").find(c) != std::string_view::npos)
            c = '_';
    // Windows drops these from a name's end.
    while (!out.name.empty() && (out.name.back() == ' ' || out.name.back() == '.'))
        out.name.pop_back();
    if (out.name.empty())
        out.name = "model";
    out.name += '.';
    out.name += extension;
    return out;
}

} // namespace whiteout::flakes
