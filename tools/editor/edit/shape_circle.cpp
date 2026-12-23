#include "edit/shape_circle.h"

#include "edit/element_edits_shared.h"

#include <whiteout/models/wem/geometry/topology.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <numbers>
#include <span>

namespace whiteout::flakes::edit {

using element_detail::kDegrees;

namespace shape_detail {

namespace {

constexpr f32 kHalfTurn = std::numbers::pi_v<f32>;
/// Of a circle's area to its length squared: less, and a loop seen along its
/// axis is a line there and back.
constexpr f32 kOpenEnough = 0.1f;
/// A strip whose middle line turns this far bends about an axis.
constexpr f32 kBends = 45.0f * kDegrees;
/// A run whose circle is this many times its own size is straight.
constexpr f32 kStraight = 50.0f;
/// Loose points further apart than this, seen from their middle, have two ends.
constexpr f32 kGap = 150.0f * kDegrees;
constexpr usize kNone = ~usize{0};

using Places = std::vector<Vector3f>;

/// @p way or its opposite: the one that goes up its own longest component, so
/// that loops wound either way turn alike.
Vector3f Upward(const Vector3f& way) {
    u32 most = 0;
    for (u32 a = 1; a < 3; ++a)
        if (std::abs(way.data[a]) > std::abs(way.data[most]) + 1e-4f)
            most = a;
    return way.data[most] < 0.0f ? way * -1.0f : way;
}

Vector3f Across(const Vector3f& v, const Vector3f& axis) {
    return v - axis * v.dot(axis);
}

/// The turn about @p axis from @p a to @p b, both square to it.
f32 TurnAbout(const Vector3f& axis, const Vector3f& a, const Vector3f& b) {
    return std::atan2(cross(a, b).dot(axis), a.dot(b));
}

/// Two axes square to @p axis: right-handed with it.
std::pair<Vector3f, Vector3f> AxesAcross(const Vector3f& axis) {
    const Vector3f other = std::abs(axis.z) < 0.9f ? Vector3f{0, 0, 1} : Vector3f{1, 0, 0};
    const Vector3f x = cross(other, axis).normalized();
    return {x, cross(axis, x)};
}

Vector3f Mean(std::span<const Vector3f> points) {
    Vector3f sum{0, 0, 0};
    for (const Vector3f& p : points)
        sum = sum + p;
    return points.empty() ? sum : sum * (1.0f / static_cast<f32>(points.size()));
}

/// The middle of a loop's line, however its points are spaced along it.
Vector3f LoopMiddle(std::span<const Vector3f> loop) {
    Vector3f sum{0, 0, 0};
    f32 length = 0.0f;
    for (usize i = 0; i < loop.size(); ++i) {
        const Vector3f& next = loop[(i + 1) % loop.size()];
        const f32 step = (next - loop[i]).length();
        sum = sum + (next + loop[i]) * (0.5f * step);
        length += step;
    }
    return length > 0.0f ? sum * (1.0f / length) : Mean(loop);
}

Vector3f PlaneFacing(std::span<const Vector3f> points) {
    Vector3f origin, normal;
    return geom::FitPlane(points, &origin, &normal) ? Upward(normal) : Vector3f{0, 0, 0};
}

/// The way a loop faces: its area's, or its plane's where it encloses none.
Vector3f LoopFacing(std::span<const Vector3f> loop) {
    Vector3f area{0, 0, 0};
    f32 length = 0.0f;
    for (usize i = 0; i < loop.size(); ++i) {
        const Vector3f& next = loop[(i + 1) % loop.size()];
        area = area + cross(loop[i] - loop[0], next - loop[0]);
        length += (next - loop[i]).length();
    }
    return area.length() > 1e-3f * length * length ? Upward(area.normalized()) : PlaneFacing(loop);
}

/// Whether @p loop, seen along @p axis, goes round @p about.
bool GoesRound(std::span<const Vector3f> loop, const Vector3f& axis, const Vector3f& about) {
    f32 area = 0.0f, length = 0.0f, turn = 0.0f;
    for (usize i = 0; i < loop.size(); ++i) {
        const Vector3f a = Across(loop[i] - about, axis);
        const Vector3f b = Across(loop[(i + 1) % loop.size()] - about, axis);
        area += cross(a, b).dot(axis);
        length += (b - a).length();
        turn += TurnAbout(axis, a, b);
    }
    return std::abs(turn) > kHalfTurn && 2.0f * kHalfTurn * std::abs(area) > kOpenEnough * length * length;
}

/// The middle of the circle nearest to @p points as they are seen along
/// @p axis; none for points in a line.
std::optional<Vector3f> ArcMiddle(std::span<const Vector3f> points, const Vector3f& axis) {
    const Vector3f mean = Mean(points);
    const auto [x, y] = AxesAcross(axis);
    std::vector<std::pair<f64, f64>> at;
    f64 xx = 0, xy = 0, yy = 0, xr = 0, yr = 0, extent = 0;
    for (const Vector3f& p : points) {
        const f64 u = (p - mean).dot(x), v = (p - mean).dot(y), r = u * u + v * v;
        at.emplace_back(u, v);
        xx += u * u, xy += u * v, yy += v * v, xr += u * r, yr += v * r;
        extent = std::max(extent, std::sqrt(r));
    }
    const f64 spread = xx * yy - xy * xy;
    if (!(spread > 1e-8 * (xx + yy) * (xx + yy)))
        return std::nullopt;
    f64 cx = 0.5 * (xr * yy - yr * xy) / spread, cy = 0.5 * (yr * xx - xr * xy) / spread;
    // That one is drawn in by points off the circle: from there, Gauss-Newton
    // on their distances to it.
    for (u32 pass = 0; pass < 20; ++pass) {
        std::vector<std::array<f64, 3>> rows;
        std::array<f64, 3> middle{};
        for (const auto& [u, v] : at) {
            const f64 r = std::max(std::hypot(u - cx, v - cy), 1e-12);
            const std::array<f64, 3> row{(cx - u) / r, (cy - v) / r, r};
            for (u32 k = 0; k < 3; ++k)
                middle[k] += row[k] / static_cast<f64>(at.size());
            rows.push_back(row);
        }
        f64 a = 0, b = 0, d = 0, p = 0, q = 0;
        for (const std::array<f64, 3>& row : rows) {
            const f64 du = row[0] - middle[0], dv = row[1] - middle[1], off = row[2] - middle[2];
            a += du * du, b += du * dv, d += dv * dv, p += du * off, q += dv * off;
        }
        const f64 det = a * d - b * b;
        if (!(det > 1e-14 * (a + d) * (a + d)))
            break;
        const f64 sx = (p * d - q * b) / det, sy = (q * a - p * b) / det;
        cx -= sx, cy -= sy;
        if (std::hypot(sx, sy) < 1e-7 * extent)
            break;
    }
    if (!(std::hypot(cx, cy) < kStraight * extent))
        return std::nullopt;
    return mean + x * static_cast<f32>(cx) + y * static_cast<f32>(cy);
}

/// One circle or arc to be.
struct Run {
    std::vector<u32> points;
    bool closed = false;
    /// Its points follow one another; else each keeps its own angle.
    bool ordered = true;
    Vector3f axis{0, 0, 1};
    Vector3f middle{0, 0, 0};
    /// The run round it, next to which it keeps its size.
    usize outline = kNone;
    f32 radius = 0.0f;
    bool copy = false;
};

/// Points that go along with the runs of the polygons they are in.
struct Inside {
    std::vector<u32> points;
    Links links;
};

/// A polygon's side, by its points, the lower first.
using Side = std::pair<u32, u32>;

/// The selection read as runs, seen along @p given or each the way it faces.
class Reader {
public:
    Reader(const wem::Mesh& mesh, const ShapeGraph& graph, const std::optional<Vector3f>& given)
        : mesh_(mesh), graph_(graph), given_(given) {}

    void Read(const geom::ElementSet& set) {
        if (!set.faces.empty()) {
            for (const std::vector<u32>& part : PartsOf(set.faces))
                AddPolygons(part);
            return;
        }
        std::vector<std::vector<u32>> rest;
        for (const Chain& chain : ChainsOf(LinksOf(mesh_, graph_.points, set), rest))
            if (chain.closed)
                AddLoop(chain.points);
            else
                AddArc(chain.points);
        std::vector<u32> loose;
        std::set<u32> tangled;
        for (const std::vector<u32>& part : rest)
            if (part.size() < 3)
                loose.insert(loose.end(), part.begin(), part.end());
            else
                tangled.insert(part.begin(), part.end());
        // Points joined every way are the polygons between them.
        const std::vector<u32> between = tangled.empty() ? std::vector<u32>{} : FacesAmong(tangled);
        for (const std::vector<u32>& part : PartsOf(between))
            AddPolygons(part);
        if (!tangled.empty() && between.empty())
            ++left;
        if (loose.size() >= 3 && runs.empty())
            AddLoose(loose);
        else if (!loose.empty())
            ++left;
    }

    std::vector<Run> runs;
    std::vector<Inside> insides;
    u32 left = 0;
    /// Something was left for being a line, seen along the given axis.
    bool edgeOn = false;

private:
    Places At(std::span<const u32> points) const {
        Places places;
        for (const u32 p : points)
            places.push_back(graph_.pos[p]);
        return places;
    }

    std::vector<Side> SidesOf(u32 face) const {
        std::vector<Side> sides;
        const geom::Topology& topology = mesh_.topology();
        for (const auto h : topology.fh(geom::FaceId(face))) {
            const u32 a = graph_.points.pointOfVertex(topology.from(h).value());
            const u32 b = graph_.points.pointOfVertex(topology.to(h).value());
            if (a != b)
                sides.push_back(std::minmax(a, b));
        }
        return sides;
    }

    /// @p faces by the sides they share, each part in the order given.
    std::vector<std::vector<u32>> PartsOf(const std::vector<u32>& faces) const {
        std::map<Side, std::vector<usize>> on;
        for (usize i = 0; i < faces.size(); ++i)
            for (const Side& side : SidesOf(faces[i]))
                on[side].push_back(i);
        std::vector<usize> part(faces.size(), kNone);
        std::vector<std::vector<u32>> parts;
        for (usize first = 0; first < faces.size(); ++first) {
            if (part[first] != kNone)
                continue;
            std::vector<usize> open{first};
            part[first] = parts.size();
            std::vector<u32>& mine = parts.emplace_back();
            while (!open.empty()) {
                const usize at = open.back();
                open.pop_back();
                mine.push_back(faces[at]);
                for (const Side& side : SidesOf(faces[at]))
                    for (const usize next : on.at(side))
                        if (part[next] == kNone) {
                            part[next] = part[first];
                            open.push_back(next);
                        }
            }
        }
        return parts;
    }

    /// The faces every corner of which is in @p points.
    std::vector<u32> FacesAmong(const std::set<u32>& points) const {
        std::vector<u32> faces;
        const geom::Topology& topology = mesh_.topology();
        for (u32 f = 0; f < topology.faceCount(); ++f) {
            if (topology.isDeleted(geom::FaceId(f)))
                continue;
            const std::vector<Side> sides = SidesOf(f);
            if (!sides.empty() && std::all_of(sides.begin(), sides.end(), [&](const Side& side) {
                    return points.contains(side.first) && points.contains(side.second);
                }))
                faces.push_back(f);
        }
        return faces;
    }

    void Leave() {
        ++left;
        edgeOn = edgeOn || given_.has_value();
    }

    /// A circle; or, where its axis sees a bent line there and back, its rows.
    void AddLoop(const std::vector<u32>& points) {
        const Places places = At(points);
        const Vector3f axis = given_.value_or(LoopFacing(places));
        const Vector3f middle = LoopMiddle(places);
        if (axis.length() > 0.5f && GoesRound(places, axis, middle)) {
            runs.push_back({.points = points, .closed = true, .axis = axis, .middle = middle});
            return;
        }
        Links links;
        for (usize i = 0; i < points.size(); ++i) {
            const u32 next = points[(i + 1) % points.size()];
            links[points[i]].insert(next);
            links[next].insert(points[i]);
        }
        AddRows(links, axis);
    }

    void AddArc(const std::vector<u32>& points) {
        const Places places = At(points);
        const Vector3f axis = given_.value_or(PlaneFacing(places));
        const std::optional<Vector3f> middle =
            axis.length() > 0.5f ? ArcMiddle(places, axis) : std::nullopt;
        if (!middle)
            return Leave();
        runs.push_back({.points = points, .axis = axis, .middle = *middle});
    }

    /// Points nothing joins, in their order round their middle.
    void AddLoose(std::vector<u32> points) {
        const Places places = At(points);
        const Vector3f axis = given_.value_or(PlaneFacing(places));
        if (axis.length() < 0.5f)
            return Leave();
        const std::optional<Vector3f> middle = ArcMiddle(places, axis);
        if (!middle)
            return Leave();
        const Vector3f x = AxesAcross(axis).first;
        std::vector<std::pair<f32, u32>> round;
        for (usize i = 0; i < points.size(); ++i)
            round.emplace_back(TurnAbout(axis, x, Across(places[i] - *middle, axis)), points[i]);
        std::sort(round.begin(), round.end());
        usize after = 0;
        f32 widest = 0.0f;
        for (usize i = 0; i < round.size(); ++i) {
            const f32 gap = i == 0 ? round.front().first + 2.0f * kHalfTurn - round.back().first
                                   : round[i].first - round[i - 1].first;
            if (gap > widest) {
                widest = gap;
                after = i;
            }
        }
        std::rotate(round.begin(), round.begin() + static_cast<std::ptrdiff_t>(after), round.end());
        for (usize i = 0; i < points.size(); ++i)
            points[i] = round[i].second;
        runs.push_back({.points = std::move(points), .closed = widest < kGap, .axis = axis, .middle = *middle});
    }

    /// The joins of @p links that go round the line through @p middle rather than
    /// along it or out from it.
    Links Round(const Links& links, const Vector3f& axis, const Vector3f& middle) const {
        Links round;
        for (const auto& [a, others] : links)
            for (const u32 b : others) {
                const Vector3f by = graph_.pos[b] - graph_.pos[a];
                const Vector3f way = cross(axis, (graph_.pos[a] + graph_.pos[b]) * 0.5f - middle);
                const f32 along = way.length() > 1e-9f ? by.dot(way.normalized()) : 0.0f;
                if (2.0f * along * along > by.dot(by))
                    round[a].insert(b);
            }
        return round;
    }

    /// The rows of @p links that bend about @p axis, an arc each.
    void AddRows(const Links& links, const Vector3f& axis) {
        std::vector<u32> points;
        for (const auto& [p, unused] : links)
            points.push_back(p);
        const std::optional<Vector3f> middle =
            axis.length() > 0.5f ? ArcMiddle(At(points), axis) : std::nullopt;
        if (!middle)
            return Leave();
        const usize before = runs.size();
        std::vector<std::vector<u32>> rest;
        for (const Chain& row : ChainsOf(Round(links, axis, *middle), rest)) {
            const Places places = At(row.points);
            if (!row.closed)
                runs.push_back({.points = row.points,
                                .axis = axis,
                                .middle = ArcMiddle(places, axis).value_or(*middle)});
            else if (GoesRound(places, axis, LoopMiddle(places)))
                runs.push_back({.points = row.points, .closed = true, .axis = axis, .middle = LoopMiddle(places)});
        }
        if (runs.size() == before)
            runs.push_back({.points = points, .ordered = false, .axis = axis, .middle = *middle});
    }

    /// The axis a row of polygons bends about: one after another, none beside
    /// the next, its middle line turning.
    std::optional<Vector3f> BendOf(const std::vector<u32>& faces,
                                   const std::map<Side, std::vector<u32>>& sides) const {
        std::map<u32, std::vector<std::pair<u32, Vector3f>>> next;
        for (const auto& [side, on] : sides) {
            if (on.size() < 2)
                continue;
            const Vector3f middle = (graph_.pos[side.first] + graph_.pos[side.second]) * 0.5f;
            next[on[0]].emplace_back(on[1], middle);
            next[on[1]].emplace_back(on[0], middle);
        }
        u32 end = wem::kInvalidIndex;
        for (const auto& [face, beside] : next) {
            if (beside.size() > 2)
                return std::nullopt;
            if (beside.size() == 1)
                end = face;
        }
        if (faces.size() < 3 || end == wem::kInvalidIndex)
            return std::nullopt;
        const auto middleOf = [&](u32 face) {
            Places places;
            for (const Side& side : SidesOf(face))
                places.push_back((graph_.pos[side.first] + graph_.pos[side.second]) * 0.5f);
            return Mean(places);
        };
        Places line{middleOf(end)};
        u32 previous = wem::kInvalidIndex;
        for (u32 at = end;;) {
            const auto& beside = next.at(at);
            const auto on = std::find_if(beside.begin(), beside.end(),
                                         [&](const auto& other) { return other.first != previous; });
            if (on == beside.end() || line.size() > faces.size()) {
                line.push_back(middleOf(at));
                break;
            }
            line.push_back(on->second);
            previous = std::exchange(at, on->first);
        }
        const Vector3f axis = given_.value_or(PlaneFacing(line));
        f32 length = 0.0f, seen = 0.0f, turn = 0.0f;
        Vector3f last{0, 0, 0};
        for (usize i = 1; i < line.size(); ++i) {
            const Vector3f by = line[i] - line[i - 1], across = Across(by, axis);
            length += by.length();
            seen += across.length();
            if (across.length() < 1e-6f)
                continue;
            if (last.length() > 0.0f)
                turn += TurnAbout(axis, last, across);
            last = across;
        }
        return std::abs(turn) >= kBends && seen > 0.3f * length ? std::optional(axis) : std::nullopt;
    }

    /// The axis a closed surface is longest round: the way its faces look least.
    Vector3f LongWay(const std::vector<u32>& faces) const {
        Places ways;
        for (const u32 face : faces) {
            std::vector<Vector3f> loop;
            const geom::Topology& topology = mesh_.topology();
            for (const auto h : topology.fh(geom::FaceId(face)))
                loop.push_back(graph_.pos[graph_.points.pointOfVertex(topology.from(h).value())]);
            Vector3f area{0, 0, 0};
            for (usize i = 1; i + 1 < loop.size(); ++i)
                area = area + cross(loop[i] - loop[0], loop[i + 1] - loop[0]);
            if (!(area.length() > 0.0f))
                continue;
            const Vector3f way = area * (1.0f / std::sqrt(area.length()));
            ways.push_back(way);
            ways.push_back(way * -1.0f);
        }
        return PlaneFacing(ways);
    }

    void AddPolygons(const std::vector<u32>& faces) {
        std::map<Side, std::vector<u32>> sides;
        for (const u32 face : faces)
            for (const Side& side : SidesOf(face))
                sides[side].push_back(face);
        Links all, outline;
        for (const auto& [side, on] : sides) {
            all[side.first].insert(side.second);
            all[side.second].insert(side.first);
            if (on.size() == 1) {
                outline[side.first].insert(side.second);
                outline[side.second].insert(side.first);
            }
        }
        const usize before = runs.size();
        std::vector<std::vector<u32>> rest;
        const std::vector<Chain> loops = ChainsOf(outline, rest);
        left += static_cast<u32>(rest.size());
        if (const std::optional<Vector3f> bend = BendOf(faces, sides)) {
            AddRows(all, *bend);
        } else if (outline.empty()) {
            AddRings(all, given_.value_or(LongWay(faces)), std::nullopt, kNone);
            if (runs.size() == before)
                Leave();
        } else if (loops.size() == 1 && !Encloses(loops.front().points)) {
            // Seen along the axis it is bent, rows and all.
            AddRows(all, given_.value_or(LoopFacing(At(loops.front().points))));
        } else {
            for (const Chain& loop : loops)
                AddLoop(loop.points);
            // The loops within: a disc's keep their size next to its outline.
            Links within;
            for (const auto& [p, others] : all)
                if (!outline.contains(p))
                    for (const u32 q : others)
                        if (!outline.contains(q))
                            within[p].insert(q);
            if (loops.size() <= 2 && runs.size() == before + loops.size() && !loops.empty()) {
                Vector3f middle{0, 0, 0}, axis{0, 0, 0};
                for (usize r = before; r < runs.size(); ++r) {
                    middle = middle + runs[r].middle * (1.0f / static_cast<f32>(loops.size()));
                    axis = axis + runs[r].axis * (runs[r].axis.dot(axis) < 0.0f ? -1.0f : 1.0f);
                }
                AddRings(within, axis.normalized(), middle, loops.size() == 1 ? before : kNone);
            }
        }
        if (runs.size() == before)
            return;
        // What is in none of them goes along.
        std::set<u32> held;
        for (usize r = before; r < runs.size(); ++r)
            held.insert(runs[r].points.begin(), runs[r].points.end());
        Inside inside;
        for (const auto& [p, unused] : all)
            if (!held.contains(p))
                inside.points.push_back(p);
        if (!inside.points.empty()) {
            inside.links = std::move(all);
            insides.push_back(std::move(inside));
        }
    }

    bool Encloses(const std::vector<u32>& loop) const {
        const Places places = At(loop);
        const Vector3f axis = given_.value_or(LoopFacing(places));
        return axis.length() > 0.5f && GoesRound(places, axis, LoopMiddle(places));
    }

    /// The closed rows of @p links round @p axis, each a circle.
    void AddRings(const Links& links, const Vector3f& axis, const std::optional<Vector3f>& about, usize outline) {
        if (axis.length() < 0.5f || links.empty())
            return;
        std::vector<u32> points;
        for (const auto& [p, unused] : links)
            points.push_back(p);
        const Vector3f middle = about.value_or(Mean(At(points)));
        std::vector<std::vector<u32>> rest;
        for (const Chain& row : ChainsOf(Round(links, axis, middle), rest)) {
            const Places places = At(row.points);
            if (!row.closed || !GoesRound(places, axis, middle))
                continue;
            const Vector3f facing = LoopFacing(places);
            runs.push_back({.points = row.points,
                            .closed = true,
                            .axis = given_ || facing.length() < 0.5f ? axis : facing,
                            .middle = LoopMiddle(places),
                            .outline = outline});
        }
    }

    const wem::Mesh& mesh_;
    const ShapeGraph& graph_;
    std::optional<Vector3f> given_;
};

/// The way @p settings give, unit; none where each loop has its own.
std::optional<Vector3f> GivenWay(const ShapeTools& settings) {
    switch (settings.circleAxis) {
    case CircleAxis::X:
        return Vector3f{1, 0, 0};
    case CircleAxis::Y:
        return Vector3f{0, 1, 0};
    case CircleAxis::Z:
        return Vector3f{0, 0, 1};
    case CircleAxis::View:
    case CircleAxis::Placed:
        if (settings.circleWay.length() > 1e-6f)
            return settings.circleWay.normalized();
        break;
    case CircleAxis::Fit:
    case CircleAxis::Count:
        break;
    }
    return std::nullopt;
}

/// The angle of each of @p run's points about its middle, those of one that is
/// ordered never jumping back a turn.
std::vector<f32> AnglesOf(const Run& run, const Places& places) {
    const Vector3f x = AxesAcross(run.axis).first;
    std::vector<f32> angles;
    Vector3f last = x;
    for (const Vector3f& p : places) {
        const Vector3f out = Across(p - run.middle, run.axis);
        const f32 turn = TurnAbout(run.axis, last, out);
        angles.push_back(angles.empty() ? turn : angles.back() + turn);
        last = out;
    }
    return angles;
}

/// The same at equal steps: a loop's turned to stand nearest where its points
/// are, an arc's between its two ends.
void StepEvenly(std::vector<f32>& angles, const Run& run, const Places& places) {
    const f32 count = static_cast<f32>(angles.size());
    if (!run.closed) {
        const f32 first = angles.front(), step = (angles.back() - first) / (count - 1.0f);
        for (usize i = 0; i < angles.size(); ++i)
            angles[i] = first + step * static_cast<f32>(i);
        return;
    }
    const f32 whole = angles.back() - angles.front() +
                      TurnAbout(run.axis, Across(places.back() - run.middle, run.axis),
                                Across(places.front() - run.middle, run.axis));
    const f32 step = (whole < 0.0f ? -2.0f : 2.0f) * kHalfTurn / count;
    f32 sine = 0.0f, cosine = 0.0f;
    for (usize i = 0; i < angles.size(); ++i) {
        sine += std::sin(angles[i] - step * static_cast<f32>(i));
        cosine += std::cos(angles[i] - step * static_cast<f32>(i));
    }
    const f32 turned = std::abs(sine) + std::abs(cosine) > 1e-6f ? std::atan2(sine, cosine) : 0.0f;
    for (usize i = 0; i < angles.size(); ++i)
        angles[i] = turned + step * static_cast<f32>(i);
}

f32 RadiusOf(const Run& run, const Places& places, CircleFit fit) {
    f32 sum = 0.0f, least = FLT_MAX, most = 0.0f;
    for (const Vector3f& p : places) {
        const f32 out = Across(p - run.middle, run.axis).length();
        sum += out;
        least = std::min(least, out);
        most = std::max(most, out);
    }
    return fit == CircleFit::Inside    ? least
           : fit == CircleFit::Outside ? most
                                       : sum / static_cast<f32>(places.size());
}

/// Where a point goes: from where it stands by `offset`, and by `direction` for
/// each unit of the amount.
struct Going {
    Vector3f offset{0, 0, 0};
    Vector3f direction{0, 0, 0};
};

/// The points of @p inside given the way of those round them, spread evenly
/// between: the runs' own are in @p going.
void FollowInside(const Inside& inside, const ShapeGraph& graph, std::map<u32, Going>& going) {
    struct Pull {
        const Going* from;
        f32 weight;
    };
    for (const u32 p : inside.points)
        going[p];
    std::vector<std::vector<Pull>> pulls;
    f32 size = 0.0f;
    for (const u32 p : inside.points) {
        std::vector<Pull>& mine = pulls.emplace_back();
        f32 sum = 0.0f;
        for (const u32 q : inside.links.at(p))
            if (const auto at = going.find(q); at != going.end()) {
                mine.push_back({&at->second, 1.0f / std::max((graph.pos[q] - graph.pos[p]).length(), 1e-9f)});
                sum += mine.back().weight;
                size = std::max({size, at->second.offset.length(), at->second.direction.length()});
            }
        for (Pull& pull : mine)
            pull.weight /= sum;
    }
    for (u32 pass = 0; pass < 400; ++pass) {
        f32 moved = 0.0f;
        for (usize i = 0; i < inside.points.size(); ++i) {
            if (pulls[i].empty())
                continue;
            Going to;
            for (const Pull& pull : pulls[i]) {
                to.offset = to.offset + pull.from->offset * pull.weight;
                to.direction = to.direction + pull.from->direction * pull.weight;
            }
            Going& now = going[inside.points[i]];
            // Past it by half again, which gets there in far fewer passes.
            const Vector3f offset = (to.offset - now.offset) * 1.5f;
            const Vector3f direction = (to.direction - now.direction) * 1.5f;
            now.offset = now.offset + offset;
            now.direction = now.direction + direction;
            moved = std::max({moved, offset.length(), direction.length()});
        }
        if (moved <= size * 1e-6f)
            break;
    }
}

} // namespace

Shaped PlanCircles(const wem::Mesh& mesh, const geom::ElementSet& set, const ShapeTools& settings,
                   const std::function<bool(const Vector3f&)>& copied, CirclesPlanned& planned) {
    const ShapeGraph graph(mesh);
    const std::optional<Vector3f> given = GivenWay(settings);
    // Turned by hand it goes on having the circles it had.
    const bool turned = given && !settings.circleHeld.empty();
    Reader read(mesh, graph,
                !turned                                ? given
                : settings.circleRead.length() > 0.5f ? std::optional(settings.circleRead)
                                                      : std::nullopt);
    read.Read(set);
    if (read.edgeOn)
        planned.left = ViewerRefusal::AxisAcross;
    if (read.runs.empty())
        return Refused(planned.left);

    std::vector<Places> places;
    for (Run& run : read.runs) {
        Places& mine = places.emplace_back();
        for (const u32 p : run.points)
            mine.push_back(graph.pos[p]);
        run.copy = copied && std::all_of(mine.begin(), mine.end(), copied);
        if (turned) {
            run.axis = *given;
            // Seen as a line from there, it is no circle. A copy goes by its source.
            if (!run.copy && (run.closed ? !GoesRound(mine, run.axis, Mean(mine)) : !ArcMiddle(mine, run.axis)))
                return Refused(planned.left = ViewerRefusal::AxisAcross);
        }
        // Turned alike, whichever way each faces.
        if (run.axis.dot(read.runs.front().axis) < 0.0f)
            run.axis = run.axis * -1.0f;
        const Vector3f mean = Mean(mine);
        const u32 point = *std::min_element(run.points.begin(), run.points.end());
        for (const HeldCircle& held : settings.circleHeld)
            if (held.point == point && (held.mean - mean).length() <= 1e-5f * (1.0f + mean.length()))
                run.middle = held.through + run.axis * (mean - held.through).dot(run.axis);
        if (!run.copy)
            planned.found.middles.push_back({point, mean, run.middle});
    }
    // One line through the middle of them all, the way they face together.
    if (settings.circleOneAxis && !planned.line) {
        Vector3f middle{0, 0, 0}, way{0, 0, 0};
        f32 count = 0.0f;
        for (const Run& run : read.runs) {
            if (run.copy)
                continue;
            middle = middle + run.middle;
            way = way + run.axis;
            count += 1.0f;
        }
        if (count > 0.0f)
            planned.line = std::pair(settings.circleHeld.empty() ? middle * (1.0f / count) : settings.circleStand,
                                     given.value_or(way.normalized()));
    }
    if (settings.circleOneAxis && planned.line)
        for (usize r = 0; r < read.runs.size(); ++r) {
            Run& run = read.runs[r];
            const auto& [through, way] = *planned.line;
            const Vector3f middle = through + way * (run.middle - through).dot(way);
            // One the line does not go through keeps its own middle.
            const bool holds = run.closed ? GoesRound(places[r], way, middle)
                                          : (run.middle - middle).length() <
                                                0.75f * RadiusOf(run, places[r], CircleFit::Average);
            if (!run.closed || GoesRound(places[r], way, run.middle))
                run.axis = way;
            if (holds)
                run.middle = middle;
        }

    ShapedCircle& found = planned.found;
    found.settings = settings;
    const bool first = found.count == 0;
    for (usize r = 0; r < read.runs.size(); ++r) {
        Run& run = read.runs[r];
        run.radius = std::max(RadiusOf(run, places[r], settings.circleFit), 1e-6f);
        if (run.copy)
            continue;
        if (found.count++ == 0) {
            found.center = run.middle + settings.circleMove;
            found.normal = run.axis;
            found.fitted = run.radius;
        }
        // How far along the line the ones on it reach, as they will lie.
        const Vector3f away = run.middle + settings.circleMove - found.center;
        if (Across(away, found.normal).length() < found.fitted)
            for (const Vector3f& p : settings.circleFlatten && run.ordered ? Places{Mean(places[r])} : places[r]) {
                const f32 at = (p + settings.circleMove - found.center).dot(found.normal);
                found.low = std::min(found.low, at);
                found.high = std::max(found.high, at);
            }
    }
    // Nothing but copies: theirs is as good as any.
    if (first && found.count == 0) {
        found.center = read.runs.front().middle + settings.circleMove;
        found.normal = read.runs.front().axis;
        found.fitted = read.runs.front().radius;
    }
    found.stand = settings.circleHeld.empty() ? found.center + found.normal * ((found.low + found.high) * 0.5f)
                                              : settings.circleStand + settings.circleMove;

    const f32 share = std::clamp(settings.circleStrength, 0.0f, 100.0f) / 100.0f;
    std::map<u32, Going> going;
    for (usize r = 0; r < read.runs.size(); ++r) {
        const Run& run = read.runs[r];
        std::vector<f32> angles = AnglesOf(run, places[r]);
        if (settings.circleEven && run.ordered)
            StepEvenly(angles, run, places[r]);
        const f32 next = run.outline == kNone ? 1.0f : run.radius / read.runs[run.outline].radius;
        const f32 own = run.outline == kNone ? run.radius : read.runs[run.outline].radius;
        const f32 size = next * (settings.circleOneRadius ? 1.0f : own / found.fitted);
        const auto [x, y] = AxesAcross(run.axis);
        const f32 level = (Mean(places[r]) - run.middle).dot(run.axis);
        for (usize i = 0; i < run.points.size(); ++i) {
            const Vector3f& stood = places[r][i];
            const f32 up = settings.circleFlatten && run.ordered ? level : (stood - run.middle).dot(run.axis);
            const Vector3f middle = run.middle + settings.circleMove + run.axis * up;
            const f32 a = angles[i] + settings.circleRotation * kDegrees;
            going[run.points[i]] = {(middle - stood) * share,
                                    (x * std::cos(a) + y * std::sin(a)) * (size * share)};
        }
    }
    for (const Inside& inside : read.insides)
        FollowInside(inside, graph, going);

    Shaped out;
    for (const auto& [p, to] : going) {
        Take(out.plan, graph.points, p, graph.pos[p] + to.offset, to.direction);
        out.plan.stood.resize(out.plan.motions.size(), graph.pos[p]);
    }
    out.plan.amountMin = found.fitted * 1e-3f; // short of a point
    out.plan.kept = read.left;
    out.plan.keptBecause = read.left ? geom::ModelRefusal::NotAdjacent : geom::ModelRefusal::None;
    CloseMoves(mesh, out.plan);
    return out;
}

} // namespace shape_detail

Vector3f SettledAxis(const Vector3f& way, f32 stepDegrees) {
    if (!(way.length() > 1e-9f))
        return {0, 0, 1};
    Vector3f unit = way.normalized();
    if (stepDegrees > 0.0f) {
        const f32 step = stepDegrees * kDegrees;
        const f32 up = std::round(std::asin(std::clamp(unit.z, -1.0f, 1.0f)) / step) * step;
        const f32 round = std::round(std::atan2(unit.y, unit.x) / step) * step;
        unit = {std::cos(up) * std::cos(round), std::cos(up) * std::sin(round), std::sin(up)};
    }
    // In steps it lands on an axis by itself.
    const f32 near = stepDegrees > 0.0f ? 0.05f : 3.0f;
    for (u32 a = 0; a < 3; ++a)
        if (std::abs(unit.data[a]) > std::cos(near * kDegrees)) {
            Vector3f along{0, 0, 0};
            along.data[a] = unit.data[a] < 0.0f ? -1.0f : 1.0f;
            return along;
        }
    return unit;
}

void AimCircle(ShapeTools& settings, const Vector3f& way) {
    settings.circleWay = way.normalized();
    settings.circleAxis = CircleAxis::Placed;
    for (u32 a = 0; a < 3; ++a)
        if (std::abs(settings.circleWay.data[a]) > 1.0f - 1e-6f)
            settings.circleAxis = static_cast<CircleAxis>(static_cast<u32>(CircleAxis::X) + a);
}

void HoldCircle(ShapeTools& settings, const ShapedCircle& circle) {
    if (settings.circleHeld.empty())
        settings.circleRead = shape_detail::GivenWay(circle.settings).value_or(Vector3f{0, 0, 0});
    settings.circleStand = circle.stand - settings.circleMove;
    settings.circleHeld = circle.middles;
    // The ones along it turn with it, one beside it about its own middle.
    for (HeldCircle& held : settings.circleHeld) {
        const Vector3f off = shape_detail::Across(held.through - settings.circleStand, circle.normal);
        if (off.length() < circle.fitted)
            held.through = settings.circleStand + off;
    }
}

void ChooseCircleAxis(ShapeTools& settings, CircleAxis axis) {
    settings.circleAxis = axis;
    settings.circleHeld.clear();
}

void ReleaseCircle(ShapeTools& settings) {
    ChooseCircleAxis(settings, CircleAxis::Fit);
    settings.circleWay = settings.circleMove = Vector3f{0, 0, 0};
}

} // namespace whiteout::flakes::edit
