// Character `.m2` support, the device-free half.
//
// Three rules, all from the 6.0.1 client:
//
//   * a model is a character model iff it declares texture type 1, 6 or 8 —
//     the three slots CCharacterComponent fills (0x100340c00, 0x10033a440)
//   * a `skinSectionId` is `group * 100 + value`, and one value per group draws
//     — CCharacterComponent::GeosRenderPrep (0x10033fa00)
//   * a composite sheet is built by pasting section-sized pieces in layer
//     order — CCharacterComponent::PasteToSection (0x10034b3f0)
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
#include <cstdlib>
#include <filesystem>

using namespace whiteout::flakes::io::wow;
using ::whiteout::u32;
namespace m2 = ::whiteout::m2;

namespace {

bool Visible(const std::vector<::whiteout::u16>& set, ::whiteout::u16 id) {
    return std::find(set.begin(), set.end(), id) != set.end();
}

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

TEST_CASE("The default selection is the naked body, one value per group",
          "[m2][character]") {
    // `humanmale_hd00.skin`'s declared set, trimmed to what the rule turns on
    // or off. 902/1002/1102 are the armour variants whose `01` the model does
    // not carry; 1502 is a cloak; 2 and 3 are hairstyles.
    const std::vector<::whiteout::u16> declared = {0,    2,    3,    102,  202,  302,  401,
                                                   402,  501,  502,  701,  702,  802,  902,
                                                   1002, 1102, 1301, 1302, 1501, 1502, 1701,
                                                   1801, 2001, 2002, 2201, 3201, 3202, 3301,
                                                   5101};
    const std::vector<::whiteout::u16> visible = VisibleGeosets(DefaultSelection(), declared);

    // The body is not a choice — GeosRenderPrep shows geoset 0 before it
    // consults anything.
    CHECK(Visible(visible, 0));
    // One value per group, and it is the first: bare hands, bare legs, bare
    // feet, no cloak, no belt buckle, bare torso.
    CHECK(Visible(visible, 401));
    CHECK(Visible(visible, 501));
    CHECK(Visible(visible, 1301));
    CHECK(Visible(visible, 1501));
    CHECK(Visible(visible, 1801));
    CHECK(Visible(visible, 2001));
    CHECK(Visible(visible, 2201));
    // Ears are the client's one exception: RemoveItem writes 702, not 701.
    CHECK(Visible(visible, 702));
    CHECK_FALSE(Visible(visible, 701));

    // Everything past the first value of its group stays hidden. This is the
    // whole point: without it a character draws every hairstyle at once. (Not
    // the face group, which is one head split in two — see below.)
    CHECK_FALSE(Visible(visible, 2));
    CHECK_FALSE(Visible(visible, 3));
    CHECK_FALSE(Visible(visible, 402));
    CHECK_FALSE(Visible(visible, 502));
    CHECK_FALSE(Visible(visible, 1302));
    CHECK_FALSE(Visible(visible, 1502));
    CHECK_FALSE(Visible(visible, 2002));

    // A group with no `01` is armour-only and contributes nothing rather than a
    // dangling id.
    CHECK_FALSE(Visible(visible, 802));
    CHECK_FALSE(Visible(visible, 902));
    CHECK_FALSE(Visible(visible, 1002));
    CHECK_FALSE(Visible(visible, 1102));

    // Facial hair is data-fed, not a `+1` fall-through: RemoveItem writes
    // `rec + 100/200/300` and variation 0 is "none". Same for the eye glow at
    // 1701, which is why every character used to look like a death knight.
    CHECK_FALSE(Visible(visible, 102));
    CHECK_FALSE(Visible(visible, 202));
    CHECK_FALSE(Visible(visible, 302));
    CHECK_FALSE(Visible(visible, 1701));

    // Above group 20 the client has no `m_geosets` slot, so the rule is
    // WoWModelViewer's: the `01` of each group, and the face group whole. 3201
    // and 3202 are one head between them — the small piece at the base of the
    // skull and the face above it — not two heads to pick from.
    CHECK(Visible(visible, 3201));
    CHECK(Visible(visible, 3202));
    CHECK(Visible(visible, 3301));
    CHECK(Visible(visible, 5101));
}

TEST_CASE("A customisation option owns its own ids and no others", "[m2][character]") {
    const std::vector<::whiteout::u16> declared = {0, 1, 2, 3, 401, 702, 703, 3201, 3202, 3203};
    CharacterGeosetSelection sel = DefaultSelection();
    // A Hair Style option over 1..3, an Ears option over 702/703, and a Face
    // Shape option over 3202/3203 — which never mentions 3201.
    for (const ::whiteout::u16 id : {1, 2, 3, 702, 703, 3202, 3203})
        sel.Control(id);
    sel.Show(3);
    sel.Show(703);
    sel.Show(3203);

    const std::vector<::whiteout::u16> visible = VisibleGeosets(sel, declared);
    CHECK(Visible(visible, 3));
    CHECK_FALSE(Visible(visible, 1));
    CHECK_FALSE(Visible(visible, 2));
    CHECK(Visible(visible, 703));
    CHECK_FALSE(Visible(visible, 702));
    CHECK(Visible(visible, 3203));
    CHECK_FALSE(Visible(visible, 3202));
    // The piece the option never names survives it. Narrowing the whole group
    // instead is what left a face-shaped hole where 3201 should be.
    CHECK(Visible(visible, 3201));
    // Untouched groups keep the default.
    CHECK(Visible(visible, 401));
    CHECK(Visible(visible, 0));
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
    // What was chosen stays, whatever it goes with.
    CHECK(ShownChoices(body, Shown{22}) == Shown{10, 22, 30});
    CHECK(ShownChoices(body, {}, /*classId=*/6) == Shown{10, 20, 30});
    CHECK(ShownChoices(body, {}, /*classId=*/1, /*raceBit=*/40) == Shown{10, 20, 31});
    CHECK(ShownChoices(body, {}, /*classId=*/1, /*raceBit=*/3) == Shown{10, 20, 32});

    // Two that want each other's opposite end somewhere.
    body.options[0].choices = {choice(1, {{4}}), choice(2, {{3}})};
    body.options[1].choices = {choice(3, {{1}}), choice(4, {{2}})};
    CHECK(ShownChoices(body, {}).size() == 3);
}

TEST_CASE("VisibleGeosets never names a geoset the model does not carry",
          "[m2][character]") {
    // The client asks for 901 whatever the model holds; a retail HD model
    // carries 902 and up. Emitting 901 anyway would hand the adapter an id no
    // submesh answers to.
    const std::vector<::whiteout::u16> declared = {0, 902, 903};
    const std::vector<::whiteout::u16> visible = VisibleGeosets(DefaultSelection(), declared);
    CHECK(visible.size() == 1);
    CHECK(visible[0] == 0);
    CHECK(std::is_sorted(visible.begin(), visible.end()));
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

std::vector<::whiteout::u8> SolidRGBA(::whiteout::u32 w, ::whiteout::u32 h,
                                      ::whiteout::u8 r, ::whiteout::u8 g, ::whiteout::u8 b,
                                      ::whiteout::u8 a) {
    std::vector<::whiteout::u8> px(static_cast<size_t>(w) * h * 4);
    for (size_t i = 0; i < px.size(); i += 4) {
        px[i] = r;
        px[i + 1] = g;
        px[i + 2] = b;
        px[i + 3] = a;
    }
    return px;
}

} // namespace

TEST_CASE("A composite pastes its base layer whole and its section layers in place",
          "[m2][character]") {
    const ChrModelInfo model = TinyModel();

    ResolvedAppearance appearance;
    // Layer 0: the skin, all-ones mask — one sheet covering the composite.
    appearance.pastes.push_back({1, 0, 0, -1, /*file*/ 10});
    // Layer 1: an overlay confined to section 1, half transparent.
    appearance.pastes.push_back({1, 1, 1, /*bit 1*/ 2, /*file*/ 11});

    const ImageFetch fetch = [](::whiteout::u32 file, std::vector<::whiteout::u8>& rgba,
                                ::whiteout::u32& w, ::whiteout::u32& h) {
        if (file == 10) {
            w = 8;
            h = 4;
            rgba = SolidRGBA(w, h, 200, 0, 0, 0); // alpha 0 on purpose — see below
            return true;
        }
        if (file == 11) {
            w = 4;
            h = 2;
            rgba = SolidRGBA(w, h, 0, 0, 200, 128);
            return true;
        }
        return false;
    };

    const std::vector<ComposedTexture> out = ComposeCharacter(model, appearance, fetch);
    REQUIRE(out.size() == 1);
    const ComposedTexture& sheet = out.front();
    CHECK(sheet.textureType == 1);
    CHECK(sheet.width == 8);
    CHECK(sheet.height == 4);
    REQUIRE(sheet.rgba.size() == 8u * 4u * 4u);

    auto at = [&](::whiteout::u32 x, ::whiteout::u32 y) {
        return &sheet.rgba[(static_cast<size_t>(y) * 8 + x) * 4];
    };

    // Outside the overlay: the base layer, forced opaque. A `.blp` whose alpha
    // channel is empty must not leave the body see-through.
    CHECK(at(0, 0)[0] == 200);
    CHECK(at(0, 0)[3] == 255);

    // Inside section 1: half of the blue overlay over the red base.
    const ::whiteout::u8* blended = at(5, 3);
    CHECK(blended[0] > 90);
    CHECK(blended[0] < 110);
    CHECK(blended[2] > 90);
    CHECK(blended[2] < 110);

    // Just outside the section rect, untouched.
    CHECK(at(3, 3)[0] == 200);
    CHECK(at(3, 3)[2] == 0);
}

TEST_CASE("A composite whose every source is missing produces nothing", "[m2][character]") {
    // Not a transparent sheet: an empty one would bind over whatever the model
    // already had and blank it.
    const ChrModelInfo model = TinyModel();
    ResolvedAppearance appearance;
    appearance.pastes.push_back({1, 0, 0, -1, 10});
    const ImageFetch none = [](::whiteout::u32, std::vector<::whiteout::u8>&, ::whiteout::u32&,
                               ::whiteout::u32&) { return false; };
    CHECK(ComposeCharacter(model, appearance, none).empty());
}

TEST_CASE("A source of a different size is resampled into its section",
          "[m2][character]") {
    // PasteToSection walks mips down to the section width and pastes 1:1, and
    // PasteScale covers the smaller case. Both come out as "fit the rect".
    const ChrModelInfo model = TinyModel();
    ResolvedAppearance appearance;
    appearance.pastes.push_back({1, 0, 0, -1, 10});
    appearance.pastes.push_back({1, 1, 1, 2, 11});

    const ImageFetch fetch = [](::whiteout::u32 file, std::vector<::whiteout::u8>& rgba,
                                ::whiteout::u32& w, ::whiteout::u32& h) {
        w = (file == 10) ? 4 : 8; // base half-size, overlay double-size
        h = (file == 10) ? 2 : 4;
        rgba = SolidRGBA(w, h, file == 10 ? 200 : 0, 0, file == 10 ? 0 : 200, 255);
        return true;
    };

    const std::vector<ComposedTexture> out = ComposeCharacter(model, appearance, fetch);
    REQUIRE(out.size() == 1);
    auto at = [&](::whiteout::u32 x, ::whiteout::u32 y) {
        return &out.front().rgba[(static_cast<size_t>(y) * 8 + x) * 4];
    };
    CHECK(at(0, 0)[0] == 200); // base stretched over the whole sheet
    CHECK(at(7, 3)[2] == 200); // overlay squeezed into the section rect
    CHECK(at(0, 3)[0] == 200); // and not outside it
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
