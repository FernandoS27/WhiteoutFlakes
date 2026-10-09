#pragma once

// ============================================================================
// A layer's texture set (EDIT_MODE_MATERIALS_DESIGN.md §7.6): the textures one
// of its maps steps through, as the Materials workspace shows and edits them.
//
// A set is no record of its own. It is the map's flipbook track read back —
// MDX `KMTF`, a texture-index channel on the layer whose key values are
// document textures — and which kind it is is where that track's keys live:
//
//  * a LOOP keys a global loop: a strip of frames, each shown for its own
//    milliseconds, running on its own clock under every animation;
//  * a KEYED set keys the animations: the map's own texture is the default,
//    which every animation shows until it keys another. The track holds from
//    key to key, so it takes None and Don't Interpolate alone.
//
// So a file that ships either reads as one with nothing converted, and what a
// set writes is exactly what `toMdx` exports. Device-free and UI-free, as
// material_edits.h is.
//
// WHICH MAP is `map` throughout: 0 the colour map, which every layer has, and
// 1 to 5 an HD or Crystal layer's other slots by position — normal, ORM,
// emissive, team colour, environment — each with a track of its own
// (`wem::LayerTextureChannel`). A map the layer has not has no set.
// ============================================================================

#include "edit/edit_step.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>

#include <span>
#include <string>
#include <vector>

namespace whiteout::flakes::edit {

class EditSession;

enum class TextureSetKind : u8 { Single, Loop, Keyed };

/// One frame of a loop: a document texture, and how long it shows.
struct LoopFrame {
    u32 texture = wem::kInvalidIndex;
    u32 ms = 0;
    bool operator==(const LoopFrame&) const = default;
};

/// One texture of a keyed set, and what keys it.
struct SetMember {
    u32 texture = wem::kInvalidIndex;
    u32 keys = 0;  ///< Keys naming it, each inside its animation's own window.
    u32 clips = 0; ///< Animations holding one.
};

/// One map's set, read off the document.
struct TextureSetView {
    /// False for a layer the profile's material does not have, or a map the
    /// layer does not.
    bool valid = false;
    TextureSetKind kind = TextureSetKind::Single;
    /// The map's own texture: a keyed set's default, a loop's still.
    u32 texture = wem::kInvalidIndex;
    u32 channel = kNoChannel; ///< The flipbook channel, once the table has one.

    // ---- A loop ----
    u32 loop = wem::kInvalidIndex; ///< The global loop its frames run on.
    /// What else runs on that loop: other tracks, and events. A loop with
    /// company keeps its length, so a set retimed there leaves for its own.
    u32 loopCompany = 0;
    std::vector<LoopFrame> frames;

    // ---- A keyed set ----
    /// The default first, then every keyed texture in the order the
    /// animations first key it.
    std::vector<SetMember> members;
    u32 keys = 0;  ///< Every key of the track, as `members` count them.
    u32 clips = 0; ///< Animations keying it.
};

/// The flipbook track of map @p map of layer @p layer of what @p profile binds
/// at @p slot.
wem::TrackTarget TextureTrack(wem::ProfileId profile, u32 slot, u32 layer, u32 map);

/// Whether @p target is a layer's flipbook track, of any of its maps: a key of
/// it names a document texture. A node's `TextureIndex` is a ribbon's cell,
/// which is no texture.
bool IsTextureTrack(const wem::TrackTarget& target, wem::geom::AttrType type);

TextureSetView TextureSetOf(const wem::Document& document, u32 model, wem::ProfileId profile, u32 slot, u32 layer,
                            u32 map);

/// The length of a loop of @p frames, in milliseconds.
u32 LoopMs(std::span<const LoopFrame> frames);

/// @p count paths counting up from the last number in @p first's file name,
/// its padding kept: `Water0001.blp`, `Water0002.blp`, ... — and, where the
/// number is not at the name's end, `Water_0001_Normal.tif`,
/// `Water_0002_Normal.tif`, ... Empty when the name holds no number.
std::vector<std::string> NumberedPaths(const std::string& first, u32 count);

/// Whether path @p a comes before @p b as a numbered run reads: a run of
/// digits compares by its value, so `Water9` is before `Water10`, and letters
/// without their case. The order several files picked at once are added in.
bool NumberedPathLess(const std::string& a, const std::string& b);

// ---- The journal's entries -----------------------------------------------------
//
// A set verb can touch a material's block (the still), the clip list (a loop
// of its own) and the keys, each of which the journal already has an entry
// for. So a verb returns those entries in the order it applied them, and they
// are committed as one step (`CommitTextureSet`).

struct TextureSetEdit {
    std::vector<EditStep> steps;
    bool empty() const {
        return steps.empty();
    }
};

/// The set of map @p map of layer @p layer made the loop of @p frames, in
/// order, the first starting at 0. The map's own texture becomes the first
/// frame's, which is what a still shows. A loop the set has to itself is
/// rewritten and takes the new length; one it shares is left when the length
/// changes, for a new global loop of the set's own. A keyed set's keys are
/// removed first. Empty, the document untouched, for no frames, a frame under
/// a millisecond or over a texture the document does not hold, and for the
/// loop the map already has; @p why receives a refusal's reason.
TextureSetEdit SetTextureLoop(wem::Document& document, u32 model, wem::ProfileId profile, u32 slot, u32 layer,
                              u32 map, std::span<const LoopFrame> frames, std::string* why = nullptr);

/// Frames appended to the map's loop — made one when it has none — over the
/// textures at @p paths, each found in the table or appended to it wrapping as
/// @p flags says, each shown @p ms.
TextureSetEdit AppendLoopFrames(wem::Document& document, u32 model, wem::ProfileId profile, u32 slot, u32 layer,
                                u32 map, std::span<const std::string> paths, u32 flags, u32 ms,
                                std::string* why = nullptr);

/// The map back to its one texture: its flipbook keys removed from every clip,
/// and the global loop they ran on with them when nothing else runs on it.
/// Empty when nothing keys it.
TextureSetEdit ClearTextureSet(wem::Document& document, u32 model, wem::ProfileId profile, u32 slot, u32 layer,
                               u32 map);

/// Every key of the map's set naming texture @p from names @p to, and the
/// map's own texture with them when it is @p from: nothing of the set names
/// @p from afterwards. An animation whose picture that changes detaches first,
/// as every key edit does.
TextureSetEdit ReplaceSetTexture(wem::Document& document, u32 model, wem::ProfileId profile, u32 slot, u32 layer,
                                 u32 map, u32 from, u32 to);

/// @p edit journalled as one undo step named @p label; inside a group already
/// open, as that group's. False for an empty one.
bool CommitTextureSet(EditSession& session, TextureSetEdit edit, std::string label);

// ---- What a keyed set is offered -------------------------------------------------
//
// A keyed set's textures are its default and whatever its keys name: a texture
// added to the set and not keyed yet is in neither, and the file has nowhere
// to keep it. The session does, until a key names it — by what the texture is
// rather than by its index, so a removal elsewhere never turns one into
// another. It is also what makes a layer read as a keyed set before its first
// key.

class TextureSetStaging {
public:
    /// Whether map @p map of layer @p layer is staged as a keyed set.
    bool Staged(const wem::Model& model, wem::ProfileId profile, u32 slot, u32 layer, u32 map) const;
    void Stage(const wem::Model& model, wem::ProfileId profile, u32 slot, u32 layer, u32 map);
    void Drop(const wem::Model& model, wem::ProfileId profile, u32 slot, u32 layer, u32 map);

    /// The document textures offered to the map, in the order they were.
    std::vector<u32> Offered(const wem::Document& document, u32 model, wem::ProfileId profile, u32 slot, u32 layer,
                             u32 map) const;
    /// @p texture offered to the map, staging it. Offered once.
    void Offer(const wem::Document& document, u32 model, wem::ProfileId profile, u32 slot, u32 layer, u32 map,
               u32 texture);
    void Withdraw(const wem::Document& document, u32 model, wem::ProfileId profile, u32 slot, u32 layer, u32 map,
                  u32 texture);

    /// A stack operation's old-layer -> new-layer map, followed by every map
    /// of each: a removed layer's entries go.
    void Remap(const wem::Model& model, wem::ProfileId profile, u32 slot, std::span<const u32> remap);

private:
    struct Entry {
        wem::ProfileId profile = wem::ProfileId::Generic;
        std::string slot; ///< The slot's name, its join key.
        u32 layer = 0;
        u32 map = 0;
        std::vector<wem::TextureRef> textures;
    };
    const Entry* Find(const wem::Model& model, wem::ProfileId profile, u32 slot, u32 layer, u32 map) const;
    Entry* Find(const wem::Model& model, wem::ProfileId profile, u32 slot, u32 layer, u32 map);

    std::vector<Entry> entries_;
};

/// What a key of a keyed set chooses from: @p view's members, then each of
/// @p offered that is not one of them.
std::vector<u32> SetTextures(const TextureSetView& view, std::span<const u32> offered);

} // namespace whiteout::flakes::edit
