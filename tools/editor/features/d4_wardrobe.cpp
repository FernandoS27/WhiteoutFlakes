#include "features/d4_wardrobe.h"

#include "documents/d4_wardrobe_state.h"
#include "documents/document_loader.h"
#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "features/d4_icons.h"
#include "features/d4_outfit_presets.h"
#include "features/d4_wardrobe_lists.h"
#include "features/icon_reader.h"
#include "features/pose_bounds.h"
#include "features/wardrobe_text.h"
#include "io/d4/d4_animation.h"
#include "io/d4/d4_asset_cache.h"
#include "io/d4/d4_model_adapter.h"
#include "io/d4/d4_paths.h"
#include "io/d4/d4_player.h"
#include "io/load_task.h"
#include "localization.h"
#include "renderer/model/d4_restyle.h"
#include "renderer/model/model_instance.h"
#include "renderer/model/model_loader.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"
#include "settings_ini.h"
#include "whiteout/flakes/content_provider.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <whiteout/sno/core_toc.h>
#include <whiteout/sno/d4/actor.h>
#include <whiteout/sno/d4/game.h>
#include <whiteout/sno/d4/player.h>
#include <whiteout/sno/sno_types.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <map>
#include <optional>
#include <random>
#include <tuple>
#include <utility>

namespace whiteout::flakes {

namespace {

namespace d4 = ::whiteout::sno::d4;
namespace fs = std::filesystem;
using Catalog = D4WardrobeCatalog;
using io::D4Arm;
using io::D4PlayerDesc;

/// How long an outfit waits for its textures before it is shown without them.
constexpr std::chrono::milliseconds kLongestWait{2500};
constexpr usize kMostSteps = 100;
/// What a cell shows at the largest interface scale.
constexpr i32 kIconEdge = 192;
constexpr std::string_view kReadTitle = "Reading the wardrobe";

constexpr std::array<const char*, D4Wardrobe::kOrigins> kOriginKeys = {
    "d4_wardrobe.origin.found",     "d4_wardrobe.origin.shop",      "d4_wardrobe.origin.season",
    "d4_wardrobe.origin.reliquary", "d4_wardrobe.origin.expansion", "d4_wardrobe.origin.achievement"};

constexpr Wardrobe::Traits kTraits{
    .tip = "d4_wardrobe.title.tip",
    .tabs = {"wardrobe.tab.armour", "wardrobe.tab.weapons", "d4_wardrobe.tab.back"},
    .kinds = kOriginKeys,
    .kindsKey = "d4_wardrobe.sources",
    .kindsTip = "d4_wardrobe.sources.tip",
    .bundles = "d4_wardrobe.plain",
    .bundlesTip = "d4_wardrobe.plain.tip",
    .bundleWord = "tier:",
    .bundleByName = false,
    .undressTip = "d4_wardrobe.undress.tip",
    .saveTip = "d4_wardrobe.outfits.save.tip",
    .colour = "d4_wardrobe.pigment",
    .colourAllTip = "d4_wardrobe.pigment.all.tip",
    .weaponUncoloured = "d4_wardrobe.pigment.weapon",
    .classTip = "d4_wardrobe.class.tip",
    .arms = true,
    .hideHelm = true,
    .noneIcon = 2107336544,
    .firstSlot = D4Wardrobe::kChest,
};

const char* SlotKey(i32 slot) {
    switch (slot) {
    case D4Wardrobe::kHelm:
        return "wardrobe.helm";
    case D4Wardrobe::kChest:
        return "wardrobe.chest";
    case D4Wardrobe::kGloves:
        return "wardrobe.gloves";
    case D4Wardrobe::kLegs:
        return "wardrobe.legs";
    case D4Wardrobe::kBoots:
        return "wardrobe.boots";
    case D4Wardrobe::kMainHand:
        return "wardrobe.main_hand";
    case D4Wardrobe::kOffHand:
        return "wardrobe.off_hand";
    case D4Wardrobe::kBludgeoning:
        return "d4_wardrobe.bludgeoning";
    case D4Wardrobe::kSlashing:
        return "d4_wardrobe.slashing";
    case D4Wardrobe::kRanged:
        return "d4_wardrobe.ranged";
    case D4Wardrobe::kDualMain:
        return "d4_wardrobe.dual_main";
    case D4Wardrobe::kDualOff:
        return "d4_wardrobe.dual_off";
    case D4Wardrobe::kBack:
        return "d4_wardrobe.back";
    case D4Wardrobe::kBarding:
        return "d4_wardrobe.barding";
    default:
        return "d4_wardrobe.trophy";
    }
}

/// Each of @p from's geosets in @p to: the same sub-object of the same
/// appearance, or -1.
std::vector<i32> GeosetsIn(const io::D4ModelAdapter& from, const io::D4ModelAdapter& to) {
    const auto keyOf = [](const io::D4ModelAdapter& m, const io::D4ModelAdapter::Geoset& g) {
        return std::tuple(m.PartIds()[g.part], g.chunk, g.subObject);
    };
    std::map<std::tuple<i32, u32, u32>, i32> at;
    for (usize g = 0; g < to.Geosets().size(); ++g)
        at.emplace(keyOf(to, to.Geosets()[g]), static_cast<i32>(g));
    std::vector<i32> out;
    for (const io::D4ModelAdapter::Geoset& g : from.Geosets()) {
        const auto it = at.find(keyOf(from, g));
        out.push_back(it == at.end() ? -1 : it->second);
    }
    return out;
}

OutfitFile Outfits() {
    return D4Outfits(SettingsIniPath().parent_path() / "d4_outfits.ini");
}

std::string NameOf(const d4::Game& game, i32 snoId) {
    const sno::TocEntry* e = snoId >= 0 ? game.find(snoId) : nullptr;
    return e ? e->name : std::string{};
}

class D4WardrobeImpl final : public D4Wardrobe {
public:
    D4WardrobeImpl(renderer::RenderService& service, io::LoadTaskRunner& tasks, DocumentManager& documents,
                   PlaybackController& playback, DocumentLoader& loader)
        : service_(service), tasks_(tasks), documents_(documents), playback_(playback), loader_(loader) {}

    const Traits& Has() const override {
        return kTraits;
    }

    // ---- The frame ----

    void Update() override {
        if (!documents_.Active())
            return;
        const D4WardrobeState& worn = *documents_.ActiveState().d4Wardrobe;
        if (worn.next && (service_.Loader().D4RestyleReady(*worn.next) ||
                          std::chrono::steady_clock::now() - worn.nextSince > kLongestWait))
            Settle();
    }

    void Settle() override {
        if (!documents_.Active())
            return;
        DocumentState& state = documents_.ActiveState();
        D4WardrobeState& worn = *state.d4Wardrobe;
        const std::unique_ptr<renderer::model::D4Restyle> next = std::move(worn.next);
        worn.nextActor = -1;
        if (!next)
            return;
        const auto old = service_.Loader().D4AdapterOf(state.focusActor);
        const bool standing = !worn.stand.empty() && Playing(state) == worn.stand;
        renderer::model::Actor* hero = service_.Loader().ApplyD4Restyle(state.focusActor, *next);
        if (!hero || !old) {
            loader_.ReloadActiveModel();
        } else if (next->adapter) {
            playback_.OnModelRestyled(hero, GeosetsIn(*old, *next->adapter));
            if (old->PlayerClass() != next->adapter->PlayerClass())
                playback_.FrameFocusActor(true);
        }
        if (standing)
            PlayStand(state);
    }

    // ---- Who ----

    Kind Who() const override {
        const auto f = Current();
        return !f                         ? Kind::None
               : !io::IsD4Dressed(*f->actor) ? (f->actor->npc ? Kind::Npc : Kind::None)
               : f->actor->playerClass < 0   ? Kind::Mount
                                             : Kind::Player;
    }

    i32 Class() const override {
        const auto f = Current();
        return f ? f->actor->playerClass : -1;
    }

    bool Female() const override {
        const auto f = Current();
        return f && f->actor->gender == 1;
    }

    std::vector<ClassRow> Classes() override {
        std::vector<ClassRow> out;
        if (!Current() || !catalog_)
            return out;
        const bool female = Female();
        for (usize c = 0; c < catalog_->Classes().size(); ++c)
            if (const Catalog::Class& cls = catalog_->Classes()[c]; cls.snoId >= 0)
                out.push_back({static_cast<i32>(c), female ? cls.nameFemale : cls.name, cls.file, cls.crest});
        std::sort(out.begin(), out.end(), [](const ClassRow& a, const ClassRow& b) { return a.name < b.name; });
        return out;
    }

    void Become(i32 playerClass, bool female) override {
        const auto f = Current();
        const d4::PlayerClass* pc = f && f->actor->playerClass >= 0 ? ClassAt(*f->game, playerClass) : nullptr;
        const i32 id = pc ? (female ? pc->actorFemale : pc->actorMale) : -1;
        if (id < 0 || id == f->actorId)
            return;
        const auto actor = f->game->actor(id);
        if (!actor)
            return;
        if (f->actor->playerClass == playerClass) {
            D4PlayerDesc d = f->desc;
            if (d.skin >= static_cast<i32>(actor->skinColors.size()))
                d.skin = -1;
            Apply(*f, d, id);
            return;
        }
        const D4Wearer who{*f->game, *actor, nullptr};
        const auto look = std::find_if(pc->iconicLooks.begin(), pc->iconicLooks.end(),
                                       [&](const d4::IconicLook& l) { return l.female == female; });
        Apply(*f, look != pc->iconicLooks.end() ? D4IconicOutfit(who, *look, io::D4Form::Human)
                                                : D4PlayerDesc::Bare(*f->game, *actor),
              id);
    }

    // ---- What the install offers ----

    Catalogue Read() override {
        if (!Current())
            return {};
        const auto game = service_.Loader().D4Cache().SharedGame();
        const std::string& language = i18n::Localizer::instance().current();
        if (game && !reading_ && (game != readGame_ || language != readLanguage_))
            StartRead(game, language);
        // The last language's stays up while the next one's is read.
        if (catalog_ && game == catalogGame_)
            return {Stage::Ready, 1.0f};
        if (!reading_)
            return {};
        // One task at a time: the snapshot may be of what this waits behind.
        const io::ProgressSnapshot snap = tasks_.Poll();
        return {Stage::Reading, snap.title == kReadTitle && !snap.indeterminate ? snap.fraction : -1.0f};
    }

    bool ReadNow() override {
        if (!Current())
            return false;
        const auto game = service_.Loader().D4Cache().SharedGame();
        const std::string& language = i18n::Localizer::instance().current();
        if (game && (!catalog_ || game != catalogGame_ || language != readLanguage_)) {
            const Catalog::Source source = SourceOf(game, language);
            readGame_ = game;
            readLanguage_ = language;
            Take(game, source, Catalog::Read(source));
        }
        return catalog_ != nullptr;
    }

    bool Matches(const Cell& cell, std::string_view search) const override {
        Catalog::Item item;
        item.name = cell.name;
        item.file = cell.file;
        return Catalog::Matches(item, cell.set, search);
    }

    // ---- Slots ----

    std::vector<Slot> Slots() const override {
        std::vector<Slot> out;
        const auto f = Current();
        if (!f)
            return out;
        const D4Wearer who = Wearer(*f);
        const D4Arm inHand = f->desc.InHand(*f->actor);
        for (const i32 id : D4SlotsOf(*f->actor)) {
            Slot s;
            s.id = id;
            s.key = SlotKey(id);
            s.word = D4SlotWord(id);
            s.glyph = D4SlotGlyph(id);
            const auto body = io::D4SlotOfBodySlot(id);
            s.dyed = body.has_value();
            s.weapon = !body && id != kBack && id != kTrophy;
            s.inSets = id != kBack;
            s.tab = s.weapon ? 1 : id == kBack ? 2 : 0;
            s.drawn = s.weapon && SetHeld(id) == SetHeld(io::D4BodySlot(inHand));
            if (const i32 item = D4ItemAt(f->desc, id); item >= 0) {
                s.worn = D4ItemCell(who, item);
                s.look = LookOf(who, id, item);
                if (const auto set = SetIndexOf(who, id, item))
                    s.worn.set = who.catalog->Sets(who.actor.playerClass)[*set].name;
            }
            if (body)
                if (const i32 dye = f->desc.slots[static_cast<usize>(*body)].dye; dye >= 0)
                    s.dye = D4DyeCell(who, dye);
            out.push_back(std::move(s));
        }
        return out;
    }

    const std::vector<Cell>& Looks(i32 slot, std::string_view search, u32 origins) override {
        const auto f = Current();
        if (!f || !catalog_)
            return kNone;
        LooksKey key{catalog_, f->actorId, slot, std::string(search), origins};
        if (!(key == looksKey_)) {
            looks_ = D4LookCells(Wearer(*f), slot, search, origins);
            looksKey_ = std::move(key);
        }
        return looks_;
    }

    const std::vector<Cell>& Colours(i32) override {
        const auto f = Current();
        if (!f || !catalog_ || f->actor->npc)
            return kNone;
        Rekey(*f);
        if (!pigments_) {
            pigments_.emplace();
            for (const Catalog::Pigment& p : catalog_->Pigments())
                pigments_->push_back(D4DyeCell(Wearer(*f), p.snoId));
        }
        return *pigments_;
    }

    void SetItem(i32 slot, i32 id) override {
        Change([&](const Focus& f, D4PlayerDesc& d) { D4PutOn(Wearer(f), d, slot, id); });
    }

    void SetDye(i32 slot, i32 id) override {
        if (const auto body = io::D4SlotOfBodySlot(slot))
            Change([&](const Focus&, D4PlayerDesc& d) { d.slots[static_cast<usize>(*body)].dye = id; });
    }

    void DyeAll(i32 id) override {
        Change([&](const Focus&, D4PlayerDesc& d) {
            for (D4PlayerDesc::Slot& s : d.slots)
                if (s.item >= 0)
                    s.dye = id;
        });
    }

    void Draw(i32 slot) override {
        Change([&](const Focus&, D4PlayerDesc& d) {
            for (usize a = 0; a < io::kD4Arms; ++a)
                if (io::D4BodySlot(static_cast<D4Arm>(a)) == SetHeld(slot))
                    d.drawn = static_cast<D4Arm>(a);
            d.sheathed = false;
        });
    }

    std::optional<SetRow> SetOf(i32 slot) const override {
        const auto f = Current();
        if (!f)
            return std::nullopt;
        const D4Wearer who = Wearer(*f);
        const auto index = SetIndexOf(who, slot, D4ItemAt(f->desc, slot));
        if (!index)
            return std::nullopt;
        const Catalog::Set& set = catalog_->Sets(f->actor->playerClass)[*index];
        SetRow row{set.name, 0, 0};
        for (usize a = 0; a < d4slot::kArmour.size(); ++a) {
            if (set.items[a] < 0)
                continue;
            ++row.count;
            row.worn += LookOf(who, d4slot::kArmour[a], D4ItemAt(f->desc, d4slot::kArmour[a])) == set.items[a];
        }
        return row;
    }

    void WearSet(i32 slot) override {
        Change([&](const Focus& f, D4PlayerDesc& d) {
            const auto index = SetIndexOf(Wearer(f), slot, D4ItemAt(f.desc, slot));
            if (!index)
                return;
            const Catalog::Set& set = catalog_->Sets(f.actor->playerClass)[*index];
            for (usize a = 0; a < d4slot::kArmour.size(); ++a)
                if (set.items[a] >= 0)
                    *D4ItemAt(d, d4slot::kArmour[a]) = set.items[a];
        });
    }

    bool Sheathed() const override {
        const auto f = Current();
        return f && f->desc.sheathed;
    }

    void SetSheathed(bool sheathed) override {
        Change([&](const Focus&, D4PlayerDesc& d) { d.sheathed = sheathed; });
    }

    bool HideHelm() const override {
        const auto f = Current();
        return f && f->desc.hideHelm;
    }

    void SetHideHelm(bool hide) override {
        Change([&](const Focus&, D4PlayerDesc& d) { d.hideHelm = hide; });
    }

    // ---- The body ----

    const std::vector<Cell>& Choices(Body body) override {
        const auto f = Current();
        if (!f || f->actor->playerClass < 0 || (!catalog_ && body != Body::Skin))
            return kNone;
        Rekey(*f);
        auto& cells = choices_[static_cast<usize>(body)];
        if (!cells)
            cells = D4BodyCells(Wearer(*f), body);
        return *cells;
    }

    i32 Chosen(Body body) const override {
        const auto f = Current();
        return f ? D4BodyAt(const_cast<D4PlayerDesc&>(f->desc), body) : -1;
    }

    void SetBody(Body body, i32 id) override {
        if (id >= 0 || Optional(body))
            Change([&](const Focus&, D4PlayerDesc& d) { D4BodyAt(d, body) = id; });
    }

    bool DrawsColours() const override {
        return service_.Settings().D4Module() || service_.Settings().D4RouteB();
    }

    i32 Form() const override {
        const auto f = Current();
        return f && io::IsD4Druid(*f->actor) ? static_cast<i32>(f->desc.form) : -1;
    }

    void SetForm(i32 form) override {
        if (form >= 0 && static_cast<usize>(form) < io::kD4Forms && Form() >= 0)
            Change([&](const Focus&, D4PlayerDesc& d) { d.form = static_cast<io::D4Form>(form); });
    }

    // ---- Whole characters ----

    const std::vector<Cell>& Iconic() override {
        const auto f = Current();
        const d4::PlayerClass* pc = f ? ClassAt(*f->game, f->actor->playerClass) : nullptr;
        if (!pc)
            return kNone;
        Rekey(*f);
        if (!iconic_) {
            iconic_.emplace();
            const D4Wearer who = Wearer(*f);
            for (usize l = 0; l < pc->iconicLooks.size(); ++l) {
                const d4::IconicLook& look = pc->iconicLooks[l];
                if (look.female != who.Female())
                    continue;
                iconic_->push_back(D4IconicCell(who, look));
                iconic_->back().id = static_cast<i32>(l);
            }
        }
        return *iconic_;
    }

    void WearIconic(i32 look) override {
        const auto f = Current();
        const d4::PlayerClass* pc = f ? ClassAt(*f->game, f->actor->playerClass) : nullptr;
        if (pc && look >= 0 && static_cast<usize>(look) < pc->iconicLooks.size())
            Apply(*f, D4IconicOutfit(Wearer(*f), pc->iconicLooks[static_cast<usize>(look)], f->desc.form));
    }

    void Randomize() override {
        const auto f = Current();
        if (f && catalog_ && f->actor->playerClass >= 0)
            Apply(*f, D4RandomOutfit(Wearer(*f), rng_, f->desc.form));
    }

    // The class's plain outfits (`arItemTiers`) go by number: the game keeps
    // their names as hashes. A mount has none.
    std::vector<std::string> Bundles() override {
        const auto f = Current();
        const d4::PlayerClass* pc = f ? ClassAt(*f->game, f->actor->playerClass) : nullptr;
        std::vector<std::string> out;
        for (usize t = 0; pc && t < pc->tiers.size(); ++t)
            out.push_back(i18n::Formatted("d4_wardrobe.plain.entry", static_cast<int>(t + 1)));
        return out;
    }

    void WearBundle(usize tier) override {
        const auto f = Current();
        const d4::PlayerClass* pc = f ? ClassAt(*f->game, f->actor->playerClass) : nullptr;
        if (!pc || tier >= pc->tiers.size())
            return;
        // The clothes alone: the body is the user's.
        const D4PlayerDesc plain = D4PlayerDesc::Tier(*f->game, *f->actor, pc->tiers[tier]);
        D4PlayerDesc d = f->desc;
        d.slots = plain.slots;
        d.arms = plain.arms;
        d.drawn = plain.drawn;
        Apply(*f, d);
    }

    void Undress() override {
        Change([](const Focus&, D4PlayerDesc& d) {
            d.slots = {};
            d.arms.fill(-1);
            d.drawn = D4Arm::MainHand;
        });
    }

    const std::vector<Cell>& Presets() override {
        const auto f = Current();
        if (!f || !io::IsD4Dressed(*f->actor))
            return kNone;
        Rekey(*f);
        const fs::file_time_type written = Outfits().Written();
        if (!presets_ || written != presetsWritten_) {
            presetsWritten_ = written;
            presets_.emplace();
            for (const OutfitPreset& p : Outfits().List()) {
                if (!ForActor(*f, p))
                    continue;
                const D4PlayerDesc d = D4PlayerDesc::Parse(*f->game, *f->actor, p.words);
                Cell c = D4ItemCell(Wearer(*f), D4ItemAt(d, f->actor->playerClass < 0 ? kBarding : kChest));
                c.id = static_cast<i32>(presets_->size());
                c.name = p.name;
                presets_->push_back(std::move(c));
            }
        }
        return *presets_;
    }

    bool SavePreset(std::string_view name) override {
        const auto f = Current();
        if (!f || !io::IsD4Dressed(*f->actor))
            return false;
        presets_.reset();
        return Outfits().Write({std::string(name), ClassFile(*f), f->actor->gender == 1,
                                f->desc.Words(*f->game, *f->actor)});
    }

    bool LoadPreset(std::string_view name) override {
        const auto f = Current();
        const auto preset = f ? Outfits().Read(name) : std::nullopt;
        if (!preset || !ForActor(*f, *preset))
            return false;
        // One that says its class says its gender.
        const d4::PlayerClass* pc =
            preset->playerClass.empty() ? nullptr : ClassAt(*f->game, f->actor->playerClass);
        const i32 id = pc ? (preset->female ? pc->actorFemale : pc->actorMale) : f->actorId;
        const auto actor = f->game->actor(id);
        if (!actor)
            return false;
        std::vector<std::string> issues;
        D4PlayerDesc d = D4PlayerDesc::Parse(*f->game, *actor, preset->words, &issues);
        for (const std::string& issue : issues)
            std::fprintf(stderr, "[d4] outfit '%s': %s\n", preset->name.c_str(), issue.c_str());
        if (d.form == io::D4Form::Human)
            d.form = f->desc.form;
        Apply(*f, d, id);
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
        return Current() && !documents_.ActiveState().d4Wardrobe->undo.empty();
    }
    bool CanRedo() const override {
        return Current() && !documents_.ActiveState().d4Wardrobe->redo.empty();
    }
    void Undo() override {
        D4WardrobeState& worn = *documents_.ActiveState().d4Wardrobe;
        Step(worn.undo, worn.redo);
    }
    void Redo() override {
        D4WardrobeState& worn = *documents_.ActiveState().d4Wardrobe;
        Step(worn.redo, worn.undo);
    }

    // ---- An NPC ----

    usize NpcLookCount() const override {
        const auto f = Current();
        return f && f->actor->npc ? f->actor->npc->looks.size() : 0;
    }

    i32 NpcLook() const override {
        const auto f = Current();
        return f ? f->desc.npcLook : 0;
    }

    void SetNpcLook(i32 look) override {
        Change([&](const Focus&, D4PlayerDesc& d) { d.npcLook = look; });
    }

    // ---- What is shown ----

    std::vector<std::string> Missing() const override {
        const auto adapter = Drawn();
        return adapter ? adapter->MissingComponents() : std::vector<std::string>{};
    }

    void Stand() override {
        DocumentState& state = documents_.ActiveState();
        const auto adapter = Drawn();
        const auto f = Current();
        if (!adapter || !adapter->Animation() || !f || !io::IsD4Dressed(*f->actor))
            return;
        const i32 now = playback_.ActiveSequence();
        if (now == adapter->Animation()->Rest() || (!state.d4Wardrobe->stand.empty() &&
                                                    Playing(state) == state.d4Wardrobe->stand))
            PlayStand(state);
    }

    bool Bounds(i32 slot, Vector3f& lo, Vector3f& hi) const override {
        const DocumentState& state = documents_.ActiveState();
        const auto adapter = Drawn();
        const renderer::model::Actor* hero = service_.Scene().Actors().Find(state.focusActor);
        const auto body = io::D4SlotOfBodySlot(slot);
        if (!adapter || !hero || (slot != -1 && !body))
            return false;
        // In the actor's own space, so its transform goes on once, below.
        const std::vector<Matrix44f> pose =
            hero->animation.Evaluate(Matrix44f::identity(), {}, 0).boneWorldMatrices;
        ModelBounds box = adapter->BoundsAt(body ? static_cast<i32>(*body) : -1, pose);
        // No helm leaves the head to look at.
        if (!box.valid && slot == kHelm)
            box = adapter->BoundsAt(-1, pose);
        if (!box.valid)
            return false;
        WorldBox at;
        at.Add(box, hero->ScaledWorldTransform());
        lo = at.lo;
        hi = at.hi;
        return true;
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
        return f ? f->desc.Words(*f->game, *f->actor) : std::string{};
    }

    void SetWords(std::string_view words, std::vector<std::string>& issues) override {
        const auto f = Current();
        if (!f) {
            issues.push_back("the open model is no Diablo IV player, mount or NPC");
            return;
        }
        const D4PlayerDesc d = D4PlayerDesc::Parse(*f->game, *f->actor, words, &issues, &f->desc);
        if (!(d == f->desc))
            Apply(*f, d);
    }

    std::shared_ptr<const D4PlayerDesc> ParseOutfit(std::string_view path, std::string_view outfit,
                                                    std::vector<std::string>& issues) override {
        // Another game's model: asking for the game would open the whole install.
        if (!io::D4IsCascPath(path)) {
            issues.push_back("'" + std::string(path) + "' is no actor of a Diablo IV install");
            return nullptr;
        }
        const d4::Game* game = service_.Loader().D4Cache().Game();
        if (!game) {
            issues.push_back("no Diablo IV install is open");
            return nullptr;
        }
        // `base:meta\Actor\barbarianM.acr`: the actor is its stem.
        std::string name(path.substr(path.find_last_of("\\/:") + 1));
        name = name.substr(0, name.rfind('.'));
        const sno::TocEntry* e = game->find(sno::SnoGroup::Actor, name);
        const auto actor = e ? game->actor(e->snoId) : std::nullopt;
        if (!actor) {
            issues.push_back("no Diablo IV actor is named '" + name + "'");
            return nullptr;
        }
        return std::make_shared<const D4PlayerDesc>(D4PlayerDesc::Parse(*game, *actor, outfit, &issues));
    }

private:
    static inline const std::vector<Cell> kNone;

    struct Focus {
        const d4::Game* game = nullptr;
        const d4::Actor* actor = nullptr;
        i32 actorId = -1;
        D4PlayerDesc desc;
    };

    std::shared_ptr<io::D4ModelAdapter> Drawn() const {
        return documents_.Active() ? service_.Loader().D4AdapterOf(documents_.ActiveState().focusActor) : nullptr;
    }

    // The tab's player, mount or NPC and what it wears, those on their way
    // before those on screen. The actor is read once: the ribbon asks every
    // frame.
    std::optional<Focus> Current() const {
        const auto adapter = Drawn();
        if (!adapter || !adapter->Outfit() || adapter->ActorId() < 0)
            return std::nullopt;
        const D4WardrobeState& worn = *documents_.ActiveState().d4Wardrobe;
        const i32 id = worn.nextActor >= 0 ? worn.nextActor : adapter->ActorId();
        if (id != actorId_ || adapter->SharedGame() != actorGame_) {
            if (adapter->SharedGame() != actorGame_)
                classes_.reset();
            actorId_ = id;
            actorGame_ = adapter->SharedGame();
            actor_ = actorGame_->actor(actorId_);
        }
        if (!actor_)
            return std::nullopt;
        return Focus{actorGame_.get(), &*actor_, id, worn.outfit ? *worn.outfit : *adapter->Outfit()};
    }

    D4Wearer Wearer(const Focus& f) const {
        return {*f.game, *f.actor, catalog_.get()};
    }

    // The class of number @p playerClass; null when the install has none.
    const d4::PlayerClass* ClassAt(const d4::Game& game, i32 playerClass) const {
        if (!classes_) {
            classes_.emplace();
            for (const sno::TocEntry& e : game.toc().entriesForGroup(sno::SnoGroup::PlayerClass)) {
                auto pc = game.playerClass(e.snoId);
                const auto actor = pc ? game.actor(pc->actorMale) : std::nullopt;
                if (actor && actor->playerClass >= 0 && actor->playerClass < 8)
                    (*classes_)[static_cast<usize>(actor->playerClass)] = std::move(pc);
            }
        }
        if (playerClass < 0 || playerClass >= 8)
            return nullptr;
        const auto& pc = (*classes_)[static_cast<usize>(playerClass)];
        return pc ? &*pc : nullptr;
    }

    // What a preset calls the class of @p f: its PlayerClass's name.
    std::string ClassFile(const Focus& f) const {
        if (f.actor->playerClass < 0)
            return std::string(kD4MountOutfit);
        const d4::PlayerClass* pc = ClassAt(*f.game, f.actor->playerClass);
        return pc ? NameOf(*f.game, pc->snoId) : std::string{};
    }

    // Whether @p p is for the class of @p f. One saved before presets said
    // so is for each class that may wear every item of it.
    bool ForActor(const Focus& f, const OutfitPreset& p) const {
        if (!p.playerClass.empty())
            return p.playerClass == ClassFile(f);
        if (f.actor->playerClass < 0 || f.actor->playerClass >= 8)
            return false;
        const D4PlayerDesc d = D4PlayerDesc::Parse(*f.game, *f.actor, p.words);
        const auto fits = [&](i32 id) {
            const auto item = id >= 0 ? f.game->item(id) : std::nullopt;
            return !item || item->usableByClass[static_cast<usize>(f.actor->playerClass)];
        };
        return std::all_of(d.slots.begin(), d.slots.end(), [&](const auto& s) { return fits(s.item); }) &&
               std::all_of(d.arms.begin(), d.arms.end(), fits);
    }

    // The lists made for one actor by one catalogue.
    void Rekey(const Focus& f) {
        if (listsCatalog_ == catalog_ && listsActor_ == f.actorId && listsGame_ == f.game)
            return;
        listsCatalog_ = catalog_;
        listsActor_ = f.actorId;
        listsGame_ = f.game;
        choices_ = {};
        pigments_.reset();
        iconic_.reset();
        presets_.reset();
    }

    // The body slot that names the set of weapons @p slot is of.
    static i32 SetHeld(i32 slot) {
        return slot == kOffHand ? kMainHand : slot == kDualOff ? kDualMain : slot;
    }

    // The look that stands for @p item in @p slot, by its item; -1 for none.
    static i32 LookOf(const D4Wearer& who, i32 slot, i32 item) {
        if (!who.catalog || item < 0)
            return -1;
        const std::vector<Catalog::Look> looks = D4LooksAt(who, slot);
        const i32 at = who.catalog->LookOf(looks, slot, item);
        return at < 0 ? -1 : who.catalog->Items()[looks[static_cast<usize>(at)].item].snoId;
    }

    static std::optional<usize> SetIndexOf(const D4Wearer& who, i32 slot, i32 item) {
        if (!who.catalog || who.actor.playerClass < 0 || item < 0)
            return std::nullopt;
        const std::vector<Catalog::Look> looks = D4LooksAt(who, slot);
        const i32 at = who.catalog->LookOf(looks, slot, item);
        const i32 set = at < 0 ? -1 : looks[static_cast<usize>(at)].set;
        return set < 0 ? std::nullopt : std::optional(static_cast<usize>(set));
    }

    // ---- The outfit ----

    template <class Fn> void Change(Fn&& fn) {
        const auto f = Current();
        if (!f)
            return;
        D4PlayerDesc d = f->desc;
        fn(*f, d);
        if (!(d == f->desc))
            Apply(*f, d);
    }

    // The tab wears @p desc from now on, on @p actor (-1: the one it has); the
    // model in it comes when it is read and its textures are there (Update).
    void Apply(const Focus& f, const D4PlayerDesc& desc, i32 actor = -1) {
        D4WardrobeState& worn = *documents_.ActiveState().d4Wardrobe;
        worn.undo.push_back({f.actorId, std::make_shared<const D4PlayerDesc>(f.desc)});
        if (worn.undo.size() > kMostSteps)
            worn.undo.erase(worn.undo.begin());
        worn.redo.clear();
        Put(f, std::make_shared<const D4PlayerDesc>(desc), actor < 0 ? f.actorId : actor);
    }

    void Step(std::vector<D4WardrobeState::Worn>& from, std::vector<D4WardrobeState::Worn>& to) {
        const auto f = Current();
        if (!f || from.empty())
            return;
        const D4WardrobeState::Worn step = std::move(from.back());
        from.pop_back();
        to.push_back({f->actorId, std::make_shared<const D4PlayerDesc>(f->desc)});
        Put(*f, step.outfit, step.actor);
    }

    void Put(const Focus& f, std::shared_ptr<const D4PlayerDesc> outfit, i32 actor) {
        Document& doc = *documents_.Active();
        D4WardrobeState& worn = *doc.state.d4Wardrobe;
        // The tab is that actor's now: a reload opens it.
        if (actor != f.actorId)
            Rename(doc, NameOf(*f.game, actor));
        worn.outfit = std::move(outfit);
        worn.next =
            service_.Loader().PrepareD4Restyle(doc.state.focusActor, *worn.outfit, std::move(worn.next), actor);
        worn.nextActor = worn.next ? actor : -1;
        worn.nextSince = std::chrono::steady_clock::now();
        if (!worn.next)
            loader_.ReloadActiveModel();
    }

    static void Rename(Document& doc, const std::string& actor) {
        const std::string was = io::PathToUtf8(doc.state.modelPath);
        const usize stem = was.find_last_of("\\/:") + 1;
        const usize dot = was.rfind('.');
        fs::path path = io::FsPathFromUtf8(was.substr(0, stem) + actor +
                                         (dot == std::string::npos || dot < stem ? ".acr" : was.substr(dot)));
        std::error_code ec;
        // A loose file's neighbour may not have been extracted with it.
        if (fs::exists(doc.state.modelPath, ec) && !fs::exists(path, ec))
            path = io::FsPathFromUtf8("base:meta\\Actor\\" + actor + ".acr");
        doc.state.modelPath = path;
        doc.title = actor;
    }

    // ---- The pose ----

    std::string Playing(const DocumentState& state) const {
        const i32 now = playback_.ActiveSequence();
        return now >= 0 && static_cast<usize>(now) < state.sequenceNames.size()
                   ? state.sequenceNames[static_cast<usize>(now)]
                   : std::string{};
    }

    void PlayStand(DocumentState& state) {
        const auto adapter = Drawn();
        const auto f = Current();
        if (!adapter || !adapter->Animation() || !f)
            return;
        i32 clip = D4StandSequence(Wearer(*f), f->desc, *adapter->Animation());
        if (clip < 0)
            clip = adapter->Animation()->Rest();
        if (clip < 0 || static_cast<usize>(clip) >= state.sequenceNames.size())
            return;
        state.d4Wardrobe->stand = state.sequenceNames[static_cast<usize>(clip)];
        if (clip != playback_.ActiveSequence())
            playback_.SelectSequence(clip);
    }

    // ---- The catalogue ----

    Catalog::Source SourceOf(const std::shared_ptr<const d4::Game>& game, const std::string& language) const {
        Catalog::Source source;
        source.game = game;
        io::IContentProvider* provider = service_.Loader().D4Cache().Provider();
        if (!provider)
            return source;
        const io::IContentProvider::StorageView view = provider->ViewStorage(ProductId::D4);
        source.read = view.read;
        if (const std::string locale(GameLocaleOf(language)); view.readLocale && !locale.empty())
            source.readText = [read = view.readLocale, locale](const std::string& path) { return read(path, locale); };
        return source;
    }

    void StartRead(const std::shared_ptr<const d4::Game>& game, const std::string& language) {
        const Catalog::Source source = SourceOf(game, language);
        readGame_ = game;
        readLanguage_ = language;
        // Another install's looks are not this one's; another language's are.
        if (game != catalogGame_)
            Take(nullptr, source, nullptr);
        if (!source.read)
            return;
        reading_ = true;
        const auto made = std::make_shared<std::shared_ptr<const Catalog>>();
        tasks_.Run(
            std::string(kReadTitle),
            [source, made](io::ProgressMonitor& m) {
                *made = Catalog::Read(source, &m);
                // Ok either way: the panels say it did not read, where the
                // user is looking.
                return io::TaskResult::Ok();
            },
            [this, game, source, made](const io::TaskOutcome&) {
                reading_ = false;
                Take(game, source, *made);
            },
            /*cancellable=*/false, /*modal=*/false);
    }

    void Take(const std::shared_ptr<const d4::Game>& game, const Catalog::Source& source,
              std::shared_ptr<const Catalog> catalog) {
        catalogGame_ = game;
        icons_.reset();
        catalog_ = std::move(catalog);
        if (catalog_ && source.read)
            icons_ = MakeD4IconReader(catalog_, source.read, kIconEdge);
    }

    struct LooksKey {
        std::shared_ptr<const Catalog> catalog;
        i32 actor = -1, slot = -1;
        std::string search;
        u32 origins = 0;
        bool operator==(const LooksKey&) const = default;
    };

    renderer::RenderService& service_;
    io::LoadTaskRunner& tasks_;
    DocumentManager& documents_;
    PlaybackController& playback_;
    DocumentLoader& loader_;
    std::mt19937 rng_{std::random_device{}()};

    mutable i32 actorId_ = -1;
    mutable std::shared_ptr<const d4::Game> actorGame_;
    mutable std::optional<d4::Actor> actor_;
    mutable std::optional<std::array<std::optional<d4::PlayerClass>, 8>> classes_;

    /// The install's and language last asked for, and whether a task reads them.
    std::shared_ptr<const d4::Game> readGame_;
    std::string readLanguage_;
    bool reading_ = false;
    std::shared_ptr<const Catalog> catalog_;
    std::shared_ptr<const d4::Game> catalogGame_;
    std::unique_ptr<IconReader> icons_;

    std::vector<Cell> looks_;
    LooksKey looksKey_;
    std::shared_ptr<const Catalog> listsCatalog_;
    i32 listsActor_ = -1;
    const d4::Game* listsGame_ = nullptr;
    std::array<std::optional<std::vector<Cell>>, kBodies> choices_;
    std::optional<std::vector<Cell>> pigments_, iconic_, presets_;
    fs::file_time_type presetsWritten_{};
};

} // namespace

std::unique_ptr<D4Wardrobe> MakeD4Wardrobe(renderer::RenderService& service, io::LoadTaskRunner& tasks,
                                           DocumentManager& documents, PlaybackController& playback,
                                           DocumentLoader& loader) {
    return std::make_unique<D4WardrobeImpl>(service, tasks, documents, playback, loader);
}

} // namespace whiteout::flakes
