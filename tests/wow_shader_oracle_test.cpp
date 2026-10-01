// ============================================================================
// 12.1's pixel programs as the oracle for ours (WOW_LIGHT_PLAN.md E0).
//
// The retail `.bls` files come from the install through CASC into a scratch
// folder and are never kept. wow_shader_oracle.py interprets them beside the
// build's own `.dxbc` on the same drawn situations and fails on any cell that
// disagrees with 12.1. Skips without an install, Python or fxc.
// ============================================================================

#include <catch2/catch_test_macros.hpp>

#include "io/file_content_provider.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

namespace io = whiteout::flakes::io;
namespace fs = std::filesystem;

namespace {

// A shader family's `.bls`: its stage and name under shaders/<stage>/dx_5_0, and
// its fileDataID, which the root resolves when the name does not.
struct Family {
    const char* stage;
    const char* name;
    whiteout::u32 fileId;
};

constexpr Family kCombinerFamilies[] = {
    {"pixel", "combiners_opaque", 2977063},
    {"pixel", "prepassmodel2", 2977205},
    {"pixel", "combiners_mod", 2977048},
    {"pixel", "combiners_uber_2_2", 5221412},
    {"pixel", "combiners_uber_2_2_no_mod_fog_alpha", 5221413},
    {"pixel", "combiners_uber_3_3", 5221414},
    {"pixel", "combiners_mod_dual_crossfade", 2977056},
    {"pixel", "combiners_mod_masked_dual_crossfade", 2977057},
    {"pixel", "combiners_mod_depth", 2977055},
    {"pixel", "combiners_mod_mod_depth", 3551579},
    {"pixel", "guild", 2977141},
    {"pixel", "guild_noborder", 2977143},
    {"pixel", "guild_opaque", 2977144},
    {"pixel", "illum", 2977145},
};

constexpr Family kVertexFamilies[] = {
    {"vertex", "diffuse_t1", 2977756},
    {"vertex", "diffuse_env", 2977750},
    {"vertex", "diffuse_t1_t2", 2977762},
    {"vertex", "diffuse_t1_env", 2977757},
    {"vertex", "diffuse_env_t1", 2977752},
    {"vertex", "diffuse_env_env", 2977751},
    {"vertex", "diffuse_t1_env_t1", 2977758},
    {"vertex", "diffuse_t1_t1", 2977760},
    {"vertex", "diffuse_edgefade_t1", 2977748},
    {"vertex", "diffuse_t2", 2977765},
    {"vertex", "diffuse_t1_env_t2", 2977759},
    {"vertex", "diffuse_edgefade_t1_t2", 2977749},
    {"vertex", "diffuse_edgefade_env", 2977747},
    {"vertex", "diffuse_t1_t2_t1", 2977763},
    {"vertex", "diffuse_t1_t2_t3", 2977764},
};

constexpr Family kProjectedFamilies[] = {
    {"pixel", "proj_opaque_single_texture", 2977229},
    {"pixel", "proj_add_single_texture", 2977228},
};
constexpr Family kShadowFamilies[] = {
    {"pixel", "shadowmapsl", 2977239},
    {"pixel", "shadowmask", 2977240},
};
// The ASSAO programs 12.1 reaches, its magic normals and the pass VS.
constexpr Family kAssaoFamilies[] = {
    {"pixel", "assao_apply", 2977025},
    {"pixel", "assao_generateimportancemap", 2977026},
    {"pixel", "assao_generateq0", 2977027},
    {"pixel", "assao_generateq1", 2977028},
    {"pixel", "assao_generateq3", 2977030},
    {"pixel", "assao_generateq3base", 2977031},
    {"pixel", "assao_nonsmartapply", 2977032},
    {"pixel", "assao_nonsmartblur", 2977033},
    {"pixel", "assao_nonsmarthalfapply", 2977034},
    {"pixel", "assao_postprocessimportancemapa", 2977035},
    {"pixel", "assao_postprocessimportancemapb", 2977036},
    {"pixel", "assao_preparedepthmip", 2977037},
    {"pixel", "assao_preparedepths", 2977038},
    {"pixel", "assao_preparedepthshalf", 2977041},
    {"pixel", "assao_smartblur", 2977042},
    {"pixel", "ssao_normals", 2977237},
    {"vertex", "assao", 2977709},
};

// The WMO batch programs: `uber` for every MOMT shader and its alpha-keyed
// prepass, `prepassmapobj` for an opaque batch's.
constexpr Family kWmoFamilies[] = {
    {"pixel", "uber", 2977272},
    {"pixel", "prepassmapobj", 2977204},
};
constexpr Family kWmoVertexFamilies[] = {
    {"vertex", "uber", 2977862},
};
constexpr Family kLiquidFamilies[] = {
    {"pixel", "water", 2977281},
    {"pixel", "magma", 2977160},
    {"pixel", "mediumwater", 2977186},
};
constexpr Family kLiquidVertexFamilies[] = {
    {"vertex", "water", 2977864},
    {"vertex", "magma", 2977793},
    {"vertex", "procwater", 2977836},
};
// The WMO detail doodads' one family, both stages.
constexpr Family kDetailFamilies[] = {
    {"pixel", "detaildoodad", 2977101},
};
constexpr Family kDetailVertexFamilies[] = {
    {"vertex", "detaildoodad", 2977745},
};

// The families into @p dir; false when the install lacks one.
template <std::size_t N>
bool FetchFamilies(io::FileContentProvider& provider, const Family (&families)[N],
                   const fs::path& dir) {
    for (const Family& family : families) {
        auto bytes = provider.ReadFile(std::string("shaders/") + family.stage + "/dx_5_0/" +
                                       family.name + ".bls");
        if (!bytes)
            bytes = provider.ReadFile(whiteout::flakes::ContentRef::FromFileId(family.fileId));
        if (!bytes)
            return false;
        std::ofstream out(dir / (std::string(family.name) + ".bls"), std::ios::binary);
        out.write(reinterpret_cast<const char*>(bytes->data()),
                  static_cast<std::streamsize>(bytes->size()));
    }
    return true;
}

std::string Quoted(const fs::path& p) {
    return "\"" + p.string() + "\"";
}

// The oracle's exit code for @p oracleCase over the families in @p bls.
int RunOracle(const std::string& oracleCase, const fs::path& bls) {
    const std::string cmd = Quoted(WDX_ORACLE_PYTHON) + " " +
                            Quoted(fs::path(WDX_ORACLE_SOURCE_DIR) / "wow_shader_oracle.py") +
                            " --case " + oracleCase + " --bls " + Quoted(bls) + " --ours " +
                            Quoted(WDX_ORACLE_SHADER_DIR) + " --fxc " + Quoted(WDX_ORACLE_FXC);
    // cmd.exe strips one pair of outer quotes from a line that starts with one.
    return std::system(("\"" + cmd + "\"").c_str());
}

bool ToolsPresent() {
    return fs::exists(WDX_ORACLE_PYTHON) && fs::exists(WDX_ORACLE_FXC);
}

// @p oracleCase over @p families fetched from the install; skips without the
// tools or an install.
template <std::size_t N>
void CheckOracle(const std::string& oracleCase, const Family (&families)[N]) {
    if (!ToolsPresent())
        SKIP("no Python or fxc");
    io::FileContentProvider provider;
    provider.SetGame(whiteout::flakes::ProductId::Wow);
    if (!provider.HasCasc())
        SKIP("no World of Warcraft install");
    const fs::path dir = fs::temp_directory_path() / ("wdx_wow_oracle_" + oracleCase);
    fs::create_directories(dir);
    REQUIRE(FetchFamilies(provider, families, dir));
    CHECK(RunOracle(oracleCase, dir) == 0);
    fs::remove_all(dir);
}

} // namespace

TEST_CASE("the M2 combiners compute what 12.1's do", "[wow][oracle][install]") {
    CheckOracle("combiners", kCombinerFamilies);
}

TEST_CASE("the M2 prepass normal keys alpha as 12.1's does", "[wow][oracle][install]") {
    CheckOracle("prepass", kCombinerFamilies);
}

TEST_CASE("an opaque M2 batch's prepass writes 12.1's normal", "[wow][oracle][install]") {
    CheckOracle("prepass_opaque", kCombinerFamilies);
}

TEST_CASE("the M2 vertex shaders edge-fade and map textures as 12.1's do",
          "[wow][oracle][install]") {
    CheckOracle("vertex", kVertexFamilies);
}

TEST_CASE("an M2 caster alpha-tests and dithers as 12.1's shadow map does",
          "[wow][oracle][install]") {
    CheckOracle("shadow", kShadowFamilies);
}

TEST_CASE("the WoW shadow mask filters the cascades as 12.1's does", "[wow][oracle][install]") {
    CheckOracle("shadowmask", kShadowFamilies);
}

TEST_CASE("the WoW ASSAO programs compute what 12.1's do", "[wow][oracle][install]") {
    CheckOracle("assao", kAssaoFamilies);
}

TEST_CASE("a projected M2 batch shades its receivers as 12.1's does", "[wow][oracle][install]") {
    CheckOracle("projected", kProjectedFamilies);
}

TEST_CASE("a WMO batch shades as 12.1's uber does", "[wow][wmo][oracle][install]") {
    CheckOracle("wmo", kWmoFamilies);
}

TEST_CASE("an alpha-keyed WMO batch's prepass keys and writes 12.1's normal",
          "[wow][wmo][oracle][install]") {
    CheckOracle("wmo_prepass", kWmoFamilies);
}

TEST_CASE("an opaque WMO batch's prepass writes 12.1's normal", "[wow][wmo][oracle][install]") {
    CheckOracle("wmo_prepass_opaque", kWmoFamilies);
}

TEST_CASE("a WMO batch's vertex stage generates UVs and colours as 12.1's uber does",
          "[wow][wmo][oracle][install]") {
    CheckOracle("wmo_vertex", kWmoVertexFamilies);
}

TEST_CASE("a WMO liquid shades as 12.1's water and magma programs do", "[wow][wmo][liquid][oracle][install]") {
    CheckOracle("liquid", kLiquidFamilies);
}

TEST_CASE("a WMO liquid's vertex stage places and maps as 12.1's does", "[wow][wmo][liquid][oracle][install]") {
    CheckOracle("liquid_vertex", kLiquidVertexFamilies);
}

TEST_CASE("WMO detail doodads shade as 12.1's detaildoodad does", "[wow][wmo][mddl][oracle][install]") {
    CheckOracle("detail", kDetailFamilies);
}

TEST_CASE("WMO detail doodads place, sway and fade as 12.1's detaildoodad does",
          "[wow][wmo][mddl][oracle][install]") {
    CheckOracle("detail_vertex", kDetailVertexFamilies);
}
