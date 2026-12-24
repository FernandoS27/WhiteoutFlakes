#include "features/d4_wardrobe_catalog.h"

#include "io/progress.h"

#include <whiteout/sno/core_toc.h>
#include <whiteout/sno/d4/actor.h>
#include <whiteout/sno/d4/game.h>
#include <whiteout/sno/d4/interface.h>
#include <whiteout/sno/sno_types.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <map>
#include <mutex>
#include <set>
#include <thread>
#include <tuple>

namespace whiteout::flakes {

namespace d4 = ::whiteout::sno::d4;
using sno::SnoFile;
using sno::SnoGroup;
using sno::TocEntry;

namespace {

constexpr u64 kPlayerSlots = 1ull << d4slot::kHelm | 1ull << d4slot::kChest | 1ull << d4slot::kOffHand |
                             1ull << d4slot::kMainHand | 1ull << d4slot::kBludgeoning | 1ull << d4slot::kSlashing |
                             1ull << d4slot::kRanged | 1ull << d4slot::kDualMain | 1ull << d4slot::kDualOff |
                             1ull << d4slot::kGloves | 1ull << d4slot::kLegs | 1ull << d4slot::kBoots |
                             1ull << d4slot::kBack;
constexpr u64 kMountSlots = 1ull << d4slot::kBarding | 1ull << d4slot::kTrophy;

// The slot codes of the pieces' names, by d4slot::kArmour.
constexpr const char* kArmourCodes[5] = {"hlm", "trs", "glv", "leg", "bts"};

constexpr SnoGroup kBodyGroups[D4WardrobeCatalog::kBodies] = {
    SnoGroup::Face,         SnoGroup::HairStyle,    SnoGroup::HairColor, SnoGroup::EyeColor, SnoGroup::FacialHair,
    SnoGroup::MarkingShape, SnoGroup::MarkingColor, SnoGroup::Makeup,    SnoGroup::Jewelry};

// How the interface's images name each class where it is not by the class's own.
constexpr std::pair<std::string_view, std::string_view> kCrestNames[] = {
    {"Barbarian", "Barb"}, {"Sorcerer", "Sorc"}, {"Necromancer", "Necro"}};

/// @p fn over 0..count-1, on a few threads at once.
template <class Fn> void Each(usize count, const io::ProgressMonitor* monitor, Fn&& fn) {
    const usize threads = std::min<usize>({count, std::max(1u, std::thread::hardware_concurrency()), 8});
    std::atomic<usize> next{0};
    const auto run = [&] {
        for (usize i; (i = next.fetch_add(1)) < count;) {
            if (monitor && monitor->Cancelled())
                return;
            fn(i);
        }
    };
    std::vector<std::thread> pool;
    for (usize t = 1; t < threads; ++t)
        pool.emplace_back(run);
    run();
    for (std::thread& t : pool)
        t.join();
}

bool Contains(std::string_view text, std::string_view word) {
    return text.find(word) != std::string_view::npos;
}

// What the game's own lists never show: leftovers, tests, vendors' stand-ins.
bool Placeholder(std::string_view file) {
    static constexpr std::string_view kFirst[] = {"zz", "npc_", "NPC_", "QA_", "Test_", "TEST_"};
    static constexpr std::string_view kLast[] = {"_Gambling", "_Random_Mythic_UI", "_test", "_Test",
                                                 "_proxy",    "_Template",         "_TestLegendary"};
    return Contains(file, "Bad Data") || Contains(file, "Proxy_") ||
           std::any_of(std::begin(kFirst), std::end(kFirst), [&](std::string_view w) { return file.starts_with(w); }) ||
           std::any_of(std::begin(kLast), std::end(kLast), [&](std::string_view w) { return file.ends_with(w); });
}
bool PlaceholderText(std::string_view name) {
    return Contains(name, "(PH)") || Contains(name, "[PH]");
}

/// Whether a list offers @p it. One with neither a picture nor a transmog is a
/// stand-in or a test the game left in, a grey box among them.
bool Offered(const D4WardrobeCatalog::Item& it, i32 playerClass) {
    return it.transmog || it.IconFor(playerClass, false) != 0 || it.IconFor(playerClass, true) != 0;
}

u8 ClassBits(const std::array<bool, 8>& usable) {
    u8 out = 0;
    for (usize c = 0; c < usable.size(); ++c)
        out |= static_cast<u8>(usable[c] ? 1u << c : 0u);
    return out;
}

std::array<u8, 4> Srgb(const std::array<f32, 3>& linear) {
    std::array<u8, 4> out{0, 0, 0, 255};
    for (usize i = 0; i < 3; ++i) {
        const f32 v = std::clamp(linear[i], 0.f, 1.f);
        const f32 s = v <= 0.0031308f ? v * 12.92f : 1.055f * std::pow(v, 1.f / 2.4f) - 0.055f;
        out[i] = static_cast<u8>(s * 255.f + 0.5f);
    }
    return out;
}

// One UTF-8 character of @p s from @p at, which moves past it.
char32_t NextChar(std::string_view s, usize& at) {
    const u8 lead = static_cast<u8>(s[at++]);
    usize more = lead >= 0xF0 ? 3 : lead >= 0xE0 ? 2 : lead >= 0xC0 ? 1 : 0;
    char32_t c = more == 3 ? lead & 0x07u : more == 2 ? lead & 0x0Fu : more == 1 ? lead & 0x1Fu : lead;
    for (; more > 0 && at < s.size(); --more)
        c = c << 6 | (static_cast<u8>(s[at++]) & 0x3Fu);
    return c;
}

// Lower case in the alphabets the game writes: Latin, Greek and Cyrillic.
char32_t Lower(char32_t c) {
    if ((c >= U'A' && c <= U'Z') || (c >= 0xC0 && c <= 0xDE && c != 0xD7) || (c >= 0x391 && c <= 0x3A9) ||
        (c >= 0x410 && c <= 0x42F))
        return c + 0x20;
    if (c >= 0x400 && c <= 0x40F)
        return c + 0x50;
    if (c >= 0x139 && c <= 0x148)
        return c % 2 ? c + 1 : c;
    if ((c >= 0x100 && c <= 0x137) || (c >= 0x14A && c <= 0x177))
        return c | 1;
    if (c >= 0x179 && c <= 0x17E)
        return c % 2 ? c + 1 : c;
    return c;
}

std::u32string Folded(std::string_view s) {
    std::u32string out;
    for (usize at = 0; at < s.size();)
        out.push_back(Lower(NextChar(s, at)));
    return out;
}

// A script written without spaces between its words.
bool Unspaced(char32_t c) {
    return c >= 0x2E80;
}

// The words @p names begin with alike ("Sand-Worn Helm", "Sand-Worn Boots"):
// at least four letters, or two of a script without spaces. Empty when the
// names share none.
std::string CommonStart(const std::vector<std::string_view>& names) {
    if (names.size() < 2)
        return {};
    const std::string_view first = names.front();
    usize end = first.size();
    for (const std::string_view n : names)
        end = std::min<usize>(end, std::mismatch(first.begin(), first.end(), n.begin(), n.end()).first - first.begin());
    while (end > 0 && end < first.size() && (static_cast<u8>(first[end]) & 0xC0) == 0x80)
        --end;
    // Every place a word may end there, the last one kept.
    usize best = 0, letters = 0, need = 4;
    for (usize at = 0; at < end;) {
        const char32_t c = NextChar(first, at);
        ++letters;
        if (Unspaced(c))
            need = 2;
        const bool boundary =
            Unspaced(c) || std::all_of(names.begin(), names.end(), [&](std::string_view n) {
                return at >= n.size() || n[at] == ' ';
            });
        if (at <= end && boundary && letters >= need)
            best = at;
    }
    std::string out(first.substr(0, best));
    while (!out.empty() && (out.back() == ' ' || out.back() == '-' || out.back() == ','))
        out.pop_back();
    return out;
}

} // namespace

// Fills a catalogue, step by step.
struct D4CatalogReader {
    const D4WardrobeCatalog::Source& src;
    io::ProgressMonitor* monitor;
    D4WardrobeCatalog& out;

    struct Product {
        D4WardrobeCatalog::Origin origin = D4WardrobeCatalog::Origin::Shop;
        std::string file;
    };
    std::unordered_map<i32, Product> products; // by the item or body choice it unlocks
    std::unordered_map<i32, d4::ItemType> types;
    // The pieces each class's bodies carry: slot hash and style.
    std::array<std::set<std::pair<u32, u32>>, 8> pieces;

    const d4::Game& Game() const {
        return *src.game;
    }

    std::shared_ptr<const SnoFile> Meta(const TocEntry& e) const {
        const auto path = d4::Game::path(e.group, e.name);
        const auto bytes = path ? src.read(*path) : std::nullopt;
        auto file = bytes ? Game().reader().parse(*bytes, e.group) : std::nullopt;
        if (!file)
            return nullptr;
        file->snoId = e.snoId;
        return std::make_shared<const SnoFile>(std::move(*file));
    }

    // @p label of the string list @p list, as it is read; @p form picks from a
    // name that has one for each gender.
    std::string Text(const std::string& list, std::string_view label, usize form = 0) const {
        const auto path = d4::Game::path(SnoGroup::StringList, list);
        for (const D4WardrobeCatalog::ReadFn* read : {&src.readText, &src.read}) {
            const auto bytes = *read ? (*read)(*path) : std::nullopt;
            const auto file = bytes ? Game().reader().parse(*bytes, SnoGroup::StringList) : std::nullopt;
            if (!file)
                continue;
            for (const d4::StringEntry& s : d4::readStringList(*file))
                if (s.label == label)
                    return d4::plainText(s.text, form);
            return {};
        }
        return {};
    }

    template <class Fn> void EachOf(SnoGroup group, Fn&& fn) const {
        const auto& entries = Game().toc().entriesForGroup(group);
        std::vector<const TocEntry*> all;
        for (const TocEntry& e : entries)
            all.push_back(&e);
        Each(all.size(), monitor, [&](usize i) { fn(*all[i]); });
    }

    void Products() {
        using Origin = D4WardrobeCatalog::Origin;
        std::mutex m;
        EachOf(SnoGroup::StoreProduct, [&](const TocEntry& e) {
            const auto p = d4::readStoreProduct(Game(), Meta(e));
            if (!p)
                return;
            Product product{Origin::Shop, e.name};
            switch (p->origin) {
            case 1:
                product.origin = Origin::Season;
                break;
            case 3:
                product.origin = Origin::Reliquary;
                break;
            case 4:
                product.origin = Origin::Expansion;
                break;
            case 5: // [inferred: what is left once the others are named]
                product.origin = Origin::Achievement;
                break;
            default:
                break;
            }
            std::lock_guard lock(m);
            for (const i32 id : {p->item, p->markingShape, p->jewelry, p->hairStyle, p->facialHair}) {
                if (id < 0)
                    continue;
                // Two products of one item: the same one whatever the threads did.
                const auto [it, fresh] = products.emplace(id, product);
                if (!fresh && product.file < it->second.file)
                    it->second = product;
            }
        });
    }

    void Types() {
        std::mutex m;
        EachOf(SnoGroup::ItemType, [&](const TocEntry& e) {
            if (const auto t = d4::readItemType(Game(), Meta(e))) {
                std::lock_guard lock(m);
                types.emplace(e.snoId, *t);
            }
        });
    }

    void Classes() {
        for (const TocEntry& e : Game().toc().entriesForGroup(SnoGroup::PlayerClass)) {
            if (Placeholder(e.name))
                continue;
            const auto pc = d4::readPlayerClass(Game(), Meta(e));
            if (!pc)
                continue;
            i32 number = -1;
            std::set<std::pair<u32, u32>> own;
            for (const i32 body : {pc->actorMale, pc->actorFemale}) {
                const TocEntry* a = body >= 0 ? Game().find(body) : nullptr;
                const auto actor = a ? d4::readActor(Game(), Meta(*a)) : std::nullopt;
                if (!actor)
                    continue;
                number = actor->playerClass;
                for (const auto& [app, infos] : actor->nameInfosPerAppearance)
                    for (const d4::NameInfo& n : infos)
                        if (n.type == 5)
                            own.emplace(n.slotHash, n.style);
            }
            if (number < 0 || number >= 8)
                continue;
            D4WardrobeCatalog::Class& c = out.classes_[static_cast<usize>(number)];
            c.snoId = e.snoId;
            c.file = e.name;
            c.name = Text("General", "PlayerClass" + e.name + "Male");
            c.nameFemale = Text("General", "PlayerClass" + e.name + "Female");
            if (c.name.empty())
                c.name = c.nameFemale = e.name;
            std::string_view crest = e.name;
            for (const auto& [name, image] : kCrestNames)
                if (name == e.name)
                    crest = image;
            c.crest = D4WardrobeCatalog::HandleOf("ClassIcon_" + std::string(crest));
            c.data = *pc;
            pieces[static_cast<usize>(number)] = std::move(own);
        }
    }

    void Items() {
        std::mutex m;
        EachOf(SnoGroup::Item, [&](const TocEntry& e) {
            if (Placeholder(e.name))
                return;
            const auto item = d4::readItem(Game(), Meta(e));
            const auto type = item ? types.find(item->itemType) : types.end();
            if (!item || type == types.end())
                return;
            D4WardrobeCatalog::Item it;
            for (const i32 s : type->second.bodySlots)
                it.slots |= s >= 0 && s < 64 ? 1ull << s : 0ull;
            it.slots &= kPlayerSlots | kMountSlots;
            if (!it.slots)
                return;
            it.snoId = e.snoId;
            it.file = e.name;
            it.type = item->itemType;
            it.classes = ClassBits(item->usableByClass);
            it.style = item->componentStyle;
            it.quality = item->magicType;
            it.transmog = item->transmog;
            it.classIcons = item->icons;
            it.icon = item->icon;
            it.model = item->actor;
            if (const TocEntry* a = item->actor >= 0 ? Game().find(item->actor) : nullptr) {
                if (const auto actor = d4::readActor(Game(), Meta(*a))) {
                    if (actor->appearance >= 0)
                        it.model = actor->appearance;
                    if (!it.icon && actor->item)
                        it.icon = actor->item->icon;
                    // A trophy names what it hangs by; without, it never draws.
                    if (it.slots >> d4slot::kTrophy & 1u && !(actor->item && actor->item->attachHardpoint.hash))
                        it.model = -1;
                }
            }
            it.name = Text("Item_" + e.name, "Name");
            const auto product = products.find(e.snoId);
            if (product != products.end()) {
                it.origin = product->second.origin;
                if (it.name.empty())
                    it.name = Text("StoreProduct_" + product->second.file, "Name");
            }
            if (PlaceholderText(it.name))
                return;
            std::lock_guard lock(m);
            out.items_.push_back(std::move(it));
        });
        std::sort(out.items_.begin(), out.items_.end(),
                  [](const auto& a, const auto& b) { return a.snoId < b.snoId; });
        for (u32 i = 0; i < out.items_.size(); ++i)
            out.itemAt_.emplace(out.items_[i].snoId, i);
    }

    // Which of two items stands for their look: the one the game lists it
    // under, then a cosmetic, then one with a name and an icon.
    bool Better(u32 a, u32 b, i32 playerClass) const {
        const auto rank = [&](u32 i) {
            const D4WardrobeCatalog::Item& it = out.items_[i];
            return std::tuple(it.transmog, products.contains(it.snoId), !it.name.empty(),
                              it.IconFor(playerClass, false) != 0);
        };
        const auto ra = rank(a), rb = rank(b);
        return ra != rb ? ra > rb : out.items_[a].snoId < out.items_[b].snoId;
    }

    void LooksAndSets() {
        for (usize c = 0; c < 8; ++c) {
            std::unordered_map<i32, std::map<u32, u32>> armour; // slot -> style -> item
            std::unordered_map<i32, std::map<i32, u32>> other;  // slot -> model -> item
            const auto keep = [&](auto& best, auto key, u32 i) {
                const auto [it, fresh] = best.emplace(key, i);
                if (!fresh && Better(i, it->second, static_cast<i32>(c)))
                    it->second = i;
            };
            for (u32 i = 0; i < out.items_.size(); ++i) {
                const D4WardrobeCatalog::Item& it = out.items_[i];
                if (!(it.classes >> c & 1u) || !(it.slots & kPlayerSlots))
                    continue;
                if (!Offered(it, static_cast<i32>(c)))
                    continue;
                for (i32 s = 0; s < 64; ++s) {
                    if (!((it.slots & kPlayerSlots) >> s & 1u))
                        continue;
                    const auto a = std::find(d4slot::kArmour.begin(), d4slot::kArmour.end(), s);
                    if (a == d4slot::kArmour.end()) {
                        if (it.model >= 0)
                            keep(other[s], it.model, i);
                        continue;
                    }
                    // Style 0 is the bare body's.
                    const u32 code = d4::hashLowerColon(kArmourCodes[a - d4slot::kArmour.begin()]);
                    if (it.style != 0 && pieces[c].contains({code, it.style}))
                        keep(armour[s], it.style, i);
                }
            }

            std::map<u32, D4WardrobeCatalog::Set> sets;
            for (usize a = 0; a < d4slot::kArmour.size(); ++a)
                for (const auto& [style, i] : armour[d4slot::kArmour[a]])
                    sets[style].items[a] = out.items_[i].snoId;
            std::map<u32, i32> setOf;
            for (auto& [style, set] : sets) {
                std::vector<std::string_view> names;
                for (const i32 id : set.items)
                    if (const auto* it = out.Find(id); it && !it->name.empty())
                        names.push_back(it->name);
                if (std::count(set.items.begin(), set.items.end(), -1) > 3)
                    continue;
                set.style = style;
                set.name = CommonStart(names);
                if (set.name.empty())
                    for (const usize a : {usize{1}, usize{0}, usize{2}, usize{3}, usize{4}})
                        if (const auto* it = out.Find(set.items[a]); it && set.name.empty())
                            set.name = it->name;
                // Pieces the game never names go by their file.
                for (const i32 id : set.items)
                    if (const auto* it = out.Find(id); it && set.name.empty())
                        set.name = it->file;
                setOf[style] = static_cast<i32>(out.sets_[c].size());
                out.sets_[c].push_back(set);
            }
            for (auto& [slot, best] : armour)
                for (const auto& [style, i] : best)
                    out.looks_[c][slot].push_back({i, setOf.contains(style) ? setOf[style] : -1});
            for (auto& [slot, best] : other) {
                std::vector<D4WardrobeCatalog::Look>& looks = out.looks_[c][slot];
                for (const auto& [model, i] : best)
                    looks.push_back({i, -1});
                std::sort(looks.begin(), looks.end(), [&](const auto& x, const auto& y) {
                    const auto &a = out.items_[x.item], &b = out.items_[y.item];
                    return std::tie(a.type, a.snoId) < std::tie(b.type, b.snoId);
                });
            }
        }
    }

    void Bodies() {
        const auto lists = d4::readCustomizationChoices(Game());
        using Body = D4WardrobeCatalog::Body;
        const std::vector<i32> none;
        const std::vector<i32>* order[D4WardrobeCatalog::kBodies] = {};
        if (lists) {
            const std::vector<i32>* const o[] = {&lists->faces,         &lists->hairStyles,    &lists->hairColors,
                                                 &lists->eyeColors,     &lists->facialHairs,   &lists->markingShapes,
                                                 &lists->markingColors, &lists->makeups,       &lists->jewelry};
            std::copy(std::begin(o), std::end(o), std::begin(order));
        }
        for (usize b = 0; b < D4WardrobeCatalog::kBodies; ++b) {
            const SnoGroup group = kBodyGroups[b];
            std::vector<D4WardrobeCatalog::Choice>& list = out.bodies_[b];
            std::mutex m;
            EachOf(group, [&](const TocEntry& e) {
                if (Placeholder(e.name))
                    return;
                D4WardrobeCatalog::Choice c;
                c.snoId = e.snoId;
                c.file = e.name;
                if (!ReadChoice(static_cast<Body>(b), Meta(e), c))
                    return;
                const std::string strings = std::string(sno::snoGroupName(group)) + "_" + e.name;
                c.name = Text(strings, "Name");
                c.nameFemale = Text(strings, "Name", 1);
                if (PlaceholderText(c.name))
                    return;
                if (const auto p = products.find(e.snoId); p != products.end())
                    c.origin = p->second.origin;
                std::lock_guard lock(m);
                Known(c.icons);
                list.push_back(std::move(c));
            });
            const std::vector<i32>& first = order[b] ? *order[b] : none;
            const auto place = [&](i32 id) { return std::find(first.begin(), first.end(), id) - first.begin(); };
            for (D4WardrobeCatalog::Choice& c : list)
                c.creation = place(c.snoId) < static_cast<std::ptrdiff_t>(first.size());
            // The game shows no choice that it neither offers nor names.
            std::erase_if(list, [](const auto& c) { return !c.creation && c.name.empty(); });
            std::sort(list.begin(), list.end(), [&](const auto& x, const auto& y) {
                const auto px = place(x.snoId), py = place(y.snoId);
                return px != py ? px < py : std::tie(x.name, x.snoId) < std::tie(y.name, y.snoId);
            });
        }
    }

    bool ReadChoice(D4WardrobeCatalog::Body body, std::shared_ptr<const SnoFile> file,
                    D4WardrobeCatalog::Choice& c) const {
        using Body = D4WardrobeCatalog::Body;
        if (!file)
            return false;
        switch (body) {
        case Body::HairColor:
            if (const auto h = d4::readHairColor(Game(), file)) {
                c.classes = ClassBits(h->usableByClass);
                c.swatches = 3;
                c.swatch = h->colors;
                return true;
            }
            return false;
        case Body::EyeColor:
            if (const auto e = d4::readEyeColor(Game(), file)) {
                c.classes = ClassBits(e->usableByClass);
                c.swatches = 1;
                c.swatch[0] = e->display;
                return true;
            }
            return false;
        case Body::Marking:
            if (const auto s = d4::readMarkingShape(Game(), file)) {
                if (s->classRestriction >= 0 && s->classRestriction < 8)
                    c.classes = static_cast<u8>(1u << s->classRestriction);
                c.icons.fill({s->icon, 0});
                c.defaultColor = s->defaultColor;
                return true;
            }
            return false;
        case Body::MarkingColor:
            if (const auto p = d4::readMarkingColor(Game(), file)) {
                c.swatches = 3;
                for (usize i = 0; i < 3; ++i)
                    c.swatch[i] = Srgb({p->look.paint[i].x, p->look.paint[i].y, p->look.paint[i].z});
                return true;
            }
            return false;
        case Body::Makeup:
            if (const auto k = d4::readMakeup(Game(), file)) {
                c.classes = ClassBits(k->usableByClass);
                c.icons.fill({k->icon, 0});
                return true;
            }
            return false;
        default:
            if (const auto k = d4::readCustomization(Game(), file)) {
                c.classes = k->classRestriction >= 0 && k->classRestriction < 8
                                ? static_cast<u8>(1u << k->classRestriction)
                                : ClassBits(k->usableByClass);
                c.icons = k->icons;
                return true;
            }
            return false;
        }
    }

    void Pigments() {
        std::mutex m;
        EachOf(SnoGroup::Dye, [&](const TocEntry& e) {
            const auto dye = Placeholder(e.name) ? std::nullopt : d4::readDye(Game(), Meta(e));
            if (!dye || dye->hidden)
                return;
            std::string name = Text("Dye_" + e.name, "Name");
            if (name.empty() || PlaceholderText(name))
                return;
            std::lock_guard lock(m);
            out.pigments_.push_back({e.snoId, std::move(name), dye->swatch});
        });
        std::sort(out.pigments_.begin(), out.pigments_.end(),
                  [](const auto& a, const auto& b) { return a.snoId < b.snoId; });
    }

    void Frames() {
        std::mutex m;
        EachOf(SnoGroup::Texture, [&](const TocEntry& e) {
            if (!e.name.starts_with("2D"))
                return;
            const auto file = Meta(e);
            const auto frames = file ? d4::readTextureFrames(*file) : std::vector<d4::TextureFrame>{};
            if (frames.empty())
                return;
            std::lock_guard lock(m);
            out.atlases_.emplace(e.snoId, e.name);
            for (const d4::TextureFrame& f : frames) {
                const D4WardrobeCatalog::Frame frame{e.snoId, f.u0, f.v0, f.u1, f.v1};
                // An image that two textures hold is the same in either.
                const auto [it, fresh] = out.frames_.emplace(f.handle, frame);
                if (!fresh && frame.texture < it->second.texture)
                    it->second = frame;
            }
        });
        // An image no atlas holds is none: the item shows its next one.
        for (D4WardrobeCatalog::Item& it : out.items_) {
            Known(it.icon);
            Known(it.classIcons);
        }
    }

    void Known(u32& handle) const {
        if (!out.FrameOf(handle))
            handle = 0;
    }
    void Known(std::array<d4::GenderIcon, 8>& icons) const {
        for (d4::GenderIcon& g : icons) {
            Known(g.male);
            Known(g.female);
        }
    }

    bool Run() {
        io::ProgressMonitor silent;
        io::ProgressMonitor& m = monitor ? *monitor : silent;
        m.Begin("Diablo IV wardrobe", 6);
        const auto step = [&](auto&& work) {
            work();
            m.Worked();
            return !m.Cancelled();
        };
        return step([&] { Products(); }) && step([&] { Types(), Classes(); }) && step([&] { Items(); }) &&
               step([&] { Frames(); }) && step([&] { LooksAndSets(); }) && step([&] { Bodies(), Pigments(); });
    }
};

std::shared_ptr<const D4WardrobeCatalog> D4WardrobeCatalog::Read(const Source& source, io::ProgressMonitor* monitor) {
    if (!source.game || !source.read)
        return nullptr;
    const std::shared_ptr<D4WardrobeCatalog> out(new D4WardrobeCatalog);
    if (!D4CatalogReader{source, monitor, *out}.Run())
        return nullptr;
    const bool any = std::any_of(out->classes_.begin(), out->classes_.end(), [](const Class& c) { return c.snoId >= 0; });
    return any ? out : nullptr;
}

u32 D4WardrobeCatalog::Item::IconFor(i32 playerClass, bool female) const {
    if (playerClass >= 0 && playerClass < 8)
        if (const u32 h = classIcons[static_cast<usize>(playerClass)].of(female))
            return h;
    if (icon)
        return icon;
    for (const d4::GenderIcon& g : classIcons)
        if (const u32 h = g.of(female))
            return h;
    return 0;
}

const D4WardrobeCatalog::Item* D4WardrobeCatalog::Find(i32 snoId) const {
    const auto it = itemAt_.find(snoId);
    return it == itemAt_.end() ? nullptr : &items_[it->second];
}

const std::vector<D4WardrobeCatalog::Look>& D4WardrobeCatalog::Looks(i32 playerClass, i32 bodySlot) const {
    static const std::vector<Look> none;
    if (playerClass < 0 || playerClass >= 8)
        return none;
    const auto& slots = looks_[static_cast<usize>(playerClass)];
    const auto it = slots.find(bodySlot);
    return it == slots.end() ? none : it->second;
}

std::vector<D4WardrobeCatalog::Look> D4WardrobeCatalog::MountLooks(const d4::Actor& mount, i32 bodySlot) const {
    std::set<u32> styles;
    if (bodySlot == d4slot::kBarding)
        for (const auto& [app, infos] : mount.nameInfosPerAppearance)
            for (const d4::NameInfo& n : infos)
                if (n.type == 5)
                    styles.insert(n.style);
    std::map<std::pair<u32, i32>, u32> best;
    for (u32 i = 0; i < items_.size(); ++i) {
        const Item& it = items_[i];
        if (!(it.slots >> bodySlot & 1u) || !Offered(it, -1))
            continue;
        std::pair<u32, i32> key{it.style, -1};
        if (bodySlot != d4slot::kBarding) {
            if (it.model < 0)
                continue;
            key = {0u, it.model};
        } else if (it.style == 0 || !styles.contains(it.style)) {
            continue;
        }
        const auto [at, fresh] = best.emplace(key, i);
        const Item& kept = items_[at->second];
        if (!fresh && std::tuple(it.transmog, !it.name.empty(), it.IconFor(-1, false) != 0) >
                          std::tuple(kept.transmog, !kept.name.empty(), kept.IconFor(-1, false) != 0))
            at->second = i;
    }
    std::vector<Look> out;
    for (const auto& [key, i] : best)
        out.push_back({i, -1});
    return out;
}

i32 D4WardrobeCatalog::LookOf(const std::vector<Look>& looks, i32 bodySlot, i32 item) const {
    const Item* worn = Find(item);
    if (!worn)
        return -1;
    const bool byStyle = bodySlot == d4slot::kBarding || std::find(d4slot::kArmour.begin(), d4slot::kArmour.end(),
                                                                   bodySlot) != d4slot::kArmour.end();
    for (usize l = 0; l < looks.size(); ++l) {
        const Item& it = items_[looks[l].item];
        if (byStyle ? it.style == worn->style : it.model == worn->model)
            return static_cast<i32>(l);
    }
    return -1;
}

const std::vector<D4WardrobeCatalog::Set>& D4WardrobeCatalog::Sets(i32 playerClass) const {
    static const std::vector<Set> none;
    return playerClass >= 0 && playerClass < 8 ? sets_[static_cast<usize>(playerClass)] : none;
}

const D4WardrobeCatalog::Choice* D4WardrobeCatalog::FindChoice(Body body, i32 snoId) const {
    const std::vector<Choice>& list = Choices(body);
    const auto it = std::find_if(list.begin(), list.end(), [&](const Choice& c) { return c.snoId == snoId; });
    return it == list.end() ? nullptr : &*it;
}

const D4WardrobeCatalog::Frame* D4WardrobeCatalog::FrameOf(u32 handle) const {
    const auto it = handle ? frames_.find(handle) : frames_.end();
    return it == frames_.end() ? nullptr : &it->second;
}

const std::string& D4WardrobeCatalog::AtlasName(i32 texture) const {
    static const std::string none;
    const auto it = atlases_.find(texture);
    return it == atlases_.end() ? none : it->second;
}

u32 D4WardrobeCatalog::HandleOf(std::string_view imageName) {
    return d4::hashTypeName(imageName);
}

bool D4WardrobeCatalog::Matches(const Item& item, std::string_view setName, std::string_view search) {
    const std::u32string want = Folded(search);
    for (const std::string_view text : {std::string_view(item.name), setName, std::string_view(item.file)})
        if (Folded(text).find(want) != std::u32string::npos)
            return true;
    return false;
}

std::string_view D4LocaleOf(std::string_view languageCode) {
    constexpr std::pair<std::string_view, std::string_view> kLocales[] = {
        {"en", "enUS"},    {"es", "esES"}, {"de", "deDE"}, {"fr", "frFR"},      {"it", "itIT"}, {"pt-br", "ptBR"},
        {"ru", "ruRU"},    {"zh", "zhCN"}, {"zh-hant", "zhTW"}, {"ja", "jaJP"}, {"ko", "koKR"}, {"pl", "plPL"},
        {"tr", "trTR"},
    };
    for (const auto& [code, locale] : kLocales)
        if (code == languageCode)
            return locale;
    return {};
}

} // namespace whiteout::flakes
