// Character `.m2` support, the device-free half.
//
//   * a model is a character model iff it declares texture type 1, 6 or 8 —
//     the three slots the 6.0.1 CCharacterComponent fills (0x100340c00,
//     0x10033a440)
//   * a `skinSectionId` is `group * 100 + value`, and one value per group draws
//   * of the choices that were made those show that the class, the race and
//     the others allow
//   * a composite sheet is built by pasting section-sized pieces in layer
//     order, each blended as its layer says
//
// Plus the `.skin` fact that broke every character model before it was found:
// `SkinSection::level` is the high word of `indexStart`.

#include "io/file_content_provider.h"
#include "io/wow/helmet_anim_scaling_table.h"
#include "io/wow/character_appearance.h"
#include "io/wow/character_geosets.h"
#include "renderer/profiles/wow/wow_character_appearance.h"

#include <whiteout/models/m2/m2.h>
#include <whiteout/utils/os_file_system.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

using namespace whiteout::flakes::io::wow;
using ::whiteout::u16;
using ::whiteout::u32;
using ::whiteout::u8;
namespace m2 = ::whiteout::m2;

namespace {

m2::Model ModelWithTextureTypes(std::initializer_list<::whiteout::u32> types) {
    m2::Model model;
    for (const ::whiteout::u32 t : types) {
        m2::Texture tex;
        tex.type = t;
        model.textures.push_back(tex);
    }
    return model;
}

} // namespace

TEST_CASE("A character model is the one that declares a slot only the game fills",
          "[m2][character]") {
    // The three CCharacterComponent replaces: base skin, hair, extra skin.
    CHECK(IsCharacterModel(ModelWithTextureTypes({1})));
    CHECK(IsCharacterModel(ModelWithTextureTypes({6, 0})));
    CHECK(IsCharacterModel(ModelWithTextureTypes({8})));
    // `humanmale_hd.m2`'s own declaration, verbatim.
    CHECK(IsCharacterModel(ModelWithTextureTypes({1, 6, 2, 15, 16, 18, 17, 19, 0, 0, 0})));

    // A creature fills 11..13 instead (ReplaceMonsterSkin), an item 2..4, and a
    // guild tabard 15..18. None of those is a character.
    CHECK_FALSE(IsCharacterModel(ModelWithTextureTypes({0, 11, 12})));
    CHECK_FALSE(IsCharacterModel(ModelWithTextureTypes({2, 3, 4})));
    CHECK_FALSE(IsCharacterModel(ModelWithTextureTypes({15, 16, 17, 18})));
    CHECK_FALSE(IsCharacterModel(ModelWithTextureTypes({})));
}

TEST_CASE("A skinSectionId splits into a group and a value", "[m2][character]") {
    CHECK(GeosetGroupOf(0) == 0);
    CHECK(GeosetValueOf(0) == 0);
    CHECK(GeosetGroupOf(401) == 4);
    CHECK(GeosetValueOf(401) == 1);
    CHECK(GeosetGroupOf(1703) == 17);
    CHECK(GeosetValueOf(1703) == 3);
    // Retail races reach past the 21 groups the 6.0.1 client knew.
    CHECK(GeosetGroupOf(5103) == 51);
    CHECK(GeosetValueOf(5103) == 3);
}

TEST_CASE("One submesh a group draws, and the body always", "[m2][character]") {
    const std::vector<u16> declared = {0,    1,    2,    102,  401,  402,  701,  702,
                                       902,  1301, 1701, 3201, 3202, 5101, 5601};
    const std::vector<u16> bare = VisibleGeosets(BareGeosets(), declared);
    // Bare hands, legs, ears and scalp; the head, 3202, and not the plate that
    // closes a neck without one. No beard, and no glow over the eyes, 1701. An
    // id of a group with nothing to show (902 is armour) is not named, and one
    // past the client's groups is left alone.
    CHECK(bare == std::vector<u16>{0, 1, 401, 702, 1301, 3202, 5101, 5601});

    DrawnGeosets drawn = BareGeosets();
    drawn[0] = 2;
    drawn[1] = 2;
    drawn[4] = 0;
    drawn[32] = kGroupHidden;
    const std::vector<u16> dressed = VisibleGeosets(drawn, declared);
    CHECK(dressed == std::vector<u16>{0, 2, 102, 702, 1301, 5101, 5601});
}

TEST_CASE("A creature draws the geosets its display picks", "[m2][character]") {
    const std::vector<u16> declared = {0, 1, 101, 102, 3299, 3300};
    // The body always, and what is past the ids a display speaks for.
    CHECK(CreatureGeosets(declared, std::vector<u16>{102, 205}) == std::vector<u16>{0, 102, 3300});
    CHECK(CreatureGeosets(declared, std::vector<u16>{}) == std::vector<u16>{0, 3300});
}

TEST_CASE("The bodies of before Warlords of Draenor have options again", "[m2][character][install]") {
    // They go by the names of their files, so an install is not enough.
    const char* env = std::getenv("WDX_TEST_LISTFILE");
    const std::filesystem::path names = env ? env : "C:/Projects/WhiteoutLib/Corpus/community-listfile.csv";
    whiteout::flakes::io::FileContentProvider provider;
    provider.SetGame(whiteout::flakes::ProductId::Wow);
    if (provider.GamePath(whiteout::flakes::ProductId::Wow).empty() || !std::filesystem::exists(names))
        SKIP("no World of Warcraft install, or no listfile");
    provider.SetListfilePath(names);
    ChrCustomizationTable tables;
    REQUIRE(tables.Load(provider));

    const auto body = [&](const std::string& race, const std::string& sex) {
        const std::string path = "character/" + race + "/" + sex + "/" + race + sex + ".m2";
        const ChrModelInfo* model = tables.ModelForFile(provider.FileIdForPath(path));
        INFO(path);
        REQUIRE(model);
        CHECK(model->old);
        // Its race wears today's.
        CHECK(tables.ModelForRace(model->raceId, model->sex) != model);
        return model;
    };
    // The number of the picture @p choice puts on @p target, before its colour.
    const auto picture = [&](u32 choice, u32 target) {
        for (const ChoiceElement& e : tables.Elements(choice))
            if (e.materialTarget == target) {
                const std::string path = provider.PathForFileId(e.textureFileId);
                return path.size() > 9 ? path.substr(path.size() - 9, 2) : path;
            }
        return std::string();
    };
    constexpr u32 kFacialLower = 7, kHairPicture = 10, kScalpLower = 11, kScalpUpper = 12;
    for (const char* race : {"human", "dwarf", "nightelf", "scourge", "gnome"})
        for (const char* sex : {"male", "female"}) {
            const ChrModelInfo* model = body(race, sex);
            // Skin, face, hair colour, hair and what is on the face.
            CHECK(model->options.size() == 5);
            for (const CustomizationOption& option : model->options) {
                INFO(race << ' ' << sex << ' ' << option.name);
                CHECK_FALSE(option.name.empty());
                CHECK(option.choices.size() > 1);
            }
        }

    // Her markings come after the men's beards, and the last style has none.
    const auto& markings = body("nightelf", "female")->options[4].choices;
    REQUIRE(markings.size() == 10);
    CHECK(picture(markings.front().id, kFacialLower) == "04");
    CHECK(picture(markings.back().id, kFacialLower).empty());

    // What the old game painted under each hair, which today's bodies do not say.
    // In the first colour: a death knight's may have another scalp.
    const auto scalps = [&](const char* race, const char* sex, u32 target) {
        const ChrModelInfo* model = body(race, sex);
        const u32 colour = model->options[2].choices.front().id;
        std::string out;
        for (const CustomizationChoice& style : model->options[3].choices) {
            char digit = '-';
            for (const ChoiceElement& e : tables.Elements(style.id))
                if (e.materialTarget == target && e.relatedChoiceId == colour)
                    if (const std::string path = provider.PathForFileId(e.textureFileId); path.size() > 8)
                        digit = path[path.size() - 8]; // "..hair02_00.blp"
            out += digit;
        }
        return out;
    };
    CHECK(scalps("gnome", "male", kScalpUpper) == "-123456--------");
    CHECK(scalps("scourge", "male", kScalpUpper) == "--0--110-0010000");
    CHECK(scalps("dwarf", "female", kScalpUpper) == std::string(21, '3'));
    CHECK(scalps("troll", "male", kScalpUpper) == "-02121122----");
    CHECK(scalps("troll", "male", kScalpLower) == "-0-1-11------");
    // Some of the styles have the second picture of hair, the others the colour's.
    CHECK(scalps("human", "female", kHairPicture) == "-1---1----11111-111-----");
    // A death knight's colour has no scalp 03, so the first is under it.
    const ChrModelInfo* dwarf = body("dwarf", "female");
    const u32 pale = dwarf->options[2].choices.back().id;
    u32 under = 0;
    for (const ChoiceElement& e : tables.Elements(dwarf->options[3].choices[1].id))
        if (e.materialTarget == kScalpUpper && e.relatedChoiceId == pale)
            under = e.textureFileId;
    CHECK(provider.PathForFileId(under) == "character/dwarf/scalpupperhair00_13.blp");

    // His hair is gone from the file: what is left is painted on a closed head.
    const auto& hair = body("human", "male")->options[3].choices;
    REQUIRE(hair.size() == 3);
    CHECK(picture(hair[0].id, kScalpUpper).empty());
    CHECK(picture(hair[1].id, kScalpUpper) == "02");
    CHECK(picture(hair[2].id, kScalpUpper) == "01");
    for (const CustomizationChoice& style : hair)
        CHECK(std::any_of(tables.Elements(style.id).begin(), tables.Elements(style.id).end(),
                          [](const ChoiceElement& e) { return e.geoset == 1; }));
}

TEST_CASE("A particle emitter's geoset is switched though no submesh has it", "[m2][character]") {
    // 12.1 compares the emitter's id alone (`sub_1418BED50`), and 131 shipped
    // emitters name one no submesh of theirs has.
    m2::Model model;
    model.skinProfiles.resize(1);
    for (const u16 id : {u16{0}, u16{402}}) {
        auto& section = model.skinProfiles[0].submeshes.emplace_back();
        section.skinSectionId = id;
    }
    for (const u16 id : {u16{0}, u16{104}, u16{402}})
        model.particleGeosets.emplace_back().geoset = id;
    CHECK(DeclaredGeosets(model, 0) == std::vector<u16>{0, 104, 402});
}

TEST_CASE("An option nobody chose shows what goes with the rest", "[m2][character]") {
    // A style, the colour it takes, and one that a class or a race has of its
    // own. 10 has no colour, 11 has 21 or 22.
    const auto choice = [](u32 id, std::vector<std::vector<u32>> needs = {}) {
        CustomizationChoice c;
        c.id = id;
        c.requirement.needs = std::move(needs);
        return c;
    };
    ChrModelInfo body;
    body.options.resize(3);
    body.options[0].choices = {choice(10), choice(11)};
    body.options[1].choices = {choice(21, {{11}}), choice(22, {{11}}), choice(20, {{10}})};
    body.options[2].choices = {choice(30), choice(31), choice(32)};
    body.options[2].choices[0].requirement.classMask = 1 << 5;
    body.options[2].choices[1].requirement.raceMask = 1ull << 40;

    using Shown = std::vector<u32>;
    CHECK(ShownChoices(body, {}) == Shown{10, 20, 30});
    CHECK(ShownChoices(body, Shown{11}) == Shown{11, 21, 30});
    // What was chosen shows only with what it goes with, and then again.
    CHECK(ShownChoices(body, Shown{22}) == Shown{10, 20, 30});
    CHECK(ShownChoices(body, Shown{11, 22}) == Shown{11, 22, 30});
    CHECK(ShownChoices(body, {}, /*classId=*/6) == Shown{10, 20, 30});
    CHECK(ShownChoices(body, {}, /*classId=*/1, /*raceBit=*/40) == Shown{10, 20, 31});
    CHECK(ShownChoices(body, {}, /*classId=*/1, /*raceBit=*/3) == Shown{10, 20, 32});

    CHECK(ShownChoices(body, Shown{30}, /*classId=*/1, /*raceBit=*/3) == Shown{10, 20, 32});

    // An option with nothing that is allowed shows nothing, and so does one
    // that is not itself.
    body.options[1].requirement.needs = {{11}};
    CHECK(ShownChoices(body, {}) == Shown{10, 30});
    CHECK(ShownChoices(body, Shown{11}) == Shown{11, 21, 30});
    body.options[1].requirement = {};
    body.options[1].choices.pop_back();
    CHECK(ShownChoices(body, {}) == Shown{10, 30});

    // One to be earned can be chosen, and is nobody's to begin with.
    body.options[0].choices[0].requirement.earned = true;
    CHECK(ShownChoices(body, {}).front() == 11);
    CHECK(ShownChoices(body, Shown{10}).front() == 10);
    body.options[0].choices[0].requirement.earned = false;

    // What no player has, a skeleton's skin, goes by its first.
    for (CustomizationChoice& c : body.options[2].choices)
        c.requirement.forPlayers = false;
    CHECK(ShownChoices(body, Shown{11, 32}) == Shown{11, 21, 32});
    CHECK(ShownChoices(body, Shown{11}) == Shown{11, 21, 30});

    // Two that want each other's opposite end somewhere.
    body.options[0].choices = {choice(1, {{4}}), choice(2, {{3}})};
    body.options[1].choices = {choice(3, {{1}}), choice(4, {{2}})};
    CHECK(ShownChoices(body, {}).size() <= 3);
}

TEST_CASE("A choice gives way to what is worn over it", "[m2][character]") {
    ChrModelInfo body;
    body.options.resize(2);
    for (const u32 id : {10u, 11u, 12u})
        body.options[0].choices.push_back({.id = id});
    body.options[0].choices[1].hiddenBy = 1u << 1;
    body.options[0].choices[2].hiddenBy = 1u << 4;
    body.options[0].choices[2].standsIn = true;
    body.options[1].choices.push_back({.id = 20});

    using Shown = std::vector<u32>;
    CHECK(WornChoices(body, {11, 20}, 0) == Shown{11, 20});
    CHECK(WornChoices(body, {11, 20}, 1u << 1) == Shown{10, 20});
    CHECK(WornChoices(body, {11, 20}, 1u << 4) == Shown{11, 20});
    // The first gives way to the one that stands in for it, which itself stays.
    CHECK(WornChoices(body, {10, 20}, 1u << 1) == Shown{10, 20});
    CHECK(WornChoices(body, {10, 20}, 1u << 4) == Shown{12, 20});
    CHECK(WornChoices(body, {12, 20}, 1u << 4) == Shown{12, 20});
}

// ---------------------------------------------------------------------------
// Compositing
// ---------------------------------------------------------------------------

namespace {

// A layout with one 8×4 sheet for texture type 1 and two sections: the whole
// thing, and a 4×2 patch at (4, 2).
ChrModelInfo TinyModel() {
    ChrModelInfo m;
    m.id = 1;
    m.layoutId = 1;
    m.composites.push_back({/*textureType*/ 1, /*width*/ 8, /*height*/ 4});
    m.sections.push_back({/*sectionType*/ 0, 0, 0, 8, 4});
    m.sections.push_back({/*sectionType*/ 1, 4, 2, 4, 2});
    return m;
}

struct Picture {
    std::vector<u8> rgba;
    u32 width = 0, height = 0;
    bool oneBitAlpha = false;
};

Picture Solid(u32 w, u32 h, std::array<u8, 4> colour) {
    Picture p{{}, w, h};
    for (u32 i = 0; i < w * h; ++i)
        p.rgba.insert(p.rgba.end(), colour.begin(), colour.end());
    return p;
}

ImageFetch From(const std::map<u32, Picture>& files) {
    return [&files](u32 file) -> std::optional<SourceImage> {
        const auto it = files.find(file);
        if (it == files.end())
            return std::nullopt;
        return SourceImage{it->second.rgba, it->second.width, it->second.height, it->second.oneBitAlpha};
    };
}

using Pixel = std::array<int, 4>;
Pixel At(const ComposedTexture& sheet, u32 x, u32 y) {
    const u8* p = &sheet.rgba[(static_cast<size_t>(y) * sheet.width + x) * 4];
    return {p[0], p[1], p[2], p[3]};
}

} // namespace

TEST_CASE("A layer goes over the whole sheet or into its section", "[m2][character]") {
    const ChrModelInfo model = TinyModel();
    // The base is half the sheet's size and the piece twice its section's: both
    // are fitted, as the client's mip walk and its scaled paste do.
    const std::map<u32, Picture> files = {{10, Solid(4, 2, {200, 0, 0, 255})}, {11, Solid(8, 4, {0, 0, 200, 255})}};
    const std::vector<CompositePaste> pastes = {
        {.textureType = 1, .sectionMask = -1, .textureFileId = 10},
        {.textureType = 1, .layer = 1, .sectionMask = 2, .textureFileId = 11},
        {.textureType = 1, .layer = 2, .sectionMask = 0, .textureFileId = 11}, // of no section: not drawn
    };
    const std::vector<ComposedTexture> out = ComposeCharacter(model, pastes, From(files));
    REQUIRE(out.size() == 1);
    const ComposedTexture& sheet = out.front();
    CHECK(sheet.textureType == 1);
    CHECK(sheet.width == 8);
    CHECK(sheet.height == 4);
    REQUIRE(sheet.rgba.size() == 8u * 4u * 4u);
    CHECK(At(sheet, 0, 0) == Pixel{200, 0, 0, 255});
    CHECK(At(sheet, 0, 3) == Pixel{200, 0, 0, 255});
    CHECK(At(sheet, 7, 3) == Pixel{0, 0, 200, 255});
    CHECK(At(sheet, 3, 3) == Pixel{200, 0, 0, 255});
}

TEST_CASE("A section that stands for others takes its parts of the picture", "[m2][character]") {
    ChrModelInfo model = TinyModel();
    model.sections[0].partsMask = 1u << 1; // section 0 is section 1's patch of a whole sheet
    Picture whole = Solid(8, 4, {10, 10, 10, 255});
    for (u32 y = 2; y < 4; ++y)
        for (u32 x = 4; x < 8; ++x)
            whole.rgba[(y * 8 + x) * 4] = 99;
    const std::map<u32, Picture> files = {{10, whole}};
    const auto out = ComposeCharacter(model, std::vector<CompositePaste>{{.textureType = 1, .sectionMask = 1, .textureFileId = 10}},
                                      From(files));
    REQUIRE(out.size() == 1);
    CHECK(At(out[0], 4, 2) == Pixel{99, 10, 10, 255});
    CHECK(At(out[0], 0, 0) == Pixel{0, 0, 0, 0});
}

TEST_CASE("Each way a layer goes on", "[m2][character]") {
    const ChrModelInfo model = TinyModel();
    std::map<u32, Picture> files = {{10, Solid(8, 4, {200, 100, 40, 90})}};
    const auto over = [&](PasteMode mode, std::array<u8, 4> colour, bool oneBit = false) {
        files[11] = Solid(8, 4, colour);
        files[11].oneBitAlpha = oneBit;
        const std::vector<CompositePaste> pastes = {
            {.textureType = 1, .textureFileId = 10}, {.textureType = 1, .layer = 1, .mode = mode, .textureFileId = 11}};
        return At(ComposeCharacter(model, pastes, From(files)).at(0), 3, 1);
    };
    const Pixel base = {200, 100, 40, 90};
    // Alpha is the picture's own: a strand of hair with little of it keeps its
    // colour, where a blend over nothing would be black.
    CHECK(over(PasteMode::Copy, {50, 60, 70, 8}) == Pixel{50, 60, 70, 8});
    CHECK(over(PasteMode::Cut, {50, 60, 70, 128}) == base);
    CHECK(over(PasteMode::Cut, {50, 60, 70, 129}) == Pixel{50, 60, 70, 129});
    // The rest leave the sheet opaque, and an opaque pixel of theirs loses
    // what the client's rounding does.
    CHECK(over(PasteMode::Blend, {50, 60, 70, 0}) == Pixel{199, 100, 40, 255});
    CHECK(over(PasteMode::Blend, {50, 60, 70, 255}) == Pixel{50, 60, 70, 255});
    CHECK(over(PasteMode::Add, {100, 60, 70, 255}) == Pixel{254, 159, 110, 255});
    CHECK(over(PasteMode::Multiply, {128, 128, 128, 255}) == Pixel{100, 50, 20, 255});
    CHECK(over(PasteMode::Overlay, {128, 128, 128, 255}) == Pixel{200, 100, 40, 255});
    CHECK(over(PasteMode::Overlay, {255, 0, 0, 255}) == Pixel{254, 0, 0, 255});
    CHECK(over(PasteMode::Screen, {0, 255, 0, 255}) == Pixel{199, 254, 41, 255});
    CHECK(over(PasteMode::Item, {50, 60, 70, 128}, /*oneBit=*/true) == base);
    CHECK(over(PasteMode::Item, {50, 60, 70, 255}) == Pixel{50, 60, 70, 255});
    CHECK(over(PasteMode::Over, {50, 60, 70, 0}) == base);
    CHECK(over(PasteMode::Over, {50, 60, 70, 255}) == Pixel{50, 60, 70, 255});
}

TEST_CASE("A composite whose every source is missing produces nothing", "[m2][character]") {
    // Not a transparent sheet: an empty one would bind over whatever the model
    // already had and blank it.
    const std::vector<CompositePaste> pastes = {{.textureType = 1, .textureFileId = 10}};
    CHECK(ComposeCharacter(TinyModel(), pastes, From({})).empty());
}

// ---------------------------------------------------------------------------
// Collections models — the parts that are not in the character's own `.m2`.
//
// A Dracthyr's horns are twenty geosets of
// `item/objectcomponents/collections/collections_dracthyr_dt_m.m2`, a
// thirteen-bone rig against the character's two hundred and fifty-five. 12.1
// binds a piece that sets global 0x4000 by bone-name CRC (`BindToParentSkeleton`);
// about 90% of collections bones carry no key bone at all, so a key-bone pairing
// drove a tenth of the rig.
// ---------------------------------------------------------------------------

namespace {

m2::Model RigWithCrcs(std::initializer_list<::whiteout::u32> crcs, ::whiteout::i32 key = -1) {
    m2::Model model;
    for (const ::whiteout::u32 c : crcs) {
        m2::Bone b;
        b.boneNameCRC = c;
        b.keyBoneId = key;
        b.parentBoneId = static_cast<::whiteout::i16>(model.bones.size()) - 1;
        model.bones.push_back(b);
    }
    return model;
}

} // namespace

TEST_CASE("A skeleton-bound collections piece pairs by bone name CRC", "[m2][character]") {
    namespace wow = ::whiteout::flakes::renderer::profiles::wow;
    const m2::Model character = RigWithCrcs({0xA1, 0xB2, 0xC3, 0xD4, 0xE5});
    m2::Model piece = RigWithCrcs({0xC3, 0x99, 0xA1, 0xE5});
    piece.globalFlags.value = m2::GlobalFlag::ParentSkeletonBound;

    const auto binding = wow::BindCollectionsPiece(character, piece);
    CHECK(binding.skeletonBound);
    REQUIRE(binding.parentBone.size() == piece.bones.size());
    CHECK(binding.parentBone[0] == 2); // no key bone on either side, and it still pairs
    CHECK(binding.parentBone[1] == 0); // unmatched: the character's root
    CHECK(binding.parentBone[2] == 0);
    CHECK(binding.parentBone[3] == 4);
}

TEST_CASE("A collections piece ignores key bones and wraps its map at 8 bits", "[m2][character]") {
    namespace wow = ::whiteout::flakes::renderer::profiles::wow;
    // Matching key bones and different CRCs pair nothing.
    const m2::Model keyed = RigWithCrcs({0x1, 0x2}, 4);
    m2::Model piece = RigWithCrcs({0x7}, 4);
    piece.globalFlags.value = m2::GlobalFlag::ParentSkeletonBound;
    CHECK(wow::BindCollectionsPiece(keyed, piece).parentBone[0] == 0);

    // The client's map is a u8: a character bone past 255 aliases.
    m2::Model big;
    for (::whiteout::u32 i = 0; i < 300; ++i) {
        m2::Bone b;
        b.boneNameCRC = 1000 + i;
        big.bones.push_back(b);
    }
    m2::Model far = RigWithCrcs({1000 + 260});
    far.globalFlags.value = m2::GlobalFlag::ParentSkeletonBound;
    CHECK(wow::BindCollectionsPiece(big, far).parentBone[0] == 260 - 256);
}

TEST_CASE("A collections piece without 0x4000 keeps its own skeleton", "[m2][character]") {
    namespace wow = ::whiteout::flakes::renderer::profiles::wow;
    // Attachment -2: the character's origin, the piece's own bones and default sequence.
    const auto binding =
        wow::BindCollectionsPiece(RigWithCrcs({0xA1, 0xB2}), RigWithCrcs({0xA1, 0xB2}));
    CHECK_FALSE(binding.skeletonBound);
    CHECK(binding.parentBone.empty());
}

// ---------------------------------------------------------------------------
// Helmet scaling (global 0x200 + bone 0x1000), as 12.1 has it: the function is
// live, and its callers pass keys no HelmetAnimScaling row carries.
// ---------------------------------------------------------------------------

TEST_CASE("Helmet scaling scales a body's 0x1000 bones, and 12.1's keys scale nothing",
          "[m2][character][db2]") {
    namespace wowio = ::whiteout::flakes::io::wow;
    namespace stdfs = std::filesystem;
    const char* env = std::getenv("WDX_TEST_WOW_CORPUS");
    const stdfs::path root = env && *env ? stdfs::path(env) : stdfs::path("C:/Projects/WhiteoutLib/Corpus/WoW");
    const stdfs::path bodyPath = root / "character/pandaren/male/pandarenmale.m2";
    if (!stdfs::exists(root / "dbfilesclient/helmetanimscaling.db2") || !stdfs::exists(bodyPath)) {
        WARN("WoW corpus dbfilesclient/ or pandarenmale.m2 not found - skipping");
        return;
    }
    ::whiteout::flakes::io::FileContentProvider provider;
    provider.SetBasePath(root);
    wowio::HelmetAnimScalingTable table;
    REQUIRE(table.Load(provider));

    ::whiteout::utils::OsFileSystem vfs(bodyPath.parent_path().string());
    m2::Parser parser;
    const m2::Model body = parser.parse(vfs, bodyPath.string());
    REQUIRE(hasFlag(body.globalFlags.value, m2::GlobalFlag::HelmetAnimScaling));

    // A real relation for the Pandaren (race 24, which is its own stand-in).
    constexpr ::whiteout::u32 kPandaren = 24;
    const auto& rows = table.Rows();
    const auto row = std::find_if(rows.begin(), rows.end(), [&](const wowio::HelmetAnimScalingRow& r) {
        return r.raceId == table.LookupRace(kPandaren) && r.helmetGeosetVisDataId > 1;
    });
    REQUIRE(row != rows.end());

    std::vector<::whiteout::f32> weights;
    REQUIRE(wowio::ApplyHelmetAnimScaling(table, kPandaren, row->helmetGeosetVisDataId, body, weights));
    REQUIRE(weights.size() == body.bones.size());
    std::size_t scaled = 0;
    for (std::size_t i = 0; i < body.bones.size(); ++i) {
        const bool ear = (body.bones[i].flags & static_cast<::whiteout::u32>(m2::BoneFlag::HelmetAnimScaled)) != 0;
        CHECK(weights[i] == (ear ? row->amount : 1.0f));
        scaled += ear ? 1 : 0;
    }
    CHECK(scaled > 0);

    // The keys 12.1's two callers pass: the customization call's 0 and the head slot's 1.
    for (const ::whiteout::u32 key : {0u, 1u}) {
        std::vector<::whiteout::f32> none;
        CHECK_FALSE(wowio::ApplyHelmetAnimScaling(table, kPandaren, key, body, none));
        CHECK(none.empty());
    }

    // A body without 0x200 is untouched, whatever the key.
    m2::Model plain = body;
    plain.globalFlags.value = m2::GlobalFlag::None;
    std::vector<::whiteout::f32> untouched;
    CHECK_FALSE(wowio::ApplyHelmetAnimScaling(table, kPandaren, row->helmetGeosetVisDataId, plain, untouched));
    CHECK(untouched.empty());
}
