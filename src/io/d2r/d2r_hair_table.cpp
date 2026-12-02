#include "io/d2r/d2r_hair_table.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <thread>

namespace whiteout::flakes::io {

namespace {

constexpr u32 kDdsHeaderBytes = 128;
constexpr u32 kFourCcA16B16G16R16F = 113;

/// One mip of the volume, sampled as the game's s5 does: trilinear within the
/// mip, every axis wrapping (the mip program offsets its azimuth by +1).
struct Volume {
    const f32* texels = nullptr;
    u32 n = 0;

    void Sample(f32 u, f32 v, f32 w, f32 out[4]) const {
        u32 i[2], j[2], k[2];
        f32 fu, fv, fw;
        Axis(u, i, fu);
        Axis(v, j, fv);
        Axis(w, k, fw);
        for (int c = 0; c < 4; ++c)
            out[c] = 0.0f;
        for (int dz = 0; dz < 2; ++dz) {
            const f32 wz = dz ? fw : 1.0f - fw;
            for (int dy = 0; dy < 2; ++dy) {
                const f32 wy = wz * (dy ? fv : 1.0f - fv);
                const f32* row = texels + (static_cast<usize>(k[dz]) * n + j[dy]) * n * 4;
                for (int dx = 0; dx < 2; ++dx) {
                    const f32 wx = wy * (dx ? fu : 1.0f - fu);
                    const f32* t = row + static_cast<usize>(i[dx]) * 4;
                    for (int c = 0; c < 4; ++c)
                        out[c] += wx * t[c];
                }
            }
        }
    }

private:
    void Axis(f32 coord, u32 (&index)[2], f32& frac) const {
        const f32 t = coord * static_cast<f32>(n) - 0.5f;
        const f32 lower = std::floor(t);
        frac = t - lower;
        const i32 size = static_cast<i32>(n);
        const i32 i0 = ((static_cast<i32>(lower) % size) + size) % size;
        index[0] = static_cast<u32>(i0);
        index[1] = static_cast<u32>((i0 + 1) % size);
    }
};

template <class Fn>
void ParallelFor(u32 count, Fn&& fn) {
    const u32 threads = std::clamp(std::thread::hardware_concurrency(), 1u, std::min(count, 8u));
    std::vector<std::thread> pool;
    pool.reserve(threads);
    for (u32 t = 0; t < threads; ++t)
        pool.emplace_back([&, t] {
            for (u32 i = t; i < count; i += threads)
                fn(i);
        });
    for (std::thread& th : pool)
        th.join();
}

/// `cs_generate_hair_mips_c`, for the mip below @p src: at each texel p, the
/// average over every (a, c) of the source mip of
///   src(a / n, p.y, c / n) . base(p.x - a / n + 1, 1 - c / n, p.z),
/// rgb as (src.rgb + src.a) * base.rgb and alpha as src.a * base.a, then
/// lerp(average, base(p), keep).
void BuildMip(const Volume& base, const Volume& src, f32 keep, std::vector<f32>& out) {
    const u32 ns = src.n;
    const u32 no = ns / 2;
    out.assign(static_cast<usize>(no) * no * no * 4, 0.0f);
    const f32 inv = 1.0f / static_cast<f32>(ns);
    auto centre = [&](u32 i) { return (static_cast<f32>(i) + 0.5f) / static_cast<f32>(no); };

    // The source's side depends on the output's y alone: [oy][c][a], its rgb
    // already carrying the alpha the program adds to it.
    const usize plane = static_cast<usize>(ns) * ns;
    std::vector<f32> srcRgb(no * plane * 3), srcA(no * plane);
    for (u32 oy = 0; oy < no; ++oy)
        for (u32 c = 0; c < ns; ++c)
            for (u32 a = 0; a < ns; ++a) {
                f32 s[4];
                src.Sample(static_cast<f32>(a) * inv, centre(oy), static_cast<f32>(c) * inv, s);
                const usize at = oy * plane + static_cast<usize>(c) * ns + a;
                for (int ch = 0; ch < 3; ++ch)
                    srcRgb[at * 3 + ch] = s[ch] + s[3];
                srcA[at] = s[3];
            }

    ParallelFor(no, [&](u32 oz) {
        // mip 0's side, for this z: [c][ox][a].
        std::vector<f32> baseRgb(static_cast<usize>(no) * plane * 3), baseA(static_cast<usize>(no) * plane);
        for (u32 c = 0; c < ns; ++c)
            for (u32 ox = 0; ox < no; ++ox)
                for (u32 a = 0; a < ns; ++a) {
                    f32 s[4];
                    base.Sample(centre(ox) - static_cast<f32>(a) * inv + 1.0f, 1.0f - static_cast<f32>(c) * inv,
                                centre(oz), s);
                    const usize at = (static_cast<usize>(c) * no + ox) * ns + a;
                    for (int ch = 0; ch < 3; ++ch)
                        baseRgb[at * 3 + ch] = s[ch];
                    baseA[at] = s[3];
                }
        for (u32 oy = 0; oy < no; ++oy)
            for (u32 ox = 0; ox < no; ++ox) {
                f64 acc[4] = {0.0, 0.0, 0.0, 0.0};
                for (u32 c = 0; c < ns; ++c) {
                    const usize s0 = oy * plane + static_cast<usize>(c) * ns;
                    const usize b0 = (static_cast<usize>(c) * no + ox) * ns;
                    f32 row[4] = {0.0f, 0.0f, 0.0f, 0.0f};
                    for (u32 a = 0; a < ns; ++a) {
                        for (int ch = 0; ch < 3; ++ch)
                            row[ch] += srcRgb[(s0 + a) * 3 + ch] * baseRgb[(b0 + a) * 3 + ch];
                        row[3] += srcA[s0 + a] * baseA[b0 + a];
                    }
                    for (int ch = 0; ch < 4; ++ch)
                        acc[ch] += row[ch];
                }
                f32 here[4];
                base.Sample(centre(ox), centre(oy), centre(oz), here);
                f32* o = &out[((static_cast<usize>(oz) * no + oy) * no + ox) * 4];
                for (int ch = 0; ch < 4; ++ch) {
                    const f32 average = static_cast<f32>(acc[ch]) * inv * inv;
                    o[ch] = average + keep * (here[ch] - average);
                }
            }
    });
}

} // namespace

std::shared_ptr<const D2rHairTable> BuildD2rHairTable(std::span<const u8> dds, f32 selfShadowing,
                                                      std::string* error) {
    auto fail = [&](const char* why) -> std::shared_ptr<const D2rHairTable> {
        if (error)
            *error = why;
        return nullptr;
    };
    constexpr u32 n = D2rHairTable::kSize;
    constexpr usize texels = static_cast<usize>(n) * n * n;
    if (dds.size() < kDdsHeaderBytes + texels * 8 || std::memcmp(dds.data(), "DDS ", 4) != 0)
        return fail("not a 64^3 DDS volume");
    auto field = [&](usize offset) {
        u32 v = 0;
        std::memcpy(&v, dds.data() + offset, sizeof(v));
        return v;
    };
    // Height, width and depth at 12, 16 and 24; the pixel format's FourCC at 84.
    if (field(12) != n || field(16) != n || field(24) != n || field(84) != kFourCcA16B16G16R16F)
        return fail("not a 64^3 A16B16G16R16F volume");

    auto table = std::make_shared<D2rHairTable>();
    std::vector<f32>& top = table->mips[0];
    top.resize(texels * 4);
    for (usize i = 0; i < top.size(); ++i) {
        u16 h = 0;
        std::memcpy(&h, dds.data() + kDdsHeaderBytes + i * 2, sizeof(h));
        top[i] = f16::from_raw(h).to_float();
    }
    const f32 keep = std::exp(-0.5f * selfShadowing);
    const Volume base{top.data(), n};
    for (u32 m = 1; m < D2rHairTable::kMips; ++m) {
        const Volume src{table->mips[m - 1].data(), D2rHairTable::SizeOf(m - 1)};
        BuildMip(base, src, keep, table->mips[m]);
    }
    return table;
}

std::vector<u16> D2rHairTableLayers(const D2rHairTable& table) {
    constexpr u32 layers = D2rHairTable::kSize;
    usize perLayer = 0;
    for (u32 m = 0; m < D2rHairTable::kMips; ++m)
        perLayer += static_cast<usize>(D2rHairTable::SizeOf(m)) * D2rHairTable::SizeOf(m) * 4;
    std::vector<u16> out(perLayer * layers, 0);
    usize at = 0;
    for (u32 z = 0; z < layers; ++z)
        for (u32 m = 0; m < D2rHairTable::kMips; ++m) {
            const u32 n = D2rHairTable::SizeOf(m);
            const usize slice = static_cast<usize>(n) * n * 4;
            if (z < n && table.mips[m].size() >= slice * n)
                for (usize i = 0; i < slice; ++i)
                    out[at + i] = f16::from_float(table.mips[m][z * slice + i]).raw;
            at += slice;
        }
    return out;
}

} // namespace whiteout::flakes::io
