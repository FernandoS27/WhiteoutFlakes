#include "corn_effect_build.h"

#include "corn_effect_pack.h"
#include "corn_effect_table.h"
#include "sc2_corn_sheet.h"
#include "texture_codec.h"

#include "whiteout/flakes/util/path_utf8.h"

#include <cornsyrup.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <fstream>
#include <system_error>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace whiteout::flakes {

namespace fs = std::filesystem;

std::string CornSyrupName() {
    return std::string("cornsyrup ") + cornsyrup_version();
}

std::string BuildCfxBundle(const fs::path& bundle, const fs::path& pkb) {
    // Windows paths go as UTF-16, so a folder under a non-ASCII user name reads.
#ifdef _WIN32
    const CsStatus status = cornsyrup_build_w(bundle.c_str(), pkb.c_str(), nullptr);
#else
    const CsStatus status = cornsyrup_build_with(bundle.c_str(), pkb.c_str(), nullptr);
#endif
    if (status == CS_OK) {
        return {};
    }
    // The calling thread's reason, its first line: a report is one line a bundle.
    std::string reason(cornsyrup_last_error(nullptr, 0) + 1, '\0');
    reason.resize(cornsyrup_last_error(reason.data(), reason.size()));
    reason.resize(std::min(reason.find('\n'), reason.size()));
    while (!reason.empty() && (reason.back() == '\r' || reason.back() == ' ')) {
        reason.pop_back();
    }
    return reason.empty() ? "status " + std::to_string(static_cast<int>(status)) : reason;
}

namespace {

namespace wem = ::whiteout::models::wem;

bool WriteText(const fs::path& file, std::string_view text) {
    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);
    std::ofstream out(file, std::ios::binary);
    if (!out) {
        return false;
    }
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    return static_cast<bool>(out);
}

/// A fresh folder of our own under the temp directory.
fs::path TempTree() {
    static std::atomic<u32> counter{0};
    std::error_code ec;
#ifdef _WIN32
    const u32 pid = static_cast<u32>(GetCurrentProcessId());
#else
    const u32 pid = 0;
#endif
    const fs::path dir = fs::temp_directory_path(ec) / "WhiteoutFlakes" / "corn" /
                         (std::to_string(pid) + "-" + std::to_string(counter.fetch_add(1)));
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    return dir;
}

/// Bundles written beside their library and built, in a folder of our own that
/// goes with this.
struct BuiltTree {
    fs::path dir = TempTree();
    bool wrote = true;
    /// By bundle: empty where its `.pkb` is there, otherwise why it is not.
    std::vector<std::string> failures;

    BuiltTree(std::span<const CfxBundle> bundles, std::span<const CfxLibraryFile> library);
    BuiltTree(const BuiltTree&) = delete;
    BuiltTree& operator=(const BuiltTree&) = delete;
    ~BuiltTree() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }

    fs::path File(const CfxBundle& bundle, std::string_view extension) const {
        return dir / FsPathFromUtf8(bundle.name + std::string(extension));
    }
};

BuiltTree::BuiltTree(std::span<const CfxBundle> bundles, std::span<const CfxLibraryFile> library)
    : failures(bundles.size()) {
    // Sources: the library once, each bundle beside it.
    for (const CfxLibraryFile& lib : library) {
        wrote = WriteText(dir / "cfxlib" / fs::path(std::string(lib.path)), lib.text) && wrote;
    }
    for (const CfxBundle& bundle : bundles) {
        for (const auto& [file, text] : bundle.files) {
            wrote = WriteText(File(bundle, ".cfxb") / file, text) && wrote;
        }
    }
    if (!wrote || bundles.empty()) {
        return;
    }

    // A few builds at a time; each worker writes only its own slots.
    const u32 cores = std::max(1u, std::thread::hardware_concurrency());
    const u32 workers = std::min<u32>({8u, std::max(1u, cores / 2u), static_cast<u32>(bundles.size())});
    std::vector<std::thread> threads;
    for (u32 w = 0; w < workers; ++w) {
        threads.emplace_back([&, w] {
            for (std::size_t b = w; b < bundles.size(); b += workers) {
                const fs::path pkb = File(bundles[b], ".pkb");
                failures[b] = BuildCfxBundle(File(bundles[b], ".cfxb"), pkb);
                std::error_code ec;
                if (failures[b].empty() && !fs::is_regular_file(pkb, ec)) {
                    failures[b] = "no .pkb written";
                }
            }
        });
    }
    for (std::thread& t : threads) {
        t.join();
    }
}

/// What @p tree built of @p bundles, beside the model with its textures. Per
/// bundle its archive-relative path, or nothing when it did not build.
std::vector<std::optional<std::string>> DeliverBundles(const BuiltTree& tree, std::span<const CfxBundle> bundles,
                                                       const CornBuildContext& context,
                                                       const CornFallback& fallback, wem::Diagnostics& diagnostics);

} // namespace

::whiteout::textures::Texture CornGeneratedPixels(CornGeneratedTexture which) {
    namespace tx = ::whiteout::textures;
    if (which == CornGeneratedTexture::CutoffLut) {
        // AlphaRemap reads (alpha, cursor) and takes R (`popcorn_ps_body`).
        // The cursor is the cutoff times the vertex alpha, the alpha the
        // texture's times the same, so `u >= v` is 12.1's `texA >= cutoff`.
        // At texel centres, which the bilinear lookup lands between.
        constexpr u32 kSize = 256;
        tx::Texture t = tx::Texture::create2D(tx::PixelFormat::RGBA8, kSize, kSize, 1);
        const std::span<u8> px = t.data();
        for (u32 y = 0; y < kSize; ++y) {
            for (u32 x = 0; x < kSize; ++x) {
                const f32 u = (static_cast<f32>(x) + 0.5f) / static_cast<f32>(kSize);
                const f32 v = (static_cast<f32>(y) + 0.5f) / static_cast<f32>(kSize);
                const u8 value = u >= v ? static_cast<u8>(std::lround(u * 255.0f)) : 0;
                u8* p = px.data() + (static_cast<std::size_t>(y) * kSize + x) * 4;
                p[0] = value;
                p[1] = value;
                p[2] = value;
                p[3] = 255;
            }
        }
        t.setSrgb(false);
        return t;
    }
    if (const f32 gain = Sc2AlphaLutGain(which); gain > 0.0f) {
        // A texel holds what its centre maps to, which the bilinear lookup then
        // reads straight; the ends read whole, so a clear texel is exactly 0.
        // The first one's reach is lost to that, and dense smoke is dozens of
        // layers of a few steps each: 1024 wide it is a quarter of a step. The
        // test on texel row y is y/255, where `Sc2AlphaLutCursor` lands.
        const bool tested = which >= CornGeneratedTexture::Sc2AlphaTestLut;
        const u32 width = tested ? 256 : 1024;
        const u32 height = tested ? 256 : 4;
        tx::Texture t = tx::Texture::create2D(tx::PixelFormat::RGBA8, width, height, 1);
        const std::span<u8> px = t.data();
        for (u32 y = 0; y < height; ++y)
            for (u32 x = 0; x < width; ++x) {
                const f32 u = x == 0          ? 0.0f
                              : x + 1 == width ? 1.0f
                                               : (static_cast<f32>(x) + 0.5f) / static_cast<f32>(width);
                const f32 a = gain * u;
                const bool passes = !tested || a * 255.0f + 1e-3f >= static_cast<f32>(y);
                u8* p = px.data() + (static_cast<std::size_t>(y) * width + x) * 4;
                p[0] = p[1] = p[2] = passes ? static_cast<u8>(std::lround(std::min(a, 1.0f) * 255.0f)) : 0;
                p[3] = 255;
            }
        t.setSrgb(false);
        return t;
    }
    if (which == CornGeneratedTexture::Sc2MultiplyLut || which == CornGeneratedTexture::Sc2MultiplyLut2x) {
        // The scene times `x` in StarCraft II shows as it does times `x^p` here
        // (`kSc2SheetPower`), and black over it at `a` leaves `1 − a`. The ends
        // read whole, so what multiplies by one covers nothing.
        const f32 scale = which == CornGeneratedTexture::Sc2MultiplyLut2x ? 2.0f : 1.0f;
        constexpr u32 kWidth = 1024;
        constexpr u32 kHeight = 4;
        tx::Texture t = tx::Texture::create2D(tx::PixelFormat::RGBA8, kWidth, kHeight, 1);
        const std::span<u8> px = t.data();
        for (u32 x = 0; x < kWidth; ++x) {
            const f32 u = x == 0            ? 0.0f
                          : x + 1 == kWidth ? 1.0f
                                            : (static_cast<f32>(x) + 0.5f) / static_cast<f32>(kWidth);
            const f32 covers = 1.0f - std::pow(std::min(scale * u, 1.0f), kSc2SheetPower);
            for (u32 y = 0; y < kHeight; ++y) {
                u8* p = px.data() + (static_cast<std::size_t>(y) * kWidth + x) * 4;
                p[0] = p[1] = p[2] = static_cast<u8>(std::lround(covers * 255.0f));
                p[3] = 255;
            }
        }
        t.setSrgb(false);
        return t;
    }
    // `min(1, pow(min(1, g·alpha), 10·ch6))` (`d3_particle.slang`): the
    // chain's gain clamped as the ROP clamps it, then the tail. The cursor
    // is channel 6 on rows `y / 255`, row 0 no tail at all, as the
    // shader's `erode > 0` test leaves it. The alpha is the quad's whole,
    // the writer's colour alpha folded in (D3_CORN_EXPORT_DESIGN.md §7).
    // Texel x is alpha x/255, so a clear texel reads exactly 0 however
    // steep the gain.
    const f32 gain = D3AlphaLutGain(which);
    constexpr u32 kSize = 256;
    tx::Texture t = tx::Texture::create2D(tx::PixelFormat::RGBA8, kSize, kSize, 1);
    const std::span<u8> px = t.data();
    for (u32 y = 0; y < kSize; ++y) {
        const f32 exponent = 10.0f * static_cast<f32>(y) / 255.0f;
        for (u32 x = 0; x < kSize; ++x) {
            const f32 u = std::min(1.0f, gain * static_cast<f32>(x) / static_cast<f32>(kSize - 1));
            const f32 a = y == 0 ? u : std::min(1.0f, std::pow(u, exponent));
            const u8 value = static_cast<u8>(std::lround(a * 255.0f));
            u8* p = px.data() + (static_cast<std::size_t>(y) * kSize + x) * 4;
            p[0] = value;
            p[1] = value;
            p[2] = value;
            p[3] = 255;
        }
    }
    t.setSrgb(false);
    return t;
}

namespace {

std::vector<std::optional<std::string>> DeliverBundles(const BuiltTree& tree, std::span<const CfxBundle> bundles,
                                                       const CornBuildContext& context,
                                                       const CornFallback& fallback, wem::Diagnostics& diagnostics) {
    std::vector<std::optional<std::string>> effectPaths(bundles.size());
    if (!tree.wrote) {
        diagnostics.warn(wem::DiagCode::Unspecified,
                         "the PopcornFX effect sources could not be written to '" + PathToUtf8(tree.dir) + "'; " +
                             fallback.all);
        return effectPaths;
    }

    // Built effects beside the model, archive-relative, with their textures.
    const std::string fxFolder = context.modelStem + "_fx";
    const fs::path folder = context.outputDir / FsPathFromUtf8(fxFolder);
    std::vector<CornGeneratedTexture> generated;
    for (std::size_t b = 0; b < bundles.size(); ++b) {
        const CfxBundle& bundle = bundles[b];
        std::error_code ec;
        if (!tree.failures[b].empty()) {
            diagnostics.warn(wem::DiagCode::LossyKindConversion,
                             "the PopcornFX effect '" + bundle.name + "' did not build (" + tree.failures[b] +
                                 "); " + fallback.one + " (" + CornSyrupName() + ")");
            continue;
        }
        const fs::path target = folder / FsPathFromUtf8(bundle.name + ".pkb");
        fs::create_directories(folder, ec);
        fs::copy_file(tree.File(bundle, ".pkb"), target, fs::copy_options::overwrite_existing, ec);
        if (ec) {
            diagnostics.warn(wem::DiagCode::Unspecified, "could not write '" + PathToUtf8(target) + "'; " +
                                                             fallback.one);
            continue;
        }
        for (const CornTextureNeed& need : bundle.textures) {
            if (context.writeTexture && !context.writeTexture(need.documentTexture)) {
                diagnostics.warn(wem::DiagCode::TextureUnresolved,
                                 "a texture of the PopcornFX effect '" + bundle.name +
                                     "' was not written");
            }
        }
        effectPaths[b] = fxFolder + "\\" + bundle.name + ".pkb";
        for (const CornGeneratedTexture g : bundle.generated) {
            if (std::find(generated.begin(), generated.end(), g) == generated.end()) {
                generated.push_back(g);
            }
        }
    }
    // The textures no source holds, once, where the effects name them.
    if (context.writeTexture) {
        for (const CornGeneratedTexture g : generated) {
            const fs::path file = folder / CornGeneratedName(g);
            const EncodedTexture made = EncodeTextureAs(CornGeneratedPixels(g), ".dds");
            std::error_code wec;
            fs::create_directories(file.parent_path(), wec);
            std::ofstream out(file, std::ios::binary);
            if (made) {
                out.write(reinterpret_cast<const char*>(made.bytes.data()),
                          static_cast<std::streamsize>(made.bytes.size()));
            }
            if (!made || !out) {
                diagnostics.warn(wem::DiagCode::TextureUnresolved,
                                 "the PopcornFX texture '" + PathToUtf8(file) + "' was not written");
            }
        }
    }

    if (context.keepSources) {
        std::error_code ec;
        const fs::path src = folder / "src";
        fs::create_directories(src, ec);
        fs::copy(tree.dir, src, fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
        if (ec) {
            diagnostics.warn(wem::DiagCode::Unspecified,
                             "the PopcornFX effect sources were not copied to '" + PathToUtf8(src) + "'");
        }
    }
    return effectPaths;
}

/// What the file of a whole model is called: the model's name, unless one of
/// its effects has it (a name Windows reads as the same counts).
std::string PackName(const std::string& stem, std::span<const CfxBundle> bundles) {
    const auto same = [](const std::string& a, const std::string& b) {
        return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](unsigned char x, unsigned char y) {
            return std::tolower(x) == std::tolower(y);
        });
    };
    std::string name = stem;
    while (std::any_of(bundles.begin(), bundles.end(), [&](const CfxBundle& b) { return same(b.name, name); })) {
        name += "_pack";
    }
    return name;
}

} // namespace

std::vector<std::optional<std::string>> BuildCornBundles(std::span<const CfxBundle> bundles,
                                                         std::span<const CfxLibraryFile> library,
                                                         const CornBuildContext& context,
                                                         const CornFallback& fallback,
                                                         wem::Diagnostics& diagnostics) {
    if (bundles.empty()) {
        return {};
    }
    return DeliverBundles(BuiltTree(bundles, library), bundles, context, fallback, diagnostics);
}

std::string CornEffects::Report() const {
    return std::to_string(built) + " PopcornFX effect(s)" +
           (files < built ? " in " + std::to_string(files) + " file(s)" : std::string());
}

CornEffects BuildCornEffects(std::span<const CfxBundle> bundles, std::span<const CfxLibraryFile> library,
                             const CornBuildContext& context, const CornFallback& fallback,
                             wem::Diagnostics& diagnostics) {
    CornEffects out;
    out.uses.resize(bundles.size());
    if (bundles.empty()) {
        return out;
    }
    const CornLane lane =
        context.oneEffectFile && bundles.size() > 1 ? PickCornRowLane(bundles) : CornLane::Count;
    bool packs = lane != CornLane::Count;
    // The effects known not to build with others. Each round below either adds
    // some or gives up the pack, so there is a last one.
    std::vector<bool> alone(bundles.size(), !packs);
    for (;;) {
        const CornTables tables = TableCornEffects(bundles, lane, alone);
        const std::optional<CornPack> pack =
            packs ? PackCornEffects(tables, lane, PackName(context.modelStem, bundles)) : std::nullopt;
        std::vector<CfxBundle> files;
        std::vector<u32> fileOf(tables.bundles.size(), 0);
        if (pack) {
            files.push_back(pack->bundle);
        }
        for (std::size_t t = 0; t < tables.bundles.size(); ++t) {
            if (!pack || !pack->packed[t]) {
                fileOf[t] = static_cast<u32>(files.size());
                files.push_back(tables.bundles[t]);
            }
        }
        const BuiltTree tree(files, library);

        // Which tables do not build. One in a pack that fails is tried by itself.
        std::vector<bool> fails(tables.bundles.size(), false);
        const bool packFails = pack && !tree.failures[0].empty();
        if (packFails) {
            std::vector<CfxBundle> tried;
            std::vector<std::size_t> which;
            for (std::size_t t = 0; t < tables.bundles.size(); ++t) {
                if (pack->packed[t]) {
                    tried.push_back(tables.bundles[t]);
                    which.push_back(t);
                }
            }
            const BuiltTree each(tried, library);
            for (std::size_t k = 0; k < which.size(); ++k) {
                fails[which[k]] = !each.failures[k].empty();
            }
        }
        for (std::size_t t = 0; t < tables.bundles.size(); ++t) {
            if (!pack || !pack->packed[t]) {
                fails[t] = !tree.failures[fileOf[t]].empty();
            }
        }
        bool again = false;
        for (std::size_t b = 0; b < bundles.size(); ++b) {
            if (fails[tables.rows[b].bundle] && tables.rows[b].lane != CornLane::Count) {
                alone[b] = true;
                again = true;
            }
        }
        if (packFails && !again) {
            diagnostics.info(wem::DiagCode::LossyKindConversion,
                             "the PopcornFX effects did not build as one file (" + tree.failures[0] +
                                 ") and are written one by one (" + CornSyrupName() + ")");
            packs = false;
            again = true;
        }
        if (again && tree.wrote) {
            continue;
        }

        const std::vector<std::optional<std::string>> paths =
            DeliverBundles(tree, files, context, fallback, diagnostics);
        for (const std::optional<std::string>& path : paths) {
            out.files += path ? 1 : 0;
        }
        for (std::size_t b = 0; b < bundles.size(); ++b) {
            const CornEffectRow& row = tables.rows[b];
            if (const std::optional<std::string>& path = paths[fileOf[row.bundle]]) {
                out.uses[b] = CornEffectUse{*path, row.lane, row.row};
                ++out.built;
            }
        }
        return out;
    }
}

CornEffects BuildM2CornEffects(const M2CornPlan& plan, const CornBuildContext& context,
                               wem::Diagnostics& diagnostics) {
    return BuildCornEffects(plan.bundles, WowCfxLibrary(), context,
                            {"every World of Warcraft particle stays a PRE2", "its emitters stay PRE2"},
                            diagnostics);
}

void CrossM2EmittersToCorn(wem::Document& staged, const CornBuildContext& context,
                           wem::Diagnostics& diagnostics) {
    // The other models an emitter names, made before the plan, which reads no file.
    M2CornOptions options = context.writer;
    options.fxFolder = context.modelStem + "_fx";
    if (context.resolveForeign) {
        for (u32 m = 0; m < staged.models.size(); ++m) {
            const wem::Model& model = staged.models[m];
            for (u32 n = 0; n < model.nodes.size(); ++n) {
                const wem::Node& node = model.nodes.nodes[n];
                if (node.kind != wem::NodeKind::M2ParticleEmitter || node.removed) {
                    continue;
                }
                const auto& emitter = std::get<wem::M2ParticleEmitterPayload>(node.payload);
                if (emitter.particleModel.empty() && emitter.trailModel.empty()) {
                    continue;
                }
                options.foreign[{m, n}] = context.resolveForeign(emitter);
            }
        }
    }
    const M2CornPlan plan = PlanM2CornEmitters(staged, options);
    diagnostics.append(plan.diagnostics);
    if (plan.bundles.empty()) {
        return;
    }
    const CornEffects effects = BuildM2CornEffects(plan, context, diagnostics);
    ApplyM2CornEmitters(staged, plan, effects.uses);

    u32 nodes = 0;
    for (const M2CornNodePlan& np : plan.nodes) {
        nodes += effects.uses[np.bundle] ? 1 : 0;
    }
    diagnostics.info(wem::DiagCode::LossyKindConversion,
                     std::to_string(nodes) + " World of Warcraft particle emitter(s) became " +
                         effects.Report() + "; " + std::to_string(plan.refused + (plan.nodes.size() - nodes)) +
                         " stay PRE2 (" + CornSyrupName() + ")");
}

} // namespace whiteout::flakes
