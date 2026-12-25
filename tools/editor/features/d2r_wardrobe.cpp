#include "features/d2r_wardrobe.h"

#include "documents/d2r_wardrobe_state.h"
#include "documents/document_loader.h"
#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "features/d2r_icons.h"
#include "features/d2r_names.h"
#include "features/d2r_outfit.h"
#include "features/d2r_parts.h"
#include "features/icon_reader.h"
#include "features/outfit_presets.h"
#include "features/pose_bounds.h"
#include "features/wardrobe_text.h"
#include "io/d2r/d2r_animation.h"
#include "io/d2r/d2r_model_adapter.h"
#include "io/d2r/d2r_paths.h"
#include "io/d2r/d2r_unit_layout.h"
#include "io/load_task.h"
#include "localization.h"
#include "renderer/model/d2r_restyle.h"
#include "renderer/model/model_instance.h"
#include "renderer/model/model_loader.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"
#include "settings_ini.h"
#include "whiteout/flakes/content_provider.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <whiteout/models/d2r/item_colour.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <map>
#include <optional>
#include <tuple>
#include <utility>

namespace whiteout::flakes {

namespace {

namespace d2r = ::whiteout::models::d2r;
namespace fs = std::filesystem;
using Catalog = D2rWardrobeCatalog;

constexpr usize kMostSteps = 100;
constexpr i32 kIconEdge = 192;
/// A texture that never lands holds an outfit back no longer than this.
constexpr std::chrono::seconds kLongestWait{5};
constexpr std::string_view kReadTitle = "Reading the wardrobe";

constexpr std::array<const char*, Catalog::kKinds> kKindKeys = {"d2r_wardrobe.kind.plain", "d2r_wardrobe.kind.unique",
                                                                "d2r_wardrobe.kind.set"};

constexpr Wardrobe::Traits kTraits{
    .tip = "d2r_wardrobe.title.tip",
    .kinds = kKindKeys,
    .kindsAtFirst = Wardrobe::kAllKinds,
    .kindsKey = "wardrobe.kinds",
    .kindsTip = "wardrobe.kinds.tip",
    .saysKind = true,
    .bundles = "wardrobe.sets",
    .bundlesTip = "wardrobe.sets.tip",
    .bundleWord = "set:",
    .undressTip = "wardrobe.undress.tip",
    .saveTip = "wardrobe.outfits.save.tip",
    .colour = "d2r_wardrobe.colour",
    .colourAllTip = "d2r_wardrobe.colour.all.tip",
    .classTip = "wardrobe.class.tip",
    .genders = false,
    .who = true,
    .firstSlot = static_cast<i32>(D2rPlace::Body),
};

/// By D2rPlace.
constexpr std::array<const char*, kD2rPlaces> kSlotKeys = {"d2r_wardrobe.head", "d2r_wardrobe.body",
                                                           "d2r_wardrobe.right_hand", "d2r_wardrobe.left_hand"};
/// By models::d2r::PlayerClass: its unit file under `character/player/`.
constexpr std::array<const char*, Catalog::kClasses> kClassFiles = {"amazon",    "sorceress", "necromancer", "paladin",
                                                                    "barbarian", "druid",     "assassin",    "warlock"};

OutfitFile Outfits() {
    return OutfitFile(SettingsIniPath().parent_path() / "d2r_outfits.ini", nullptr, "*");
}

bool HasItems(const D2rWorn& worn) {
    return std::any_of(worn.slots.begin(), worn.slots.end(), [](const auto& s) { return !s.item.empty(); });
}

/// Each of @p from's geosets in @p to: the same group of the same model, or -1.
std::vector<i32> GeosetsIn(const io::D2rModelAdapter& from, const io::D2rModelAdapter& to) {
    const auto keyOf = [](const io::D2rModelAdapter& m, const io::D2rModelAdapter::Geoset& g) {
        const io::D2rModelAdapter::Part& part = m.Parts()[g.part];
        return std::tuple(std::string_view(part.path), part.graft >= 0, g.mesh, g.group, g.fxEffect >= 0);
    };
    std::map<std::tuple<std::string_view, bool, u32, u32, bool>, i32> at;
    for (usize g = 0; g < to.Geosets().size(); ++g)
        at.emplace(keyOf(to, to.Geosets()[g]), static_cast<i32>(g));
    std::vector<i32> out;
    for (const io::D2rModelAdapter::Geoset& g : from.Geosets()) {
        const auto it = at.find(keyOf(from, g));
        out.push_back(it == at.end() ? -1 : it->second);
    }
    return out;
}

/// A swatch's square: @p transform on a steel grey.
std::array<u8, 4> SwatchOf(const d2r::ColorTransform& transform) {
    const auto rgb = d2r::applyItemColour(transform, {0.27f, 0.26f, 0.25f});
    const auto stored = [](f32 v) {
        const f32 c = std::clamp(v, 0.0f, 1.0f);
        return static_cast<u8>(
            std::lround((c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f) * 255.0f));
    };
    return {stored(rgb.x), stored(rgb.y), stored(rgb.z), 255};
}

/// The option ids.
enum : i32 { kStance, kTravel, kClip };

class D2rWardrobeImpl final : public D2rWardrobe {
public:
    D2rWardrobeImpl(renderer::RenderService& service, io::LoadTaskRunner& tasks, DocumentManager& documents,
                    PlaybackController& playback, DocumentLoader& loader, D2rParts* parts)
        : service_(service), tasks_(tasks), documents_(documents), playback_(playback), loader_(loader),
          parts_(parts) {}

    const Traits& Has() const override {
        return kTraits;
    }

    // ---- The frame ----

    void Update() override {
        const auto f = Current();
        if (!f)
            return;
        D2rWardrobeState& state = *f->state;
        if (state.on.lock() != f->adapter) {
            // Another model, or the same one read again.
            state.next.reset();
            if (state.worn == D2rWorn{})
                state.on = f->adapter;
            else if (catalog_ || !HasItems(state.worn))
                Put(*f);
            else
                Read();
        }
        if (state.next && (service_.Loader().D2rRestyleReady(*state.next) ||
                           std::chrono::steady_clock::now() - state.nextSince > kLongestWait))
            Show(*f);
    }

    void Settle() override {
        auto f = Current();
        if (f && !catalog_ && HasItems(f->state->worn))
            ReadNow();
        Update();
        f = Current();
        if (f && f->state->next)
            Show(*f);
    }

    // ---- Who ----

    Kind Who() const override {
        return Current() ? Kind::Player : Kind::None;
    }

    i32 Class() const override {
        const auto f = Current();
        return f ? f->cls : -1;
    }

    bool Female() const override {
        return false;
    }

    std::vector<ClassRow> Classes() override {
        std::vector<ClassRow> out;
        if (!Current() || !catalog_)
            return out;
        for (i32 c = 0; c < static_cast<i32>(Catalog::kClasses); ++c)
            out.push_back({c, catalog_->ClassName(c), kClassFiles[static_cast<usize>(c)]});
        std::sort(out.begin(), out.end(), [](const ClassRow& a, const ClassRow& b) { return a.name < b.name; });
        return out;
    }

    void Become(i32 playerClass, bool) override {
        const auto f = Current();
        if (f && playerClass != f->cls && playerClass >= 0 && static_cast<usize>(playerClass) < Catalog::kClasses)
            Apply(*f, {}, playerClass);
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
            return {catalog_->Items().empty() ? Stage::Failed : Stage::Ready, 1.0f};
        return reading_ ? Catalogue{Stage::Reading, -1.0f} : Catalogue{};
    }

    bool ReadNow() override {
        const std::string& language = i18n::Localizer::instance().current();
        if (!catalog_ || language != catalogLanguage_) {
            const Source source = SourceOf(language);
            readLanguage_ = language;
            Take(source, Catalog::Make(source.read, GameLocaleOf(language)));
        }
        return !catalog_->Items().empty();
    }

    void OnProfileApplying() override {
        ++install_;
        readLanguage_.clear();
        catalog_.reset();
        icons_.reset();
    }

    bool Matches(const Cell& cell, std::string_view search) const override {
        return MatchesSearch({cell.name, cell.set, cell.file, cell.note}, search) ||
               std::any_of(cell.also.begin(), cell.also.end(),
                           [&](const std::string& also) { return MatchesSearch({also}, search); });
    }

    // ---- Slots ----

    std::vector<Slot> Slots() const override {
        std::vector<Slot> out;
        const auto f = Current();
        if (!f)
            return out;
        for (usize p = 0; p < kD2rPlaces; ++p) {
            const D2rWorn::Slot& worn = f->state->worn.slots[p];
            Slot s;
            s.id = static_cast<i32>(p);
            s.key = kSlotKeys[p];
            s.word = kD2rPlaceWords[p];
            s.weapon = IsD2rHand(p);
            s.dyed = true;
            if (const Catalog::Item* item = catalog_ ? catalog_->Find(worn.item) : nullptr) {
                const std::vector<Catalog::Look>& looks = LooksAt(f->cls, p);
                const i32 at = catalog_->LookOf(looks, *item);
                s.dyed = d2r::takesItemColour(item->material);
                s.worn = at < 0 ? CellOf(*item) : CellOf(*item, looks[static_cast<usize>(at)]);
                s.look = at < 0 ? -1 : static_cast<i32>(looks[static_cast<usize>(at)].item);
                if (worn.colour >= 0) {
                    s.dye = ColourCell(worn.colour, item->material);
                    s.worn.icon = catalog_->IconOf(*item, worn.colour);
                }
            }
            out.push_back(std::move(s));
        }
        return out;
    }

    const std::vector<Cell>& Looks(i32 slot, std::string_view search, u32 kinds) override {
        const auto f = Current();
        if (!f || !catalog_ || slot < 0 || static_cast<usize>(slot) >= kD2rPlaces)
            return kNone;
        LooksKey key{catalog_, f->cls, slot, std::string(search), kinds};
        if (!(key == looksKey_)) {
            looks_.clear();
            for (const Catalog::Look& look : LooksAt(f->cls, static_cast<usize>(slot))) {
                const Catalog::Item& item = catalog_->Items()[look.item];
                if ((kinds >> static_cast<u32>(item.kind) & 1u) == 0)
                    continue;
                Cell cell = CellOf(item, look);
                const auto named = [&](u32 i) {
                    const Catalog::Item& other = catalog_->Items()[i];
                    return MatchesSearch({other.key, other.asset}, search);
                };
                if (Matches(cell, search) || named(look.item) || std::any_of(look.also.begin(), look.also.end(), named))
                    looks_.push_back(std::move(cell));
            }
            looksKey_ = std::move(key);
        }
        return looks_;
    }

    const std::vector<Cell>& Colours(i32 slot) override {
        const auto f = Current();
        if (!f || !catalog_ || !catalog_->Colours() || slot < 0 || static_cast<usize>(slot) >= kD2rPlaces)
            return kNone;
        // As they come out on what is worn there.
        const Catalog::Item* item = catalog_->Find(f->state->worn.slots[static_cast<usize>(slot)].item);
        const i32 material = item && d2r::takesItemColour(item->material) ? item->material : kPlainMaterial;
        if (colours_.empty() || material != coloursOf_) {
            colours_.clear();
            coloursOf_ = material;
            for (i32 c = 0; c < static_cast<i32>(Catalog::kColours); ++c)
                colours_.push_back(ColourCell(c, material));
        }
        return colours_;
    }

    void SetItem(i32 slot, i32 id) override {
        if (slot >= 0 && static_cast<usize>(slot) < kD2rPlaces)
            Change([&](const Focus& f, D2rWorn& d) {
                const bool one = id >= 0 && static_cast<usize>(id) < catalog_->Items().size();
                D2rPutOn(*catalog_, f.cls, d, static_cast<D2rPlace>(slot),
                         one ? &catalog_->Items()[static_cast<usize>(id)] : nullptr);
            });
    }

    void SetDye(i32 slot, i32 id) override {
        if (slot >= 0 && static_cast<usize>(slot) < kD2rPlaces && id < static_cast<i32>(Catalog::kColours))
            Change([&](const Focus&, D2rWorn& d) { d.slots[static_cast<usize>(slot)].colour = std::max(id, -1); });
    }

    void DyeAll(i32 id) override {
        if (id < static_cast<i32>(Catalog::kColours))
            Change([&](const Focus&, D2rWorn& d) { D2rColourAll(*catalog_, d, std::max(id, -1)); });
    }

    std::optional<SetRow> SetOf(i32 slot) const override {
        const auto f = Current();
        const Catalog::Set* set = f ? SetAt(*f, slot) : nullptr;
        if (!set)
            return std::nullopt;
        SetRow row{set->name, 0, 0};
        D2rWorn left = f->state->worn;
        for (const u32 i : set->items) {
            const Catalog::Item& piece = catalog_->Items()[i];
            if ((piece.classes >> static_cast<u32>(f->cls) & 1u) == 0)
                continue;
            ++row.count;
            // Each worn one is one piece: two blades may look alike.
            for (D2rWorn::Slot& s : left.slots)
                if (const Catalog::Item* worn = catalog_->Find(s.item); worn && Catalog::SameLook(*worn, piece)) {
                    ++row.worn;
                    s.item.clear();
                    break;
                }
        }
        return row;
    }

    void WearSet(i32 slot) override {
        Change([&](const Focus& f, D2rWorn& d) {
            if (const Catalog::Set* set = SetAt(f, slot))
                D2rPutOn(*catalog_, f.cls, d, *set);
        });
    }

    // ---- What goes with the outfit ----

    std::vector<Option> Options() const override {
        std::vector<Option> out;
        const auto f = Current();
        const io::D2rAnimation* anim = f ? f->adapter->Animation() : nullptr;
        if (!anim)
            return out;
        const D2rWorn& worn = f->state->worn;
        Option stance{.id = kStance, .label = i18n::tr("wardrobe.stance"), .tip = i18n::tr("wardrobe.stance.tip")};
        stance.word = "stance";
        stance.names.push_back(i18n::tr("wardrobe.stance.weapons"));
        stance.values.push_back("weapons");
        for (const std::string& code : anim->WeaponClasses()) {
            if (code == worn.stance)
                stance.now = static_cast<i32>(stance.names.size());
            stance.names.push_back(D2rStanceName(code));
            stance.values.push_back(code);
        }
        out.push_back(std::move(stance));
        out.push_back({.id = kTravel,
                       .label = i18n::tr("toolbar.d2r_parts.travel"),
                       .tip = i18n::tr("toolbar.d2r_parts.travel.tip"),
                       .now = worn.travels ? 1 : 0});
        const i32 playing = playback_.ActiveSequence();
        if (std::vector<std::string> clips = anim->ClipNames(playing); parts_ && clips.size() > 1)
            out.push_back({.id = kClip,
                           .label = i18n::tr("toolbar.d2r_parts.clip"),
                           .tip = i18n::tr("toolbar.d2r_parts.clip.tip"),
                           .names = std::move(clips),
                           .now = anim->ClipChoice(playing),
                           .more = true});
        return out;
    }

    void SetOption(i32 id, i32 value) override {
        // The clip is what plays, not what is worn.
        if (id == kClip && parts_)
            parts_->SetClip(value);
        else
            Change([&](const Focus& f, D2rWorn& d) {
                const io::D2rAnimation* anim = f.adapter->Animation();
                if (id == kTravel)
                    d.travels = value != 0;
                else if (id == kStance && anim)
                    d.stance = value > 0 && static_cast<usize>(value) <= anim->WeaponClasses().size()
                                   ? anim->WeaponClasses()[static_cast<usize>(value) - 1]
                                   : std::string{};
            });
    }

    // ---- Whole outfits ----

    std::vector<std::string> Bundles() override {
        std::vector<std::string> out;
        if (const auto f = Current(); f && catalog_)
            for (const Catalog::Set* set : SetsOf(f->cls))
                out.push_back(set->name);
        return out;
    }

    void WearBundle(usize bundle) override {
        Change([&](const Focus& f, D2rWorn& d) {
            if (const std::vector<const Catalog::Set*> sets = SetsOf(f.cls); bundle < sets.size())
                D2rPutOn(*catalog_, f.cls, d, *sets[bundle]);
        });
    }

    void Undress() override {
        Change([](const Focus&, D2rWorn& d) { d.slots = {}; });
    }

    const std::vector<Cell>& Presets() override {
        const auto f = Current();
        if (!f || !catalog_)
            return kNone;
        const fs::file_time_type written = Outfits().Written();
        if (!presets_ || written != presetsWritten_ || f->cls != presetsOf_) {
            presetsWritten_ = written;
            presetsOf_ = f->cls;
            presets_.emplace();
            for (const OutfitPreset& p : Outfits().List()) {
                if (p.playerClass != kClassFiles[static_cast<usize>(f->cls)])
                    continue;
                // Its armour's picture, or whatever it has.
                const D2rWorn worn = D2rParseWords(*catalog_, f->cls, p.words);
                const Catalog::Item* shown = nullptr;
                for (const D2rPlace place : {D2rPlace::Body, D2rPlace::Head, D2rPlace::Right, D2rPlace::Left})
                    if (!shown)
                        shown = catalog_->Find(worn.slots[static_cast<usize>(place)].item);
                Cell c = shown ? CellOf(*shown) : Cell{};
                c.id = static_cast<i32>(presets_->size());
                c.name = p.name;
                presets_->push_back(std::move(c));
            }
        }
        return *presets_;
    }

    bool SavePreset(std::string_view name) override {
        const auto f = Current();
        presets_.reset();
        return f && Outfits().Write({std::string(name), kClassFiles[static_cast<usize>(f->cls)], false,
                                     D2rWords(f->state->worn)});
    }

    bool LoadPreset(std::string_view name) override {
        const auto f = Current();
        const auto preset = f && ReadNow() ? Outfits().Read(name) : std::nullopt;
        if (!preset || preset->playerClass != kClassFiles[static_cast<usize>(f->cls)])
            return false;
        std::vector<std::string> issues;
        D2rWorn worn = D2rParseWords(*catalog_, f->cls, preset->words, &issues);
        for (const std::string& issue : issues)
            std::fprintf(stderr, "[d2r] outfit '%s': %s\n", preset->name.c_str(), issue.c_str());
        if (!(worn == f->state->worn))
            Apply(*f, std::move(worn), f->cls);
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
        if (!hero || slot < -1 || slot >= static_cast<i32>(kD2rPlaces))
            return false;
        using Part = io::D2rUnitLayout::Part;
        const io::D2rUnitLayout& layout = *f->adapter->UnitLayout();
        const std::span<const u8> hidden = f->adapter->GeosetHidden();
        WorldBox box;
        const auto add = [&](auto&& wanted) {
            AddPosed(box, *hero, *f->adapter, [&](i32 g) {
                const auto at = static_cast<usize>(g);
                return at < f->adapter->Geosets().size() && (at >= hidden.size() || hidden[at] == 0) &&
                       wanted(layout.parts[f->adapter->Geosets()[at].part]);
            });
        };
        const auto ofSlot = [&](const Part& p, std::string_view name) {
            return p.kind == io::D2rUnitLayout::PartKind::Variant && p.slot >= 0 &&
                   layout.slots[static_cast<usize>(p.slot)].name == name;
        };
        const auto place = static_cast<D2rPlace>(std::max(slot, 0));
        if (place == D2rPlace::Body) {
            add([&](const Part& p) {
                return std::any_of(kD2rBodyParts.begin(), kD2rBodyParts.end(),
                                   [&](const char* name) { return ofSlot(p, name); });
            });
        } else {
            // A head to look at, rather than its helm.
            const Catalog::Item* held =
                catalog_ ? catalog_->Find(f->state->worn.slots[static_cast<usize>(place)].item) : nullptr;
            const bool bow = held && held->bow;
            if (slot >= 0)
                add([&](const Part& p) {
                    return place == D2rPlace::Head    ? p.location == 0
                           : place == D2rPlace::Right ? p.location == (bow ? 6 : 5)
                                                      : p.location == 7 || (held && p.location == 6);
                });
            // Nothing there: the head that is the character's own, or the arm.
            if (!box.any && place == D2rPlace::Head)
                add([](const Part& p) { return p.kind == io::D2rUnitLayout::PartKind::Base; });
            else if (!box.any)
                add([&](const Part& p) { return ofSlot(p, place == D2rPlace::Right ? "rarm" : "larm"); });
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
        return f ? D2rWords(f->state->worn) : std::string{};
    }

    void SetWords(std::string_view words, std::vector<std::string>& issues) override {
        const auto f = Current();
        if (!f || !ReadNow()) {
            issues.push_back(f ? "the install's items could not be read"
                               : "the open model is no Diablo II Resurrected player character");
            return;
        }
        D2rWorn worn = D2rParseWords(*catalog_, f->cls, words, &issues, f->state->worn);
        const io::D2rAnimation* anim = f->adapter->Animation();
        if (anim && !worn.stance.empty() &&
            std::find(anim->WeaponClasses().begin(), anim->WeaponClasses().end(), worn.stance) ==
                anim->WeaponClasses().end()) {
            issues.push_back("this class has no stance named '" + worn.stance + "'");
            worn.stance = f->state->worn.stance;
        }
        if (!(worn == f->state->worn))
            Apply(*f, std::move(worn), f->cls);
    }

private:
    static inline const std::vector<Cell> kNone;
    /// Most armour's: what the colours are shown on when nothing is worn.
    static constexpr i32 kPlainMaterial = 2;

    /// The tab's character and what it wears.
    struct Focus {
        std::shared_ptr<io::D2rModelAdapter> adapter;
        D2rWardrobeState* state = nullptr;
        u32 actor = 0;
        i32 cls = 0;
    };

    std::optional<Focus> Current() const {
        if (!documents_.Active())
            return std::nullopt;
        DocumentState& state = documents_.ActiveState();
        Focus f;
        f.adapter = service_.Loader().D2rAdapterOf(state.focusActor);
        const io::D2rUnitLayout* layout = f.adapter ? f.adapter->UnitLayout() : nullptr;
        if (!layout || !layout->playerClass)
            return std::nullopt;
        f.state = state.d2rWardrobe.get();
        f.actor = state.focusActor;
        f.cls = *layout->playerClass;
        return f;
    }

    // ---- The lists ----

    const std::vector<Catalog::Look>& LooksAt(i32 cls, usize place) const {
        if (listsCatalog_ != catalog_ || listsClass_ != cls) {
            listsCatalog_ = catalog_;
            listsClass_ = cls;
            slotLooks_ = {};
        }
        auto& looks = slotLooks_[place];
        if (!looks)
            looks = catalog_->Looks(cls, static_cast<D2rPlace>(place));
        return *looks;
    }

    std::vector<const Catalog::Set*> SetsOf(i32 cls) const {
        std::vector<const Catalog::Set*> out;
        for (const Catalog::Set& set : catalog_->Sets())
            if (catalog_->SetFor(set, cls))
                out.push_back(&set);
        std::sort(out.begin(), out.end(), [](const auto* a, const auto* b) { return a->name < b->name; });
        return out;
    }

    const Catalog::Set* SetAt(const Focus& f, i32 slot) const {
        const Catalog::Item* item = catalog_ && slot >= 0 && static_cast<usize>(slot) < kD2rPlaces
                                        ? catalog_->Find(f.state->worn.slots[static_cast<usize>(slot)].item)
                                        : nullptr;
        return item && item->set >= 0 ? &catalog_->Sets()[static_cast<usize>(item->set)] : nullptr;
    }

    Cell CellOf(const Catalog::Item& item) const {
        Cell c;
        c.id = static_cast<i32>(catalog_->IndexOf(item));
        c.name = item.name;
        c.file = item.key;
        if (item.set >= 0)
            c.set = catalog_->Sets()[static_cast<usize>(item.set)].name;
        if (item.kind != Catalog::Kind::Plain)
            c.note = catalog_->Items()[item.plain].name;
        c.icon = catalog_->IconOf(item);
        c.kind = static_cast<u8>(item.kind);
        c.quality = item.kind == Catalog::Kind::Unique ? 2 : item.kind == Catalog::Kind::Set ? 3 : 0;
        return c;
    }

    /// @p item as one of @p look.
    Cell CellOf(const Catalog::Item& item, const Catalog::Look& look) const {
        Cell c = CellOf(item);
        const auto also = [&](u32 i) {
            const std::string& name = catalog_->Items()[i].name;
            if (name != c.name && std::find(c.also.begin(), c.also.end(), name) == c.also.end())
                c.also.push_back(name);
        };
        also(look.item);
        for (const u32 i : look.also)
            also(i);
        return c;
    }

    Cell ColourCell(i32 colour, i32 material) const {
        Cell c;
        c.id = colour;
        c.name = D2rColourName(colour);
        c.file = d2r::itemColourCodes()[static_cast<usize>(colour)];
        if (const auto* transform = catalog_->Colours() ? catalog_->Colours()->find(material, colour) : nullptr) {
            c.swatches = 1;
            c.swatch[0] = SwatchOf(*transform);
        }
        return c;
    }

    // ---- The outfit ----

    template <class Fn> void Change(Fn&& fn) {
        // A script may ask before anything was read, or while it is.
        const auto f = Current();
        if (!f || !ReadNow())
            return;
        D2rWorn d = f->state->worn;
        fn(*f, d);
        if (!(d == f->state->worn))
            Apply(*f, std::move(d), f->cls);
    }

    void Apply(const Focus& f, D2rWorn worn, i32 cls) {
        D2rWardrobeState& state = *f.state;
        state.undo.push_back({f.cls, state.worn});
        if (state.undo.size() > kMostSteps)
            state.undo.erase(state.undo.begin());
        state.redo.clear();
        Go(f, std::move(worn), cls);
    }

    void Step(const Focus& f, std::vector<D2rWardrobeState::Step>& from, std::vector<D2rWardrobeState::Step>& to) {
        if (from.empty())
            return;
        D2rWardrobeState::Step step = std::move(from.back());
        from.pop_back();
        to.push_back({f.cls, f.state->worn});
        Go(f, std::move(step.worn), step.playerClass);
    }

    // The tab wears @p worn from now on, on that class's body.
    void Go(const Focus& f, D2rWorn worn, i32 cls) {
        f.state->worn = std::move(worn);
        if (cls != f.cls)
            Reopen(cls);
        else
            Put(f);
    }

    // The outfit is read for the character on screen, which has it on once it
    // is there (Update).
    void Put(const Focus& f) {
        D2rWardrobeState& state = *f.state;
        static const Catalog kEmpty;
        state.on = f.adapter;
        state.next = service_.Loader().PrepareD2rRestyle(
            f.actor, D2rOutfitOf(catalog_ ? *catalog_ : kEmpty, f.cls, state.worn), std::move(state.next));
        state.nextSince = std::chrono::steady_clock::now();
        if (!state.next)
            std::fprintf(stderr, "[d2r] the character could not be put together in this outfit\n");
    }

    void Show(const Focus& f) {
        const std::unique_ptr<renderer::model::D2rRestyle> next = std::move(f.state->next);
        renderer::model::Actor* hero = service_.Loader().ApplyD2rRestyle(f.actor, *next);
        if (!hero)
            return;
        const io::D2rModelAdapter& now = next->adapter ? *next->adapter : *f.adapter;
        if (next->adapter)
            f.state->on = next->adapter;
        // Another stance has other clips, on the same model too.
        playback_.OnModelRestyled(hero, GeosetsIn(*f.adapter, now));
    }

    // The tab is that class's now: a reload opens it.
    void Reopen(i32 cls) {
        Document& doc = *documents_.Active();
        const fs::path was = doc.state.modelPath;
        const std::string title = doc.title;
        const std::string stem = kClassFiles[static_cast<usize>(cls)];
        doc.state.modelPath = PathOf(was, stem);
        doc.title = stem;
        if (!loader_.ReloadActiveModel()) {
            doc.state.modelPath = was;
            doc.title = title;
            loader_.ReloadActiveModel();
        }
        Update();
    }

    static fs::path PathOf(const fs::path& was, const std::string& stem) {
        const std::string text = io::PathToUtf8(was);
        const usize at = text.find_last_of("\\/:") + 1;
        const fs::path beside = io::FsPathFromUtf8(text.substr(0, at) + stem + ".json");
        std::error_code ec;
        // A loose file's neighbour may not have been extracted with it.
        if (fs::exists(was, ec) && !fs::exists(beside, ec))
            return io::FsPathFromUtf8("data:data/hd/character/player/" + stem + ".json");
        return beside;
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
            if (auto read = source.provider->ViewStorage(ProductId::D2r).read)
                source.read = [read = std::move(read)](const std::string& path) { return read(io::D2rCascPath(path)); };
        return source;
    }

    void StartRead(const std::string& language) {
        const Source source = SourceOf(language);
        readLanguage_ = language;
        reading_ = true;
        const auto made = std::make_shared<std::shared_ptr<const Catalog>>();
        const io::TaskId task = tasks_.Run(
            std::string(kReadTitle),
            [source, made](io::ProgressMonitor&) {
                *made = Catalog::Make(source.read, GameLocaleOf(source.language));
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
        colours_.clear();
        presets_.reset();
        catalog_ = std::move(catalog);
        catalogLanguage_ = source.language;
        if (catalog_ && source.read)
            icons_ = MakeD2rIconReader(catalog_, source.read, kIconEdge);
    }

    struct LooksKey {
        std::shared_ptr<const Catalog> catalog;
        i32 cls = -1;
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
    D2rParts* parts_;

    /// The language last asked for, whether a task reads it, and which install
    /// this is by count: what is read of the one before is dropped.
    std::string readLanguage_;
    bool reading_ = false;
    i32 install_ = 0;
    std::shared_ptr<const Catalog> catalog_;
    std::string catalogLanguage_;
    std::unique_ptr<IconReader> icons_;

    std::vector<Cell> looks_, colours_;
    LooksKey looksKey_;
    i32 coloursOf_ = -1;
    mutable std::shared_ptr<const Catalog> listsCatalog_;
    mutable i32 listsClass_ = -1;
    mutable std::array<std::optional<std::vector<Catalog::Look>>, kD2rPlaces> slotLooks_;
    std::optional<std::vector<Cell>> presets_;
    i32 presetsOf_ = -1;
    fs::file_time_type presetsWritten_{};
};

} // namespace

std::unique_ptr<D2rWardrobe> MakeD2rWardrobe(renderer::RenderService& service, io::LoadTaskRunner& tasks,
                                             DocumentManager& documents, PlaybackController& playback,
                                             DocumentLoader& loader, D2rParts* parts) {
    return std::make_unique<D2rWardrobeImpl>(service, tasks, documents, playback, loader, parts);
}

} // namespace whiteout::flakes
