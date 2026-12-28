#if WDX_ENABLE_OVERWATCH

// A row for each material of the listfile, with its maps as variants. Of the
// textures it has no name for, an id says what some are.

#include "io/smart/ow/ow_kinds.h"
#include "io/smart/ow/ow_part.h"

#include <algorithm>
#include <cstdlib>
#include <initializer_list>
#include <tuple>

namespace whiteout::flakes::io::overwatch {

namespace {

/// The kinds a texture's GUID tells below its type: thin ramps of colours a skin can
/// be put together with, and what paints a texture of the same number in a team's
/// colours, a mask and two sets of them.
constexpr u32 kRamps = 0x8000, kMasks = 0x10, kColors = 0x20, kOtherColors = 0x30;
u32 KindOfGuid(Guid guid) {
    return static_cast<u32>(guid >> 32) & 0xFFFFu;
}
bool IsRamp(Guid guid) {
    return (KindOfGuid(guid) & 0xF000u) == kRamps;
}
/// What it is called beside the texture it paints; empty for another.
std::string PaintOf(Guid guid) {
    switch (KindOfGuid(guid)) {
    case kMasks: return Ours("Mask");
    case kColors: return Ours("Team colours");
    case kOtherColors: return Ours("Team colours") + " 2";
    }
    return {};
}

class Sorter {
public:
    Sorter(const Sources& from, const HeroNames& heroes, const PlaceNames& places, std::vector<Row>& rows)
        : from_(from), heroes_(heroes), places_(places), rows_(rows) {}

    void Run() {
        const StorageList& list = from_.list;
        for (u32 file = 0; file < list.files.size(); ++file) {
            if (list.files[file].Type() != BrowseType::Textures)
                continue;
            const Guid guid = from_.facts.guids[file];
            if (!from_.names.Given(file))
                (IsRamp(guid) ? ramps_ : !PaintOf(guid).empty() ? paints_ : rest_).push_back(file);
            else if (const Listed& listed = from_.names.Of(file); listed.of == Listed::Of::Nothing)
                rows_.push_back(AsGiven(from_, file, kTextures));
            else
                Add(file, listed);
        }
        PutPaints();
        for (auto& [key, material] : materials_)
            PutMaterial(material);
        AddRuns(from_, std::move(ramps_), {Ours(kTextures), Ours("Colour ramps")}, 2000, rows_);
        AddRuns(from_, std::move(rest_), {Ours(kTextures), Ours("Not named")}, 1000, rows_);
    }

private:
    struct Material {
        Row row;
        struct Map {
            int rank = 0;
            u32 file = 0;
            std::string title;
        };
        std::vector<Map> maps;
    };

    void Add(u32 file, const Listed& listed) {
        // The path but for the role is what the maps of a material share.
        std::string_view path = from_.names.PathOf(file);
        const bool alone = !listed.id.empty() && listed.of != Listed::Of::Surface;
        if (!alone)
            path = path.substr(0, path.rfind('.') - listed.role.size());
        const auto [it, fresh] = materials_.try_emplace(path);
        Material& material = it->second;
        if (fresh)
            Describe(material.row, listed, from_.facts.guids[file]);
        const std::string_view known = RoleOf(listed.role);
        std::string title = known.empty() ? TitleOf(listed.role) : Ours(known);
        if (const usize number = listed.role.find('_'); !known.empty() && number != std::string_view::npos)
            title += ' ' + std::to_string(std::atoi(std::string(listed.role.substr(number + 1)).c_str()));
        if (alone)
            material.row.note = title;
        material.maps.push_back({RankOf(listed.role), file, std::move(title)});
        materialOf_.emplace(static_cast<u32>(from_.facts.guids[file]), &material);
    }

    void Describe(Row& row, const Listed& listed, Guid guid) {
        std::vector<std::string>& levels = row.levels;
        levels = {Ours(kTextures)};
        std::string title = listed.name.empty() ? Unnamed(guid) : TitleOf(listed.name);
        row.note = std::string(listed.number);
        const auto kinds = [&](std::initializer_list<std::string_view> all) {
            for (const std::string_view level : all)
                levels.push_back(level.empty() ? std::string() : Ours(level));
        };
        switch (listed.of) {
        case Listed::Of::Hero:
        case Listed::Of::Npc: {
            levels.push_back(Ours("Heroes"));
            const auto hero = heroes_.heroes.find(listed.place);
            if (listed.of == Listed::Of::Npc)
                levels.push_back(Ours("Other heroes"));
            levels.push_back(hero != heroes_.heroes.end() ? hero->second
                             : listed.place == "shared"   ? Ours("Shared")
                                                          : TitleOf(listed.place));
            if (listed.of == Listed::Of::Hero) {
                const auto skin = heroes_.skins.find({listed.place, listed.skin});
                levels.push_back(skin != heroes_.skins.end()                          ? skin->second
                                 : listed.skin.empty()                                ? Ours("As in the match")
                                 : listed.skin == "shared" || listed.skin == "alt" ? Ours("Shared")
                                                                                      : SkinTitle(listed.skin));
            }
            row.alone = 1u << 3; // A hero is not cut up into skins.
            break;
        }
        case Listed::Of::Charm:
            levels.push_back(Ours("Weapon charms"));
            break;
        case Listed::Of::Souvenir:
            levels.push_back(Ours("Souvenirs"));
            break;
        case Listed::Of::Surface:
            kinds({"Surfaces", SurfaceOf(listed.category)});
            // Many are called alike.
            row.note = std::string(listed.id);
            break;
        default: {
            const Kind kind = KindOf(listed.category, listed.name);
            const std::string_view group = kind.group.empty() ? std::string_view("Other objects") : kind.group;
            const auto place = places_.places.find(listed.place);
            if (!listed.place.empty()) {
                kinds({"Maps"});
                levels.push_back(place != places_.places.end() ? place->second : TitleOf(listed.place));
                kinds({group, kind.kind, kind.material});
            } else if (group == "Buildings") {
                kinds({group, kind.kind, kind.material});
            } else {
                kinds({"World objects", group, kind.kind, kind.material});
            }
        }
        }
        if (listed.material > 0)
            title += ' ' + std::to_string(listed.material);
        row.title = std::move(title);
    }

    // A mask and colors are of use beside what they paint.
    void PutPaints() {
        std::unordered_map<u32, u32> bases; // Those without a name, by number.
        for (const u32 file : rest_)
            if (KindOfGuid(from_.facts.guids[file]) == 0)
                bases.emplace(static_cast<u32>(from_.facts.guids[file]), file);
        std::map<u32, std::vector<u32>> alone;
        for (const u32 file : paints_) {
            const Guid guid = from_.facts.guids[file];
            if (const auto of = materialOf_.find(static_cast<u32>(guid)); of != materialOf_.end())
                of->second->maps.push_back({1000 + static_cast<int>(KindOfGuid(guid)), file, PaintOf(guid)});
            else
                alone[static_cast<u32>(guid)].push_back(file);
        }
        std::unordered_set<u32> taken;
        std::vector<std::vector<Row::Look>> all;
        for (auto& [number, files] : alone) {
            std::vector<Row::Look>& looks = all.emplace_back();
            if (const auto base = bases.find(number); base != bases.end()) {
                looks.push_back({base->second, Ours("Colour")});
                taken.insert(base->second);
            }
            std::sort(files.begin(), files.end(),
                      [&](u32 a, u32 b) { return from_.facts.guids[a] < from_.facts.guids[b]; });
            for (const u32 file : files)
                looks.push_back({file, PaintOf(from_.facts.guids[file])});
        }
        std::erase_if(rest_, [&](u32 file) { return taken.contains(file); });
        std::vector<Row> rows;
        std::vector<u32> first;
        std::unordered_map<u32, usize> at;
        for (usize i = 0; i < all.size(); ++i) {
            first.push_back(all[i].front().file);
            at.emplace(first.back(), i);
        }
        AddRuns(from_, std::move(first), {Ours(kTextures), Ours("Team colours")}, 1000, rows);
        for (Row& row : rows) {
            row.looks = std::move(all[at.at(row.looks.front().file)]);
            rows_.push_back(std::move(row));
        }
    }

    void PutMaterial(Material& material) {
        std::sort(material.maps.begin(), material.maps.end(), [&](const Material::Map& a, const Material::Map& b) {
            return std::tie(a.rank, from_.facts.guids[a.file]) < std::tie(b.rank, from_.facts.guids[b.file]);
        });
        // Two masks of one material are "Mask" and "Mask 2".
        std::unordered_set<std::string> titles;
        for (Material::Map& map : material.maps) {
            const std::string title = map.title;
            for (u32 number = 2; !titles.insert(map.title).second; ++number)
                map.title = title + ' ' + std::to_string(number);
        }
        for (Material::Map& map : material.maps)
            material.row.looks.push_back({map.file, std::move(map.title)});
        rows_.push_back(std::move(material.row));
    }

    const Sources& from_;
    const HeroNames& heroes_;
    const PlaceNames& places_;
    std::vector<Row>& rows_;
    std::vector<u32> ramps_, paints_, rest_;
    std::map<std::string_view, Material> materials_;
    std::unordered_map<u32, Material*> materialOf_; ///< By the number of one of its maps.
};

} // namespace

void SortTextures(const Sources& from, const HeroNames& heroes, const PlaceNames& places, std::vector<Row>& rows) {
    Sorter(from, heroes, places, rows).Run();
}

} // namespace whiteout::flakes::io::overwatch

#endif // WDX_ENABLE_OVERWATCH
