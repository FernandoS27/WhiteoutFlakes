#include "features/d4_wardrobe.h"

#include "documents/document_loader.h"
#include "documents/document_manager.h"
#include "features/d4_outfit_presets.h"
#include "io/d4/d4_asset_cache.h"
#include "io/d4/d4_model_adapter.h"
#include "io/d4/d4_player.h"
#include "renderer/model/model_loader.h"
#include "renderer/render_service.h"
#include "settings_ini.h"
#include "string_util.h"

#include <whiteout/sno/core_toc.h>
#include <whiteout/sno/d4/actor.h>
#include <whiteout/sno/d4/game.h>
#include <whiteout/sno/d4/player.h>
#include <whiteout/sno/sno_types.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <map>
#include <optional>

namespace whiteout::flakes {

namespace {

namespace d4 = ::whiteout::sno::d4;
using io::D4PlayerDesc;
using io::D4Slot;

static_assert(D4Wardrobe::kChest == static_cast<i32>(D4Slot::Chest) &&
                  D4Wardrobe::kLegs == static_cast<i32>(D4Slot::Legs) &&
                  D4Wardrobe::kGloves == static_cast<i32>(D4Slot::Gloves) &&
                  D4Wardrobe::kBoots == static_cast<i32>(D4Slot::Boots) &&
                  D4Wardrobe::kHelm == static_cast<i32>(D4Slot::Helm) &&
                  D4Wardrobe::kBarding == static_cast<i32>(D4Slot::MountBody) &&
                  D4Wardrobe::kMainHand == static_cast<i32>(io::kD4Slots),
              "D4Wardrobe's rows are io::D4Slot's, then the hands");

constexpr sno::SnoGroup kLookGroups[4] = {sno::SnoGroup::Face, sno::SnoGroup::HairStyle, sno::SnoGroup::FacialHair,
                                          sno::SnoGroup::Jewelry};
// The weapons' `eBodySlot`s: main hand, off hand.
constexpr i32 kMainHandBodySlot = 10;
constexpr i32 kOffHandBodySlot = 9;

std::filesystem::path PresetFile() {
    return SettingsIniPath().parent_path() / "d4_outfits.ini";
}

bool Placeholder(const std::string& name) {
    return name.find("Bad Data") != std::string::npos;
}

class D4WardrobeImpl final : public D4Wardrobe {
public:
    D4WardrobeImpl(renderer::RenderService& service, DocumentManager& documents, DocumentLoader& loader)
        : service_(service), documents_(documents), loader_(loader) {}

    std::vector<SlotRow> Slots() const override {
        std::vector<SlotRow> rows;
        const auto f = Current();
        if (!f || !io::IsD4Dressed(*f->actor))
            return rows;
        const auto row = [&](i32 slot, const D4PlayerDesc::Slot& s, bool dyed) {
            rows.push_back({slot, EntryOf(*f->game, s.item), EntryOf(*f->game, s.dye), dyed});
        };
        if (f->actor->playerClass < 0) {
            const usize mount = static_cast<usize>(D4Slot::MountBody);
            row(static_cast<i32>(mount), f->desc.slots[mount], true);
            return rows;
        }
        for (const D4Slot s : {D4Slot::Helm, D4Slot::Chest, D4Slot::Gloves, D4Slot::Legs, D4Slot::Boots})
            row(static_cast<i32>(s), f->desc.slots[static_cast<usize>(s)], true);
        row(kMainHand, f->desc.mainHand, false);
        row(kOffHand, f->desc.offHand, false);
        return rows;
    }

    std::vector<Entry> Items(i32 slot, std::string_view filter, usize max) override {
        std::vector<Entry> out;
        const auto f = Current();
        if (!f)
            return out;
        IndexInstall(*f->game);
        const i32 bodySlot = slot == kMainHand  ? kMainHandBodySlot
                             : slot == kOffHand ? kOffHandBodySlot
                                                : io::D4BodySlot(static_cast<D4Slot>(slot));
        const i32 cls = f->actor->playerClass;
        for (const Indexed& it : items_) {
            if (out.size() >= max)
                break;
            if (it.bodySlot != bodySlot || (cls >= 0 && cls < 8 && !it.classes[static_cast<usize>(cls)]))
                continue;
            if (tools::ContainsIgnoreCase(it.name, filter))
                out.push_back({it.name, it.snoId});
        }
        return out;
    }

    std::vector<Entry> Dyes() override {
        const auto f = Current();
        if (!f)
            return {};
        IndexInstall(*f->game);
        return dyes_;
    }

    void SetItem(i32 slot, i32 snoId) override {
        Change([&](D4PlayerDesc& d) { SlotOf(d, slot).item = snoId; });
    }

    void SetDye(i32 slot, i32 snoId) override {
        Change([&](D4PlayerDesc& d) { SlotOf(d, slot).dye = snoId; });
    }

    std::vector<LookRow> Looks() const override {
        std::vector<LookRow> rows;
        const auto f = Current();
        if (!f || f->actor->playerClass < 0)
            return rows;
        const i32 selected[4] = {f->desc.face, f->desc.hairStyle, f->desc.facialHair, f->desc.jewelry};
        for (usize l = 0; l < 4; ++l)
            rows.push_back({static_cast<Look>(l), Choices(*f->game, l, f->actor->playerClass), selected[l]});
        return rows;
    }

    void SetLook(Look look, i32 snoId) override {
        Change([&](D4PlayerDesc& d) { LookOf(d, look) = snoId; });
    }

    bool Sheathed() const override {
        const auto f = Current();
        return f && f->desc.sheathed;
    }

    void SetSheathed(bool sheathed) override {
        Change([&](D4PlayerDesc& d) { d.sheathed = sheathed; });
    }

    i32 Form() const override {
        const auto f = Current();
        return f && io::IsD4Druid(*f->actor) ? static_cast<i32>(f->desc.form) : -1;
    }

    void SetForm(i32 form) override {
        if (form >= 0 && static_cast<usize>(form) < io::kD4Forms)
            Change([&](D4PlayerDesc& d) { d.form = static_cast<io::D4Form>(form); });
    }

    usize TierCount() const override {
        const auto f = Current();
        const d4::PlayerClass* pc = f ? ClassOf(*f->game, *f->actor) : nullptr;
        return pc ? pc->tiers.size() : 0;
    }

    usize NpcLookCount() const override {
        const auto f = Current();
        return f && f->actor->npc ? f->actor->npc->looks.size() : 0;
    }

    i32 NpcLook() const override {
        const auto f = Current();
        return f ? f->desc.npcLook : 0;
    }

    void SetNpcLook(i32 look) override {
        Change([&](D4PlayerDesc& d) { d.npcLook = look; });
    }

    void WearTier(usize tier) override {
        const auto f = Current();
        const d4::PlayerClass* pc = f ? ClassOf(*f->game, *f->actor) : nullptr;
        if (!pc || tier >= pc->tiers.size())
            return;
        D4PlayerDesc d = D4PlayerDesc::Tier(*f->game, *f->actor, pc->tiers[tier]);
        d.form = f->desc.form;
        Apply(*f, d);
    }

    void Undress() override {
        if (const auto f = Current()) {
            D4PlayerDesc d = D4PlayerDesc::Bare(*f->game, *f->actor);
            d.form = f->desc.form;
            Apply(*f, d);
        }
    }

    std::vector<std::string> Missing() const override {
        const auto adapter = service_.Loader().D4AdapterOf(documents_.ActiveState().focusActor);
        return adapter ? adapter->MissingComponents() : std::vector<std::string>{};
    }

    std::vector<std::string> PresetNames() const override {
        return ListD4OutfitPresets(PresetFile());
    }

    bool SavePreset(std::string_view name) override {
        const auto f = Current();
        if (!f || name.empty())
            return false;
        const d4::Game& game = *f->game;
        D4OutfitPreset preset;
        for (const SlotRow& row : Slots()) {
            preset.items[static_cast<usize>(row.slot)] = NameOf(game, row.item.snoId);
            preset.dyes[static_cast<usize>(row.slot)] = NameOf(game, row.dye.snoId);
        }
        const i32 looks[4] = {f->desc.face, f->desc.hairStyle, f->desc.facialHair, f->desc.jewelry};
        for (usize l = 0; l < 4; ++l)
            preset.looks[l] = NameOf(game, looks[l]);
        preset.sheathed = f->desc.sheathed;
        WriteD4OutfitPreset(PresetFile(), name, preset);
        return true;
    }

    bool LoadPreset(std::string_view name) override {
        const auto f = Current();
        if (!f)
            return false;
        const D4OutfitPreset preset = ReadD4OutfitPreset(PresetFile(), name);
        if (preset.Empty())
            return false;
        const d4::Game& game = *f->game;
        const auto find = [&](sno::SnoGroup group, const std::string& n) {
            if (n.empty())
                return -1;
            const sno::TocEntry* e = game.find(group, n);
            if (!e)
                std::fprintf(stderr, "[d4] outfit '%.*s': no %s named '%s'\n", static_cast<int>(name.size()),
                             name.data(), sno::snoGroupName(group), n.c_str());
            return e ? e->snoId : -1;
        };
        D4PlayerDesc d;
        for (usize r = 0; r < D4OutfitPreset::kRows; ++r) {
            D4PlayerDesc::Slot& s = SlotOf(d, static_cast<i32>(r));
            s.item = find(sno::SnoGroup::Item, preset.items[r]);
            s.dye = find(sno::SnoGroup::Dye, preset.dyes[r]);
        }
        for (usize l = 0; l < 4; ++l)
            LookOf(d, static_cast<Look>(l)) = find(kLookGroups[l], preset.looks[l]);
        d.sheathed = preset.sheathed;
        d.form = f->desc.form;
        Apply(*f, d);
        return true;
    }

    bool DressOnOpen(std::string_view path, std::string_view outfit, std::vector<std::string>& issues) override {
        io::D4AssetCache& cache = service_.Loader().D4Cache();
        const d4::Game* game = cache.Game();
        if (!game) {
            issues.push_back("no Diablo IV install is open");
            return false;
        }
        // `base:meta\Actor\barbarianM.acr`: the actor is its stem.
        std::string name(path.substr(path.find_last_of("\\/:") + 1));
        name = name.substr(0, name.rfind('.'));
        const sno::TocEntry* e = game->find(sno::SnoGroup::Actor, name);
        const auto actor = e ? game->actor(e->snoId) : std::nullopt;
        if (!actor) {
            issues.push_back("no Diablo IV actor is named '" + name + "'");
            return false;
        }
        cache.SetOutfit(actor->snoId, D4PlayerDesc::Parse(*game, *actor, outfit, &issues));
        return true;
    }

private:
    struct Focus {
        const d4::Game* game = nullptr;
        const d4::Actor* actor = nullptr;
        D4PlayerDesc desc;
    };

    // The focus actor when it is a Diablo IV player or mount, and what it
    // wears. Read once per actor: the ribbon asks every frame.
    std::optional<Focus> Current() const {
        const auto adapter = service_.Loader().D4AdapterOf(documents_.ActiveState().focusActor);
        if (!adapter || !adapter->Dressed() || adapter->ActorId() < 0)
            return std::nullopt;
        io::D4AssetCache& cache = service_.Loader().D4Cache();
        const d4::Game* game = cache.Game();
        if (!game)
            return std::nullopt;
        if (adapter->ActorId() != actorId_ || game != actorGame_) {
            actorId_ = adapter->ActorId();
            actorGame_ = game;
            actor_ = game->actor(actorId_);
            bare_.reset();
            playerClass_.reset();
            classRead_ = false;
            choices_ = {};
        }
        if (!actor_ || !(io::IsD4Dressed(*actor_) || io::IsD4Npc(*actor_)))
            return std::nullopt;
        if (const D4PlayerDesc* worn = cache.OutfitFor(actorId_))
            return Focus{game, &*actor_, *worn};
        if (!bare_)
            bare_ = D4PlayerDesc::Bare(*game, *actor_);
        return Focus{game, &*actor_, *bare_};
    }

    // The PlayerClass whose actors include @p actor.
    const d4::PlayerClass* ClassOf(const d4::Game& game, const d4::Actor& actor) const {
        if (!classRead_) {
            classRead_ = true;
            playerClass_ = io::D4ClassOf(game, actor);
        }
        return playerClass_ ? &*playerClass_ : nullptr;
    }

    const std::vector<Entry>& Choices(const d4::Game& game, usize look, i32 cls) const {
        std::vector<Entry>& out = choices_[look];
        if (!out.empty())
            return out;
        for (const sno::TocEntry& e : game.toc().entriesForGroup(kLookGroups[look])) {
            if (Placeholder(e.name))
                continue;
            const auto c = game.customization(e.snoId);
            if (c && (cls < 0 || cls >= 8 || c->usableByClass[static_cast<usize>(cls)]))
                out.push_back({e.name, e.snoId});
        }
        return out;
    }

    // Every wearable item by body slot and class, and every dye shown in the
    // game, read once per install (~0.6 s).
    void IndexInstall(const d4::Game& game) {
        if (indexedGame_ == &game)
            return;
        indexedGame_ = &game;
        items_.clear();
        dyes_.clear();
        std::map<i32, std::vector<i32>> slotsOfType;
        for (const sno::TocEntry& e : game.toc().entriesForGroup(sno::SnoGroup::Item)) {
            const auto item = game.item(e.snoId);
            if (!item || Placeholder(e.name))
                continue;
            auto it = slotsOfType.find(item->itemType);
            if (it == slotsOfType.end()) {
                const auto type = game.itemType(item->itemType);
                it = slotsOfType.emplace(item->itemType, type ? type->bodySlots : std::vector<i32>{}).first;
            }
            for (const i32 bodySlot : it->second)
                items_.push_back({e.snoId, e.name, bodySlot, item->usableByClass});
        }
        std::sort(items_.begin(), items_.end(), [](const Indexed& a, const Indexed& b) { return a.name < b.name; });
        for (const sno::TocEntry& e : game.toc().entriesForGroup(sno::SnoGroup::Dye)) {
            const auto dye = game.dye(e.snoId);
            if (dye && !dye->hidden)
                dyes_.push_back({e.name, e.snoId});
        }
        std::sort(dyes_.begin(), dyes_.end(), [](const Entry& a, const Entry& b) { return a.label < b.label; });
    }

    static Entry EntryOf(const d4::Game& game, i32 snoId) {
        return {NameOf(game, snoId), snoId};
    }

    static std::string NameOf(const d4::Game& game, i32 snoId) {
        const sno::TocEntry* e = snoId >= 0 ? game.find(snoId) : nullptr;
        return e ? e->name : std::string{};
    }

    static D4PlayerDesc::Slot& SlotOf(D4PlayerDesc& d, i32 slot) {
        if (slot == kMainHand)
            return d.mainHand;
        if (slot == kOffHand)
            return d.offHand;
        return d.slots[static_cast<usize>(std::clamp(slot, 0, static_cast<i32>(io::kD4Slots) - 1))];
    }

    static i32& LookOf(D4PlayerDesc& d, Look look) {
        switch (look) {
        case Look::Face:
            return d.face;
        case Look::Hair:
            return d.hairStyle;
        case Look::Beard:
            return d.facialHair;
        default:
            return d.jewelry;
        }
    }

    template <class Fn> void Change(Fn&& fn) {
        const auto f = Current();
        if (!f)
            return;
        D4PlayerDesc d = f->desc;
        fn(d);
        if (!(d == f->desc))
            Apply(*f, d);
    }

    // The outfit goes where the model's load reads it, and the model reloads.
    void Apply(const Focus& f, const D4PlayerDesc& desc) {
        service_.Loader().D4Cache().SetOutfit(f.actor->snoId, desc);
        loader_.RestyleOrReload([](u32) { return false; });
    }

    struct Indexed {
        i32 snoId = -1;
        std::string name;
        i32 bodySlot = -1;
        std::array<bool, 8> classes{};
    };

    renderer::RenderService& service_;
    DocumentManager& documents_;
    DocumentLoader& loader_;
    mutable i32 actorId_ = -1;
    mutable const d4::Game* actorGame_ = nullptr;
    mutable std::optional<d4::Actor> actor_;
    mutable std::optional<D4PlayerDesc> bare_;
    mutable std::optional<d4::PlayerClass> playerClass_;
    mutable bool classRead_ = false;
    mutable std::array<std::vector<Entry>, 4> choices_;
    const d4::Game* indexedGame_ = nullptr;
    std::vector<Indexed> items_;
    std::vector<Entry> dyes_;
};

} // namespace

std::unique_ptr<D4Wardrobe> MakeD4Wardrobe(renderer::RenderService& service, DocumentManager& documents,
                                           DocumentLoader& loader) {
    return std::make_unique<D4WardrobeImpl>(service, documents, loader);
}

} // namespace whiteout::flakes
