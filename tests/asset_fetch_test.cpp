// What a pump fetches for the asset manager (asset_fetch.h): every need once
// and under its own tier, on several threads only where the provider allows
// it, committed in the order the needs were made.

#include "numbering_device.h"

#include "renderer/assets/asset_fetch.h"
#include "renderer/assets/texture_asset_manager.h"
#include "whiteout/flakes/content_provider.h"

#include <whiteout/utils/simple_thread_pool.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <atomic>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

using namespace whiteout::flakes;
using namespace whiteout::flakes::renderer;
using assets::AssetClaim;
using assets::AssetKind;
using assets::kSoleSubKind;
using whiteout::flakes::tests::NumberingDevice;
using State = assets::AssetManager::FetchState;

namespace {

/// A one-colour 2x2 TGA.
std::vector<u8> Tga(u8 shade) {
    std::vector<u8> out(18, 0);
    out[2] = 2; // uncompressed true colour
    out[12] = out[14] = 2;
    out[16] = 32;
    out[17] = 8;
    out.insert(out.end(), 2 * 2 * 4, shade);
    return out;
}

class Files final : public io::IContentProvider {
public:
    using Read = std::tuple<std::string, Wc3ArtTier>;

    std::map<std::string, std::vector<u8>> files;
    bool direct = true;
    std::atomic<int> readsToOpen{0};

    std::vector<Read> reads;
    std::set<std::thread::id> threads;
    // Reads off the first thread while the install was still to open.
    int early = 0;

    io::RequestId Request(const ContentRef& ref, io::CompletionCallback cb) override {
        cb(Take(ref, tier_));
        return 1;
    }
    void Wait(io::RequestId) override {}
    void Cancel(io::RequestId) override {}
    void Pump() override {}
    bool ReadsDirect() const override {
        return direct;
    }
    bool ReadsAtOnce() const override {
        return readsToOpen == 0;
    }
    io::RequestResult ReadDirect(const ContentRef& ref, Wc3ArtTier tier) override {
        return Take(ref, tier);
    }
    void SetArtTier(Wc3ArtTier tier) override {
        tier_ = tier;
    }
    Wc3ArtTier ArtTier() const override {
        return tier_;
    }

    int Times(const std::string& path) const {
        int n = 0;
        for (const Read& read : reads)
            n += std::get<0>(read) == path;
        return n;
    }

private:
    io::RequestResult Take(const ContentRef& ref, Wc3ArtTier tier) {
        // Long enough for every worker to find something to do.
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
        std::lock_guard lk(mu_);
        reads.emplace_back(ref.path, tier);
        threads.insert(std::this_thread::get_id());
        if (readsToOpen > 0) {
            early += std::this_thread::get_id() != home_;
            --readsToOpen;
        }
        io::RequestResult out;
        if (const auto it = files.find(ref.path); it != files.end()) {
            out.ok = true;
            out.data = it->second;
            out.actualExt = ref.path.substr(ref.path.find_last_of('.'));
        }
        return out;
    }

    std::mutex mu_;
    std::thread::id home_ = std::this_thread::get_id();
    Wc3ArtTier tier_ = Wc3ArtTier::Classic;
};

struct Fixture {
    NumberingDevice device;
    assets::TextureAssetManager textures{device};
    assets::AssetManager manager{textures};
    Files files;
    whiteout::utils::SimpleThreadPool pool{4};
    std::vector<AssetClaim> claims;

    Fixture() {
        manager.SetGfxDevice(&device);
    }
    void Ask(const std::string& path, AssetKind kind = AssetKind::Texture) {
        claims.push_back(manager.Acquire(kind, kSoleSubKind, path));
    }
    void Fetch(whiteout::interfaces::WorkerPool* workers) {
        std::vector<assets::AssetFetch> fetches;
        manager.DrainNeedsEx([&](const assets::AssetManager::NeedInfo& need) { fetches.push_back({need, &files}); });
        assets::FetchAssets(manager, fetches, workers);
        manager.CommitPrepared();
    }
};

} // namespace

TEST_CASE("every need is fetched once and committed in the order it was made", "[assets]") {
    Fixture f;
    const bool spread = GENERATE(true, false);
    const bool direct = GENERATE(true, false);
    f.files.direct = direct;
    std::vector<assets::AssetManager::SlotId> order;
    f.manager.SetOnApplied([&](assets::AssetManager::SlotId slot, AssetKind) { order.push_back(slot); });
    for (int i = 0; i < 60; ++i) {
        const std::string path = "t" + std::to_string(i) + ".tga";
        if (i % 10 != 9)
            f.files.files[path] = Tga(static_cast<u8>(i));
        f.Ask(path);
        f.Ask(path);
    }
    f.Fetch(spread ? &f.pool : nullptr);

    CHECK(f.files.reads.size() == 60);
    CHECK((f.files.threads.size() > 1) == (spread && direct));
    REQUIRE(order.size() == 54);
    CHECK(std::is_sorted(order.begin(), order.end()));
    for (int i = 0; i < 60; ++i) {
        const std::string path = "t" + std::to_string(i) + ".tga";
        CHECK(f.manager.FetchStateOf(AssetKind::Texture, path) == (i % 10 != 9 ? State::Loaded : State::Missing));
    }

    // Nothing is asked for twice, and a retry asks for what is missing alone.
    f.Fetch(&f.pool);
    CHECK(f.files.reads.size() == 60);
    f.files.files["t9.tga"] = Tga(9);
    f.manager.RetryUnloaded();
    f.Fetch(&f.pool);
    CHECK(f.files.reads.size() == 66);
    CHECK(f.manager.FetchStateOf(AssetKind::Texture, "t9.tga") == State::Loaded);
}

TEST_CASE("one read serves both colour spaces, and a tier each its own", "[assets]") {
    Fixture f;
    f.files.direct = GENERATE(true, false);
    f.files.files["a.tga"] = Tga(1);
    bool gamma = false;
    Wc3ArtTier tier = Wc3ArtTier::Classic;
    f.manager.SetGammaColorTexturesQuery([&] { return gamma; });
    f.manager.SetArtTierQuery([&] { return tier; });
    f.Ask("a.tga");
    gamma = true;
    f.Ask("a.tga");
    tier = Wc3ArtTier::Definitive;
    f.Ask("a.tga");
    CHECK(f.manager.GetStats().liveSlots == 3);
    f.Fetch(&f.pool);
    CHECK(f.manager.GetStats().loadedSlots == 3);
    const std::set<Files::Read> reads(f.files.reads.begin(), f.files.reads.end());
    CHECK(f.files.reads.size() == 2);
    CHECK(reads == std::set<Files::Read>{{"a.tga", Wc3ArtTier::Classic}, {"a.tga", Wc3ArtTier::Definitive}});
    // The provider's own setting is as it was.
    CHECK(f.files.ArtTier() == Wc3ArtTier::Classic);
}

TEST_CASE("one path in two builds of a game is two files", "[assets]") {
    Fixture f;
    Files test;
    f.files.direct = test.direct = GENERATE(true, false);
    f.files.files["a.tga"] = Tga(1);
    f.files.files["b.tga"] = Tga(2);
    test.files["a.tga"] = Tga(3);
    // As RenderService has it: the scene says both whose files and which build.
    u32 scene = 1;
    f.manager.SetScopeQuery([&] { return scene; });
    f.manager.SetBuildQuery([&] { return scene == 1 ? u64{0} : u64{77}; });
    for (scene = 1; scene <= 2; ++scene)
        for (const char* path : {"a.tga", "b.tga"})
            f.Ask(path);
    CHECK(f.manager.GetStats().liveSlots == 4);
    std::vector<assets::AssetFetch> fetches;
    f.manager.DrainNeedsEx([&](const assets::AssetManager::NeedInfo& need) {
        fetches.push_back({need, need.scope == 1 ? &f.files : &test});
    });
    assets::FetchAssets(f.manager, fetches, &f.pool);
    f.manager.CommitPrepared();
    CHECK(f.files.reads.size() == 2);
    CHECK(test.reads.size() == 2);
    // The one the second build has not got is missing there alone.
    CHECK(f.manager.GetStats().loadedSlots == 3);
    CHECK(f.manager.FetchStateOf(f.claims[1].Slot()) == State::Loaded);
    CHECK(f.manager.FetchStateOf(f.claims[3].Slot()) == State::Missing);
}

TEST_CASE("a file is looked for under every name it may have", "[assets]") {
    Fixture f;
    f.files.files["textures/a.tga"] = Tga(1);
    f.Ask("_HD.w3mod\\Textures\\a.tga");
    f.Ask("_hd.w3mod/fx/b.pkfx", AssetKind::Effect);
    f.Fetch(&f.pool);
    CHECK(f.manager.FetchStateOf(AssetKind::Texture, "_hd.w3mod/textures/a.tga") == State::Loaded);
    CHECK(f.manager.FetchStateOf(AssetKind::Effect, "_hd.w3mod/fx/b.pkfx") == State::Missing);
    for (const char* name : {"_hd.w3mod/fx/b.pkfx", "fx/b.pkfx", "_hd.w3mod/fx/b.pkb", "fx/b.pkb"})
        CHECK(f.files.Times(name) == 1);
}

TEST_CASE("the install is opened by the asking thread, and a child model built by it", "[assets]") {
    Fixture f;
    f.files.readsToOpen = 5;
    std::vector<std::thread::id> builders;
    std::vector<u32> scopes;
    f.manager.SetScopeQuery([] { return 7u; });
    f.manager.SetChildModelBuilder([&](const ContentRef&, u32 scope, std::span<const u8>, std::string_view) {
        builders.push_back(std::this_thread::get_id());
        scopes.push_back(scope);
        return std::shared_ptr<model::ModelTemplate>();
    });
    for (int i = 0; i < 40; ++i) {
        const std::string path = std::to_string(i) + (i % 2 ? ".tga" : ".mdx");
        f.files.files[path] = Tga(1);
        f.Ask(path, i % 2 ? AssetKind::Texture : AssetKind::Model);
    }
    f.Fetch(&f.pool);
    CHECK(f.files.early == 0);
    CHECK(f.files.threads.size() > 1);
    CHECK(f.files.reads.size() == 40);
    CHECK(builders == std::vector<std::thread::id>(20, std::this_thread::get_id()));
    CHECK(scopes == std::vector<u32>(20, 7u));
}
