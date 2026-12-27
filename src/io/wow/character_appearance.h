#pragma once

// ============================================================================
// CharacterAppearance — choices in, composited textures out.
//
//   ShownChoices      what was chosen → one choice an option, as the game
//                     lets them go together
//   WornChoices       those → what is seen of them under what is worn
//   ChosenElements    those → what they do to the model
//   PastesOf          that → which `.blp` goes into which layer of which sheet
//   ComposeCharacter  those layers → one RGBA sheet per M2 texture type
//
// Only the last needs pixels, and none a device. Which submeshes draw is
// character_equipment.h's: the worn items have a say in it.
//
// The composite is what `CCharacterComponent::CreateBaseTexture` (0x100340c00)
// allocates and `PasteToSection` (0x10034b3f0) fills: one texture per slot the
// model leaves blank, built by pasting section-sized pieces into it. Retail
// moved the *source* of those pieces from CharSections to ChrCustomization but
// not the shape of the operation — a rect per section, layered in order.
//
// One detail carried over from PasteToSection rather than guessed: when the
// source is bigger than the section it targets, the client walks down mip
// levels until the widths match (`while (w > sectionWidth) { ++mip; w >>= 1; }`)
// and pastes 1:1; when it is smaller it scales up (`PasteScale`). Both come out
// as "resample the source to the section rect", which is what the paste does.
//
// The rules are retail 12.1.0.69587's, at the addresses given with each.
// ============================================================================

#include "io/wow/character_geosets.h"
#include "io/wow/chr_customization_table.h"
#include "whiteout/flakes/types.h"

#include <functional>
#include <optional>
#include <span>
#include <vector>

namespace whiteout::flakes::io::wow {

/// One `.blp` going into one layer of one composite.
struct CompositePaste {
    u32 textureType = 0; ///< Which composite — the `M2Texture::type` it binds to.
    u32 layer = 0;
    PasteMode mode = PasteMode::Copy;
    i64 sectionMask = -1; ///< As @ref CompositeLayer::sectionMask.
    u32 textureFileId = 0;
    u32 target = 0; ///< ChrModelTextureTargetID of the body's own; 0 for an item's.
};
/// In the order they are pasted in.
void SortPastes(std::vector<CompositePaste>& pastes);

/// A second model the chosen appearance puts on the character, posed from its
/// skeleton. See `ChoiceElement::skinnedModelFileId`.
struct SkinnedModelRef {
    u32 fileId = 0;
    i32 geoset = -1; ///< The one `skinSectionId` of that model this choice wants.
};

/// The choices @p model shows, in the order of its options (`sub_1402EB080`):
/// of each the one of @p made, where the class, the race (a RosterRace::bit; -1
/// for any) and the other choices allow it, else the first they do allow, which
/// is one to be earned only where all are. An option that is itself not
/// allowed, or has nothing that is, shows none.
///
/// One that only the game's own characters have goes by its first.
std::vector<u32> ShownChoices(const ChrModelInfo& model, std::span<const u32> made, u32 classId = 0,
                              i32 raceBit = -1);

/// @p shown as it is seen under what is worn, a bit per WornSlot
/// (`sub_1402E6100`): a Dracthyr's own shoulder plates make room for others.
std::vector<u32> WornChoices(const ChrModelInfo& model, std::vector<u32> shown, u32 worn);

/// The creature the choices @p shown make of a druid's animal, or null where
/// it is the body's own model.
const CreatureLook* CreatureLookOf(const ChrCustomizationTable& tables, std::span<const u32> shown);

/// The `.m2` the body @p model has with the choices @p shown.
u32 BodyFileOf(const ChrCustomizationTable& tables, const ChrModelInfo& model, std::span<const u32> shown);

/// @p made as the `.m2` @p file has it, one of @p model's: a hunched body is
/// hunched whatever was chosen, and an upright one upright.
std::vector<u32> ChoicesOnFile(const ChrCustomizationTable& tables, const ChrModelInfo& model,
                               std::span<const u32> made, u32 file);

/// What the choices @p shown do, geosets before materials before second models.
///
/// An element carrying `relatedChoiceId` applies only when that other choice is
/// also shown: face textures are per skin colour, and the table says so by
/// listing one element per (face, skin) pair. Of two that would fill the same
/// geoset group or the same texture target only one is used, the one that asks
/// for another choice before the one that does not, then the one of the lower
/// row (`sub_1402FF540`).
std::vector<const ChoiceElement*> ChosenElements(const ChrCustomizationTable& tables,
                                                 std::span<const u32> shown);

/// The body's own pictures, in the order they are pasted. A material for a
/// target @p model has no layer for is dropped.
std::vector<CompositePaste> PastesOf(const ChrCustomizationTable& tables, const ChrModelInfo& model,
                                     std::span<const ChoiceElement* const> chosen);

/// One finished sheet, ready to stage as a texture.
struct ComposedTexture {
    u32 textureType = 0;
    u32 width = 0, height = 0;
    std::vector<u8> rgba; ///< `width * height * 4`, top-left origin.
};

/// A decoded `.blp`, its pixels someone else's.
struct SourceImage {
    std::span<const u8> rgba;
    u32 width = 0, height = 0;
    bool oneBitAlpha = false; ///< Its file has one bit of alpha to a pixel.
};
/// Reads one by fileDataID; what it gives has to stay until the sheets are
/// done. Nothing when the file is missing or undecodable, which drops that
/// layer rather than the sheet.
using ImageFetch = std::function<std::optional<SourceImage>(u32 fileId)>;

/// Build every composite @p model declares that @p pastes, sorted, has a layer
/// for.
///
/// A composite with no layer resolved is skipped entirely, so the model keeps
/// whatever it had rather than gaining a transparent sheet.
std::vector<ComposedTexture> ComposeCharacter(const ChrModelInfo& model,
                                              std::span<const CompositePaste> pastes,
                                              const ImageFetch& fetch);

} // namespace whiteout::flakes::io::wow
