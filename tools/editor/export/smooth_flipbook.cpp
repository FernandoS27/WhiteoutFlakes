#include "smooth_flipbook.h"

#include <whiteout/models/wem/anim/channel.h>
#include <whiteout/models/wem/model.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>

namespace whiteout::flakes::smooth_flipbook {

namespace wem = ::whiteout::models::wem;

namespace {

using Rgba = std::array<f32, 4>;

/// A flipbook this far off the moving picture (RMS, of the picture's own
/// strength) is close enough: twelve held frames a second are about twice as
/// far off a scrolling wisp...
constexpr f64 kTolerance = 0.13;
/// ...unless the held flipbook would be closer yet, down to what nobody sees.
constexpr f64 kInvisible = 0.02;
constexpr u32 kFewestFrames = 4;
constexpr std::array<f32, 3> kShares{1.0f, 0.5f, 0.25f};
/// A frame slides over no more than this share of its layout's sides: past it
/// the margins would cost more than the frames they save.
constexpr f32 kMostSlide = 0.125f;
constexpr std::size_t kPoints = 1000;
/// Steps the playback is compared in, and where in each.
constexpr u32 kSteps = 6;
constexpr std::array<f32, 4> kWithin{0.125f, 0.375f, 0.625f, 0.875f};
/// What a smaller frame loses is measured over tiles of this side, all but a
/// border of them, on about this many texels.
constexpr u32 kTile = 32;
constexpr u32 kTileBorder = 4;
constexpr std::size_t kTileTexels = 1u << 17;

/// A texel of the layout, and how each set's UVs run through it.
struct Point {
    std::vector<Vector2f> uv;
    std::vector<Vector2f> alongX; ///< per texel across
    std::vector<Vector2f> alongY; ///< per texel down
};

std::vector<Point> PointsOf(const card_atlas::Layout& layout) {
    const std::size_t covered =
        static_cast<std::size_t>(std::count(layout.covered.begin(), layout.covered.end(), u8{1}));
    const std::size_t stride = std::max<std::size_t>(covered / kPoints, 1);
    std::vector<Point> out;
    std::size_t seen = 0;
    for (u32 y = 0; y < layout.height; ++y) {
        for (u32 x = 0; x < layout.width; ++x) {
            const std::size_t at = static_cast<std::size_t>(y) * layout.width + x;
            // The offset walks with the row, so a stride that divides the width
            // does not take a column.
            if (!layout.covered[at] || (seen++ + y) % stride != 0) {
                continue;
            }
            const auto slope = [&](bool has, std::size_t next, const std::vector<Vector2f>& uv, f32 sign) {
                return has && layout.covered[next]
                           ? Vector2f{(uv[next].x - uv[at].x) * sign, (uv[next].y - uv[at].y) * sign}
                           : Vector2f{0.0f, 0.0f};
            };
            Point point;
            for (const std::vector<Vector2f>& uv : layout.texelUv) {
                point.uv.push_back(uv[at]);
                const bool right = x + 1 < layout.width && layout.covered[at + 1];
                const bool below = y + 1 < layout.height && layout.covered[at + layout.width];
                point.alongX.push_back(right ? slope(true, at + 1, uv, 1.0f) : slope(x > 0, at - 1, uv, -1.0f));
                point.alongY.push_back(below ? slope(true, at + layout.width, uv, 1.0f)
                                             : slope(y > 0, at - layout.width, uv, -1.0f));
            }
            out.push_back(std::move(point));
        }
    }
    return out;
}

f32 Median(std::vector<f32>& values) {
    if (values.empty()) {
        return 0.0f;
    }
    const auto middle = values.begin() + static_cast<std::ptrdiff_t>(values.size() / 2);
    std::nth_element(values.begin(), middle, values.end());
    return *middle;
}

/// How far over the layout a stage's texture moves in a second, as the median
/// over the points and a few times: a loop's jump back is an outlier, and cards
/// that disagree leave a drift the playback then shows to be useless.
Vector2f DriftOf(const std::vector<Point>& points, const Picture& picture, const Picture::Stage& stage) {
    constexpr u32 kTimes = 8;
    const f32 h = picture.cycle / 512.0f;
    std::vector<f32> x;
    std::vector<f32> y;
    for (std::size_t p = 0; p < points.size(); p += 4) {
        const Point& point = points[p];
        const Vector2f& uv = point.uv[stage.set];
        const Vector2f& dx = point.alongX[stage.set];
        const Vector2f& dy = point.alongY[stage.set];
        for (u32 k = 0; k < kTimes; ++k) {
            const f32 t = picture.cycle * (static_cast<f32>(k) + 0.37f) / kTimes;
            const Vector2f here = stage.at(uv, t);
            const Vector2f right = stage.at({uv.x + dx.x, uv.y + dx.y}, t);
            const Vector2f below = stage.at({uv.x + dy.x, uv.y + dy.y}, t);
            const Vector2f before = stage.at(uv, t - h);
            const Vector2f after = stage.at(uv, t + h);
            const f32 a = right.x - here.x, b = below.x - here.x;
            const f32 c = right.y - here.y, d = below.y - here.y;
            const f32 det = a * d - b * c;
            if (std::abs(det) < 1e-12f) {
                continue;
            }
            const f32 u = (after.x - before.x) / (2.0f * h);
            const f32 v = (after.y - before.y) / (2.0f * h);
            x.push_back((d * u - b * v) / det);
            y.push_back((a * v - c * u) / det);
        }
    }
    return {Median(x), Median(y)};
}

Vector2f DriftOver(const std::vector<Point>& points, const Picture& picture, u32 follows) {
    if (follows < picture.moving.size()) {
        return DriftOf(points, picture, picture.moving[follows]);
    }
    Vector2f mean{0.0f, 0.0f};
    for (const Picture::Stage& stage : picture.moving) {
        const Vector2f one = DriftOf(points, picture, stage);
        mean.x += one.x / static_cast<f32>(picture.moving.size());
        mean.y += one.y / static_cast<f32>(picture.moving.size());
    }
    return mean;
}

/// A pass's weight @p x of the way from its zero to its peak.
f32 WeightAt(f32 x, f32 halfway) {
    return x < 0.5f ? 2.0f * x * halfway : halfway + (2.0f * x - 1.0f) * (1.0f - halfway);
}

/// The picture played back at the points, against itself.
class Playback {
public:
    Playback(const std::vector<Point>& points, const Picture& picture) : points_(points), picture_(picture) {}

    /// The picture at @p point slid @p by texels on, at @p t, as it reaches the
    /// screen: colour times alpha, and the alpha.
    Rgba shown(const Point& point, Vector2f by, f32 t) {
        uv_.resize(point.uv.size());
        for (std::size_t s = 0; s < uv_.size(); ++s) {
            uv_[s] = {point.uv[s].x + point.alongX[s].x * by.x + point.alongY[s].x * by.y,
                      point.uv[s].y + point.alongX[s].y * by.x + point.alongY[s].y * by.y};
        }
        const f32 cycle = picture_.cycle;
        const Rgba v = picture_.shade(uv_, t - std::floor(t / cycle) * cycle);
        return {v[0] * v[3], v[1] * v[3], v[2] * v[3], v[3]};
    }

    /// RMS difference over the points and through the cycle of what
    /// @p play(point, frame, x) shows, @p x of the way from frame @p frame's
    /// instant to the next one's, of the picture's own strength.
    template <class Play>
    f64 error(u32 frames, Play&& play) {
        const f32 step = picture_.cycle / static_cast<f32>(frames);
        const u32 steps = std::min(frames, kSteps);
        f64 off = 0.0;
        f64 strength = 0.0;
        for (u32 k = 0; k < steps; ++k) {
            const u32 frame = (2 * k + 1) * frames / (2 * steps);
            for (const f32 x : kWithin) {
                for (const Point& point : points_) {
                    const Rgba truth = shown(point, {0.0f, 0.0f}, (static_cast<f32>(frame) + x) * step);
                    const Rgba got = play(point, frame, x);
                    for (int c = 0; c < (picture_.adds ? 3 : 4); ++c) {
                        off += static_cast<f64>(got[c] - truth[c]) * (got[c] - truth[c]);
                        strength += static_cast<f64>(truth[c]) * truth[c];
                    }
                }
            }
        }
        return strength > 0.0 ? std::sqrt(off / strength) : 0.0;
    }

    f64 held(u32 frames) {
        const f32 step = picture_.cycle / static_cast<f32>(frames);
        return error(frames, [&](const Point& point, u32 frame, f32 x) {
            const u32 on = x < 0.5f ? frame : frame + 1;
            return shown(point, {0.0f, 0.0f}, static_cast<f32>(on) * step);
        });
    }

    f64 faded(u32 frames, Vector2f drift, f32 halfway) {
        const f32 step = picture_.cycle / static_cast<f32>(frames);
        return error(frames, [&](const Point& point, u32 frame, f32 x) {
            const f32 on = x * step;
            const f32 back = (x - 1.0f) * step;
            const Rgba a = shown(point, {drift.x * on, drift.y * on}, static_cast<f32>(frame) * step);
            const Rgba b = shown(point, {drift.x * back, drift.y * back}, static_cast<f32>(frame + 1) * step);
            const f32 wa = WeightAt(1.0f - x, halfway);
            const f32 wb = WeightAt(x, halfway);
            // The odd frames' pass is drawn second.
            const bool aOver = frame % 2 == 1;
            const Rgba& under = aOver ? b : a;
            const Rgba& over = aOver ? a : b;
            const f32 wu = aOver ? wb : wa;
            const f32 wo = aOver ? wa : wb;
            const f32 through = picture_.adds ? 1.0f : 1.0f - over[3] * wo;
            Rgba out;
            for (int c = 0; c < 4; ++c) {
                out[c] = over[c] * wo + through * under[c] * wu;
            }
            return out;
        });
    }

    /// The alpha most of what shows has.
    f32 usualAlpha() {
        f64 sum = 0.0;
        f64 squares = 0.0;
        for (const f32 phase : {0.0f, 0.37f, 0.71f}) {
            for (const Point& point : points_) {
                const f64 a = shown(point, {0.0f, 0.0f}, phase * picture_.cycle)[3];
                sum += a;
                squares += a * a;
            }
        }
        return sum > 0.0 ? static_cast<f32>(squares / sum) : 0.0f;
    }

private:
    const std::vector<Point>& points_;
    const Picture& picture_;
    std::vector<Vector2f> uv_;
};

/// What each of `kShares` loses of the picture, of its strength: a frame
/// averaged down and read back between its texels, against the frame.
std::array<f64, kShares.size()> ShareErrors(const card_atlas::Layout& layout, const Picture& picture) {
    struct Texel {
        Rgba shown{};
        bool covered = false;
    };
    std::vector<std::pair<u32, u32>> tiles;
    for (u32 y = 0; y + kTile <= layout.height; y += kTile) {
        for (u32 x = 0; x + kTile <= layout.width; x += kTile) {
            bool any = false;
            for (u32 k = 0; k < kTile * kTile && !any; k += 5) {
                any = layout.covered[static_cast<std::size_t>(y + k / kTile) * layout.width + x + k % kTile] != 0;
            }
            if (any) {
                tiles.emplace_back(x, y);
            }
        }
    }
    std::array<f64, kShares.size()> off{};
    f64 strength = 0.0;
    const std::size_t stride = std::max<std::size_t>(tiles.size() * kTile * kTile / kTileTexels, 1);
    const int lanes = picture.adds ? 3 : 4;
    std::vector<Texel> tile(kTile * kTile);
    std::vector<Vector2f> uv(layout.texelUv.size());
    for (std::size_t n = 0; n < tiles.size(); n += stride) {
        // Each tile at an instant of its own: the frames differ less than the tiles.
        const f32 t = picture.cycle * static_cast<f32>(n % 7) / 7.0f;
        for (u32 k = 0; k < kTile * kTile; ++k) {
            const std::size_t at = static_cast<std::size_t>(tiles[n].second + k / kTile) * layout.width +
                                   tiles[n].first + k % kTile;
            tile[k].covered = layout.covered[at] != 0;
            if (!tile[k].covered) {
                continue;
            }
            for (std::size_t s = 0; s < uv.size(); ++s) {
                uv[s] = layout.texelUv[s][at];
            }
            const Rgba v = picture.shade(uv, t);
            tile[k].shown = {v[0] * v[3], v[1] * v[3], v[2] * v[3], v[3]};
        }
        for (std::size_t share = 0; share < kShares.size(); ++share) {
            const u32 block = 1u << share;
            const u32 side = kTile / block;
            std::vector<Rgba> mean(static_cast<std::size_t>(side) * side, Rgba{});
            std::vector<f32> count(mean.size(), 0.0f);
            for (u32 k = 0; k < kTile * kTile; ++k) {
                if (tile[k].covered) {
                    const std::size_t to = static_cast<std::size_t>(k / kTile / block) * side + k % kTile / block;
                    for (int c = 0; c < 4; ++c) {
                        mean[to][c] += tile[k].shown[c];
                    }
                    count[to] += 1.0f;
                }
            }
            for (u32 y = kTileBorder; y < kTile - kTileBorder; ++y) {
                for (u32 x = kTileBorder; x < kTile - kTileBorder; ++x) {
                    const Texel& texel = tile[y * kTile + x];
                    if (!texel.covered) {
                        continue;
                    }
                    const f32 bx = (static_cast<f32>(x) + 0.5f) / static_cast<f32>(block) - 0.5f;
                    const f32 by = (static_cast<f32>(y) + 0.5f) / static_cast<f32>(block) - 0.5f;
                    const u32 x0 = static_cast<u32>(bx);
                    const u32 y0 = static_cast<u32>(by);
                    Rgba read{};
                    f32 total = 0.0f;
                    for (u32 j = 0; j < 4; ++j) {
                        const u32 cx = std::min(x0 + j % 2, side - 1);
                        const u32 cy = std::min(y0 + j / 2, side - 1);
                        const std::size_t from = static_cast<std::size_t>(cy) * side + cx;
                        const f32 wx = j % 2 ? bx - static_cast<f32>(x0) : 1.0f - bx + static_cast<f32>(x0);
                        const f32 wy = j / 2 ? by - static_cast<f32>(y0) : 1.0f - by + static_cast<f32>(y0);
                        if (count[from] > 0.0f) {
                            for (int c = 0; c < 4; ++c) {
                                read[c] += wx * wy * mean[from][c] / count[from];
                            }
                            total += wx * wy;
                        }
                    }
                    for (int c = 0; c < lanes; ++c) {
                        const f64 d = (total > 0.0f ? read[c] / total : 0.0f) - texel.shown[c];
                        off[share] += d * d;
                        if (share == 0) {
                            strength += static_cast<f64>(texel.shown[c]) * texel.shown[c];
                        }
                    }
                }
            }
        }
    }
    for (f64& v : off) {
        v = strength > 0.0 ? std::sqrt(v / strength) : 0.0;
    }
    return off;
}

/// Whether every key of @p channel, in every clip that has one, is one value
/// every animation shows, and which: a clip without a key shows 1.
std::optional<f32> Constant(const wem::Document& document, u32 model, const wem::AnimChannel& channel) {
    std::optional<f32> value;
    bool everywhere = true;
    for (const wem::Clip& clip : document.clips) {
        if (clip.model != model) {
            continue;
        }
        bool keyed = false;
        for (const wem::SubTrackContainer& container : clip.containers) {
            const wem::SubTrack* track = container.find(channel.id);
            if (track == nullptr || track->keyCount() == 0) {
                continue;
            }
            if (!track->wellSized(channel.valueType)) {
                return std::nullopt;
            }
            keyed = true;
            const auto* values = reinterpret_cast<const f32*>(track->values.data());
            const std::size_t stride = wem::ValuesPerKey(track->interp);
            for (std::size_t k = 0; k < track->keyCount(); ++k) {
                if (value && std::abs(*value - values[k * stride]) > 1e-4f) {
                    return std::nullopt;
                }
                value = value.value_or(values[k * stride]);
            }
        }
        everywhere = everywhere && (keyed || wem::hasFlag(clip.flags, wem::ClipFlags::WorldClocked));
    }
    if (value && !everywhere && std::abs(*value - 1.0f) > 1e-4f) {
        return std::nullopt;
    }
    return value.value_or(1.0f);
}

} // namespace

Vector2f Drift(const card_atlas::Layout& layout, const Picture& picture, u32 follows) {
    return DriftOver(PointsOf(layout), picture, follows);
}

std::optional<Plan> Choose(const card_atlas::Layout& reference, const Picture& picture,
                           const Limits& limits) {
    const std::vector<Point> points = PointsOf(reference);
    if (points.empty() || limits.held < 2 || picture.cycle <= 0.0f) {
        return std::nullopt;
    }
    Playback playback(points, picture);
    const f64 held = playback.held(limits.held);
    const f64 target = std::max(std::min(kTolerance, held), kInvisible);
    // Two passes over a scene let more of it through half way than either
    // frame does alone, unless they weigh more there: as much more as leaves
    // the usual alpha what it was.
    f32 halfway = 0.5f;
    if (!picture.adds) {
        const f32 alpha = std::clamp(playback.usualAlpha(), 0.01f, 0.98f);
        halfway = (1.0f - std::sqrt(1.0f - alpha)) / alpha;
    }

    // What to slide with, told at the held flipbook's rate.
    std::optional<u32> follows;
    Vector2f drift{0.0f, 0.0f};
    f64 least = playback.faded(limits.held, drift, halfway);
    const u32 stages = static_cast<u32>(picture.moving.size());
    for (u32 f = 0; f < stages + (stages > 1 ? 1u : 0u); ++f) {
        const Vector2f one = DriftOver(points, picture, f);
        const f64 error = playback.faded(limits.held, one, halfway);
        if (error < 0.95 * least) {
            least = error;
            drift = one;
            follows = f;
        }
    }

    const std::array<f64, kShares.size()> lost = ShareErrors(reference, picture);
    const f64 area = static_cast<f64>(reference.width) * reference.height;
    std::optional<Plan> best;
    f64 bestCost = 0.0;
    bool bestMeets = false;
    for (u32 frames = kFewestFrames; frames <= limits.maxFrames; frames *= 2) {
        const f32 step = picture.cycle / static_cast<f32>(frames);
        const f32 slideX = std::abs(drift.x) * step;
        const f32 slideY = std::abs(drift.y) * step;
        const bool slides = follows && slideX <= kMostSlide * static_cast<f32>(reference.width) &&
                            slideY <= kMostSlide * static_cast<f32>(reference.height);
        const f64 moves = playback.faded(frames, slides ? drift : Vector2f{0.0f, 0.0f}, halfway);
        for (std::size_t s = 0; s < kShares.size(); ++s) {
            const f32 share = kShares[s];
            const f64 cost = static_cast<f64>(frames) * share * share;
            if ((s > 0 && limits.scale * share < limits.minScale) ||
                cost * area > static_cast<f64>(limits.texels)) {
                continue;
            }
            const f64 error = std::hypot(moves, lost[s]);
            const bool meets = error <= target;
            if (!meets && frames < limits.minFrames) {
                continue;
            }
            const bool better = !best || (meets != bestMeets ? meets
                                          : meets            ? cost < bestCost ||
                                                        (cost == bestCost && error < best->error)
                                                             : error < best->error);
            if (!better) {
                continue;
            }
            Plan plan;
            plan.frames = frames;
            plan.share = share;
            if (slides) {
                plan.follows = follows;
                plan.marginX = static_cast<u32>(std::ceil(slideX * share));
                plan.marginY = static_cast<u32>(std::ceil(slideY * share));
            }
            plan.halfway = halfway;
            plan.error = static_cast<f32>(error);
            plan.close = meets;
            best = plan;
            bestCost = cost;
            bestMeets = meets;
        }
    }
    return best;
}

PassKeys KeysOf(u32 pass, const Grid& grid, std::optional<Vector2f> drift, f32 halfway, f32 strength) {
    PassKeys out;
    const u32 steps = grid.frames * grid.repeats;
    const f32 step = grid.period / static_cast<f32>(steps);
    // Frame k's instant, the one it was baked at, is the middle of its step.
    const auto instant = [&](i32 k) { return (static_cast<f32>(k) + 0.5f) * step; };
    for (u32 k = 0; k <= steps; ++k) {
        out.weightTimes.push_back(k == steps ? grid.period : static_cast<f32>(k) * step);
        out.weights.push_back(halfway * strength);
        if (k < steps) {
            out.weightTimes.push_back(instant(static_cast<i32>(k)));
            out.weights.push_back(k % 2 == pass ? strength : 0.0f);
        }
    }

    // Each frame from the instant before it to the one after, both of which
    // the other pass has to itself.
    constexpr f32 kKeyApart = 0.001f; // a Warcraft III key's millisecond
    for (i32 k = pass == 0 ? 0 : -1; k <= static_cast<i32>(steps); k += 2) {
        const f32 from = std::max(instant(k - 1), 0.0f);
        const f32 to = std::min(instant(k + 1), grid.period);
        if (to <= from) {
            continue;
        }
        const u32 frame = static_cast<u32>(k + static_cast<i32>(steps)) % grid.frames;
        const u32 cell = frame % grid.perSheet;
        const auto at = [&](f32 t) {
            const Vector2f slid = drift ? Vector2f{drift->x * (t - instant(k)), drift->y * (t - instant(k))}
                                        : Vector2f{0.0f, 0.0f};
            return Vector3f{static_cast<f32>(cell % grid.columns) / static_cast<f32>(grid.columns) + slid.x,
                            static_cast<f32>(cell / grid.columns) / static_cast<f32>(grid.rows) + slid.y, 0.0f};
        };
        out.moveTimes.push_back(from);
        out.moves.push_back(at(from));
        if (drift) {
            const f32 last = to < grid.period ? to - kKeyApart : to;
            out.moveTimes.push_back(last);
            out.moves.push_back(at(last));
        }
        out.sheetTimes.push_back(from);
        out.sheets.push_back(frame / grid.perSheet);
    }
    return out;
}

std::optional<f32> FreeLayerAlpha(wem::Document& document, u32 model, wem::ProfileId profile, u32 slot,
                                  u32 look, f32 weight) {
    wem::AnimChannelTable& table = document.models[model].animChannels;
    std::vector<u32> still;
    std::vector<u32> onLayer;
    u32 onGeoset = 0;
    bool replaced = false;
    f32 gain = 1.0f;
    for (const wem::AnimChannel& channel : table.channels) {
        const wem::TrackTarget& target = channel.target;
        if (target.kind != wem::TrackTarget::Kind::MaterialLayer || target.channel != wem::Channel::Alpha ||
            target.material.profile != profile || target.material.slot != slot || target.material.look != look ||
            (target.sub != 0 && target.sub != wem::kWholeMaterial) ||
            channel.valueType != wem::geom::AttrType::F32) {
            continue;
        }
        const bool layer = target.sub == 0;
        replaced = replaced || layer;
        if (const std::optional<f32> constant = Constant(document, model, channel)) {
            still.push_back(channel.id);
            gain *= *constant;
        } else if (layer) {
            onLayer.push_back(channel.id);
        } else {
            ++onGeoset;
        }
    }
    if (onLayer.size() + onGeoset > 1) {
        return std::nullopt;
    }
    // A track plays in place of the layer's own alpha.
    const f32 left = (replaced ? 1.0f : weight) * gain;
    for (wem::AnimChannel& channel : table.channels) {
        if (!onLayer.empty() && channel.id == onLayer.front()) {
            channel.target.sub = wem::kWholeMaterial;
        }
    }
    const auto gone = [&](u32 id) { return std::find(still.begin(), still.end(), id) != still.end(); };
    std::erase_if(table.channels, [&](const wem::AnimChannel& channel) { return gone(channel.id); });
    for (wem::Clip& clip : document.clips) {
        if (clip.model != model) {
            continue;
        }
        for (wem::SubTrackContainer& container : clip.containers) {
            std::erase_if(container.subTracks, [&](const wem::SubTrack& track) { return gone(track.channel); });
        }
    }
    return left;
}

} // namespace whiteout::flakes::smooth_flipbook
