#include "io/wow/old_body.h"

#include "io/wow/client_table.h"
#include "whiteout/flakes/content_provider.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

namespace whiteout::flakes::io::wow {

namespace db = ::whiteout::database;

namespace {

constexpr ClientTableRef kHairTable{"dbfilesclient/charhairgeosets.db2", 1256914, 6};
constexpr u32 kHairRace = 0, kHairSex = 1, kHairStyle = 2, kHairGeoset = 3, kHairKind = 5, kHairGroup = 6;
constexpr u32 kHairKindStyle = 3; ///< The others are of races that came later.
constexpr ClientTableRef kFacialTable{"dbfilesclient/characterfacialhairstyles.db2", 1369752, 3};
constexpr u32 kFacGeosets = 0, kFacRace = 1, kFacSex = 2, kFacStyle = 3;
/// The geoset group of each of its five numbers.
constexpr std::array<i32, 5> kFacialGroups = {1, 3, 2, 16, 17};
/// Its last number for a demon hunter's eyes, on no style a player had.
constexpr i32 kDemonEyes = 5;

constexpr u32 kOldLayout = 153;

// ChrModelTextureTargetID, on that layout.
constexpr u32 kSkin = 1, kSkinExtra = 2, kFaceLower = 4, kFaceUpper = 5, kFacialLower = 7,
              kFacialUpper = 8, kHair = 10, kScalpLower = 11, kScalpUpper = 12, kPelvis = 13, kTorso = 14;

/// A blood elf's "Facial Hair": what beards were called while they were one option.
constexpr u32 kFacialHair = 114, kBloodElf = 10;

/// For `Shape::paint`: no picture says which style it goes with, or one goes
/// under them all.
constexpr i32 kUnpainted = 100, kShadow = 101;

/// An old body, and the options of today's that its own are like.
struct Shape {
    u32 race, sex;
    const char* folder;
    const char* name;
    u32 skin, face, hair, colour, facial;
    /// The picture of its facial style 0, those after it having the next ones:
    /// below 0 where the first have none, above where the other sex's come first.
    i32 paint;
    /// Today's facial choices are these styles.
    bool named;
    /// The game took the hair out of its file, but for scraps, and left the
    /// painted scalps.
    bool shorn;
    /// By style: the number of the scalp painted under the hair, or '-' for none.
    /// It is what 8.3.7's CharSections had. The last style of night elf women and
    /// the last two of gnome women were not in it, and have what the others do.
    const char* scalps;
    /// By style: the number of the hair's own picture, 0 where not said. From there
    /// too.
    const char* hairs = "";
};
constexpr Shape kShapes[] = {
    {1, 0, "human", "male", 9, 10, 11, 12, kFacialHair, 0, false, true, "-2212222122211111"},
    {1, 1, "human", "female", 14, 15, 16, 17, 501, kUnpainted, true, false,
     "000000000000000000000000", "010001000011111011100000"},
    {2, 0, "orc", "male", 19, 20, 21, 22, kFacialHair, kUnpainted, false, false, "-001234--022-"},
    {2, 1, "orc", "female", 25, 26, 27, 28, 29, kUnpainted, true, false, "0415671-11111--"},
    {3, 0, "dwarf", "male", 30, 31, 32, 33, kFacialHair, kShadow, false, false,
     "-0-0-0112-0--------"},
    {3, 1, "dwarf", "female", 35, 36, 37, 38, 605, kUnpainted, true, false,
     "333333333333333333333"},
    {4, 0, "nightelf", "male", 40, 41, 42, 43, kFacialHair, kUnpainted, false, false,
     "0000000000-0"},
    {4, 1, "nightelf", "female", 49, 50, 51, 52, 53, 4, false, false, "111111111111111"},
    {5, 0, "scourge", "male", 58, 59, 60, 61, 563, kUnpainted, false, false,
     "--0--110-0010000", "0000000100000000"},
    {5, 1, "scourge", "female", 63, 64, 65, 66, 559, -1, false, false,
     "000000000000000", "110000111000000"},
    {6, 0, "tauren", "male", 68, 378, 71, 72, 73, kUnpainted, false, false, "0000000000000---"},
    {6, 1, "tauren", "female", 74, 379, 77, 78, 79, kUnpainted, false, false, "000000000000000---"},
    {7, 0, "gnome", "male", 80, 81, 82, 83, kFacialHair, -1, false, false, "-123456--------"},
    {7, 1, "gnome", "female", 85, 86, 87, 88, 89, kUnpainted, true, false, "0000000000000000"},
    {8, 0, "troll", "male", 90, 91, 92, 93, 94, -5, true, false, "-02121122----"},
    {8, 1, "troll", "female", 95, 96, 97, 98, 99, kUnpainted, true, false, "2002222-2222"},
    {10, 0, "bloodelf", "male", 110, 111, 112, 113, kFacialHair, kUnpainted, true, false, ""},
    {10, 1, "bloodelf", "female", 119, 120, 121, 122, 123, kUnpainted, true, false, ""},
    {11, 0, "draenei", "male", 128, 129, 130, 131, 132, kUnpainted, true, false, ""},
    {11, 1, "draenei", "female", 133, 134, 135, 136, 137, kUnpainted, true, false, ""},
};

/// What one of its strings has for @p style.
std::optional<u32> Digit(std::string_view digits, u32 style) {
    if (style >= digits.size() || digits[style] == '-')
        return std::nullopt;
    return static_cast<u32>(digits[style] - '0');
}

/// More than any body has of anything.
constexpr u32 kMost = 40;

/// The game's pictures by name.
class Pictures {
public:
    Pictures(IContentProvider& provider, const std::function<bool(u32)>& listed)
        : provider_(provider), listed_(listed) {}

    /// `character/<stem><style>_<colour><tail>.blp`, or 0.
    u32 At(const std::string& stem, u32 style, u32 colour, const char* tail = "") {
        char number[32];
        std::snprintf(number, sizeof number, "%02u_%02u%s.blp", style, colour, tail);
        const auto [it, fresh] = files_.try_emplace("character/" + stem + number, 0u);
        if (fresh)
            if (const u32 file = provider_.FileIdForPath(it->first); file != 0 && listed_(file))
                it->second = file;
        return it->second;
    }
    /// That, or of the last colour before it: several skins share one.
    u32 Near(const std::string& stem, u32 style, u32 colour, const char* tail = "") {
        for (u32 c = colour + 1; c-- > 0;)
            if (const u32 file = At(stem, style, c, tail))
                return file;
        return 0;
    }
    bool Any(const std::string& stem, u32 style) {
        for (u32 c = 0; c < kMost; ++c)
            if (At(stem, style, c) != 0)
                return true;
        return false;
    }

private:
    IContentProvider& provider_;
    const std::function<bool(u32)>& listed_;
    std::unordered_map<std::string, u32> files_;
};

/// The number after the last @p word of a picture's name.
std::optional<u32> NumberAfter(std::string_view path, std::string_view word) {
    const usize at = path.rfind(word);
    if (at == std::string_view::npos || path.size() < at + word.size() + 3)
        return std::nullopt;
    const char* s = path.data() + at + word.size();
    const auto digit = [](char c) { return c >= '0' && c <= '9'; };
    if (!digit(s[0]) || !digit(s[1]) || digit(s[2]))
        return std::nullopt;
    return static_cast<u32>(s[0] - '0') * 10 + static_cast<u32>(s[1] - '0');
}

/// One body in the making.
class Maker {
public:
    Maker(const Shape& shape, const ChrModelInfo& today, IContentProvider& provider,
          const ChrCustomizationTable& tables, Pictures& pictures)
        : shape_(shape), today_(today), provider_(provider), tables_(tables), pictures_(pictures),
          race_(std::string(shape.folder) + "/"), folder_(race_ + shape.name + "/"),
          stem_(folder_ + shape.folder + shape.name) {}

    OldBody Make(u32 file, const std::optional<db::Table>& hairs, const std::optional<db::Table>& facials) {
        ChrModelInfo& info = out_.info;
        info.id = kOldBodies + shape_.race * 10 + shape_.sex;
        info.raceId = shape_.race;
        info.sex = shape_.sex;
        info.flags = today_.flags;
        info.shownSlots = today_.shownSlots;
        info.layoutId = kOldLayout;
        info.modelFileId = file;
        info.old = true;
        Skins();
        Faces();
        Colours();
        if (hairs)
            Hairs(*hairs);
        if (facials)
            Facials(*facials);
        std::erase_if(info.options, [](const CustomizationOption& o) { return o.choices.empty(); });
        return std::move(out_);
    }

private:
    /// A new option, like today's @p id.
    CustomizationOption& Option(u32 id) {
        const auto find = [&](const ChrModelInfo* in) -> const CustomizationOption* {
            for (usize i = 0; in && i < in->options.size(); ++i)
                if (in->options[i].id == id)
                    return &in->options[i];
            return nullptr;
        };
        like_ = find(&today_);
        const CustomizationOption* named = like_ ? like_ : find(tables_.ModelForRace(kBloodElf, 0));
        CustomizationOption& o = out_.info.options.emplace_back();
        o.id = out_.info.id * 10 + static_cast<u32>(out_.info.options.size());
        if (named) {
            o.name = named->name;
            o.orderIndex = named->orderIndex;
            o.categoryId = named->categoryId;
        }
        return o;
    }
    /// The choice of today's option in place @p index.
    const CustomizationChoice* Like(u32 index) const {
        for (usize i = 0; like_ && i < like_->choices.size(); ++i)
            if (like_->choices[i].orderIndex == index)
                return &like_->choices[i];
        return nullptr;
    }
    /// The one whose picture for @p target is number @p colour after @p word, or
    /// that is in its place and does not say.
    const CustomizationChoice* LikeColour(u32 target, std::string_view word, u32 colour) const {
        const CustomizationChoice* place = nullptr;
        for (usize i = 0; like_ && i < like_->choices.size(); ++i) {
            const CustomizationChoice& c = like_->choices[i];
            const std::optional<u32> number = Number(c, target, word);
            if (number == colour)
                return &c;
            if (!number && c.orderIndex == colour)
                place = &c;
        }
        return place;
    }
    /// The number after @p word in the name of @p choice's picture for @p target.
    std::optional<u32> Number(const CustomizationChoice& choice, u32 target, std::string_view word) const {
        for (const ChoiceElement& e : tables_.Elements(choice.id))
            if (e.materialTarget == target)
                if (const u32 file = tables_.TextureFileFor(e.materialResourcesId); file != 0)
                    return NumberAfter(provider_.PathForFileId(file), word);
        return std::nullopt;
    }

    static u32 ChoiceId(const CustomizationOption& option, u32 index) {
        return option.id * 1000 + index;
    }
    CustomizationChoice& Choose(CustomizationOption& option, u32 index, const CustomizationChoice* like) {
        CustomizationChoice& c = option.choices.emplace_back();
        c.id = ChoiceId(option, index);
        c.orderIndex = c.uiOrder = index;
        if (like) {
            c.name = like->name;
            c.swatch = like->swatch;
            c.requirement = like->requirement;
            c.requirement.needs.clear();
        }
        return c;
    }
    void Picture(u32 choice, u32 target, u32 file, u32 beside = 0) {
        if (file == 0)
            return;
        ChoiceElement e;
        e.relatedChoiceId = beside;
        e.materialTarget = target;
        e.textureFileId = file;
        out_.elements.emplace_back(choice, e);
    }
    void Geoset(u32 choice, i32 geoset) {
        ChoiceElement e;
        e.geoset = geoset;
        out_.elements.emplace_back(choice, e);
    }

    void Skins() {
        CustomizationOption& option = Option(shape_.skin);
        for (u32 c = 0; c < kMost; ++c) {
            const u32 skin = pictures_.At(stem_ + "skin", 0, c);
            if (skin == 0)
                continue;
            const u32 id = Choose(option, c, LikeColour(kSkin, "skin00_", c)).id;
            skins_.emplace_back(c, id);
            Picture(id, kSkin, skin);
            Picture(id, kSkinExtra, pictures_.Near(stem_ + "skin", 0, c, "_extra"));
            Picture(id, kPelvis, pictures_.Near(stem_ + "nakedpelvisskin", 0, c));
            // A man's has none, but for some draenei.
            const std::string torso = stem_ + "nakedtorsoskin";
            Picture(id, kTorso, shape_.sex == 1 ? pictures_.Near(torso, 0, c) : pictures_.At(torso, 0, c));
        }
    }

    void Faces() {
        CustomizationOption& option = Option(shape_.face);
        for (u32 face = 0; face < kMost; ++face) {
            std::vector<u32> on; // The skins it comes in.
            for (const auto& [colour, skin] : skins_) {
                const u32 lower = pictures_.At(stem_ + "facelower", face, colour);
                const u32 upper = pictures_.At(stem_ + "faceupper", face, colour);
                if (lower == 0 && upper == 0)
                    continue;
                on.push_back(skin);
                Picture(ChoiceId(option, face), kFaceLower, lower, skin);
                Picture(ChoiceId(option, face), kFaceUpper, upper, skin);
            }
            if (on.empty())
                return;
            CustomizationChoice& c = Choose(option, face, Like(face));
            if (on.size() != skins_.size())
                c.requirement.needs.push_back(std::move(on));
        }
    }

    void Colours() {
        CustomizationOption& option = Option(shape_.colour);
        const std::string own = folder_ + shape_.folder + "_" + shape_.name + "hair";
        u32 style = 0;
        while (style < kMost && !pictures_.Any(race_ + "hair", style))
            ++style;
        for (u32 c = 0; c < kMost; ++c) {
            u32 hair = pictures_.At(own, 0, c);
            hair = hair != 0 ? hair : pictures_.At(race_ + "hair", style, c);
            if (hair == 0)
                continue;
            const u32 id = Choose(option, c, LikeColour(kHair, "hair00_", c)).id;
            colours_.emplace_back(c, id);
            Picture(id, kHair, hair);
        }
    }

    /// A picture in each hair colour, over what is @p half of the head.
    void InEachColour(u32 choice, u32 target, const char* half, u32 style) {
        for (const auto& [colour, id] : colours_) {
            const u32 own = pictures_.Near(folder_ + half, style, colour);
            Picture(choice, target, own != 0 ? own : pictures_.Near(race_ + half, style, colour), id);
        }
    }

    /// The scalp of that number in each hair colour. The first stands in where it
    /// does not come in one, which is the death knights'.
    void Scalp(u32 choice, u32 number) {
        for (const auto& [colour, id] : colours_)
            for (const u32 n : {number, 0u}) {
                const u32 lower = pictures_.At(race_ + "scalplowerhair", n, colour);
                const u32 upper = pictures_.At(race_ + "scalpupperhair", n, colour);
                Picture(choice, kScalpLower, lower, id);
                Picture(choice, kScalpUpper, upper, id);
                if (lower != 0 || upper != 0)
                    break;
            }
    }

    void Hairs(const db::Table& table) {
        CustomizationOption& option = Option(shape_.hair);
        std::vector<std::pair<u32, i32>> styles;
        for (usize i = 0; i < table.rowCount(); ++i)
            if (const db::Row row = table.row(i);
                !row.isEncrypted() && row.getUInt(kHairRace) == shape_.race && row.getUInt(kHairSex) == shape_.sex &&
                row.getUInt(kHairKind) == kHairKindStyle && row.getUInt(kHairGroup) == 0)
                styles.emplace_back(static_cast<u32>(row.getUInt(kHairStyle)), static_cast<i32>(row.getInt(kHairGeoset)));
        std::sort(styles.begin(), styles.end());
        std::vector<u32> painted; // The scalps on offer.
        for (const auto& [style, geoset] : styles) {
            const std::optional<u32> scalp = Digit(shape_.scalps, style);
            // With no hair to tell them apart, styles of one scalp are one.
            if (shape_.shorn && scalp) {
                if (std::find(painted.begin(), painted.end(), *scalp) != painted.end())
                    continue;
                painted.push_back(*scalp);
            }
            const u32 id = Choose(option, style, Like(style)).id;
            // An old head is open under its hair, and 1 is what closes it.
            Geoset(id, shape_.shorn ? 1 : std::max(geoset, 1));
            if (scalp)
                Scalp(id, *scalp);
            // Beside its colour, a style's own picture goes before that of the colour.
            if (const u32 hair = Digit(shape_.hairs, style).value_or(0); hair != 0)
                for (const auto& [colour, beside] : colours_)
                    Picture(id, kHair, pictures_.At(race_ + "hair", hair, colour), beside);
        }
    }

    void Facials(const db::Table& table) {
        // By the face: today's body may have it among its jewelry.
        const u32 category = out_.info.options[1].categoryId;
        CustomizationOption& option = Option(shape_.facial);
        option.categoryId = category;
        std::vector<std::pair<u32, std::array<i32, 5>>> styles;
        for (usize i = 0; i < table.rowCount(); ++i) {
            const db::Row row = table.row(i);
            if (row.isEncrypted() || row.getUInt(kFacRace) != shape_.race || row.getUInt(kFacSex) != shape_.sex)
                continue;
            std::array<i32, 5> values{};
            for (u32 g = 0; g < values.size(); ++g)
                values[g] = static_cast<i32>(row.getInt(kFacGeosets, g));
            if (values.back() != kDemonEyes)
                styles.emplace_back(static_cast<u32>(row.getUInt(kFacStyle)), values);
        }
        std::sort(styles.begin(), styles.end());
        for (const auto& [style, geosets] : styles) {
            const u32 id = Choose(option, style, shape_.named ? Like(style) : nullptr).id;
            for (usize g = 0; g < kFacialGroups.size(); ++g)
                if (geosets[g] >= 0)
                    Geoset(id, kFacialGroups[g] * 100 + geosets[g]);
            const i32 picture = shape_.paint == kShadow ? 0 : static_cast<i32>(style) + shape_.paint;
            if (shape_.paint == kUnpainted || picture < 0)
                continue;
            InEachColour(id, kFacialLower, "faciallowerhair", static_cast<u32>(picture));
            InEachColour(id, kFacialUpper, "facialupperhair", static_cast<u32>(picture));
        }
    }

    /// Past every id the tables have. A saved outfit names a choice by its own.
    static constexpr u32 kOldBodies = 90000;

    const Shape& shape_;
    const ChrModelInfo& today_;
    IContentProvider& provider_;
    const ChrCustomizationTable& tables_;
    Pictures& pictures_;
    const std::string race_, folder_, stem_;
    OldBody out_;
    const CustomizationOption* like_ = nullptr;
    std::vector<std::pair<u32, u32>> skins_, colours_; ///< Each number, and its choice.
};

} // namespace

std::vector<OldBody> ReadOldBodies(IContentProvider& provider, const ChrCustomizationTable& tables,
                                   const std::function<bool(u32 fileId)>& listed) {
    std::vector<OldBody> out;
    std::optional<db::Table> hairs, facials;
    Pictures pictures(provider, listed);
    for (const Shape& shape : kShapes) {
        const std::string name =
            std::string("character/") + shape.folder + "/" + shape.name + "/" + shape.folder + shape.name + ".m2";
        const u32 file = provider.FileIdForPath(name);
        const ChrModelInfo* today = tables.ModelForRace(shape.race, shape.sex);
        if (file == 0 || !today || tables.ModelForFile(file))
            continue;
        if (out.empty()) {
            hairs = ReadClientTable(provider, kHairTable);
            facials = ReadClientTable(provider, kFacialTable);
        }
        out.push_back(Maker(shape, *today, provider, tables, pictures).Make(file, hairs, facials));
    }
    return out;
}

} // namespace whiteout::flakes::io::wow
