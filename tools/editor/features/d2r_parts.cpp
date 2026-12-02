#include "features/d2r_parts.h"

#include "documents/document_loader.h"
#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "io/d2r/d2r_animation.h"
#include "io/d2r/d2r_model_adapter.h"
#include "io/d2r/d2r_unit_assembly.h"
#include "io/d2r/d2r_unit_layout.h"
#include "renderer/model/model_instance.h"
#include "renderer/model/model_loader.h"
#include "renderer/profiles/diablo2r/d2r_unit_appearance.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"
#include "string_util.h"
#include "whiteout/flakes/content_provider.h"

#include <algorithm>
#include <array>

namespace whiteout::flakes {

namespace {

using Appearance = renderer::profiles::diablo2r::D2rUnitAppearance;

// The attach locations a player carries items at, in the picker's order.
constexpr std::array<i32, 4> kLocations = {0, 5, 6, 7};

// What each location usually carries, by folder under `data/hd/items/`.
// Monsters' own items (`_monsters/`) are left to "all items".
bool UsualFor(i32 location, std::string_view rest) {
    const auto under = [&](std::string_view folder) { return rest.rfind(folder, 0) == 0; };
    switch (location) {
    case 0:
        return under("armor/helmet/") || under("armor/circlet/") || under("armor/pelt/");
    case 5:
    case 6:
        return under("weapon/") || under("misc/torch/");
    case 7:
        return under("armor/shield/") || under("armor/voodoo_head/") || under("armor/grimoires/");
    default:
        return false;
    }
}

// `great_helm (helmet)`: the name, and the folder it sits in.
std::string LabelOf(std::string_view path) {
    const usize slash = path.rfind('/');
    std::string_view name = path.substr(slash + 1);
    name = name.substr(0, name.rfind('.'));
    const usize before = slash == 0 ? std::string_view::npos : path.rfind('/', slash - 1);
    const std::string_view folder = before == std::string_view::npos
                                        ? std::string_view{}
                                        : path.substr(before + 1, slash - before - 1);
    std::string label(name);
    if (!folder.empty()) {
        label += " (";
        label += folder;
        label += ')';
    }
    return label;
}

class D2rPartsImpl final : public D2rParts {
public:
    D2rPartsImpl(renderer::RenderService& service, DocumentManager& documents,
                 DocumentLoader& loader, PlaybackController& playback)
        : service_(service), documents_(documents), loader_(loader), playback_(playback) {}

    std::vector<SlotRow> Slots() const override {
        const Binding b = Bind();
        if (!b)
            return {};
        const auto choices = Units().ChoicesFor(*b.adapter);
        std::vector<SlotRow> out;
        for (usize s = 0; s < b.layout->slots.size(); ++s) {
            const io::D2rUnitLayout::Slot& slot = b.layout->slots[s];
            SlotRow row;
            row.name = slot.name;
            row.slot = static_cast<u32>(s);
            for (const io::D2rUnitLayout::Variant& v : slot.variants) {
                row.variants.push_back(v.name);
                row.drawn.push_back(!v.parts.empty() || !v.effects.empty());
            }
            row.selected = s < choices.variants.size() ? choices.variants[s] : 0;
            row.canBeEmpty = slot.canBeEmpty;
            out.push_back(std::move(row));
        }
        return out;
    }

    void SetVariant(u32 slot, i32 variant) override {
        if (const Binding b = Bind()) {
            Units().SetVariant(*b.adapter, slot, variant);
            Restyle();
        }
    }

    std::vector<ItemRow> ItemRows() const override {
        const Binding b = Bind();
        if (!b || !b.layout->playerClass)
            return {};
        const auto items = Units().ItemsFor(b.layout->unitKey);
        std::vector<ItemRow> out;
        for (const i32 location : kLocations) {
            ItemRow row;
            row.location = location;
            if (const auto it = items.find(location); it != items.end())
                row.equipped = it->second;
            out.push_back(std::move(row));
        }
        return out;
    }

    std::vector<ItemEntry> ItemEntries(i32 location, std::string_view filter, usize max,
                                       bool allItems) const override {
        constexpr std::string_view kItems = "data/hd/items/";
        std::vector<ItemEntry> out;
        for (const std::string& path : ItemPaths()) {
            const std::string_view rest = std::string_view(path).substr(kItems.size());
            if (!allItems &&
                (!UsualFor(location, rest) || rest.find("/_monsters/") != std::string_view::npos))
                continue;
            if (!tools::ContainsIgnoreCase(path, filter))
                continue;
            out.push_back({LabelOf(path), path});
        }
        std::sort(out.begin(), out.end(), [](const ItemEntry& a, const ItemEntry& b) {
            return a.label != b.label ? a.label < b.label : a.path < b.path;
        });
        if (out.size() > max)
            out.resize(max);
        return out;
    }

    void SetItem(i32 location, std::string_view itemPath) override {
        if (const Binding b = Bind()) {
            Units().SetItem(b.layout->unitKey, location, itemPath);
            Restyle();
        }
    }

    std::optional<AnimationRow> Animation() const override {
        const Binding b = Bind();
        const io::D2rAnimation* anim = b ? b.adapter->Animation() : nullptr;
        if (!anim || anim->Sequences().empty())
            return std::nullopt;
        AnimationRow row;
        for (const std::string& cls : anim->WeaponClasses()) {
            if (cls == anim->WeaponClass())
                row.weaponClass = static_cast<i32>(row.weaponClasses.size());
            row.weaponClasses.push_back(cls);
        }
        const i32 playing = playback_.ActiveSequence();
        row.clips = anim->ClipNames(playing);
        row.clip = anim->ClipChoice(playing);
        row.travels = !anim->HoldsInPlace();
        return row;
    }

    void SetWeaponClass(std::string_view weaponClass) override {
        if (const Binding b = Bind()) {
            const std::string playing = PlayingName();
            Units().SetWeaponClass(b.layout->unitKey, weaponClass);
            Restyle();
            Replay(playing);
        }
    }

    void SetClip(i32 clip) override {
        const Binding b = Bind();
        io::D2rAnimation* anim = b ? b.adapter->Animation() : nullptr;
        renderer::model::Actor* hero = playback_.FocusActor();
        if (!anim || !hero)
            return;
        const std::string playing = PlayingName();
        anim->SetClipChoice(playback_.ActiveSequence(), clip);
        // The state's length is the new clip's: the driver re-reads the list.
        hero->animation.Bind(hero->animation.Source());
        Replay(playing);
    }

    void SetTravels(bool travels) override {
        if (const Binding b = Bind()) {
            Units().SetTravels(b.layout->unitKey, travels);
            Restyle();
        }
    }

    void SyncGroupLabels(std::string_view otherClips, std::string_view layers) override {
        if (otherClips == otherLabel_ && layers == layerLabel_)
            return;
        otherLabel_ = std::string(otherClips);
        layerLabel_ = std::string(layers);
        Units().SetGroupLabels(otherLabel_, layerLabel_);
        if (const Binding b = Bind(); b && b.adapter->Animation()) {
            const std::string playing = PlayingName();
            Restyle();
            Replay(playing);
        }
    }

private:
    /// The focus actor's unit, resolved once per call; empty when the focus
    /// is not a Diablo II Resurrected unit. Owned by the actor.
    struct Binding {
        io::D2rModelAdapter* adapter = nullptr;
        const io::D2rUnitLayout* layout = nullptr;
        explicit operator bool() const {
            return layout != nullptr;
        }
    };

    Binding Bind() const {
        const auto adapter = service_.Loader().D2rAdapterOf(documents_.ActiveState().focusActor);
        if (!adapter || !adapter->UnitLayout())
            return {};
        return {adapter.get(), adapter->UnitLayout()};
    }

    Appearance& Units() const {
        return service_.Loader().D2rUnits();
    }

    /// The item unit files, listed once per storage: a listing walks the
    /// whole of `data/hd/items/`.
    const std::vector<std::string>& ItemPaths() const {
        auto* provider = service_.Scene().ActiveContentProvider();
        if (provider != listedFrom_) {
            listedFrom_ = provider;
            itemPaths_ = provider ? io::D2rItemUnitPaths(provider->ListFiles("data/hd/items", true))
                                  : std::vector<std::string>{};
        }
        return itemPaths_;
    }

    /// A variant is frame state; an item is a new assembly, which the
    /// restyle declines so the tab reloads.
    void Restyle() {
        loader_.RestyleOrReload(
            [this](u32 actor) { return service_.Loader().RestyleD2rUnit(actor); });
    }

    std::string PlayingName() const {
        const auto& names = playback_.SequenceNames();
        const i32 playing = playback_.ActiveSequence();
        return playing >= 0 && static_cast<usize>(playing) < names.size()
                   ? names[static_cast<usize>(playing)]
                   : std::string{};
    }

    /// After the clip list changed: the host's copy re-read, and the state
    /// that was playing still playing, wherever the new list puts it.
    void Replay(const std::string& playing) {
        renderer::model::Actor* hero = playback_.FocusActor();
        if (!hero)
            return;
        playback_.RefreshSequences(documents_.ActiveState(), hero, /*resetSelection*/ false);
        const auto& names = playback_.SequenceNames();
        const auto it = std::find(names.begin(), names.end(), playing);
        if (it != names.end())
            playback_.SelectSequence(static_cast<i32>(it - names.begin()));
    }

    renderer::RenderService& service_;
    DocumentManager& documents_;
    DocumentLoader& loader_;
    PlaybackController& playback_;
    std::string otherLabel_;
    std::string layerLabel_;
    mutable const io::IContentProvider* listedFrom_ = nullptr;
    mutable std::vector<std::string> itemPaths_;
};

} // namespace

std::unique_ptr<D2rParts> MakeD2rParts(renderer::RenderService& service, DocumentManager& documents,
                                       DocumentLoader& loader, PlaybackController& playback) {
    return std::make_unique<D2rPartsImpl>(service, documents, loader, playback);
}

} // namespace whiteout::flakes
