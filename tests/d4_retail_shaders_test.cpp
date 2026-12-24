// The retail-shader check (D4_EXACT_SHADERS_PLAN.md P17): one program against
// another on WARP, fed the same typed random inputs, compared per output
// channel in bits and ulps, and by the pixels each discards.
//
// A pixel program's interpolants come from a point per pixel, which no
// interpolation touches, and from 2x2 quads with planar gradients, for its
// derivatives; it is drawn behind a pass-through vertex program DXC compiles
// for its input signature. A vertex program is read back through stream
// output. The game's programs come from the install, by the slots in
// Wc3Shaders' d4_perms/; from P18 a slot's own program is checked against its
// game program. Until then the check is itself checked: a game program against
// itself is exact, and three breakages of a fixture are caught.
//
// Needs WARP and DXC (the Windows SDK's dxcompiler.dll); the game's programs
// need the install. Without them the case skips.

#define NOMINMAX
#include <catch2/catch_test_macros.hpp>

#include "io/d4/d4_asset_cache.h"
#include "io/file_content_provider.h"
#include "oracle_golden.h"
#include "renderer/profiles/diablo4/d4_game_programs.h"
#include "renderer/profiles/diablo4/d4_tree_wind.h"

#include <whiteout/common_types.h>
#include <whiteout/sno/d4/appearance.h>
#include <whiteout/sno/d4/game.h>
#include <whiteout/sno/d4/shader.h>

#include <d3d12.h>
#include <dxcapi.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <optional>
#include <regex>
#include <set>
#include <span>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

using namespace whiteout::flakes;
using Microsoft::WRL::ComPtr;
namespace d4p = whiteout::flakes::renderer::profiles::diablo4;
namespace sd4 = whiteout::sno::d4;

namespace {

constexpr u32 kSize = 64; // a target's side: 4,096 pixels an arm
constexpr u32 kCbs = 12, kSrvs = 64, kUavs = 4, kSamplers = 16;
constexpr u32 kTable = kCbs + kSrvs + kUavs;
constexpr u32 kCbBytes = 65536;
// A NaN no program writes: a pixel whose targets all keep it was discarded.
constexpr u32 kSentinel = 0xFFC0DEADu;
// D3D_NAME values the signatures use.
constexpr u32 kSvPosition = 1, kSvClip = 2, kSvCull = 3, kSvTarget = 64, kSvDepth = 65;

// ---- Declarations: ISG1, OSG1, PSV0 ----------------------------------------------

u32 Rd32(std::span<const u8> d, size_t o) {
    u32 v = 0;
    if (o + 4 <= d.size())
        std::memcpy(&v, &d[o], 4);
    return v;
}

std::span<const u8> Part(std::span<const u8> c, const char tag[4]) {
    const u32 parts = Rd32(c, 28);
    for (u32 i = 0; i < parts; ++i) {
        const u32 off = Rd32(c, 32 + 4 * i);
        if (off + 8 <= c.size() && std::memcmp(&c[off], tag, 4) == 0)
            return c.subspan(off + 8, std::min<size_t>(Rd32(c, off + 4), c.size() - off - 8));
    }
    return {};
}

struct SigElement {
    std::string name;
    u32 index = 0, reg = 0, mask = 0, sv = 0;
    u32 type = 3; ///< D3D_REGISTER_COMPONENT_TYPE: 1 uint, 2 sint, 3 float
    u32 used = 0; ///< components read (inputs) or never written (outputs)
    std::string Key() const { return name + std::to_string(index); }
};

struct Binding {
    u32 type = 0, lo = 0, hi = 0, kind = 0; ///< PSV0's resource type and kind
};

struct Decl {
    std::vector<SigElement> in, out;
    std::vector<Binding> bindings;
};

std::vector<SigElement> Signature(std::span<const u8> c, const char tag[4]) {
    std::vector<SigElement> out;
    const std::span<const u8> p = Part(c, tag);
    const u32 count = Rd32(p, 0), first = Rd32(p, 4);
    for (u32 e = 0; e < count && first + 32 * (e + 1) <= p.size(); ++e) {
        const size_t at = first + 32 * e;
        SigElement s;
        const u32 nameAt = Rd32(p, at + 4);
        s.name = nameAt < p.size() ? reinterpret_cast<const char*>(&p[nameAt]) : "?";
        s.index = Rd32(p, at + 8);
        s.sv = Rd32(p, at + 12);
        s.type = Rd32(p, at + 16);
        s.reg = Rd32(p, at + 20);
        s.mask = p[at + 24];
        s.used = p[at + 25];
        out.push_back(s);
    }
    return out;
}

Decl DeclOf(std::span<const u8> c) {
    Decl d;
    d.in = Signature(c, "ISG1");
    d.out = Signature(c, "OSG1");
    const std::span<const u8> p = Part(c, "PSV0");
    const u32 info = Rd32(p, 0);
    const u32 count = Rd32(p, 4 + info);
    const u32 size = count ? Rd32(p, 8 + info) : 0;
    for (u32 r = 0; r < count && size >= 16; ++r) {
        const size_t at = 12 + info + size_t(size) * r;
        if (at + size > p.size())
            break;
        d.bindings.push_back({Rd32(p, at), Rd32(p, at + 8), Rd32(p, at + 12), size >= 24 ? Rd32(p, at + 16) : 2});
    }
    return d;
}

// Where two programs' declarations differ: signature rows by semantic, and the
// bindings. Empty when they declare the same.
std::string DeclDiff(const Decl& a, const Decl& b) {
    std::string s;
    auto rows = [&](const std::vector<SigElement>& x, const std::vector<SigElement>& y, const char* what) {
        auto text = [](const SigElement& e) {
            char t[96];
            std::snprintf(t, sizeof t, "r%u mask %x used %x sv %u type %u", e.reg, e.mask, e.used, e.sv, e.type);
            return std::string(t);
        };
        std::map<std::string, std::string> mx, my;
        for (const SigElement& e : x)
            mx[e.Key()] = text(e);
        for (const SigElement& e : y)
            my[e.Key()] = text(e);
        for (const auto& [k, v] : mx)
            if (my[k] != v)
                s += std::string(what) + " " + k + ": " + v + " vs " + (my[k].empty() ? "absent" : my[k]) + "; ";
        for (const auto& [k, v] : my)
            if (!mx.count(k))
                s += std::string(what) + " " + k + ": absent vs " + v + "; ";
    };
    rows(a.in, b.in, "input");
    rows(a.out, b.out, "output");
    auto key = [](const Binding& r) { return std::to_string(r.type) + ":" + std::to_string(r.lo) + "-" + std::to_string(r.hi) + ":" + std::to_string(r.kind); };
    std::vector<std::string> ka, kb;
    for (const Binding& r : a.bindings)
        ka.push_back(key(r));
    for (const Binding& r : b.bindings)
        kb.push_back(key(r));
    std::sort(ka.begin(), ka.end());
    std::sort(kb.begin(), kb.end());
    if (ka != kb) {
        s += "bindings:";
        for (const std::string& k : ka)
            if (!std::binary_search(kb.begin(), kb.end(), k))
                s += " " + k + " only in the first";
        for (const std::string& k : kb)
            if (!std::binary_search(ka.begin(), ka.end(), k))
                s += " " + k + " only in the second";
    }
    return s;
}

std::string Fnv(std::span<const u8> d) {
    u64 h = 1469598103934665603ull;
    for (u8 b : d)
        h = (h ^ b) * 1099511628211ull;
    char s[17];
    std::snprintf(s, sizeof s, "%016llx", static_cast<unsigned long long>(h));
    return s;
}

// ---- DXC ------------------------------------------------------------------------

struct Dxc {
    ComPtr<IDxcCompiler3> compiler;

    static Dxc& Get() {
        static Dxc dxc = [] {
            Dxc d;
            std::string path = WDX_DXCOMPILER;
            if (const char* env = std::getenv("WDX_DXCOMPILER"))
                path = env;
            if (path.empty() || !std::filesystem::exists(path))
                return d;
            // dxil.dll beside it signs what it compiles.
            LoadLibraryA((std::filesystem::path(path).parent_path() / "dxil.dll").string().c_str());
            HMODULE dll = LoadLibraryA(path.c_str());
            auto create = dll ? reinterpret_cast<DxcCreateInstanceProc>(GetProcAddress(dll, "DxcCreateInstance"))
                              : nullptr;
            if (create)
                create(CLSID_DxcCompiler, IID_PPV_ARGS(&d.compiler));
            return d;
        }();
        return dxc;
    }

    std::vector<u8> Compile(const std::string& source, const wchar_t* profile, std::vector<const wchar_t*> extra,
                            std::string* errors, const wchar_t* entry = L"main") const {
        std::vector<const wchar_t*> args = {L"-T", profile, L"-E", entry, L"-Qstrip_debug", L"-Qstrip_reflect"};
        args.insert(args.end(), extra.begin(), extra.end());
        DxcBuffer src{source.data(), source.size(), DXC_CP_UTF8};
        ComPtr<IDxcResult> result;
        if (FAILED(compiler->Compile(&src, args.data(), UINT32(args.size()), nullptr, IID_PPV_ARGS(&result))))
            return {};
        HRESULT status = E_FAIL;
        result->GetStatus(&status);
        ComPtr<IDxcBlobUtf8> log;
        result->GetOutput(DXC_OUT_ERRORS, IID_PPV_ARGS(&log), nullptr);
        if (FAILED(status)) {
            if (errors && log)
                *errors = log->GetStringPointer();
            return {};
        }
        ComPtr<IDxcBlob> object;
        result->GetOutput(DXC_OUT_OBJECT, IID_PPV_ARGS(&object), nullptr);
        if (!object)
            return {};
        const auto* b = static_cast<const u8*>(object->GetBufferPointer());
        return {b, b + object->GetBufferSize()};
    }
};

// ---- Inputs ---------------------------------------------------------------------

// Values mix an edge set, a 1/16 grid and uniform draws, so a compare meets
// equality often enough to tell `<` from `<=`.
struct Rng {
    u64 s;
    explicit Rng(u64 seed) : s(seed * 0x9E3779B97F4A7C15ull + 0x632BE59BD9B4E019ull) {}
    u64 Next() {
        u64 z = (s += 0x9E3779B97F4A7C15ull);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return z ^ (z >> 31);
    }
    f32 Uniform() { return f32(Next() >> 40) / f32(1 << 24); }
    u32 Int(u32 n) { return u32(Next() % n); }
    f32 Value() {
        static constexpr f32 kEdges[] = {0.f, 1.f, -1.f, 0.5f, -0.5f, 2.f, 0.25f};
        const u32 pick = Int(100);
        if (pick < 25)
            return kEdges[Int(7)];
        if (pick < 60)
            return f32(i32(Int(65)) - 32) / 16.f;
        return Uniform() * 4.f - 2.f;
    }
    f32 Unit() {
        static constexpr f32 kEdges[] = {0.f, 1.f, 0.5f};
        const u32 pick = Int(100);
        if (pick < 25)
            return kEdges[Int(3)];
        if (pick < 60)
            return f32(Int(17)) / 16.f;
        return Uniform();
    }
};

u64 Mix(u64 a, std::string_view b) {
    for (char ch : b)
        a = (a ^ u8(ch)) * 1099511628211ull;
    return a;
}

// ---- The frame's constants by role -------------------------------------------------
//
// Random rows leave the frame's lights no lit pixel, so the rows their lit
// paths turn on take values with their roles, as route B packs them
// (d4_game_lights.cpp): a perspective view, which the depth texture's 0..1
// spans from the near plane to the far; a light in front of the camera that
// reaches most pixels; colours, scales and exponents positive. Every other row
// stays random.

void Put(f32* banks, u32 bank, u32 row, f32 x, f32 y, f32 z, f32 w) {
    f32* p = banks + size_t(bank) * (kCbBytes / 4) + size_t(row) * 4;
    p[0] = x, p[1] = y, p[2] = z, p[3] = w;
}

/// The rows of CBStatic a pixel finds itself in the view by: the viewport is the whole target, and
/// the depth texture's 0..1 spans a perspective view, whose near plane it returns.
f32 ViewRoles(f32* banks, Rng& r) {
    const auto in = [&](f32 lo, f32 hi) { return lo + (hi - lo) * r.Uniform(); };
    const f32 n = in(0.05f, 0.5f), f = in(20.f, 200.f);
    const f32 p22 = f / (n - f), p32 = n * f / (n - f);
    Put(banks, 0, 46, 1.f, 0.f, 1.f, 0.f);
    Put(banks, 0, 47, 1.f / f32(kSize), 1.f / f32(kSize), f32(kSize), f32(kSize));
    const f32 tanX = in(0.4f, 1.2f), tanY = in(0.4f, 1.2f);
    Put(banks, 0, 49, -p32, -p22, tanX, tanY);
    const f32 shiftX = in(-0.1f, 0.1f), shiftY = in(-0.1f, 0.1f);
    Put(banks, 0, 50, -1.f, 0.f, shiftX, shiftY);
    return n;
}

void FrameRoles(const std::string& shader, f32* banks, u64 seed) {
    Rng r(Mix(seed, "roles"));
    const auto in = [&](f32 lo, f32 hi) { return lo + (hi - lo) * r.Uniform(); };
    if (shader == "PostFX Build CLUT BT709") {
        // Around route B's SDR defaults (d4_game_display.cpp): a negative
        // brightness clamps every texel to black.
        Put(banks, 1, 0, in(0.f, 0.01f), in(100.f, 1000.f), in(100.f, 400.f), in(0.5f, 2.f));
        Put(banks, 1, 1, in(0.2f, 0.8f), in(0.f, 1.f), in(0.5f, 2.f), in(0.f, 1.f));
        Put(banks, 4, 0, r.Value(), r.Value(), in(0.f, 1.f), r.Value());
        for (u32 k = 0; k < 4; ++k)
            Put(banks, 4, 18 + k, (k == 0) + in(-0.2f, 0.2f), (k == 1) + in(-0.2f, 0.2f), (k == 2) + in(-0.2f, 0.2f),
                (k == 3) + in(-0.2f, 0.2f));
        return;
    }
    if (shader == "particle_water_sim") {
        // A ripple ends at its field's sides (CBStatic 47: one over the target's size), and its
        // height is a product of factors: random rows leave it 0 everywhere. Each map is read
        // around the quad's centre on some seeds and not on others.
        Put(banks, 0, 47, 1.f / f32(kSize), 1.f / f32(kSize), r.Value(), r.Value());
        Put(banks, 1, 10, r.Value(), r.Value(), in(-1.f, 1.f), in(0.5f, 2.f));
        Put(banks, 1, 12, f32(seed & 1), f32(seed >> 1 & 1), r.Value(), r.Value());
        Put(banks, 1, 71, r.Value(), r.Value(), r.Value(), in(0.f, 0.05f));
        return;
    }
    // Every program but the frame's lights: the forward light list's counts,
    // which some lit loops start at and others end at: a random start below
    // zero runs one a billion times. At most 2, within every list's cap, so a
    // range is now empty, now not.
    if (!shader.starts_with("gbuffer_light_")) {
        f32* lights = banks + size_t(7) * (kCbBytes / 4);
        const auto count = [&](u32 row, u32 c, u32 most) { lights[4 * row + c] = std::bit_cast<f32>(r.Int(most + 1)); };
        count(738, 0, 1); // the sun, on or off
        constexpr std::pair<u32, u32> kCounts[] = {{738, 1}, {738, 2}, {738, 3}, {739, 1}, {739, 2}, {739, 3},
                                                   {740, 1}, {740, 2}, {741, 0}, {741, 1}, {741, 2}, {741, 3},
                                                   {742, 0}};
        for (const auto& [row, c] : kCounts)
            count(row, c, 2);
        // Under a random viewport no pixel meets the depth behind it: a soft particle's fade is all
        // or nothing. Every second seed has the real one.
        if (seed % 2 == 0)
            ViewRoles(banks, r);
        return;
    }
    const auto half = [](f32 v) { return u32(whiteout::f16::from_float(v).raw); };
    const auto unit = [&](f32 zMax) {
        f32 v[3] = {in(-1.f, 1.f), in(-1.f, 1.f), in(-1.f, zMax)};
        const f32 l = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]) + 1e-6f;
        return std::array<f32, 3>{v[0] / l, v[1] / l, v[2] / l};
    };
    constexpr u32 kStatic = 0, kCommon = 1, kOther = 4, kLights = 7;

    // CBStatic: the scales, and rows 49 and 50, which rebuild a view position
    // from device depth (route B's FillLightStatic, one metre a unit).
    for (u32 row : {2u, 3u, 6u, 7u, 8u, 9u})
        Put(banks, kStatic, row, in(0.f, 2.f), in(0.f, 2.f), in(0.f, 2.f), in(0.f, 2.f));
    const f32 n = in(0.05f, 0.5f), f = in(20.f, 200.f), tanX = in(0.4f, 1.2f), tanY = in(0.4f, 1.2f);
    const f32 p22 = f / (n - f), p32 = n * f / (n - f);
    Put(banks, kStatic, 49, -p32, -p22, tanX, tanY);
    Put(banks, kStatic, 50, -1.f, 0.f, in(-0.1f, 0.1f), in(-0.1f, 0.1f));

    // Most pixels sit within a few near planes of the camera (depth is
    // hyperbolic): the light sits among them, its reach wider.
    const f32 z = -in(n, 4.f * n), reach = in(1.f, 10.f) * 4.f * n;
    const f32 at[3] = {in(-1.f, 1.f) * tanX * -z, in(-1.f, 1.f) * tanY * -z, z};
    const auto color = [&](u32 bank, u32 row) { Put(banks, bank, row, in(0.f, 4.f), in(0.f, 4.f), in(0.f, 4.f), 1.f); };
    if (shader == "gbuffer_light_point") {
        Put(banks, kLights, 199, at[0], at[1], at[2], 1.f / reach);
        color(kLights, 200);
        Put(banks, kLights, 201, in(0.f, 1.f), r.Value(), in(0.f, 0.5f) * reach, in(0.f, 0.5f) * reach);
        Put(banks, kLights, 202, r.Value(), r.Value(), std::bit_cast<f32>(half(in(0.5f, 4.f)) << 16 | half(in(0.f, 2.f))),
            r.Value());
    } else if (shader == "gbuffer_light_spot") {
        const auto axis = unit(0.f);
        const f32 outer = in(0.2f, 0.9f);
        Put(banks, kLights, 383, at[0], at[1], at[2], r.Value());
        Put(banks, kLights, 384, axis[0], axis[1], axis[2], in(0.f, 1.f));
        Put(banks, kLights, 385, 1.f / reach, std::bit_cast<f32>(0xFFFFFFFFu), outer, in(outer, 1.f));
        Put(banks, kLights, 386, in(0.f, 0.5f) * reach, in(0.f, 0.5f) * reach, r.Value(), r.Value());
        Put(banks, kLights, 387, r.Value(), r.Value(), r.Value(), std::bit_cast<f32>(half(in(0.5f, 4.f))));
        color(kLights, 388);
    } else if (shader == "gbuffer_light_capsule") {
        const auto axis = unit(1.f);
        Put(banks, kLights, 698, at[0], at[1], at[2], 1.f / reach);
        Put(banks, kLights, 699, axis[0], axis[1], axis[2], in(0.f, 0.5f) * reach);
        color(kLights, 700);
        Put(banks, kLights, 701, in(0.f, 1.f), r.Value(), r.Value(), r.Value());
    } else if (shader == "gbuffer_light_monster_cyl") {
        // Directional, its cylinder about the light's place, wider than the pixels.
        const auto dir = unit(1.f);
        Put(banks, kLights, 743, at[0], at[1], at[2], 0.f);
        Put(banks, kLights, 744, dir[0], dir[1], dir[2], 0.f);
        color(kLights, 745);
        Put(banks, kLights, 746, reach, 2.f * reach, reach, 2.f * reach);
    } else if (shader == "gbuffer_light_dir_shadow_cascade") {
        // The sun, and one cascade: view space onto the map's uv and depth.
        const auto dir = unit(1.f);
        Put(banks, kLights, 0, dir[0], dir[1], dir[2], 0.f);
        color(kLights, 2);
        Put(banks, kCommon, 0, -1e9f, 1.f, r.Value(), r.Value());
        Put(banks, kCommon, 1, 16.f, 16.f, 1.f / 16.f, 1.f / 16.f);
        const f32 k = 0.5f / reach;
        Put(banks, kOther, 6, k, 0.f, 0.f, 0.5f);
        Put(banks, kOther, 7, 0.f, -k, 0.f, 0.5f);
        Put(banks, kOther, 8, 0.f, 0.f, -k, 0.5f);
        Put(banks, kOther, 9, 0.f, 0.f, 0.f, 1.f);
    }
}

// A box decal (CBDecalInstance, b11) finds its pixel's place through the scene's depth and
// fades out at its box's ends: random rows leave it next to no pixel. The view and the box
// take values with their roles, the box about most of the pixels; so do its colours and the
// pass's alpha reference, which a random row would put past any alpha.
void DecalRoles(f32* banks, u64 seed) {
    Rng r(Mix(seed, "decal"));
    const auto in = [&](f32 lo, f32 hi) { return lo + (hi - lo) * r.Uniform(); };
    const auto put = [&](u32 bank, u32 row, const std::array<f32, 4>& v) { Put(banks, bank, row, v[0], v[1], v[2], v[3]); };
    constexpr u32 kStatic = 0, kCommon = 1, kDecal = 11;
    const f32 n = ViewRoles(banks, r);
    const auto turned = [&](u32 row, u32 column) { return (row == column ? 1.f : 0.f) + in(-0.1f, 0.1f); };
    for (u32 row = 0; row < 3; ++row)
        put(kStatic, 42 + row, {turned(row, 0), turned(row, 1), turned(row, 2), 0.f});
    put(kStatic, 45, {0.f, 0.f, 0.f, 1.f});
    // Most pixels sit one to four near planes away (depth is hyperbolic).
    const f32 inv = 1.f / (in(2.f, 4.f) * n);
    for (u32 row = 0; row < 3; ++row)
        put(kDecal, row, {turned(row, 0) * inv, turned(row, 1) * inv, turned(row, 2) * inv, 0.f});
    put(kDecal, 3, {in(-0.1f, 0.1f), in(-0.1f, 0.1f), 2.f * n * inv, 1.f});
    put(kDecal, 4, {in(0.f, 1.f), in(0.f, 1.f), in(0.f, 1.f), in(0.5f, 1.f)});
    put(kDecal, 5, {in(0.f, 1.f), in(0.f, 1.f), in(0.f, 1.f), in(0.5f, 1.f)});
    // A particle's values and its maps' transforms: a swipe driven at random is all or nothing,
    // and a map read from its last mip one value.
    put(kDecal, 6, {in(0.f, 4.f), in(0.4f, 0.8f), in(0.f, 1.f), r.Value()});
    for (u32 row = 7; row < 19; ++row)
        put(kDecal, row, {in(-1.5f, 1.5f), in(-1.5f, 1.5f), in(-1.5f, 1.5f), in(-1.5f, 1.5f)});
    put(kCommon, 71, {r.Value(), r.Value(), r.Value(), in(0.f, 0.1f)});
}

// Random rows leave SpeedTree's vertex programs mostly NaN, so their CBWind8
// (b9) or CBWind9 (b10) take a real tree's wind as the port steps it: a run of
// frames whose length, strength and direction the seed picks.
constexpr const char* kTree8 = "Frac_Foliage_Tree_Beech_Large_01";
constexpr const char* kTree9 = "Naha_Foliage_Tree_Banana_Large_A";
std::optional<d4p::D4TreeWind> gTreeWind8, gTreeWind9;

std::optional<sd4::Appearance> TreeAppearance(const sd4::Game& game, const char* name) {
    const whiteout::sno::TocEntry* e = game.toc().findByName(whiteout::sno::SnoGroup::Appearance, name);
    return e ? game.appearance(e->snoId) : std::nullopt;
}

void LoadTreeWinds(const sd4::Game& game) {
    for (const char* name : {kTree8, kTree9}) {
        const auto app = TreeAppearance(game, name);
        if (!app)
            continue;
        const d4p::D4TreeWind wind(app->speedTreeWind);
        if (wind.Valid())
            (wind.Version() == 8 ? gTreeWind8 : gTreeWind9) = wind;
    }
}

void TreeWindRoles(const std::string& shader, f32* banks, u64 seed) {
    const bool v8 = shader.starts_with("speed_tree_8"), v9 = shader.starts_with("speed_tree_9");
    const std::optional<d4p::D4TreeWind>& tree = v8 ? gTreeWind8 : gTreeWind9;
    if ((!v8 && !v9) || !tree)
        return;
    Rng r(Mix(seed, "wind"));
    d4p::D4TreeWind wind = *tree;
    d4p::D4WindRandom random{u32(r.Next()), 0};
    const f32 strength = r.Uniform(), angle = r.Uniform() * 6.2831853f;
    const u32 frames = 2 + r.Int(120);
    for (u32 f = 0; f < frames; ++f) {
        wind.Input({.strength = strength, .direction = {std::cos(angle), std::sin(angle), 0.f}, .reset = f == 0});
        wind.Advance(f32(f) / 30.f, f, random);
    }
    const auto rows = wind.Constants();
    const u32 bank = v8 ? 9 : 10, count = v8 ? 27 : 25;
    for (u32 k = 0; k < count; ++k)
        Put(banks, bank, k, rows[k].x, rows[k].y, rows[k].z, rows[k].w);
}

// A slot its random rows barely reach (a clip that keeps nothing, a pow of a
// negative) takes, on two more seeds, the material rows of a material that sets
// none, as BuildD4GameMaterialRows writes them: the pass's defaults, scalars from
// CBCommon's float 40 and vectors from its row 36, and its alpha reference (71.w).
// Every other row stays random.
void PassDefaults(const sd4::ShaderPass& pass, f32* banks) {
    f32* common = banks + size_t(1) * (kCbBytes / 4);
    for (size_t i = 0; i < pass.scalars.size() && 40 + i < 36 * 4; ++i)
        common[40 + i] = pass.scalars[i].defaultValue.x;
    for (size_t j = 0; j < pass.vectors.size() && 36 + j < 70; ++j) {
        const auto& v = pass.vectors[j].defaultValue;
        Put(banks, 1, u32(36 + j), v.x, v.y, v.z, v.w);
    }
    common[70 * 4 + 3] = 1.f;
    common[71 * 4 + 3] = pass.state.alphaTest ? f32(pass.state.alphaRef) / 255.f : 0.f;
}

// A decal's alpha is a product of a dozen factors, cut by thresholds: random rows and the
// switches' leave it 0 nearly everywhere. These take each scalar about its default, the
// alpha's own where they keep it, and one arm of each switch a seed.
sd4::ShaderPass DecalKept(sd4::ShaderPass pass, u64 seed) {
    Rng r(Mix(seed, "kept"));
    const auto in = [&](f32 lo, f32 hi) { return lo + (hi - lo) * r.Uniform(); };
    u32 arm = u32(seed);
    for (auto& s : pass.scalars) {
        const std::string& n = s.name;
        f32& v = s.defaultValue.x;
        if (n == "Alpha Test Threshold")
            v = in(0.f, 0.1f);
        else if (n == "Alpha Swipe Falloff Min")
            v = in(0.f, 0.3f);
        else if (n == "Alpha Swipe Falloff Max")
            v = in(0.5f, 1.f);
        else if (n == "Low EV Alpha" || n == "High EV Alpha" || n == "Remote Player Alpha Fade Value")
            v = in(0.6f, 1.f);
        else if (n == "Alpha Brightness Global" || n == "Alpha Shape-Noise Multiplier")
            v = in(1.f, 3.f);
        else if (n == "Detail Surface Over Shape") // the goop: its shine's share, and its size
            v = in(0.f, 0.3f);
        else if (n == "Shape Size Threshold")
            v = in(0.6f, 1.2f);
        else if (n == "Noise Uber Blend Mode")
            v = f32(seed % 4);
        else if (n.starts_with("Enable ") || n.starts_with("Only ") || n.starts_with("Mask Emissive"))
            v = f32((arm = arm * 5 + 3) >> 2 & 1);
        else
            v = v == 0.f ? in(0.f, 1.f) : v * in(0.5f, 1.5f);
    }
    return pass;
}

// One lane of an attribute, by its semantic: the same for every program that
// declares it, whatever register it sits in.
u32 AttributeWord(Rng& r, const std::string& name, u32 type) {
    if (type == 1 || type == 2)
        return name == "BLENDINDICES" ? r.Int(64) : r.Int(256);
    const f32 v = name == "COLOR" || name == "BLENDWEIGHT" ? r.Unit() : r.Value();
    return std::bit_cast<u32>(v);
}

// ---- WARP -------------------------------------------------------------------------

struct Warp {
    ComPtr<ID3D12Device> dev;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12CommandAllocator> alloc;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12Fence> fence;
    u64 fenceValue = 0;
    HANDLE event = nullptr;
    ComPtr<ID3D12RootSignature> root;
    ComPtr<ID3D12DescriptorHeap> heap, samplers, rtv, dsv;
    u32 stride = 0, rtvStride = 0, samplerStride = 0;
    ComPtr<ID3D12InfoQueue> info;
    bool hung = false;

    bool Create(bool debug) {
        if (debug) {
            ComPtr<ID3D12Debug> d;
            if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&d))))
                d->EnableDebugLayer();
        }
        ComPtr<IDXGIFactory4> factory;
        ComPtr<IDXGIAdapter> warp;
        if (FAILED(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory))) || FAILED(factory->EnumWarpAdapter(IID_PPV_ARGS(&warp))) ||
            FAILED(D3D12CreateDevice(warp.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&dev))))
            return false;
        dev.As(&info);
        D3D12_COMMAND_QUEUE_DESC qd{};
        qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
        dev->CreateCommandQueue(&qd, IID_PPV_ARGS(&queue));
        dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&alloc));
        dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc.Get(), nullptr, IID_PPV_ARGS(&list));
        dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence));
        event = CreateEventW(nullptr, FALSE, FALSE, nullptr);

        // b0..b11, t0..t63 and u0..u3 in one table, s0..s15 in another, for every stage.
        D3D12_DESCRIPTOR_RANGE ranges[3]{};
        ranges[0] = {D3D12_DESCRIPTOR_RANGE_TYPE_CBV, kCbs, 0, 0, 0};
        ranges[1] = {D3D12_DESCRIPTOR_RANGE_TYPE_SRV, kSrvs, 0, 0, kCbs};
        ranges[2] = {D3D12_DESCRIPTOR_RANGE_TYPE_UAV, kUavs, 0, 0, kCbs + kSrvs};
        D3D12_DESCRIPTOR_RANGE samplerRange{D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER, kSamplers, 0, 0, 0};
        D3D12_ROOT_PARAMETER params[2]{};
        params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[0].DescriptorTable = {3, ranges};
        params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[1].DescriptorTable = {1, &samplerRange};
        D3D12_ROOT_SIGNATURE_DESC rd{2, params, 0, nullptr,
                                     D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT |
                                         D3D12_ROOT_SIGNATURE_FLAG_ALLOW_STREAM_OUTPUT};
        ComPtr<ID3DBlob> blob, err;
        if (FAILED(D3D12SerializeRootSignature(&rd, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &err)) ||
            FAILED(dev->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&root))))
            return false;

        D3D12_DESCRIPTOR_HEAP_DESC hd{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, kTable,
                                      D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0};
        dev->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&heap));
        hd = {D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER, kSamplers, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0};
        dev->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&samplers));
        hd = {D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 8, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
        dev->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&rtv));
        hd = {D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 1, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
        dev->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&dsv));
        stride = dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        rtvStride = dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        samplerStride = dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
        return true;
    }

    // Runs what was recorded and waits; a run past a minute marks the device hung.
    bool Submit() {
        list->Close();
        ID3D12CommandList* l = list.Get();
        queue->ExecuteCommandLists(1, &l);
        queue->Signal(fence.Get(), ++fenceValue);
        fence->SetEventOnCompletion(fenceValue, event);
        if (WaitForSingleObject(event, 60000) != WAIT_OBJECT_0) {
            hung = true;
            return false;
        }
        alloc->Reset();
        list->Reset(alloc.Get(), nullptr);
        return true;
    }

    // The debug layer's messages since the last call (none without the layer).
    std::string Messages() {
        std::string out;
        if (!info)
            return out;
        for (u64 i = 0; i < info->GetNumStoredMessages(); ++i) {
            SIZE_T len = 0;
            info->GetMessage(i, nullptr, &len);
            std::vector<u8> buf(len);
            auto* msg = reinterpret_cast<D3D12_MESSAGE*>(buf.data());
            if (SUCCEEDED(info->GetMessage(i, msg, &len)) && msg->Severity <= D3D12_MESSAGE_SEVERITY_ERROR)
                out += std::string(out.empty() ? "" : "; ") + msg->pDescription;
        }
        info->ClearStoredMessages();
        return out;
    }

    ComPtr<ID3D12Resource> Buffer(u64 size, D3D12_HEAP_TYPE type, D3D12_RESOURCE_STATES state,
                                  D3D12_RESOURCE_FLAGS flags = D3D12_RESOURCE_FLAG_NONE) {
        D3D12_HEAP_PROPERTIES hp{type};
        D3D12_RESOURCE_DESC bd{};
        bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        bd.Width = size;
        bd.Height = bd.DepthOrArraySize = bd.MipLevels = 1;
        bd.SampleDesc.Count = 1;
        bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        bd.Flags = flags;
        ComPtr<ID3D12Resource> r;
        dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &bd, state, nullptr, IID_PPV_ARGS(&r));
        return r;
    }

    D3D12_CPU_DESCRIPTOR_HANDLE Slot(u32 i) const {
        D3D12_CPU_DESCRIPTOR_HANDLE h = heap->GetCPUDescriptorHandleForHeapStart();
        h.ptr += size_t(i) * stride;
        return h;
    }

    // A buffer's bytes after the GPU is done.
    std::vector<u8> Read(ID3D12Resource* readback, size_t size) {
        std::vector<u8> out(size);
        void* p = nullptr;
        readback->Map(0, nullptr, &p);
        std::memcpy(out.data(), p, size);
        readback->Unmap(0, nullptr);
        return out;
    }
};

void Transition(ID3D12GraphicsCommandList* list, ID3D12Resource* r, D3D12_RESOURCE_STATES from,
                D3D12_RESOURCE_STATES to) {
    D3D12_RESOURCE_BARRIER b{};
    b.Transition = {r, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, from, to};
    list->ResourceBarrier(1, &b);
}

// What both programs of a check read: the constant banks, a texture per
// declared t-register and the samplers, all from one seed.
struct Inputs {
    u64 seed = 0;
    std::vector<ComPtr<ID3D12Resource>> keep;
    /// Rows a check sets itself, after every role and default.
    std::function<void(f32* banks)> fixRows;
    /// A t-register's texture of one value throughout.
    std::map<u32, f32> solid;
    /// Interpolants every pixel reads the same, by semantic key (TEXCOORD5).
    std::map<std::string, std::array<f32, 4>> fixedAttributes;
    /// Interpolants one program declares nointerpolation: one value a primitive.
    std::set<std::string> flatAttributes;
    /// Interpolants drawn in [0, 1] as a colour is: a vertex alpha.
    std::set<std::string> unitAttributes;

    // @p decls: every program the inputs feed; @p samplerIds: the engine samplers by s-register;
    // @p shader: the game shader, whose frame rows take their roles; @p defaults: a pass
    // whose default material rows replace the random ones (PassDefaults).
    bool Make(Warp& w, u64 s, const std::vector<const Decl*>& decls, const std::vector<i32>& samplerIds,
              const std::string& shader, const sd4::ShaderPass* defaults = nullptr) {
        seed = s;
        keep.clear();
        Rng r(Mix(seed, "banks"));
        auto banks = w.Buffer(u64(kCbs) * kCbBytes, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
        f32* f = nullptr;
        banks->Map(0, nullptr, reinterpret_cast<void**>(&f));
        for (u32 i = 0; i < kCbs * kCbBytes / 4; ++i)
            f[i] = r.Value();
        FrameRoles(shader, f, seed);
        TreeWindRoles(shader, f, seed);
        const bool decal = std::any_of(decls.begin(), decls.end(), [](const Decl* d) {
            return std::any_of(d->bindings.begin(), d->bindings.end(),
                               [](const Binding& b) { return b.type == 2 && b.lo == 11; });
        });
        if (decal)
            DecalRoles(f, seed);
        if (defaults)
            PassDefaults(*defaults, f);
        if (fixRows)
            fixRows(f);
        banks->Unmap(0, nullptr);
        for (u32 b = 0; b < kCbs; ++b) {
            D3D12_CONSTANT_BUFFER_VIEW_DESC cd{banks->GetGPUVirtualAddress() + u64(b) * kCbBytes, kCbBytes};
            w.dev->CreateConstantBufferView(&cd, w.Slot(b));
        }
        keep.push_back(banks);

        std::map<u32, u32> kinds; // t-register -> PSV0 kind
        for (const Decl* d : decls)
            for (const Binding& b : d->bindings)
                if (b.type == 3)
                    for (u32 t = b.lo; t <= b.hi && t < kSrvs; ++t)
                        kinds[t] = b.kind;
        for (u32 t = 0; t < kSrvs; ++t) {
            D3D12_SHADER_RESOURCE_VIEW_DESC sd{};
            sd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            sd.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
            sd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            sd.Texture2D.MipLevels = 1;
            const auto it = kinds.find(t);
            ComPtr<ID3D12Resource> tex = it == kinds.end() ? nullptr : Texture(w, t, it->second, sd);
            if (it != kinds.end() && !tex)
                return false;
            w.dev->CreateShaderResourceView(tex.Get(), &sd, w.Slot(kCbs + t));
            if (tex)
                keep.push_back(tex);
        }
        for (u32 u = 0; u < kUavs; ++u) {
            D3D12_UNORDERED_ACCESS_VIEW_DESC ud{DXGI_FORMAT_R32_FLOAT, D3D12_UAV_DIMENSION_TEXTURE2D};
            w.dev->CreateUnorderedAccessView(nullptr, nullptr, &ud, w.Slot(kCbs + kSrvs + u));
        }
        for (u32 i = 0; i < kSamplers; ++i) {
            const d4p::D4EngineSampler e = d4p::D4EngineSamplerOf(i < samplerIds.size() ? samplerIds[i] : 7);
            D3D12_SAMPLER_DESC sd{};
            sd.Filter = e.comparison  ? D3D12_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT
                        : e.point     ? D3D12_FILTER_MIN_MAG_MIP_POINT
                        : e.mipPoint  ? D3D12_FILTER_MIN_MAG_LINEAR_MIP_POINT
                        : e.anisotropic ? D3D12_FILTER_ANISOTROPIC
                                        : D3D12_FILTER_MIN_MAG_MIP_LINEAR;
            sd.AddressU = e.clampU ? D3D12_TEXTURE_ADDRESS_MODE_CLAMP : D3D12_TEXTURE_ADDRESS_MODE_WRAP;
            sd.AddressV = sd.AddressW = e.clampV ? D3D12_TEXTURE_ADDRESS_MODE_CLAMP : D3D12_TEXTURE_ADDRESS_MODE_WRAP;
            sd.MaxAnisotropy = 16;
            sd.ComparisonFunc = e.comparison ? D3D12_COMPARISON_FUNC_LESS_EQUAL : D3D12_COMPARISON_FUNC_NEVER;
            sd.MaxLOD = D3D12_FLOAT32_MAX;
            D3D12_CPU_DESCRIPTOR_HANDLE h = w.samplers->GetCPUDescriptorHandleForHeapStart();
            h.ptr += size_t(i) * w.samplerStride;
            w.dev->CreateSampler(&sd, h);
        }
        return true;
    }

    // A random texture in the declared kind: 2D 16x16, a 2D array of 4, a cube
    // of 8x8 faces or a volume of 8^3, each with its mips; or a typed buffer.
    ComPtr<ID3D12Resource> Texture(Warp& w, u32 reg, u32 kind, D3D12_SHADER_RESOURCE_VIEW_DESC& sd) {
        Rng r(Mix(seed, "t" + std::to_string(reg)));
        if (kind == 10) {
            constexpr u32 kElements = 1024;
            auto buf = w.Buffer(kElements * 16ull, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
            f32* f = nullptr;
            buf->Map(0, nullptr, reinterpret_cast<void**>(&f));
            for (u32 i = 0; i < kElements * 4; ++i)
                f[i] = r.Unit();
            buf->Unmap(0, nullptr);
            sd.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
            sd.Buffer = {0, kElements, 0, D3D12_BUFFER_SRV_FLAG_NONE};
            return buf;
        }
        D3D12_RESOURCE_DESC td{};
        td.Dimension = kind == 4 ? D3D12_RESOURCE_DIMENSION_TEXTURE3D : D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        td.Width = td.Height = kind == 2 || kind == 7 ? 16 : 8;
        td.DepthOrArraySize = kind == 4 ? 8 : kind == 5 ? 6 : kind == 7 ? 4 : 1;
        td.MipLevels = kind == 2 || kind == 7 ? 5 : 4;
        td.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
        td.SampleDesc.Count = 1;
        switch (kind) {
        case 4:
            sd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE3D;
            sd.Texture3D = {0, UINT(-1), 0.f};
            break;
        case 5:
            sd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURECUBE;
            sd.TextureCube = {0, UINT(-1), 0.f};
            break;
        case 7:
            sd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
            sd.Texture2DArray = {0, UINT(-1), 0, 4, 0, 0.f};
            break;
        case 2: sd.Texture2D.MipLevels = UINT(-1); break;
        default: return nullptr; // nothing in scope declares another kind
        }
        D3D12_HEAP_PROPERTIES def{D3D12_HEAP_TYPE_DEFAULT};
        ComPtr<ID3D12Resource> tex;
        if (FAILED(w.dev->CreateCommittedResource(&def, D3D12_HEAP_FLAG_NONE, &td, D3D12_RESOURCE_STATE_COPY_DEST,
                                                  nullptr, IID_PPV_ARGS(&tex))))
            return nullptr;
        const u32 subs = td.MipLevels * (kind == 4 ? 1u : td.DepthOrArraySize);
        std::vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT> fp(subs);
        std::vector<UINT> rows(subs);
        std::vector<UINT64> rowBytes(subs);
        UINT64 total = 0;
        w.dev->GetCopyableFootprints(&td, 0, subs, 0, fp.data(), rows.data(), rowBytes.data(), &total);
        auto staging = w.Buffer(total, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
        u8* dst = nullptr;
        staging->Map(0, nullptr, reinterpret_cast<void**>(&dst));
        const auto one = solid.find(reg);
        for (u32 s = 0; s < subs; ++s)
            for (u32 z = 0; z < fp[s].Footprint.Depth; ++z)
                for (u32 y = 0; y < rows[s]; ++y) {
                    auto* row = reinterpret_cast<f32*>(dst + fp[s].Offset + (z * rows[s] + y) * fp[s].Footprint.RowPitch);
                    for (u32 x = 0; x < fp[s].Footprint.Width * 4; ++x)
                        row[x] = one != solid.end() ? one->second : r.Unit();
                }
        staging->Unmap(0, nullptr);
        for (u32 s = 0; s < subs; ++s) {
            D3D12_TEXTURE_COPY_LOCATION to{tex.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
            to.SubresourceIndex = s;
            D3D12_TEXTURE_COPY_LOCATION from{staging.Get(), D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT};
            from.PlacedFootprint = fp[s];
            w.list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
        }
        Transition(w.list.Get(), tex.Get(), D3D12_RESOURCE_STATE_COPY_DEST,
                   D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        if (!w.Submit())
            return nullptr;
        return tex;
    }
};

// ---- Runs ---------------------------------------------------------------------------

// One output's lanes per pixel (or vertex).
struct Lanes {
    u32 count = 4;
    u32 type = 3;
    std::vector<u32> words;
};

struct Run {
    std::map<std::string, Lanes> outputs; ///< by semantic: SV_Target0, TEXCOORD3, ...
    std::vector<u8> kept;                  ///< per pixel; empty for a vertex program
};

enum class Arm { Points, Quads };

DXGI_FORMAT FormatOf(u32 type) {
    return type == 1 ? DXGI_FORMAT_R32G32B32A32_UINT
         : type == 2 ? DXGI_FORMAT_R32G32B32A32_SINT
                     : DXGI_FORMAT_R32G32B32A32_FLOAT;
}

bool SystemGenerated(const SigElement& e) {
    return e.reg == 0xFFFFFFFFu || (e.sv != 0 && e.sv != kSvPosition && e.sv != kSvClip && e.sv != kSvCull);
}

constexpr u32 kUnread = 0xFFFFFFFEu; // the register of a position the pixel program does not read

// What a pass-through vertex program writes for a pixel program, in the pixel
// program's register and column order; a position it does not read goes
// last, where it moves nothing.
std::vector<SigElement> Interpolants(const std::vector<SigElement>& ps) {
    std::vector<SigElement> els;
    for (const SigElement& e : ps)
        if (!SystemGenerated(e))
            els.push_back(e);
    std::sort(els.begin(), els.end(), [](const SigElement& a, const SigElement& b) {
        return a.reg != b.reg ? a.reg < b.reg : std::countr_zero(a.mask) < std::countr_zero(b.mask);
    });
    if (std::none_of(els.begin(), els.end(), [](const SigElement& e) { return e.sv == kSvPosition; })) {
        SigElement p;
        p.name = "SV_Position";
        p.sv = kSvPosition;
        p.mask = 0xF;
        p.reg = kUnread;
        els.push_back(p);
    }
    return els;
}

// A vertex program writing every interpolant the pixel program reads from an
// attribute of its semantic, in the pixel program's registers and columns:
// declared in that order, with a padding element where a register's columns
// start late.
std::string PassThroughHlsl(const std::vector<SigElement>& els) {
    static constexpr const char* kSwizzle[] = {"", "x", "xy", "xyz", "xyzw"};
    std::string vin = "struct VIn {\n", vout = "struct VOut {\n", body;
    u32 pad = 0, reg = 0xFFFFFFFFu, col = 0;
    for (size_t k = 0; k < els.size(); ++k) {
        const SigElement& e = els[k];
        const bool position = e.sv == kSvPosition;
        const u32 first = position ? 0 : u32(std::countr_zero(e.mask));
        const u32 width = position ? 4 : u32(std::popcount(e.mask));
        if (e.reg != reg)
            reg = e.reg, col = 0;
        if (first > col) {
            vout += "  float" + (first - col > 1 ? std::to_string(first - col) : std::string()) + " pad" +
                    std::to_string(pad) + " : PADDING" + std::to_string(pad) + ";\n";
            body += "  o.pad" + std::to_string(pad) + " = 0;\n";
            ++pad;
        }
        col = first + width;
        const std::string scalar = e.type == 1 ? "uint" : e.type == 2 ? "int" : "float";
        const std::string type = scalar + (width > 1 ? std::to_string(width) : std::string());
        const std::string semantic = position ? std::string("SV_Position") : e.name + std::to_string(e.index);
        vin += "  " + scalar + "4 a" + std::to_string(k) + " : ATTR" + std::to_string(k) + ";\n";
        vout += "  " + type + " v" + std::to_string(k) + " : " + semantic + ";\n";
        body += "  o.v" + std::to_string(k) + " = i.a" + std::to_string(k) + "." + kSwizzle[width] + ";\n";
    }
    return vin + "};\n" + vout + "};\nVOut main(VIn i) {\n  VOut o;\n" + body + "  return o;\n}\n";
}

// The pass-through vertex program a pixel program is drawn behind, and the
// semantic of each of its attributes in order.
struct PassThrough {
    std::vector<u8> program;
    std::vector<SigElement> attributes;
};

std::optional<PassThrough> PassThroughFor(const Decl& ps, std::string* why) {
    PassThrough p;
    p.attributes = Interpolants(ps.in);
    const std::string src = PassThroughHlsl(p.attributes);
    std::string log;
    for (const auto& packing : std::vector<std::vector<const wchar_t*>>{{}, {L"-pack-optimized"}}) {
        p.program = Dxc::Get().Compile(src, L"vs_6_0", packing, &log);
        if (p.program.empty())
            continue;
        // It links where every element the pixel program reads leaves at its register and columns.
        const auto outs = Signature(p.program, "OSG1");
        const bool links = std::all_of(p.attributes.begin(), p.attributes.end(), [&](const SigElement& in) {
            if (in.reg == kUnread)
                return true;
            return std::any_of(outs.begin(), outs.end(), [&](const SigElement& o) {
                return (in.sv == kSvPosition ? o.sv == kSvPosition : o.name == in.name && o.index == in.index) &&
                       o.reg == in.reg && (o.mask & in.mask) == in.mask;
            });
        });
        if (links)
            return p;
    }
    if (why)
        *why = "no pass-through vertex program links: " + (log.empty() ? src : log);
    return std::nullopt;
}

void PutTable(Warp& w) {
    ID3D12DescriptorHeap* heaps[] = {w.heap.Get(), w.samplers.Get()};
    w.list->SetDescriptorHeaps(2, heaps);
    w.list->SetGraphicsRootSignature(w.root.Get());
    w.list->SetGraphicsRootDescriptorTable(0, w.heap->GetGPUDescriptorHandleForHeapStart());
    w.list->SetGraphicsRootDescriptorTable(1, w.samplers->GetGPUDescriptorHandleForHeapStart());
}

// A pixel program on @p arm: every target it declares as 32-bit lanes, and the
// pixels it kept.
std::optional<Run> RunPixel(Warp& w, const Inputs& in, std::span<const u8> ps, Arm arm, std::string* why) {
    const Decl d = DeclOf(ps);
    const auto vs = PassThroughFor(d, why);
    if (!vs)
        return std::nullopt;

    // ---- The vertices: an attribute per interpolant, the position among them ----
    const u32 attrs = u32(vs->attributes.size());
    const u32 stride = 16 * attrs;
    const u32 count = arm == Arm::Points ? kSize * kSize : (kSize / 2) * (kSize / 2) * 6;
    std::vector<u32> verts(size_t(count) * stride / 4);
    // Values are drawn per primitive corner, by semantic, so programs that pack
    // the same interpolants differently see the same values.
    const auto fill = [&](u32 v, u32 corner, u32 prim, f32 x, f32 y) {
        u32* out = &verts[size_t(v) * stride / 4];
        const u64 arms = arm == Arm::Quads ? 0x5A5Aull : 0;
        const u64 key = in.seed + corner * 0x10001ull + arms;
        for (u32 k = 0; k < attrs; ++k) {
            const SigElement& e = vs->attributes[k];
            if (e.sv == kSvPosition) {
                Rng r(Mix(key, "SV_Position"));
                const f32 pos[4] = {x / kSize * 2.f - 1.f, 1.f - y / kSize * 2.f, r.Unit(), 1.f};
                std::memcpy(out + 4 * k, pos, 16);
                continue;
            }
            if (const auto fixed = in.fixedAttributes.find(e.Key()); fixed != in.fixedAttributes.end()) {
                std::memcpy(out + 4 * k, fixed->second.data(), 16);
                continue;
            }
            const bool flat = in.flatAttributes.contains(e.Key());
            Rng r(Mix(flat ? in.seed + prim * 0x10001ull + arms + 0xF1A7ull : key, e.Key()));
            for (u32 lane = 0; lane < 4; ++lane)
                out[4 * k + lane] = AttributeWord(r, in.unitAttributes.contains(e.Key()) ? "COLOR" : e.name, e.type);
        }
    };
    if (arm == Arm::Points) {
        for (u32 p = 0; p < count; ++p)
            fill(p, p, p, f32(p % kSize) + 0.5f, f32(p / kSize) + 0.5f);
    } else {
        // Two triangles over each 2x2 block, its four corners random; every second block is a back face.
        static constexpr u32 kCorner[2][6] = {{0, 1, 2, 2, 1, 3}, {0, 2, 1, 2, 3, 1}};
        for (u32 q = 0; q < count / 6; ++q) {
            const f32 x0 = f32(q % (kSize / 2)) * 2.f, y0 = f32(q / (kSize / 2)) * 2.f;
            for (u32 k = 0; k < 6; ++k) {
                const u32 c = kCorner[q & 1][k];
                fill(q * 6 + k, q * 4 + c, q, x0 + 2.f * f32(c & 1), y0 + 2.f * f32(c >> 1));
            }
        }
    }
    auto vb = w.Buffer(verts.size() * 4, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
    void* map = nullptr;
    vb->Map(0, nullptr, &map);
    std::memcpy(map, verts.data(), verts.size() * 4);
    vb->Unmap(0, nullptr);

    // ---- The pipeline ----
    std::vector<D3D12_INPUT_ELEMENT_DESC> layout;
    for (u32 k = 0; k < attrs; ++k)
        layout.push_back({"ATTR", k, FormatOf(vs->attributes[k].type), 0, 16 * k,
                          D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0});
    std::vector<const SigElement*> targets(8, nullptr);
    bool depth = false;
    for (const SigElement& e : d.out) {
        if (e.sv == kSvTarget && e.index < 8)
            targets[e.index] = &e;
        depth |= e.sv == kSvDepth;
    }
    u32 rtCount = 0;
    for (u32 i = 0; i < 8; ++i)
        if (targets[i])
            rtCount = i + 1;
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pd{};
    pd.pRootSignature = w.root.Get();
    pd.VS = {vs->program.data(), vs->program.size()};
    pd.PS = {ps.data(), ps.size()};
    pd.InputLayout = {layout.data(), UINT(layout.size())};
    pd.PrimitiveTopologyType = arm == Arm::Points ? D3D12_PRIMITIVE_TOPOLOGY_TYPE_POINT : D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    pd.RasterizerState.DepthClipEnable = TRUE;
    pd.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    pd.BlendState.IndependentBlendEnable = TRUE;
    for (u32 i = 0; i < rtCount; ++i) {
        pd.BlendState.RenderTarget[i].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        pd.RTVFormats[i] = targets[i] ? FormatOf(targets[i]->type) : DXGI_FORMAT_R32G32B32A32_FLOAT;
    }
    pd.NumRenderTargets = rtCount;
    if (depth) {
        pd.DSVFormat = DXGI_FORMAT_D32_FLOAT;
        pd.DepthStencilState.DepthEnable = TRUE;
        pd.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
        pd.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_ALWAYS;
    }
    pd.SampleMask = UINT_MAX;
    pd.SampleDesc.Count = 1;
    ComPtr<ID3D12PipelineState> pso;
    const HRESULT hr = w.dev->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&pso));
    if (FAILED(hr)) {
        if (why) {
            char code[32];
            std::snprintf(code, sizeof code, "0x%08lX", static_cast<unsigned long>(hr));
            const std::string msg = w.Messages();
            *why = std::string("WARP refuses the pipeline (") + code + (msg.empty() ? ")" : "): " + msg);
        }
        return std::nullopt;
    }

    // ---- Targets, preset to the sentinel ----
    const u64 rtBytes = u64(kSize) * kSize * 16;
    auto sentinel = w.Buffer(rtBytes, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
    sentinel->Map(0, nullptr, &map);
    std::fill_n(static_cast<u32*>(map), rtBytes / 4, kSentinel);
    sentinel->Unmap(0, nullptr);
    std::vector<ComPtr<ID3D12Resource>> rts(rtCount);
    D3D12_HEAP_PROPERTIES def{D3D12_HEAP_TYPE_DEFAULT};
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp{0, {DXGI_FORMAT_R32G32B32A32_FLOAT, kSize, kSize, 1, kSize * 16}};
    for (u32 i = 0; i < rtCount; ++i) {
        D3D12_RESOURCE_DESC td{};
        td.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        td.Width = td.Height = kSize;
        td.DepthOrArraySize = td.MipLevels = 1;
        td.Format = pd.RTVFormats[i];
        td.SampleDesc.Count = 1;
        td.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        w.dev->CreateCommittedResource(&def, D3D12_HEAP_FLAG_NONE, &td, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                       IID_PPV_ARGS(&rts[i]));
        fp.Footprint.Format = td.Format;
        D3D12_TEXTURE_COPY_LOCATION to{rts[i].Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
        D3D12_TEXTURE_COPY_LOCATION from{sentinel.Get(), D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT};
        from.PlacedFootprint = fp;
        w.list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
        Transition(w.list.Get(), rts[i].Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_RENDER_TARGET);
        D3D12_CPU_DESCRIPTOR_HANDLE h = w.rtv->GetCPUDescriptorHandleForHeapStart();
        h.ptr += size_t(i) * w.rtvStride;
        w.dev->CreateRenderTargetView(rts[i].Get(), nullptr, h);
    }
    ComPtr<ID3D12Resource> ds;
    if (depth) {
        D3D12_RESOURCE_DESC td{};
        td.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        td.Width = td.Height = kSize;
        td.DepthOrArraySize = td.MipLevels = 1;
        td.Format = DXGI_FORMAT_D32_FLOAT;
        td.SampleDesc.Count = 1;
        td.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
        D3D12_CLEAR_VALUE cv{DXGI_FORMAT_D32_FLOAT};
        cv.DepthStencil.Depth = 0.125f;
        w.dev->CreateCommittedResource(&def, D3D12_HEAP_FLAG_NONE, &td, D3D12_RESOURCE_STATE_DEPTH_WRITE, &cv,
                                       IID_PPV_ARGS(&ds));
        w.dev->CreateDepthStencilView(ds.Get(), nullptr, w.dsv->GetCPUDescriptorHandleForHeapStart());
        w.list->ClearDepthStencilView(w.dsv->GetCPUDescriptorHandleForHeapStart(), D3D12_CLEAR_FLAG_DEPTH, 0.125f, 0, 0,
                                      nullptr);
    }

    // ---- Draw, then read every target back ----
    PutTable(w);
    w.list->SetPipelineState(pso.Get());
    const D3D12_CPU_DESCRIPTOR_HANDLE rtv0 = w.rtv->GetCPUDescriptorHandleForHeapStart();
    const D3D12_CPU_DESCRIPTOR_HANDLE dsv0 = w.dsv->GetCPUDescriptorHandleForHeapStart();
    w.list->OMSetRenderTargets(rtCount, &rtv0, TRUE, depth ? &dsv0 : nullptr);
    const D3D12_VIEWPORT vp{0.f, 0.f, f32(kSize), f32(kSize), 0.f, 1.f};
    const D3D12_RECT sc{0, 0, LONG(kSize), LONG(kSize)};
    w.list->RSSetViewports(1, &vp);
    w.list->RSSetScissorRects(1, &sc);
    w.list->IASetPrimitiveTopology(arm == Arm::Points ? D3D_PRIMITIVE_TOPOLOGY_POINTLIST
                                                      : D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    const D3D12_VERTEX_BUFFER_VIEW vbv{vb->GetGPUVirtualAddress(), UINT(verts.size() * 4), stride};
    w.list->IASetVertexBuffers(0, 1, &vbv);
    w.list->DrawInstanced(count, 1, 0, 0);
    const u64 slice = rtBytes;
    auto readback = w.Buffer(slice * (rtCount + 1), D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
    for (u32 i = 0; i < rtCount; ++i) {
        Transition(w.list.Get(), rts[i].Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE);
        fp.Offset = slice * i;
        fp.Footprint.Format = pd.RTVFormats[i];
        D3D12_TEXTURE_COPY_LOCATION to{readback.Get(), D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT};
        to.PlacedFootprint = fp;
        D3D12_TEXTURE_COPY_LOCATION from{rts[i].Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
        w.list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
    }
    if (depth) {
        Transition(w.list.Get(), ds.Get(), D3D12_RESOURCE_STATE_DEPTH_WRITE, D3D12_RESOURCE_STATE_COPY_SOURCE);
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT dfp{slice * rtCount, {DXGI_FORMAT_R32_TYPELESS, kSize, kSize, 1, kSize * 4}};
        D3D12_TEXTURE_COPY_LOCATION to{readback.Get(), D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT};
        to.PlacedFootprint = dfp;
        D3D12_TEXTURE_COPY_LOCATION from{ds.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
        w.list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
    }
    if (!w.Submit()) {
        if (why)
            *why = "the draw did not finish in a minute";
        return std::nullopt;
    }
    const std::vector<u8> bytes = w.Read(readback.Get(), size_t(slice * (rtCount + 1)));
    Run run;
    run.kept.assign(kSize * kSize, 0);
    for (u32 i = 0; i < rtCount; ++i) {
        if (!targets[i])
            continue;
        Lanes& l = run.outputs["SV_Target" + std::to_string(i)];
        l.type = targets[i]->type;
        l.words.resize(kSize * kSize * 4);
        std::memcpy(l.words.data(), bytes.data() + slice * i, l.words.size() * 4);
        for (u32 p = 0; p < kSize * kSize; ++p)
            for (u32 c = 0; c < 4; ++c)
                run.kept[p] |= l.words[p * 4 + c] != kSentinel;
    }
    if (depth) {
        Lanes& l = run.outputs["SV_Depth"];
        l.count = 1;
        l.words.resize(kSize * kSize);
        std::memcpy(l.words.data(), bytes.data() + slice * rtCount, l.words.size() * 4);
        for (u32 p = 0; p < kSize * kSize; ++p)
            run.kept[p] |= l.words[p] != std::bit_cast<u32>(0.125f);
    }
    return run;
}

// What a vertex run reads: its input layout, and each input slot's vertices.
struct Feed {
    std::vector<D3D12_INPUT_ELEMENT_DESC> layout;
    std::vector<std::vector<u8>> slots;
    std::vector<u32> strides;
    u32 vertices = 0;
};

// 4,096 random vertices, each attribute @p d declares at 32 bits a lane.
// The layout names @p d's semantics: it lives as long.
Feed RandomFeed(const Decl& d, const Inputs& in) {
    Feed f;
    f.vertices = 4096;
    std::vector<const SigElement*> attrs;
    for (const SigElement& e : d.in)
        if (e.sv == 0)
            attrs.push_back(&e);
    for (u32 k = 0; k < attrs.size(); ++k)
        f.layout.push_back({attrs[k]->name.c_str(), attrs[k]->index, FormatOf(attrs[k]->type), 0, 16 * k,
                            D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0});
    const u32 stride = std::max<u32>(16, 16 * u32(attrs.size()));
    std::vector<u32> verts(size_t(f.vertices) * stride / 4);
    for (u32 v = 0; v < f.vertices; ++v)
        for (u32 k = 0; k < attrs.size(); ++k) {
            Rng r(Mix(in.seed + v * 0x10001ull, attrs[k]->Key()));
            for (u32 lane = 0; lane < 4; ++lane)
                verts[size_t(v) * stride / 4 + 4 * k + lane] = AttributeWord(r, attrs[k]->name, attrs[k]->type);
        }
    f.slots.emplace_back(reinterpret_cast<const u8*>(verts.data()),
                         reinterpret_cast<const u8*>(verts.data() + verts.size()));
    f.strides.push_back(stride);
    return f;
}

// A vertex program over @p feed, its outputs through stream output.
std::optional<Run> RunFeed(Warp& w, std::span<const u8> vs, const Feed& feed, std::string* why) {
    const Decl d = DeclOf(vs);
    const u32 kVertices = feed.vertices;
    std::vector<ComPtr<ID3D12Resource>> vbs;
    std::vector<D3D12_VERTEX_BUFFER_VIEW> views;
    for (usize k = 0; k < feed.slots.size(); ++k) {
        auto vb = w.Buffer(feed.slots[k].size(), D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
        void* map = nullptr;
        vb->Map(0, nullptr, &map);
        std::memcpy(map, feed.slots[k].data(), feed.slots[k].size());
        vb->Unmap(0, nullptr);
        views.push_back({vb->GetGPUVirtualAddress(), UINT(feed.slots[k].size()), feed.strides[k]});
        vbs.push_back(vb);
    }

    // A stream-output entry per written component, so any mask streams out. A
    // component counts from the element's first, not the register's.
    std::vector<D3D12_SO_DECLARATION_ENTRY> so;
    std::vector<std::pair<std::string, u32>> lanes; // output key, its register column
    for (const SigElement& e : d.out)
        for (u32 c = 0; c < 4; ++c)
            if (e.mask & (1u << c)) {
                so.push_back({0, e.name.c_str(), e.index, BYTE(c - std::countr_zero(e.mask)), 1, 0});
                lanes.push_back({e.sv == kSvPosition ? "SV_Position" : e.Key(), c});
            }
    const UINT soStride = UINT(so.size() * 4);
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pd{};
    pd.pRootSignature = w.root.Get();
    pd.VS = {vs.data(), vs.size()};
    pd.InputLayout = {feed.layout.data(), UINT(feed.layout.size())};
    pd.StreamOutput = {so.data(), UINT(so.size()), &soStride, 1, D3D12_SO_NO_RASTERIZED_STREAM};
    pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_POINT;
    pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    pd.SampleMask = UINT_MAX;
    pd.SampleDesc.Count = 1;
    ComPtr<ID3D12PipelineState> pso;
    const HRESULT hr = w.dev->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&pso));
    if (FAILED(hr)) {
        if (why) {
            char code[32];
            std::snprintf(code, sizeof code, "0x%08lX", static_cast<unsigned long>(hr));
            const std::string msg = w.Messages();
            *why = std::string("WARP refuses the pipeline (") + code + (msg.empty() ? ")" : "): " + msg);
        }
        return std::nullopt;
    }
    const u64 soBytes = u64(kVertices) * soStride;
    auto sob = w.Buffer(soBytes + 256, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_STREAM_OUT);
    auto readback = w.Buffer(soBytes, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
    PutTable(w);
    w.list->SetPipelineState(pso.Get());
    w.list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_POINTLIST);
    w.list->IASetVertexBuffers(0, UINT(views.size()), views.data());
    const D3D12_STREAM_OUTPUT_BUFFER_VIEW sov{sob->GetGPUVirtualAddress(), soBytes,
                                              sob->GetGPUVirtualAddress() + soBytes};
    w.list->SOSetTargets(0, 1, &sov);
    w.list->DrawInstanced(kVertices, 1, 0, 0);
    Transition(w.list.Get(), sob.Get(), D3D12_RESOURCE_STATE_STREAM_OUT, D3D12_RESOURCE_STATE_COPY_SOURCE);
    w.list->CopyBufferRegion(readback.Get(), 0, sob.Get(), 0, soBytes);
    if (!w.Submit()) {
        if (why)
            *why = "the draw did not finish in a minute";
        return std::nullopt;
    }
    const std::vector<u8> bytes = w.Read(readback.Get(), size_t(soBytes));
    Run run;
    for (u32 i = 0; i < lanes.size(); ++i) {
        Lanes& l = run.outputs[lanes[i].first + "." + "xyzw"[lanes[i].second]];
        l.count = 1;
        l.words.resize(kVertices);
        for (u32 v = 0; v < kVertices; ++v)
            std::memcpy(&l.words[v], bytes.data() + size_t(v) * soStride + i * 4, 4);
    }
    return run;
}

std::optional<Run> RunVertex(Warp& w, const Inputs& in, std::span<const u8> vs, std::string* why) {
    const Decl d = DeclOf(vs);
    return RunFeed(w, vs, RandomFeed(d, in), why);
}

// A compute program writing the volume at u0, as the frame's one does (the
// CLUT: 64³, 4³ threads a group), 32-bit, so no store rounds a difference
// away. A texel it leaves keeps the sentinel.
std::optional<Run> RunCompute(Warp& w, std::span<const u8> cs, std::string* why) {
    constexpr u32 kVolume = 64, kGroup = 4;
    D3D12_COMPUTE_PIPELINE_STATE_DESC pd{};
    pd.pRootSignature = w.root.Get();
    pd.CS = {cs.data(), cs.size()};
    ComPtr<ID3D12PipelineState> pso;
    if (const HRESULT hr = w.dev->CreateComputePipelineState(&pd, IID_PPV_ARGS(&pso)); FAILED(hr)) {
        if (why) {
            char code[32];
            std::snprintf(code, sizeof code, "0x%08lX", static_cast<unsigned long>(hr));
            const std::string msg = w.Messages();
            *why = std::string("WARP refuses the pipeline (") + code + (msg.empty() ? ")" : "): " + msg);
        }
        return std::nullopt;
    }
    const u64 bytes = u64(kVolume) * kVolume * kVolume * 16;
    auto sentinel = w.Buffer(bytes, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
    void* map = nullptr;
    sentinel->Map(0, nullptr, &map);
    std::fill_n(static_cast<u32*>(map), bytes / 4, kSentinel);
    sentinel->Unmap(0, nullptr);
    D3D12_RESOURCE_DESC td{};
    td.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE3D;
    td.Width = td.Height = td.DepthOrArraySize = kVolume;
    td.MipLevels = 1;
    td.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
    td.SampleDesc.Count = 1;
    td.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    D3D12_HEAP_PROPERTIES def{D3D12_HEAP_TYPE_DEFAULT};
    ComPtr<ID3D12Resource> volume;
    w.dev->CreateCommittedResource(&def, D3D12_HEAP_FLAG_NONE, &td, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                   IID_PPV_ARGS(&volume));
    // Rows of 256 bytes are already the copy pitch D3D12 asks for.
    const D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp{0, {td.Format, kVolume, kVolume, kVolume, kVolume * 16}};
    D3D12_TEXTURE_COPY_LOCATION to{volume.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
    D3D12_TEXTURE_COPY_LOCATION from{sentinel.Get(), D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT};
    from.PlacedFootprint = fp;
    w.list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
    Transition(w.list.Get(), volume.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    D3D12_UNORDERED_ACCESS_VIEW_DESC ud{};
    ud.Format = td.Format;
    ud.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE3D;
    ud.Texture3D = {0, 0, kVolume};
    w.dev->CreateUnorderedAccessView(volume.Get(), nullptr, &ud, w.Slot(kCbs + kSrvs));

    ID3D12DescriptorHeap* heaps[] = {w.heap.Get(), w.samplers.Get()};
    w.list->SetDescriptorHeaps(2, heaps);
    w.list->SetComputeRootSignature(w.root.Get());
    w.list->SetComputeRootDescriptorTable(0, w.heap->GetGPUDescriptorHandleForHeapStart());
    w.list->SetComputeRootDescriptorTable(1, w.samplers->GetGPUDescriptorHandleForHeapStart());
    w.list->SetPipelineState(pso.Get());
    w.list->Dispatch(kVolume / kGroup, kVolume / kGroup, kVolume / kGroup);
    Transition(w.list.Get(), volume.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
    auto readback = w.Buffer(bytes, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
    D3D12_TEXTURE_COPY_LOCATION back{readback.Get(), D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT};
    back.PlacedFootprint = fp;
    D3D12_TEXTURE_COPY_LOCATION src{volume.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
    w.list->CopyTextureRegion(&back, 0, 0, 0, &src, nullptr);
    if (!w.Submit()) {
        if (why)
            *why = "the dispatch did not finish in a minute";
        return std::nullopt;
    }
    const std::vector<u8> out = w.Read(readback.Get(), size_t(bytes));
    Run run;
    Lanes& l = run.outputs["u0"];
    l.words.resize(bytes / 4);
    std::memcpy(l.words.data(), out.data(), bytes);
    return run;
}

// ---- Comparison ---------------------------------------------------------------------

struct Report {
    struct Channel {
        u64 differ = 0, worstUlp = 0;
        u64 zeroSign = 0; ///< of differ: a colour target's +0 against -0
    };
    std::map<std::string, Channel> channels; ///< "SV_Target1.z", "TEXCOORD3.x", ...
    u64 discardDiffer = 0, kept = 0, pixels = 0;
    std::string missing;

    bool Exact() const {
        if (discardDiffer || !missing.empty())
            return false;
        return std::all_of(channels.begin(), channels.end(), [](const auto& c) { return c.second.differ == 0; });
    }
    /// Exact but where a colour target's zero has the other sign: no blend
    /// tells +0 from -0.
    bool ExactButZeroSign() const {
        if (discardDiffer || !missing.empty())
            return false;
        return std::all_of(channels.begin(), channels.end(),
                           [](const auto& c) { return c.second.differ == c.second.zeroSign; });
    }
    u64 ZeroSigns() const {
        u64 n = 0;
        for (const auto& [name, c] : channels)
            n += c.zeroSign;
        return n;
    }
    std::string Text() const {
        std::string s;
        if (!missing.empty())
            s += "outputs one program lacks: " + missing + "; ";
        if (pixels)
            s += "discards differ on " + std::to_string(discardDiffer) + " of " + std::to_string(pixels) +
                 " pixels (" + std::to_string(kept) + " kept by both); ";
        for (const auto& [name, c] : channels)
            if (c.differ == c.zeroSign && c.zeroSign)
                s += name + ": the sign of zero in " + std::to_string(c.zeroSign) + "; ";
            else if (c.differ)
                s += name + " differs in " + std::to_string(c.differ) + ", worst " + std::to_string(c.worstUlp) +
                     " ulp; ";
        return s.empty() ? "exact" : s;
    }
};

i64 Ordered(u32 bits) {
    return bits & 0x80000000u ? -i64(bits & 0x7FFFFFFFu) : i64(bits);
}

Report Compare(const Run& a, const Run& b) {
    Report r;
    const bool pixel = !a.kept.empty();
    if (pixel) {
        r.pixels = a.kept.size();
        for (size_t p = 0; p < a.kept.size() && p < b.kept.size(); ++p) {
            r.discardDiffer += a.kept[p] != b.kept[p];
            r.kept += a.kept[p] && b.kept[p];
        }
    }
    for (const auto& [name, la] : a.outputs) {
        const auto it = b.outputs.find(name);
        if (it == b.outputs.end()) {
            r.missing += name + " ";
            continue;
        }
        const Lanes& lb = it->second;
        for (u32 c = 0; c < la.count; ++c) {
            auto& ch = r.channels[la.count == 1 ? name : name + "." + "xyzw"[c]];
            const size_t items = la.words.size() / la.count;
            for (size_t i = 0; i < items && i * la.count + c < lb.words.size(); ++i) {
                if (pixel && !(a.kept[i] && b.kept[i]))
                    continue;
                const u32 x = la.words[i * la.count + c], y = lb.words[i * la.count + c];
                if (x == y)
                    continue;
                if (la.type == 3) {
                    const bool nx = std::isnan(std::bit_cast<f32>(x)), ny = std::isnan(std::bit_cast<f32>(y));
                    if (nx && ny)
                        continue; // NaN payloads are not behaviour
                    ++ch.differ;
                    ch.zeroSign += name.starts_with("SV_Target") && ((x | y) & 0x7FFFFFFFu) == 0;
                    ch.worstUlp = std::max<u64>(ch.worstUlp, nx || ny ? ~0ull : u64(std::llabs(Ordered(x) - Ordered(y))));
                } else {
                    ++ch.differ;
                    ch.worstUlp = std::max<u64>(ch.worstUlp, u64(std::llabs(i64(x) - i64(y))));
                }
            }
        }
    }
    for (const auto& [name, lb] : b.outputs)
        if (!a.outputs.count(name))
            r.missing += name + " ";
    return r;
}

// One program against another on @p seed: both pixel arms, or the vertex run.
struct Check {
    bool ran = false;
    std::string why;
    Report points, quads;
    double keptShare = 0.0;
    /// The first program's most varied output lane: its distinct values per
    /// item, NaN aside. Near 0, the inputs do not reach the program.
    double variety = 0.0;
    /// Its float outputs that are NaN: a NaN equals a NaN here, so they check nothing.
    double nanShare = 0.0;
    /// By output lane (SV_Target0.w), whether it takes more than one value: one that never does
    /// checks nothing, unless the program writes it so.
    std::map<std::string, bool> varies;
};

void Spread(const Run& r, Check& c) {
    u64 nans = 0, floats = 0;
    c.variety = 0.0;
    for (const auto& [name, l] : r.outputs) {
        const size_t items = l.words.size() / l.count;
        for (u32 lane = 0; lane < l.count; ++lane) {
            std::vector<u32> seen;
            for (size_t i = 0; i < items; ++i) {
                if (!r.kept.empty() && !r.kept[i])
                    continue;
                const u32 x = l.words[i * l.count + lane];
                const bool nan = l.type == 3 && std::isnan(std::bit_cast<f32>(x));
                floats += l.type == 3;
                nans += nan;
                if (!nan)
                    seen.push_back(x);
            }
            std::sort(seen.begin(), seen.end());
            const size_t distinct = size_t(std::unique(seen.begin(), seen.end()) - seen.begin());
            c.variety = std::max(c.variety, double(distinct) / double(items));
            c.varies[l.count > 1 ? name + "." + "xyzw"[lane] : name] |= distinct > 1;
        }
    }
    c.nanShare = floats ? double(nans) / double(floats) : 0.0;
}

// @p stage: 0 vertex, 1 pixel, 2 compute; @p shader: the game shader, for the frame's rows;
// @p defaults: the pass whose default material rows the inputs take (PassDefaults).
Check Against(Warp& w, std::span<const u8> a, std::span<const u8> b, u32 stage, const std::vector<i32>& samplerIds,
              u64 seed, const std::string& shader = {}, const sd4::ShaderPass* defaults = nullptr) {
    Check c;
    const Decl da = DeclOf(a), db = DeclOf(b);
    Inputs in;
    if (!in.Make(w, seed, {&da, &db}, samplerIds, shader, defaults)) {
        c.why = "the inputs could not be made";
        return c;
    }
    if (stage == 0 || stage == 2) {
        const auto run = [&](std::span<const u8> p) {
            return stage == 0 ? RunVertex(w, in, p, &c.why) : RunCompute(w, p, &c.why);
        };
        const auto ra = run(a);
        const auto rb = ra ? run(b) : std::nullopt;
        if (!rb)
            return c;
        c.points = Compare(*ra, *rb);
        Spread(*ra, c);
    } else {
        for (Arm arm : {Arm::Points, Arm::Quads}) {
            const auto ra = RunPixel(w, in, a, arm, &c.why);
            const auto rb = ra ? RunPixel(w, in, b, arm, &c.why) : std::nullopt;
            if (!rb)
                return c;
            (arm == Arm::Points ? c.points : c.quads) = Compare(*ra, *rb);
            if (arm == Arm::Points) {
                c.keptShare = double(std::count(ra->kept.begin(), ra->kept.end(), 1)) / double(ra->kept.size());
                Spread(*ra, c);
            } else {
                // A normal off the screen's derivatives is a number here alone.
                Check q;
                Spread(*ra, q);
                for (const auto& [lane, v] : q.varies)
                    c.varies[lane] |= v;
            }
        }
    }
    c.ran = true;
    return c;
}

// ---- The game's programs ---------------------------------------------------------------

struct GameProgram {
    std::shared_ptr<const whiteout::sno::SnoFile> file;
    std::span<const u8> bytes;
    std::vector<i32> samplers;
    sd4::ShaderPass pass;
};

std::optional<GameProgram> Fetch(const sd4::Game& game, const std::string& shader, u32 perm, u32 stage,
                                 u32 pass = 0) {
    const whiteout::sno::TocEntry* e = game.find(whiteout::sno::SnoGroup::Shader, shader);
    const auto sh = e ? game.shader(e->snoId) : std::nullopt;
    if (!sh || pass >= sh->passes.size() || perm >= sh->passes[pass].perms.size())
        return std::nullopt;
    GameProgram g;
    g.file = game.parse(e->snoId);
    if (!g.file)
        return std::nullopt;
    g.bytes = sd4::shaderProgram(*g.file, pass, perm, stage);
    g.samplers = sh->passes[pass].perms[perm].programs[stage].samplers;
    g.pass = sh->passes[pass];
    return g;
}

struct Slot {
    std::string bundle, root, program, shader;
    u32 perm = 0, stage = 1;
    /// The shader's pass: 1 for a depth pre-pass's (the `prepass` bundles).
    u32 pass = 0;
};

constexpr const char* kManifestBundles[] = {"vs_gbuffer", "ps_gbuffer", "vs_frame",   "ps_frame",  "cs_frame",
                                            "vs_prepass", "ps_prepass", "vs_forward", "ps_forward",
                                            "vs_gbuffer_particle", "ps_gbuffer_particle",
                                            "vs_decal",   "ps_decal"};

// The slots of Wc3Shaders' d4_perms/ bundles.
std::vector<Slot> ManifestSlots() {
    std::vector<Slot> out;
    for (const char* bundle : kManifestBundles) {
        const std::string path = std::string(WDX_D4_PERMS_DIR) + "/" + bundle + ".json";
        if (!std::filesystem::exists(path))
            continue;
        const auto slots = wdx_golden::Load(path);
        for (const auto& s : slots->A()) {
            const auto& first = (*s)["retail"][0];
            out.push_back({bundle, (*s)["roots"][0].S(), (*s)["program"].S(), first["shader"].S(), first["perm"].U(),
                           bundle[0] == 'v' ? 0u : bundle[0] == 'c' ? 2u : 1u,
                           first.Has("pass") ? first["pass"].U() : 0u});
        }
    }
    return out;
}

struct Session {
    io::FileContentProvider reader;
    std::unique_ptr<io::D4AssetCache> cache;
    const sd4::Game* game = nullptr;

    bool Open() {
        const std::string root = reader.GamePath(ProductId::D4);
        if (root.empty())
            return false;
        reader.SetGame(ProductId::D4);
        reader.SetInstallPath(root);
        cache = std::make_unique<io::D4AssetCache>(&reader);
        game = cache->Game();
        return game != nullptr;
    }
};

// A game program against itself: the harness feeds what it declares, and
// twice the same inputs give the same bits.
Check SelfCheck(Warp& w, const sd4::Game& game, const Slot& s, std::string* why, u64 seed = 1) {
    const auto g = Fetch(game, s.shader, s.perm, s.stage, s.pass);
    if (!g || g->bytes.empty()) {
        *why = "no program for " + s.shader;
        return {};
    }
    if (Fnv(g->bytes) != s.program) {
        *why = s.shader + "'s program is not the manifest's: the install is another build";
        return {};
    }
    return Against(w, g->bytes, g->bytes, s.stage, g->samplers, seed, s.shader);
}

// ---- A fixture for the check's own check ----------------------------------------------

std::string Fixture(const char* compare, const char* scale, const char* swizzle) {
    return std::string(R"(
cbuffer Bank : register(b1) { float4 k[8]; };
Texture2D<float4> tex : register(t3);
SamplerState smp : register(s0);
struct In {
    float4 pos : SV_Position;
    float4 a : TEXCOORD0;
    float2 uv : TEXCOORD1;
    nointerpolation uint n : TEXCOORD2;
};
struct Out { float4 c0 : SV_Target0; float4 c1 : SV_Target1; };
Out main(In i) {
    if (i.a.w )") + compare + R"( k[3].x)
        discard;
    float4 t = tex.Sample(smp, i.uv);
    Out o;
    o.c0 = (t * k[2] + i.a * )" + scale + R"().)" + swizzle + R"(;
    o.c1 = float4(ddx(i.uv), ddy(i.uv)) + float(i.n & 7u);
    return o;
}
)";
}

} // namespace

TEST_CASE("The retail check catches three breakages of one slot", "[d4][warp]") {
    if (!Dxc::Get().compiler)
        SKIP("no DXC (dxcompiler.dll)");
    Warp w;
    if (!w.Create(false))
        SKIP("no WARP device");
    std::string errors;
    const auto ref = Dxc::Get().Compile(Fixture("<", "0.5", "xyzw"), L"ps_6_0", {}, &errors);
    INFO(errors);
    REQUIRE(!ref.empty());
    const std::vector<i32> samplers = {5};

    // A slot is checked over several seeds; one that shows a difference fails it.
    constexpr u64 kSeeds = 4;
    for (u64 seed = 1; seed <= kSeeds; ++seed) {
        const Check same = Against(w, ref, ref, 1, samplers, seed);
        INFO(same.why);
        REQUIRE(same.ran);
        CHECK(same.points.Exact());
        CHECK(same.quads.Exact());
    }

    struct Breakage {
        const char* name;
        std::string source;
    };
    const Breakage breakages[] = {
        {"a constant", Fixture("<", "0.5001", "xyzw")},
        {"a swizzle", Fixture("<", "0.5", "xzyw")},
        {"a discard compare", Fixture("<=", "0.5", "xyzw")},
    };
    for (const Breakage& b : breakages) {
        const auto broken = Dxc::Get().Compile(b.source, L"ps_6_0", {}, &errors);
        REQUIRE(!broken.empty());
        bool caught = false, discards = false;
        std::string text;
        for (u64 seed = 1; seed <= kSeeds; ++seed) {
            const Check c = Against(w, ref, broken, 1, samplers, seed);
            INFO(c.why);
            REQUIRE(c.ran);
            caught |= !c.points.Exact() || !c.quads.Exact();
            discards |= c.points.discardDiffer > 0;
            text += "seed " + std::to_string(seed) + ": " + c.points.Text() + " / " + c.quads.Text() + "\n";
        }
        INFO(b.name << "\n" << text);
        CHECK(caught);
        if (std::string(b.name) == "a discard compare")
            CHECK(discards);
    }
}

TEST_CASE("Each root's game programs run exactly on the retail check", "[d4][install][warp]") {
    if (!Dxc::Get().compiler)
        SKIP("no DXC (dxcompiler.dll)");
    Warp w;
    // WDX_D4_RETAIL_DEBUG: the debug layer's reason for each refusal.
    if (!w.Create(std::getenv("WDX_D4_RETAIL_DEBUG") != nullptr))
        SKIP("no WARP device");
    Session session;
    if (!session.Open())
        SKIP("no Diablo IV install found");
    const std::vector<Slot> slots = ManifestSlots();
    REQUIRE(!slots.empty());

    // Each root's first slot that WARP runs with outputs that vary, and every frame slot.
    std::map<std::string, bool> covered;
    for (const Slot& s : slots)
        covered[s.bundle + "/" + s.root] = false;
    for (const Slot& s : slots) {
        const std::string root = s.bundle + "/" + s.root;
        const bool frame = s.bundle.ends_with("frame");
        if (!frame && covered[root])
            continue;
        std::string why;
        Check c = SelfCheck(w, *session.game, s, &why);
        // A depth pre-pass may write nothing: it then varies by what it keeps, on
        // the first seed that keeps some.
        const bool depth = s.bundle == "ps_prepass";
        const auto cuts = [&] { return c.keptShare > 0.01 && c.keptShare < 0.99; };
        for (u64 seed = 2; depth && c.ran && !cuts() && seed <= 4; ++seed)
            c = SelfCheck(w, *session.game, s, &why, seed);
        if (!c.ran) {
            WARN(root << " " << s.shader << " perm " << s.perm << ": " << why << c.why);
            continue;
        }
        INFO(root << " " << s.shader << " perm " << s.perm << ": points " << c.points.Text() << ", quads "
                  << c.quads.Text());
        CHECK(c.points.Exact());
        CHECK(c.quads.Exact());
        // A flat run proves little: another root takes its next slot (a dithered form keeps
        // nothing here), and a frame pixel slot fails. The screen vertex programs' outputs
        // follow SV_VertexID alone.
        if (!frame && c.variety <= 0.01 && !(depth && cuts()))
            continue;
        if (frame && s.stage != 0)
            CHECK(c.variety > 0.01);
        if (s.stage == 0)
            std::printf("%-24s %-56s perm %2u: exact; %.0f%% distinct, %.0f%% NaN\n", root.c_str(), s.shader.c_str(),
                        s.perm, 100.0 * c.variety, 100.0 * c.nanShare);
        else
            std::printf("%-24s %-56s perm %2u: exact; %.0f%% kept, %.0f%% distinct, %.0f%% NaN\n", root.c_str(),
                        s.shader.c_str(), s.perm, 100.0 * c.keptShare, 100.0 * c.variety, 100.0 * c.nanShare);
        covered[root] = true;
    }
    for (const auto& [root, ran] : covered) {
        INFO(root << " ran no program whose outputs vary");
        CHECK(ran);
    }
}

// Every slot's game program, with the debug layer's reason for each refusal.
// Each game program of @p slots against itself, totalled by root.
static void SelfCheckAll(Warp& w, const sd4::Game& game, const std::vector<Slot>& slots) {
    std::map<std::string, std::pair<int, int>> byRoot; // ran, refused
    std::map<std::string, int> reasons, flat, nan;
    int inexact = 0;
    for (const Slot& s : slots) {
        if (w.hung)
            break;
        std::string why;
        const Check c = SelfCheck(w, game, s, &why);
        auto& n = byRoot[s.bundle + "/" + s.root];
        if (!c.ran) {
            ++n.second;
            const std::string reason = why + c.why;
            ++reasons[reason.substr(0, 160)];
            std::printf("REFUSED %-10s %-56s perm %u: %s\n", s.bundle.c_str(), s.shader.c_str(), s.perm, reason.c_str());
            continue;
        }
        ++n.first;
        if (!c.points.Exact() || !c.quads.Exact()) {
            ++inexact;
            std::printf("INEXACT %-10s %-56s perm %u: %s | %s\n", s.bundle.c_str(), s.shader.c_str(), s.perm,
                        c.points.Text().c_str(), c.quads.Text().c_str());
        }
        if (c.variety <= 0.01) {
            ++flat[s.bundle + "/" + s.root];
            std::printf("FLAT    %-10s %-56s perm %u: %.2f%% distinct, %.0f%% NaN, %.0f%% kept\n", s.bundle.c_str(),
                        s.shader.c_str(), s.perm, 100.0 * c.variety, 100.0 * c.nanShare, 100.0 * c.keptShare);
        }
        if (c.nanShare > 0.25)
            ++nan[s.bundle + "/" + s.root];
    }
    for (const auto& [root, n] : byRoot)
        std::printf("%-28s %4d ran, %4d refused, %4d flat, %4d mostly NaN\n", root.c_str(), n.first, n.second,
                    flat[root], nan[root]);
    for (const auto& [reason, n] : reasons)
        std::printf("%5d x %s\n", n, reason.c_str());
    CHECK_FALSE(w.hung);
    CHECK(inexact == 0);
}

TEST_CASE("Every slot's game program on the retail check", "[.d4-retail-all]") {
    if (!Dxc::Get().compiler)
        SKIP("no DXC (dxcompiler.dll)");
    Warp w;
    if (!w.Create(true))
        SKIP("no WARP device");
    Session session;
    if (!session.Open())
        SKIP("no Diablo IV install found");
    SelfCheckAll(w, *session.game, ManifestSlots());
}

// Game programs no bundle holds yet, as [.d4-retail-all] runs the manifest's:
// what WARP refuses, before a forward root has slots (D4_VFX_PLAN.md V0).
// WDX_D4_RETAIL_LIST names a file of tab-separated lines,
// "<bundle> <root> <shader> <perm> <stage> <program>".
TEST_CASE("Listed game programs on the retail check", "[.d4-retail-list]") {
    const char* list = std::getenv("WDX_D4_RETAIL_LIST");
    if (!list)
        SKIP("WDX_D4_RETAIL_LIST is not set");
    if (!Dxc::Get().compiler)
        SKIP("no DXC (dxcompiler.dll)");
    Warp w;
    if (!w.Create(true))
        SKIP("no WARP device");
    Session session;
    if (!session.Open())
        SKIP("no Diablo IV install found");
    std::ifstream f(list);
    REQUIRE(f);
    std::vector<Slot> slots;
    for (std::string line; std::getline(f, line);) {
        std::vector<std::string> cells;
        std::stringstream row(line);
        for (std::string cell; std::getline(row, cell, '\t');)
            cells.push_back(cell);
        if (cells.size() < 6)
            continue;
        const u32 stage = u32(std::stoul(cells[4]));
        slots.push_back({cells[0], cells[1], cells[5], cells[2], u32(std::stoul(cells[3])), stage, 0});
    }
    REQUIRE_FALSE(slots.empty());
    SelfCheckAll(w, *session.game, slots);
}

// Each slot's own program, compiled into WDX_D4_SLOT_DIR/<bundle>/slot_<n>.dxil,
// against its game program: the same declarations, and the same outputs and
// discards over four seeds, and two more at the pass's default material rows for a slot
// the four barely reach (two more again with its "Override ..." scalars at 1, when the
// defaults keep none), and five with its switches at 0 to 4 (one at its defaults when it
// has none); a difference there names the switch or default behind it.
// WDX_D4_SLOT_ONLY=<n>[,<n>...] narrows it to those slots, WDX_D4_SLOT_BUNDLE=<bundle>[,...]
// to those bundles.
TEST_CASE("Each built slot behaves like its game program", "[.d4-slot]") {
    const char* dir = std::getenv("WDX_D4_SLOT_DIR");
    if (!dir)
        SKIP("WDX_D4_SLOT_DIR is not set");
    if (!Dxc::Get().compiler)
        SKIP("no DXC (dxcompiler.dll)");
    Warp w;
    if (!w.Create(std::getenv("WDX_D4_RETAIL_DEBUG") != nullptr))
        SKIP("no WARP device");
    Session session;
    if (!session.Open())
        SKIP("no Diablo IV install found");
    LoadTreeWinds(*session.game);
    std::vector<int> only;
    if (const char* o = std::getenv("WDX_D4_SLOT_ONLY"))
        for (const char* p = o; *p;) {
            only.push_back(std::atoi(p));
            while (*p && *p != ',')
                ++p;
            p += *p == ',';
        }
    std::vector<std::string> bundles;
    if (const char* b = std::getenv("WDX_D4_SLOT_BUNDLE")) {
        std::stringstream list(b);
        for (std::string one; std::getline(list, one, ',');)
            bundles.push_back(one);
    }
    std::map<std::string, int> slotOf; // bundle + program -> slot number
    for (const char* bundle : kManifestBundles) {
        const std::string path = std::string(WDX_D4_PERMS_DIR) + "/" + bundle + ".json";
        if (!std::filesystem::exists(path))
            continue;
        const auto slots = wdx_golden::Load(path);
        for (const auto& s : slots->A())
            slotOf[std::string(bundle) + (*s)["program"].S()] = int((*s)["slot"].U());
    }
    int built = 0, exact = 0;
    for (const Slot& s : ManifestSlots()) {
        const int n = slotOf[s.bundle + s.program];
        if (!only.empty() && std::find(only.begin(), only.end(), n) == only.end())
            continue;
        if (!bundles.empty() && std::find(bundles.begin(), bundles.end(), s.bundle) == bundles.end())
            continue;
        const std::filesystem::path file =
            std::filesystem::path(dir) / s.bundle / ("slot_" + std::to_string(n) + ".dxil");
        if (!std::filesystem::exists(file))
            continue;
        std::ifstream f(file, std::ios::binary);
        const std::vector<u8> ours{std::istreambuf_iterator<char>(f), {}};
        const auto g = Fetch(*session.game, s.shader, s.perm, s.stage, s.pass);
        REQUIRE(g);
        ++built;
        const std::string decl = DeclDiff(DeclOf(g->bytes), DeclOf(ours));
        std::string text;
        bool same = decl.empty();
        double kept = 0.0, nan = 0.0;
        std::map<std::string, bool> varies;
        const auto reach = [&](const Check& c) {
            for (const auto& [lane, v] : c.varies)
                varies[lane] |= v;
        };
        for (u64 seed = 1; seed <= 4; ++seed) {
            const Check c = Against(w, g->bytes, ours, s.stage, g->samplers, seed, s.shader);
            reach(c);
            if (!c.ran) {
                text += "seed " + std::to_string(seed) + " did not run: " + c.why + "\n";
                same = false;
                break;
            }
            kept += c.keptShare / 4.0;
            nan += c.nanShare / 4.0;
            if (!c.points.Exact() || !c.quads.Exact()) {
                same = false;
                text += "seed " + std::to_string(seed) + ": points " + c.points.Text() + "\n    quads " +
                        c.quads.Text() + "\n";
            }
        }
        // Barely reached: two more seeds at the pass's default material rows.
        std::string rest;
        if (same && ((s.stage == 1 && kept < 0.05) || nan > 0.2)) {
            double restKept = 0.0, restNan = 0.0;
            for (u64 seed = 5; seed <= 6; ++seed) {
                const Check c = Against(w, g->bytes, ours, s.stage, g->samplers, seed, s.shader, &g->pass);
                reach(c);
                if (!c.ran || !c.points.Exact() || !c.quads.Exact()) {
                    same = false;
                    text += "seed " + std::to_string(seed) + " (the pass's defaults): " +
                            (c.ran ? "points " + c.points.Text() + "\n    quads " + c.quads.Text() : c.why) + "\n";
                }
                restKept += c.keptShare / 2.0;
                restNan += c.nanShare / 2.0;
            }
            char buf[96];
            std::snprintf(buf, sizeof buf, "; at the pass's defaults %.0f%% kept, %.0f%% NaN", 100.0 * restKept,
                          100.0 * restNan);
            rest = buf;
            // Still none: its "Override ..." switches on, as the druid's form sets its own.
            sd4::ShaderPass on = g->pass;
            bool any = false;
            for (auto& v : on.scalars)
                if (v.name.starts_with("Override ")) {
                    v.defaultValue.x = 1.f;
                    any = true;
                }
            if (s.stage == 1 && restKept < 0.05 && any) {
                double onKept = 0.0;
                for (u64 seed = 7; seed <= 8; ++seed) {
                    const Check c = Against(w, g->bytes, ours, s.stage, g->samplers, seed, s.shader, &on);
                    reach(c);
                    if (!c.ran || !c.points.Exact() || !c.quads.Exact()) {
                        same = false;
                        text += "seed " + std::to_string(seed) + " (its overrides on): " +
                                (c.ran ? "points " + c.points.Text() + "\n    quads " + c.quads.Text() : c.why) +
                                "\n";
                    }
                    onKept += c.keptShare / 2.0;
                }
                std::snprintf(buf, sizeof buf, "; with its overrides on %.0f%% kept", 100.0 * onKept);
                rest += buf;
            }
        }
        // The switches: random rows never hold a whole number, so a branch on
        // `mat(X) == 1.0` runs one side only. Every scalar whose default is 0 to
        // kLastMode takes each value in turn, the rest at their defaults. A pass
        // with no switch runs once at its defaults.
        if (same) {
            constexpr u32 kLastMode = 4; // the highest a retail program compares one with
            double swKept = 0.0;
            int runs = 0;
            bool switches = false;
            for (u32 v = 0; v <= kLastMode; ++v) {
                sd4::ShaderPass sw = g->pass;
                bool any = false;
                for (auto& x : sw.scalars) {
                    const f32 d = x.defaultValue.x;
                    if (d >= 0.f && d <= f32(kLastMode) && d == std::floor(d)) {
                        x.defaultValue.x = f32(v);
                        any = true;
                    }
                }
                switches = any;
                const Check c = Against(w, g->bytes, ours, s.stage, g->samplers, 9 + v, s.shader, &sw);
                reach(c);
                if (!c.ran || !c.points.Exact() || !c.quads.Exact()) {
                    same = false;
                    text += (any ? "switches at " + std::to_string(v) : std::string("at its defaults")) + ": " +
                            (c.ran ? "points " + c.points.Text() + "\n    quads " + c.quads.Text() : c.why) + "\n";
                    // Which switch: each one at v alone, unless the defaults differ on this seed too.
                    const Check base = Against(w, g->bytes, ours, s.stage, g->samplers, 9 + v, s.shader, &g->pass);
                    const bool baseSame = base.ran && base.points.Exact() && base.quads.Exact();
                    if (!baseSame) {
                        // Then which default: each scalar moved off its own alone.
                        std::string off;
                        for (size_t k = 0; base.ran && k < g->pass.scalars.size(); ++k) {
                            sd4::ShaderPass one = g->pass;
                            one.scalars[k].defaultValue.x += 0.375f;
                            const Check o = Against(w, g->bytes, ours, s.stage, g->samplers, 9 + v, s.shader, &one);
                            if (o.ran && o.points.Exact() && o.quads.Exact())
                                off += (off.empty() ? "" : ", ") + one.scalars[k].name;
                        }
                        text += "    at its defaults on this seed too; the same off its default: " +
                                (off.empty() ? std::string("none") : off) + "\n";
                    }
                    std::string alone;
                    for (size_t k = 0; baseSame && c.ran && k < sw.scalars.size(); ++k) {
                        const f32 d = g->pass.scalars[k].defaultValue.x;
                        if (d < 0.f || d > f32(kLastMode) || d != std::floor(d) || d == f32(v))
                            continue;
                        sd4::ShaderPass one = g->pass;
                        one.scalars[k].defaultValue.x = f32(v);
                        const Check o = Against(w, g->bytes, ours, s.stage, g->samplers, 9 + v, s.shader, &one);
                        if (o.ran && (!o.points.Exact() || !o.quads.Exact()))
                            alone += (alone.empty() ? "" : ", ") + one.scalars[k].name;
                    }
                    if (baseSame)
                        text += "    alone: " + (alone.empty() ? std::string("none, they act together") : alone) + "\n";
                }
                swKept += c.keptShare;
                ++runs;
                if (!any)
                    break;
            }
            if (runs) {
                char buf[64];
                std::snprintf(buf, sizeof buf, "; %s %.0f%% kept", switches ? "switches" : "at its defaults",
                              100.0 * swKept / runs);
                rest += buf;
            }
        }
        if (same && s.bundle == "ps_decal") {
            constexpr u32 kRuns = 6;
            double decalKept = 0.0;
            for (u64 seed = 20; seed < 20 + kRuns; ++seed) {
                const sd4::ShaderPass pass = DecalKept(g->pass, seed);
                const Check c = Against(w, g->bytes, ours, s.stage, g->samplers, seed, s.shader, &pass);
                reach(c);
                if (!c.ran || !c.points.Exact() || !c.quads.Exact()) {
                    same = false;
                    text += "seed " + std::to_string(seed) + " (a kept decal): " +
                            (c.ran ? "points " + c.points.Text() + "\n    quads " + c.quads.Text() : c.why) + "\n";
                }
                decalKept += c.keptShare / kRuns;
            }
            char buf[64];
            std::snprintf(buf, sizeof buf, "; as a kept decal %.0f%%", 100.0 * decalKept);
            rest += buf;
        }
        // An output no run moved is checked against one value alone.
        std::string constant;
        for (const auto& [lane, v] : varies)
            constant += v ? "" : " " + lane;
        if (!constant.empty())
            rest += "; constant:" + constant;
        exact += same;
        std::printf("%-10s slot %4d %-56s perm %2u: %s (%.0f%% kept, %.0f%% NaN%s)\n%s%s%s", s.bundle.c_str(), n,
                    s.shader.c_str(), s.perm, same ? "exact" : "DIFFERS", 100.0 * kept, 100.0 * nan, rest.c_str(),
                    decl.empty() ? "" : ("  declarations: " + decl + "\n").c_str(), text.c_str(), "");
        INFO(s.bundle << " slot " << n << " " << s.shader << ": " << decl << "\n" << text);
        CHECK(same);
    }
    std::printf("%d of %d built slots exact\n", exact, built);
    CHECK(built > 0);
}

// SpeedTree's vertex program reads a real tree's buffer through the game's
// input layout, then the adapter's decode of it (D4DecodeTreeVertices) as the
// module's pipeline lays it out: the outputs are the same, bit for bit. The
// instance rows are the same random ones in both.
TEST_CASE("SpeedTree's decoded streams read as the game's", "[.d4-tree-stream]") {
    if (!Dxc::Get().compiler)
        SKIP("no DXC (dxcompiler.dll)");
    Warp w;
    if (!w.Create(std::getenv("WDX_D4_RETAIL_DEBUG") != nullptr))
        SKIP("no WARP device");
    Session session;
    if (!session.Open())
        SKIP("no Diablo IV install found");
    LoadTreeWinds(*session.game);
    struct Tree {
        const char* appearance;
        const char* shader;
    };
    for (const Tree& t : {Tree{kTree8, "speed_tree_8_opaque_pbr"}, Tree{kTree9, "speed_tree_9_opaque_pbr"}}) {
        INFO(t.appearance);
        const auto app = TreeAppearance(*session.game, t.appearance);
        REQUIRE(app);
        const sd4::VertexBuffer* vb = nullptr;
        for (const sd4::Chunk& c : app->chunks)
            for (const sd4::VertexBuffer& b : c.vertexBuffers)
                if (!vb && (b.format == 29 || b.format == 30))
                    vb = &b;
        REQUIRE(vb);
        const u32 n = std::min(vb->vertexCount(), 4096u);
        const auto g = Fetch(*session.game, t.shader, 0, 0);
        REQUIRE(g);
        const Decl d = DeclOf(g->bytes);
        Inputs in;
        REQUIRE(in.Make(w, 1, {&d}, g->samplers, t.shader));

        Feed game, ours;
        game.vertices = ours.vertices = n;
        const std::vector<d4p::D4TreeVertex> decoded = d4p::D4DecodeTreeVertices(*vb, 0, n);
        REQUIRE(decoded.size() == n);
        std::vector<const SigElement*> instance;
        for (const SigElement& e : d.in) {
            if (e.sv != 0)
                continue;
            if (e.name == "TEXCOORD" && e.index >= 8) {
                instance.push_back(&e);
                continue;
            }
            const auto semantic = e.name == "POSITION" ? sd4::VertexSemantic::Position
                                                       : sd4::VertexSemantic(u32(sd4::VertexSemantic::Uv0) + e.index);
            const sd4::VertexElement* el = vb->element(semantic);
            REQUIRE(el);
            const auto format = sd4::VertexFormat(el->format);
            const DXGI_FORMAT gameFormat = format == sd4::VertexFormat::Rgba16F     ? DXGI_FORMAT_R16G16B16A16_FLOAT
                                           : format == sd4::VertexFormat::Rgba8Uint  ? DXGI_FORMAT_R8G8B8A8_UINT
                                           : format == sd4::VertexFormat::Rgba8Unorm ? DXGI_FORMAT_R8G8B8A8_UNORM
                                                                                      : DXGI_FORMAT_UNKNOWN;
            REQUIRE(gameFormat != DXGI_FORMAT_UNKNOWN);
            game.layout.push_back({e.name.c_str(), e.index, gameFormat, 0, el->offset,
                                   D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0});
            const u32 at = e.name == "POSITION" ? u32(offsetof(d4p::D4TreeVertex, position))
                           : e.index == 0       ? u32(offsetof(d4p::D4TreeVertex, texcoord0))
                           : e.index == 1       ? u32(offsetof(d4p::D4TreeVertex, texcoord1))
                           : e.index == 2       ? u32(offsetof(d4p::D4TreeVertex, texcoord2))
                                                : u32(offsetof(d4p::D4TreeVertex, texcoord3));
            ours.layout.push_back({e.name.c_str(), e.index,
                                   e.index == 1 && e.name == "TEXCOORD" ? DXGI_FORMAT_R8G8B8A8_UINT
                                                                        : DXGI_FORMAT_R32G32B32A32_FLOAT,
                                   0, at, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0});
        }
        std::vector<u32> rows(size_t(n) * 4 * instance.size());
        for (u32 v = 0; v < n; ++v)
            for (u32 k = 0; k < instance.size(); ++k) {
                Rng r(Mix(v * 0x10001ull, instance[k]->Key()));
                for (u32 lane = 0; lane < 4; ++lane)
                    rows[(size_t(v) * instance.size() + k) * 4 + lane] =
                        std::bit_cast<u32>(instance[k]->index == 8 ? r.Unit() : r.Value());
            }
        for (u32 k = 0; k < instance.size(); ++k)
            for (Feed* f : {&game, &ours})
                f->layout.push_back({instance[k]->name.c_str(), instance[k]->index, DXGI_FORMAT_R32G32B32A32_FLOAT, 1,
                                     16 * k, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0});
        const auto* rowBytes = reinterpret_cast<const u8*>(rows.data());
        game.slots = {std::vector<u8>(vb->bytes.begin(), vb->bytes.begin() + size_t(n) * vb->stride),
                      std::vector<u8>(rowBytes, rowBytes + rows.size() * 4)};
        game.strides = {vb->stride, std::max<u32>(16, 16 * u32(instance.size()))};
        const auto* treeBytes = reinterpret_cast<const u8*>(decoded.data());
        ours.slots = {std::vector<u8>(treeBytes, treeBytes + decoded.size() * sizeof(d4p::D4TreeVertex)),
                      game.slots[1]};
        ours.strides = {u32(sizeof(d4p::D4TreeVertex)), game.strides[1]};

        std::string why;
        const auto a = RunFeed(w, g->bytes, game, &why);
        const auto b = a ? RunFeed(w, g->bytes, ours, &why) : std::nullopt;
        INFO(why);
        REQUIRE(b);
        const Report r = Compare(*a, *b);
        Check spread;
        Spread(*a, spread);
        std::printf("%s (%s, %u vertices): %s (%.0f%% NaN)\n", t.appearance, t.shader, n, r.Text().c_str(),
                    100.0 * spread.nanShare);
        CHECK(r.Exact());
    }
}

// ---- The particle and trail programs (D4_PARTICLE_AUDIT_PLAN.md A4) --------------------

namespace {

// Ours past the game's registers: its cb0..cb4 and s0..s4. The t-registers
// stay, and each map's binding names the game's texture.
std::string Renumber(const std::string& hlsl) {
    std::string out;
    size_t at = 0;
    for (size_t p = hlsl.find("register(", at); p != std::string::npos; p = hlsl.find("register(", at)) {
        const size_t k = p + 9;
        size_t e = k + 1;
        while (e < hlsl.size() && hlsl[e] >= '0' && hlsl[e] <= '9')
            ++e;
        out += hlsl.substr(at, k - at);
        at = k;
        if ((hlsl[k] == 'b' || hlsl[k] == 's') && e > k + 1) {
            out += std::string(1, hlsl[k]) + std::to_string(std::atoi(hlsl.c_str() + k + 1) + (hlsl[k] == 'b' ? 6 : 8));
            at = e;
        }
    }
    return out + hlsl.substr(at);
}

// Slang writes a semantic's index twice (TEXCOORD7 as TEXCOORD70), so the
// harness, which seeds interpolants by semantic, would feed ours other values.
std::string Unslang(const std::string& hlsl) {
    static const std::regex kDoubled(R"((:\s*[A-Za-z_]+[0-9]+)0;)");
    return std::regex_replace(hlsl, kDoubled, "$1;");
}

constexpr u32 kOurPass = 6, kOurDraw = 7, kOurMaterial = 9, kOurLayout = 10;
// D4MaterialData's rows (d4_standard.slang).
constexpr u32 kMatFamily = 38, kMatV = 39, kMatBinding = 69, kMatAbsent = 74;
// d4_vfx.slang's maps by the game's slot: colour, shape, noise 1, noise 2,
// dissolve, distortion, gradient mask, emission, remap.
constexpr i32 kVfxSlot[9] = {11, 12, 97, 98, 94, 105, 93, 86, 91};
// The measure's UV halves, as d4_vfx_measure.slang reads them.
constexpr i32 kHalfSlot[6] = {105, 97, 98, 11, 12, 94};

f32* Row(f32* banks, u32 bank, u32 row) {
    return banks + size_t(bank) * (kCbBytes / 4) + size_t(row) * 4;
}

enum class Vfx { Unlit, Lit, Trail };

struct VfxLayout {
    std::array<i32, 12> halves; ///< TEXCOORD(7 + h / 2), xy or zw; -1 none
    i32 extra = 0, fresnel = 0;
};

// The particle vertex program copies each UV set in the permutation's order,
// two a register from TEXCOORD7, then the extra and the fresnel.
VfxLayout ParticleLayout(const sd4::ShaderPerm& perm) {
    VfxLayout l;
    l.halves.fill(-1);
    for (i32 h = 0; h < 6; ++h)
        if (const auto it = std::find(perm.uvSlots.begin(), perm.uvSlots.end(), kHalfSlot[h]); it != perm.uvSlots.end())
            l.halves[h] = i32(it - perm.uvSlots.begin());
    l.extra = 7 + i32(perm.uvSlots.size() + 1) / 2;
    l.fresnel = l.extra + 1;
    return l;
}

// The trail vertex program writes each slot's UV and its per-metre one, packed
// by how many: read off its own run, where slot i's rows (cb8 4i, 4i + 1) give
// 1000 + i for u, and the per-metre v (cb4[25]) is 5001.
std::optional<VfxLayout> TrailLayout(Warp& w, const sd4::Game& game, const std::string& shader, u32 perm,
                                     const sd4::ShaderPerm& p, std::string* why) {
    const auto vs = Fetch(game, shader, perm, 0);
    if (!vs || vs->bytes.empty()) {
        *why = "no vertex program";
        return std::nullopt;
    }
    const Decl d = DeclOf(vs->bytes);
    Inputs in;
    in.fixRows = [](f32* banks) {
        for (u32 i = 0; i < 16; ++i) {
            Put(banks, 8, 4 * i, 0.f, 0.f, 0.f, 1000.f + f32(i));
            Put(banks, 8, 4 * i + 1, 0.f, 1.f, 0.f, 0.f);
        }
        Put(banks, 4, 25, 0.f, -5000.f, 0.f, 0.f);
    };
    if (!in.Make(w, 1, {&d}, vs->samplers, shader)) {
        *why = "the inputs could not be made";
        return std::nullopt;
    }
    const auto run = RunVertex(w, in, vs->bytes, why);
    if (!run)
        return std::nullopt;
    VfxLayout l;
    l.halves.fill(-1);
    for (i32 reg = 8; reg <= 14; ++reg)
        for (i32 half = 0; half < 2; ++half) {
            const std::string key = "TEXCOORD" + std::to_string(reg) + ".";
            const auto u = run->outputs.find(key + (half ? "z" : "x"));
            const auto v = run->outputs.find(key + (half ? "w" : "y"));
            if (u == run->outputs.end() || v == run->outputs.end())
                continue;
            const f32 fu = std::bit_cast<f32>(u->second.words[0]), fv = std::bit_cast<f32>(v->second.words[0]);
            const i32 slot = i32(std::lround(fu)) - 1000;
            if (slot < 0 || slot >= i32(p.uvSlots.size()) || fu != f32(1000 + slot))
                continue;
            const i32* at = std::find(kHalfSlot, kHalfSlot + 6, p.uvSlots[size_t(slot)]);
            if (at != kHalfSlot + 6)
                l.halves[size_t(at - kHalfSlot) + (fv == 5001.f ? 6 : 0)] = (reg - 7) * 2 + half;
        }
    return l;
}

// The permutation's features, as d4_material_block.cpp reads them.
Vector4f VfxBits(const sd4::ShaderPass& pass, const sd4::ShaderPerm& perm, Vfx kind) {
    const auto field = [&](std::string_view name, u32 mask) {
        for (const sd4::StaticBranch& b : pass.staticBranches)
            if (b.name == name)
                return f32((perm.flags >> b.bitOffset) & mask);
        return 0.f;
    };
    if (kind == Vfx::Trail)
        return {field("zSwitch RopeOrTrail Color Method", 1), field("zSwitch RopeOrTrail Distortion Method", 1),
                field("zSwitch RopeOrTrail Noise Method", 1), 0.f};
    return {field("zSwitch Particle Distortion Method", 1), field("zSwitch Particle Noise Method", 3),
            field("zSwitch Dissolve", 1), kind == Vfx::Lit ? 1.f : 0.f};
}

// One seed's banks: the game's rows the viewer feeds as nothing (no fog,
// helltide or recolor, the scene's depth at the far plane, cb0[2] and cb0[107]
// as the game sets them), the switches by arm, and ours as the viewer packs them.
void VfxRows(f32* b, Vfx kind, u64 seed, f32 exposure, const Vector4f& bits, const VfxLayout& l,
             const std::array<i32, 9>& binding) {
    Rng r(Mix(seed, "vfx arms"));
    const auto pick = [&](std::initializer_list<f32> arms) { return arms.begin()[r.Int(u32(arms.size()))]; };
    const auto flip = [&] { return pick({0.f, 1.f, 0.5f, 0.75f}); };
    Put(b, 0, 2, 1.f, 1.f, 1.f, 1.f);
    Put(b, 0, 107, 1.f, 1.f, 1.f, 0.f);
    Put(b, 0, 46, 1.f, 0.f, 1.f, 0.f);
    Put(b, 0, 47, 1.f, 1.f, 0.f, 0.f);
    Put(b, 0, 49, 1e5f, 1.f, 0.f, 0.f);
    Put(b, 0, 50, 0.f, 0.f, 0.f, 0.f);
    for (u32 row : {55u, 56u, 95u, 96u, 97u, 98u, 99u, 100u, 101u, 108u, 109u, 111u})
        Put(b, 0, row, 0.f, 0.f, 0.f, 0.f);
    Row(b, 1, 74)[0] = 0.f;
    // The alpha tests' thresholds low: the alpha is a product of a few [0, 1] terms.
    Row(b, 1, 71)[3] = r.Unit() * 0.05f;
    const bool lit = kind == Vfx::Lit && (seed & 1) != 0; // cb4[23].w
    if (kind == Vfx::Trail) {
        Row(b, 1, 14)[0] = pick({0.f, 2.f, 1.f});
        Row(b, 1, 25)[2] = pick({0.f, 2.f, 3.f, 4.f, 1.f});
        static constexpr std::pair<u32, u32> kFlips[] = {{14, 3}, {15, 0}, {15, 2}, {14, 1}, {15, 3},
                                                         {14, 2}, {18, 3}, {19, 3}, {20, 3}, {25, 3}};
        for (const auto& [row, lane] : kFlips)
            Row(b, 1, row)[lane] = flip();
        Row(b, 1, 21)[0] = pick({0.f, 1.f, 0.5f, 2.f});
        Row(b, 1, 20)[1] = r.Unit() * 0.1f;
        // The alpha's factors kept positive: random signs leave no pixel.
        static constexpr std::pair<u32, u32> kGains[] = {{11, 1}, {12, 3}, {13, 2}, {19, 0},
                                                         {19, 1}, {19, 2}, {20, 2}, {24, 3}};
        for (const auto& [row, lane] : kGains)
            Row(b, 1, row)[lane] = 0.25f + r.Unit();
    } else {
        Row(b, 1, 13)[3] = pick({0.f, 2.f, 1.f, 3.f});
        Row(b, 1, 24)[1] = pick({0.f, 2.f, 4.f, 1.f, 3.f});
        Row(b, 1, 24)[2] = pick({0.f, 2.f, 1.f});
        static constexpr std::pair<u32, u32> kFlips[] = {{15, 3}, {16, 3}, {18, 3}, {18, 2}, {19, 0},
                                                         {18, 0}, {24, 3}, {24, 0}, {18, 1}};
        for (const auto& [row, lane] : kFlips)
            Row(b, 1, row)[lane] = flip();
        Row(b, 1, 19)[1] = pick({0.f, 1.f, 0.5f, 2.f});
        Row(b, 1, 17)[1] = r.Unit() * 0.1f;
        static constexpr std::pair<u32, u32> kGains[] = {{11, 1}, {12, 3}, {13, 2}, {16, 0}, {16, 1}, {16, 2},
                                                         {17, 2}, {23, 0}, {12, 0}, {15, 1}, {15, 2}};
        for (const auto& [row, lane] : kGains)
            Row(b, 1, row)[lane] = 0.25f + r.Unit();
        // The noises' lerps to white.
        Row(b, 1, 14)[0] = r.Unit();
        Row(b, 1, 14)[1] = r.Unit();
        Put(b, 4, 23, r.Value(), r.Value(), r.Value(), lit ? 1.f : 0.f);
    }

    Put(b, kOurPass, 8, 0.f, 0.f, 0.f, 1.f);
    Put(b, kOurPass, 9, 0.f, 0.f, -1.f, 0.f);
    Put(b, kOurPass, 16, exposure, exposure, exposure, exposure);
    for (u32 j = 0; j < 6; ++j)
        std::memcpy(Row(b, kOurDraw, 29 + j), Row(b, 3, 50 + j), 16);
    Put(b, kOurMaterial, kMatFamily, 0.f, Row(b, 1, 71)[3], 0.f, 0.f);
    if (kind == Vfx::Trail) {
        for (u32 i = 0; i < 16; ++i)
            std::memcpy(Row(b, kOurMaterial, kMatV + i), Row(b, 1, 10 + i), 16);
        Put(b, kOurMaterial, kMatV + 16, bits.x, bits.y, bits.z, bits.w);
    } else {
        for (u32 i = 0; i < 15; ++i)
            std::memcpy(Row(b, kOurMaterial, kMatV + i), Row(b, 1, 10 + i), 16);
        std::memcpy(Row(b, kOurMaterial, kMatV + 15), Row(b, 1, 36), 16);
        std::memcpy(Row(b, kOurMaterial, kMatV + 16), Row(b, 1, 37), 16);
        Put(b, kOurMaterial, kMatV + 17, bits.x, bits.y, bits.z, bits.w);
        Put(b, kOurMaterial, kMatV + 18, lit ? 1.f : 0.f, 0.f, 0.f, 0.f);
    }
    for (u32 k = 0; k < 20; ++k)
        Row(b, kOurMaterial, kMatBinding)[k] = std::bit_cast<f32>(k < 9 ? binding[k] : -1);
    for (u32 k = 0; k < 18; ++k)
        Put(b, kOurMaterial, kMatAbsent + k, 0.f, 0.f, 0.f, 0.f);
    for (u32 k = 0; k < 12; ++k)
        Row(b, kOurLayout, 0)[k] = std::bit_cast<f32>(l.halves[k]);
    Put(b, kOurLayout, 4, std::bit_cast<f32>(l.extra), std::bit_cast<f32>(l.fresnel),
        std::bit_cast<f32>(kind == Vfx::Lit ? 1 : 0), 0.f);
}

} // namespace

// The particle programs (unlit and lit) and the trail's, ours against the
// game's on WARP per permutation: d4_vfx_measure.slang's entries, compiled by
// slangc to HLSL in WDX_D4_VFX_DIR (its header), read the game program's
// interpolants. Eight seeds a permutation, each its own arm of the switches.
TEST_CASE("The particle and trail programs behave like the game's", "[.d4-vfx]") {
    const char* dir = std::getenv("WDX_D4_VFX_DIR");
    if (!dir)
        SKIP("WDX_D4_VFX_DIR is not set");
    if (!Dxc::Get().compiler)
        SKIP("no DXC (dxcompiler.dll)");
    Warp w;
    if (!w.Create(std::getenv("WDX_D4_RETAIL_DEBUG") != nullptr))
        SKIP("no WARP device");
    Session session;
    if (!session.Open())
        SKIP("no Diablo IV install found");
    struct Family {
        const char* shader;
        Vfx kind;
        const char* file;
        const wchar_t* entry;
    };
    const Family families[] = {
        {"vfx_particle_blend_uber_unlit", Vfx::Unlit, "particle.hlsl", L"psMeasureParticle"},
        {"vfx_particle_blend_uber_lit", Vfx::Lit, "particle.hlsl", L"psMeasureParticle"},
        {"vfx_ropeOrTrail_blend_uber_unlit", Vfx::Trail, "trail.hlsl", L"psMeasureTrail"},
    };
    // WDX_D4_VFX_ONLY "<family> <perm> <seed>" narrows the run and prints the
    // first pixel both programs keep.
    char onlyFam[64] = "";
    int onlyPerm = -1, onlySeed = -1;
    if (const char* only = std::getenv("WDX_D4_VFX_ONLY"))
        std::sscanf(only, "%63s %d %d", onlyFam, &onlyPerm, &onlySeed);
    // The game ends with its fog's blend, fog * (1 - T) + colour * T; with no
    // fog that is the colour but for a zero's sign, +0 there and -0 in ours
    // where the colour is -0. That alone passes, counted apart.
    int perms = 0, exact = 0, signsOnly = 0;
    for (const Family& fam : families) {
        if (*onlyFam && std::string_view(fam.shader).find(onlyFam) == std::string_view::npos)
            continue;
        std::ifstream f(std::filesystem::path(dir) / fam.file, std::ios::binary);
        REQUIRE(f);
        const std::string hlsl{std::istreambuf_iterator<char>(f), {}};
        std::string log;
        const std::vector<u8> ours = Dxc::Get().Compile(Renumber(Unslang(hlsl)), L"ps_6_0", {L"-Gis"}, &log, fam.entry);
        INFO(log);
        REQUIRE(!ours.empty());
        const Decl dOurs = DeclOf(ours);
        const auto first = Fetch(*session.game, fam.shader, 0, 1);
        REQUIRE(first);
        for (u32 q = 0; q < first->pass.perms.size(); ++q) {
            if (onlyPerm >= 0 && i32(q) != onlyPerm)
                continue;
            const auto g = Fetch(*session.game, fam.shader, q, 1);
            if (!g || g->bytes.empty())
                continue;
            const sd4::ShaderPerm& perm = first->pass.perms[q];
            ++perms;
            std::string why;
            std::optional<VfxLayout> layout =
                fam.kind == Vfx::Trail ? TrailLayout(w, *session.game, fam.shader, q, perm, &why) : ParticleLayout(perm);
            if (!layout) {
                std::printf("%-34s perm %2u: no layout (%s)\n", fam.shader, q, why.c_str());
                CHECK(layout);
                continue;
            }
            const std::vector<i32>& slots = perm.programs[1].slots;
            std::array<i32, 9> binding;
            for (u32 k = 0; k < 9; ++k) {
                const auto it = std::find(slots.begin(), slots.end(), kVfxSlot[k]);
                binding[k] = it == slots.end() ? -1 : i32(it - slots.begin());
            }
            const auto e = std::find(slots.begin(), slots.end(), 151);
            std::vector<i32> ids(kSamplers, 7);
            std::copy(g->samplers.begin(), g->samplers.end(), ids.begin());
            const i32 ourIds[] = {7, 5, 4, 6, 8};
            std::copy(std::begin(ourIds), std::end(ourIds), ids.begin() + 8);
            const Vector4f bits = VfxBits(first->pass, perm, fam.kind);
            const Decl dGame = DeclOf(g->bytes);
            bool same = true;
            u64 zeroSigns = 0;
            double kept = 0.0, variety = 0.0;
            size_t both = 0; // pixels both programs keep, every seed and arm
            std::string text;
            for (u64 seed = 1; seed <= 8; ++seed) {
                if (onlySeed >= 0 && i32(seed) != onlySeed)
                    continue;
                Rng er(Mix(seed, "exposure"));
                const f32 exposure = std::array{0.0625f, 0.25f, 0.5f, 1.f, 1.5f, 2.f, 3.f}[er.Int(7)];
                Inputs in;
                in.fixRows = [&](f32* banks) { VfxRows(banks, fam.kind, seed, exposure, bits, *layout, binding); };
                if (e != slots.end())
                    in.solid[u32(e - slots.begin())] = exposure;
                in.fixedAttributes["TEXCOORD5"] = {0.f, 0.f, 0.f, 1.f};
                // The particle program's extra is nointerpolation.
                if (fam.kind != Vfx::Trail)
                    in.flatAttributes.insert("TEXCOORD" + std::to_string(layout->extra));
                // COLOR1.w, which the dissolve's edge reads.
                in.unitAttributes.insert(fam.kind == Vfx::Trail ? "TEXCOORD3" : "TEXCOORD2");
                REQUIRE(in.Make(w, seed, {&dGame, &dOurs}, ids, fam.shader));
                for (Arm arm : {Arm::Points, Arm::Quads}) {
                    const auto ra = RunPixel(w, in, g->bytes, arm, &why);
                    const auto rb = ra ? RunPixel(w, in, ours, arm, &why) : std::nullopt;
                    if (!rb) {
                        same = false;
                        text += "seed " + std::to_string(seed) + " did not run: " + why + "\n";
                        break;
                    }
                    const Report rep = Compare(*ra, *rb);
                    zeroSigns += rep.ZeroSigns();
                    if (!rep.ExactButZeroSign()) {
                        same = false;
                        text += "seed " + std::to_string(seed) + (arm == Arm::Points ? " points: " : " quads: ") +
                                rep.Text() + "\n";
                    }
                    if (*onlyFam) {
                        // The first pixel the two tell apart, else the first both keep.
                        const auto& wa = ra->outputs.at("SV_Target0").words;
                        const auto& wb = rb->outputs.at("SV_Target0").words;
                        const auto apart = [&](size_t p) {
                            return ra->kept[p] != rb->kept[p] ||
                                   (ra->kept[p] && !std::equal(&wa[p * 4], &wa[p * 4 + 4], &wb[p * 4]));
                        };
                        size_t first = 0;
                        while (first < ra->kept.size() && !apart(first))
                            ++first;
                        if (first == ra->kept.size())
                            first = 0;
                        for (size_t p = first; p < ra->kept.size(); ++p)
                            if (apart(p) || (ra->kept[p] && rb->kept[p])) {
                                std::printf("pixel %zu (kept %d/%d): game %g %g %g %g, ours %g %g %g %g\n", p,
                                            int(ra->kept[p]), int(rb->kept[p]),
                                            std::bit_cast<f32>(wa[p * 4]), std::bit_cast<f32>(wa[p * 4 + 1]),
                                            std::bit_cast<f32>(wa[p * 4 + 2]), std::bit_cast<f32>(wa[p * 4 + 3]),
                                            std::bit_cast<f32>(wb[p * 4]), std::bit_cast<f32>(wb[p * 4 + 1]),
                                            std::bit_cast<f32>(wb[p * 4 + 2]), std::bit_cast<f32>(wb[p * 4 + 3]));
                                break;
                            }
                    }
                    for (size_t p = 0; p < ra->kept.size(); ++p)
                        both += ra->kept[p] && rb->kept[p];
                    if (arm == Arm::Points) {
                        Check c;
                        Spread(*ra, c);
                        kept += double(std::count(ra->kept.begin(), ra->kept.end(), 1)) / double(ra->kept.size()) / 8.0;
                        variety += c.variety / 8.0;
                    }
                }
            }
            exact += same;
            signsOnly += same && zeroSigns;
            const std::string verdict =
                !same ? "DIFFERS" : zeroSigns ? "exact but the sign of zero in " + std::to_string(zeroSigns) : "exact";
            std::printf("%-34s perm %2u: %s (%.0f%% kept, %zu pixels by both, %.0f%% distinct)\n%s", fam.shader, q,
                        verdict.c_str(), 100.0 * kept, both, 100.0 * variety, text.c_str());
            std::fflush(stdout);
            INFO(fam.shader << " perm " << q << "\n" << text);
            CHECK(same);
        }
    }
    std::printf("%d of %d permutations exact, %d of them but the sign of zero\n", exact, perms, signsOnly);
    CHECK(perms > 0);
}
