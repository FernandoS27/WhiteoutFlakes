#if WDX_ENABLE_D4

#include "io/smart/d4/items_shop.h"

#include "io/smart/d4/items_names.h"
#include "io/smart/name_pattern.h"

#include <algorithm>
#include <functional>
#include <iterator>
#include <tuple>
#include <unordered_set>

namespace whiteout::flakes::io::d4::smart {

namespace {

using Letters = NamePattern::Letters;

std::string ProductList(const Product& product) {
    return "storeproduct_" + std::string(product.name);
}
std::string SeriesOf(const Records& records, const Product& product) {
    static const NamePattern better(R"|(^Prestige (".*").*)|"); // `Prestige "Ancient Hydra" Weapons`
    return PlainText(better.Replace(records.Text(ProductList(product), "Series"), R"(\1)"));
}

} // namespace

ItemShop::ItemShop(const Records& records) {
    std::vector<const Product*> products;
    for (const Product& product : records.Products())
        products.push_back(&product);
    std::stable_sort(products.begin(), products.end(),
                     [](const Product* a, const Product* b) { return a->name < b->name; });
    std::unordered_map<i32, const Product*> seller;
    for (const Product* product : products)
        if (product->item > 0)
            seller.try_emplace(product->item, product);

    const auto items = records.Items();
    all_.resize(items.size());
    for (u32 i = 0; i < items.size(); ++i) {
        all_[i].item = &items[i];
        if (const auto it = seller.find(items[i].id); it != seller.end())
            all_[i].product = it->second;
        if (items[i].actor > 0)
            lying_[items[i].actor].push_back(i);
    }
    InParallel(all_.size(), [&](usize i) { FillEntry(records, all_[i]); });
    FindSeasons(records);
    FindBundles(records);
}

void ItemShop::FillEntry(const Records& records, Entry& entry) const {
    static const NamePattern leftover(R"(gambling|^(test|qa|zz)|_pvpa$|_dulx$|_icon_)", Letters::AnyCase);
    const Item& item = *entry.item;
    entry.type = records.Name(item.type);
    entry.core = CoreName(item.name);
    entry.standIn = IsStandInItem(item.name);
    entry.worn = PlainText(records.Text("item_" + std::string(item.name), "TransmogName"));
    const std::vector<std::string_view> words = NameWords(item.name);
    std::string title = PlainText(records.Title("Item_", item.name));
    // One that is the name of the file again is none.
    if (words.size() > 1 && title.find_first_of("0123456789") != std::string::npos && Fold(title) == Fold(item.name))
        title.clear();
    if (entry.product) {
        entry.series = SeriesOf(records, *entry.product);
        if (title.empty())
            title = PlainText(records.Text(ProductList(*entry.product)));
    }
    entry.title = std::move(title);

    const auto* const slot = std::find_if(std::begin(kGearSlots), std::end(kGearSlots),
                                          [&](const GearSlot& each) { return each.type == entry.type; });
    if (slot == std::end(kGearSlots) || item.style == 0 || (entry.title.empty() && leftover.In(item.name)))
        return;
    if (item.classes != 0 && item.classes != 8) {
        entry.onlyClass = ClassInWords(words);
        if (entry.onlyClass.empty())
            return;
    }
    entry.slot = static_cast<usize>(slot - std::begin(kGearSlots));
}

void ItemShop::FindSeasons(const Records& records) {
    for (const Product& product : records.Products())
        if (product.season > 0 && (product.origin == 1 || product.origin == 3))
            if (const std::string series = SeriesOf(records, product); !series.empty())
                seasons_[NumberIn(records.Name(product.season))].Add(series);
    for (const auto& [number, names] : seasons_)
        seasonTitles_.insert(names.Most());
}

void ItemShop::FindBundles(const Records& records) {
    std::unordered_map<i32, const Product*> products;
    for (const Product& product : records.Products())
        products.emplace(product.id, &product);
    std::unordered_map<i32, u32> entryOf;
    for (u32 i = 0; i < all_.size(); ++i)
        entryOf.emplace(all_[i].item->id, i);
    using Look = std::pair<std::string_view, u32>;
    for (const Product& product : records.Products()) {
        std::vector<Look> looks;
        for (const i32 id : product.bundled) {
            const auto part = products.find(id);
            const auto entry = part == products.end() ? entryOf.end() : entryOf.find(part->second->item);
            if (entry == entryOf.end())
                continue;
            const Entry& piece = all_[entry->second];
            if (piece.slot != kSlotCount && !piece.onlyClass.empty())
                looks.emplace_back(piece.onlyClass, piece.item->style);
        }
        if (looks.size() < kOutfitPieces ||
            std::adjacent_find(looks.begin(), looks.end(), std::not_equal_to<>()) != looks.end())
            continue;
        Bundle bundle;
        bundle.title = PlainText(records.Text(ProductList(product)));
        if (bundle.title.empty())
            continue;
        bundle.rank = (product.name.find("_BPArmor_") != std::string_view::npos) +
                      (product.name.find("_HArmor_") == std::string_view::npos);
        bundle.series = SeriesOf(records, product);
        const auto [it, fresh] = bundles_.try_emplace(looks[0], bundle);
        const Bundle& known = it->second;
        if (!fresh &&
            std::tie(bundle.rank, bundle.title, bundle.series) < std::tie(known.rank, known.title, known.series))
            it->second = std::move(bundle);
    }
}

std::span<const u32> ItemShop::LyingAs(i32 id) const {
    const auto it = lying_.find(id);
    return it == lying_.end() ? std::span<const u32>() : std::span<const u32>(it->second);
}

void ItemShop::SortFor(std::vector<u32>& items, std::string_view core) const {
    const auto rank = [&](u32 i) {
        const Entry& entry = all_[i];
        return std::tuple(entry.title.empty(), entry.core != core, entry.standIn, !entry.item->transmog, !entry.product,
                          entry.Unique(), entry.item->id);
    };
    std::sort(items.begin(), items.end(), [&](u32 a, u32 b) { return rank(a) < rank(b); });
}

std::vector<std::string> ItemShop::NamesOf(std::span<const u32> items) const {
    std::vector<std::string> out;
    std::unordered_set<std::string_view> seen;
    for (const u32 i : items)
        if (!all_[i].standIn)
            for (const std::string* name : {&all_[i].title, &all_[i].worn})
                if (!name->empty() && seen.insert(*name).second)
                    out.push_back(*name);
    return out;
}

const ItemShop::Bundle* ItemShop::BundleOf(std::string_view classCode, u32 style) const {
    const auto it = bundles_.find({classCode, style});
    return it == bundles_.end() ? nullptr : &it->second;
}

std::string_view ItemShop::SeasonOfName(std::string_view name) const {
    const auto it = seasons_.find(NumberIn(SeasonCode(name)));
    return it == seasons_.end() ? std::string_view() : std::string_view(it->second.Most());
}

std::string_view ItemShop::SourceOf(const Entry* entry, std::string_view model) {
    static const NamePattern event(R"(_lte$|lunar|hibernal|_chal\d|pvp)", Letters::AnyCase);
    static const NamePattern shop(R"(stor(\d|$)|dlux\d)", Letters::AnyCase);
    if (entry && entry->product) {
        const i32 origin = entry->product->origin;
        return origin == 0 ? "Shop" : origin == 1 || origin == 3 ? "Seasons" : "Rewards and events";
    }
    if (entry && entry->Unique())
        return "Uniques";
    if (event.In(model))
        return "Rewards and events";
    if (shop.In(model))
        return "Shop";
    return !entry && model.starts_with("uniq") ? "Uniques" : "Found in the game";
}

} // namespace whiteout::flakes::io::d4::smart

#endif // WDX_ENABLE_D4
