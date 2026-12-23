#pragma once

// ============================================================================
// What a keyed texture set is offered (EDIT_MODE_MATERIALS_DESIGN.md §7.6).
//
// A keyed set's textures are its default and whatever its keys name: a texture
// added to the set and not keyed yet is in neither, and the file has nowhere
// to keep it. The session does, until a key names it — by what the texture is
// rather than by its index, so a removal elsewhere never turns one into
// another. It is also what makes a layer read as a keyed set before its first
// key.
//
// The session holds one (`EditSession::TextureSets`); the set verbs that read
// it, and its members, are texture_sets.h's and texture_sets.cpp's.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/profile.h>

#include <span>
#include <string>
#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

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

} // namespace whiteout::flakes::edit
