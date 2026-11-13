#pragma once

// ============================================================================
// The Materials workspace's preview (EDIT_MODE_MATERIALS_DESIGN.md §9): a small
// `wem::Document` of its own — a sample surface wearing a copy of one material,
// and nothing of the model's geometry — spawned through the path the model is,
// so what the sample shows is what the model's surfaces get.
//
// Device-free: it builds a document, which is what the gates can reach. The
// cells that render it are ui/material_preview_pool.h.
// ============================================================================

#include "whiteout/flakes/enums.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/profile.h>

#include <optional>

namespace whiteout::flakes::edit {

enum class PreviewShape : u8 { Sphere, Box, Cylinder, Plane, Count };
enum class PreviewBackdrop : u8 { Checker, Scene, Black, White, Count };

/// The Preview group's options (§9.3). Per session, not per material: the
/// sample is a way of looking, not a property of what is looked at.
struct MaterialPreviewOptions {
    PreviewShape shape = PreviewShape::Sphere;
    PreviewBackdrop backdrop = PreviewBackdrop::Checker;
    /// 1, 2 or 4: every UV set scaled about the sample's UV centre.
    u32 tiling = 1;
    /// Off pins the sample at rest with its clock stopped, so it shows the
    /// static values the form edits.
    bool animate = false;
    /// A channel view for the preview's render only (§9.4). `Off` is shaded.
    DebugView view = DebugView::Off;
};

/// The views a preview of @p profile can answer: a Reforged or Definitive
/// material is drawn in HD and answers the PBR set; a classic one, and a
/// StarCraft II or Heroes one, the legacy set (§9.4).
inline DebugViewFamily PreviewFamilyOf(::whiteout::models::wem::ProfileId profile) {
    return ::whiteout::models::wem::IsWc3Hd(profile) ? DebugViewFamily::Pbr : DebugViewFamily::Legacy;
}

/// The sample's radius, in the source's units (§9.2). The model's own size
/// plays no part: a preview of a peasant's material and of a cinematic's look
/// the same.
inline constexpr f32 kPreviewRadius = 64.0f;

/// Where the preview's camera starts (§9.4): 30 degrees above and 35 around
/// the renderer's default, so a lit side and a shadowed side are both in frame.
/// The Plane shape faces it.
inline constexpr f32 kPreviewYawOffset = 0.61086524f;
inline constexpr f32 kPreviewPitch = 0.52359878f;

/// The two greys the checker backdrop is tinted, by a static geoset colour.
inline constexpr f32 kCheckerDark = 0.3f;
inline constexpr f32 kCheckerLight = 0.7f;

/// The file the backdrop wears, whatever the chain has: the placeholder a
/// missing file stages is white too, and the geoset colour tints either (§9.3).
inline constexpr const char* kBackdropTexture = "Textures/white.blp";

/**
 * @brief The preview document for @p profile's material at @p slot of
 *        `source.models[model]` (§9.1).
 *
 * - `profiles` is `{profile}`, the default too when the source was authored as
 *   MDX — so `toMdx` keeps the replaceable ids and the wrap words, which it
 *   does only for an MDX-authored default.
 * - `textures` is the source's table, whole and in order: the block names
 *   textures by document index, so a copy keeps every one valid. The checker's
 *   white is appended after it.
 * - One root bone, the sample (as many UV sets as the model's widest geoset,
 *   identical, with tangents) on slot 0, and the backdrop on slot 1.
 * - The material copied WHOLE — block, common, features, sync — not re-derived:
 *   the preview shows the document, not a second reading of it.
 * - The channels on the slot, retargeted to slot 0 with their ids; every clip
 *   driving the model, each keeping only the sub-tracks that join one of them
 *   and none of its events, so the preview's sequence n is the model's.
 *
 * Nullopt when the profile does not bind the slot.
 */
std::optional<::whiteout::models::wem::Document> BuildMaterialPreviewDocument(
    const ::whiteout::models::wem::Document& source, u32 model,
    ::whiteout::models::wem::ProfileId profile, u32 slot, const MaterialPreviewOptions& options);

/// The checker backdrop (§9.3) appended to @p model of @p document: an inward
/// box of half-side @p radius on a slot of its own, riding @p rigidNode, its two
/// greys tinted by static geoset colours, wearing an unlit white material in
/// @p profile's set (made when the model has none) for MDX @p version.
void AppendCheckerBackdrop(::whiteout::models::wem::Document& document, ::whiteout::models::wem::Model& model,
                           ::whiteout::models::wem::ProfileId profile, u32 version, f32 radius, u32 rigidNode);

/// The sample surface alone, as a mesh with one section on slot 0 drawn by
/// @p profile, @p radius across in the document's units. What G13 measures
/// (§14).
::whiteout::models::wem::Mesh BuildPreviewSample(PreviewShape shape, u32 uvSets, u32 tiling,
                                                 ::whiteout::models::wem::ProfileId profile,
                                                 f32 radius = kPreviewRadius);

/// The Materials workspace's selection (EDIT_MODE_MATERIALS_DESIGN.md §10.2):
/// the row of each list the form, the preview and the Library commands act on.
/// Not journalled: it is which row the form shows, not a selection to act on,
/// and it is clamped whenever a list changes. One row is always selected
/// while its list is non-empty.
struct MaterialSelection {
    u32 slot = ::whiteout::models::wem::kInvalidIndex;
    u32 texture = ::whiteout::models::wem::kInvalidIndex;
};

} // namespace whiteout::flakes::edit
