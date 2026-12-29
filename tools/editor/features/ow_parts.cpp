#include "features/ow_parts.h"

#include "documents/document_loader.h"
#include "documents/document_manager.h"
#include "io/file_content_provider.h"
#include "io/ow/ow_asset_cache.h"
#include "io/ow/ow_model_adapter.h"
#include "io/ow/ow_names.h"
#include "io/ow/ow_skins.h"
#include "io/smart/ow/ow_listed.h"
#include "localization.h"
#include "renderer/model/model_loader.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"

#include <whiteout/models/ow/guid.h>

#include <algorithm>
#include <cstdio>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace whiteout::flakes {

namespace {

std::string Hex(u64 number) {
    char text[24];
    std::snprintf(text, sizeof(text), "%llX", static_cast<unsigned long long>(number));
    return text;
}

/// The skin a team's is made from, which it numbers in its upper half; else itself.
struct TeamSkin {
    u64 base = 0;
    int team = 0;
};
TeamSkin TeamOf(u64 skin) {
    constexpr u64 kIsTeams = u64{1} << 47;
    constexpr u64 kUpper = u64{0xFFFF} << 32;
    if ((skin & kIsTeams) == 0)
        return {skin, 0};
    return {skin & ~kUpper, static_cast<int>((skin & kUpper & ~kIsTeams) >> 32)};
}

/// `heroes\ana\atlanta_reign_away\ana_atlanta_reign_away.stu` as "Atlanta Reign Away".
std::string SkinName(const io::OwNames* names, u64 skin) {
    std::string path(names ? names->PathOf(skin) : std::string_view{});
    const usize end = path.rfind('\\');
    const usize start = end == std::string::npos || end == 0 ? std::string::npos : path.rfind('\\', end - 1);
    if (start == std::string::npos)
        return Hex(::whiteout::models::ow::assetIndex(skin));
    std::string name = path.substr(start + 1, end - start - 1);
    if (name == "unk") // Whoever named its files did not know it either.
        return Hex(::whiteout::models::ow::assetIndex(skin));
    bool first = true;
    for (char& c : name) {
        if (c == '_')
            c = ' ';
        else if (first && c >= 'a' && c <= 'z')
            c = static_cast<char>(c - 'a' + 'A');
        first = c == ' ';
    }
    return name;
}

class OwPartsImpl final : public OwParts {
public:
    OwPartsImpl(renderer::RenderService& service, DocumentManager& documents, DocumentLoader& loader)
        : service_(service), documents_(documents), loader_(loader) {}

    Rows List() const override {
        Rows out;
        const auto adapter = Adapter();
        if (!adapter)
            return out;
        const auto parts = adapter->Parts();
        for (u32 i = 0; i < parts.size(); ++i) {
            const io::OwModelAdapter::Part& part = parts[i];
            if (part.left != io::OwSurface::Left::No) {
                std::vector<Row>& rows =
                    part.left == io::OwSurface::Left::Unseen ? out.unseen : out.noShader;
                rows.push_back(
                    {.number = static_cast<i32>(rows.size()) + 1, .shown = part.shown, .part = i});
                continue;
            }
            if (part.piece == 0 ? !part.id || WholeBody(*adapter, i) : part.id.has_value())
                continue;
            std::vector<Row>& rows = part.piece == 0 ? out.groups : out.carried;
            const io::OwPiece& piece = adapter->Pieces()[part.piece];
            rows.push_back(
                {.number = static_cast<i32>(rows.size()) + 1,
                 .id = Hex(part.id ? *part.id : ::whiteout::models::ow::assetIndex(piece.entity)),
                 .name = io::overwatch::TitleOf(part.name),
                 .listed = part.id ? io::OwPartId(piece.file, *part.id) : io::OwFileId(piece.file),
                 .shown = part.shown,
                 .part = i});
        }
        // Two pistols are two rows.
        for (std::vector<Row>* rows : {&out.carried, &out.groups}) {
            std::map<std::string, int> all, sofar;
            for (const Row& row : *rows)
                ++all[row.name];
            for (Row& row : *rows)
                if (!row.name.empty() && all[row.name] > 1) {
                    const std::string name = row.name;
                    row.name += " " + std::to_string(++sofar[name]);
                }
        }
        const io::OwCatalog* catalog = service_.Loader().OwCache().Catalog();
        const auto looks = catalog && adapter->ModelGuid() != 0 ? catalog->LooksOf(adapter->ModelGuid())
                                                                : std::span<const io::OwCatalog::KnownLook>{};
        for (const io::OwCatalog::KnownLook& look : looks)
            if (looks.size() > 1)
                out.looks.push_back({Hex(::whiteout::models::ow::assetIndex(look.look)), look.onMaps,
                                     look.look == adapter->LookGuid(), look.look});
        if (skinsOf_ != adapter->SkinModelGuid())
            FindSkins(adapter->SkinModelGuid());
        if (skins_.size() > 1)
            out.skins = skins_;
        for (Skin& skin : out.skins)
            skin.worn = skin.guid == adapter->SkinGuid();
        return out;
    }

    void SetShown(const Row& row, bool shown) override {
        const auto adapter = Adapter();
        if (!adapter)
            return;
        adapter->SetPartShown(row.part, shown);
        service_.Loader().RestyleOwModel(documents_.ActiveState().focusActor);
    }

    void Wear(const Look& look) override {
        const auto adapter = Adapter();
        if (!adapter || look.worn)
            return;
        service_.Loader().OwCache().ChooseLook(adapter->ModelGuid(), look.guid);
        loader_.ReloadActiveModel();
    }

    void Wear(const Skin& skin) override {
        const auto adapter = Adapter();
        if (!adapter || skin.worn)
            return;
        service_.Loader().OwCache().ChooseSkin(adapter->OpenedGuid(), skin.guid);
        loader_.ReloadActiveModel();
    }

private:
    void FindSkins(u64 model) const {
        skinsOf_ = model;
        skins_.clear();
        if (model == 0)
            return;
        const auto* files =
            dynamic_cast<const io::FileContentProvider*>(service_.Scene().ActiveContentProvider());
        const auto names = files ? files->OverwatchNames() : nullptr;
        const std::vector<u64> bringing = service_.Loader().OwCache().Skins().Bringing(model);
        // A league's skin comes with those of its teams after it, in the order of their numbers.
        std::vector<std::pair<std::string, u64>> sorted;
        for (const u64 skin : bringing)
            sorted.emplace_back(SkinName(names.get(), TeamOf(skin).base), skin);
        std::ranges::sort(sorted);
        for (auto& [name, skin] : sorted) {
            const int team = TeamOf(skin).team;
            skins_.push_back({team != 0 ? i18n::Formatted("toolbar.ow_parts.skins.team", name, team) : std::move(name),
                              false, skin});
        }
    }

    static bool WholeBody(const io::OwModelAdapter& adapter, u32 part) {
        return std::ranges::all_of(adapter.Geosets(), [&](const auto& geoset) {
            const std::vector<u32>& any = geoset.anyOf;
            return geoset.piece != 0 || (any.size() == 1 && any[0] == part) ||
                   std::ranges::find(geoset.needed, part) != geoset.needed.end();
        });
    }

    std::shared_ptr<io::OwModelAdapter> Adapter() const {
        return service_.Loader().OwAdapterOf(documents_.ActiveState().focusActor);
    }

    renderer::RenderService& service_;
    DocumentManager& documents_;
    DocumentLoader& loader_;
    // The list is asked for each frame it is open.
    mutable u64 skinsOf_ = 0;
    mutable std::vector<Skin> skins_;
};

} // namespace

std::unique_ptr<OwParts> MakeOwParts(renderer::RenderService& service, DocumentManager& documents,
                                     DocumentLoader& loader) {
    return std::make_unique<OwPartsImpl>(service, documents, loader);
}

} // namespace whiteout::flakes
