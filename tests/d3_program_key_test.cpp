// ============================================================================
// The pass -> retail program key (src/io/d3/d3_program_key.*).
//
// The hash is only right if EVERY define in its 63-line block is: one wrong
// default, one float printed differently, one tag out of registry order and
// every pass names a file that does not exist. So the gate is the whole
// shipped set — each of the 1,831 passes' PS and VS hash must name a file in
// `Windows\CompiledShader` — plus one worked example pinned by value.
//
// Needs the installed client; skipped (not passed) without one.
// ============================================================================

#include <catch2/catch_test_macros.hpp>

#include "io/d3/d3_program_key.h"
#include "io/file_content_provider.h"
#include "whiteout/flakes/content_ref.h"

#include <whiteout/sno/d3/native/d3_native.h>

#include <cstdio>
#include <cstdlib>
#include <string>

using namespace ::whiteout;
using ::whiteout::flakes::ContentRef;
using ::whiteout::flakes::ProductId;
using ::whiteout::flakes::io::FileContentProvider;
namespace fio = ::whiteout::flakes::io;
namespace d3n = ::whiteout::sno::d3::native;

TEST_CASE("The engine's lookup2 variant", "[d3][program]") {
    // Values from D3_RENDER_AUDIT/pipeline/shd.py, the port that recomputes all
    // 1,831 shipped passes. The 30-byte key is the case that tells the engine's
    // tail-length mix from Jenkins' whole-length one.
    CHECK(fio::D3Lookup2("", 0) == 0xBD49D10Du);
    CHECK(fio::D3Lookup2("PS", 0) == 0xEE17A001u);
    CHECK(fio::D3Lookup2("Four score and seven years ago", 0) == 0xA43E7029u);
    CHECK(fio::D3Lookup2("Four score and seven years ago", 1) == 0x33839E64u);
}

TEST_CASE("The registry is the engine's 63 tags in table order", "[d3][program]") {
    const auto reg = fio::D3ShaderTagRegistry();
    REQUIRE(reg.size() == 63);
    CHECK(reg.front().id == 0xA0002u);
    CHECK(std::string(reg.front().name) == "TAG_VS_ENABLE_SKINNING");
    CHECK(reg.back().id == 0xA0040u);
}

TEST_CASE("D3 install: every shipped pass hashes to a shipped program", "[d3][program][install]") {
    FileContentProvider provider;
    if (const char* root = std::getenv("WDX_TEST_D3_INSTALL"); root && *root)
        provider.SetInstallPath(root);
    provider.SetGame(ProductId::D3);
    if (provider.GamePath(ProductId::D3).empty()) {
        WARN("No Diablo III install (set WDX_TEST_D3_INSTALL). SKIPPED, not passed.");
        return;
    }

    const auto files = provider.ListFiles("Base/Shaders", false);
    std::size_t shaders = 0, passes = 0, missing = 0;
    bool sawExample = false;
    for (const auto& path : files) {
        if (path.size() < 4 || path.compare(path.size() - 4, 4, ".shd") != 0)
            continue;
        const auto bytes = provider.ReadFile(path);
        REQUIRE(bytes);
        const auto sh = d3n::parseShaders(*bytes);
        REQUIRE(sh);
        ++shaders;
        for (u32 p = 0; p < sh->arRenderPasses.size(); ++p) {
            ++passes;
            const auto key = fio::D3ProgramKeyFor(*sh, p);
            for (const bool vs : {false, true}) {
                const auto file =
                    fio::D3CompiledShaderPath(sh->szName, vs ? key.vsHash : key.psHash, vs);
                if (!provider.ReadFile(file)) {
                    ++missing;
                    UNSCOPED_INFO("no program " << file);
                }
            }
            if (sh->szName == "actor2_opaque_bump_gloss_glow_skin" && p == 0) {
                sawExample = true;
                CHECK(key.psHash == 0xDBC01EB2u);
                CHECK(key.vsHash == 0x99C6CB13u);
            }
        }
    }
    std::printf("[d3-program] %zu shaders, %zu passes, %zu programs missing\n", shaders, passes,
                missing);
    CHECK(shaders == 1506);
    CHECK(passes == 1831);
    CHECK(missing == 0);
    CHECK(sawExample);
}
