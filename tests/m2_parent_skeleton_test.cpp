// ============================================================================
// SKPD parent skeletons on the real allied-race models (M2_FLAGS_RE.md §3.15).
//
// A void elf's `.skel` carries a handful of its own clips and names the blood
// elf's skeleton by fileDataID for the rest. 12.1 plays a parent clip on the
// child's bones, bone i sampling the parent's bone i. So a clip the child does
// not own must turn every bone exactly as the parent model turns it: world
// rotation composes the same local rotations, and only pivots (translation)
// may differ.
//
// Needs the corpus (`C:/Projects/WhiteoutLib/Corpus/WoW`, override with
// WDX_TEST_WOW_CORPUS) and a World of Warcraft install: the parent is named by
// id, which only the install's CASC resolves. Skips without either.
// ============================================================================

#include <catch2/catch_test_macros.hpp>

#include "io/file_content_provider.h"
#include "io/m2/m2_model_adapter.h"
#include "whiteout/flakes/content_ref.h"

#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <iterator>
#include <memory>
#include <span>
#include <string>
#include <vector>

using whiteout::flakes::ContentRef;
namespace io = whiteout::flakes::io;
namespace fs = std::filesystem;

namespace {

fs::path CorpusRoot() {
    if (const char* v = std::getenv("WDX_TEST_WOW_CORPUS"); v && *v)
        return fs::path(v);
    return fs::path("C:/Projects/WhiteoutLib/Corpus/WoW");
}

// Every corpus `.skel` with an SKPD, beside the model that owns its parent.
// The `_sdr` children are left out: five of them permute their bone blocks,
// which 12.1 still binds by index, so they cannot match the parent model.
struct Pair {
    const char* child;
    const char* parent;
};
constexpr Pair kPairs[] = {
    {"character/darkirondwarf/female/darkirondwarffemale.m2", "character/dwarf/female/dwarffemale_hd.m2"},
    {"character/darkirondwarf/male/darkirondwarfmale.m2", "character/dwarf/male/dwarfmale_hd.m2"},
    {"character/highmountaintauren/female/highmountaintaurenfemale.m2", "character/tauren/female/taurenfemale_hd.m2"},
    {"character/highmountaintauren/male/highmountaintaurenmale.m2", "character/tauren/male/taurenmale_hd.m2"},
    {"character/lightforgeddraenei/female/lightforgeddraeneifemale.m2", "character/draenei/female/draeneifemale_hd.m2"},
    {"character/lightforgeddraenei/male/lightforgeddraeneimale.m2", "character/draenei/male/draeneimale_hd.m2"},
    {"character/mechagnome/female/mechagnomefemale.m2", "character/gnome/female/gnomefemale_hd.m2"},
    {"character/mechagnome/male/mechagnomemale.m2", "character/gnome/male/gnomemale_hd.m2"},
    {"character/nightborne/female/nightbornefemale.m2", "character/nightelf/female/nightelffemale_hd.m2"},
    {"character/nightborne/male/nightbornemale.m2", "character/nightelf/male/nightelfmale_hd.m2"},
    {"character/orc/male/orcmaleupright.m2", "character/orc/male/orcmale_hd.m2"},
    {"character/voidelf/female/voidelffemale.m2", "character/bloodelf/female/bloodelffemale_hd.m2"},
    {"character/voidelf/male/voidelfmale.m2", "character/bloodelf/male/bloodelfmale_hd.m2"},
    {"creature/jaina3/jaina3.m2", "character/human/female/humanfemale_hd.m2"},
};

std::shared_ptr<io::M2ModelAdapter> Load(io::FileContentProvider& provider, const fs::path& path,
                                         bool lazy) {
    provider.SetBasePath(path.parent_path());
    auto bytes = provider.ReadFile(path.string());
    if (!bytes)
        return nullptr;
    return io::M2ModelAdapter::Load(ContentRef::FromPath(path.string()),
                                    std::span<const whiteout::u8>(bytes->data(), bytes->size()),
                                    &provider, lazy);
}

std::vector<whiteout::Matrix44f> Pose(const io::M2ModelAdapter& adapter, whiteout::i32 listed,
                                      whiteout::i32 timeMs) {
    whiteout::flakes::ClipRef clip;
    clip.sequence = listed;
    clip.timeMs = timeMs;
    auto req = whiteout::flakes::PoseRequest::OneClip(clip);
    req.globalTimeMs = timeMs;
    return adapter.Evaluate(req).boneWorldMatrices;
}

} // namespace

TEST_CASE("every corpus SKPD child poses a parent clip as its parent does", "[m2][skel][corpus]") {
    if (!fs::is_directory(CorpusRoot()))
        SKIP("no WoW corpus at " + CorpusRoot().string());
    io::FileContentProvider provider;
    provider.SetGame(whiteout::flakes::ProductId::Wow);
    if (!provider.HasCasc())
        SKIP("no World of Warcraft install: the SKPD parent is named by id");

    // Run, Walk, EmoteDance, Attack1H, SpellCastDirected: whichever the child leaves to its parent.
    constexpr whiteout::u16 kIds[] = {5, 4, 69, 17, 51};
    std::size_t compared = 0;
    for (const Pair& pair : kPairs) {
        INFO("child " << pair.child);
        auto child = Load(provider, CorpusRoot() / pair.child, false);
        auto lazyChild = Load(provider, CorpusRoot() / pair.child, true);
        auto parent = Load(provider, CorpusRoot() / pair.parent, false);
        REQUIRE(child);
        REQUIRE(lazyChild);
        REQUIRE(parent);
        const auto& cm = child->SourceModel();
        const auto& pm = parent->SourceModel();
        REQUIRE(cm.parentSkeleton.has_value());
        REQUIRE(cm.parentSkeleton->loaded);
        REQUIRE(cm.bones.size() == pm.bones.size());
        // The parent model's own table is the parent skeleton's, index for index.
        REQUIRE(pm.sequences.size() == cm.parentSkeleton->sequences.size());

        const std::vector<whiteout::u32> played = child->ParentSequencesPlayed();
        REQUIRE_FALSE(played.empty());
        const auto own = static_cast<whiteout::i32>(cm.sequences.size());
        for (const whiteout::u16 id : kIds) {
            for (std::size_t k = 0; k < played.size(); ++k) {
                const auto& seq = cm.parentSkeleton->sequences[played[k]];
                if (seq.id != id || seq.variationIndex != 0)
                    continue;
                INFO("animation " << id);
                const auto t = static_cast<whiteout::i32>(seq.duration * 2 / 5);
                const auto listed = own + static_cast<whiteout::i32>(k);
                const auto a = Pose(*child, listed, t);
                const auto l = Pose(*lazyChild, listed, t);
                const auto b = Pose(*parent, static_cast<whiteout::i32>(played[k]), t);
                const auto bind = Pose(*child, -1, 0);
                REQUIRE(a.size() == b.size());
                REQUIRE(l.size() == a.size());
                REQUIRE(bind.size() == a.size());
                std::size_t turned = 0;
                for (std::size_t i = 0; i < a.size(); ++i) {
                    INFO("bone " << i);
                    bool moved = false;
                    for (int r = 0; r < 3; ++r) {
                        for (int c = 0; c < 3; ++c) {
                            CHECK(std::abs(a[i].data[r][c] - b[i].data[r][c]) < 1e-3f);
                            CHECK(l[i].data[r][c] == a[i].data[r][c]);
                            moved |= std::abs(a[i].data[r][c] - bind[i].data[r][c]) > 1e-2f;
                        }
                    }
                    turned += moved ? 1u : 0u;
                }
                // The clip really moved the skeleton: not two bind poses agreeing. Most of
                // a character's bones are its face, which body clips leave alone.
                CHECK(turned > 16);
                ++compared;
                break;
            }
        }
    }
    CHECK(compared >= std::size(kPairs));
}
