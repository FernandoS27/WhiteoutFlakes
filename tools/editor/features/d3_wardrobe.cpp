#include "features/d3_wardrobe.h"

#include "documents/d3_wardrobe_state.h"
#include "documents/document_loader.h"
#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "features/d3_icons.h"
#include "features/d3_outfit.h"
#include "features/d3_outfit_presets.h"
#include "features/d3_visual_slots.h"
#include "features/icon_reader.h"
#include "features/pose_bounds.h"
#include "features/wardrobe_text.h"
#include "io/d3/d3_cosmetics.h"
#include "io/d3/d3_effect_resolver.h"
#include "io/d3/d3_item_registry.h"
#include "io/d3/d3_model_adapter.h"
#include "io/d3/d3_sno_cache.h"
#include "io/d3/d3_weapon_class.h"
#include "io/load_task.h"
#include "localization.h"
#include "renderer/model/model_instance.h"
#include "renderer/model/model_loader.h"
#include "renderer/profiles/diablo3/d3_character_appearance.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"
#include "settings_ini.h"
#include "whiteout/flakes/content_provider.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <algorithm>
#include <bit>
#include <cstdio>
#include <optional>
#include <utility>

namespace whiteout::flakes {

namespace {

namespace d3n = io::d3n;
namespace fs = std::filesystem;
using Catalog = D3WardrobeCatalog;
using VisualSlot = d3n::EVisualSlot;

static_assert(kD3VisualSlots.size() == io::kD3WornSlots && std::tuple_size_v<decltype(D3Worn::slots)> == io::kD3WornSlots &&
                  kD3VisualSlots[8].ordinal == io::kD3WingsSlot && kD3VisualSlots[9].ordinal == io::kD3PennantSlot &&
                  static_cast<i32>(VisualSlot::Head) == kD3VisualSlots[0].ordinal &&
                  static_cast<i32>(VisualSlot::Torso) == kD3VisualSlots[1].ordinal &&
                  static_cast<i32>(VisualSlot::Feet) == kD3VisualSlots[2].ordinal &&
                  static_cast<i32>(VisualSlot::Hands) == kD3VisualSlots[3].ordinal &&
                  static_cast<i32>(VisualSlot::RightHand) == kD3VisualSlots[4].ordinal &&
                  static_cast<i32>(VisualSlot::LeftHand) == kD3VisualSlots[5].ordinal &&
                  static_cast<i32>(VisualSlot::Shoulders) == kD3VisualSlots[6].ordinal &&
                  static_cast<i32>(VisualSlot::Legs) == kD3VisualSlots[7].ordinal,
              "kD3VisualSlots ordinals are native::EVisualSlot and the cosmetics'");

constexpr usize kMostSteps = 100;
constexpr i32 kIconEdge = 192;
constexpr std::string_view kReadTitle = "Reading the wardrobe";

constexpr std::array<const char*, Catalog::kKinds> kKindKeys = {
    "d3_wardrobe.kind.plain", "d3_wardrobe.kind.legendary", "d3_wardrobe.kind.set", "d3_wardrobe.kind.season",
    "wardrobe.kind.other_class"};

constexpr Wardrobe::Traits kTraits{
    .tip = "d3_wardrobe.title.tip",
    .tabs = {"wardrobe.tab.armour", "wardrobe.tab.weapons", "d3_wardrobe.wings"},
    .kinds = kKindKeys,
    .kindsAtFirst = ~(1u << static_cast<u32>(Catalog::Kind::OtherClass)),
    .kindsKey = "wardrobe.kinds",
    .kindsTip = "wardrobe.kinds.tip",
    .saysKind = true,
    .bundles = "wardrobe.sets",
    .bundlesTip = "wardrobe.sets.tip",
    .bundleWord = "set:",
    .undressTip = "wardrobe.undress.tip",
    .saveTip = "wardrobe.outfits.save.tip",
    .colour = "d3_wardrobe.dye",
    .colourAllTip = "d3_wardrobe.dye.all.tip",
    .weaponUncoloured = "d3_wardrobe.dye.weapon",
    .classTip = "wardrobe.class.tip",
    .who = true,
    .firstSlot = static_cast<i32>(VisualSlot::Torso),
};

/// By kD3VisualSlots' ordinal.
constexpr std::array<const char*, io::kD3WornSlots> kSlotKeys = {
    "wardrobe.helm",     "wardrobe.chest",     "wardrobe.boots", "wardrobe.gloves",   "wardrobe.main_hand",
    "wardrobe.off_hand", "wardrobe.shoulders", "wardrobe.legs",  "d3_wardrobe.wings", "d3_wardrobe.pennant"};
constexpr std::array<const char*, 8> kHardpoints = {"HP_helm", "", "", "", "HP_rightWeapon", "HP_leftWeapon",
                                                    "HP_left_shoulderPad", ""};

/// The four slots that switch the body's own meshes.
std::optional<d3n::LookSlot> LookSlotOf(i32 slot) {
    switch (static_cast<VisualSlot>(slot)) {
    case VisualSlot::Torso:
        return d3n::LookSlot::Torso;
    case VisualSlot::Feet:
        return d3n::LookSlot::Boots;
    case VisualSlot::Hands:
        return d3n::LookSlot::Gloves;
    case VisualSlot::Legs:
        return d3n::LookSlot::Legs;
    default:
        return std::nullopt;
    }
}

/// How a stance is said: a hand's word, and what the other one holds with it.
struct StanceName {
    const char* key;
    const char* with = nullptr;
};
constexpr const char* kOrb = "wardrobe.stance.with_orb";
constexpr const char* kShield = "wardrobe.stance.with_shield";
constexpr std::array<StanceName, io::kD3WeaponClasses> kStances = {{
    {"wardrobe.stance.unarmed"},
    {"wardrobe.stance.one_hand"},
    {"wardrobe.stance.one_hand_thrust"},
    {"wardrobe.stance.two_hand"},
    {"wardrobe.stance.two_hand_thrust"},
    {"wardrobe.stance.staff"},
    {"wardrobe.stance.bow"},
    {"wardrobe.stance.crossbow"},
    {"wardrobe.stance.wand"},
    {"wardrobe.stance.two_weapons"},
    {"wardrobe.stance.unarmed", kOrb},
    {"wardrobe.stance.one_hand", kOrb},
    {"wardrobe.stance.one_hand_thrust", kOrb},
    {"wardrobe.stance.fist_and_weapon"},
    {"wardrobe.stance.two_fists"},
    {"wardrobe.stance.fist"},
    {"wardrobe.stance.two_hand_heavy"},
    {"wardrobe.stance.hand_crossbow"},
    {"wardrobe.stance.wand", kOrb},
    {"wardrobe.stance.one_hand", kShield},
    {"wardrobe.stance.one_hand_thrust", kShield},
    {"wardrobe.stance.unarmed", kShield},
    {"wardrobe.stance.two_hand", kShield},
    {"wardrobe.stance.two_hand_thrust", kShield},
    {"wardrobe.stance.staff", kShield},
    {"wardrobe.stance.flail"},
    {"wardrobe.stance.flail", kShield},
    {"wardrobe.stance.horse"},
}};

std::string StanceText(i32 weaponClass) {
    const StanceName& name = kStances[static_cast<usize>(weaponClass)];
    return name.with ? i18n::Formatted(name.with, i18n::tr(name.key)) : std::string(i18n::tr(name.key));
}

OutfitFile Outfits() {
    return D3Outfits(SettingsIniPath().parent_path() / "d3_outfits.ini");
}

bool HasItems(const D3Worn& worn) {
    return std::any_of(worn.slots.begin(), worn.slots.end(), [](const auto& s) { return s.item != 0; });
}

/// The option ids: these, then a block for each list that has one per row.
enum : i32 { kStance, kSheathe, kHair, kShapePiece = 100, kShapeLook = 200, kExtra = 1000 };

class D3WardrobeImpl final : public D3Wardrobe {
public:
    D3WardrobeImpl(renderer::RenderService& service, io::LoadTaskRunner& tasks, DocumentManager& documents,
                   PlaybackController& playback, DocumentLoader& loader)
        : service_(service), tasks_(tasks), documents_(documents), playback_(playback), loader_(loader) {}

    const Traits& Has() const override {
        return kTraits;
    }

    // ---- The frame ----

    void Update() override {
        const auto f = Current();
        if (!f || f->state->on.lock() == f->adapter)
            return;
        D3WardrobeState& state = *f->state;
        if (state.worn == D3Worn{}) {
            // Whatever dressed it before the wardrobe was asked.
            const auto outfit = service_.Loader().D3Characters().OutfitOf(*f->adapter);
            for (usize s = 0; s < std::size(outfit.slots); ++s)
                if (outfit.slots[s].itemGbid != -1)
                    state.worn.slots[s] = {static_cast<u32>(outfit.slots[s].itemGbid), outfit.slots[s].dyeType};
            for (usize c = 0; c < outfit.cosmetics.size(); ++c)
                if (outfit.cosmetics[c].itemGbid != -1)
                    state.worn.slots[io::kD3WingsSlot + c].item = static_cast<u32>(outfit.cosmetics[c].itemGbid);
            state.worn.sheathed = outfit.sheathed;
            state.on = f->adapter;
        } else if (catalog_ || !HasItems(state.worn)) {
            Put(*f);
        } else {
            Read();
        }
    }

    void Settle() override {
        const auto f = Current();
        if (f && !catalog_ && HasItems(f->state->worn))
            ReadNow();
        Update();
    }

    // ---- Who ----

    Kind Who() const override {
        return Current() ? Kind::Player : Kind::None;
    }

    i32 Class() const override {
        const auto f = Current();
        return f ? static_cast<i32>(f->cls) : -1;
    }

    bool Female() const override {
        const auto f = Current();
        return f && f->female;
    }

    std::vector<ClassRow> Classes() override {
        std::vector<ClassRow> out;
        const auto f = Current();
        if (!f || !catalog_)
            return out;
        for (usize c = 0; c < d3n::kPlayerClassCount; ++c) {
            const auto cls = static_cast<d3n::PlayerClass>(c);
            out.push_back({static_cast<i32>(c), catalog_->ClassName(cls), d3n::playerClassName(cls),
                           Catalog::Portrait(cls, f->female)});
        }
        std::sort(out.begin(), out.end(), [](const ClassRow& a, const ClassRow& b) { return a.name < b.name; });
        return out;
    }

    void Become(i32 playerClass, bool female) override {
        const auto f = Current();
        if (!f || playerClass < 0 || static_cast<usize>(playerClass) >= d3n::kPlayerClassCount)
            return;
        const auto cls = static_cast<d3n::PlayerClass>(playerClass);
        if (cls == f->cls && female == f->female)
            return;
        D3Worn worn = cls == f->cls ? f->state->worn : D3Worn{};
        // The other body's have other names.
        worn.extras.clear();
        Apply(*f, std::move(worn), cls, female);
    }

    // ---- What the install offers ----

    Catalogue Read() override {
        if (!Current())
            return {};
        const std::string& language = i18n::Localizer::instance().current();
        if (!reading_ && language != readLanguage_)
            StartRead(language);
        // The last language's stays up while the next one's is read.
        if (catalog_)
            return {Stage::Ready, 1.0f};
        if (!reading_)
            return {};
        // One task at a time: the snapshot may be of what this waits behind.
        const io::ProgressSnapshot snap = tasks_.Poll();
        return {Stage::Reading, snap.title == kReadTitle && !snap.indeterminate ? snap.fraction : -1.0f};
    }

    bool ReadNow() override {
        const std::string& language = i18n::Localizer::instance().current();
        if (!catalog_ || language != catalogLanguage_) {
            const Source source = SourceOf(language);
            readLanguage_ = language;
            Take(source, ReadCatalog(source, nullptr));
        }
        return catalog_ != nullptr;
    }

    void OnProfileApplying() override {
        service_.Loader().D3Items().Clear();
        ++install_;
        readLanguage_.clear();
        catalog_.reset();
        icons_.reset();
    }

    bool Matches(const Cell& cell, std::string_view search) const override {
        return MatchesSearch({cell.name, cell.set, cell.file}, search) ||
               std::any_of(cell.also.begin(), cell.also.end(),
                           [&](const std::string& also) { return MatchesSearch({also}, search); });
    }

    // ---- Slots ----

    std::vector<Slot> Slots() const override {
        std::vector<Slot> out;
        const auto f = Current();
        if (!f)
            return out;
        for (const i32 id : kD3SlotOrder) {
            const D3Worn::Slot& worn = f->state->worn.slots[static_cast<usize>(id)];
            Slot s;
            s.id = id;
            s.key = kSlotKeys[static_cast<usize>(id)];
            s.word = kD3VisualSlots[static_cast<usize>(id)].cliName;
            s.weapon = IsD3Hand(id);
            s.dyed = TakesD3Dye(id);
            const bool cosmetic = io::IsD3Cosmetic(id);
            s.tab = cosmetic ? 2 : s.weapon ? 1 : 0;
            s.inSets = s.kinds = !cosmetic;
            if (const Catalog::Item* item = catalog_ ? catalog_->Find(worn.item) : nullptr) {
                const std::vector<Catalog::Look>& looks = LooksAt(f->cls, id);
                const i32 at = catalog_->LookOf(looks, worn.item);
                s.worn = CellOf(*f, *item);
                if (at >= 0) {
                    const Catalog::Look& look = looks[static_cast<usize>(at)];
                    s.look = static_cast<i32>(look.item);
                    s.worn = CellOf(*f, *item, look);
                }
            }
            if (worn.dye != 0 && catalog_)
                for (const Catalog::Dye& dye : catalog_->Dyes())
                    if (dye.value == worn.dye)
                        s.dye = CellOf(dye);
            out.push_back(std::move(s));
        }
        return out;
    }

    const std::vector<Cell>& Looks(i32 slot, std::string_view search, u32 kinds) override {
        const auto f = Current();
        if (!f || !catalog_ || !IsSlot(slot))
            return kNone;
        LooksKey key{catalog_, f->cls, f->female, slot, std::string(search), kinds};
        if (!(key == looksKey_)) {
            looks_.clear();
            for (const Catalog::Look& look : LooksAt(f->cls, slot)) {
                if ((kinds >> static_cast<u32>(look.kind) & 1u) == 0)
                    continue;
                Cell cell = CellOf(*f, catalog_->Items()[look.item], look);
                if (Matches(cell, search) || std::any_of(look.also.begin(), look.also.end(), [&](u32 i) {
                        return MatchesSearch({catalog_->Items()[i].name}, search);
                    }))
                    looks_.push_back(std::move(cell));
            }
            looksKey_ = std::move(key);
        }
        return looks_;
    }

    const std::vector<Cell>& Colours(i32) override {
        if (!Current() || !catalog_)
            return kNone;
        if (dyes_.empty())
            for (const Catalog::Dye& dye : catalog_->Dyes())
                dyes_.push_back(CellOf(dye));
        return dyes_;
    }

    void SetItem(i32 slot, i32 id) override {
        Change([&](const Focus& f, D3Worn& d) {
            if (id < 0)
                D3PutOn(*catalog_, f.cls, d, slot, 0);
            else if (static_cast<usize>(id) < catalog_->Items().size())
                D3PutOn(*catalog_, f.cls, d, slot, catalog_->Items()[static_cast<usize>(id)].gbid);
        });
    }

    void SetDye(i32 slot, i32 id) override {
        if (TakesD3Dye(slot))
            Change([&](const Focus&, D3Worn& d) { d.slots[static_cast<usize>(slot)].dye = std::max(id, 0); });
    }

    void DyeAll(i32 id) override {
        Change([&](const Focus&, D3Worn& d) { D3DyeAll(d, std::max(id, 0)); });
    }

    std::optional<SetRow> SetOf(i32 slot) const override {
        const auto f = Current();
        const auto set = f ? SetAt(*f, slot) : std::nullopt;
        if (!set)
            return std::nullopt;
        SetRow row{set->name, 0, 0};
        for (usize s = 0; s < set->items.size(); ++s) {
            const Catalog::Item* piece = catalog_->Find(set->items[s]);
            if (!piece)
                continue;
            const Catalog::Item* worn = catalog_->Find(f->state->worn.slots[s].item);
            ++row.count;
            row.worn += worn && worn->snoActor == piece->snoActor;
        }
        return row;
    }

    void WearSet(i32 slot) override {
        Change([&](const Focus& f, D3Worn& d) {
            if (const auto set = SetAt(f, slot))
                D3PutOn(*catalog_, f.cls, d, *set);
        });
    }

    bool Sheathed() const override {
        const auto f = Current();
        return f && f->state->worn.sheathed;
    }

    void SetSheathed(bool sheathed) override {
        Change([&](const Focus&, D3Worn& d) { d.sheathed = sheathed; });
    }

    // ---- What goes with the outfit ----

    std::vector<Option> Options() const override {
        std::vector<Option> out;
        const auto f = Current();
        if (!f)
            return out;
        const D3Worn& worn = f->state->worn;
        if (const std::vector<i32> stances = StancesOf(*f); !stances.empty()) {
            Option stance{.id = kStance, .label = i18n::tr("wardrobe.stance"), .tip = i18n::tr("wardrobe.stance.tip")};
            stance.word = "stance";
            stance.names.push_back(i18n::tr("wardrobe.stance.weapons"));
            stance.values.push_back("weapons");
            for (const i32 s : stances) {
                stance.names.push_back(StanceText(s));
                stance.values.emplace_back(D3StanceWord(s));
                if (s == worn.stance)
                    stance.now = static_cast<i32>(stance.names.size()) - 1;
            }
            out.push_back(std::move(stance));
        }
        out.push_back({.id = kSheathe, .label = i18n::tr("wardrobe.sheathe"), .now = worn.sheathed ? 1 : 0});
        const bool shapes = catalog_ && catalog_->Items().empty();
        for (const auto& slot : service_.Loader().D3Characters().Slots(*f->adapter))
            AddMeshOptions(*f, slot, shapes, out);
        const auto extras = service_.Loader().D3Characters().Extras(*f->adapter);
        for (usize e = 0; e < extras.size(); ++e)
            out.push_back({.id = kExtra + static_cast<i32>(e),
                           .label = extras[e].name,
                           .tip = i18n::tr("d3_wardrobe.extra.tip"),
                           .now = extras[e].shown ? 1 : 0,
                           .more = true});
        return out;
    }

    void SetOption(i32 id, i32 value) override {
        Change([&](const Focus& f, D3Worn& d) {
            auto& characters = service_.Loader().D3Characters();
            if (id == kStance) {
                const std::vector<i32> stances = StancesOf(f);
                d.stance = value > 0 && static_cast<usize>(value) <= stances.size()
                               ? stances[static_cast<usize>(value) - 1]
                               : -1;
            } else if (id == kSheathe) {
                d.sheathed = value != 0;
            } else if (id >= kExtra) {
                const auto extras = characters.Extras(*f.adapter);
                const auto e = static_cast<usize>(id - kExtra);
                if (e >= extras.size())
                    return;
                std::erase(d.extras, extras[e].name);
                if (value != 0)
                    d.extras.push_back(extras[e].name);
            } else {
                for (const auto& slot : characters.Slots(*f.adapter))
                    SetMeshOption(f, slot, id, value, d);
            }
        });
    }

    // ---- Whole outfits ----

    std::vector<std::string> Bundles() override {
        std::vector<std::string> out;
        if (const auto f = Current(); f && catalog_)
            for (const Catalog::Set& set : SetsOf(f->cls))
                out.push_back(set.name);
        return out;
    }

    void WearBundle(usize bundle) override {
        Change([&](const Focus& f, D3Worn& d) {
            if (const std::vector<Catalog::Set>& sets = SetsOf(f.cls); bundle < sets.size())
                D3PutOn(*catalog_, f.cls, d, sets[bundle]);
        });
    }

    void Undress() override {
        Change([](const Focus&, D3Worn& d) {
            d.slots = {};
            d.shapes = {};
        });
    }

    const std::vector<Cell>& Presets() override {
        const auto f = Current();
        if (!f || !catalog_)
            return kNone;
        const fs::file_time_type written = Outfits().Written();
        const std::pair key(f->cls, f->female);
        if (!presets_ || written != presetsWritten_ || key != presetsOf_) {
            presetsWritten_ = written;
            presetsOf_ = key;
            presets_.emplace();
            for (const OutfitPreset& p : Outfits().List()) {
                const D3Worn worn = D3ParseWords(*catalog_, f->cls, p.words);
                if (!ForClass(p, worn, f->cls))
                    continue;
                const Catalog::Item* chest = catalog_->Find(worn.slots[static_cast<usize>(VisualSlot::Torso)].item);
                Cell c = chest ? CellOf(*f, *chest) : Cell{};
                c.id = static_cast<i32>(presets_->size());
                c.name = p.name;
                presets_->push_back(std::move(c));
            }
        }
        return *presets_;
    }

    bool SavePreset(std::string_view name) override {
        const auto f = Current();
        if (!f || !catalog_)
            return false;
        presets_.reset();
        return Outfits().Write(
            {std::string(name), d3n::playerClassName(f->cls), f->female, D3Words(*catalog_, f->state->worn)});
    }

    bool LoadPreset(std::string_view name) override {
        const auto f = Current();
        const auto preset = f && ReadNow() ? Outfits().Read(name) : std::nullopt;
        if (!preset)
            return false;
        std::vector<std::string> issues;
        D3Worn worn = D3ParseWords(*catalog_, f->cls, preset->words, &issues);
        if (!ForClass(*preset, worn, f->cls))
            return false;
        for (const std::string& issue : issues)
            std::fprintf(stderr, "[d3] outfit '%s': %s\n", preset->name.c_str(), issue.c_str());
        // One that says its class says its gender.
        Apply(*f, std::move(worn), f->cls, preset->playerClass.empty() ? f->female : preset->female);
        return true;
    }

    bool RemovePreset(std::string_view name) override {
        presets_.reset();
        return Outfits().Remove(name);
    }

    bool RenamePreset(std::string_view from, std::string_view to) override {
        presets_.reset();
        return Outfits().Rename(from, to);
    }

    bool CanUndo() const override {
        const auto f = Current();
        return f && !f->state->undo.empty();
    }
    bool CanRedo() const override {
        const auto f = Current();
        return f && !f->state->redo.empty();
    }
    void Undo() override {
        if (const auto f = Current())
            Step(*f, f->state->undo, f->state->redo);
    }
    void Redo() override {
        if (const auto f = Current())
            Step(*f, f->state->redo, f->state->undo);
    }

    // ---- What is shown ----

    bool Bounds(i32 slot, Vector3f& lo, Vector3f& hi) const override {
        const auto f = Current();
        const renderer::model::Actor* hero = f ? service_.Scene().Actors().Find(f->actor) : nullptr;
        if (!hero || (slot != -1 && !IsSlot(slot)))
            return false;
        WorldBox box;
        if (const auto look = LookSlotOf(slot)) {
            std::vector<u32> geosets;
            for (const auto& s : service_.Loader().D3Characters().Slots(*f->adapter))
                if (s.slot == *look && s.selectedItem < s.items.size())
                    geosets = s.items[s.selectedItem].geosets;
            AddPosed(box, *hero, *f->adapter, [&](i32 geoset) {
                return std::find(geosets.begin(), geosets.end(), static_cast<u32>(geoset)) != geosets.end();
            });
        } else {
            for (const auto& worn : service_.Loader().D3WornModels(f->actor)) {
                const renderer::model::Actor* model = service_.Scene().Actors().Find(worn.actor);
                const auto adapter = service_.Loader().D3AdapterOf(worn.actor);
                if (model && adapter && worn.visualSlot == std::max(slot, 0))
                    AddPosed(box, *model, *adapter, [](i32) { return true; });
            }
            // Wings are wider than the place they are worn: all of the body.
            if (!box.any && io::IsD3Cosmetic(slot))
                return false;
            // Nothing there, or a head to look at rather than its helm.
            if (!box.any || slot < 0)
                AddRound(box, *hero, *f->adapter, kHardpoints[static_cast<usize>(std::max(slot, 0))]);
        }
        lo = box.lo;
        hi = box.hi;
        return box.any;
    }

    void WantIcons(std::span<const u32> handles) override {
        if (icons_)
            icons_->Want(handles);
    }

    std::vector<IconImage> TakeIcons() override {
        return icons_ ? icons_->Take() : std::vector<IconImage>{};
    }

    // ---- As text ----

    std::string Words() const override {
        const auto f = Current();
        return f && catalog_ ? D3Words(*catalog_, f->state->worn) : std::string{};
    }

    void SetWords(std::string_view words, std::vector<std::string>& issues) override {
        const auto f = Current();
        if (!f || !ReadNow()) {
            issues.push_back(f ? "the install's items could not be read"
                               : "the open model is no Diablo III player character");
            return;
        }
        D3Worn worn = D3ParseWords(*catalog_, f->cls, words, &issues, f->state->worn);
        if (!(worn == f->state->worn))
            Apply(*f, std::move(worn), f->cls, f->female);
    }

    // ---- Ragdoll ----
    //
    // Straight to the adapter rather than through the appearance: the rig is not
    // a wardrobe, and the models that carry one are mostly not characters —
    // 2,367 breakables against 570 skeletons.

    bool HasRagdoll() const override {
        // A rig exists when some bone would get a dynamic body at the lod the
        // adapter builds at, which is what makes it append a stage. Asked of the
        // adapter so the menu item and the stage cannot disagree. That lod is 1:
        // true for the 570 models carrying a character proxy, false for the
        // breakables, which collapse through the client's other builder.
        const auto adapter = service_.Loader().D3AdapterOf(documents_.ActiveState().focusActor);
        return adapter && adapter->HasPhysicsRig();
    }

    bool Ragdoll() const override {
        return service_.Loader().D3Ragdoll(documents_.ActiveState().focusActor);
    }

    void SetRagdoll(bool on) override {
        service_.Loader().SetD3Ragdoll(documents_.ActiveState().focusActor, on);
    }

private:
    static inline const std::vector<Cell> kNone;

    /// The tab's character and what it wears.
    struct Focus {
        std::shared_ptr<io::D3ModelAdapter> adapter;
        D3WardrobeState* state = nullptr;
        u32 actor = 0;
        d3n::PlayerClass cls = d3n::PlayerClass::Barbarian;
        bool female = false;
    };

    static bool IsSlot(i32 slot) {
        return slot >= 0 && static_cast<usize>(slot) < io::kD3WornSlots;
    }

    // Asked several times a frame: whose appearance it is, is read once.
    std::optional<Focus> Current() const {
        if (!documents_.Active())
            return std::nullopt;
        DocumentState& state = documents_.ActiveState();
        Focus f;
        f.adapter = service_.Loader().D3AdapterOf(state.focusActor);
        if (!f.adapter)
            return std::nullopt;
        if (askedOf_.lock() != f.adapter) {
            askedOf_ = f.adapter;
            body_.reset();
            if (service_.Loader().D3Characters().IsCharacter(*f.adapter)) {
                body_ = d3n::playerFromAppearanceStem(
                    service_.Loader().D3Cache().NameOf(f.adapter->AppearanceSno()));
                if (!body_)
                    body_ = d3n::playerFromAppearanceStem(io::PathToUtf8(state.modelPath.stem()));
            }
        }
        if (!body_)
            return std::nullopt;
        f.state = state.d3Wardrobe.get();
        f.actor = state.focusActor;
        f.cls = body_->first;
        f.female = body_->second == d3n::Gender::Female;
        return f;
    }

    // ---- The lists ----

    const std::vector<Catalog::Look>& LooksAt(d3n::PlayerClass cls, i32 slot) const {
        Rekey(cls);
        auto& looks = slotLooks_[static_cast<usize>(slot)];
        if (!looks)
            looks = catalog_->Looks(cls, slot);
        return *looks;
    }

    const std::vector<Catalog::Set>& SetsOf(d3n::PlayerClass cls) const {
        Rekey(cls);
        if (!sets_)
            sets_ = catalog_->Sets(cls);
        return *sets_;
    }

    void Rekey(d3n::PlayerClass cls) const {
        if (listsCatalog_ == catalog_ && listsClass_ == cls)
            return;
        listsCatalog_ = catalog_;
        listsClass_ = cls;
        slotLooks_ = {};
        sets_.reset();
    }

    std::optional<Catalog::Set> SetAt(const Focus& f, i32 slot) const {
        const Catalog::Item* item = catalog_ && IsSlot(slot)
                                        ? catalog_->Find(f.state->worn.slots[static_cast<usize>(slot)].item)
                                        : nullptr;
        return item ? catalog_->SetOf(f.cls, *item) : std::nullopt;
    }

    Cell CellOf(const Focus& f, const Catalog::Item& item) const {
        Cell c;
        c.id = static_cast<i32>(&item - catalog_->Items().data());
        c.name = catalog_->NameOf(item);
        c.file = item.name;
        if (const auto set = catalog_->SetOf(f.cls, item))
            c.set = set->name;
        c.icon = catalog_->IconOf(item, f.cls, f.female);
        const Catalog::Kind kind = Catalog::KindOf(item);
        c.kind = static_cast<u8>(kind);
        c.quality = kind == Catalog::Kind::Set ? 3 : kind == Catalog::Kind::Plain ? 0 : 1;
        return c;
    }

    /// @p item as one of @p look.
    Cell CellOf(const Focus& f, const Catalog::Item& item, const Catalog::Look& look) const {
        Cell c = CellOf(f, item);
        c.kind = static_cast<u8>(look.kind);
        if (look.kind == Catalog::Kind::OtherClass && std::has_single_bit(item.classMask))
            c.note = catalog_->ClassName(static_cast<d3n::PlayerClass>(std::countr_zero(item.classMask)));
        const auto also = [&](u32 i) {
            const Catalog::Item& other = catalog_->Items()[i];
            const std::string name = catalog_->NameOf(other);
            const std::string& shown = name.empty() ? other.name : name;
            if (&other != &item && shown != c.name && std::find(c.also.begin(), c.also.end(), shown) == c.also.end())
                c.also.push_back(shown);
        };
        also(look.item);
        for (const u32 i : look.also)
            also(i);
        return c;
    }

    static Cell CellOf(const Catalog::Dye& dye) {
        Cell c;
        c.id = dye.value;
        // One bottle has no name in the game's texts.
        c.name = dye.name.empty() ? i18n::tr("d3_wardrobe.dye.midnight") : dye.name;
        c.file = std::to_string(dye.value);
        c.icon = dye.icon;
        return c;
    }

    // Whether @p p, worn as @p worn, is for @p cls. One saved before presets
    // said so is for each class that may wear every item of it.
    bool ForClass(const OutfitPreset& p, const D3Worn& worn, d3n::PlayerClass cls) const {
        if (!p.playerClass.empty())
            return p.playerClass == d3n::playerClassName(cls);
        return std::all_of(worn.slots.begin(), worn.slots.end(), [&](const D3Worn::Slot& s) {
            const Catalog::Item* item = catalog_->Find(s.item);
            return !item || item->CanWear(cls);
        });
    }

    // ---- The options ----

    static std::vector<i32> StancesOf(const Focus& f) {
        std::vector<i32> out;
        for (i32 s = 0; s < io::kD3WeaponClasses; ++s)
            if (f.adapter->HasWeaponClass(s))
                out.push_back(s);
        return out;
    }

    // The hair, and with @p shapes an armour slot's mesh and material.
    void AddMeshOptions(const Focus& f, const renderer::profiles::diablo3::D3WardrobeSlot& slot, bool shapes,
                        std::vector<Option>& out) const {
        if (slot.items.empty())
            return;
        if (slot.slot == d3n::LookSlot::Hair) {
            Option hair{.id = kHair, .label = i18n::tr("d3_wardrobe.hair"), .tip = i18n::tr("d3_wardrobe.hair.tip"),
                        .more = true};
            hair.word = "hair";
            hair.names.push_back(i18n::tr("d3_wardrobe.hair.helm"));
            hair.values.push_back("helm");
            for (const auto& item : slot.items) {
                hair.names.push_back(item.label);
                hair.values.push_back(item.token);
                if (item.token == f.state->worn.hair)
                    hair.now = static_cast<i32>(hair.names.size()) - 1;
            }
            out.push_back(std::move(hair));
            return;
        }
        const auto visual = shapes ? VisualOf(slot.slot) : std::nullopt;
        if (!visual)
            return;
        Option piece{.id = kShapePiece + *visual, .label = i18n::tr(kSlotKeys[static_cast<usize>(*visual)]),
                     .now = static_cast<i32>(slot.selectedItem), .more = true};
        for (const auto& item : slot.items)
            piece.names.push_back(item.label);
        Option look{.id = kShapeLook + *visual, .label = i18n::tr("d3_wardrobe.material"),
                    .now = static_cast<i32>(slot.lookIndex), .more = true};
        look.names.assign(f.adapter->Looks().begin(), f.adapter->Looks().end());
        out.push_back(std::move(piece));
        if (look.names.size() > 1)
            out.push_back(std::move(look));
    }

    void SetMeshOption(const Focus& f, const renderer::profiles::diablo3::D3WardrobeSlot& slot, i32 id, i32 value,
                       D3Worn& d) const {
        const auto at = static_cast<usize>(std::max(value, 0));
        if (slot.slot == d3n::LookSlot::Hair) {
            if (id == kHair)
                d.hair = at > 0 && at <= slot.items.size() ? slot.items[at - 1].token : std::string{};
            return;
        }
        const auto visual = VisualOf(slot.slot);
        if (visual && id == kShapePiece + *visual && at < slot.items.size())
            d.shapes[static_cast<usize>(*visual)].piece = slot.items[at].token;
        else if (visual && id == kShapeLook + *visual && at < f.adapter->Looks().size())
            d.shapes[static_cast<usize>(*visual)].look = f.adapter->Looks()[at];
    }

    static std::optional<i32> VisualOf(d3n::LookSlot slot) {
        for (i32 s = 0; s < 8; ++s)
            if (LookSlotOf(s) == slot)
                return s;
        return std::nullopt;
    }

    // ---- The outfit ----

    template <class Fn> void Change(Fn&& fn) {
        // A script may ask before anything was read, or while it is.
        const auto f = Current();
        if (!f || !ReadNow())
            return;
        D3Worn d = f->state->worn;
        fn(*f, d);
        if (!(d == f->state->worn))
            Apply(*f, std::move(d), f->cls, f->female);
    }

    void Apply(const Focus& f, D3Worn worn, d3n::PlayerClass cls, bool female) {
        D3WardrobeState& state = *f.state;
        state.undo.push_back({static_cast<i32>(f.cls), f.female, state.worn});
        if (state.undo.size() > kMostSteps)
            state.undo.erase(state.undo.begin());
        state.redo.clear();
        Go(f, std::move(worn), cls, female);
    }

    void Step(const Focus& f, std::vector<D3WardrobeState::Step>& from, std::vector<D3WardrobeState::Step>& to) {
        if (from.empty())
            return;
        D3WardrobeState::Step step = std::move(from.back());
        from.pop_back();
        to.push_back({static_cast<i32>(f.cls), f.female, f.state->worn});
        Go(f, std::move(step.worn), static_cast<d3n::PlayerClass>(step.playerClass), step.female);
    }

    // The tab wears @p worn from now on, on that class's body.
    void Go(const Focus& f, D3Worn worn, d3n::PlayerClass cls, bool female) {
        f.state->worn = std::move(worn);
        if (cls != f.cls || female != f.female)
            Reopen(f, cls, female);
        else if (!Put(f))
            loader_.ReloadActiveModel();
    }

    // The outfit on the model on screen, where it stands.
    bool Put(const Focus& f) {
        auto& loader = service_.Loader();
        auto& characters = loader.D3Characters();
        io::D3ModelAdapter& model = *f.adapter;
        const D3Worn& worn = f.state->worn;
        f.state->on = f.adapter;
        characters.SetOutfitBody(model, f.cls, f.female ? d3n::Gender::Female : d3n::Gender::Male);
        characters.SetOutfitSheathed(model, worn.sheathed);
        for (usize s = 0; s < worn.slots.size(); ++s) {
            const auto slot = static_cast<VisualSlot>(s);
            const Catalog::Item* item = catalog_ ? catalog_->Find(worn.slots[s].item) : nullptr;
            characters.SetOutfitItem(model, slot, item,
                                     item && item->snoActor > 0 ? loader.D3Cache().Actor(item->snoActor) : nullptr);
            // Bare skin takes no dye.
            characters.SetOutfitDye(model, slot, item ? worn.slots[s].dye : 0);
        }
        for (const auto& slot : characters.Slots(model)) {
            const auto visual = VisualOf(slot.slot);
            const D3Worn::Shape shape = visual ? worn.shapes[static_cast<usize>(*visual)] : D3Worn::Shape{worn.hair, {}};
            for (u32 i = 0; i < slot.items.size(); ++i)
                if (!shape.piece.empty() && slot.items[i].token == shape.piece)
                    characters.SetItem(model, slot.slot, i);
            for (u32 l = 0; l < model.Looks().size(); ++l)
                if (!shape.look.empty() && model.Looks()[l] == shape.look)
                    characters.SetSlotLook(model, slot.slot, l);
        }
        for (const auto& extra : characters.Extras(model))
            characters.SetExtra(model, extra.geoset,
                                std::find(worn.extras.begin(), worn.extras.end(), extra.name) != worn.extras.end());

        const i32 stance = catalog_ ? D3StanceOf(*catalog_, f.cls, worn) : worn.stance;
        if (loader.SetD3WeaponClass(f.actor, model.HasWeaponClass(stance) ? stance : -1))
            playback_.RefreshSequences(documents_.ActiveState(), service_.Scene().Actors().Find(f.actor), false);
        return loader.RestyleD3Model(f.actor);
    }

    // The tab is that body's now: a reload opens it. The other gender goes on
    // with the clip, under the same camera; another class is framed.
    void Reopen(const Focus& f, d3n::PlayerClass cls, bool female) {
        Document& doc = *documents_.Active();
        const fs::path was = doc.state.modelPath;
        const std::string title = doc.title;
        const std::string stem = d3n::playerAppearanceStem(cls, female ? d3n::Gender::Female : d3n::Gender::Male);
        const i32 tag = f.adapter->TagOfSequence(playback_.ActiveSequence());
        const renderer::Camera camera = service_.Scene().Camera();
        doc.state.modelPath = PathOf(was, stem);
        doc.title = stem;
        if (!loader_.ReloadActiveModel()) {
            doc.state.modelPath = was;
            doc.title = title;
            loader_.ReloadActiveModel();
            return;
        }
        Update();
        if (const auto now = Current(); now && cls == f.cls) {
            service_.Scene().Camera() = camera;
            if (const i32 same = now->adapter->SequenceForTag(tag); same >= 0)
                playback_.SelectSequence(same);
        }
    }

    static fs::path PathOf(const fs::path& was, const std::string& stem) {
        const std::string text = io::PathToUtf8(was);
        const usize at = text.find_last_of("\\/:") + 1;
        const usize dot = text.rfind('.');
        const std::string ext = dot == std::string::npos || dot < at ? ".app" : text.substr(dot);
        const fs::path beside = io::FsPathFromUtf8(text.substr(0, at) + stem + ext);
        std::error_code ec;
        // A loose file's neighbour may not have been extracted with it.
        if (fs::exists(was, ec) && !fs::exists(beside, ec))
            return io::FsPathFromUtf8("Base/Appearance/" + stem + ".app");
        return beside;
    }

    // Where the hardpoint is: a bare head or an empty hand.
    static void AddRound(WorldBox& box, const renderer::model::Actor& hero, io::D3ModelAdapter& model,
                         std::string_view hardpoint) {
        const io::d3::D3Attach at = io::d3::ResolveD3Attach(model.SourceAppearance(), hardpoint);
        const std::vector<Matrix44f> pose = hero.animation.Evaluate(Matrix44f::identity(), {}, 0).boneWorldMatrices;
        const Matrix44f bone =
            at.bone >= 0 && static_cast<usize>(at.bone) < pose.size() ? pose[static_cast<usize>(at.bone)]
                                                                      : Matrix44f::identity();
        const ModelBounds body = model.GetBounds();
        const f32 reach = (body.max.z - body.min.z) * 0.1f;
        const Vector3f p = transform_point({0.0f, 0.0f, 0.0f}, at.offset * bone);
        ModelBounds round;
        round.min = {p.x - reach, p.y - reach, p.z - reach};
        round.max = {p.x + reach, p.y + reach, p.z + reach};
        round.valid = true;
        box.Add(round, hero.ScaledWorldTransform());
    }

    // ---- The catalogue ----

    /// What a read needs, taken on this thread.
    struct Source {
        io::IContentProvider* provider = nullptr;
        Catalog::ReadFn read;
        std::string language;
        i32 install = 0;
    };

    Source SourceOf(const std::string& language) const {
        Source source{service_.Scene().ActiveContentProvider(), {}, language, install_};
        if (source.provider)
            source.read = source.provider->ViewStorage(ProductId::D3).read;
        return source;
    }

    // Its own registry: the loader's is this thread's. One without items has
    // the classes and dyes, and the character's own meshes to choose from.
    static std::shared_ptr<const Catalog> ReadCatalog(const Source& source, io::ProgressMonitor* progress) {
        io::D3ItemRegistry items;
        items.SetLocale(GameLocaleOf(source.language));
        items.EnsureBuilt(source.provider, progress);
        const std::vector<std::string> textures =
            source.provider ? source.provider->ListFiles("Base/Textures", false) : std::vector<std::string>{};
        return Catalog::Make(items, textures, source.read);
    }

    void StartRead(const std::string& language) {
        const Source source = SourceOf(language);
        readLanguage_ = language;
        reading_ = true;
        const auto made = std::make_shared<std::shared_ptr<const Catalog>>();
        const io::TaskId task = tasks_.Run(
            std::string(kReadTitle),
            [source, made](io::ProgressMonitor& m) {
                *made = ReadCatalog(source, &m);
                // Ok either way: the panel says what there is.
                return io::TaskResult::Ok();
            },
            [this, source, made](const io::TaskOutcome&) {
                reading_ = false;
                if (source.install == install_)
                    Take(source, *made);
            },
            /*cancellable=*/false, /*modal=*/false);
        // A document from the Storage Explorer is that provider's only owner.
        if (const Document* doc = documents_.Active(); doc && doc->provider.get() == source.provider)
            tasks_.Hold(task, doc->provider);
    }

    void Take(const Source& source, std::shared_ptr<const Catalog> catalog) {
        icons_.reset();
        dyes_.clear();
        presets_.reset();
        catalog_ = std::move(catalog);
        catalogLanguage_ = source.language;
        if (catalog_ && source.read)
            icons_ = MakeD3IconReader(catalog_, source.read, kIconEdge);
    }

    struct LooksKey {
        std::shared_ptr<const Catalog> catalog;
        d3n::PlayerClass cls = d3n::PlayerClass::Barbarian;
        bool female = false;
        i32 slot = -1;
        std::string search;
        u32 kinds = 0;
        bool operator==(const LooksKey&) const = default;
    };

    renderer::RenderService& service_;
    io::LoadTaskRunner& tasks_;
    DocumentManager& documents_;
    PlaybackController& playback_;
    DocumentLoader& loader_;

    mutable std::weak_ptr<const io::D3ModelAdapter> askedOf_;
    mutable std::optional<std::pair<d3n::PlayerClass, d3n::Gender>> body_;

    /// The language last asked for, whether a task reads it, and which install
    /// this is by count: what is read of the one before is dropped.
    std::string readLanguage_;
    bool reading_ = false;
    i32 install_ = 0;
    std::shared_ptr<const Catalog> catalog_;
    std::string catalogLanguage_;
    std::unique_ptr<IconReader> icons_;

    std::vector<Cell> looks_, dyes_;
    LooksKey looksKey_;
    mutable std::shared_ptr<const Catalog> listsCatalog_;
    mutable d3n::PlayerClass listsClass_ = d3n::PlayerClass::Barbarian;
    mutable std::array<std::optional<std::vector<Catalog::Look>>, io::kD3WornSlots> slotLooks_;
    mutable std::optional<std::vector<Catalog::Set>> sets_;
    std::optional<std::vector<Cell>> presets_;
    std::pair<d3n::PlayerClass, bool> presetsOf_{};
    fs::file_time_type presetsWritten_{};
};

} // namespace

std::unique_ptr<D3Wardrobe> MakeD3Wardrobe(renderer::RenderService& service, io::LoadTaskRunner& tasks,
                                           DocumentManager& documents, PlaybackController& playback,
                                           DocumentLoader& loader) {
    return std::make_unique<D3WardrobeImpl>(service, tasks, documents, playback, loader);
}

} // namespace whiteout::flakes
