// A model's PopcornFX effects as fewer files (WOW_CORN_EFFECT_REUSE_PLAN.md §5,
// §6): those alike but for numbers as rows of one, and all of them in one file
// whose root starts only the effect a node names.
//
// CornSyrup skips what it does not know between a layer's blocks without a
// word, so a file that builds proves little: each is stepped beside the effects
// it was made from.

#include <catch2/catch_test_macros.hpp>

#include "corn_sim.h"

#include "export/corn_effect_build.h"
#include "export/corn_effect_pack.h"
#include "export/corn_effect_table.h"
#include "export/corn_fit.h"
#include "export/corn_read.h"
#include "export/m2_corn_emitters.h"

#include <whiteout/models/m2/structures/base.h>
#include <whiteout/models/wem/anim/channel.h>
#include <whiteout/models/wem/anim/clip.h>
#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/nodes/emitters.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

using namespace whiteout::flakes;
namespace fs = std::filesystem;
namespace wem = ::whiteout::models::wem;

namespace {

/// A 0.6 x 0.4 yard plane, 10 a second for 1.2 s, with colours, sizes and cells
/// over its life.
wem::M2ParticleEmitterPayload Ember() {
    wem::M2ParticleEmitterPayload m;
    m.emitterType = 1;
    m.texture = 0;
    m.blend = 4;
    m.rows = 2;
    m.columns = 2;
    m.speed = 200.0f;
    m.speedVariation = 0.1f;
    m.verticalRange = 0.35f;
    m.horizontalRange = 3.1416f;
    m.gravity = {0.0f, 0.0f, -80.0f};
    m.lifespan = 1.2f;
    m.emissionRate = 10.0f;
    m.width = 60.0f;
    m.length = 40.0f;
    m.colorTimes = {0.0f, 0.5f, 1.0f};
    m.colors = {{1.0f, 0.5f, 0.25f}, {1.0f, 1.0f, 1.0f}, {0.0f, 0.0f, 0.0f}};
    m.alphaTimes = {0.0f, 0.5f, 1.0f};
    m.alphas = {0.0f, 1.0f, 0.0f};
    m.scaleTimes = {0.0f, 1.0f};
    m.scales = {{30.0f, 30.0f}, {60.0f, 60.0f}};
    m.headCellTimes = {0.0f, 0.5f, 0.5f, 1.0f};
    m.headCells = {0, 1, 2, 3};
    m.twinkleScale = {1.0f, 1.0f};
    m.twinklePercent = 1.0f;
    return m;
}

/// Three embers that differ in constants and curves, a sphere of another
/// shape, and an ember whose rate is keyed (`RootKeyed`).
wem::Document Model() {
    wem::Document document;
    document.declare(wem::ProfileId::Wc3Reforged);
    document.textures.resize(1);
    document.models.emplace_back();
    const auto add = [&](const std::string& name, const wem::M2ParticleEmitterPayload& payload) {
        wem::Node node;
        node.name = name;
        node.kind = wem::NodeKind::M2ParticleEmitter;
        node.resetPayloadForKind();
        node.payload = payload;
        const u32 index = static_cast<u32>(document.models[0].nodes.size());
        document.models[0].nodes.add(std::move(node));
        return index;
    };
    add("ember", Ember());
    wem::M2ParticleEmitterPayload fast = Ember();
    fast.speed = 310.0f;
    fast.lifespan = 0.8f;
    fast.emissionRate = 25.0f;
    fast.colors[0] = {0.2f, 0.9f, 0.1f};
    fast.scales = {{12.0f, 12.0f}, {90.0f, 90.0f}};
    add("ember_fast", fast);
    wem::M2ParticleEmitterPayload slow = Ember();
    slow.speed = 45.0f;
    slow.gravity = {0.0f, 0.0f, 30.0f};
    slow.alphas = {0.5f, 0.25f, 0.0f};
    slow.headCells = {3, 2, 1, 0};
    add("ember_slow", slow);
    wem::M2ParticleEmitterPayload ball = Ember();
    ball.emitterType = 2;
    ball.emissionRate = 40.0f;
    add("ball", ball);

    const u32 keyed = add("keyed", Ember());
    wem::Clip& clip = document.clips.emplace_back();
    clip.name = "Stand";
    clip.model = 0;
    clip.duration = 1.0f;
    clip.containers.emplace_back();
    wem::AnimChannel channel;
    channel.id = document.models[0].animChannels.nextFreeId();
    channel.target.kind = wem::TrackTarget::Kind::Node;
    channel.target.node = keyed;
    channel.target.channel = wem::Channel::EmitterProperty;
    channel.target.sub = wem::EmitterPropertySub(static_cast<u32>(M2CornTrack::EmissionRate));
    channel.valueType = wem::geom::AttrType::F32;
    wem::SubTrack sub;
    sub.channel = document.models[0].animChannels.add(channel);
    sub.interp = wem::Interpolation::Linear;
    sub.times = {0.0f, 1.0f};
    const f32 values[2] = {5.0f, 15.0f};
    const auto* bytes = reinterpret_cast<const u8*>(values);
    sub.values.assign(bytes, bytes + sizeof(values));
    clip.containers[0].subTracks.push_back(std::move(sub));
    return document;
}

std::vector<CfxBundle> Bundles() {
    const M2CornPlan plan = PlanM2CornEmitters(Model(), {});
    REQUIRE(plan.bundles.size() == 5u);
    return plan.bundles;
}

std::string& FileOf(CfxBundle& bundle, const std::string& name) {
    for (auto& [file, text] : bundle.files)
        if (file == name)
            return text;
    FAIL("no " << name << " in " << bundle.name);
    return bundle.files.front().second;
}

std::string FileOf(const CfxBundle& bundle, const std::string& name) {
    CfxBundle copy = bundle;
    return FileOf(copy, name);
}

fs::path Build(const CfxBundle& bundle) {
    std::vector<corn_sim::BundleFile> files;
    for (const auto& [file, text] : bundle.files)
        files.emplace_back(bundle.name + ".cfxb/" + file, text);
    for (const CfxLibraryFile& lib : WowCfxLibrary())
        files.emplace_back("cfxlib/" + std::string(lib.path), std::string(lib.text));
    const corn_sim::Built built = corn_sim::BuildBundle(files, bundle.name + ".cfxb");
    INFO(bundle.name << ": " << built.log);
    REQUIRE(built.ok);
    return built.pkb;
}

std::unique_ptr<corn_sim::Effect> Load(const fs::path& pkb) {
    std::string error;
    std::unique_ptr<corn_sim::Effect> effect = corn_sim::Effect::Load(pkb, error);
    INFO(error);
    REQUIRE(effect != nullptr);
    return effect;
}

/// One step of @p effect as its node drives it: every lane at one, but for the
/// row where it names one.
void Step(corn_sim::Effect& effect, const CornEffectRow& row, u32 step) {
    for (const CornLane lane : {CornLane::Lifespan, CornLane::EmissionRate, CornLane::Speed, CornLane::ColorX}) {
        const f32 value = row.lane == lane ? row.row : 1.0f;
        effect.SetAttribute(CornLaneAttribute(lane), {value, 1.0f, 1.0f, 1.0f});
    }
    effect.SetAttribute("Game.Scale", {1.0f, 1.0f, 1.0f, 1.0f});
    effect.SetEmitterPosition(0.02f * static_cast<f32>(step), 0.0f, 0.5f);
    effect.Tick(1.0f / 60.0f);
}

/// Whether a field is one float read back from a constant in @p a, which fills
/// every lane, and from a stored value in @p b, which fills the first.
bool OneFloat(const corn_sim::Lanes& a, const corn_sim::Lanes& b) {
    return a[1] == a[0] && a[2] == a[0] && a[3] == a[0] && b[1] == 0.0f && b[2] == 0.0f && b[3] == 0.0f;
}

/// The furthest any field of any particle of @p b is from @p a's, over 120
/// steps; infinite where they do not have as many.
f64 Apart(const fs::path& a, const CornEffectRow& rowA, const fs::path& b, const CornEffectRow& rowB) {
    const auto x = Load(a), y = Load(b);
    REQUIRE(x->LayerCount() == y->LayerCount());
    f64 worst = 0.0;
    std::size_t living = 0;
    for (u32 step = 0; step < 120; ++step) {
        Step(*x, rowA, step);
        Step(*y, rowB, step);
        for (std::size_t l = 0; l < x->LayerCount(); ++l) {
            if (x->Alive(l) != y->Alive(l))
                return INFINITY;
            living += x->Alive(l);
            for (const std::string& name : x->FieldNames(l)) {
                const auto p = x->Field(l, name), q = y->Field(l, name);
                if (p.size() != q.size())
                    continue; // an attribute or an intrinsic of one of them alone
                for (std::size_t i = 0; i < p.size(); ++i)
                    for (std::size_t c = 0; c < (OneFloat(p[i], q[i]) ? 1u : 4u); ++c)
                        worst = std::max(worst, std::fabs(static_cast<f64>(p[i][c]) - q[i][c]) /
                                                    std::max(1.0, std::fabs(static_cast<f64>(p[i][c]))));
            }
        }
    }
    REQUIRE(living > 200u);
    CHECK(x->Issues().empty());
    CHECK(y->Issues().empty());
    return worst;
}

/// What each layer that ever lived gave birth to, summed over @p seeds runs.
std::vector<f64> Births(const fs::path& pkb, const CornEffectRow& row, u32 seeds) {
    std::vector<f64> sum;
    for (u32 seed = 0; seed < seeds; ++seed) {
        const auto effect = Load(pkb);
        effect->SetSeed(0x1000u + seed * 7919u);
        for (u32 step = 0; step < 90; ++step)
            Step(*effect, row, step);
        CHECK(effect->Issues().empty());
        sum.resize(effect->LayerCount());
        for (std::size_t l = 0; l < sum.size(); ++l)
            sum[l] += static_cast<f64>(effect->Spawned(l));
    }
    std::erase(sum, 0.0);
    return sum;
}

std::size_t Count(const std::string& text, std::string_view what) {
    std::size_t n = 0;
    for (std::size_t at = text.find(what); at != std::string::npos; at = text.find(what, at + 1))
        ++n;
    return n;
}

/// A folder of its own under the system temp directory, removed afterwards.
struct TempDir {
    TempDir() {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path = fs::temp_directory_path() / ("corn_effect_pack_test_" + std::to_string(stamp));
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
    fs::path path;
};

/// The layers the StarCraft II fitter takes @p pkb to draw on a node of @p row.
u32 DrawnLayers(const fs::path& pkb, const CornEffectRow& row) {
    std::ifstream file(pkb, std::ios::binary);
    const std::vector<u8> bytes{std::istreambuf_iterator<char>(file), {}};
    const corn_read::ReadResult effect = corn_read::ReadEffect(bytes);
    INFO(effect.error);
    REQUIRE(effect.model);
    corn_fit::FitOptions options;
    for (corn_fit::AttributeWrite& attribute : options.attributes)
        if (attribute.first == CornLaneAttribute(row.lane))
            attribute.second[0] = row.row;
    return corn_fit::FitEffect(*effect.model, options).drawn;
}

std::size_t PkbCount(const fs::path& folder) {
    std::size_t n = 0;
    for (const auto& entry : fs::directory_iterator(folder))
        n += entry.path().extension() == ".pkb" ? 1 : 0;
    return n;
}

CornEffects BuildInto(const fs::path& folder, const std::vector<CfxBundle>& bundles, bool one,
                      wem::Diagnostics& diagnostics) {
    CornBuildContext context;
    context.outputDir = folder;
    context.modelStem = "unit";
    context.keepSources = true;
    context.oneEffectFile = one;
    return BuildCornEffects(bundles, WowCfxLibrary(), context, {"nothing is written", "it is not written"}, diagnostics);
}

/// A call to nothing: the one kind of mistake CornSyrup does not pass over.
void Break(CfxBundle& bundle) {
    std::string& code = FileOf(bundle, "code.cfx");
    const std::size_t at = code.find("wow.step_pos(");
    REQUIRE(at != std::string::npos);
    code.replace(at, 12, "wow.no_such_fn");
}

} // namespace

TEST_CASE("effects alike but for numbers are rows of one, and play as they did", "[corn][pack]") {
    const std::vector<CfxBundle> bundles = Bundles();
    const CornLane lane = PickCornRowLane(bundles);
    REQUIRE(lane == CornLane::Speed);
    const CornTables tables = TableCornEffects(bundles, lane);
    REQUIRE(tables.rows.size() == bundles.size());
    // The three embers are one; every effect has a row of its own.
    REQUIRE(tables.bundles.size() == 3u);
    CHECK(tables.rows[1].bundle == tables.rows[0].bundle);
    CHECK(tables.rows[2].bundle == tables.rows[0].bundle);
    for (std::size_t b = 0; b < bundles.size(); ++b)
        CHECK(tables.rows[b].row == static_cast<f32>(std::count_if(
                                        tables.rows.begin(), tables.rows.end(),
                                        [&](const CornEffectRow& r) { return r.row < tables.rows[b].row; })));

    const fs::path merged = Build(tables.bundles[tables.rows[0].bundle]);
    for (std::size_t b = 0; b < 3; ++b) {
        INFO(bundles[b].name);
        const fs::path own = Build(bundles[b]);
        CHECK(Apart(own, {}, merged, tables.rows[b]) < 1e-5);
        // Another's row is told apart, or the check above says nothing.
        CHECK(Apart(own, {}, merged, tables.rows[(b + 1) % 3]) > 1e-2);
    }
}

TEST_CASE("an effect with no twin, a taken lane or a form not known keeps its text", "[corn][pack]") {
    std::vector<CfxBundle> bundles = Bundles();
    const CornTables all = TableCornEffects(bundles, CornLane::Speed);
    CHECK(all.bundles[all.rows[3].bundle].files == bundles[3].files);
    CHECK(all.rows[3].lane == CornLane::Speed);

    // Marked alone, and with no lane at all: as they came, in their order.
    const CornTables apart = TableCornEffects(bundles, CornLane::Speed, {true, false, false, false, false});
    CHECK(apart.rows[0].lane == CornLane::Count);
    CHECK(apart.bundles[apart.rows[0].bundle].files == bundles[0].files);
    CHECK(apart.rows[1].bundle == apart.rows[2].bundle);
    const CornTables none = TableCornEffects(bundles, CornLane::Count);
    REQUIRE(none.bundles.size() == bundles.size());
    for (std::size_t b = 0; b < bundles.size(); ++b) {
        CHECK(none.rows[b].bundle == b);
        CHECK(none.rows[b].lane == CornLane::Count);
        CHECK(none.bundles[b].files == bundles[b].files);
    }

    // The keyed ember's rate rides KPPE, so no row can.
    CHECK_FALSE(CornLaneIsFree(bundles[4], CornLane::EmissionRate));
    CHECK(TableCornEffects(bundles, CornLane::EmissionRate).rows[4].lane == CornLane::Count);

    FileOf(bundles[1], "code.cfx") += "// w_ix\n";
    const CornTables strange = TableCornEffects(bundles, CornLane::Speed);
    CHECK(strange.rows[1].lane == CornLane::Count);
    CHECK(strange.rows[0].bundle == strange.rows[2].bundle);
}

TEST_CASE("a pack starts the effect a node names and no other", "[corn][pack]") {
    const std::vector<CfxBundle> bundles = Bundles();
    const CornLane lane = PickCornRowLane(bundles);
    const CornTables tables = TableCornEffects(bundles, lane);
    const std::optional<CornPack> pack = PackCornEffects(tables, lane, "unit");
    REQUIRE(pack.has_value());
    CHECK(std::all_of(pack->packed.begin(), pack->packed.end(), [](bool p) { return p; }));
    // The game reads the first node's stream key for a whole page of them, so
    // there is one stream read an effect, and the key is never chosen.
    const std::string code = FileOf(pack->bundle, "code.cfx");
    CHECK(Count(code, "EventStream.generate(") == tables.bundles.size());
    CHECK(Count(code, "layer w_root ") == 1u);

    const fs::path packed = Build(pack->bundle);
    for (std::size_t b = 0; b < bundles.size(); ++b) {
        INFO(bundles[b].name);
        // A layer's seed is its place in the file, so random births are
        // compared over many runs: here every one is even, but for the root's
        // own share.
        const std::vector<f64> own = Births(Build(bundles[b]), {}, 8);
        const std::vector<f64> its = Births(packed, tables.rows[b], 8);
        REQUIRE(own.size() >= 2u);
        REQUIRE(its.size() == own.size());
        for (std::size_t l = 0; l < own.size(); ++l)
            CHECK(std::fabs(its[l] - own[l]) <= 0.02 * own[l]);
    }
    // A row of nothing in the file starts nothing.
    CHECK(Births(packed, {0, lane, 77.0f}, 1).empty());

    // Converted on to StarCraft II, a node is fitted with its own effect alone.
    for (std::size_t b = 0; b < bundles.size(); ++b) {
        INFO(bundles[b].name);
        const u32 own = DrawnLayers(Build(bundles[b]), {});
        CHECK(own > 0u);
        CHECK(DrawnLayers(packed, tables.rows[b]) == own);
    }
    CHECK(DrawnLayers(packed, {0, lane, 77.0f}) == 0u);

    // One table is a file already.
    CHECK_FALSE(PackCornEffects(TableCornEffects({bundles.data(), 3}, lane), lane, "unit").has_value());
}

TEST_CASE("a node starts its own effect though the first update knows none of its values", "[corn][pack]") {
    const std::vector<CfxBundle> bundles = Bundles();
    const CornLane lane = PickCornRowLane(bundles);
    const CornTables tables = TableCornEffects(bundles, lane);
    const std::optional<CornPack> pack = PackCornEffects(tables, lane, "unit");
    REQUIRE(pack.has_value());
    const fs::path packed = Build(pack->bundle);
    for (std::size_t b = 0; b < bundles.size(); ++b) {
        INFO(bundles[b].name);
        // The layers that lived name the effect: they are those of a start that
        // knew the row at once.
        std::vector<bool> lived[2];
        for (const bool late : {false, true}) {
            const auto effect = Load(packed);
            if (late)
                effect->StartOnDefaults();
            for (u32 step = 0; step < 90; ++step)
                Step(*effect, tables.rows[b], step);
            CHECK(effect->Issues().empty());
            for (std::size_t l = 0; l < effect->LayerCount(); ++l)
                lived[late].push_back(effect->Spawned(l) != 0);
        }
        CHECK(lived[0] == lived[1]);
        CHECK(std::count(lived[1].begin(), lived[1].end(), true) == 2); // the root and the particles
    }
}

TEST_CASE("a colour a node's lanes hold still is keyed twice in every sequence", "[corn][pack]") {
    // The game writes a unit's tint over the static, and over a lone key.
    wem::Document doc;
    doc.models.emplace_back();
    for (const Vector3f colour : {Vector3f{5.0f, 1.0f, 1.0f}, Vector3f{1.0f, 1.0f, 1.0f}, Vector3f{2.0f, 1.0f, 1.0f}}) {
        wem::Node node;
        node.kind = wem::NodeKind::Wc3CornEmitter;
        wem::Wc3CornEmitterPayload corn;
        corn.color = colour;
        node.payload = corn;
        doc.models[0].nodes.add(std::move(node));
    }
    for (const f32 duration : {1.0f, 2.5f}) {
        wem::Clip clip;
        clip.model = 0;
        clip.duration = duration;
        clip.containers.emplace_back();
        doc.clips.push_back(std::move(clip));
    }
    // The third is keyed already: once in the first sequence, twice in the other.
    wem::AnimChannel channel;
    channel.id = doc.models[0].animChannels.nextFreeId();
    channel.target = CornLaneTarget(2, CornLane::ColorX);
    channel.valueType = wem::geom::AttrType::F32x3;
    doc.models[0].animChannels.add(channel);
    const std::vector<f32> a = {3.0f, 1.0f, 1.0f}, b = {4.0f, 1.0f, 1.0f};
    doc.clips[0].containers[0].subTracks.push_back(CornSubTrack(channel.id, wem::Interpolation::Step, {0.0f}, {a}));
    doc.clips[1].containers[0].subTracks.push_back(
        CornSubTrack(channel.id, wem::Interpolation::Step, {0.0f, 1.0f}, {a, b}));

    for (u32 node = 0; node < 3; ++node)
        HoldCornColour(doc, 0, node, CornLane::Speed);

    const auto& channels = doc.models[0].animChannels.channels;
    REQUIRE(channels.size() == 2u); // none for the white one
    const auto keysOf = [&](u32 id, std::size_t clip) -> const wem::SubTrack& {
        for (const wem::SubTrack& sub : doc.clips[clip].containers[0].subTracks)
            if (sub.channel == id)
                return sub;
        FAIL("the sequence has no key");
        return doc.clips[clip].containers[0].subTracks.front();
    };
    const auto valueOf = [](const wem::SubTrack& sub, std::size_t key) {
        std::array<f32, 3> v{};
        REQUIRE(sub.values.size() >= (key + 1) * sizeof(v));
        std::memcpy(v.data(), sub.values.data() + key * sizeof(v), sizeof(v));
        return v;
    };
    CHECK(channels[1].target.node == 0u);
    for (std::size_t c = 0; c < doc.clips.size(); ++c) {
        const wem::SubTrack& sub = keysOf(channels[1].id, c);
        CHECK(sub.times == std::vector<f32>{0.0f, doc.clips[c].duration});
        CHECK(valueOf(sub, 0) == std::array<f32, 3>{5.0f, 1.0f, 1.0f});
        CHECK(valueOf(sub, 1) == valueOf(sub, 0));
    }
    CHECK(keysOf(channel.id, 0).times == std::vector<f32>{0.0f, 1.0f});
    CHECK(valueOf(keysOf(channel.id, 0), 1) == std::array<f32, 3>{3.0f, 1.0f, 1.0f});
    CHECK(keysOf(channel.id, 1).times == std::vector<f32>{0.0f, 1.0f}); // as it was
    CHECK(valueOf(keysOf(channel.id, 1), 1) == std::array<f32, 3>{4.0f, 1.0f, 1.0f});

    // Row 1 looks white, and is keyed: a tint would make it another row.
    HoldCornColour(doc, 0, 1, CornLane::ColorX);
    REQUIRE(channels.size() == 3u);
    CHECK(channels[2].target.node == 1u);
    CHECK(keysOf(channels[2].id, 1).times == std::vector<f32>{0.0f, 2.5f});
}

TEST_CASE("a model's effects are written as one file, or each as its own", "[corn][pack]") {
    const std::vector<CfxBundle> bundles = Bundles();
    const TempDir temp;
    wem::Diagnostics diagnostics;
    const CornEffects one = BuildInto(temp.path / "one", bundles, true, diagnostics);
    CHECK(one.built == 5u);
    CHECK(one.files == 1u);
    CHECK(one.Report() == "5 PopcornFX effect(s) in 1 file(s)");
    CHECK(PkbCount(temp.path / "one" / "unit_fx") == 1u);
    for (const std::optional<CornEffectUse>& use : one.uses) {
        REQUIRE(use.has_value());
        CHECK(use->path == "unit_fx\\unit.pkb");
        CHECK(use->lane == CornLane::Speed);
    }

    const CornEffects each = BuildInto(temp.path / "each", bundles, false, diagnostics);
    CHECK(each.files == 5u);
    CHECK(each.Report() == "5 PopcornFX effect(s)");
    for (std::size_t b = 0; b < bundles.size(); ++b) {
        REQUIRE(each.uses[b].has_value());
        CHECK(each.uses[b]->path == "unit_fx\\" + bundles[b].name + ".pkb");
        CHECK(each.uses[b]->lane == CornLane::Count);
    }
    CHECK(diagnostics.all().empty());
}

TEST_CASE("an effect that does not build costs the others nothing", "[corn][pack]") {
    for (const std::size_t broken : {std::size_t{1}, std::size_t{3}}) {
        std::vector<CfxBundle> bundles = Bundles();
        Break(bundles[broken]);
        INFO(bundles[broken].name);
        const TempDir temp;
        wem::Diagnostics diagnostics;
        const CornEffects effects = BuildInto(temp.path, bundles, true, diagnostics);
        CHECK(effects.built == 4u);
        CHECK(effects.files == 1u);
        for (std::size_t b = 0; b < bundles.size(); ++b)
            CHECK(effects.uses[b].has_value() == (b != broken));
        REQUIRE(diagnostics.all().size() == 1u);
        CHECK(diagnostics.all().front().message.find("'" + bundles[broken].name + "' did not build (") !=
              std::string::npos);
    }
}
