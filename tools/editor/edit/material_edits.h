#pragma once

// ============================================================================
// The Materials workspace's edits (EDIT_MODE_MATERIALS_DESIGN.md §4, §5, §6,
// §10): make, copy, name and delete a material or a texture, bind a material in
// a profile, assign a geoset's material, and write a material's or a texture's
// values — each as one journal entry and its exact inverse.
//
// Device-free and UI-free, as node_edits.h is: every command takes the
// `wem::Document`, applies itself and returns the entry the journal stores.
//
// Two rules live here and nowhere else:
//
//  * §1.2 — a material edit writes the NATIVE block and re-derives the common
//    view through `MdxConverter::setMaterialBlock`, so the material stays
//    `InSync`. Nothing here calls `MutableCommon()`.
//  * §4.4 / §5.4 — a removal is WEM's operation (`RemoveSlot`,
//    `RemoveTexture`), whose referencer tables are normative. Nothing here
//    walks a second list; the snapshots only have to cover what those write.
// ============================================================================

#include "edit/material_game.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/anim/clip.h>
#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/native/mdx_native.h>
#include <whiteout/models/wem/profile.h>

#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

/// Whether the workspace edits @p profile's materials: a game with a
/// `MaterialGame` (Warcraft III, StarCraft II, Heroes).
bool IsMaterialProfile(wem::ProfileId profile);

/// A material appended to @p set, bound at @p slot at every look, carrying
/// @p native as its truth. Its common view is empty until its game's block
/// edit derives it.
u32 AppendMaterial(wem::ProfileMaterialSet& set, u32 slot, const std::string& name, wem::NativeMaterial native);

// ---- Names ------------------------------------------------------------------

enum class NameProblem : u8 { None, Empty, Taken };

/// Why @p name cannot be slot @p slot's: empty, or another slot has it (§1.4 —
/// the name is the join key `slotIndex` and `addSlot` look up).
NameProblem CheckMaterialName(const wem::Model& model, u32 slot, const std::string& name);

/// "<base> <n>", the first n no slot has.
std::string NewMaterialName(const wem::Model& model, const char* base = "Material");

/// "<name> copy", then "<name> copy 2", ...
std::string CopyMaterialName(const wem::Model& model, const std::string& name);

// ---- Who uses what ------------------------------------------------------------

struct SectionRef {
    u32 mesh = 0;
    u32 section = 0;
};

/// A slot's users (§4.4): its sections and its payload links. Its channels
/// animate it and die with it; they are counted, not users.
struct MaterialUsers {
    std::vector<SectionRef> sections;
    std::vector<u32> nodes;
    u32 channels = 0;

    usize count() const {
        return sections.size() + nodes.size();
    }
};
MaterialUsers UsersOfSlot(const wem::Model& model, u32 slot);

/// Whether @p set binds @p slot at every look.
bool SlotBound(const wem::Model& model, u32 slot, wem::ProfileId profile);

/// The slots that could replace @p slot for its users: bound at every look of
/// every set those users draw in — a section's `profiles`, and for a link every
/// set that binds @p slot. What `RemoveSlot` accepts, asked before rather than
/// learned from a refusal.
std::vector<u32> ReplacementSlots(const wem::Model& model, u32 slot);

/// Whether a section drawn in @p section's profiles can take @p slot (§4.6).
/// @p missing, when given, receives the first profile that does not bind it.
bool SectionCanUse(const wem::Model& model, const wem::MeshSection& section, u32 slot,
                   wem::ProfileId* missing = nullptr);

/// Whether @p profile draws slots @p a and @p b alike: the same slot, neither
/// bound, or materials equal by value — their names aside — and keyed alike.
bool SameMaterialIn(const wem::Document& document, u32 model, wem::ProfileId profile, u32 a, u32 b);

/// What the sections of @p sections that @p profile draws read as wearing
/// there, ascending: the slot each wears, or — for a slot that is a copy of
/// another's material in every profile the section is drawn in, and not of the
/// same one's in all, which is what a per-profile pick
/// (`SetSectionMaterialsIn`) leaves — the slot it copies in this one. Empty
/// when @p profile draws none of them.
std::vector<u32> SlotsShownIn(const wem::Document& document, u32 model, const std::vector<SectionRef>& sections,
                              wem::ProfileId profile);

/// Slots no section and no payload link names — what Purge removes.
std::vector<u32> UnusedSlots(const wem::Model& model);

/// Textures nothing in §7.4's table names — what Purge removes.
std::vector<u32> UnusedTextures(const wem::Document& document);

/// A texture's users in one model, each once, ascending: the slots a material
/// of which draws it, the slots a texture set of which names it in a key, and
/// the emitters' nodes.
struct TextureUsers {
    std::vector<u32> slots;
    std::vector<u32> sets;
    std::vector<u32> nodes;

    bool empty() const {
        return slots.empty() && sets.empty() && nodes.empty();
    }
};
TextureUsers UsersOfTexture(const wem::Document& document, u32 model, u32 texture);

/// The document texture a material's first layer draws, or `kInvalidIndex`:
/// the colour map a new material in another profile starts over (§4.5).
u32 ColourMapOf(const wem::Material& material);

/// A texture entry with the same file and replaceable id as @p texture, or
/// `kInvalidIndex` (§5.1: a duplicate is found, not made).
u32 FindTexture(const wem::Document& document, const wem::TextureRef& texture);

// ---- The forms' arithmetic (§7) ----------------------------------------------------

/// The document texture a layer draws as its colour map: the first sub-texture
/// whenever the layer has any, `textureId` only on a layer without — a v800
/// block. The renderer reads `subAt(0)` whenever the array is non-empty.
u32 ColourMapOfLayer(const wem::native::MdxLayer& layer);

/// Write @p layer's colour map WHERE IT IS READ (§7.3). The parser moves every
/// v900+ layer's texture into the first sub-texture and zeroes `textureId`, so
/// writing `textureId` on such a layer changes nothing on screen and nothing in
/// the file — the trap this function exists to be the one answer to.
void SetColourMap(wem::native::MdxLayer& layer, u32 texture);

/// The document texture @p layer's map @p map draws: 0 its colour map, and 1
/// to 5 an HD or Crystal layer's other slots by position (normal, ORM,
/// emissive, team colour, environment), which is how the renderer reads them.
/// `kInvalidIndex` for a map the layer has not.
u32 MapOfLayer(const wem::native::MdxLayer& layer, u32 map);
/// Write it where it is read. False, the layer untouched, for a map it has not.
bool SetMapOfLayer(wem::native::MdxLayer& layer, u32 map, u32 texture);

/// A stack operation's result: the whole new block, and the old-layer ->
/// new-layer map `setMaterialBlock` carries the channels and features through.
struct LayerEdit {
    wem::native::MdxMaterial block;
    std::vector<u32> remap;
    bool ok = false;
};

/// A layer after @p after: over its colour map at filter Blend, or over its six
/// slots for an HD layer, in the shape the block's other layers have.
LayerEdit AddLayer(const wem::native::MdxMaterial& block, u32 after);
/// A copy of @p layer right after it.
LayerEdit DuplicateLayer(const wem::native::MdxMaterial& block, u32 layer);
/// @p layer taken out. Refused for the last one: an empty MDX stack draws
/// untextured white, and a material that should not draw is a layer at alpha 0.
LayerEdit RemoveLayer(const wem::native::MdxMaterial& block, u32 layer);
/// @p layer swapped with the one above (@p up) or below it.
LayerEdit MoveLayer(const wem::native::MdxMaterial& block, u32 layer, bool up);
/// @p layers, ascending, put together before layer @p before, or last for one
/// past the end. Refused where that leaves every layer where it is.
LayerEdit MoveLayers(const wem::native::MdxMaterial& block, std::span<const u32> layers, u32 before);
/// The same for several @p layers at once, ascending: a copy of each after it,
/// or all of them taken out, refused when none would be left.
LayerEdit DuplicateLayers(const wem::native::MdxMaterial& block, std::span<const u32> layers);
LayerEdit RemoveLayers(const wem::native::MdxMaterial& block, std::span<const u32> layers);

/// What keys one layer of a material, as the number of clips that do (§7.5).
struct LayerAnimation {
    u32 alpha = 0;
    u32 flipbook = 0;
    u32 emissive = 0;
    u32 fresnelColour = 0;
    u32 fresnelOpacity = 0;
    u32 fresnelTeam = 0;
    u32 uv = 0;

    bool any() const {
        return alpha || flipbook || emissive || fresnelColour || fresnelOpacity || fresnelTeam || uv;
    }
};
/// Per layer ordinal of @p profile's material at @p slot, what the model's
/// channels key on it.
std::vector<LayerAnimation> AnimationOfSlot(const wem::Document& document, u32 model,
                                            wem::ProfileId profile, u32 slot);

/// The most UV sets any geoset of @p model carries — the range a layer's UV set
/// may name, and what a preview sample carries (§9.2). At least 1.
u32 WidestUvSetCount(const wem::Model& model);

/// A material's block written and its common re-derived, with no journal
/// entry: what a gesture does every frame it is held, before
/// `MakeMaterialValueEdit` pairs its first and last states.
bool ApplyMaterialBlock(wem::Document& document, u32 model, wem::ProfileId profile, u32 material,
                        const wem::native::MdxMaterial& block,
                        const std::vector<u32>& layerRemap = {}, std::string* why = nullptr);

// ---- Snapshots ------------------------------------------------------------------

/// Everything `RemoveSlot` can rewrite in one model (§4.4). Captured whole
/// rather than inverted: a removal renumbers every slot above it and can take a
/// set-local material with it.
struct MaterialAxisState {
    std::vector<std::string> slots;
    std::vector<wem::ProfileMaterialSet> sets;
    std::vector<std::vector<u32>> sectionSlots; ///< Per mesh, per section.
    std::vector<u32> linkNodes;                 ///< Nodes with a material link...
    std::vector<wem::NodePayload> linkPayloads; ///< ...and their payloads.
    std::vector<wem::TrackTarget> channelTargets; ///< Per channel.
    /// The soft bodies: the parts one keeps clear of and those that ride it
    /// name slots, and a rider let go renumbers its lumps.
    std::vector<wem::SoftBody> soft;
};

/// One sub-track's values, by where it sits.
struct SubTrackValues {
    u32 clip = 0;
    u32 container = 0;
    u32 track = 0;
    std::vector<u8> values;
};

/// Everything `RemoveTexture` can rewrite (§5.4): the table, every material,
/// the payloads with a texture link, and the key values of every
/// `TextureIndex` channel — by clip, container and sub-track, never whole clips,
/// which on a cinematic are megabytes of node tracks the removal never touched.
struct TextureAxisState {
    std::vector<wem::TextureRef> textures;
    std::vector<std::vector<std::vector<wem::Material>>> materials; ///< [model][set][material]
    struct Payload {
        u32 model = 0;
        u32 node = 0;
        wem::NodePayload payload;
    };
    std::vector<Payload> payloads;
    struct InitValue {
        u32 model = 0;
        u32 channel = 0;
        std::vector<u8> value;
    };
    std::vector<InitValue> initValues;
    std::vector<SubTrackValues> tracks;
};

// ---- The journal's entries (§10.1) ------------------------------------------------

/// New or Copy: a slot appended, a material appended to (and bound in) each set
/// listed, the textures that making it interned, and — for a copy — the
/// duplicated channels and sub-tracks. Everything at the ends of its array, so
/// undo pops exactly these (EDIT_MODE §11.3's argument for NodeAddEdit).
struct MaterialAddEdit {
    struct SetMaterial {
        wem::ProfileId profile = wem::ProfileId::Generic;
        wem::Material material;
    };
    struct Track {
        u32 clip = 0;
        u32 container = 0;
        wem::SubTrack track;
    };
    u32 slot = wem::kInvalidIndex;
    std::string name;
    std::vector<SetMaterial> materials;
    std::vector<wem::TextureRef> textures;
    std::vector<wem::AnimChannel> channels;
    std::vector<Track> tracks;

    bool empty() const {
        return slot == wem::kInvalidIndex;
    }
};

/// Add to <profile> (§4.5): one material appended to a set and bound at a slot
/// it did not bind.
struct MaterialBindEdit {
    u32 slot = wem::kInvalidIndex;
    wem::ProfileId profile = wem::ProfileId::Generic;
    std::shared_ptr<const wem::Material> material; ///< Shared, never null once filled.
    std::vector<wem::TextureRef> textures;

    bool empty() const {
        return slot == wem::kInvalidIndex;
    }
};

/// A slot's name, mirrored onto every bound material (§1.4).
struct MaterialRenameEdit {
    u32 slot = wem::kInvalidIndex;
    std::string before, after;

    bool empty() const {
        return slot == wem::kInvalidIndex;
    }
};

/// A material's values: the whole material before and after, and the targets of
/// the model's channels, which a stack operation renumbers or invalidates.
struct MaterialValueEdit {
    wem::ProfileId profile = wem::ProfileId::Generic;
    u32 material = wem::kInvalidIndex; ///< In that set's `materials`.
    std::shared_ptr<const wem::Material> before, after; ///< Shared, never null once filled.
    std::vector<wem::TrackTarget> targetsBefore, targetsAfter;
    /// Textures the edit interned — a Stock neutral the document did not have —
    /// at the end of the table, so undo pops them.
    std::vector<wem::TextureRef> textures;
    /// The keys a block taken from another material brought with it
    /// (`ReplaceMaterialFrom`): appended, as a copy's are, so undo pops them.
    std::vector<wem::AnimChannel> channels;
    std::vector<MaterialAddEdit::Track> tracks;

    bool empty() const {
        return material == wem::kInvalidIndex;
    }
};

/// Delete or Purge: one or more slots removed.
struct MaterialRemoveEdit {
    std::vector<u32> removed; ///< Old indices, ascending.
    std::vector<u32> remap;   ///< Old slot -> new, `kInvalidIndex` for a removed one.
    u32 invalidatedChannels = 0;
    MaterialAxisState before, after;

    bool empty() const {
        return removed.empty();
    }
};

/// The Geoset materials combos (§4.6).
struct SectionMaterialEdit {
    struct Change {
        SectionRef section;
        u32 before = wem::kInvalidIndex;
        u32 after = wem::kInvalidIndex;
    };
    std::vector<Change> changes;

    bool empty() const {
        return changes.empty();
    }
};

/// The Mesh form's material in one profile (EDIT_MODE_MESH_DESIGN.md §6.1), as
/// the entries it is, in the order they were written and are committed, inside
/// one group: a material of their own for sections that shared theirs, its
/// block in the profile, and the sections on it. A pick another slot already
/// answers is `sections` alone.
struct ProfileMaterialEdit {
    MaterialAddEdit own;
    MaterialValueEdit block;
    SectionMaterialEdit sections;

    bool empty() const {
        return own.empty() && block.empty() && sections.empty();
    }
};

/// New or Copy on the Textures tab: one entry appended.
struct TextureAddEdit {
    u32 texture = wem::kInvalidIndex;
    wem::TextureRef value;

    bool empty() const {
        return texture == wem::kInvalidIndex;
    }
};

/// The texture form (§8.1), and the materials its wrap word or path re-derived
/// (§6.3): one entry, so one undo puts both back.
struct TextureValueEdit {
    struct Rederived {
        u32 model = 0;
        wem::ProfileId profile = wem::ProfileId::Generic;
        u32 material = 0;
        wem::Material before, after;
    };
    u32 texture = wem::kInvalidIndex;
    wem::TextureRef before, after;
    std::vector<Rederived> materials;

    bool empty() const {
        return texture == wem::kInvalidIndex;
    }
};

/// Delete or Purge on the Textures tab.
struct TextureRemoveEdit {
    std::vector<u32> removed; ///< Old indices, ascending.
    std::vector<u32> remap;   ///< Old texture -> new.
    TextureAxisState before, after;

    bool empty() const {
        return removed.empty();
    }
};

// ---- The commands -------------------------------------------------------------------

/// New (§4.1): a slot named `Material <n>` at the end, bound in every carried
/// set to that profile's default over document texture @p colourMap, the
/// neutrals it needs interned. Empty when @p colourMap is not a texture of the
/// document, unless @p use is `Particles`: a StarCraft emitter's material
/// draws a colour layer until it is given one.
MaterialAddEdit AddMaterial(wem::Document& document, u32 model, u32 colourMap,
                            MaterialUse use = MaterialUse::Surface);

/// Copy (§4.2): a slot named `<name> copy`, bound in each set that binds @p slot
/// to a copy of that set's material, and animated as the source is — its
/// channels duplicated with fresh ids, and every sub-track joining them.
MaterialAddEdit CopyMaterial(wem::Document& document, u32 model, u32 slot);

/// Name (§4.3). Empty when @p name has a `CheckMaterialName` problem or is the
/// name the slot already has.
MaterialRenameEdit RenameMaterial(wem::Document& document, u32 model, u32 slot,
                                  const std::string& name);

/// Add to <profile> (§4.5): @p profile's default over the colour map of the set
/// that does bind @p slot. Empty when @p profile is not carried or already
/// binds the slot.
MaterialBindEdit AddMaterialToProfile(wem::Document& document, u32 model, u32 slot,
                                      wem::ProfileId profile);

/// Delete and Purge (§4.4, §4.7): each of @p slots through `RemoveSlot`, highest
/// first, their users taking @p replacement. Empty — and the document as it was
/// — when WEM refuses any of them; @p why receives its reason.
MaterialRemoveEdit RemoveMaterialSlots(wem::Document& document, u32 model, std::vector<u32> slots,
                                       u32 replacement, std::string* why = nullptr);

/// The Geoset materials combos (§4.6). Empty when no section changes, or when
/// one of them draws in a profile that does not bind @p slot.
SectionMaterialEdit SetSectionMaterials(wem::Document& document, u32 model,
                                        const std::vector<SectionRef>& sections, u32 slot);

/// @p slot's material in @p profile made a copy of @p source's there, its keys
/// with it: the channels that keyed the old one are invalidated, as a removed
/// layer's are, and the source's are duplicated onto @p slot. Empty when
/// either is not bound there, or the two already draw alike.
MaterialValueEdit ReplaceMaterialFrom(wem::Document& document, u32 model, wem::ProfileId profile, u32 slot,
                                      u32 source);

/// The Mesh form's material in one profile (EDIT_MODE_MESH_DESIGN.md §6.1):
/// the sections of @p sections that @p profile draws wear @p slot's material
/// there, and what they wore in every other profile they are drawn in. A
/// section has one slot, so where no slot is that combination already the
/// sections get one, with its block in @p profile a copy of @p slot's
/// (`ReplaceMaterialFrom`): a copy of the slot they wear, or that slot itself
/// when nothing else uses it and every block of it is a copy already, so that
/// no block that exists nowhere else is written over. One entry per material
/// the sections wore; none where nothing changes or @p profile does not bind
/// @p slot.
std::vector<ProfileMaterialEdit> SetSectionMaterialsIn(wem::Document& document, u32 model,
                                                       const std::vector<SectionRef>& sections,
                                                       wem::ProfileId profile, u32 slot);

/// A material's new native block (§6.1), as one entry. Empty when WEM refuses
/// the block or the material is unchanged.
MaterialValueEdit SetMaterialBlock(wem::Document& document, u32 model, wem::ProfileId profile,
                                   u32 material, const wem::native::MdxMaterial& block,
                                   const std::vector<u32>& layerRemap = {},
                                   std::string* why = nullptr);

/// A Reforged layer's sub-texture @p slot set to Warcraft III's stock neutral
/// for it (§7.4), interned as New does. One entry, the interning included.
MaterialValueEdit SetSlotToStock(wem::Document& document, u32 model, wem::ProfileId profile,
                                 u32 material, u32 layer, u32 slot);

/// Whether @p shader shades as Reforged HD: `HD` or `Crystal`.
bool ShadesAsHd(wem::native::MdxShaderType shader);

/// Whether a layer of @p block may take @p shader in @p profile (§7.2). A
/// Reforged model uses HD, Crystal, SD on HD and SD; a classic model SD alone.
/// Below v1100 the shader is the material's, and an HD material there is one
/// layer, so a stack of several cannot become HD.
bool ShaderAllowed(const wem::native::MdxMaterial& block, wem::ProfileId profile,
                   wem::native::MdxShaderType shader);

/// @p layer's shader set to @p shader, in one entry. Between the HD shaders and
/// the SD ones the layer is reshaped where the renderer reads it: six slots, the
/// colour map first and the stock neutrals after (interned as New does), or the
/// colour map alone. Below v1100 no layer names a shader — the material's name
/// says it — so the change is every layer's. Empty when `ShaderAllowed` says no
/// or nothing changed.
MaterialValueEdit SetLayerShader(wem::Document& document, u32 model, wem::ProfileId profile,
                                 u32 material, u32 layer, wem::native::MdxShaderType shader);

/// A texture animation on @p ordinal of what @p profile binds at @p slot, which
/// has none (CURVE §15): an unkeyed `UvAnimation` feature, whose rows the Curve
/// Editor and the TVAnim Editor then key. An ordinal is the block's layer on a
/// material with an MDX block, and a layer, a map or a stage of the common
/// view on one without (EDIT_MODE_TVANIM_DESIGN.md §1.5). It is not the native
/// block's to derive — MDX keeps UV motion in a TXAN the layer names, which
/// the export makes once a row is keyed — so it is written as the animation
/// import writes it, and an unkeyed one writes nothing. Empty when the ordinal
/// has one already.
MaterialValueEdit AddTextureAnimation(wem::Document& document, u32 model, wem::ProfileId profile, u32 slot,
                                      u32 ordinal);
/// A Fresnel feature on layer @p ordinal of a Warcraft III material, at the
/// layer's own fresnel fields, for the Curve Editor to key: the material
/// import makes one only where the static strength is not zero, and a block
/// edit keeps it once a channel joins it. Empty where the layer has one, or
/// is not a Reforged layer (HD, Crystal or SD on HD).
MaterialValueEdit AddFresnel(wem::Document& document, u32 model, wem::ProfileId profile, u32 slot, u32 ordinal);

/// What a gesture on a material captures before its first write (§6.2): the
/// material whole, and the channel targets a stack operation could move.
struct MaterialCapture {
    wem::ProfileId profile = wem::ProfileId::Generic;
    u32 material = wem::kInvalidIndex;
    wem::Material value;
    std::vector<wem::TrackTarget> targets;
};
MaterialCapture CaptureMaterial(const wem::Document& document, u32 model, wem::ProfileId profile,
                                u32 material);

/// Pair @p before with what the document holds now. Empty when the gesture put
/// everything back — compared by value through the reflection, not by a list
/// of fields.
MaterialValueEdit MakeMaterialValueEdit(const wem::Document& document, u32 model,
                                        MaterialCapture before);

/// New on the Textures tab (§5.1): @p texture appended. Empty for a duplicate,
/// which the caller selects instead (`FindTexture`).
TextureAddEdit AddTexture(wem::Document& document, const wem::TextureRef& texture);

/// Copy (§5.2): a second entry for the same image.
TextureAddEdit CopyTexture(wem::Document& document, u32 texture);

/// The texture form (§8.1): @p texture's new value, and every Warcraft III
/// material that names it re-derived (§6.3). Empty when nothing changed.
TextureValueEdit SetTexture(wem::Document& document, u32 texture, const wem::TextureRef& value);

/// Delete and Purge (§5.4): each through `RemoveTexture`, highest first, their
/// users taking @p replacement; the materials that named a removed entry
/// re-derived, since the replacement's wrap word is not the removed one's.
/// Empty, the document untouched, when WEM refuses.
TextureRemoveEdit RemoveTextures(wem::Document& document, std::vector<u32> textures,
                                 u32 replacement, std::string* why = nullptr);

// ---- StarCraft II and Heroes (EDIT_MODE_SC2_PROFILE_PLAN.md S4) -------------------

/// One `MAT_` layer slot. Its place in @ref M3LayerSlots is its slot number.
struct M3LayerSlot {
    const char* key; ///< Its catalog key.
    std::optional<wem::native::M3TextureLayer> wem::native::M3Standard::*layer;
};
/// The eighteen, in the engine's order.
std::span<const M3LayerSlot> M3LayerSlots();
/// A layer over document texture @p texture as the export makes a fresh one,
/// for an empty slot of @p profile's set of @p model.
wem::native::M3TextureLayer FreshM3Layer(const wem::Document& document, u32 model, wem::ProfileId profile,
                                         u32 texture);

/// A layer slot of any StarCraft material kind, as its form lists it: the
/// Art Tools' name for it, what it does, the name `material_m3_layer` gives
/// it, and how a layer Fill makes there reads its texture.
struct M3SlotInfo {
    const char* key;
    const char* tip;
    const char* command;
    wem::native::M3ColorChannelSelect channels = wem::native::M3ColorChannelSelect::RGB;
    wem::native::M3UVMappingMode mapping = wem::native::M3UVMappingMode::ExplicitUV0;
    /// The game reads the path alone (Splat terrain bake).
    bool pathOnly = false;
};
/// The slots @p block's form shows, in its record's order: a slot's place is
/// its number for @ref M3LayerAt. A Volume's noise maps, which its shader does
/// not read, are past them; a Volume Noise's are its slots 1 and 2.
std::span<const M3SlotInfo> M3SlotsOf(const wem::native::M3Material& block);
/// Layer slot @p slot of @p block, of whatever kind; null past its last.
std::optional<wem::native::M3TextureLayer>* M3LayerAt(wem::native::M3Material& block, u32 slot);
const std::optional<wem::native::M3TextureLayer>* M3LayerAt(const wem::native::M3Material& block, u32 slot);
/// The key of the slot whose layer a `MaterialLayer` channel on @p material
/// names by @p ordinal, as its form lists it; null where none does.
const char* M3LayerKey(const wem::Material& material, u32 ordinal);
/// The ordinal a `MaterialLayer` channel names layer slot @p slot of @p block
/// by, or `kInvalidIndex` where the slot is empty or takes none.
u32 M3LayerOrdinal(const wem::native::M3Material& block, u32 slot);

/// What an Art Tools map slot holds: an SC2 Bitmap samples a texture, an SC2
/// Color is one constant colour and alpha (layer flag 0x400, no path).
bool IsM3ColourLayer(const wem::native::M3TextureLayer& layer);
/// An SC2 Bitmap whose Procedural texture is the game's noise (LAYR +88, no
/// path) rather than a file.
bool IsM3NoiseLayer(const wem::native::M3TextureLayer& layer);
/// Whether the game draws the noise in slot @p slot of @p block: only a Volume
/// Noise's two noise maps; any other shader samples nothing there.
bool M3SlotTakesNoise(const wem::native::M3Material& block, u32 slot);
/// @p layer made an SC2 Color, as `ExportTextureLayer` writes one: the flag
/// set, the path, its video bit and the procedural texture dropped. A colour
/// of nothing (all zero, which a bitmap layer may carry unread) becomes opaque
/// white.
void SetM3LayerColour(wem::native::M3TextureLayer& layer);
/// @p layer made an SC2 Bitmap over @p path: the colour flag and the
/// procedural texture cleared, and the video bit as the exporter sets it, by a
/// `.ogv` or `.ogg` name.
void SetM3LayerTexture(wem::native::M3TextureLayer& layer, const std::string& path);
/// @p layer made an SC2 Bitmap over the game's noise, as a new Volume Noise's
/// maps are: no path, so no video bit, the Perlin volume (procedural texture 2)
/// unless the layer names one, and amplitude 0.9 and frequency 0.5 where the
/// layer states neither.
void SetM3LayerNoise(wem::native::M3TextureLayer& layer);
/// A new layer for a slot @p info describes, as picking its source makes one: over document
/// texture @p texture, or an opaque white SC2 Color where @p texture is
/// `kInvalidIndex`.
wem::native::M3TextureLayer NewM3SlotLayer(const wem::Document& document, u32 model, wem::ProfileId profile,
                                           const M3SlotInfo& info, u32 texture);

/// The kinds New makes on a StarCraft II or Heroes model (the Art Tools'
/// material types), in the order its menu lists them.
struct M3NewKind {
    wem::native::M3MaterialKind kind;
    const char* key;
    /// What the kind is for, and what New makes of it.
    const char* tip;
    const char* made;
    /// The material Name it starts as, "<name> <n>".
    const char* name;
    /// Made over the selected texture, and refused without one.
    bool needsTexture = false;
};
std::span<const M3NewKind> M3NewKinds();

/// @p kind as the Art Tools make a new one (their parameter defaults), for
/// @p profile's set of @p model. @p texture, a document texture or
/// `kInvalidIndex`, is a Displacement's normal map, a Splat terrain bake's
/// diffuse or a Lens flare's atlas; @p sections are the slots a Composite
/// draws, at full opacity.
wem::native::M3Material NewM3Block(const wem::Document& document, u32 model, wem::ProfileId profile,
                                   wem::native::M3MaterialKind kind, u32 texture, std::span<const u32> sections = {});

/// New ▸ <kind> on a StarCraft model: a slot named for the kind, bound in each
/// StarCraft II and Heroes set the document carries to `NewM3Block`. A
/// Standard is `AddMaterial`'s, in every game's set; another kind has no
/// Warcraft III form, so those sets leave the slot unbound (Add to <profile>
/// binds it). Empty for a Standard without a texture.
MaterialAddEdit AddM3Material(wem::Document& document, u32 model, wem::native::M3MaterialKind kind, u32 texture,
                              std::span<const u32> sections = {});
/// Whether a Composite can draw slot @p slot in @p profile: one the profile
/// binds to a Standard, Displacement, Terrain, Creep or Reflection (every
/// shipped StarCraft II REF_ is a composite's later section).
bool M3SectionAllowed(const wem::Model& model, wem::ProfileId profile, u32 slot);

/// A StarCraft material's block written and its common view re-derived
/// (`M3Converter::setMaterialBlock`), with no journal entry: a held gesture.
bool ApplyM3MaterialBlock(wem::Document& document, u32 model, wem::ProfileId profile, u32 material,
                          const wem::native::M3Material& block, std::string* why = nullptr);
/// The same, as one entry; a path the textures lacked is appended with it.
/// Empty when the library refuses the block or nothing changed.
MaterialValueEdit SetM3MaterialBlock(wem::Document& document, u32 model, wem::ProfileId profile, u32 material,
                                     const wem::native::M3Material& block, std::string* why = nullptr);

/// A layer's fresnel as the Art Tools' SC2 Bitmap shows it. The file holds what
/// Star2Exporter derives from it (`ExportFresnelMinMax`,
/// `ExportFresnelRotationAndMask`): the mode folded to standard or inverted,
/// min and max as the shader's bias and scale, a constant mode as a fixed
/// direction, the mask as one minus itself, and the transform bits.
struct M3Fresnel {
    enum class Mode : u8 { None, Standard, Inverted, ConstantStandard, ConstantInverted };
    Mode mode = Mode::None;
    f32 exponent = 1.0f;
    f32 min = 0.0f;
    f32 max = 1.0f;
    /// Fades in from 0 to 1 between min and max rather than spanning them.
    /// The file keeps no such bit: it is read back from bias and scale, and
    /// @p preferClamp settles the one pair both readings give alike.
    bool clampPosition = false;
    bool noMirror = false;  ///< LAYR 0x20000: one side of the mesh only.
    bool localSpace = false; ///< LAYR 0x10000: turns with the model.
    Vector2f rotation{0.0f, 0.0f};    ///< Yaw and pitch, in degrees.
    Vector3f mask{0.0f, 0.0f, 0.0f}; ///< Per axis, 1 holds the term still.
};
M3Fresnel ReadM3Fresnel(const wem::native::M3TextureLayer& layer, bool preferClamp = false);
void WriteM3Fresnel(const M3Fresnel& fresnel, wem::native::M3TextureLayer& layer);

/// A lens flare's sprites (`LFSB`) as the Art Tools' Lens Flare rollup shows
/// them. It has eight; the file holds the enabled ones alone, in order.
constexpr u32 kM3FlareSprites = 8;
/// A sprite as a new rollup starts it (`Star2LensFlareMaterialParamBlock`).
wem::native::M3SubFlare NewM3FlareSprite();
/// A fade's start and end, which the file holds as its start and a rate of one
/// over the span, 0 when the span is not positive (`Star2_ExportMaterial`).
Vector2f M3FlareFade(const Vector2f& startRate);
Vector2f M3FlareFadeRate(const Vector2f& startEnd);
/// The offset's angle (degrees, 0 to 360) and distance, which the file holds
/// as the vector they make.
Vector2f M3FlareOffset(const Vector2f& vector);
Vector2f M3FlareOffsetVector(const Vector2f& angleDistance);

/// The normal blending (`MAT_` v19+) of @p standard switched to @p masks of its
/// two masks (0, 1 or 2): its two bits, and the four factors per mask the game
/// requires with them. A mask newly on weighs its red channel.
void SetM3NormalBlend(wem::native::M3Standard& standard, u32 masks);

/// What restoring a MADD makes of it, as the view restores it: the record's
/// own standard (exact), a likeness inferred from its shader graph, or none.
struct MaddRestore {
    enum class State : u8 { Exact, Approximated, Refused };
    State state = State::Refused;
    wem::native::M3Material standard;
};
MaddRestore RestoreMadd(const wem::native::M3Material& block);

/// Convert to Standard (Q11): a MADD's block replaced by what its restore
/// draws, in one entry. Empty for one whose restore is refused.
MaterialValueEdit ConvertMaddToStandard(wem::Document& document, u32 model, wem::ProfileId profile, u32 material,
                                        std::string* why = nullptr);

// ---- Stepping ---------------------------------------------------------------------
//
// Each kind's undo and redo, for `EditStep` (edit_step.h) to dispatch to.

void Undo(wem::Document& document, const MaterialAddEdit& edit, u32 model);
void Redo(wem::Document& document, const MaterialAddEdit& edit, u32 model);
void Undo(wem::Document& document, const MaterialBindEdit& edit, u32 model);
void Redo(wem::Document& document, const MaterialBindEdit& edit, u32 model);
void Undo(wem::Document& document, const MaterialRenameEdit& edit, u32 model);
void Redo(wem::Document& document, const MaterialRenameEdit& edit, u32 model);
void Undo(wem::Document& document, const MaterialValueEdit& edit, u32 model);
void Redo(wem::Document& document, const MaterialValueEdit& edit, u32 model);
void Undo(wem::Document& document, const MaterialRemoveEdit& edit, u32 model);
void Redo(wem::Document& document, const MaterialRemoveEdit& edit, u32 model);
void Undo(wem::Document& document, const SectionMaterialEdit& edit, u32 model);
void Redo(wem::Document& document, const SectionMaterialEdit& edit, u32 model);
void Undo(wem::Document& document, const TextureAddEdit& edit, u32 model);
void Redo(wem::Document& document, const TextureAddEdit& edit, u32 model);
void Undo(wem::Document& document, const TextureValueEdit& edit, u32 model);
void Redo(wem::Document& document, const TextureValueEdit& edit, u32 model);
void Undo(wem::Document& document, const TextureRemoveEdit& edit, u32 model);
void Redo(wem::Document& document, const TextureRemoveEdit& edit, u32 model);

} // namespace whiteout::flakes::edit
