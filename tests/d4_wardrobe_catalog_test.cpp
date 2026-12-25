// ============================================================================
// The Diablo IV wardrobe's catalogue (tools/editor/features/d4_wardrobe_catalog.h)
// over the install: what design §5 measured. On another build than the pinned
// one the counts are printed and only the rules are held: no look twice, every
// icon a frame that decodes, every set worn whole. Without an install it skips.
// ============================================================================

#include "features/d4_icons.h"
#include "features/d4_wardrobe_catalog.h"
#include "features/wardrobe_text.h"
#include "io/d4/d4_asset_cache.h"
#include "io/d4/d4_texture.h"
#include "io/file_content_provider.h"

#include <whiteout/sno/core_toc.h>
#include <whiteout/sno/d4/actor.h>
#include <whiteout/sno/d4/game.h>

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <cstdio>
#include <fstream>
#include <set>
#include <thread>

using namespace whiteout::flakes;
namespace d4 = ::whiteout::sno::d4;
using Catalog = D4WardrobeCatalog;

namespace {

struct Install {
    io::FileContentProvider reader;
    Catalog::Source source;
    std::shared_ptr<const Catalog> catalog;
    bool pinned = false;
    f64 seconds = 0.0;
};

Install* Open() {
    static std::unique_ptr<Install> install = [] {
        io::FileContentProvider probe;
        const std::string root = probe.GamePath(ProductId::D4);
        if (root.empty())
            return std::unique_ptr<Install>();
        auto in = std::make_unique<Install>();
        in->reader.SetGame(ProductId::D4);
        in->reader.SetInstallPath(root);
        in->source.game = io::D4AssetCache::OpenGame(&in->reader);
        const IContentProvider::StorageView view = in->reader.ViewStorage(ProductId::D4);
        in->source.read = view.read;
        in->source.readText = [read = view.readLocale](const std::string& path) { return read(path, "enUS"); };
        const auto start = std::chrono::steady_clock::now();
        in->catalog = Catalog::Read(in->source);
        in->seconds = std::chrono::duration<f64>(std::chrono::steady_clock::now() - start).count();
        std::ifstream info(root + "/.build.info");
        for (std::string line; std::getline(info, line);)
            in->pinned |= line.find("3.3.0.74415") != std::string::npos;
        return in;
    }();
    if (!install || !install->catalog)
        WARN("no Diablo IV install: MADE NO CLAIMS");
    return install && install->catalog ? install.get() : nullptr;
}

constexpr i32 kBarbarian = 2;

} // namespace

TEST_CASE("D4 catalogue: locales by interface language", "[d4]") {
    CHECK(GameLocaleOf("en") == "enUS");
    CHECK(GameLocaleOf("pt-br") == "ptBR");
    CHECK(GameLocaleOf("zh-hant") == "zhTW");
    CHECK(GameLocaleOf("he").empty());
}

TEST_CASE("D4 catalogue: a search ignores case in every alphabet", "[d4]") {
    Catalog::Item item;
    item.name = "Töten der Ärzte";
    item.file = "Helm_Cosmetic_Barbarian_196_stor";
    CHECK(Catalog::Matches(item, "", ""));
    CHECK(Catalog::Matches(item, "", "ärzte"));
    CHECK(Catalog::Matches(item, "", "TÖTEN"));
    CHECK(Catalog::Matches(item, "", "barbarian_196"));
    CHECK(Catalog::Matches(item, "Кровавый Шлем", "шлем"));
    CHECK_FALSE(Catalog::Matches(item, "", "boots"));
}

TEST_CASE("D4 catalogue: looks and sets", "[d4][install]") {
    Install* in = Open();
    if (!in)
        return;
    const Catalog& c = *in->catalog;
    std::printf("catalogue: %zu items, %.2f s\n", c.Items().size(), in->seconds);
    usize looks = 0, unnamed = 0, noIcon = 0;
    for (i32 cls = 0; cls < 8; ++cls) {
        const Catalog::Class& info = c.Classes()[static_cast<usize>(cls)];
        INFO(info.file);
        CHECK(info.snoId >= 0);
        CHECK_FALSE(info.name.empty());
        CHECK(c.FrameOf(info.crest));
        std::string line;
        for (i32 slot = 7; slot <= d4slot::kBack; ++slot) {
            const std::vector<Catalog::Look>& list = c.Looks(cls, slot);
            line += " " + std::to_string(slot) + ":" + std::to_string(list.size());
            std::set<std::pair<u32, i32>> seen;
            const bool armour = std::find(d4slot::kArmour.begin(), d4slot::kArmour.end(), slot) != d4slot::kArmour.end();
            for (const Catalog::Look& l : list) {
                const Catalog::Item& it = c.Items()[l.item];
                INFO(it.file);
                ++looks;
                unnamed += it.name.empty();
                CHECK(seen.emplace(armour ? it.style : 0u, armour ? -1 : it.model).second);
                const u32 icon = it.IconFor(cls, false);
                noIcon += icon == 0;
                if (icon)
                    CHECK(c.FrameOf(icon));
                else
                    CHECK((it.transmog || it.IconFor(cls, true) != 0));
                CHECK(&c.Items()[c.Looks(cls, slot)[static_cast<usize>(c.LookOf(list, slot, it.snoId))].item] == &it);
            }
        }
        usize whole = 0;
        for (const Catalog::Set& s : c.Sets(cls)) {
            whole += std::count(s.items.begin(), s.items.end(), -1) == 0;
            CHECK_FALSE(s.name.empty());
        }
        std::printf("%-12s sets %zu (%zu whole) looks%s\n", info.file.c_str(), c.Sets(cls).size(), whole, line.c_str());
    }
    std::printf("looks %zu, unnamed %zu, without an icon %zu\n", looks, unnamed, noIcon);
    for (usize s = 0; s < 12 && s < c.Sets(kBarbarian).size(); ++s)
        std::printf("  set %u '%s'\n", c.Sets(kBarbarian)[s * 7].style, c.Sets(kBarbarian)[s * 7].name.c_str());
    usize byOrigin[Catalog::kOrigins] = {};
    for (const Catalog::Look& l : c.Looks(kBarbarian, d4slot::kChest))
        ++byOrigin[static_cast<usize>(c.Items()[l.item].origin)];
    std::printf("barbarian chests by origin %zu %zu %zu %zu %zu %zu\n", byOrigin[0], byOrigin[1], byOrigin[2],
                byOrigin[3], byOrigin[4], byOrigin[5]);
    if (in->pinned)
        CHECK(c.Looks(kBarbarian, d4slot::kChest).size() == 152);
}

TEST_CASE("D4 catalogue: a mount's barding", "[d4][install]") {
    Install* in = Open();
    if (!in)
        return;
    usize mounts = 0;
    for (const char* name : {"Mount_White_Horse", "Mount_Cat", "Mount_Wolf"}) {
        const auto* e = in->source.game->find(::whiteout::sno::SnoGroup::Actor, name);
        const auto actor = e ? in->source.game->actor(e->snoId) : std::nullopt;
        if (!actor)
            continue;
        ++mounts;
        for (const i32 slot : {d4slot::kBarding, d4slot::kTrophy}) {
            const std::vector<Catalog::Look> looks = in->catalog->MountLooks(*actor, slot);
            CHECK(looks.size() > 30);
            for (const Catalog::Look& l : looks) {
                const Catalog::Item& it = in->catalog->Items()[l.item];
                INFO(it.file);
                CHECK((it.transmog || it.IconFor(-1, false) != 0 || it.IconFor(-1, true) != 0));
                CHECK((slot != d4slot::kTrophy || it.model >= 0));
            }
        }
        std::printf("%s: barding %zu, trophies %zu\n", name, in->catalog->MountLooks(*actor, d4slot::kBarding).size(),
                    in->catalog->MountLooks(*actor, d4slot::kTrophy).size());
    }
    CHECK(mounts > 0);
}

TEST_CASE("D4 catalogue: what a body may be", "[d4][install]") {
    Install* in = Open();
    if (!in)
        return;
    const Catalog& c = *in->catalog;
    const char* const names[] = {"face", "hair", "hair colour", "eyes", "beard", "marking", "marking colour", "makeup",
                                 "jewellery"};
    for (usize b = 0; b < Catalog::kBodies; ++b) {
        const auto& list = c.Choices(static_cast<Catalog::Body>(b));
        const usize creation = std::count_if(list.begin(), list.end(), [](const auto& x) { return x.creation; });
        std::printf("%-15s %zu (%zu at creation) first '%s' / '%s'\n", names[b], list.size(), creation,
                    list.empty() ? "" : list[0].name.c_str(), list.empty() ? "" : list[0].nameFemale.c_str());
        INFO(names[b]);
        CHECK_FALSE(list.empty());
        for (const Catalog::Choice& x : list) {
            INFO(x.file);
            if (static_cast<Catalog::Body>(b) != Catalog::Body::Face)
                CHECK_FALSE(x.name.empty());
            for (const d4::GenderIcon& g : x.icons)
                if (g.male)
                    CHECK(c.FrameOf(g.male));
        }
    }
    std::printf("pigments %zu:", c.Pigments().size());
    for (const Catalog::Pigment& p : c.Pigments())
        std::printf(" %s", p.name.c_str());
    std::printf("\n");
    if (in->pinned) {
        CHECK(c.Choices(Catalog::Body::Face).size() == 4);
        CHECK(c.Choices(Catalog::Body::HairStyle).size() == 27);
        CHECK(c.Choices(Catalog::Body::HairColor).size() == 31);
        CHECK(c.Choices(Catalog::Body::EyeColor).size() == 17);
        CHECK(c.Choices(Catalog::Body::Makeup).size() == 22);
        CHECK(c.Pigments().size() == 16);
    }
}

TEST_CASE("D4 icons: a cut is its rectangle of the atlas", "[d4][install]") {
    Install* in = Open();
    if (!in)
        return;
    const Catalog& c = *in->catalog;
    // A screenful as the grid asks for it.
    std::vector<u32> handles;
    for (const Catalog::Look& l : c.Looks(kBarbarian, d4slot::kChest))
        if (const u32 h = c.Items()[l.item].IconFor(kBarbarian, false); h && handles.size() < 100)
            handles.push_back(h);
    REQUIRE(handles.size() == 100);
    const auto reader = MakeD4IconReader(in->catalog, in->source.read, 4096);
    const auto start = std::chrono::steady_clock::now();
    std::vector<IconImage> icons;
    reader->Want(handles);
    while (icons.size() < handles.size() && std::chrono::steady_clock::now() - start < std::chrono::seconds(30)) {
        for (IconImage& i : reader->Take())
            icons.push_back(std::move(i));
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    std::printf("100 icons in %.0f ms\n",
                std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - start).count());
    REQUIRE(icons.size() == handles.size());

    std::set<u32> once;
    usize wrong = 0;
    for (const IconImage& icon : icons) {
        CHECK(once.insert(icon.handle).second);
        const Catalog::Frame* f = c.FrameOf(icon.handle);
        REQUIRE(f);
        REQUIRE(icon.width > 0);
        const std::string path = *d4::Game::path(::whiteout::sno::SnoGroup::Texture, c.AtlasName(f->texture));
        const auto bundle = io::D4ReadTexture(in->reader, path);
        REQUIRE(bundle);
        auto atlas = io::D4DecodeTexture(*bundle);
        REQUIRE(atlas);
        atlas->format(::whiteout::textures::PixelFormat::RGBA8);
        const auto pixels = atlas->mipData(0);
        const i32 w = static_cast<i32>(atlas->width());
        const i32 x = static_cast<i32>(f->u0 * static_cast<f32>(w) + 0.5f);
        const i32 y = static_cast<i32>(f->v0 * static_cast<f32>(atlas->height()) + 0.5f);
        for (i32 row = 0; row < icon.height; row += 7)
            for (i32 col = 0; col < icon.width; col += 7) {
                const u8* a = &pixels[(static_cast<usize>(y + row) * w + x + col) * 4];
                const u8* b = &icon.pixels[(static_cast<usize>(row) * icon.width + col) * 4];
                // An empty texel has no colour to keep.
                wrong += a[3] != b[3] || (a[3] && !std::equal(a, a + 3, b));
            }
    }
    CHECK(wrong == 0);

    // A cell's own size, and an image that is not there.
    const std::vector<u32> few = {handles[0], 12345u};
    const auto small = CutD4Icons(c, in->source.read, c.AtlasName(c.FrameOf(handles[0])->texture), few, 96);
    REQUIRE(small.size() == 2);
    CHECK(std::max(small[0].width, small[0].height) == 96);
    CHECK(small[1].width == 0);
}
