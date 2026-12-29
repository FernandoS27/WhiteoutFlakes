#include "features/wow_wardrobe.h"

#include "documents/document_loader.h"
#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "documents/wow_wardrobe_state.h"
#include "features/icon_reader.h"
#include "features/outfit_presets.h"
#include "features/pose_bounds.h"
#include "features/wardrobe_text.h"
#include "features/wow_icons.h"
#include "features/wow_outfit.h"
#include "features/wow_rows.h"
#include "io/install_ref.h"
#include "io/load_task.h"
#include "io/wow/character_appearance.h"
#include "io/m2/m2_animation.h"
#include "io/m2/m2_model_adapter.h"
#include "localization.h"
#include "renderer/model/model_instance.h"
#include "renderer/model/model_loader.h"
#include "renderer/model/wow_restyle.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"
#include "settings_ini.h"
#include "whiteout/flakes/content_provider.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <random>
#include <utility>

namespace whiteout::flakes {

namespace {

namespace fs = std::filesystem;
namespace wow = io::wow;
using Catalog = WowWardrobeCatalog;
using renderer::profiles::wow::CharacterDress;

constexpr usize kMostSteps = 100;
constexpr i32 kIconEdge = 128;
constexpr std::string_view kReadTitle = "Reading the wardrobe";
/// A texture that never lands holds nothing up.
constexpr auto kLongestWait = std::chrono::milliseconds(2500);

constexpr i32 kShoulders = static_cast<i32>(wow::WornSlot::Shoulders);
constexpr i32 kChest = static_cast<i32>(wow::WornSlot::Chest);

constexpr u32 Bit(i32 slot) {
    return 1u << slot;
}

Wardrobe::Traits MakeTraits() {
    Wardrobe::Traits t;
    t.tip = "wow_wardrobe.title.tip";
    t.tabs = {"wardrobe.tab.armour", "wardrobe.tab.weapons", nullptr};
    t.kinds = kWowKindKeys;
    t.kindsAtFirst = ~(1u << static_cast<u32>(Catalog::Kind::Placeholder));
    t.kindsKey = "wow_wardrobe.filters";
    t.kindsTip = "wow_wardrobe.filters.tip";
    t.undressTip = "wardrobe.undress.tip";
    t.saveTip = "wow_wardrobe.outfits.save.tip";
    t.colour = "wow_wardrobe.enchant";
    t.colourList = "enchants";
    t.colourWord = "mainhand_enchant:";
    t.colourSlots = true;
    t.firstSlot = kChest;
    t.setsTab = "wow_wardrobe.sets";
    t.setsLeave = "wow_wardrobe.sets.leave";
    t.squareLooks = true;
    t.told = true;
    t.copyTip = "wow_wardrobe.copy.tip";
    t.pasteTip = "wow_wardrobe.paste.tip";
    return t;
}

OutfitFile Outfits() {
    // The body is one of the outfit's own words.
    return OutfitFile(SettingsIniPath().parent_path() / "wow_outfits.ini", nullptr, "*");
}

bool HasItems(const WowWorn& worn) {
    return std::any_of(worn.items.begin(), worn.items.end(), [](u32 item) { return item != 0; });
}

/// The option ids.
enum : i32 { kSheathed, kSheathe, kApart };

/// Attachments round a place nothing hangs on.
std::span<const i32> AttachmentsOf(i32 place) {
    static constexpr std::array<i32, 1> kHead{11}, kLeft{6}, kBack{12}, kMain{1}, kOff{2};
    static constexpr std::array<i32, 2> kBoth{5, 6}, kTrunk{34, 53}, kWaist{53, 53}, kWrists{3, 4}, kPalms{1, 2},
        kFeet{47, 48};
    static constexpr std::array<i32, 4> kLegs{7, 8, 9, 10};
    static constexpr std::array<i32, 3> kFront{34, 53, 12};
    switch (static_cast<wow::WornSlot>(place)) {
    case wow::WornSlot::Shoulders:
        return kBoth;
    case wow::WornSlot::Shirt:
    case wow::WornSlot::Chest:
        return kFront;
    case wow::WornSlot::Tabard:
        return kTrunk;
    case wow::WornSlot::Waist:
        return kWaist;
    case wow::WornSlot::Legs:
        return kLegs;
    case wow::WornSlot::Feet:
        return kFeet;
    case wow::WornSlot::Wrist:
        return kWrists;
    case wow::WornSlot::Hands:
        return kPalms;
    case wow::WornSlot::Back:
        return kBack;
    case wow::WornSlot::MainHand:
        return kMain;
    case wow::WornSlot::OffHand:
        return kOff;
    default:
        return place == kWowLeftShoulder ? std::span<const i32>(kLeft) : std::span<const i32>(kHead);
    }
}

class WowWardrobeImpl final : public WowWardrobe {
public:
    WowWardrobeImpl(renderer::RenderService& service, io::LoadTaskRunner& tasks, DocumentManager& documents,
                    PlaybackController& playback, DocumentLoader& loader)
        : service_(service), tasks_(tasks), documents_(documents), playback_(playback), loader_(loader) {}

    const Traits& Has() const override {
        static const Traits traits = MakeTraits();
        return traits;
    }

    // ---- The frame ----

    void Update() override {
        const auto f = Current();
        // An animal's model is a creature's to every other tab that opens it.
        if (animal_ && !(f && f->animal && f->ref == *animal_)) {
            service_.Loader().WowCharacters().SetDress(*animal_, {});
            animal_.reset();
        }
        if (!f)
            return;
        FollowInstall();
        WowWardrobeState& state = *f->state;
        if (state.worn.classId == 0 && catalog_)
            if (const WowBodyOf who = WhoseBody(*f); who.race)
                state.worn.classId = std::max(who.race->defaultClass, 1u);
        auto& characters = service_.Loader().WowCharacters();
        if (state.on.lock() != f->adapter) {
            state.next.reset();
            if ((HasItems(state.worn) || f->animal) && !catalog_) {
                Read();
                return;
            }
            const CharacterDress has = characters.Dress(f->ref), dress = DressOf(f->At(), state.worn);
            const wow::ChrModelInfo* own = characters.BodyOf(f->ref);
            const auto bodyOf = [&](const CharacterDress& d) { return d.body != 0 || !own ? d.body : own->id; };
            const auto shownOf = [&, file = FileOf(f->At(), state.worn)](const CharacterDress& d) {
                const wow::ChrModelInfo& of = f->Picks();
                return wow::ShownChoices(of, wow::ChoicesOnFile(Tables(), of, d.choices, file), d.classId, d.raceBit);
            };
            state.on = f->adapter;
            // What it was spawned in may be this already.
            if (has.creature == dress.creature && has.outfit == dress.outfit &&
                (dress.outfit.Empty() || has.classId == dress.classId) &&
                (f->animal || bodyOf(has) == bodyOf(dress)) && shownOf(has) == shownOf(dress)) {
                state.shown = state.worn;
                Ready(*f);
            } else {
                Put(*f);
            }
        } else if (shown_ != &state) {
            // Two tabs may have one model: the next spawn is this one's.
            Give(f->ref, f->At(), state.worn);
        }
        shown_ = &state;
        if (state.next && (service_.Loader().WowRestyleReady(*state.next) ||
                           std::chrono::steady_clock::now() - state.since > kLongestWait))
            Show(*f);
    }

    void Settle() override {
        const auto f = Current();
        if (f && !catalog_ && (HasItems(f->state->worn) || f->animal))
            ReadNow();
        Update();
        if (const auto now = Current(); now && now->state->next)
            Show(*now);
    }

    // ---- Who ----

    Kind Who() const override {
        return Current() ? Kind::Player : Kind::None;
    }

    i32 Class() const override {
        const auto f = Current();
        return f ? static_cast<i32>(f->state->worn.classId) : -1;
    }

    bool Female() const override {
        return Body2();
    }

    std::vector<ClassRow> Classes() override {
        std::vector<ClassRow> out;
        if (!Current() || !catalog_)
            return out;
        for (const wow::RosterClass& cls : catalog_->Roster().classes)
            out.push_back({static_cast<i32>(cls.id), cls.name, cls.file, cls.icon});
        std::sort(out.begin(), out.end(), [](const ClassRow& a, const ClassRow& b) { return a.name < b.name; });
        return out;
    }

    void Become(i32 playerClass, bool female) override {
        const auto f = Current();
        if (!f || !ReadNow() || !catalog_->Roster().Class(static_cast<u32>(playerClass)))
            return;
        WowWorn worn = f->state->worn;
        worn.classId = static_cast<u32>(playerClass);
        const WowBodyOf who = WhoseBody(*f);
        const wow::ChrModelInfo* body = f->body;
        if (who.race && female != Body2() && TwoBodies())
            body = BodyFor(who.race->id, female ? 1 : 0, who.second);
        if (body && body->id != f->body->id)
            worn = WowCarriedOver(worn, *f->body, *body, RaceBitOf(*body));
        body = body ? body : f->body;
        WowDropBarred(worn, *body);
        const Stand to{body, worn.classId == kWowDruid ? f->At().form : 0};
        if (!(worn == f->state->worn) || !(to == f->At()))
            Apply(*f, std::move(worn), to);
    }

    std::vector<RaceRow> Races() const override {
        return catalog_ ? WowRaces(*catalog_, Tables(), Body2() ? 1 : 0) : std::vector<RaceRow>{};
    }

    i32 Race() const override {
        const auto f = Current();
        const WowBodyOf who = f && catalog_ ? WhoseBody(*f) : WowBodyOf{};
        if (!who.race)
            return -1;
        // Of the races that share this body the one that is listed.
        const wow::ChrModelInfo* own = BodyFor(who.race->id, 0, false);
        for (const RaceRow& row : Races())
            if (own && BodyFor(static_cast<u32>(row.id), 0, false) == own)
                return row.id;
        return static_cast<i32>(who.race->id);
    }

    bool Body2() const override {
        const auto f = Current();
        return f && (TwoBodies() ? f->body->sex == 1 : f->state->body2);
    }

    /// Whether the race has two in this form.
    bool TwoBodies() const {
        const auto f = Current();
        return f && Tables().ModelForRace(f->body->raceId, 0) != Tables().ModelForRace(f->body->raceId, 1);
    }

    u32 BodySign(bool body2, bool chosen) const override {
        return catalog_ ? catalog_->PieceHandle(catalog_->Roster().BodySign(body2 ? 1 : 0, chosen)) : 0;
    }

    void SetBody(i32 race, bool body2) override {
        const auto f = Current();
        if (!f || !ReadNow())
            return;
        const WowBodyOf who = WhoseBody(*f);
        // The other form goes along where the body alone changes.
        const bool second = who.second && who.race && static_cast<i32>(who.race->id) == race;
        const wow::ChrModelInfo* body = BodyFor(*f, static_cast<u32>(race), body2 ? 1 : 0, second);
        f->state->body2 = body2;
        if (body && body->id != f->body->id)
            Apply(*f, WowCarriedOver(f->state->worn, *f->body, *body, RaceBitOf(*body)), {body, f->At().form});
    }

    std::vector<FormRow> Forms() const override {
        const auto f = Current();
        const WowBodyOf who = f && catalog_ ? WhoseBody(*f) : WowBodyOf{};
        return who.race ? WowForms(*catalog_, Tables(), *who.race, Body2() ? 1 : 0, f->state->worn.classId)
                        : std::vector<FormRow>{};
    }

    std::string Form() const override {
        const auto f = Current();
        return f && catalog_ ? WhoOf(*f).form : std::string{};
    }

    void SetForm(std::string_view word) override {
        const auto f = Current();
        if (!f || !ReadNow())
            return;
        WowWho who = WhoOf(*f);
        who.form = std::string(word);
        // Each body keeps its own choices: they are of other numbers.
        if (const auto to = StandOf(*f, who); to && !(*to == f->At()))
            Apply(*f, f->state->worn, *to);
    }

    // ---- What the body may be ----

    std::vector<Group> Groups() const override {
        return catalog_ ? WowGroups(*catalog_, BodyOptions()) : std::vector<Group>{};
    }

    const std::vector<BodyOption>& BodyOptions() const override {
        const auto f = Current();
        if (!f || !catalog_) {
            body_.options.clear();
            body_.id = 0;
            return body_.options;
        }
        const WowWorn& worn = f->state->worn;
        const wow::ChrModelInfo& of = f->Picks();
        if (body_.id != of.id || body_.body != f->body->id || body_.classId != worn.classId ||
            body_.choices != worn.choices) {
            body_.id = of.id;
            body_.body = f->body->id;
            body_.classId = worn.classId;
            body_.choices = worn.choices;
            const i32 bit = RaceBitOf(*f->body);
            body_.options = f->animal ? WowFormOptions(catalog_->Roster(), of, f->state->form, worn, bit)
                                      : WowBodyOptions(catalog_->Roster(), of, worn, bit);
        }
        return body_.options;
    }

    void SetBodyOption(u32 option, i32 choice) override {
        ChangeBody([&](const wow::CustomizationOption& o) -> std::optional<u32> {
            return o.id == option ? std::optional(static_cast<u32>(choice)) : std::nullopt;
        });
    }

    void Randomize() override {
        const auto f = Current();
        if (!f || !ReadNow())
            return;
        static std::mt19937 dice{std::random_device{}()};
        WowWorn worn = f->state->worn;
        WowRollBody(worn, f->Picks(), RaceBitOf(*f->body), dice);
        if (!(worn == f->state->worn))
            Apply(*f, std::move(worn), f->At());
    }

    void ResetBody() override {
        ChangeBody([](const wow::CustomizationOption&) { return std::optional(0u); });
    }

    // ---- What the install offers ----

    Catalogue Read() override {
        if (!Current())
            return {};
        if (catalog_)
            return {Stage::Ready, 1.0f};
        if (!asked_)
            StartRead();
        if (!reading_)
            return {};
        // One task at a time: the snapshot may be of what this waits behind.
        const io::ProgressSnapshot snap = tasks_.Poll();
        return {Stage::Reading, snap.title == kReadTitle && !snap.indeterminate ? snap.fraction : -1.0f};
    }

    bool ReadNow() override {
        if (!catalog_) {
            io::IContentProvider* provider = service_.Scene().ActiveContentProvider();
            asked_ = true;
            Take(provider, provider ? Catalog::Read(*provider, nullptr) : nullptr);
        }
        return catalog_ != nullptr;
    }

    void OnProfileApplying() override {
        ++install_;
        asked_ = false;
        nobody_.reset();
        catalog_.reset();
        icons_.reset();
    }

    bool Matches(const Cell& cell, std::string_view search) const override {
        return MatchesSearch({cell.name, cell.set, cell.file, cell.word}, search) ||
               std::any_of(cell.also.begin(), cell.also.end(),
                           [&](const std::string& also) { return MatchesSearch({also}, search); });
    }

    Cell Told(const Cell& cell) const override {
        Cell out = cell;
        if (catalog_)
            WowTell(*catalog_, out);
        return out;
    }

    // ---- Slots ----

    std::vector<Slot> Slots() const override {
        std::vector<Slot> out;
        const auto f = Current();
        if (!f)
            return out;
        const u32 barred = BarredOf(*f->body);
        for (const i32 place : kWowSlotOrder) {
            if ((barred >> place & 1u) != 0)
                continue;
            out.push_back(SlotAt(*f, place));
            if (place == kShoulders && Apart(*f->state))
                out.push_back(SlotAt(*f, kWowLeftShoulder));
        }
        return out;
    }

    const std::vector<Cell>& Looks(i32 slot, std::string_view search, u32 kinds) override {
        const auto f = Current();
        if (!f || !catalog_ || !IsSlot(slot))
            return kNone;
        LooksKey key{catalog_, WowQueryOf(*catalog_, *f->state, slot)};
        key.query.search = std::string(search);
        key.query.kinds = kinds;
        if (!(key == looksKey_)) {
            looks_.clear();
            shapes_.clear();
            for (const Catalog::Shape& shape : catalog_->Shapes(key.query)) {
                const Catalog::Wearer* w = catalog_->All().Wearer(shape.wearer);
                shapes_.push_back(catalog_->ShapeOf(*w));
                looks_.push_back(WowCellOf(*catalog_, *w));
                looks_.back().versions = static_cast<u32>(shape.versions.size());
            }
            // One the user left in another version is worn in that again.
            for (const auto& [place, version] : f->state->lastVersion)
                if (static_cast<i32>(place) == slot)
                    Remember(version);
            looksKey_ = std::move(key);
        }
        return looks_;
    }

    std::vector<Filter> Filters(i32 slot) const override {
        const auto f = Current();
        return f && catalog_ ? WowFilters(*catalog_, *f->state, slot, WeaponsAt(slot)) : std::vector<Filter>{};
    }

    void SetFilter(i32 slot, i32 filter, i32 value) override {
        if (const auto f = Current(); f && catalog_)
            WowSetFilter(*catalog_, *f->state, slot, WeaponsAt(slot), filter, value);
    }

    const std::vector<Cell>& Versions(i32 slot) override {
        const auto f = Current();
        const Catalog::Wearer* w = f && catalog_ && IsSlot(slot) ? WornAt(*f, slot) : nullptr;
        if (!w)
            return kNone;
        const VersionsKey key{catalog_, w->id, slot, f->state->worn.classId, f->state->everyClass};
        if (!(key == versionsKey_)) {
            versionsKey_ = key;
            versions_.clear();
            for (const u32 id : catalog_->Versions(*w, slot, key.classId, key.everyClass))
                versions_.push_back(WowVersionCell(*catalog_, *catalog_->All().Wearer(id), versions_.size() + 1));
        }
        return versions_;
    }

    const std::vector<Cell>& Colours(i32) override {
        if (!Current() || !catalog_)
            return kNone;
        if (enchants_.empty())
            for (const u32 e : catalog_->Enchants())
                enchants_.push_back(WowEnchantCell(catalog_->All().enchants[e]));
        return enchants_;
    }

    void SetItem(i32 slot, i32 id) override {
        if (!IsSlot(slot))
            return;
        Change([&](const Focus& f, WowWorn& worn) {
            WowPutOn(*catalog_, worn, slot, static_cast<u32>(std::max(id, 0)));
            if (id <= 0)
                return;
            auto& last = f.state->lastVersion;
            std::erase_if(last, [&](const auto& seen) {
                const Catalog::Wearer* was = catalog_->All().Wearer(seen.second);
                const Catalog::Wearer* now = catalog_->All().Wearer(static_cast<u32>(id));
                return static_cast<i32>(seen.first) == slot && was && now &&
                       catalog_->ShapeOf(*was) == catalog_->ShapeOf(*now);
            });
            last.emplace_back(static_cast<u32>(slot), static_cast<u32>(id));
            if (looksKey_.catalog == catalog_ && looksKey_.query.place == slot)
                Remember(static_cast<u32>(id));
        });
    }

    void SetDye(i32 slot, i32 id) override {
        if (IsWowHand(slot))
            Change([&](const Focus&, WowWorn& worn) {
                worn.enchants[slot == kWowMainHand ? 0 : 1] = static_cast<u32>(std::max(id, 0));
            });
    }

    void DyeAll(i32 id) override {
        Change([&](const Focus&, WowWorn& worn) { worn.enchants.fill(static_cast<u32>(std::max(id, 0))); });
    }

    std::optional<SetRow> SetOf(i32 slot) const override {
        const auto f = Current();
        const wow::ItemSet* set = f && catalog_ && IsSlot(slot) ? WowSetAt(*catalog_, f->state->worn, slot) : nullptr;
        if (!set)
            return std::nullopt;
        const std::vector<SetPiece> pieces = WowSetPieces(*catalog_, *set, f->state->worn);
        return SetRow{WowSetName(*catalog_, *set),
                      static_cast<i32>(std::count_if(pieces.begin(), pieces.end(), [](const auto& p) { return p.worn; })),
                      static_cast<i32>(pieces.size())};
    }

    void WearSet(i32 slot) override {
        Change([&](const Focus&, WowWorn& worn) {
            if (const wow::ItemSet* set = WowSetAt(*catalog_, worn, slot))
                WowPutOn(*catalog_, worn, *set, /*leaveOthers=*/true);
        });
    }

    const std::vector<SetEntry>& Sets(std::string_view search) override {
        static const std::vector<SetEntry> none;
        const auto f = Current();
        if (!f || !catalog_)
            return none;
        const WowWardrobeState& state = *f->state;
        const SetsKey key{catalog_, state.everyClass ? 0 : state.worn.classId, state.expansion, state.smallSets,
                          std::string(search)};
        if (!(key == setsKey_)) {
            setsKey_ = key;
            sets_ = WowSetEntries(*catalog_, state, search);
        }
        return sets_;
    }

    std::vector<SetPiece> SetPieces(i32 set) const override {
        const auto f = Current();
        const wow::ItemSet* of = f && catalog_ ? WowSetById(*catalog_, static_cast<u32>(set)) : nullptr;
        return of ? WowSetPieces(*catalog_, *of, f->state->worn) : std::vector<SetPiece>{};
    }

    void WearSetWhole(i32 set, bool leaveOthers) override {
        Change([&](const Focus&, WowWorn& worn) {
            if (const wow::ItemSet* of = WowSetById(*catalog_, static_cast<u32>(set)))
                WowPutOn(*catalog_, worn, *of, leaveOthers);
        });
    }

    bool Sheathed() const override {
        const auto f = Current();
        return f && f->state->worn.sheathed;
    }

    void SetSheathed(bool sheathed) override {
        Change([&](const Focus&, WowWorn& worn) { worn.sheathed = sheathed; });
    }

    // ---- What goes with the outfit ----

    std::vector<Option> Options() const override {
        std::vector<Option> out;
        const auto f = Current();
        if (!f)
            return out;
        const WowWorn& worn = f->state->worn;
        if (Option apart; catalog_) {
            apart.id = kApart;
            apart.label = i18n::tr("wow_wardrobe.apart");
            apart.tip = i18n::tr("wow_wardrobe.apart.tip");
            apart.now = Apart(*f->state) ? 1 : 0;
            apart.slots = Bit(kShoulders) | Bit(kWowLeftShoulder);
            out.push_back(std::move(apart));
        }
        Option where;
        where.id = kSheathe;
        where.label = i18n::tr("wow_wardrobe.sheathe");
        where.tip = i18n::tr("wow_wardrobe.sheathe.tip");
        where.names = {i18n::tr("wow_wardrobe.sheathe.back"), i18n::tr("wow_wardrobe.sheathe.side"),
                       i18n::tr("wow_wardrobe.sheathe.hidden")};
        where.values = {"back", "side", "hidden"};
        where.word = "sheathe";
        where.beside = true;
        where.slots = Bit(kWowMainHand) | Bit(kWowOffHand);
        where.now = HangsAt(*f);
        where.offered = PlacesOf(*f);
        out.push_back(std::move(where));
        out.push_back({.id = kSheathed, .label = i18n::tr("wardrobe.sheathe"), .now = worn.sheathed ? 1 : 0});
        return out;
    }

    void SetOption(i32 id, i32 value) override {
        if (const auto f = Current(); f && id == kApart)
            f->state->apart = value != 0;
        Change([&](const Focus&, WowWorn& worn) {
            if (id == kSheathed)
                worn.sheathed = value != 0;
            else if (id == kSheathe)
                worn.sheathe = static_cast<u8>(std::clamp(value, 0, 2) + 1);
            else if (id == kApart && value == 0)
                worn.items[kWowLeftShoulder] = 0;
        });
    }

    // ---- Whole outfits ----

    std::vector<std::string> Bundles() override {
        return {};
    }
    void WearBundle(usize) override {}

    void Undress() override {
        Change([](const Focus&, WowWorn& worn) { WowUndress(worn); });
    }

    const std::vector<Cell>& Presets() override {
        const auto f = Current();
        if (!f || !catalog_)
            return kNone;
        const fs::file_time_type written = Outfits().Written();
        const u32 classId = f->state->worn.classId;
        if (!presets_ || written != presetsWritten_ || classId != presetsOf_) {
            presetsWritten_ = written;
            presetsOf_ = classId;
            presets_.emplace();
            for (const OutfitPreset& p : Outfits().List()) {
                if (p.playerClass != ClassFile(classId))
                    continue;
                const WowWorn worn = WowParseWords(*catalog_, p.words, {}, nullptr, {});
                const auto any = std::find_if(worn.items.begin(), worn.items.end(), [](u32 i) { return i != 0; });
                const u32 shown = worn.items[static_cast<usize>(kChest)] != 0 ? worn.items[static_cast<usize>(kChest)]
                                  : any != worn.items.end()                   ? *any
                                                                              : 0;
                const Catalog::Wearer* w = shown != 0 ? catalog_->All().Wearer(shown) : nullptr;
                Cell c = w ? WowCellOf(*catalog_, *w) : Cell{};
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
        return Outfits().Write({std::string(name), ClassFile(f->state->worn.classId), false, Words()});
    }

    bool LoadPreset(std::string_view name) override {
        const auto f = Current();
        const auto preset = f && ReadNow() ? Outfits().Read(name) : std::nullopt;
        if (!preset)
            return false;
        std::vector<std::string> issues;
        // Whole: what it says nothing of is the body's own, and off.
        WowWorn from;
        from.classId = f->state->worn.classId;
        WowWho was = WhoOf(*f);
        was.form.clear();
        Wear(*f, preset->words, issues, from, was);
        for (const std::string& issue : issues)
            std::fprintf(stderr, "[wow] outfit '%s': %s\n", preset->name.c_str(), issue.c_str());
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

    std::vector<std::string> Missing() const override {
        std::vector<std::string> out;
        if (const auto f = Current())
            for (const u8 place : f->state->missing)
                out.push_back(i18n::tr(kWowPlaceKeys[place]));
        return out;
    }

    bool Bounds(i32 slot, Vector3f& lo, Vector3f& hi) const override {
        const auto f = Current();
        const renderer::model::Actor* hero = f ? service_.Scene().Actors().Find(f->actor) : nullptr;
        if (!hero || (slot != -1 && !IsSlot(slot)))
            return false;
        WorldBox box;
        // A head to look at rather than its helm.
        if (slot >= 0)
            for (const auto& worn : service_.Loader().WowWornModels(f->actor)) {
                const renderer::model::Actor* model = service_.Scene().Actors().Find(worn.actor);
                const bool there = !worn.model.ofBody && worn.model.attachment != wow::kOnSkeleton &&
                                   static_cast<i32>(worn.model.slot) == (slot == kWowLeftShoulder ? kShoulders : slot) &&
                                   (slot != kWowLeftShoulder || worn.model.attachment == 6);
                if (!model || !there)
                    continue;
                if (const auto adapter = std::dynamic_pointer_cast<io::M2ModelAdapter>(model->animation.Source()))
                    AddPosed(box, *model, *adapter, [](i32) { return true; });
            }
        if (!box.any)
            AddRound(box, *hero, *f->adapter, slot);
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

    std::string GameText() const override {
        const auto f = Current();
        return f && catalog_ ? WowGameText(*catalog_, f->state->worn) : std::string{};
    }

    bool SetGameText(std::string_view text, std::vector<std::string>& issues) override {
        const auto f = Current();
        if (!f || !ReadNow())
            return false;
        WowWorn worn = f->state->worn;
        if (!WowReadGameText(*catalog_, text, worn, &issues))
            return false;
        if (!(worn == f->state->worn))
            Apply(*f, std::move(worn), {f->body});
        return true;
    }

    std::string Words() const override {
        const auto f = Current();
        return f && catalog_ ? WowWords(*catalog_, WhoOf(*f), f->state->worn, BodiesOf(f->At()))
                             : std::string{};
    }

    void SetWords(std::string_view words, std::vector<std::string>& issues) override {
        const auto f = Current();
        if (!f || !ReadNow()) {
            issues.push_back(f ? "the install's items could not be read"
                               : "the open model is no World of Warcraft player character");
            return;
        }
        Wear(*f, words, issues, f->state->worn, WhoOf(*f));
    }

private:
    static inline const std::vector<Cell> kNone;

    /// What a character is at the moment: a body, and the animal it has turned
    /// into, by its form.
    struct Stand {
        const wow::ChrModelInfo* body = nullptr;
        u32 form = 0;
        bool operator==(const Stand&) const = default;
    };

    /// The tab's character and what it wears.
    struct Focus {
        std::shared_ptr<io::M2ModelAdapter> adapter;
        WowWardrobeState* state = nullptr;
        const wow::ChrModelInfo* body = nullptr;   ///< Its own, whatever it is now.
        const wow::ChrModelInfo* animal = nullptr; ///< What it is instead, or null.
        ContentRef ref;
        u32 actor = 0;

        Stand At() const {
            return {body, animal ? state->form : 0};
        }
        /// Whose options are chosen from.
        const wow::ChrModelInfo& Picks() const {
            return animal ? *animal : *body;
        }
    };

    static bool IsSlot(i32 slot) {
        return slot >= 0 && static_cast<usize>(slot) < kWowPlaces;
    }

    const wow::ChrCustomizationTable& Tables() const {
        return service_.Loader().WowCharacters().Tables();
    }

    // Asked several times a frame: which body a model is, is looked up once.
    std::optional<Focus> Current() const {
        if (!documents_.Active())
            return std::nullopt;
        DocumentState& state = documents_.ActiveState();
        const renderer::model::Actor* actor = service_.Scene().Actors().Find(state.focusActor);
        Focus f;
        f.adapter = actor ? std::dynamic_pointer_cast<io::M2ModelAdapter>(actor->animation.Source()) : nullptr;
        if (!f.adapter)
            return std::nullopt;
        f.ref = RefOf(state.modelPath);
        f.state = state.wowWardrobe.get();
        f.actor = state.focusActor;
        if (f.state->body == 0 || f.state->at != state.modelPath) {
            if (!Tables().Loaded() || nobody_.lock() == f.adapter)
                return std::nullopt;
            const auto& characters = service_.Loader().WowCharacters();
            const wow::ChrModelInfo* body = characters.BodyOf(f.ref);
            if (!body || body->raceId == 0) {
                nobody_ = f.adapter;
                return std::nullopt;
            }
            Be(*f.state, {body}, state.modelPath);
            std::vector<u32>& choices = f.state->worn.choices;
            choices = wow::ChoicesOnFile(Tables(), *body, choices, characters.ModelFileId(f.ref));
            std::sort(choices.begin(), choices.end());
        }
        f.body = Tables().Model(f.state->body);
        f.animal = f.state->form != 0 ? Tables().ModelForForm(f.state->form) : nullptr;
        return f.body && (f.animal || f.state->form == 0) ? std::optional(std::move(f)) : std::nullopt;
    }

    static ContentRef RefOf(const fs::path& path) {
        return ContentRef::FromPath(io::PathToUtf8(path));
    }

    // ---- Whose body ----

    WowBodyOf WhoseBody(const Focus& f) const {
        return catalog_ ? WowRaceOfBody(catalog_->Roster(), Tables(), *f.body) : WowBodyOf{};
    }

    i32 RaceBitOf(const wow::ChrModelInfo& body) const {
        const WowBodyOf of = catalog_ ? WowRaceOfBody(catalog_->Roster(), Tables(), body) : WowBodyOf{};
        return of.race ? of.race->bit : -1;
    }

    const wow::ChrModelInfo* BodyFor(u32 race, u32 sex, bool second) const {
        return WowBodyFor(catalog_->Roster(), Tables(), race, sex, second);
    }
    /// The same for the tab's character, who keeps an old body until another is asked for.
    const wow::ChrModelInfo* BodyFor(const Focus& f, u32 race, u32 sex, bool second) const {
        const bool stays = f.body->old && !second && f.body->raceId == race && f.body->sex == sex;
        return stays ? f.body : BodyFor(race, sex, second);
    }

    WowWho WhoOf(const Focus& f) const {
        WowWho who;
        const WowBodyOf of = WhoseBody(f);
        who.race = of.race ? of.race->id : 0;
        who.sex = Body2() ? 1 : 0;
        if (f.animal)
            who.form = WowFormWord(f.state->form);
        else if (of.second)
            who.form = WowOtherForm(*catalog_, *of.race, who.sex).word;
        return who;
    }

    /// Empty where that race has no such form.
    std::optional<Stand> StandOf(const Focus& f, const WowWho& who) const {
        const wow::RosterRace* race = catalog_->Roster().Race(who.race);
        const u32 form = WowFormOf(who.form);
        const bool second = !who.form.empty() && form == 0;
        if (!race || (form != 0 && !Tables().ModelForForm(form)) ||
            (second && WowOtherForm(*catalog_, *race, who.sex).word != who.form))
            return std::nullopt;
        const wow::ChrModelInfo* body = BodyFor(f, who.race, who.sex, second);
        return body ? std::optional(Stand{body, form}) : std::nullopt;
    }

    WowBodies BodiesOf(const Stand& at) const {
        return {at.body, at.form != 0 ? Tables().ModelForForm(at.form) : nullptr, RaceBitOf(*at.body)};
    }

    /// The creature that is what @p worn makes of the animal at @p at; null for
    /// the animal's own model, and for a body.
    const wow::CreatureLook* CreatureOf(const Stand& at, const WowWorn& worn) const {
        const WowBodies of = BodiesOf(at);
        return of.animal ? wow::CreatureLookOf(Tables(), wow::ShownChoices(*of.animal, worn.choices, worn.classId,
                                                                           of.raceBit))
                         : nullptr;
    }

    u32 FileOf(const Stand& at, const WowWorn& worn) const {
        if (at.form == 0)
            return wow::BodyFileOf(Tables(), *at.body,
                                   wow::ShownChoices(*at.body, worn.choices, worn.classId, RaceBitOf(*at.body)));
        const wow::CreatureLook* creature = CreatureOf(at, worn);
        const wow::ChrModelInfo* own = Tables().ModelForForm(at.form);
        return creature ? creature->modelFileId : own ? own->modelFileId : 0;
    }

    /// A bit per place the body shows nothing on.
    static u32 BarredOf(const wow::ChrModelInfo& body) {
        return body.shownSlots != 0 ? ~body.shownSlots & ((1u << wow::kBodySlots) - 1) : 0;
    }

    std::string ClassFile(u32 classId) const {
        const wow::RosterClass* cls = catalog_ ? catalog_->Roster().Class(classId) : nullptr;
        return cls ? cls->file : std::string{};
    }

    // ---- The lists ----

    static bool Apart(const WowWardrobeState& state) {
        return state.apart || state.worn.items[kWowLeftShoulder] != 0;
    }

    const Catalog::Wearer* WornAt(const Focus& f, i32 place) const {
        const u32 id = f.state->worn.items[static_cast<usize>(place)];
        return id != 0 && catalog_ ? catalog_->All().Wearer(id) : nullptr;
    }

    Slot SlotAt(const Focus& f, i32 place) const {
        Slot s;
        s.id = place;
        s.key = place == kShoulders && Apart(*f.state) ? "wow_wardrobe.right_shoulder"
                                                       : kWowPlaceKeys[static_cast<usize>(place)];
        const std::string_view word = kWowGlyphs[static_cast<usize>(place)];
        s.word = place == kWowLeftShoulder ? "leftshoulder" : std::string(word);
        s.weapon = s.dyed = IsWowHand(place);
        s.tab = s.weapon ? 1 : 0;
        if (!catalog_)
            return s;
        s.glyph = catalog_->GlyphOf(word);
        if (const Catalog::Wearer* w = WornAt(f, place)) {
            s.worn = WowCellOf(*catalog_, *w);
            WowTell(*catalog_, s.worn);
            if (looksKey_.catalog == catalog_ && looksKey_.query.place == place) {
                const auto at = std::find(shapes_.begin(), shapes_.end(), catalog_->ShapeOf(*w));
                if (at != shapes_.end())
                    s.look = looks_[static_cast<usize>(at - shapes_.begin())].id;
            }
        }
        if (s.dyed) {
            s.dyeGlyph = catalog_->GlyphOf("enchant");
            if (const wow::EnchantLook* e = catalog_->Enchant(f.state->worn.enchants[place == kWowMainHand ? 0 : 1]))
                s.dye = WowEnchantCell(*e);
        }
        return s;
    }

    /// The cell of @p version's shape is @p version from now on.
    void Remember(u32 version) {
        const Catalog::Wearer* w = catalog_->All().Wearer(version);
        const auto at = w ? std::find(shapes_.begin(), shapes_.end(), catalog_->ShapeOf(*w)) : shapes_.end();
        if (at == shapes_.end())
            return;
        Cell& cell = looks_[static_cast<usize>(at - shapes_.begin())];
        const u32 versions = cell.versions;
        cell = WowCellOf(*catalog_, *w);
        cell.versions = versions;
    }

    /// The kinds of weapon a hand may hold, by name.
    std::span<const u8> WeaponsAt(i32 slot) const {
        if (!IsWowHand(slot))
            return {};
        auto& kinds = weapons_[slot == kWowMainHand ? 0 : 1];
        if (kinds.empty())
            kinds = catalog_->WeaponKinds(slot);
        return kinds;
    }

    /// Where @p w hangs under @p choice, as the panel's three: the back, the
    /// side, nowhere.
    i32 HangsAt(const Catalog::Wearer& w, wow::SheathChoice choice) const {
        switch (static_cast<wow::Sheath>(wow::SheathPlace(Catalog::SheatheOf(catalog_->All(), w), choice,
                                                          catalog_->All().Item(w).kind,
                                                          Catalog::SubclassOf(catalog_->All(), w)))) {
        case wow::Sheath::Hip:
            return 1;
        case wow::Sheath::Back:
        case wow::Sheath::Staff:
        case wow::Sheath::Shield:
        case wow::Sheath::Crossbow:
        case wow::Sheath::StaffRight:
            return 0;
        default:
            return 2;
        }
    }

    i32 HangsAt(const Focus& f) const {
        const auto choice = static_cast<wow::SheathChoice>(f.state->worn.sheathe);
        const Catalog::Wearer* w = WornAt(f, kWowMainHand);
        w = w ? w : WornAt(f, kWowOffHand);
        return w                                   ? HangsAt(*w, choice)
               : choice == wow::SheathChoice::Side   ? 1
               : choice == wow::SheathChoice::Hidden ? 2
                                                     : 0;
    }

    /// A bit per place one of the weapons has: a staff has none at the side.
    u32 PlacesOf(const Focus& f) const {
        using enum wow::SheathChoice;
        u32 out = 0;
        for (const i32 hand : {kWowMainHand, kWowOffHand})
            if (const Catalog::Wearer* w = WornAt(f, hand))
                for (const auto choice : {Back, Side, Hidden})
                    out |= 1u << HangsAt(*w, choice);
        return out != 0 ? out : ~0u;
    }

    // ---- The outfit ----
    // ---- The outfit ----

    /// Another outfit. An animal shows none, so it is the character again.
    template <class Fn> void Change(Fn&& fn) {
        // A script may ask before anything was read, or while it is.
        const auto f = Current();
        if (!f || !ReadNow())
            return;
        WowWorn worn = f->state->worn;
        fn(*f, worn);
        if (!(worn == f->state->worn))
            Apply(*f, std::move(worn), {f->body});
    }

    /// @p choose says which choice each option has now, 0 to leave it to the
    /// others, or nothing for as it is.
    template <class Fn> void ChangeBody(Fn&& choose) {
        const auto f = Current();
        if (!f || !ReadNow())
            return;
        WowWorn worn = f->state->worn;
        const i32 bit = RaceBitOf(*f->body);
        for (const wow::CustomizationOption& option : f->Picks().options)
            if (const std::optional<u32> choice = choose(option))
                WowChoose(worn, f->Picks(), option, *choice, bit);
        if (!(worn == f->state->worn))
            Apply(*f, std::move(worn), f->At());
    }

    /// @p words over the outfit @p from of @p was.
    void Wear(const Focus& f, std::string_view words, std::vector<std::string>& issues, const WowWorn& from,
              const WowWho& was) {
        const WowWho who = WowWhoOf(*catalog_, words, &issues, was);
        std::optional<Stand> to = StandOf(f, who);
        if (!to) {
            issues.push_back("that race has no form '" + who.form + "'");
            to = f.At();
        }
        WowWorn worn = to->body->id == f.body->id ? from : WowCarriedOver(from, *f.body, *to->body, RaceBitOf(*to->body));
        worn = WowParseWords(*catalog_, words, BodiesOf(*to), &issues, worn);
        WowDropBarred(worn, *to->body);
        if (to->form != 0 && worn.classId != kWowDruid) {
            issues.push_back("'" + who.form + "' is a form of a druid's");
            to->form = 0;
        }
        f.state->body2 = who.sex == 1;
        if (!(worn == f.state->worn) || !(*to == f.At()))
            Apply(f, std::move(worn), *to);
    }

    void Apply(const Focus& f, WowWorn worn, const Stand& to) {
        WowWardrobeState& state = *f.state;
        state.undo.push_back(StepOf(f));
        if (state.undo.size() > kMostSteps)
            state.undo.erase(state.undo.begin());
        state.redo.clear();
        Go(f, std::move(worn), to);
    }

    static WowWardrobeState::Step StepOf(const Focus& f) {
        return {f.body->id, f.At().form, f.state->worn};
    }

    void Step(const Focus& f, std::vector<WowWardrobeState::Step>& from, std::vector<WowWardrobeState::Step>& to) {
        const wow::ChrModelInfo* body = !from.empty() ? Tables().Model(from.back().body) : nullptr;
        if (!body)
            return;
        WowWardrobeState::Step step = std::move(from.back());
        from.pop_back();
        to.push_back(StepOf(f));
        Go(f, std::move(step.worn), {body, step.form});
    }

    // The tab is @p to from now on, in @p worn.
    void Go(const Focus& f, WowWorn worn, const Stand& to) {
        if (FileOf(to, worn) != FileOf(f.At(), f.state->worn)) {
            Reopen(f, std::move(worn), to);
            return;
        }
        f.state->worn = std::move(worn);
        Be(*f.state, to, f.state->at);
        const auto now = Current();
        if (!now || !Put(*now))
            loader_.ReloadActiveModel();
    }

    /// @p state's character is @p at, whose model is at @p path.
    static void Be(WowWardrobeState& state, const Stand& at, const fs::path& path) {
        state.body = at.body->id;
        state.form = at.form;
        state.at = path;
    }

    CharacterDress DressOf(const Stand& at, const WowWorn& worn) const {
        CharacterDress dress;
        dress.classId = worn.classId;
        dress.raceBit = RaceBitOf(*at.body);
        dress.choices = worn.choices;
        if (at.form != 0) {
            const wow::CreatureLook* creature = CreatureOf(at, worn);
            dress.creature = creature ? creature->displayId : 0;
            return dress;
        }
        dress.body = at.body->id;
        if (catalog_)
            dress.outfit = WowOutfitOf(*catalog_, worn, BarredOf(*at.body));
        return dress;
    }

    /// What the next spawn of @p ref starts in.
    void Give(const ContentRef& ref, const Stand& at, const WowWorn& worn) {
        service_.Loader().WowCharacters().SetDress(ref, DressOf(at, worn));
        if (at.form != 0)
            animal_ = ref;
    }

    // Read what the tab wears; Update shows it once its textures are there.
    bool Put(const Focus& f) {
        Adopt();
        Give(f.ref, f.At(), f.state->worn);
        f.state->next = service_.Loader().PrepareWowRestyle(f.actor, f.ref, DressOf(f.At(), f.state->worn));
        f.state->nextWorn = f.state->worn;
        f.state->on = f.adapter;
        f.state->since = std::chrono::steady_clock::now();
        return f.state->next != nullptr;
    }

    /// The item tables are here already: the renderer need not read its own.
    void Adopt() {
        io::IContentProvider* provider = service_.Scene().ActiveContentProvider();
        auto& characters = service_.Loader().WowCharacters();
        characters.SetContentProvider(provider);
        if (catalog_)
            characters.AdoptEquipment(provider, catalog_->Equipment());
    }

    void Show(const Focus& f) {
        const std::shared_ptr<renderer::model::WowRestyle> next = std::exchange(f.state->next, nullptr);
        f.state->missing.clear();
        for (const wow::WornSlot slot : next->look.missing)
            f.state->missing.push_back(static_cast<u8>(slot));
        if (!service_.Loader().ApplyWowRestyle(f.actor, *next)) {
            loader_.ReloadActiveModel();
            return;
        }
        f.state->shown = f.state->nextWorn;
        Ready(f);
    }

    /// Stand as the weapons ask, unless the user chose another clip.
    void Ready(const Focus& f) {
        const std::vector<std::string>& names = playback_.SequenceNames();
        const auto named = [&](std::string_view name) {
            const auto it = std::find(names.begin(), names.end(), name);
            return it != names.end() && !name.empty() ? static_cast<i32>(it - names.begin()) : -1;
        };
        const i32 playing = playback_.ActiveSequence(), stand = named(io::M2AnimationName(0));
        std::string& ready = f.state->readyClip;
        // A model opens at its first clip, which a few races have a hand's in.
        if (playing < 0 || (playing != (ready.empty() ? stand : named(ready)) && !(ready.empty() && playing == 0)))
            return;
        i32 next = catalog_ && !f.animal ? named(io::M2AnimationName(WowReadyAnimation(*catalog_, f.state->shown)))
                                         : stand;
        next = next < 0 ? stand : next;
        if (next < 0)
            return;
        ready = names[static_cast<usize>(next)];
        if (next != playing)
            playback_.SelectSequence(next);
    }

    // The tab is that model's now: a reload opens it. The clip stays as it was,
    // and so does the view, by how the viewer frames either model: a Tauren
    // after a Gnome fills as much of it.
    void Reopen(const Focus& f, WowWorn worn, const Stand& to) {
        Document& doc = *documents_.Active();
        WowWardrobeState& state = *f.state;
        const io::IContentProvider* provider = service_.Scene().ActiveContentProvider();
        const u32 file = FileOf(to, worn);
        const std::string path = provider ? provider->PathForFileId(file) : std::string{};
        if (path.empty()) {
            std::fprintf(stderr, "[wow] no name for the body in file %u: is there a listfile?\n", file);
            return;
        }
        const Stand from = f.At();
        const WowWorn had = state.worn;
        const fs::path was = doc.state.modelPath;
        const std::string title = doc.title;
        const std::vector<std::string>& names = playback_.SequenceNames();
        const i32 playing = playback_.ActiveSequence();
        std::string clip =
            playing >= 0 && static_cast<usize>(playing) < names.size() ? names[static_cast<usize>(playing)] : "";
        // One the weapons asked for is asked for anew, and so is the one a
        // model opens at.
        if (clip == state.readyClip || (state.readyClip.empty() && playing == 0)) {
            clip.clear();
            state.readyClip.clear();
        }
        renderer::Camera& camera = service_.Scene().Camera();
        const renderer::Camera view = camera;
        const bool orbits = camera.GetMode() == renderer::Camera::Mode::Orbital;
        if (orbits)
            playback_.FrameFocusActor(/*keepView=*/true);
        const renderer::Camera framed = std::exchange(camera, view);
        state.next.reset();
        const auto open = [&](const fs::path& model, std::string name, const Stand& at, WowWorn on) {
            doc.state.modelPath = model;
            doc.title = std::move(name);
            state.worn = std::move(on);
            Be(state, at, model);
            Adopt();
            Give(RefOf(model), at, state.worn);
            return loader_.ReloadActiveModel();
        };
        const fs::path model = io::FsPathFromUtf8(path);
        if (!open(model, io::PathToUtf8(model.filename()), to, std::move(worn))) {
            open(was, title, from, had);
            return;
        }
        Update();
        if (orbits && framed.GetDistance() > 0.0f) {
            camera.SetYaw(view.GetYaw());
            camera.SetPitch(view.GetPitch());
            playback_.FrameFocusActor(/*keepView=*/true);
            const f32 scale = camera.GetDistance() / framed.GetDistance();
            camera.SetTarget(camera.GetTarget() + (view.GetTarget() - framed.GetTarget()) * scale);
            camera.SetDistance(view.GetDistance() * scale);
        } else {
            camera = view;
        }
        const std::vector<std::string>& now = playback_.SequenceNames();
        if (const auto it = std::find(now.begin(), now.end(), clip); it != now.end())
            playback_.SelectSequence(static_cast<i32>(it - now.begin()));
    }

    /// Round the attachments of @p place, or the head for -1.
    static void AddRound(WorldBox& box, const renderer::model::Actor& hero, io::M2ModelAdapter& model, i32 place) {
        const auto pose = hero.animation.Evaluate(Matrix44f::identity(), {}, 0);
        const auto& attachments = model.SourceModel().attachments;
        const ModelBounds body = model.GetBounds();
        const f32 reach = (body.max.z - body.min.z) * 0.1f;
        for (const i32 id : AttachmentsOf(place))
            for (const auto& at : pose.attachmentStates) {
                const auto i = static_cast<usize>(at.attachmentIndex);
                if (i >= attachments.size() || static_cast<i32>(attachments[i].id) != id)
                    continue;
                const Vector3f p = transform_point({0.0f, 0.0f, 0.0f}, at.transform);
                ModelBounds round;
                round.min = {p.x - reach, p.y - reach, p.z - reach};
                round.max = {p.x + reach, p.y + reach, p.z + reach};
                round.valid = true;
                box.Add(round, hero.ScaledWorldTransform());
            }
    }

    // ---- The catalogue ----

    /// A tab of another build of the game has other items.
    void FollowInstall() {
        io::IContentProvider* provider = service_.Scene().ActiveContentProvider();
        if (!catalog_ || provider == catalogOf_.provider)
            return;
        const io::InstallRef now(provider);
        if (now.Same(catalogOf_))
            catalogOf_ = now;
        else
            OnProfileApplying();
    }

    void StartRead() {
        io::IContentProvider* provider = service_.Scene().ActiveContentProvider();
        asked_ = true;
        if (!provider)
            return;
        reading_ = true;
        const auto made = std::make_shared<std::shared_ptr<const Catalog>>();
        const io::TaskId task = tasks_.Run(
            std::string(kReadTitle),
            [provider, made](io::ProgressMonitor& m) {
                *made = Catalog::Read(*provider, &m);
                // Ok either way: the panel says what there is.
                return io::TaskResult::Ok();
            },
            [this, provider, made, install = install_](const io::TaskOutcome&) {
                reading_ = false;
                if (install == install_ && !catalog_)
                    Take(provider, *made);
            },
            /*cancellable=*/false, /*modal=*/false);
        // A document from the Storage Explorer is that provider's only owner.
        if (const Document* doc = documents_.Active(); doc && doc->provider.get() == provider)
            tasks_.Hold(task, doc->provider);
    }

    void Take(io::IContentProvider* provider, std::shared_ptr<const Catalog> catalog) {
        icons_.reset();
        enchants_.clear();
        presets_.reset();
        weapons_ = {};
        body_ = {};
        catalog_ = std::move(catalog);
        catalogOf_ = io::InstallRef(provider);
        if (!catalog_ || !provider)
            return;
        if (auto read = provider->ViewStorage(ProductId::Wow).readId)
            icons_ = MakeWowIconReader(catalog_, std::move(read), kIconEdge);
    }

    struct LooksKey {
        std::shared_ptr<const Catalog> catalog;
        Catalog::Query query;
        bool operator==(const LooksKey&) const = default;
    };
    struct VersionsKey {
        std::shared_ptr<const Catalog> catalog;
        u32 wearer = 0;
        i32 slot = -1;
        u32 classId = 0;
        bool everyClass = false;
        bool operator==(const VersionsKey&) const = default;
    };
    struct SetsKey {
        std::shared_ptr<const Catalog> catalog;
        u32 classId = 0;
        i32 expansion = -1;
        bool small = false;
        std::string search;
        bool operator==(const SetsKey&) const = default;
    };
    struct BodyRows {
        u32 id = 0;
        u32 body = 0;
        u32 classId = 0;
        std::vector<u32> choices;
        std::vector<BodyOption> options;
    };

    renderer::RenderService& service_;
    io::LoadTaskRunner& tasks_;
    DocumentManager& documents_;
    PlaybackController& playback_;
    DocumentLoader& loader_;

    mutable std::weak_ptr<const io::M2ModelAdapter> nobody_; ///< The one last found to be no character.
    /// Whose the last frame was, to tell another tab by; never read through.
    const void* shown_ = nullptr;
    /// The creature's model a druid of ours has, whose spawns it dresses.
    std::optional<ContentRef> animal_;

    /// Whether the install was asked, whether a task reads it, and which one
    /// this is by count: what is read of the one before is dropped.
    bool asked_ = false;
    bool reading_ = false;
    i32 install_ = 0;
    std::shared_ptr<const Catalog> catalog_;
    io::InstallRef catalogOf_; ///< What it was read from.
    std::unique_ptr<IconReader> icons_;

    std::vector<Cell> looks_, versions_, enchants_;
    std::vector<u32> shapes_; ///< By @ref looks_: the catalogue's number of its shape.
    LooksKey looksKey_;
    VersionsKey versionsKey_;
    std::vector<SetEntry> sets_;
    SetsKey setsKey_;
    mutable std::array<std::vector<u8>, 2> weapons_;
    mutable BodyRows body_;
    std::optional<std::vector<Cell>> presets_;
    u32 presetsOf_ = 0;
    fs::file_time_type presetsWritten_{};
};

} // namespace

std::unique_ptr<WowWardrobe> MakeWowWardrobe(renderer::RenderService& service, io::LoadTaskRunner& tasks,
                                             DocumentManager& documents, PlaybackController& playback,
                                             DocumentLoader& loader) {
    return std::make_unique<WowWardrobeImpl>(service, tasks, documents, playback, loader);
}

} // namespace whiteout::flakes
