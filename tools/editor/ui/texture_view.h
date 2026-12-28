#pragma once

// ============================================================================
// A document texture as a picture: where its image comes from, and the
// helpers that draw it into a pane. The Materials and Effects panels resolve a
// texture through these, so a texture missing in one is missing in the other
// (EDIT_MODE_EFFECTS_DESIGN.md §7.2).
// ============================================================================

#include "gfx/gfx.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>

#include <imgui.h>

#include <span>
#include <string>

namespace whiteout::flakes::renderer::model {
struct Actor;
}
namespace whiteout::flakes::io {
class IContentProvider;
struct ReplaceableScene;
}

namespace whiteout::flakes {

/// A replaceable id Warcraft III backs with something, and the catalog key it
/// is called by (EDIT_MODE_MATERIALS_DESIGN.md §8.1): what New, the texture
/// form and a row's label offer.
struct ReplaceableTexture {
    u32 id;
    const char* key;
};
std::span<const ReplaceableTexture> KnownReplaceables();

} // namespace whiteout::flakes

namespace whiteout::flakes::tools {
class TextureThumbnailCache;
}

namespace whiteout::flakes::ui {

/// How the shown document's replaceable textures look, set each frame before a
/// panel asks for a picture: the files of @p scene that @p provider has. Null
/// for a game whose replaceables are no Warcraft III ones.
void ShowReplaceables(const io::ReplaceableScene* scene, io::IContentProvider* provider);

/// Where the image of document texture @p texture comes from: its path as the
/// loader keys it, or the file a replaceable shows. Empty for a replaceable no
/// file backs.
std::string ImageKey(const ::whiteout::models::wem::Document& document, u32 texture);

/// Team colour and glow are the owning player's swatch: nothing to decode.
bool IsTeamReplaceable(u32 id);

/// Document texture @p texture as a row or a combo names it: its index, then
/// its file's name, or what its replaceable is called.
std::string TextureLabel(const ::whiteout::models::wem::Document& document, u32 texture);

/// The swatch a team replaceable shows: @p focus's team colour, red without one.
ImU32 TeamSwatch(const renderer::model::Actor* focus);

/// Checkers under a picture with alpha: a 2D image composites in ImGui, so here
/// ImGui's checker is the right tool.
void DrawCheckers(ImDrawList* dl, ImVec2 a, ImVec2 b, f32 cell);

/// Where @p width × @p height sits fitted inside (@p a, @p b), aspect kept
/// and centred: the rectangle `DrawFitted` draws in.
void FittedRect(int width, int height, ImVec2 a, ImVec2 b, ImVec2* lo, ImVec2* hi);

/// @p texture (@p width × @p height) fitted inside (@p a, @p b), aspect kept.
void DrawFitted(ImDrawList* dl, gfx::TextureHandle texture, int width, int height, ImVec2 a, ImVec2 b);

/// Document texture @p texture as a row's thumbnail in (@p a, @p b): a team
/// replaceable as @p focus's swatch, an image from @p cache over checkers, an
/// outline while it decodes or when nothing backs it.
void DrawThumbnail(ImDrawList* dl, tools::TextureThumbnailCache* cache, u64 frame,
                   const ::whiteout::models::wem::Document& document, u32 texture,
                   const renderer::model::Actor* focus, ImVec2 a, ImVec2 b);

} // namespace whiteout::flakes::ui
