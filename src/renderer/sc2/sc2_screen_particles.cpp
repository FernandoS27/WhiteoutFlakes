#include "sc2_screen_particles.h"

#include <bit>
#include <cmath>

namespace whiteout::flakes::renderer::sc2 {

namespace {

using Mat4 = f32[4][4];

// Mat4Multiply (0x100D73DF0): out = a * b, row-major, each row summed as
// (a3*b3 + a2*b2) + (a1*b1 + a0*b0).
void Multiply(Mat4& out, const Mat4& a, const Mat4& b) {
    Mat4 r;
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j)
            r[i][j] = (a[i][3] * b[3][j] + a[i][2] * b[2][j]) + (a[i][1] * b[1][j] + a[i][0] * b[0][j]);
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j)
            out[i][j] = r[i][j];
}

// All of @p a's lanes below @p b's, written as the game's !(a >= b) so a NaN
// lane passes as it does there.
bool AllBelow(const f32* a, const f32* b, int n) {
    for (int k = 0; k < n; ++k)
        if (a[k] >= b[k])
            return false;
    return true;
}
bool AllAbove(const f32* a, const f32* b, int n) {
    for (int k = 0; k < n; ++k)
        if (a[k] <= b[k])
            return false;
    return true;
}

} // namespace

f32 Sc2ScreenThreshold(f32 alphaThreshold) {
    // 0x3B808081 (1/255) and 0x3A83126F (0.001).
    return alphaThreshold == 0.0f ? std::bit_cast<f32>(0x3A83126Fu)
                                  : alphaThreshold * std::bit_cast<f32>(0x3B808081u);
}

void Sc2ScreenTextureTransform(const Vector2f& offset, const Vector3f& angle, const Vector2f& tiling,
                               f32 out[2][4]) {
    Mat4 m = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}, {-0.5f - offset.x, -0.5f - offset.y, -0.5f, 1}};
    if (angle.x != 0.0f) {
        const f32 s = std::sin(angle.x), c = std::cos(angle.x);
        const Mat4 r = {{1, 0, 0, 0}, {0, c, s, 0}, {0, -s, c, 0}, {0, 0, 0, 1}};
        Multiply(m, m, r);
    }
    if (angle.y != 0.0f) {
        const f32 s = std::sin(angle.y), c = std::cos(angle.y);
        const Mat4 r = {{c, 0, -s, 0}, {0, 1, 0, 0}, {s, 0, c, 0}, {0, 0, 0, 1}};
        Multiply(m, m, r);
    }
    if (angle.z != 0.0f) {
        const f32 s = std::sin(angle.z), c = std::cos(angle.z);
        const Mat4 r = {{c, s, 0, 0}, {-s, c, 0, 0}, {0, 0, 1, 0}, {0, 0, 0, 1}};
        Multiply(m, m, r);
    }
    for (int i = 0; i < 4; ++i) {
        m[i][0] *= tiling.x;
        m[i][1] *= tiling.y;
    }
    m[3][0] += 0.5f;
    m[3][1] += 0.5f;
    m[3][2] += 0.5f;
    // The composite's 2x4 is the matrix's first two columns (sub_102972E80).
    for (int r = 0; r < 2; ++r)
        for (int k = 0; k < 4; ++k)
            out[r][k] = m[k][r];
}

bool Sc2ScreenJoinsTextureRun(const Sc2ScreenItem& prev, const Sc2ScreenItem& next) {
    if (prev.texture != next.texture)
        return false;
    const f32 po[2] = {prev.uvOffset.x, prev.uvOffset.y}, no[2] = {next.uvOffset.x, next.uvOffset.y};
    const f32 pa[3] = {prev.uvAngle.x, prev.uvAngle.y, prev.uvAngle.z};
    const f32 na[3] = {next.uvAngle.x, next.uvAngle.y, next.uvAngle.z};
    const f32 pt[2] = {prev.uvTiling.x, prev.uvTiling.y}, nt[2] = {next.uvTiling.x, next.uvTiling.y};
    if (AllBelow(po, no, 2) || AllAbove(po, no, 2) || AllBelow(pa, na, 3) || AllAbove(pa, na, 3) ||
        AllBelow(pt, nt, 2) || AllAbove(pt, nt, 2))
        return true;
    return Sc2ScreenThreshold(prev.alphaThreshold) == Sc2ScreenThreshold(next.alphaThreshold) &&
           prev.lit == next.lit;
}

std::vector<Sc2ScreenRun> Sc2ThresholdRuns(std::span<const Sc2ScreenItem> items) {
    std::vector<Sc2ScreenRun> runs;
    for (u32 i = 0; i < items.size(); ++i) {
        const f32 threshold = Sc2ScreenThreshold(items[i].alphaThreshold);
        if (!runs.empty() && runs.back().threshold == threshold && runs.back().lit == items[i].lit) {
            ++runs.back().count;
            continue;
        }
        Sc2ScreenRun r;
        r.first = i;
        r.count = 1;
        r.threshold = threshold;
        r.lit = items[i].lit;
        runs.push_back(r);
    }
    return runs;
}

std::vector<Sc2ScreenRun> Sc2TextureRuns(std::span<const Sc2ScreenItem> items) {
    std::vector<Sc2ScreenRun> runs;
    const auto open = [&](u32 i) {
        Sc2ScreenRun r;
        r.first = i;
        r.count = 1;
        r.threshold = Sc2ScreenThreshold(items[i].alphaThreshold);
        r.textureItem = i;
        Sc2ScreenTextureTransform(items[i].uvOffset, items[i].uvAngle, items[i].uvTiling, r.transform);
        runs.push_back(r);
    };
    for (u32 i = 0; i < items.size(); ++i) {
        if (i == 0 || !Sc2ScreenJoinsTextureRun(items[i - 1], items[i]))
            open(i);
        else
            ++runs.back().count;
    }
    if (!runs.empty()) {
        // The flush after the loop, not the one inside it (sub_102972E80).
        Sc2ScreenRun& last = runs.back();
        const Sc2ScreenItem& tail = items.back();
        last.threshold = Sc2ScreenThreshold(tail.alphaThreshold);
        last.lit = tail.lit;
        last.textureItem = static_cast<u32>(items.size() - 1);
        last.wrap = true;
    }
    return runs;
}

} // namespace whiteout::flakes::renderer::sc2
