#pragma once

// ============================================================================
// Character `.m2` — what it is, and which of its submeshes draw.
//
// A World of Warcraft character model is not a finished model. It ships every
// hairstyle, every beard, every ear shape and every armour cut the race can
// wear, all in one `.skin`, and expects the game to choose one per group and
// hide the rest. It also leaves its body texture blank, because that texture is
// composited at runtime from the customisation the character was created with.
// Open one in a viewer with neither step and you get what the client would show
// if `CCharacterComponent` never ran: 26 hairstyles at once, over a white body.
//
// ---------------------------------------------------------------------------
// Detection
//
// The client never asks a model "are you a character". It asks the *display*
// record, and characters get a CCharacterComponent because the unit is a
// player. A viewer opens a file, so the question has to be answered from the
// file — and it can be, exactly, because the three slots the component fills
// are declared in the model:
//
//   CCharacterComponent::CreateBaseTexture       ReplaceTexture(1, base)   0x100340c00
//   CCharacterComponent::ProcessFinishedRequest  ReplaceTexture(6, hair)   0x10033a440
//   CCharacterComponent::ProcessFinishedRequest  ReplaceTexture(8, extra)  0x10033a440
//
// Type 1 is the composited body skin and every character body model declares
// it; types 6 and 8 are the hair and extra-skin overlays. A creature declares
// 11..13 instead (see WowReplaceableTextures) and an item 2..4, so the families
// do not overlap.
//
// ---------------------------------------------------------------------------
// Which submeshes draw
//
// `SkinSection::skinSectionId` is `group * 100 + value`, and one value of each
// group draws. 12.1's `ApplyCharacterCustomizationToModel` (0x1402E5BE0) keeps
// a value per group for 54 of them, hides 0 to 5500, shows the body, which is
// 0, and then of each group the one submesh its value names (0x1402DE7D0). A
// group nobody speaks for shows its `plain` value and one that is turned off
// its `off` value, both from the table at 0x143BED3B0, here kGeosetRest. Who
// speaks for a group is a choice of the body's or a worn item, which is
// character_equipment.h's to settle.
//
// `plain` is why a character has a head: 3202 is the head and 3201 the plate
// that closes the neck of a body without one, and the table says 2. It is also
// why a bald one has no hair: submesh 1 is a cap in the colour of the hair,
// drawn only where a hairstyle asks for value 1.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <array>
#include <span>
#include <vector>

namespace whiteout {
namespace m2 {
struct Model;
}
} // namespace whiteout

namespace whiteout::flakes::io::wow {

/// `M2Texture::type`. Zero names a file in the model; everything else is a slot
/// the game fills, and which family it belongs to says what kind of model this
/// is. Only the values this renderer acts on are named.
enum class M2TextureType : u32 {
    Filename = 0,
    Skin = 1,       ///< The composited character body texture.
    ObjectSkin = 2, ///< Cape and other item components.
    CharHair = 6,
    SkinExtra = 8, ///< Underwear / overlay sheet, composited like the body.
    Monster1 = 11,
    Monster2 = 12,
    Monster3 = 13,
    CharacterEyes = 19, ///< Retail; ChrModelMaterial gives it its own layout.
};

/// The three slots `CCharacterComponent` fills, in the order it fills them.
inline constexpr std::array<u32, 3> kCharacterTextureTypes = {1, 6, 8};

/// True when @p model declares any slot only a character component fills.
///
/// Cheap, and deliberately not path-based: `character/human/male/humanmale.m2`
/// and its `_hd` sibling both qualify, and so does a model that lives somewhere
/// else, while a cape or a creature in the same tree does not.
bool IsCharacterModel(const ::whiteout::m2::Model& model);

/// The group a `skinSectionId` belongs to, and its value within that group.
inline constexpr u16 GeosetGroupOf(u16 skinSectionId) {
    return static_cast<u16>(skinSectionId / 100);
}
inline constexpr u16 GeosetValueOf(u16 skinSectionId) {
    return static_cast<u16>(skinSectionId % 100);
}

/// The groups the client keeps a value for, and the last id it hides before it
/// shows any. Ids above that are left alone.
inline constexpr usize kGeosetGroups = 54;
inline constexpr u16 kGeosetBlankLimit = 5500;

/// What a group shows when it is turned off, and when nobody speaks for it.
struct GeosetRest {
    i8 off, plain;
};
inline constexpr std::array<GeosetRest, kGeosetGroups> kGeosetRest = {{
    {1, 1}, {1, 1}, {1, 1}, {0, 1}, {1, 1}, {0, 1}, {1, 1}, {1, 2}, {1, 1}, {0, 1}, {1, 1},
    {0, 1}, {1, 1}, {0, 1}, {0, 0}, {1, 1}, {0, 0}, {0, 0}, {1, 1}, {1, 1}, {0, 1}, {1, 1},
    {1, 1}, {1, 1}, {0, 0}, {0, 0}, {1, 1}, {0, 0}, {1, 1}, {0, 0}, {0, 0}, {0, 0}, {1, 2},
    {0, 1}, {0, 1}, {0, 0}, {0, 0}, {0, 0}, {0, 1}, {0, 0}, {0, 1}, {0, 1}, {0, 1}, {0, 1},
    {0, 1}, {0, 1}, {0, 1}, {0, 1}, {0, 1}, {0, 1}, {0, 1}, {0, 1}, {0, 1}, {0, 1},
}};

/// The value that draws in each group. 0 names no submesh, but in group 0,
/// where it is the body itself.
using DrawnGeosets = std::array<i16, kGeosetGroups>;
/// A group nothing of which draws.
inline constexpr i16 kGroupHidden = -1;

/// The ids @p drawn makes visible of those @p declared by the model. Sorted and
/// each once, ready for `M2ModelAdapter::SetVisibleGeosets`. The body is always
/// in it.
std::vector<u16> VisibleGeosets(const DrawnGeosets& drawn, std::span<const u16> declared);

/// A character nothing is known about: every group plain, less the three of
/// facial hair, whose 1 is a beard on an old model.
DrawnGeosets BareGeosets();

/// Every distinct `skinSectionId` in @p model's skin profile @p profileIndex
/// and every id one of its particle emitters is tied to (PGD1), sorted. What a
/// host offering a geoset picker lists, and what VisibleGeosets filters against.
std::vector<u16> DeclaredGeosets(const ::whiteout::m2::Model& model, usize profileIndex);

/// The last id a creature's display speaks for. Those above are always drawn.
inline constexpr u16 kCreatureGeosetLimit = 3299;

/// What a creature draws of the @p declared ids when its CreatureModelData
/// names a set of geosets: the client turns 1 to @ref kCreatureGeosetLimit off
/// and then on again those its display @p picked (`sub_1402EEF50`).
std::vector<u16> CreatureGeosets(std::span<const u16> declared, std::span<const u16> picked);

} // namespace whiteout::flakes::io::wow
