#pragma once

// ============================================================================
// D3SnoCache — parsed SNO assets, read once and parsed once.
//
// D3 is the first product here where one model is a *graph of shared assets*.
// 19,154 actors reference 8,550 distinct appearances (mean 2.24 actors per
// `.app`, worst case 594 naming one), so "read it when you need it" parses the
// same 4.5 MB file 594 times. This is the cache that stops that.
//
// Five decisions, each of which is a way to get it wrong:
//
// **Keyed on the id alone.** D3 SNO ids are globally unique across groups —
// CoreTOC is one flat `snoId -> entry` map and the CASC root's own
// findByFileDataId takes an id with no group. Measured: 4,051 files across 11
// groups, 4,051 distinct header snoIds, zero collisions, and 600 id round-trips
// returning bytes identical to the path read. The group is still stored with
// the value and asserted on hit — not to disambiguate, but because a hit that
// returns the wrong type is a silent reinterpret into unrelated memory, exactly
// what SurfaceTableCast's product assert exists to prevent one layer up.
//
// **One read, one parse, one funnel.** Every accessor goes through `Load`,
// which reads the bytes, settles the group from them, parses into that group's
// type and stores the result. There is deliberately no "sniff the group, then
// fetch it typed" pair of calls: that shape reads the file twice for a caller
// that does the obvious thing.
//
// **Negative caching is not optional.** References are -1 constantly, and a
// live reference can still miss (2 of Barbarian_Male's 259 clip references do
// not resolve in the shipped install). A remembered miss costs one hash lookup;
// a forgotten one costs a CASC probe per actor, forever. Misses are counted
// separately from `misses` so "my model is missing things" and "my cache is
// thrashing" stay distinguishable.
//
// **Budgeted LRU over refcounted entries.** With a p95 of 8.3 MB and a max of
// 37.1 MB per `.app`, an unbounded map browsing a few hundred models is a
// gigabyte. Entries are handed out as `shared_ptr` and eviction only ever drops
// **the cache's own reference**, so a live model can never have its data pulled
// out from under it.
//
// **Resident bytes are estimated, not sizeof.** A parsed Appearances is a tree
// of vectors and `sizeof` is a constant. Each entry weighs its *source file's*
// byte count — off by the parse expansion factor, but monotonic in the right
// variable and free. A real EstimateBytes walking the vectors is the upgrade if
// the proxy misleads.
// ============================================================================

#include "whiteout/flakes/content_provider.h"
#include "whiteout/flakes/types.h"

#include <whiteout/sno/d3/native/d3_native.h>

#include "io/d3/d3_types.h"

#include <array>
#include <list>
#include <memory>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace whiteout::flakes::io {

namespace d3n = ::whiteout::sno::d3::native;

/// @brief Which group @p bytes belong to, from the file alone.
///
/// The SNO preamble is `{magic, version, 0, 0}` and carries no group, so this
/// reads the *version* word against a measured per-group table. It is a
/// heuristic and the last resort in the cascade — `AssetRef` states the group
/// for every reference inside a parsed asset, and a browsed path states it by
/// extension; this only has to answer for a bare id a host typed.
///
/// Measured across the corpus: Actor 282, Appearance 260, Anim 118, Material
/// 25, ShaderMap 26, AnimTree 30, Particle 180, EffectGroup 47, Cloth 51,
/// Physics 37 — and **AnimSet and PhysMesh both 24**, which is why that pair
/// resolves to Unknown rather than to a coin flip.
d3n::Group D3GroupOfBytes(std::span<const u8> bytes);

/// @brief Which group a file extension names, or Unknown.
d3n::Group D3GroupOfExtension(std::string_view ext);

/// @brief The full cascade: the ref's extension first, then the version word.
d3n::Group D3GroupFor(const ContentRef& ref, std::span<const u8> bytes);

/// @brief The first four bytes are the SNO magic.
bool LooksLikeD3(std::span<const u8> bytes);

/// @brief The asset's own SNO id, or -1.
///
/// The 16-byte preamble carries no id; `dwSnoId` is the first field of the
/// struct image that follows it, which every group this reads has. Texture does
/// not, and is not a group anything asks this about — its bytes reach
/// AssetManager, never the SNO cache.
i32 D3SnoIdOfBytes(std::span<const u8> bytes);

/// @brief One sprite sheet's flip-book table, as the particle simulation needs
///        it.
///
/// A Diablo III `.tex` carries its own sub-rect table — `Textures+528` is the
/// frame count and `+544` the array — and that, not any `.an2`, is where a
/// particle atlas comes from. WhiteoutLib's TEX parser already reads it into
/// `TexInfo::frames`; this is the shape the emitter wants, with the pixel size
/// kept because the engine derives the quad's ASPECT from it.
struct D3TextureAtlas {
    /// (u0, v0, u1, v1) per frame, in the file's own order.
    std::vector<Vector4f> frames;
    u32 width = 0; ///< Pixels, for the quad aspect.
    u32 height = 0;
    /// @brief How many leading records the reader skipped as junk.
    ///
    /// Diagnostics only, and kept because the skip is a heuristic: if it were
    /// really a fixed leading slot this would be 1 on every sheet, and if it
    /// were really junk-detection it would vary. Counting it is what separates
    /// the two, and the answer decides whether a sheet can silently lose its
    /// last tile. See D3SnoCache::TextureAtlas.
    u32 leadSkip = 0;

    /// @brief The tile SIZE, which the engine takes from frame 0 alone and
    ///        applies to every frame — only the origin varies per frame.
    Vector2f TileSize() const {
        if (frames.empty())
            return {1.0f, 1.0f};
        return {frames[0].z - frames[0].x, frames[0].w - frames[0].y};
    }
};

class D3SnoCache {
public:
    struct Stats {
        usize hits = 0;           ///< A typed accessor answered from memory.
        usize misses = 0;         ///< Read + parsed for the first time.
        usize negativeHits = 0;   ///< A remembered miss answered from memory.
        usize negativeMisses = 0; ///< Newly discovered miss (read or parse failed).
        usize bytesResident = 0;  ///< Sum of the source-file weights held.
        usize evictions = 0;
        usize reads = 0; ///< CASC reads issued through this cache.
        usize parses = 0;
    };

    explicit D3SnoCache(IContentProvider* provider) : provider_(provider) {}

    /// @brief Re-point at a different provider. Implies @ref Clear — a sno id
    ///        means something different in another install.
    void SetContentProvider(IContentProvider* provider);

    // One accessor per group we parse. The group is in the accessor's NAME,
    // which is what makes a typed hit checkable at all: a hit whose stored
    // group disagrees returns null rather than reinterpreting the value.
    std::shared_ptr<const d3n::Actor> Actor(i32 sno);
    std::shared_ptr<const d3n::Appearances> Appearance(i32 sno);
    std::shared_ptr<const d3n::Anim> Anim(i32 sno);
    std::shared_ptr<const d3n::AnimSet> AnimSet(i32 sno);
    std::shared_ptr<const d3n::Material> Material(i32 sno);
    std::shared_ptr<const d3n::Physics> Physics(i32 sno);
    /// The `.prt` particle system. Its channels are the whole animated
    /// content of the effect; see D3_PARTICLE_DESIGN.md.
    std::shared_ptr<const d3n::Particle> Particle(i32 sno);
    /// The `.efg` effect group — the indirection that carries the bulk of the
    /// shipped particles. 11,849 of the 21,593 `.prt` are named by an effect
    /// group and by nothing else. See `D3EffectResolver`.
    std::shared_ptr<const d3n::EffectGroup> EffectGroup(i32 sno);
    /// The `.clt` cloth *tuning*. The cloth GEOMETRY is baked into the
    /// Appearance's SubObjects, so this is the only asset a cloth needs beyond
    /// the model it hangs off.
    std::shared_ptr<const d3n::Cloth> Cloth(i32 sno);
    /// The `.shm` tag map and the `.shd` it resolves to. Together they carry
    /// the render state a material does not: blend, cull, depth and the
    /// alpha-test reference all live on the Shaders asset's RenderPass, never
    /// on the UberMaterial. See `D3PassStateFor`.
    std::shared_ptr<const d3n::ShaderMap> ShaderMap(i32 sno);
    std::shared_ptr<const d3n::Shaders> Shaders(i32 sno);
    /// @brief `Base/Shaders/<name>.shd`, for the engine's own CoreAssets
    ///        Shaders (`prepass`, `prepass_skin`), which no ShaderMap names.
    std::shared_ptr<const d3n::Shaders> ShadersByName(std::string_view name);
    /// The `.gam` GameBalance table — the Items tables the dressing room's
    /// item registry parses. Five per 2.8 client, a few MB each.
    std::shared_ptr<const d3n::GameBalance> GameBalance(i32 sno);

    /// @brief Parse @p bytes the caller already has, and cache the result
    ///        under @p sno.
    ///
    /// The entry point uses this: `TrySpawnForeign` has already read the file
    /// to sniff its magic, and re-reading it here would be the first duplicate
    /// read on the very first load.
    std::shared_ptr<const d3n::Actor> AdoptActor(i32 sno, std::span<const u8> bytes);
    std::shared_ptr<const d3n::Appearances> AdoptAppearance(i32 sno, std::span<const u8> bytes);

    /// @brief Put an asset the caller BUILT into the cache under @p sno,
    ///        replacing whatever was there.
    ///
    /// Opening a `.wem` is the caller. Its assets are converted out of a WEM
    /// document rather than read from a storage, and the file has to open with
    /// no Diablo III install present at all — so there are no bytes to adopt,
    /// only a value. Where a real install *is* open and the id collides with a
    /// shipped one, the built value wins: the document is what the user asked
    /// to see.
    ///
    /// Weighed at zero, which is also what makes it permanent: @ref
    /// EvictToBudget skips weightless entries, since nothing can read one back.
    std::shared_ptr<const d3n::Appearances> AdoptAppearance(i32 sno, d3n::Appearances value);
    std::shared_ptr<const d3n::Anim> AdoptAnim(i32 sno, d3n::Anim value);
    std::shared_ptr<const d3n::AnimSet> AdoptAnimSet(i32 sno, d3n::AnimSet value);

    /// @brief The raw bytes of @p sno, read fresh and **not** cached.
    ///
    /// The one thing the parsed tree cannot answer: a `CollisionShape`'s cooked
    /// polytope is a header holding four more payload references, and resolving
    /// them needs the file the offsets are relative to. The cache stores parsed
    /// values, not bytes, and holding a second copy of a 37 MB `.app` to serve
    /// one caller would undo the budget the LRU exists to keep.
    ///
    /// So this deliberately re-reads. It is called once per model load, by the
    /// collision builder; anything calling it per frame is using it wrong.
    std::vector<u8> ReadBytes(i32 sno);

    /// @brief The flip-book frame table of the `.tex` @p sno, or null.
    ///
    /// Null both when the texture carries no table (the overwhelming majority)
    /// and when it cannot be read, which are the same answer to the caller: a
    /// layer with no atlas samples the whole sheet.
    ///
    /// Memoised in its own map rather than through the LRU: the value is a few
    /// dozen floats and re-reading a 1 MB `.tex` to recover it would be the
    /// expensive half. It does cost one full texture decode on the first ask,
    /// because the TEX parser has no metadata-only entry point — which is why
    /// this is a load-time call and nothing asks it per frame.
    std::shared_ptr<const D3TextureAtlas> TextureAtlas(i32 sno);

    /// @brief Which group @p sno is, reading it through the cache if needed.
    d3n::Group GroupOf(i32 sno);

    /// @brief The author's name for @p sno — the SNO's file name with no
    ///        directory and no extension — or empty.
    ///
    /// Nothing inside a D3 asset names anything it references: an AnimSet maps
    /// a tag id to an Anim SNO and stops. The name lives in CoreTOC, which the
    /// storage root has already read to build `Base\Anim\<name>.ani`, so this
    /// is a manifest lookup and not a file read — the file is never opened.
    ///
    /// Memoised for the same reason the parses are: a character AnimSet asks
    /// this 259 times on load and the answers never change while a storage is
    /// open. The map is separate from @ref entries_ so a name survives the LRU
    /// evicting the asset — it weighs a few dozen bytes and re-deriving it
    /// after eviction would put a manifest lookup on the *replay* path.
    const std::string& NameOf(i32 sno);

    Stats GetStats() const {
        return stats_;
    }
    void ResetStats() {
        stats_ = {};
    }
    usize BudgetBytes() const {
        return budget_;
    }
    usize EntryCount() const {
        return entries_.size();
    }
    void SetBudgetBytes(usize bytes);

    /// @brief Forget everything. Every handed-out `shared_ptr` stays valid.
    void Clear();

private:
    struct Entry {
        d3n::Group group = d3n::Group::Unknown;
        std::shared_ptr<const void> value; ///< Null for a remembered miss.
        usize weight = 0;
        std::list<i32>::iterator lru;
    };

    /// @brief What a load produced. Returned by value rather than as a
    ///        pointer into the map: a file bigger than the whole budget is
    ///        evicted by the very insert that added it, and the caller must
    ///        still get what it asked for.
    struct Loaded {
        d3n::Group group = d3n::Group::Unknown;
        std::shared_ptr<const void> value;
    };

    /// @brief Find-or-(read, parse, insert). Parses at most once per id.
    ///        @p bytes, when non-empty, is used instead of reading.
    Loaded Load(i32 sno, std::span<const u8> bytes);

    /// @brief Typed view of @ref Load: null on a miss *or* a group mismatch.
    template <typename T>
    std::shared_ptr<const T> Typed(i32 sno, d3n::Group want, std::span<const u8> bytes = {});

    /// @brief Store an already-built value, replacing any entry at @p sno.
    void Insert(i32 sno, d3n::Group group, std::shared_ptr<const void> value);

    void Touch(Entry& e);
    void EvictToBudget();

    IContentProvider* provider_ = nullptr;
    std::unordered_map<i32, Entry> entries_;
    std::unordered_map<i32, std::string> names_;
    /// Null values are remembered misses — see @ref TextureAtlas.
    std::unordered_map<i32, std::shared_ptr<const D3TextureAtlas>> atlases_;
    std::list<i32> lru_; ///< Front = most recently used.
    // 512 MB is a starting number to revise against Stats::bytesResident in the
    // model browser, not a measurement.
    usize budget_ = 512u * 1024u * 1024u;
    Stats stats_;
};

/// @brief The PC client's ShaderMap tag chains (`sub_905830` opaque,
///        `sub_905A60` translucent).
///
/// A ShaderMap has no index: the runtime probes a fixed list and takes the
/// first tag that resolves, so a map missing a tag falls through to a more
/// generic program. On a D3D11 device with MSAA and reflections off the
/// opaque chain is HIGH_PP (0x30850), HIGH (0x30600), base (0x30500); the
/// translucent one puts its own three ahead of that. 0x30830 is the console
/// band and 0x30502 the reflection pass's, neither of which the PC walks here.
inline constexpr u32 kD3OpaqueTagChain[] = {0x30850u, 0x30600u, 0x30500u};
inline constexpr u32 kD3TranslucentTagChain[] = {0x30860u, 0x30601u, 0x30501u, 0x30600u,
                                                 0x30500u};

/// @brief The `Shaders` asset @p material binds, or null.
///
/// @p translucent walks the chain a FADING sub-object swaps to
/// (`ActorModel_EmitSubObjectDrawCalls` picks it when the element alpha is
/// below 1); null there means the engine skips the sub-object while it fades.
///
/// Here rather than beside the surface table because two layers need it and
/// only one of them is a shading model: the model adapter has to know the
/// pass's texture-stage ORDER to key a `Legacy.fx` chain's scrolling layers
/// into the texture-animation palette, and that is the same walk.
std::shared_ptr<const d3n::Shaders> D3ResolveShaders(const d3n::UberMaterial& material,
                                                     D3SnoCache* cache, bool translucent = false);

/// @brief The `Shaders` @p material's ShaderMap names under exactly @p tag, or
///        null. The extra draws a sub-object makes beside its own go through
///        this: PREPASS 0x30870 and GHOST_ZPASS 0x30800.
std::shared_ptr<const d3n::Shaders> D3ResolveShadersTag(const d3n::UberMaterial& material,
                                                        D3SnoCache* cache, u32 tag);

inline constexpr u32 kD3TagPrepass = 0x30870u;
inline constexpr u32 kD3TagGhostZPass = 0x30800u;

/// @brief The depth prepass a sub-object drawing @p main takes, or null
///        (`ActorModel_ResolvePrepassShaders` W:0x88BA30): its ShaderMap's
///        PREPASS entry; else, for a one-pass @p main whose pass is phase 5 or
///        12, untested, unblended, depth-writing and culling CW, the engine's
///        own `prepass` (CoreAssets 183), `prepass_skin` (184) when @p skinned.
std::shared_ptr<const d3n::Shaders> D3ResolvePrepass(const d3n::UberMaterial& material,
                                                     const d3n::Shaders& main, bool skinned,
                                                     D3SnoCache* cache);

/// @brief Which pass of @p shaders draws into the SCENE, and which into the
///        distortion buffer.
///
/// A pass declares its phase (`RenderPass::dwUnknown00`) and phase 3 is the
/// distortion buffer -- see kD3RenderPhaseDistortion. So the scene pass is the
/// first that is NOT phase 3, and the distortion pass is the first that is.
///
/// Both halves matter. `actor_watermonster` is (3, 6, 6): reading pass 0 as
/// the scene pass draws its distortion vectors as if they were the monster.
/// `actor_mysticAlly` is (6, 3): reading pass 0 as the only pass drops the
/// shimmer entirely. And 26 of the 45 distortion shaders have ONE pass, which is
/// phase 3 -- for those the scene index below names a pass that must not reach
/// the scene at all, and @ref D3DistortionPassIndex is what says so.
u32 D3ScenePassIndex(const d3n::Shaders& shaders);

/// @brief The phase-3 pass's index, or -1 when this asset declares none.
i32 D3DistortionPassIndex(const d3n::Shaders& shaders);

/// @brief The content texture types of one of @p material's passes, in
///        declaration order, into @p out. Returns how many were written.
///
/// "Content" is the combine block's own indexing: the scene-depth stage
/// (`SoftBillboard.fx` declares it, always first) is not one, and a type-0 hole
/// is — the block counts it, and the pass leaves its combine codes clear.
///
/// `Distortion.fx :: ps_distortion2tex` is the exception, and it has to be:
/// that program reads NO combine block, so the surface table synthesises its
/// chain straight down `arTextureStages` and stage i is the i-th DECLARED
/// stage. Both shapes are answered here, each with its own indexing, because
/// the palette ids this feeds are matched by position.
///
/// @p distortionPass selects the phase-3 pass instead of the scene one, and
/// returns 0 when there is none.
u32 D3ChainStageTypes(const d3n::UberMaterial& material, D3SnoCache* cache,
                      std::array<i32, kD3MaxChainStages>& out, bool distortionPass = false);

} // namespace whiteout::flakes::io
