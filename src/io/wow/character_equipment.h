#pragma once

// ============================================================================
// CharacterEquipment — what a worn item does to a character model.
//
// The other half of dressing: character_appearance.h turns the body's own
// choices into submeshes and pastes, this turns the items worn over it into
// the same two and into models of their own. Device-free, so a test can ask it
// about one rule at a time.
//
// Read out of retail 12.1.0.69587; the addresses below are of that build.
//
//   which submeshes draw        sub_1402E7040, here DressGroups
//   which file of a resource    sub_1402E5520 (models), sub_1402E50C0 (textures)
//   which section, over which   the table at 0x1438D0840 and sub_1402ED8C0
//   pieces on the skeleton      sub_1402E85E0
//   where a weapon hangs        sub_1402F0A60, sub_1402F09D0, sub_143593230
//   how it hangs                sub_1402EF290, CM2Model_AnimateAttachments
//   what glows on it            ComponentUtilAddItemVisual, sub_1402EE120
//
// The tables behind it, each joined by id:
//
//   ItemDisplayInfo             the look: geoset numbers, models, flags
//   ItemDisplayInfoMaterialRes  (by display) → body section and its texture
//   ItemDisplayInfoModelMatRes  (by display) → the textures of its models
//   ModelFileData, TextureFileData          resources id → the files of it
//   ComponentModelFileData, ComponentTextureFileData
//                               which body, race and class a file is for
//   HelmetGeosetData            what a helm hides, by race
//   ChrRaces                    whose files a race without its own borrows
//   TransformMatrix             how a sheathed weapon is turned at its place
//   ItemVisualsXEffect          the models an enchant's look puts on a weapon
// ============================================================================

#include "io/wow/character_appearance.h"
#include "whiteout/flakes/types.h"

#include <array>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

namespace whiteout::m2 {
struct Model;
}

namespace whiteout::flakes::io {
class IContentProvider;
class ProgressMonitor;
} // namespace whiteout::flakes::io

namespace whiteout::flakes::io::wow {

/// Where an item is worn. The first eleven are the client's component ids and,
/// not by chance, ItemAppearance.DisplayType.
enum class WornSlot : u8 {
    Head,
    Shoulders,
    Shirt,
    Chest,
    Waist,
    Legs,
    Feet,
    Wrist,
    Hands,
    Back,
    Tabard,
    MainHand,
    OffHand,
};
inline constexpr usize kBodySlots = 11;
inline constexpr usize kWornSlots = 13;

/// ItemDisplayInfo.Flags this renderer acts on.
inline constexpr u32 kDisplayNoShape = 0x100000; ///< Its textures ask for no submesh.
inline constexpr u32 kDisplayFullSleeves = 0x1000000;
inline constexpr u32 kDisplayBareForearm = 0x2000000;
inline constexpr u32 kDisplayTabardUnder = 0x200;
inline constexpr u32 kDisplayTabardShort = 0x200000;
inline constexpr u32 kDisplayMirrorOff = 0x100;   ///< Mirrored in the off hand.
inline constexpr u32 kDisplayMirrorMain = 0x400;  ///< Mirrored in the main hand.
inline constexpr u32 kDisplaySheathMirror = 0x800; ///< The other way round when sheathed.
inline constexpr u32 kDisplaySheathTurn = 0x1000; ///< Half a turn along itself when sheathed.
inline constexpr u32 kDisplayNotInHand = 0x4000;  ///< Shows only while sheathed.
inline constexpr u32 kDisplayOpenHand = 0x8000;   ///< The fingers do not close on it.
inline constexpr u32 kDisplayCoversLeft = 0x400000;  ///< Hides what is sheathed on the left.
inline constexpr u32 kDisplayCoversRight = 0x800000; ///< And on the right.

/// ChrModel.Flags.
inline constexpr u32 kChrModelBareFeet = 0x1;    ///< No section 7: hooves and paws.
inline constexpr u32 kChrModelUnderwear = 0x4;   ///< Group 14 is its loincloth.
inline constexpr u32 kChrModelAccessory = 0x10;  ///< Has section 8.
inline constexpr u32 kChrModelPlain = 0x60; ///< Both bits: no item reshapes it or paints its skin.
inline constexpr u32 kChrModelNoBackPiece = 0x80; ///< Takes no piece of kind 2 or 4.

/// One ItemDisplayInfo row, as far as it is used.
struct ItemDisplay {
    u32 id = 0;
    u32 itemVisual = 0;
    u32 particleColor = 0;
    u32 sheatheTransform = 0;
    u32 flags = 0;
    std::array<u32, 2> modelResources{};
    std::array<u32, 2> modelMaterials{};
    std::array<u32, 2> helmetVis{}; ///< By body: male, female.
    std::array<i8, 2> modelType{-1, -1};
    i16 geosetOverride = -1;
    std::array<i16, 6> geoset{};
    std::array<i16, 6> pieceGeoset{};
};

/// A texture an item pastes on the body.
struct SectionMaterial {
    u32 display = 0;
    u32 resources = 0;
    u8 section = 0;
};
/// A texture one of an item's models wears.
struct ModelMaterial {
    u32 display = 0;
    u32 resources = 0;
    u8 textureType = 0;
    u8 modelIndex = 0;
};
/// One file of a resources id, and the bodies it is for. Zero and `kAnyBody`
/// say "any"; a file no component table mentions is for all of them.
struct ComponentFile {
    u32 resources = 0;
    u32 file = 0;
    u16 raceId = 0;
    u8 body = 3;
    u8 classId = 0;
    i8 position = -1;
    u8 usage = 0; ///< TextureFileData.UsageType; 0 is the picture itself.
};
struct HelmetRule {
    u32 vis = 0;
    i16 raceId = 0; ///< 0: every race @ref races selects.
    i8 group = 0;
    i8 races = 0;  ///< HelmetGeosetData.RaceBitSelection: 1, 2 or 3 (all).
    i8 needs = -1; ///< Only while this group is off, and then nothing draws.
};
/// Whose files a race borrows when an item has none for it, by body.
struct RaceFallback {
    u32 raceId = 0;
    struct Body {
        u16 raceId = 0;
        u8 body = 0;
    };
    std::array<Body, 2> models{};
    std::array<Body, 2> textures{};
    u8 alliance = 2; ///< 0 Alliance, 1 Horde, 2 neither.
};

/// How a sheathed weapon is turned at its place: a TransformMatrix row, angles
/// in degrees.
struct SheathPose {
    u32 id = 0;
    std::array<f32, 3> position{};
    f32 yaw = 0.0f, pitch = 0.0f, roll = 0.0f;
    f32 scale = 1.0f;
};

/// A model an ItemVisuals look puts on a weapon: a row of ItemVisualsXEffect.
struct WeaponGlow {
    u32 visual = 0;
    i8 subclass = -1; ///< Item's, or -1 for a weapon with no rows of its own.
    u8 place = 0;     ///< See @ref PlaceGlow.
    u32 fileId = 0;
    f32 scale = 1.0f;

    bool operator==(const WeaponGlow&) const = default;
};

/// The rows, in any order. What @ref EquipmentTables::Load fills from an
/// install and a test fills by hand.
struct EquipmentRows {
    std::vector<ItemDisplay> displays;
    std::vector<SectionMaterial> sections;
    std::vector<ModelMaterial> modelMaterials;
    std::vector<ComponentFile> models;
    std::vector<ComponentFile> textures;
    std::vector<HelmetRule> helmets;
    std::vector<RaceFallback> races;
    std::vector<SheathPose> sheathPoses;
    std::vector<WeaponGlow> glows;
};

/// The rows, sorted for the joins. A value, as the other tables are: it belongs
/// to the install it was read from.
class EquipmentTables {
public:
    /// Read from @p provider. Latches success and failure both; Clear() for
    /// another install.
    bool Load(IContentProvider& provider, ProgressMonitor* progress = nullptr);
    void Adopt(EquipmentRows rows);
    void Clear();
    bool Loaded() const noexcept {
        return loaded_;
    }

    const ItemDisplay* Display(u32 id) const;
    std::span<const SectionMaterial> Sections(u32 display) const;
    std::span<const ModelMaterial> Materials(u32 display) const;
    std::span<const HelmetRule> Helmet(u32 vis) const;
    const RaceFallback* Race(u32 raceId) const;
    const SheathPose* Pose(u32 id) const;
    /// What look @p visual puts on a weapon of @p subclass, -1 for no weapon.
    std::vector<WeaponGlow> Glows(u32 visual, i8 subclass) const;

    /// The model of @p resources for a body; @p position -1 takes any.
    u32 ModelFile(u32 resources, u32 raceId, u32 body, u32 classId, i32 position) const;
    /// The picture of @p resources for a body.
    u32 TextureFile(u32 resources, u32 raceId, u32 body, u32 classId) const;

private:
    bool loaded_ = false;
    bool loadFailed_ = false;
    EquipmentRows rows_;
    std::unordered_map<u32, u32> displayAt_;
};

/// Item.SheatheType: the place a weapon hangs by. The numbers it does not list
/// (thrown, fist weapons, off-hand items) hang nowhere.
enum class Sheath : u8 {
    None = 0,
    Back = 1,       ///< A two-hander, hilt up over the shoulder.
    Staff = 2,      ///< Across the back the other way.
    Hip = 3,
    Shield = 4,
    Crossbow = 5,
    StaffRight = 11,
};
/// What a player asks for instead of the weapon's own place.
enum class SheathChoice : u8 { Default, Back, Side, Hidden };

/// Where a weapon of @p sheatheType hangs under @p choice (12.1's sheathed
/// category). @p itemClass and @p subclass are Item's.
u8 SheathPlace(u32 sheatheType, SheathChoice choice, u32 itemClass, u32 subclass);

/// A weapon or a shield in, or hung for, a hand.
struct HeldItem {
    u32 display = 0;
    i32 grip = -1;   ///< The hand's attachment: 1 right, 2 left, 0 a shield's.
    bool sheathed = false;
    u8 sheath = 0;   ///< @ref SheathPlace's, read while @ref sheathed.
    u32 visual = 0;  ///< ItemVisuals id of its enchant look, for an item with none of its own.
    i8 subclass = -1; ///< Item's, of a weapon.

    bool operator==(const HeldItem&) const = default;
};

/// Everything a character wears.
struct CharacterOutfit {
    std::array<u32, kBodySlots> display{}; ///< ItemDisplayInfo ids by WornSlot; 0 is nothing.
    u32 leftShoulder = 0;                  ///< Another display for the left one; 0 is the same.
    std::array<HeldItem, 2> held{};

    u32 On(WornSlot slot) const {
        return display[static_cast<usize>(slot)];
    }
    void Wear(WornSlot slot, u32 id) {
        display[static_cast<usize>(slot)] = id;
    }
    bool Empty() const;
    bool operator==(const CharacterOutfit&) const = default;
};

/// The character the items go on.
struct DressedBody {
    u32 raceId = 0;
    u32 sex = 0;
    u32 classId = 0;
    u32 modelFlags = 0;
    bool upright = false; ///< An Orc or Undead standing straight: other shoulders.
    std::span<const u16> declared;               ///< The submeshes the model has.
    std::span<const ChoiceElement* const> chosen; ///< The elements of the choices made.
    std::span<const CompositeLayer> layers;       ///< The sheets its look is put together from.

    bool Plain() const {
        return (modelFlags & kChrModelPlain) == kChrModelPlain;
    }
};

/// How a held model sits at its attachment.
struct HeldPose {
    bool mirrored = false; ///< Across its own y, winding and all.
    bool turned = false;   ///< Half a turn about its own x.
    std::array<f32, 3> position{};
    f32 yaw = 0.0f, pitch = 0.0f, roll = 0.0f; ///< Degrees.
    f32 scale = 1.0f;

    bool operator==(const HeldPose&) const = default;
};
/// @p pose as the matrix between a model and its attachment, vectors on the left.
Matrix44f PoseMatrix(const HeldPose& pose);

/// Where @ref WornModel::attachment is not an attachment of the character.
inline constexpr i32 kOnSkeleton = -2;

/// A model an item adds.
struct WornModel {
    u32 fileId = 0;
    /// A second model the body itself has, by its choices; @ref slot says nothing.
    bool ofBody = false;
    WornSlot slot = WornSlot::Head;
    u8 index = 0; ///< Which of the display's two models.
    i32 attachment = kOnSkeleton;
    /// On the skeleton: the submeshes that draw, and no others. On an
    /// attachment: empty, or the one submesh of its group that draws.
    std::vector<u16> geosets;
    std::vector<std::pair<u32, u32>> textures; ///< (M2 texture type, file).
    u32 particleColor = 0;
    HeldPose pose;
    std::vector<WeaponGlow> glows;
    i8 subclass = -1; ///< Of the weapon it is.

    bool operator==(const WornModel&) const = default;
};

/// A group no item touched: the body's own rule answers for it.
inline constexpr i16 kGroupUntouched = -100;
/// A group an item empties.
inline constexpr i16 kGroupHidden = -1;

struct ResolvedEquipment {
    /// By geoset group: the value that draws, or one of the two above.
    std::array<i16, kGeosetGroupCount> group;
    std::vector<CompositePaste> pastes; ///< After the body's own.
    u32 capeTexture = 0;                ///< The character's texture type 2.
    std::vector<WornModel> models;
    /// The body's own second models, with what the items leave of them. Holds
    /// only while something is worn.
    std::vector<SkinnedModelRef> skinned;
    std::vector<WornSlot> missing; ///< Worn, and the install has no row for it.
    /// Whether the right and the left hand close on what they hold.
    std::array<bool, 2> closedHands{};

    ResolvedEquipment() {
        group.fill(kGroupUntouched);
    }
};

/// Whether @p choices hold the straight back an Orc, a Mag'har Orc or an
/// Undead can pick. Shoulders then hang from two other attachments.
bool IsUpright(std::span<const u32> choices);

/// Dress @p body in @p outfit.
ResolvedEquipment ResolveEquipment(const EquipmentTables& tables, const DressedBody& body,
                                   const CharacterOutfit& outfit);

/// Where a glow hangs on its weapon.
struct GlowPlace {
    std::optional<i32> attachment; ///< The weapon's, or its origin.
    std::array<f32, 3> position{};
};
/// Places 1 to 5 and 8 are the attachments from 0, 6 and 7 the two ends of the
/// weapon's trail, off a blade's own the fixed step along it the client takes.
/// Null where the weapon has no such attachment.
std::optional<GlowPlace> PlaceGlow(const ::whiteout::m2::Model& weapon, const WornModel& worn,
                                   const WeaponGlow& glow);

/// @p visible, as VisibleGeosets gives it, with the groups the items decide
/// replaced by what they say.
std::vector<u16> DressGeosets(std::vector<u16> visible, const ResolvedEquipment& worn,
                              std::span<const u16> declared);

} // namespace whiteout::flakes::io::wow
