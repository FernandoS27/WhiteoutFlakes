#pragma once

// A document's replaceable textures as the files the game would show: which of
// an HD layer's three maps each one is, and the file that answers. For what
// shows or writes a texture outside the renderer, whose own way there is
// ReplaceableTextureManager.

#include "io/wc3/replaceable_resolver.h"

#include <whiteout/models/wem/document.h>

#include <string>

namespace whiteout::flakes::io {

class IContentProvider;

/// The first replaceable ID a file backs: below it are the team's colour and glow.
inline constexpr u32 kFirstFileReplaceable = 11;

/// Which map of an HD layer @p texture is, by the material slots that name it;
/// Plain for a classic layer's and an emitter's.
ReplaceableMap MapOfTexture(const ::whiteout::models::wem::Document& document, u32 texture);

/// The file replaceable texture @p texture shows in @p scene: the first of its
/// candidates that @p provider has, and the first of all when it has none or
/// there is no provider. Empty when no file backs it: the team's, a cursor's.
/// A document Warcraft III's alone may ask: another game's numbers are its own.
std::string ReplaceableFile(const ::whiteout::models::wem::Document& document, u32 texture,
                            const ReplaceableScene& scene, IContentProvider* provider);

/// Gives every replaceable of @p document that a file backs that file's path,
/// its number kept. One that serves two maps of a layer is split, as each is a
/// file of its own. Returns how many got one.
int NameReplaceableFiles(::whiteout::models::wem::Document& document, const ReplaceableScene& scene,
                         IContentProvider* provider);

} // namespace whiteout::flakes::io
