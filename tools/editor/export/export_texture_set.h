#pragma once

// ============================================================================
// Which textures an export writes.
//
// A texture is written when the model that was written reads it -- a Reforged
// source's diffuse, normal and ORM are what the bake turned into StarCraft II
// maps, and nothing names them afterwards -- and, when a Warcraft III export
// asks for it, not when StarCraft II's War3 (Mod) already ships the same
// picture. This is the device-free half: the paths a written `.m3` names, the
// MDX texture entries anything reads, and the test that two decoded textures
// are the same picture.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/m3/structures.h>
#include <whiteout/models/mdx/mdx.h>

#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace whiteout::textures {
struct Texture;
}

namespace whiteout::flakes::io {
class IContentProvider;
}

namespace whiteout::flakes {

/// The spelling two texture paths compare by: forward slashes, lowercase.
std::string TexturePathKey(std::string_view path);

/// Every texture path @p model names, as `TexturePathKey`s: each present layer
/// of every material kind and lens flare, and a data-driven material's table.
std::unordered_set<std::string> M3TexturePathsNamed(const ::whiteout::m3::Model& model);

/// Repoint every path in @p model that names @p from at @p to. Returns how
/// many were repointed.
int RenameM3TexturePath(::whiteout::m3::Model& model, std::string_view from,
                        const std::string& to);

/// Per `mdx::Model::textures` entry, whether anything reads it: a layer's own
/// id, its flipbook keys and sub-textures, or a particle emitter 2.
std::vector<bool> MdxTexturesUsed(const ::whiteout::mdx::Model& model);

/// Drop every entry @p keep clears and renumber everything that reads the rest.
void PruneMdxTextures(::whiteout::mdx::Model& model, const std::vector<bool>& keep);

/// Whether @p model is written for classic Warcraft III: version 800 or older.
bool IsClassicMdx(const ::whiteout::mdx::Model& model);

/// Whether classic Warcraft III reads @p extension (lowercase, with its dot):
/// `.blp` and `.tga`, nothing else.
bool IsClassicTextureExtension(std::string_view extension);

/// @p path as a classic file names a texture: backslashes, and `.blp` for any
/// extension classic does not read. An empty path stays empty.
std::string ClassicTexturePath(std::string path);

/// Spell every path of a classic @p model the way classic reads it: its
/// textures' (`ClassicTexturePath`), and the slashes of the models its
/// attachments and particle emitters name. Any other version is left alone.
/// The last step before a write, since the textures are read by the names the
/// model had.
void SpellClassicPaths(::whiteout::mdx::Model& model);

/// The name StarCraft II's War3 (Mod) ships a Warcraft III texture under,
/// `war3_<stem>.dds` in the source's own case. Empty for a path with no stem.
std::string War3ModTextureName(std::string_view sourcePath);

/// The stem an export names a Warcraft III texture stored at @p storedPath by
/// (`IContentProvider::GameStoredPath`), so the tiers' copies of one path never
/// meet in a StarCraft II `Assets/Textures`: `War3_` for the classic art,
/// `War3RE_` for `_hd.w3mod`, `War3DE_` for `_de.w3mod`, then its path in that
/// mod, lowercase, a `_` for each separator and no extension --
/// `War3RE_units_human_footman_footman_diffuse`. Empty for an empty path.
std::string Wc3GameTextureStem(std::string_view storedPath);

/// The stem an export names @p path's texture by, and a map made from it
/// starts with: `Wc3GameTextureStem` for a file Warcraft III ships, else the
/// path's own stem. @p provider may be null.
std::string ExportTextureStem(io::IContentProvider* provider, std::string_view path);

/// Whether @p shipped is the same picture as @p ours: compared at the smaller
/// one's size, every channel correlating at 0.9 or better and the mean colour
/// and alpha errors at most 16 of 255.
bool SameTexturePicture(const ::whiteout::textures::Texture& ours,
                        const ::whiteout::textures::Texture& shipped);

} // namespace whiteout::flakes
