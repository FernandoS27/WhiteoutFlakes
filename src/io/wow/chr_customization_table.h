#pragma once

// ============================================================================
// ChrCustomizationTable — the client databases that dress a character `.m2`.
//
// A character model leaves two things blank that only the game can fill: which
// of its geosets draw, and what its body texture looks like. In Warlords both
// came out of `CharSections`, which is what the 6.0.1 client reverse-engineered
// in character_geosets.h reads. That table was removed in Shadowlands and the
// whole system was rebuilt around per-model *options* and *choices*, which is
// what a retail install ships and therefore what this reads.
//
// The chain, every step verified against the corpus dump for human male:
//
//   ChrRaceXChrModel   (race, sex)          → ChrModelID
//   ChrModel                                → CharComponentTextureLayoutID,
//                                             DisplayID, SkeletonFileDataID
//   CreatureDisplayInfo → CreatureModelData → the `.m2` fileDataID
//   ChrCustomizationOption  (by ChrModelID) → "Skin Color", "Hair Style", …
//   ChrCustomizationChoice  (by option)     → the pickable values
//   ChrCustomizationElement (by choice)     → geoset row and/or material row
//   ChrCustomizationGeoset                  → (GeosetType, GeosetID)
//   ChrCustomizationSkinnedModel            → (CollectionsFile, GeosetType, ID)
//   ChrCustomizationMaterial                → (TextureTarget, MaterialResources)
//   TextureFileData         (by resources)  → the `.blp` fileDataID
//   ChrCustomizationDisplayInfo             → (SpellShapeshiftForm, creature),
//                                             a look of a druid's animal
//   ChrCustomizationCondModel               → CreatureModelData, another `.m2`
//                                             for the same body: an Orc upright
//
// and, for where those textures go:
//
//   ChrModelMaterial     (by layout)        → one composite per M2 texture type
//   ChrModelTextureLayer (by layout)        → the layers of each composite
//   CharComponentTextureSections (by layout)→ the rect each section names
//
// Human male resolves to ChrModel 1, layout 103, a 2048×1024 type-1 composite,
// and `.m2` fileDataID 1011653 — which the community listfile confirms is
// `character/human/male/humanmale_hd.m2`.
//
// ---------------------------------------------------------------------------
// Two things this reader will not do
//
// **No Schema binding.** `Table::bind` matches every column one-to-one, so one
// added column in a later build takes the whole feature down. Every position
// below is a field index, checked against a shape only that layout has.
//
// **No path lookups.** Every join is by id, and every texture comes out as a
// fileDataID, because that is the only identity a retail root recognises.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <array>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace whiteout::database {
class Table;
}
namespace whiteout::flakes::io {
class IContentProvider;
class ProgressMonitor;
}

namespace whiteout::flakes::io::wow {

/// One rect of a composite sheet, from CharComponentTextureSections.
struct TextureSection {
    u32 sectionType = 0;
    u32 x = 0, y = 0, w = 0, h = 0;
    /// Not 0: a bit per section it stands for, each of which takes its own part
    /// of a picture that is the whole sheet's.
    u32 partsMask = 0;
};

/// One composite texture a model wants, from ChrModelMaterial. `textureType` is
/// the `M2Texture::type` it binds to — 1 for the body, 6 for hair, 19 for eyes.
struct CompositeTarget {
    u32 textureType = 0;
    u32 width = 0, height = 0;
};

/// How a picture goes on a sheet: ChrModelTextureLayer.BlendMode, as
/// `sub_140313350` has them. Those not listed no layer uses.
enum class PasteMode : u8 {
    Copy = 1, ///< Alpha and all.
    Cut = 2,  ///< A copy of what is more than half opaque.
    Add = 3,
    Multiply = 4,
    Overlay = 6,
    Screen = 7,
    Blend = 9,
    Item = 15, ///< Cut for a picture with one bit of alpha, else Blend.
    Over = 16, ///< Blend on a sheet that is itself see-through.
};

/// One layer of one composite, from ChrModelTextureLayer. Ordered by `layer`.
///
/// `sectionMask` is a bit per section type. A bit means "this layer's texture
/// is that section's rect"; all-ones means "the whole sheet", which is how the
/// base skin arrives as a single 2048×1024 file rather than eight pieces the
/// way Warlords pasted it. With none the layer is not drawn.
struct CompositeLayer {
    u32 textureType = 0;
    u32 layer = 0;
    PasteMode mode = PasteMode::Copy;
    u32 target = 0; ///< ChrModelTextureTargetID; matched against a material.
    i64 sectionMask = -1;
    /// A bit per WornSlot whose pictures this sheet takes, on a body whose skin
    /// takes none (@ref kChrModelPlain): a Dracthyr's tabard has its own.
    u32 itemSlots = 0;
};

/// Who may take a choice, from ChrCustomizationReq. A choice with no
/// requirement is open to everyone, which is what the defaults say.
struct ChoiceRequirement {
    /// Bit 0: a player may have it. Clear, only the game's own characters do.
    bool forPlayers = true;
    /// By an achievement, a quest or an item's look. A viewer has no account to
    /// ask, so it bars nobody; but it is not what a new character shows.
    bool earned = false;
    i32 classMask = -1; ///< A bit per ChrClasses id, from bit 0 for class 1.
    u64 raceMask = 0;   ///< A bit per RosterRace::bit; 0 for every race.
    /// Of each of these lists one choice has to be shown beside it.
    std::vector<std::vector<u32>> needs;

    bool Allows(u32 classId) const {
        return forPlayers && (classId == 0 || classMask == -1 || classMask == 0 ||
                              ((static_cast<u32>(classMask) >> (classId - 1)) & 1) != 0);
    }
    bool AllowsRace(i32 raceBit) const {
        return raceBit < 0 || raceMask == 0 || ((raceMask >> raceBit) & 1) != 0;
    }
    /// Whether it goes with the choices @p shown.
    bool Fits(std::span<const u32> shown) const;
    bool Met(u32 classId, i32 raceBit, std::span<const u32> shown) const {
        return Allows(classId) && AllowsRace(raceBit) && Fits(shown);
    }
};

/// One pickable value inside one option.
struct CustomizationChoice {
    u32 id = 0;
    u32 orderIndex = 0;
    u32 uiOrder = 0;  ///< Where the game's own menu lists it.
    std::string name; ///< Often empty — colour swatches are unnamed.
    /// The swatch, 0xAARRGGBB, one or two halves; 0 where there is none.
    std::array<u32, 2> swatch{};
    ChoiceRequirement requirement;
    /// ChrCustomizationVisReq: a bit per WornSlot it does not show with. The
    /// option's first shows instead; or, with @ref standsIn, it is this one
    /// that shows instead of the first.
    u32 hiddenBy = 0;
    bool standsIn = false;
};

/// One customisation axis of one model: "Hair Style", "Skin Color".
struct CustomizationOption {
    u32 id = 0;
    u32 orderIndex = 0;
    u32 categoryId = 0; ///< ChrCustomizationCategory: Face, Hair, Body, …
    bool toggle = false; ///< The game draws a check box: choice 0 off, 1 on.
    /// The others settle it, so there is nothing to pick: which display a
    /// Haranir moonkin's ears, brows and colour come to.
    bool settled = false;
    std::string name;
    ChoiceRequirement requirement;
    std::vector<CustomizationChoice> choices;
};

/// What one choice contributes. A choice usually has several, and each is
/// gated: `relatedChoiceId` non-zero means the element applies only when that
/// *other* choice is also selected. Face textures are per skin colour, and this
/// is how the table says so.
struct ChoiceElement {
    u32 relatedChoiceId = 0;
    /// The row of the geoset, the material or the skinned model it is, which
    /// settles which of two is used (@ref ChosenElements).
    u32 row = 0;
    i32 geoset = -1;        ///< skinSectionId, or -1.
    /// What @ref geoset's group shows once something worn turns it off; -1
    /// leaves that to the client's own table.
    i8 geosetWhenOff = -1;
    u32 materialTarget = 0; ///< ChrModelTextureTargetID, or 0.
    u32 materialResourcesId = 0;
    u32 textureFileId = 0; ///< The picture itself, on an old body, or 0.
    /// A *second model* this choice puts on the character, from
    /// ChrCustomizationSkinnedModel: the `.m2` and which of its geosets.
    ///
    /// Not everything a choice adds lives in the character's own `.m2`. A
    /// Dracthyr's horns are twenty geosets of
    /// `item/objectcomponents/collections/collections_dracthyr_dt_m.m2` — a
    /// thirteen-bone rig posed from the character's skeleton — and the
    /// character file declares no group 24 at all. A choice names one or the
    /// other, never both.
    u32 skinnedModelFileId = 0;
    i32 skinnedGeoset = -1; ///< skinSectionId inside that model, or -1.
    i8 skinnedWhenOff = -1; ///< As @ref geosetWhenOff, for @ref skinnedGeoset.
    /// ChrCustItemGeoModify: with this choice, a worn item that asks group
    /// `modifyGroup` for `modifyFrom` gets `modifyTo`. -1 where there is none.
    i8 modifyGroup = -1;
    u8 modifyFrom = 0;
    u8 modifyTo = 0;
    /// The look of a druid's animal, a @ref CreatureLook's id, and which
    /// SpellShapeshiftForm it is a look of.
    u32 displayId = 0;
    u32 form = 0;
    /// The `.m2` the body has with this choice instead of its own, or 0.
    u32 bodyFileId = 0;
};

/// A creature display, as far as a druid's animal needs one.
struct CreatureLook {
    u32 displayId = 0;
    u32 modelFileId = 0;
    std::array<u32, 4> textures{}; ///< For @ref kMonsterSkinTypes, 0 for none.
    u32 particleColor = 0;         ///< A ParticleColor row, or 0.
    /// CreatureModelData names a set of geosets, of which this display picks
    /// @ref geosets (@ref CreatureGeosets). Clear, everything draws.
    bool picksGeosets = false;
    std::vector<u16> geosets;
};

/// Everything the tables know about one character model.
struct ChrModelInfo {
    u32 id = 0;
    u32 raceId = 0; ///< From ChrRaceXChrModel; 0 when no race claims it.
    u32 sex = 0;
    u32 flags = 0; ///< See kChrModel* in character_equipment.h.
    u32 layoutId = 0;
    u32 displayId = 0;
    u32 modelFileId = 0; ///< The `.m2` this model is.
    /// One of before Warlords of Draenor, which its race no longer wears; it
    /// comes from old_body.h, not from a ChrModel row.
    bool old = false;
    u32 skeletonFileId = 0;
    /// A bit per WornSlot it can show something on, 0 for all: a Mechagnome has
    /// no boots, a Dracthyr nothing but shoulders, belt and tabard.
    u32 shownSlots = 0;
    std::vector<CompositeTarget> composites;
    std::vector<CompositeLayer> layers; ///< Sorted by (textureType, layer).
    std::vector<TextureSection> sections;
    std::vector<CustomizationOption> options;

    const TextureSection* Section(u32 sectionType) const;
    const CompositeTarget* Composite(u32 textureType) const;
};

class ChrCustomizationTable {
public:
    /// Read every table through @p provider. Idempotent after success; retries
    /// after failure, since the install may have been configured in between.
    ///
    /// Synchronous, on the caller's thread, next to a `.m2` parse that already
    /// blocks on IO. Roughly 300k rows across twelve tables.
    /// @param progress Optional. Fourteen tables and a third of a million
    ///        rows is long enough to need a bar, and this runs as a
    ///        background task so the host keeps drawing one.
    bool Load(IContentProvider& provider, ProgressMonitor* progress = nullptr);

    bool Loaded() const noexcept {
        return loaded_;
    }
    void Clear();

    /// The character model whose `.m2` is @p modelFileId, or null — which is
    /// the answer for every creature, doodad and item, and for a character
    /// model opened from a storage the tables did not come from. Of several that
    /// share it, the first a race claims; a body's other `.m2` is that body's too.
    const ChrModelInfo* ModelForFile(u32 modelFileId) const;

    /// The model @p raceId wears as body @p sex, or null. Two races can share
    /// one: the neutral Pandaren and both of the factions' do.
    const ChrModelInfo* ModelForRace(u32 raceId, u32 sex) const;

    /// The model with ChrModel id @p chrModelId, or null.
    const ChrModelInfo* Model(u32 chrModelId) const;
    /// The body whose options are the looks of the druid's @p form, a
    /// SpellShapeshiftForm id. Its first look is its own model, with options of
    /// its own; the others are creatures.
    const ChrModelInfo* ModelForForm(u32 form) const;
    const CreatureLook* Creature(u32 displayId) const;

    /// Every element of @p choiceId, in table order.
    std::span<const ChoiceElement> Elements(u32 choiceId) const;

    /// The `.blp` fileDataID behind @p materialResourcesId, preferring
    /// `UsageType == 0` (the diffuse sheet). Zero when nothing names it.
    u32 TextureFileFor(u32 materialResourcesId) const;

    usize ModelCount() const noexcept {
        return models_.size();
    }

private:
    /// Fill in @ref creatures_, whose displays the elements named.
    void ReadCreatures(IContentProvider& provider, const ::whiteout::database::Table& displays,
                       const ::whiteout::database::Table& models);

    bool loaded_ = false;
    /// One failed attempt is enough — see Load. Cleared with everything else.
    bool loadFailed_ = false;
    std::unordered_map<u32, ChrModelInfo> models_; ///< By ChrModelID.
    std::unordered_map<u32, u32> modelByFile_;     ///< `.m2` fileDataID → ChrModelID.
    std::unordered_map<u32, u32> modelByRace_;     ///< `race * 4 + sex` → ChrModelID.
    std::unordered_map<u32, u32> modelByForm_;     ///< SpellShapeshiftForm → ChrModelID.
    std::unordered_map<u32, CreatureLook> creatures_; ///< By display, those an element names.
    // Flattened, one contiguous run per choice — the same shape
    // CreatureSkinTable uses, and for the same reason: 36k elements is a lot of
    // little vectors.
    std::vector<ChoiceElement> elements_;
    struct Range {
        u32 begin = 0;
        u32 count = 0;
    };
    std::unordered_map<u32, Range> elementsByChoice_;
    std::unordered_map<u32, u32> textureByResources_;
};

} // namespace whiteout::flakes::io::wow
