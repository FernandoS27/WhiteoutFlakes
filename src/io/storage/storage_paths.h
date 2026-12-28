#pragma once

// ============================================================================
// Path spelling shared by every storage backend.
//
// A caller says "Textures\Water07-0.blp". CASC stores lowercase backslash
// paths, MPQ stores what the archive author typed, a listing wants lowercase
// forward slashes, and both archive formats may hold the same asset under a
// different extension than the model asked for. These are the conversions in
// between — the parts that are about *naming*, not about storage.
// ============================================================================

#include "whiteout/flakes/enums.h"
#include "whiteout/flakes/types.h"

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace whiteout::flakes::io {

// One spelling per install root, so two roots name the same install exactly
// when these agree: a discovered root, a path typed into Settings and one
// dropped on the window can disagree on case, separators and `.` segments.
// Resolved against the filesystem rather than lexically, so a symlinked or
// relative root normalises too.
std::string NormalizeStorageRoot(const std::string& root);

// The language a CASC install speaks (`enUS`), from its `.build.info` tags: the
// build @p product names, or the first active one. Empty when it says none.
std::string CascSpeechLocale(const std::string& root, const std::string& product);
// What a CASC read takes to mean `deDE`; 0 for a language it does not know.
u32 CascLocaleMask(std::string_view locale);

// CASC form: lowercase, backslash-separated, no leading separator.
std::string NormalizeCascPath(std::string_view relPath);

// Listing form: lowercase, '/'-separated, no leading slash, and with any CASC
// mod chain dropped ("war3.w3mod:_hd.w3mod:units\x.mdx" → "units/x.mdx").
// That is exactly the shape a read expects back — the CASC source re-applies
// its own prefixes — so a listed path can be read verbatim.
std::string ToListingPath(std::string_view stored);

// ---- Warcraft III's mod chain ----------------------------------------------
//
// Warcraft III is the only product whose storage is a chain rather than a
// namespace: one asset can exist three times over, once per art tier, and a
// read has to say which it wants. All three spellings live here because
// everything with an opinion about them — the CASC source that prefixes a
// read, the browser that names an entry, the day/night catalogue that pins a
// rig to one tier, the corn-fx path that arrives with a tier baked in — has
// to agree on them, and a second copy of the list is how one of them silently
// stops agreeing.

// The chain for one art tier, most-derived overlay first: a read tries each in
// turn and takes the first hit.
//
// Leading with its own overlay and then falling through the older ones is what
// makes Definitive additive — it carries the 3,710 paths only it has without
// losing the 2,780 that only Reforged has. The two older tiers also reach
// *forward* into the newer overlays, which the game does not do; showing a
// doodad the classic tier never shipped beats showing a hole, and it is what
// Warcraft III reads have always done here.
std::span<const char* const> Wc3ModChain(Wc3ArtTier tier);

// The same chain with the install's speech locale (`enUS`): the game mounts
// `_locales\<locale>.w3mod:` over each tier, and the face sets, the voices and
// most localized sounds live only there. Each tier's locale overlay follows
// every global one, so a path that resolves without them still resolves to
// the same bytes. An empty locale gives the chain unchanged.
//
// @p tileset is the letter of the overlay the game opens inside each tier,
// just above it (`_tilesets\a.w3mod:`, `CGameMod::OpenTileset`): the
// tileset's cliffs, bridges and water, and a few models. 0 for none. No file
// is in both a tileset's overlay and a locale's, so their order says nothing.
std::vector<std::string> Wc3ModChain(Wc3ArtTier tier, std::string_view locale, char tileset = 0);

// Where @p stored lies in a tileset's overlay, the path without the mods; empty
// where it does not.
std::string_view Wc3TilesetEntry(std::string_view stored);

// Does this stored path already name a mod chain of its own?
//
// Testing for the `war3.w3mod:` root rather than for a ':' anywhere is
// deliberate: a loose-folder entry is an absolute Windows path and its drive
// letter is not a mod chain.
bool HasWc3ModChain(std::string_view stored);

// `stored` with the leading `war3.w3mod:` root dropped, or unchanged when it
// carries none. What a display or listing form starts from.
std::string_view StripWc3ModRoot(std::string_view stored);

// Which art tier a stored path names, for a path that names one.
//
// "war3.w3mod:_de.w3mod:units\x.mdx" → Definitive. This is how a path
// picks its own tier — a model opened out of the browser knows which overlay
// it came from, and reading its textures under any other tier finds the wrong
// art or none at all. Nullopt for a path carrying no chain: an MPQ entry, a
// file on disk, or anything belonging to another game.
std::optional<Wc3ArtTier> Wc3TierOfPath(std::string_view stored);

// Which art tier a Warcraft III model reads its textures and children through,
// once its materials are known: Definitive when it comes from `_de` and has at
// least one HD material, Reforged for any other model with an HD material, and
// Classic for a model with none.
Wc3ArtTier Wc3TierForModel(std::string_view stored, bool hasHdMaterial);

// Same normalisation for a caller-supplied directory, minus any trailing
// separator so "textures/fx" and "Textures\FX\" mean the same thing.
std::string NormalizeListingDir(const std::string& directory);

// Is `relPath` (already in listing form) inside `dir`? A non-recursive match
// additionally requires the file to sit directly in it.
bool MatchesListingDir(const std::string& relPath, const std::string& dir, bool recursive);

std::string StripExtension(std::string_view path);

// Lowercased, including the dot. Empty when there is no extension.
std::string GetLowerExtension(std::string_view relPath);

// Extensions worth retrying when `ext` misses: a Reforged install ships as
// .dds what a classic model asks for as .blp, .mdl/.mdx shadow each other, and
// Warcraft III's Classic and Reforged tiers ship as .ogg the sounds its tables
// name .flac. Returns {nullptr, 0} for anything that is not a texture, a model
// or a sound.
//
// A source tries these inside each prefix of a mod chain, before it moves on to
// the next prefix, so a tier's own file under another extension beats another
// tier's file under the asked-for one.
std::pair<const char* const*, usize> AltExtensionsFor(const std::string& ext);

// What an extension says the file is. The disk resolver has a search per kind,
// and the sound emitter asks whether a table's name is a sound at all; the
// answer comes from the same tables AltExtensionsFor uses, so it lives with
// them.
enum class AssetKind { Other, Texture, Model, Sound };
AssetKind ClassifyByExtension(const std::string& ext);

// Every extension of one kind, in the order a miss retries them. Empty for
// AssetKind::Other.
std::span<const char* const> ExtensionsOf(AssetKind kind);

} // namespace whiteout::flakes::io
