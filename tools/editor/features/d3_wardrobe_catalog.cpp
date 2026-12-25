#include "features/d3_wardrobe_catalog.h"

#include "string_util.h"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <map>
#include <mutex>
#include <thread>
#include <tuple>

namespace whiteout::flakes {

namespace d3n = io::d3n;
using Catalog = D3WardrobeCatalog;

namespace {

/// Item flags of the tables (`GameBalance` item +272).
constexpr u32 kLegendary = 0x1, kHidden = 0x2000, kSeason = 0x80000000u;

/// The dyes in the order the game lays its bottles out (retail 0x16D0D68):
/// each value with its name's key (0x1445508) and its bottle's icon.
struct DyeRow {
    i32 value;
    const char* key;
    const char* icon;
};
constexpr DyeRow kDyes[] = {
    {16, "Dye_05", "DyeBottle05_BloodRed"},
    {3, "Dye_18", "DyeBottle18_Crimson"},
    {5, "Dye_10", "DyeBottle10_Pink"},
    {7, "Dye_13", "DyeBottle13_Fuschia"},
    {6, "Dye_17", "DyeBottle17_Violet"},
    {11, "Dye_15", "DyeBottle15_Royalblue"},
    {12, "Dye_04", "DyeBottle04_PhthaloBlue"},
    {15, "Dye_14", "DyeBottle14_EmeraldGreen"},
    {18, "Dye_06", "DyeBottle06_ForestGreen"},
    {17, "Dye_12", "DyeBottle12_LeafGreen"},
    {9, "Dye_16", "DyeBottle16_MustardYellow"},
    {8, "Dye_11", "DyeBottle11_CadmiumYellow"},
    {10, "Dye_09", "DyeBottle09_Orange"},
    {20, "Dye_08", "DyeBottle08_LightLeather"},
    {19, "Dye_01", "DyeBottle01_DarkLeather"},
    {2, "Dye_20", "DyeBottle20_Black"},
    {13, "Dye_03", "DyeBottle03_LightGrey"},
    {4, "Dye_19", "DyeBottle19_White"},
    {14, "Dye_CE_02", "DyeBottle23_BottledCloud_CE_02"},
    {21, "Dye_CE_01", "DyeBottle23_BottledCloud_CE_01"},
    {22, "Dye_21", "x1_DyeBottle22_MidnightBlue"},
    {1, "Dye_Vanishing", "DyeBottle22_VanishingDye"},
};

template <class Fn> void OnThreads(usize count, Fn&& fn) {
    const usize threads = std::min<usize>({count, std::max(1u, std::thread::hardware_concurrency()), 6});
    std::atomic<usize> next{0};
    const auto work = [&] {
        for (usize i = next++; i < count; i = next++)
            fn(i);
    };
    std::vector<std::thread> pool;
    for (usize t = 1; t < threads; ++t)
        pool.emplace_back(work);
    work();
    for (std::thread& t : pool)
        t.join();
}

/// What a wardrobe offers: a finished look of the game's. The tables hold test
/// art, quest props and placeholders too, and the last have no name; @p named
/// where the names could be read.
bool Offered(const Catalog::Item& item, bool named) {
    if (item.effectGroup > 0)
        return true;
    return item.snoActor > 0 && item.slotMask != 0 &&
           (item.plain || (item.product && (!named || !item.displayName.empty())));
}

/// What @p item draws as: an Actor's id or an effect group's.
std::pair<bool, i32> ArtOf(const Catalog::Item& item) {
    return item.effectGroup > 0 ? std::pair(true, item.effectGroup) : std::pair(false, item.snoActor);
}

/// Whether the game would name a look by @p a rather than by @p b
/// (sub_B73080): not a hidden one, then the first of level, and of key.
bool Names(const Catalog::Item& a, const Catalog::Item& b) {
    const auto key = [](const Catalog::Item& i) {
        return std::tuple(i.displayName.empty(), (i.flags & kHidden) != 0, i.level, i.lookOrder, i.name);
    };
    return key(a) < key(b);
}

bool Has(std::string_view name, std::string_view part) {
    return tools::ContainsIgnoreCase(name, part);
}

} // namespace

std::shared_ptr<const Catalog> Catalog::Make(const io::D3ItemRegistry& registry,
                                             std::span<const std::string> textures, const ReadFn& read) {
    auto out = std::make_shared<Catalog>();
    out->items_.assign(registry.Items().begin(), registry.Items().end());
    out->sets_.assign(registry.Sets().begin(), registry.Sets().end());
    for (u32 i = 0; i < out->items_.size(); ++i)
        out->byGbid_.emplace(out->items_[i].gbid, i);
    out->named_ = std::any_of(out->items_.begin(), out->items_.end(),
                              [](const Item& i) { return i.product && !i.displayName.empty(); });
    for (u32 s = 0; s < out->sets_.size(); ++s)
        out->setByGbid_.emplace(out->sets_[s].gbid, s);
    for (const DyeRow& row : kDyes)
        out->dyes_.push_back({row.value, std::string(registry.DyeText(row.key)), d3n::lookNameHash33(row.icon)});
    for (usize c = 0; c < out->classes_.size(); ++c) {
        const auto cls = static_cast<PlayerClass>(c);
        const std::string_view name = registry.ClassText(cls);
        out->classes_[c] = name.empty() ? d3n::playerClassName(cls) : std::string(name);
    }
    for (const Item& item : out->items_)
        if (item.plain)
            out->types_.try_emplace(item.gbidItemType, registry.TypeText(item.gbidItemType));
    out->ReadFrames(textures, read);
    return out;
}

const Catalog::Item* Catalog::Find(u32 gbid) const {
    const auto it = byGbid_.find(gbid);
    return it == byGbid_.end() ? nullptr : &items_[it->second];
}

const Catalog::Item* Catalog::FindByName(std::string_view name) const {
    return Find(d3n::gbidHash(name));
}

std::string Catalog::NameOf(const Item& item) const {
    if (!item.displayName.empty() || !item.plain)
        return item.displayName;
    const auto it = types_.find(item.gbidItemType);
    return it == types_.end() || it->second.empty() ? std::string{} : it->second + " " + std::to_string(item.level);
}

Catalog::Kind Catalog::KindOf(const Item& item) {
    if (item.effectGroup > 0)
        return Kind::Plain;
    if (item.gbidSet != 0xFFFFFFFFu)
        return Kind::Set;
    if ((item.flags & kSeason) != 0 || Has(item.name, "Transmog") || Has(item.name, "p43_Retro") ||
        Has(item.name, "_Promo"))
        return Kind::Season;
    return !item.plain && (item.flags & kLegendary) != 0 ? Kind::Legendary : Kind::Plain;
}

// ---- Looks -----------------------------------------------------------------------

std::vector<Catalog::Look> Catalog::Looks(PlayerClass cls, i32 slot) const {
    std::map<std::pair<bool, i32>, std::vector<u32>> byArt;
    for (u32 i = 0; i < items_.size(); ++i)
        if (Offered(items_[i], named_) && items_[i].CanGo(static_cast<d3n::EVisualSlot>(slot)))
            byArt[ArtOf(items_[i])].push_back(i);

    std::vector<Look> out;
    for (auto& [art, all] : byArt) {
        std::vector<u32> own;
        std::copy_if(all.begin(), all.end(), std::back_inserter(own),
                     [&](u32 i) { return items_[i].CanWear(cls); });
        std::vector<u32>& of = own.empty() ? all : own;
        std::sort(of.begin(), of.end(), [&](u32 a, u32 b) { return Names(items_[a], items_[b]); });
        Look look;
        look.item = of.front();
        look.kind = own.empty() ? Kind::OtherClass : KindOf(items_[look.item]);
        look.also.assign(of.begin() + 1, of.end());
        out.push_back(std::move(look));
    }
    const auto key = [&](const Look& l) {
        const Item& i = items_[l.item];
        const Kind kind = KindOf(i);
        // What a season or a promotion gave stands with the legendary ones.
        const i32 group = l.kind == Kind::OtherClass ? 3
                          : kind == Kind::Plain      ? 0
                          : kind == Kind::Set        ? 2
                                                     : 1;
        return std::tuple(group, i.plain ? 0 : 1, i.level, std::string_view(i.name));
    };
    std::sort(out.begin(), out.end(), [&](const Look& a, const Look& b) { return key(a) < key(b); });
    return out;
}

i32 Catalog::LookOf(std::span<const Look> looks, u32 gbid) const {
    const Item* item = Find(gbid);
    if (!item)
        return -1;
    for (usize l = 0; l < looks.size(); ++l)
        if (ArtOf(items_[looks[l].item]) == ArtOf(*item))
            return static_cast<i32>(l);
    return -1;
}

// ---- Sets ------------------------------------------------------------------------

std::optional<Catalog::Set> Catalog::Assemble(PlayerClass cls, const io::D3ItemSet& set) const {
    if (set.key.empty() || (set.classMask >> static_cast<u32>(cls) & 1u) == 0)
        return std::nullopt;
    // Head to foot, then the right hand before the left: two blades of a set
    // are one for each.
    constexpr i32 kOrder[] = {0, 6, 1, 3, 7, 2, 4, 5};
    Set out;
    out.name = set.displayName.empty() ? set.key : set.displayName;
    out.key = set.key;
    std::vector<u32> members = set.members;
    std::sort(members.begin(), members.end(), [&](u32 a, u32 b) { return Names(items_[a], items_[b]); });
    bool any = false;
    for (const u32 m : members) {
        const Item& item = items_[m];
        if (item.snoActor <= 0 || !item.CanWear(cls))
            continue;
        for (const i32 slot : kOrder) {
            if (!item.CanGo(static_cast<d3n::EVisualSlot>(slot)) || out.items[static_cast<usize>(slot)] != 0)
                continue;
            out.items[static_cast<usize>(slot)] = item.gbid;
            any = true;
            break;
        }
    }
    return any ? std::optional(out) : std::nullopt;
}

std::vector<Catalog::Set> Catalog::Sets(PlayerClass cls) const {
    const auto pieces = [](const Set& s) { return std::count_if(s.items.begin(), s.items.end(), [](u32 g) { return g != 0; }); };
    // A crafted set has a key per tier and one name: the fullest is the row.
    std::map<std::string, Set> byName;
    for (const io::D3ItemSet& set : sets_) {
        auto row = Assemble(cls, set);
        if (!row)
            continue;
        const auto [it, fresh] = byName.try_emplace(row->name, *row);
        if (!fresh && pieces(*row) > pieces(it->second))
            it->second = std::move(*row);
    }
    std::vector<Set> out;
    for (auto& [name, set] : byName)
        out.push_back(std::move(set));
    return out;
}

std::optional<Catalog::Set> Catalog::SetOf(PlayerClass cls, const Item& item) const {
    const auto it = setByGbid_.find(item.gbidSet);
    return it == setByGbid_.end() ? std::nullopt : Assemble(cls, sets_[it->second]);
}

// ---- Icons -----------------------------------------------------------------------

u32 Catalog::Portrait(PlayerClass cls, bool female) {
    return d3n::lookNameHash33(std::string("Portrait_") + d3n::playerPortraitClassName(cls) + (female ? "_Female" : "_Male"));
}

// Actor_GetInventoryIconName (0x844D00): the class's own, a woman's apart, then
// the second class's for any.
u32 Catalog::IconOf(const Item& item, PlayerClass cls, bool female) const {
    const auto& own = item.icons[static_cast<usize>(cls)];
    for (const u32 handle : {own[female ? 1 : 0], own[0], item.icons[1][0]})
        if (handle != 0 && FrameOf(handle))
            return handle;
    return 0;
}

const Catalog::Frame* Catalog::FrameOf(u32 handle) const {
    const auto it = frames_.find(handle);
    return it == frames_.end() ? nullptr : &it->second;
}

void Catalog::ReadFrames(std::span<const std::string> textures, const ReadFn& read) {
    if (!read)
        return;
    for (const std::string& path : textures)
        if (Has(path, "2DInventory") || Has(path, "2DUIPortraits"))
            atlases_.push_back(path);
    std::sort(atlases_.begin(), atlases_.end());
    std::mutex m;
    OnThreads(atlases_.size(), [&](usize a) {
        const auto bytes = read(atlases_[a]);
        // The frame table: {count, offset, size} at 0x218, and from 16 bytes
        // into it 80 a frame, its name and then its rectangle.
        constexpr usize kTable = 0x218, kStride = 80, kName = 64;
        u32 head[3];
        if (!bytes || bytes->size() < kTable + sizeof(head))
            return;
        std::memcpy(head, bytes->data() + kTable, sizeof(head));
        for (u32 f = 0; f < head[0]; ++f) {
            const usize at = static_cast<usize>(head[1]) + 16 + static_cast<usize>(f) * kStride;
            if (at + kStride > bytes->size())
                break;
            const char* name = reinterpret_cast<const char*>(bytes->data() + at);
            Frame frame;
            frame.atlas = static_cast<i32>(a);
            std::memcpy(&frame.u0, bytes->data() + at + kName, 4 * sizeof(f32));
            // By its own spelling, as an Actor names it.
            const u32 handle = d3n::lookNameHash33(std::string_view(name, strnlen(name, kName)));
            const std::scoped_lock lock(m);
            // The same one whatever the threads did.
            const auto [it, fresh] = frames_.try_emplace(handle, frame);
            if (!fresh && frame.atlas < it->second.atlas)
                it->second = frame;
        }
    });
}

} // namespace whiteout::flakes
