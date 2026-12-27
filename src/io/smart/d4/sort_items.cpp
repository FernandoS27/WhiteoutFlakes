#if WDX_ENABLE_D4

// What a character wears, carries and picks up. The pieces of a player's armor say
// class, sex and number in their names, so those come first. Everything else goes by
// the items that lie on the ground as its actors: many share a model, and the best of
// them names it.

#include "io/smart/d4/d4_part.h"
#include "io/smart/d4/items_names.h"
#include "io/smart/d4/items_shop.h"
#include "io/smart/name_pattern.h"

#include <algorithm>
#include <array>
#include <iterator>
#include <map>
#include <optional>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace whiteout::flakes::io::d4::smart {

namespace {

using Letters = NamePattern::Letters;
using Levels = std::vector<std::string>;
using Looks = std::vector<Row::Look>;
using Entry = ItemShop::Entry;

/// A model that more names than this share is a stand-in: none of them finds it.
constexpr usize kManyNames = 15;

struct Model {
    i32 id = -1;
    std::string_view name;
    std::string low; ///< The name in small letters.
    bool done = false;
    std::vector<u32> parts; ///< Models that are a part of it, as indices.
};

/// `barM_stor013_trs_b`
struct Piece {
    std::string classCode;
    u32 style = 0;
    std::string kind; ///< `stor`
    usize slot = 0;
    bool female = false;
    std::string variant; ///< `b`

    static std::optional<Piece> Of(std::string_view name) {
        static const NamePattern piece(
            R"(^(bar|dru|nec|rog|sor|spi|pal|war)([mf])_([a-z]+)(\d+)_(?:[ab]_)?(hlm|trs|glv|leg|bts)(?:_([ab]))?$)",
            Letters::AnyCase);
        const auto match = piece.FindAtStart(name);
        if (!match)
            return std::nullopt;
        const std::string code = Lower((*match)[5]);
        usize slot = 0;
        while (kGearSlots[slot].code != code)
            ++slot;
        const bool female = Lower((*match)[2]) == "f";
        return Piece{Lower((*match)[1]),      NumberIn((*match)[4]), Lower((*match)[3]), slot, female,
                     std::string((*match)[6])};
    }
};

struct Wearable {
    bool female = false;
    std::string variant;
    u32 model = 0;
};
using LookKey = std::pair<std::string, u32>; ///< The code of a class and a number.
struct Outfit {
    std::string kind;
    std::array<std::vector<Wearable>, kSlotCount> pieces;
    std::array<std::vector<u32>, kSlotCount> items; ///< All that look like it when they are worn.
};

/// What the items of a model make of it.
struct Finds {
    std::vector<u32> items; ///< The one that names it best first.
    Tally<std::string_view> types;
    const Entry* best = nullptr; ///< The first, when it has a name.
    std::vector<std::string> names;
    std::vector<std::string> words; ///< The names, unless there are too many.
};

struct FishModel {
    u32 model = 0;
    std::string title;
    std::vector<std::string> names;
    bool junk = false;
};
struct SmallModel {
    u32 model = 0;
    std::string_view type;
    std::vector<std::string> names;
    std::string own; ///< The name of the item that is called like the model.
};

/// Lists by a key, in the order the keys came.
template <typename T>
class Groups {
public:
    std::vector<T>& operator[](const std::string& key) {
        const auto [it, fresh] = at_.try_emplace(key, all.size());
        if (fresh)
            all.emplace_back(key, std::vector<T>());
        return all[it->second].second;
    }
    std::vector<std::pair<std::string, std::vector<T>>> all;

private:
    std::unordered_map<std::string, usize> at_;
};

bool Has(std::string_view text, std::string_view word) {
    return text.find(word) != std::string_view::npos;
}
bool Contains(const std::vector<std::string>& words, std::string_view word) {
    return std::find(words.begin(), words.end(), word) != words.end();
}
std::string_view NameOfClass(std::string_view code) {
    const std::string_view name = ClassOfCode(code);
    return name.empty() ? "All classes" : name;
}

class ItemRows {
public:
    ItemRows(const Records& records, std::vector<Row>& out)
        : r_(records), shop_(records), out_(out), first_(out.size()) {}

    void Run() {
        for (const sno::TocEntry& entry : r_.All(SnoGroup::Appearance))
            if (r_.OwnerOf(entry.snoId) == Area::Items) {
                at_.emplace(entry.snoId, static_cast<u32>(models_.size()));
                models_.push_back({entry.snoId, entry.name, Lower(entry.name), false, {}});
            }
        for (u32 i = 0; i < models_.size(); ++i)
            byName_[models_[i].low] = i;
        PutPlaceholders();
        PutGear();
        PutBodies();
        FindParts();
        std::vector<u32> left;
        for (u32 i = 0; i < models_.size(); ++i)
            if (!models_[i].done)
                left.push_back(i);
        std::vector<Finds> finds(left.size());
        InParallel(left.size(), [&](usize i) { finds[i] = Find(models_[left[i]]); });
        for (usize i = 0; i < left.size(); ++i)
            Sort(left[i], finds[i]);
        PutFish();
        PutSmall();
        TellApart();
        for (usize i = first_; i < out_.size(); ++i) {
            std::unordered_set<i32> seen;
            std::erase_if(out_[i].looks, [&](const Row::Look& look) { return !seen.insert(look.id).second; });
        }
    }

private:
    // --- Rows. A reference to one is good until the next is put.

    Row& Put(u32 model, Levels levels, std::string_view heading, const std::string& title, std::string_view note = {},
             Looks looks = {}, const std::vector<std::string>& words = {}) {
        Row& row = out_.emplace_back();
        row.area = Area::Items;
        row.id = models_[model].id;
        row.levels = std::move(levels);
        row.heading = heading;
        row.title = title;
        if (note != title)
            row.note = note;
        row.looks = std::move(looks);
        std::unordered_set<std::string_view> seen{"", title, note};
        for (const std::string& word : words)
            if (seen.insert(word).second)
                row.words.push_back(word);
        return row;
    }

    void AddActors(Looks& out, u32 model) const {
        for (const u32 i : r_.Drawers(models_[model].id)) {
            const i32 id = r_.Actors()[i].id;
            out.push_back({id, std::string(r_.Name(id))});
        }
    }
    void AddParts(Looks& out, u32 model) const {
        for (const u32 part : models_[model].parts) {
            out.push_back({models_[part].id, std::string(models_[part].name)});
            AddActors(out, part);
            AddParts(out, part);
        }
    }
    Looks LooksOf(u32 model) const {
        Looks out;
        AddActors(out, model);
        AddParts(out, model);
        return out;
    }

    void PutPlaceholders() {
        for (u32 i = 0; i < models_.size(); ++i) {
            Model& model = models_[i];
            if (model.name.find_first_not_of(' ') == std::string_view::npos)
                Put(i, {"Placeholders", "Encrypted names"}, {}, "Encrypted item " + std::to_string(model.id));
            else if (IsTestModel(model.name))
                Put(i, {"Placeholders", "Tests"}, {}, TitleOfFile(model.name), {}, LooksOf(i));
            else
                continue;
            model.done = true;
        }
    }

    // --- Armor: one row for the outfit of a class, or for each piece where the
    //     pieces of a number have nothing to do with each other.

    void PutGear() {
        std::map<LookKey, Outfit> outfits;
        for (u32 i = 0; i < models_.size(); ++i)
            if (!models_[i].done)
                if (auto piece = Piece::Of(models_[i].name)) {
                    Outfit& outfit = outfits[{piece->classCode, piece->style}];
                    outfit.kind = piece->kind;
                    outfit.pieces[piece->slot].push_back({piece->female, piece->variant, i});
                    models_[i].done = true;
                }
        for (auto& [key, outfit] : outfits)
            for (auto& all : outfit.pieces)
                std::sort(all.begin(), all.end(), [&](const Wearable& a, const Wearable& b) {
                    return std::tie(a.female, a.variant, models_[a.model].id) <
                           std::tie(b.female, b.variant, models_[b.model].id);
                });
        for (u32 i = 0; i < shop_.All().size(); ++i) {
            const Entry& entry = shop_[i];
            if (entry.slot == kSlotCount)
                continue;
            for (const char* code : {"bar", "dru", "nec", "pal", "rog", "sor", "spi", "war"})
                if (entry.onlyClass.empty() || entry.onlyClass == code)
                    if (const auto it = outfits.find({code, entry.item->style}); it != outfits.end())
                        it->second.items[entry.slot].push_back(i);
        }
        for (const auto& [key, outfit] : outfits) {
            std::unordered_set<std::string_view> titles;
            std::array<const Entry*, kSlotCount> best{};
            std::vector<usize> slots;
            for (usize slot = 0; slot < kSlotCount; ++slot) {
                if (outfit.pieces[slot].empty())
                    continue;
                slots.push_back(slot);
                std::vector<u32> items = outfit.items[slot];
                shop_.SortFor(items, {});
                best[slot] = items.empty() ? nullptr : &shop_[items[0]];
                const auto named = std::find_if(items.begin(), items.end(), [&](u32 i) { return shop_[i].Names(); });
                if (named != items.end())
                    titles.insert(shop_[*named].title);
            }
            // These two numbers are shared by things that have nothing in common,
            // unless one name covers them.
            const bool loose = outfit.kind == "uniq" || outfit.kind == "gnrc";
            if (slots.size() >= kOutfitPieces && (!loose || titles.size() == 1))
                PutPieces(key, outfit, best, slots);
            else
                for (const usize slot : slots)
                    PutPieces(key, outfit, best, std::span<const usize>(&slot, 1));
        }
    }

    /// @p firsts are the items that name the pieces of each slot best.
    void PutPieces(const LookKey& key, const Outfit& outfit, std::span<const Entry* const> firsts,
                   std::span<const usize> slots) {
        const std::string className(ClassOfCode(key.first)), number = std::to_string(key.second);
        const std::string model = outfit.kind + number;
        Looks looks;
        std::vector<const Entry*> best;
        std::vector<std::string> words;
        std::vector<u32> all;
        for (const usize slot : slots) {
            const Entry* const first = firsts[slot];
            for (const Wearable& piece : outfit.pieces[slot]) {
                std::string label = std::string(kGearSlots[slot].name) + (piece.female ? ", female" : ", male");
                if (!piece.variant.empty())
                    label += ' ' + piece.variant;
                if (first && !first->title.empty())
                    label += ": " + first->title;
                looks.push_back({models_[piece.model].id, std::move(label)});
            }
            // A stand-in is one that every class shares.
            if (first && first->Names())
                best.push_back(first);
            for (std::string& name : shop_.NamesOf(outfit.items[slot]))
                words.push_back(std::move(name));
            all.insert(all.end(), outfit.items[slot].begin(), outfit.items[slot].end());
        }
        for (const usize slot : slots)
            for (const Wearable& piece : outfit.pieces[slot])
                AddActors(looks, piece.model);

        std::vector<const Entry*> sold;
        std::copy_if(best.begin(), best.end(), std::back_inserter(sold), [](const Entry* e) { return e->product; });
        const ItemShop::Bundle* bundle = shop_.BundleOf(key.first, key.second);
        std::string title, note;
        if (slots.size() > 1 && bundle) {
            title = WithoutClass(bundle->title, className);
            if (!sold.empty())
                note = sold[0]->series;
        } else if (!best.empty())
            title = best[0]->title;
        else if (!all.empty() &&
                 std::all_of(all.begin(), all.end(), [&](u32 i) { return !SeasonCode(shop_[i].item->name).empty(); })) {
            title = shop_.SeasonOfName(shop_[all[0]].item->name);
            if (title.empty())
                title = "Armor " + number;
        } else
            title = (outfit.kind == "pvpa"   ? "PvP armor "
                     : outfit.kind == "uniq" ? "Unique armor "
                                             : "Armor ") +
                    number;
        if (slots.size() == 1)
            note = kGearSlots[slots[0]].name;

        Tally<std::string_view> sources;
        for (const Entry* entry : best)
            sources.Add(ItemShop::SourceOf(entry, model));
        std::string_view heading = best.empty() ? ItemShop::SourceOf(nullptr, model) : sources.Most();
        if (best.empty() && shop_.IsSeason(title))
            heading = "Seasons";
        for (const Entry* entry : sold)
            words.push_back(entry->series);
        if (bundle)
            words.push_back(bundle->title);
        const u32 first = outfit.pieces[slots[0]][0].model;
        // What is a part of any piece goes to the first model of the row.
        for (const usize slot : slots)
            for (const Wearable& piece : outfit.pieces[slot]) {
                const std::string_view name = models_[piece.model].name;
                outfitOf_[Lower(name.substr(0, 4)) + '_' + PieceNumber(name)] = first;
            }
        Put(first, {"Items", "Armor", className}, heading, title, note, std::move(looks), words).dressed =
            DressedIn(outfit, className, firsts, slots);
    }

    /// The man and the woman of the class in those pieces, by an item of each.
    std::vector<Row::Dressed> DressedIn(const Outfit& outfit, std::string_view className,
                                        std::span<const Entry* const> firsts, std::span<const usize> slots) const {
        std::vector<Row::Dressed> out;
        const std::array<i32, 2> actors = r_.PlayerActors(className);
        for (const bool female : {false, true}) {
            std::string worn;
            i32 first = -1;
            for (const usize slot : slots) {
                const auto& pieces = outfit.pieces[slot];
                const auto piece = std::find_if(pieces.begin(), pieces.end(),
                                                [&](const Wearable& each) { return each.female == female; });
                if (!firsts[slot] || piece == pieces.end())
                    continue;
                if (first < 0)
                    first = models_[piece->model].id;
                worn += (worn.empty() ? "" : ",") + std::string(kGearSlots[slot].worn) + ':' +
                        std::string(firsts[slot]->item->name);
            }
            if (first >= 0 && actors[female] >= 0)
                out.push_back({first, actors[female], female ? "Dressed, female" : "Dressed, male", std::move(worn)});
        }
        return out;
    }

    /// `stor013` of `barM_stor013_trs`
    static std::string PieceNumber(std::string_view name) {
        static const NamePattern number(R"(^[a-z]+_([a-z]+\d+)_)", Letters::AnyCase);
        const auto match = number.Find(name);
        return match ? Lower((*match)[1]) : std::string();
    }

    /// `Dark Wanderer` for `Dark Wanderer Rogue Armor`: the folder says the class.
    static std::string WithoutClass(std::string_view title, const std::string& className) {
        if (title.starts_with(className + ' ')) {
            const std::string_view rest = title.substr(className.size() + 1);
            if (rest.ends_with(" Armor") || rest.ends_with(" Set"))
                title = rest;
        }
        for (const char* kind : {"Armor", "Equipment", "Set"})
            if (const std::string end = ' ' + className + ' ' + kind; title.ends_with(end))
                return std::string(title.substr(0, title.size() - end.size()));
        return std::string(title);
    }

    // --- Hair, beards, faces and jewelry are the player's own.

    void PutBodies() {
        static const NamePattern body(R"(^(?:(bar|dru|nec|rog|sor|spi|pal|war)([mf])_([hbp])(\d+)|)"
                                      R"(jwl(\d+)_(bar|dru|nec|rog|sor|spi|pal|war)([mf]))$)",
                                      Letters::AnyCase);
        // Each class has another by this number.
        constexpr u32 kOwnStyle = 9;
        // What it is, whose, and its number.
        using Key = std::tuple<std::string_view, std::string, u32>;
        std::map<Key, std::string> titles;
        for (const BodyStyle& style : r_.BodyStyles()) {
            const bool jewel = style.group == SnoGroup::Jewelry, hair = style.group == SnoGroup::HairStyle;
            const std::string_view list = jewel ? "Jewelry_" : hair ? "HairStyle_" : "FacialHair_";
            const std::string_view kind = jewel ? "Jewelry" : hair ? "Hair" : "Beards";
            const std::string_view title = r_.Title(list, style.name);
            if (title.empty())
                continue;
            const bool own = style.style == kOwnStyle && !jewel;
            const std::string who(own ? ClassInWords(NameWords(style.name)) : std::string_view());
            titles[{kind, who, style.style}] = title;
        }
        std::map<Key, std::vector<std::tuple<std::string, bool, i32>>> bodies;
        for (Model& model : models_) {
            const auto match = model.done ? std::nullopt : body.FindAtStart(model.name);
            if (!match)
                continue;
            model.done = true;
            const bool jewel = match->Has(5);
            const std::string who = Lower((*match)[jewel ? 6 : 1]);
            const bool female = Lower((*match)[jewel ? 7 : 2]) == "f";
            const u32 number = NumberIn((*match)[jewel ? 5 : 4]);
            const char letter = jewel ? 'j' : Lower((*match)[3])[0];
            const bool own = letter == 'p' || (!jewel && number == kOwnStyle);
            const std::string_view kind = jewel           ? "Jewelry"
                                          : letter == 'h' ? "Hair"
                                          : letter == 'b' ? "Beards"
                                                          : "Faces";
            bodies[{kind, own ? who : std::string(), number}].emplace_back(who, female, model.id);
        }
        for (auto& [key, all] : bodies) {
            const auto& [kind, who, number] = key;
            const bool face = kind == "Faces";
            std::sort(all.begin(), all.end());
            std::string title;
            if (const auto it = titles.find(key); it != titles.end())
                title = it->second;
            else if (face)
                title = std::string(ClassOfCode(who)) + ", face " + std::to_string(number + 1);
            else
                title = std::string(kind == "Beards" ? "Beard" : kind) + ' ' + std::to_string(number);
            Looks looks;
            for (const auto& [code, female, id] : all)
                looks.push_back({id, std::string(ClassOfCode(code)) + (female ? ", female" : ", male")});
            Put(at_.at(looks[0].id), {"Characters", "Player classes"}, kind, title,
                face ? std::string_view() : ClassOfCode(who), looks)
                .give = Area::Creatures;
        }
    }

    /// Models that are a part of another: `sword_uniq17_dissolve`, `item_axe_base01_flippy`.
    void FindParts() {
        static const NamePattern lying("^item_(.+)_flippy$"), twoHands("2h"), sorcerers("offhandsorc");
        static const NamePattern numbered(R"((base|stor|uniq|crft|chal|lunar|hibernal)\d+)");
        const auto named = [&](const std::string& name) {
            const auto it = byName_.find(name);
            return it == byName_.end() ? kNone : it->second;
        };
        for (u32 i = 0; i < models_.size(); ++i) {
            const std::string& low = models_[i].low;
            if (models_[i].done)
                continue;
            u32 parent = kNone;
            if (const auto match = lying.Find(low))
                parent = named(sorcerers.Replace(twoHands.Replace((*match)[1], "twohand"), "offhandssorc"));
            if (parent == kNone && numbered.In(low))
                for (usize cut = low.rfind('_'); cut != std::string::npos && cut > 3 && parent == kNone;
                     cut = low.rfind('_', cut - 1)) {
                    const std::string start = low.substr(0, cut);
                    if (start.find_first_of("0123456789") != std::string::npos)
                        parent = named(start);
                    if (const auto it = outfitOf_.find(start); parent == kNone && it != outfitOf_.end())
                        parent = it->second;
                }
            if (parent == kNone || parent == i)
                continue;
            models_[parent].parts.push_back(i);
            models_[i].done = true;
        }
        for (usize i = first_; i < out_.size(); ++i)
            AddParts(out_[i].looks, at_.at(out_[i].id));
    }

    // --- What has items of its own.

    static std::optional<NamePattern::Match> Barding(std::string_view name) {
        static const NamePattern barding(R"(^mnt_ar?mor(\d+)_(horse|cat))", Letters::AnyCase);
        return barding.FindAtStart(name);
    }

    Finds Find(const Model& model) const {
        Finds finds;
        for (const u32 i : r_.Drawers(model.id)) {
            const auto items = shop_.LyingAs(r_.Actors()[i].id);
            finds.items.insert(finds.items.end(), items.begin(), items.end());
        }
        // The armor of a mount is known by its number: no actor of it is an item's.
        if (const auto match = Barding(model.name); match && finds.items.empty()) {
            const std::string_view type = Lower((*match)[2]) == "horse" ? "HorseArmor" : "CatArmor";
            const u32 number = NumberIn((*match)[1]);
            for (u32 i = 0; i < shop_.All().size(); ++i)
                if (shop_[i].type == type &&
                    (shop_[i].item->style == number || Lower(shop_[i].item->name) == model.low))
                    finds.items.push_back(i);
        }
        shop_.SortFor(finds.items, CoreName(model.name));
        finds.items.erase(std::unique(finds.items.begin(), finds.items.end()), finds.items.end());
        for (const u32 i : finds.items)
            finds.types.Add(shop_[i].type);
        if (!finds.items.empty() && !shop_[finds.items[0]].title.empty())
            finds.best = &shop_[finds.items[0]];
        finds.names = shop_.NamesOf(finds.items);
        if (finds.names.size() <= kManyNames)
            finds.words = finds.names;
        if (finds.best && finds.best->product)
            finds.words.push_back(finds.best->series);
        return finds;
    }

    void Sort(u32 index, const Finds& finds) {
        static const NamePattern mountTrophy(R"(mnt_\w+_trophy)"), back("(?:trophy|back)_([a-z]{3})");
        const Model& model = models_[index];
        const std::string& low = model.low;
        const std::string_view note = finds.best ? std::string_view(finds.best->series) : std::string_view();
        const std::string title = finds.best ? finds.best->title : TitleOfFile(model.name);
        if (const auto match = Barding(model.name)) {
            const std::string kind = Capital(Lower((*match)[2])) + " armor";
            Put(index, {"Items", "Mount gear", kind}, ItemShop::SourceOf(finds.best, model.name),
                finds.best ? title : kind + ' ' + std::to_string(NumberIn((*match)[1])), note, LooksOf(index),
                finds.words);
            return;
        }
        const bool mount = low.starts_with("mnt_");
        if ((mount && finds.types.Of("Trophy") > 0) || mountTrophy.Starts(low)) {
            Put(index, {"Items", "Mount gear", "Trophies"}, ItemShop::SourceOf(finds.best, model.name), title, note,
                LooksOf(index), finds.words);
            return;
        }
        if (finds.types.Of("CosmeticBack") > 0 || low.starts_with("trophy_")) {
            const auto match = back.FindAtStart(low);
            Put(index, {"Items", "Back trophies"}, NameOfClass(match ? (*match)[1] : std::string_view()), title, note,
                LooksOf(index), finds.words);
            return;
        }
        if (mount) {
            Put(index, {"Mounts"}, {}, TitleOfFile(model.name), {}, LooksOf(index)).give = Area::Creatures;
            return;
        }
        if (IsEffectModel(model.name)) {
            Put(index, {}, {}, TitleOfFile(model.name), {}, LooksOf(index),
                finds.words.size() < 4 ? finds.words : std::vector<std::string>())
                .give = Area::Effects;
            return;
        }
        if (Weapon(index, finds))
            return;
        if (!finds.items.empty() && (finds.types.Most() == "Fish" || Has(low, "fish"))) {
            AddFish(index, finds);
            return;
        }
        if (IsPropModel(model.name) && !Has(low, "flippy") && !low.starts_with("generic_rune")) {
            Put(index, {}, {}, TitleOfFile(model.name),
                finds.best && finds.names.size() == 1 ? std::string_view(title) : std::string_view(), LooksOf(index),
                finds.words)
                .give = Area::World;
            return;
        }
        AddSmall(index, finds);
    }

    bool Weapon(u32 index, const Finds& finds) {
        static const NamePattern plain(
            "^(item_|itm_wpn_)?(sword|axe|mace|dagger|wand|flail|scythe|shield|twohand|offhand)");
        static const NamePattern number(R"((base|stor|uniq|crft)\d+)");
        const Model& model = models_[index];
        std::string_view ofType, kind = WeaponOfName(model.name);
        for (const auto& [type, count] : finds.types.All())
            if (const std::string_view weapon = WeaponOfType(type);
                ofType.empty() || (!weapon.empty() && weapon < ofType))
                ofType = weapon;
        const bool begins = plain.Starts(model.low), somebodys = IsSomebodys(model.name);
        const bool byType = !ofType.empty() && (!kind.empty() || !model.low.starts_with("flippy"));
        if (!byType && (kind.empty() || !(finds.items.empty() || begins || somebodys)))
            return false;
        if (kind.empty())
            kind = ofType;
        const bool carried = (somebodys && !model.low.starts_with("s15_item")) || finds.items.empty();
        std::string title, note = finds.best ? finds.best->series : std::string();
        if (somebodys || !finds.best)
            title = TitleOfFile(somebodys || !begins ? number.Replace(model.name, "") : model.name);
        else {
            title = finds.best->title;
            // A unique that looks like a plain one.
            if (!finds.best->Unique() && note.empty())
                for (const u32 i : finds.items)
                    if (shop_[i].Unique() && shop_[i].Names()) {
                        note = "also " + shop_[i].title;
                        break;
                    }
        }
        if (title.empty())
            title = TitleOfFile(model.name);
        Put(index, {"Items", "Weapons", std::string(kind)},
            carried ? std::string_view("Characters and monsters") : ItemShop::SourceOf(finds.best, model.name), title,
            note, LooksOf(index), finds.words);
        return true;
    }

    /// `Item_Fish_Scos_River_01`: the fish of one water are a row.
    void AddFish(u32 index, const Finds& finds) {
        const Model& model = models_[index];
        const auto own = std::find_if(finds.items.begin(), finds.items.end(),
                                      [&](u32 i) { return Has(shop_[i].item->name, "_Fish_"); });
        const Entry& entry = shop_[own == finds.items.end() ? finds.items[0] : *own];
        const std::vector<std::string_view> words = SplitAt(entry.item->name, "_");
        std::string water(model.name);
        if (words.size() > 4 && words[2] != "AddOn" && words[2] != "Junk" && words[2] != "Generic")
            water = words[2];
        fish_[water].push_back({index, entry.title.empty() ? TitleOfFile(model.name) : entry.title, finds.names,
                                !model.low.starts_with("fishing")});
    }

    void PutFish() {
        for (auto& [water, all] : fish_.all) {
            std::stable_sort(all.begin(), all.end(), [](const FishModel& a, const FishModel& b) {
                return std::tuple(LettersIn(a.title), std::string_view(a.title)) <
                       std::tuple(LettersIn(b.title), std::string_view(b.title));
            });
            Looks looks;
            std::vector<std::string> words;
            if (all.size() > 1)
                for (const FishModel& each : all)
                    looks.push_back({models_[each.model].id, each.title});
            for (const FishModel& each : all) {
                AddActors(looks, each.model);
                words.insert(words.end(), each.names.begin(), each.names.end());
            }
            Put(all[0].model, {"Items", "Fish"}, all[0].junk ? "Junk" : "Fish", all[0].title,
                all.size() > 1 ? TitleOfFile(water) : std::string(), std::move(looks), words);
        }
    }

    // --- Small things: one row for the sizes, grades, colours and numbers of one.

    void AddSmall(u32 index, const Finds& finds) {
        const Model& model = models_[index];
        const std::string core = CoreName(model.name);
        const auto same =
            std::find_if(finds.items.begin(), finds.items.end(), [&](u32 i) { return shop_[i].core == core; });
        std::string stem;
        if (same == finds.items.end() || !model.low.starts_with("qst_template")) {
            if (const std::string_view season = SeasonCode(model.name); !season.empty())
                stem = std::string(season) + ' ';
            bool first = true;
            for (const std::string& word : SmallNameWords(WithoutAge(model.name))) {
                if (IsGrade(word) || (IsJunkWord(word) && word != "herb") || IsDigits(word))
                    continue;
                if (!std::exchange(first, false))
                    stem += ' ';
                stem += word;
            }
        }
        if (stem.empty())
            stem = model.low;
        small_[stem].push_back({index, finds.items.empty() ? std::string_view() : finds.types.Most(), finds.names,
                                same == finds.items.end() ? std::string() : shop_[*same].title});
    }

    static std::string_view HeadingOf(const Model& model, std::string_view type) {
        const std::vector<std::string> words = SmallNameWords(model.name);
        const auto any = [&](std::initializer_list<std::string_view> of) {
            return std::any_of(of.begin(), of.end(), [&](std::string_view word) { return Contains(words, word); });
        };
        const auto either = [](std::initializer_list<std::string_view> of) {
            return *std::find_if(of.begin(), of.end(), [](std::string_view heading) { return !heading.empty(); });
        };
        const std::string_view byWord = HeadingOfWords(words), byType = HeadingOfType(type);
        if (IsGroundType(type))
            return "Gear on the ground";
        if (model.low.starts_with("emote"))
            return "Emote props";
        if (any({"template"}) || type == "Quest" || type == "InstanceQuest" || type == "Lorebook")
            return either({byWord, byType, "Trinkets and relics"});
        if (any({"elixirs", "elixir"}))
            return "Potions and elixirs";
        if (any({"splinter", "evil"}))
            return "Season items";
        if (any({"sigil", "compass"}))
            return "Keys and sigils";
        if (any({"bag", "coinbag"}))
            return "Caches and bags";
        if (IsSeasonType(type))
            return any({"gem"}) ? "Gems" : any({"sigil", "key"}) ? "Keys and sigils" : "Season items";
        return type.empty() ? either({byWord, "Trinkets and relics"}) : either({byType, byWord, "Season items"});
    }

    void PutSmall() {
        for (auto& [stem, all] : small_.all) {
            std::stable_sort(all.begin(), all.end(), [&](const SmallModel& a, const SmallModel& b) {
                return models_[a.model].name < models_[b.model].name;
            });
            const SmallModel& first = all[0];
            const Model& model = models_[first.model];
            std::vector<std::string> names;
            std::unordered_set<std::string_view> seen;
            for (const SmallModel& each : all)
                for (const std::string& name : each.names)
                    if (seen.insert(name).second)
                        names.push_back(name);
            const std::string_view heading = HeadingOf(model, first.type);
            const std::string title = SmallTitle(all, names, heading);
            Looks looks;
            if (all.size() > 1)
                for (const SmallModel& each : all)
                    looks.push_back({models_[each.model].id, !each.own.empty() ? each.own
                                                             : each.names.size() == 1 && names.size() > 1
                                                                 ? each.names[0]
                                                                 : TitleOfFile(models_[each.model].name)});
            for (const SmallModel& each : all) {
                AddActors(looks, each.model);
                AddParts(looks, each.model);
            }
            std::string note(shop_.SeasonOfName(model.name));
            if (names.size() == 1 && names[0] != title)
                note += (note.empty() ? "" : "; ") + names[0];
            Put(first.model, {"Items", IsQuestHeading(heading) ? "Quest items" : "Materials and consumables"}, heading,
                title, note, std::move(looks), names.size() <= kManyNames ? names : std::vector<std::string>());
        }
    }

    std::string SmallTitle(const std::vector<SmallModel>& all, const std::vector<std::string>& names,
                           std::string_view heading) const {
        static const NamePattern shared("generic_(rune|charm)");
        const Model& model = models_[all[0].model];
        const std::string& own = all[0].own;
        if (all.size() == 1 && !own.empty())
            return Has(model.low, "_keys_") && !Has(Lower(own), "key") ? "Key: " + own : own;
        std::string file = WithoutAge(model.name);
        if (all.size() > 1) {
            std::vector<std::string_view> words;
            for (usize from = 0; from <= file.size();) {
                const usize end = std::min(file.find('_', from), file.size());
                if (const std::string_view word = std::string_view(file).substr(from, end - from);
                    !IsGrade(Lower(word)))
                    words.push_back(word);
                from = end + 1;
            }
            file = Join(words, "_");
        }
        file = TitleOfFile(file);
        // All runes share one model, and all gold.
        if (heading == "Gear on the ground" || all[0].type == "Gold" || model.low.starts_with("icons_") ||
            shared.Starts(model.low))
            return file;
        if (names.size() == 1)
            return names[0];
        // The name that the file's own words repeat.
        const std::string said = Fold(model.name);
        const std::string* longest = nullptr;
        for (const std::string& name : names) {
            const std::vector<std::string> words = LongWords(name);
            if (std::all_of(words.begin(), words.end(), [&](const std::string& word) { return Has(said, word); }) &&
                (!longest || LettersIn(name) > LettersIn(*longest)))
                longest = &name;
        }
        return longest ? *longest : file;
    }

    /// Rows that would read the same: each says the words of its file the others have not.
    void TellApart() {
        std::unordered_map<std::string, std::vector<usize>> alike;
        for (usize i = first_; i < out_.size(); ++i) {
            const Row& row = out_[i];
            if (row.give == Area::None && row.levels[0] == "Placeholders")
                continue;
            alike[std::to_string(static_cast<int>(row.give)) + Join(row.levels, "/") + '\n' + row.title + '\n' +
                  row.note]
                .push_back(i);
        }
        for (const auto& each : alike) {
            const std::vector<usize>& rows = each.second;
            if (rows.size() < 2)
                continue;
            std::unordered_map<std::string, usize> counts;
            for (const usize i : rows) {
                std::vector<std::string> words = SmallNameWords(r_.Name(out_[i].id));
                std::sort(words.begin(), words.end());
                words.erase(std::unique(words.begin(), words.end()), words.end());
                for (std::string& word : words)
                    ++counts[std::move(word)];
            }
            for (const usize i : rows) {
                std::vector<std::string_view> words = NameWords(r_.Name(out_[i].id));
                std::erase_if(words, [&](std::string_view word) { return counts[Lower(word)] == rows.size(); });
                std::string& note = out_[i].note;
                if (!words.empty())
                    note += (note.empty() ? "" : "; ") + Join(words);
            }
        }
    }

    static constexpr u32 kNone = 0xFFFFFFFFu;

    const Records& r_;
    const ItemShop shop_;
    std::vector<Row>& out_;
    const usize first_; ///< Where our rows begin.
    std::vector<Model> models_;
    std::unordered_map<i32, u32> at_;
    std::unordered_map<std::string_view, u32> byName_;
    std::unordered_map<std::string, u32> outfitOf_; ///< `barm_stor013` to the first model of its row.
    Groups<FishModel> fish_;
    Groups<SmallModel> small_;
};

} // namespace

void SortItems(const Records& records, std::vector<Row>& out) {
    ItemRows(records, out).Run();
}

} // namespace whiteout::flakes::io::d4::smart

#endif // WDX_ENABLE_D4
