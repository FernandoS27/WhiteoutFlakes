#include "mcp/uv_layout.h"

#include "edit/commands/element_offer.h"
#include "edit/uv_edits.h"
#include "mcp/canvas.h"

#include <whiteout/models/wem/geometry/attributes.h>

#include <algorithm>
#include <cmath>
#include <set>

namespace whiteout::flakes::mcp {

namespace wem = ::whiteout::models::wem;
namespace geom = ::whiteout::models::wem::geom;
namespace commands = ::whiteout::flakes::edit::commands;

namespace {

constexpr u8 kBackground[3] = {34, 36, 40};
constexpr u8 kSquare[3] = {240, 200, 60};
constexpr u8 kCut[3] = {245, 245, 245};
constexpr u8 kInner[3] = {120, 124, 132};
constexpr u8 kOverlap[3] = {235, 40, 40};
constexpr u8 kLabel[3] = {230, 230, 230};

/// A light colour of its own for island @p n: golden-ratio hues, kept out of
/// the reds an overlap is drawn in.
void IslandColour(u32 n, u8 (&out)[3]) {
    const f32 hue = (0.1f + 0.8f * std::fmod(static_cast<f32>(n) * 0.618034f, 1.0f)) * 6.0f;
    const f32 x = 1.0f - std::abs(std::fmod(hue, 2.0f) - 1.0f);
    f32 r = 0, g = 0, b = 0;
    switch (static_cast<int>(hue)) {
    case 0: r = 1; g = x; break;
    case 1: r = x; g = 1; break;
    case 2: g = 1; b = x; break;
    case 3: g = x; b = 1; break;
    case 4: r = x; b = 1; break;
    default: r = 1; b = x; break;
    }
    out[0] = static_cast<u8>(90 + r * 140);
    out[1] = static_cast<u8>(90 + g * 140);
    out[2] = static_cast<u8>(90 + b * 140);
}

} // namespace

UvLayoutImage RenderUvLayout(edit::EditSession& session, const std::vector<u32>& meshes, u32 set, i32 size) {
    UvLayoutImage image;
    image.size = std::clamp(size, 128, 4096);
    commands::CommandContext context{session};
    commands::Offer offer(context, meshes);
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const std::string name = geom::names::uv(set);
    // Check's own overlapping pairs, in the set asked for: a stack is not one.
    std::set<std::pair<u64, u64>> overlapping;
    {
        const u32 shown = session.UvView().set;
        session.UvView().set = set;
        const edit::UvProblems& problems = edit::CachedProblems(offer.Scope());
        const auto id = [](const edit::UvProblemRef& r) { return (static_cast<u64>(r.mesh) << 32) | r.island; };
        for (const auto& [a, b] : problems.overlapPairs) {
            overlapping.insert({id(a), id(b)});
            overlapping.insert({id(b), id(a)});
        }
        session.UvView().set = shown;
    }
    // What is drawn, per mesh: its view, its UVs and its islands.
    struct Drawn {
        u32 mesh = 0;
        const wem::Mesh* view = nullptr;
        std::span<const Vector2f> uv;
        geom::uv::UvIslands islands;
    };
    std::vector<Drawn> drawn;
    Vector2f lo{0.0f, 0.0f};
    Vector2f hi{1.0f, 1.0f};
    for (const u32 m : meshes) {
        const edit::PreparedMesh* prepared = offer.View(m);
        if (!prepared)
            continue;
        const wem::Mesh& view = prepared->View(model, m);
        const std::span<const Vector2f> uv = view.attributes.get<Vector2f>(name, geom::Domain::Halfedge);
        if (uv.empty() || !view.hasConnectivity()) {
            image.unmapped.push_back(std::string(session.Handles().HandleOf(edit::HandleKind::Mesh, m)));
            continue;
        }
        for (const Vector2f& p : uv) {
            lo = Vector2f{(std::min)(lo.x, p.x), (std::min)(lo.y, p.y)};
            hi = Vector2f{(std::max)(hi.x, p.x), (std::max)(hi.y, p.y)};
        }
        drawn.push_back({m, &view, uv, edit::IslandsOf(offer.Scope(), m, set)});
    }
    if (drawn.empty()) {
        image.error = "no mesh asked for has UV set " + std::to_string(set);
        return image;
    }
    // Everything the islands reach, and the square, with a margin.
    const f32 span = (std::max)(hi.x - lo.x, hi.y - lo.y);
    const f32 margin = span * 0.04f;
    const f32 scale = static_cast<f32>(image.size) / (span + 2.0f * margin);
    const auto pixel = [&](const Vector2f& uv) {
        return Vector2f{(uv.x - lo.x + margin) * scale, (uv.y - lo.y + margin) * scale};
    };
    Canvas canvas(image.size, image.size, kBackground);
    // Which island holds each texel, and whether one it overlaps does too.
    std::vector<u32> owner(static_cast<usize>(image.size) * static_cast<usize>(image.size), ~0u);
    std::vector<u8> shared(owner.size(), 0);
    std::vector<u64> islandOf; // per key: (mesh << 32) | island
    u32 base = 0;
    for (const Drawn& d : drawn) {
        const geom::Topology& topology = d.view->topology();
        for (u32 f = 0; f < topology.faceCount(); ++f) {
            if (topology.isDeleted(geom::FaceId(f)))
                continue;
            ++image.faces;
            const u32 island = f < d.islands.islandOfFace.size() ? d.islands.islandOfFace[f] : 0u;
            const u32 key = base + island;
            if (islandOf.size() <= key)
                islandOf.resize(key + 1, 0);
            islandOf[key] = (static_cast<u64>(d.mesh) << 32) | island;
            u8 colour[3];
            IslandColour(key, colour);
            std::vector<Vector2f> corners;
            for (const geom::HalfedgeId h : topology.fh(geom::FaceId(f)))
                corners.push_back(pixel(h.index() < d.uv.size() ? d.uv[h.index()] : Vector2f{0, 0}));
            canvas.FanPixels(corners, [&](i32 x, i32 y) {
                const usize at = static_cast<usize>(y) * static_cast<usize>(image.size) + static_cast<usize>(x);
                if (owner[at] != ~0u && owner[at] != key &&
                    overlapping.count({islandOf[owner[at]], (static_cast<u64>(d.mesh) << 32) | island}))
                    shared[at] = 1;
                if (owner[at] == ~0u) {
                    owner[at] = key;
                    canvas.Blend(x, y, colour, 0.55f);
                }
            });
        }
        base += d.islands.count;
        image.islands += d.islands.count;
    }
    usize covered = 0;
    usize overlapped = 0;
    for (i32 y = 0; y < image.size; ++y)
        for (i32 x = 0; x < image.size; ++x) {
            const usize at = static_cast<usize>(y) * static_cast<usize>(image.size) + static_cast<usize>(x);
            covered += owner[at] != ~0u ? 1 : 0;
            if (shared[at]) {
                ++overlapped;
                canvas.Put(x, y, kOverlap);
            }
        }
    image.overlap = covered ? static_cast<f32>(overlapped) / static_cast<f32>(covered) : 0.0f;
    // Edges: an island's cuts white, the rest grey.
    for (const Drawn& d : drawn) {
        const geom::Topology& topology = d.view->topology();
        for (u32 f = 0; f < topology.faceCount(); ++f) {
            if (topology.isDeleted(geom::FaceId(f)))
                continue;
            const u32 island = f < d.islands.islandOfFace.size() ? d.islands.islandOfFace[f] : 0u;
            for (const geom::HalfedgeId h : topology.fh(geom::FaceId(f))) {
                const geom::HalfedgeId next = topology.next(h);
                const geom::FaceId other = topology.face(geom::Topology::opposite(h));
                const auto apart = [](const Vector2f& a, const Vector2f& b) { return a.x != b.x || a.y != b.y; };
                const bool cut = !other.valid() || other.index() >= d.islands.islandOfFace.size() ||
                                 d.islands.islandOfFace[other.index()] != island ||
                                 apart(d.uv[h.index()], d.uv[topology.next(geom::Topology::opposite(h)).index()]);
                const Vector2f a = pixel(d.uv[h.index()]);
                const Vector2f b = pixel(d.uv[next.index()]);
                canvas.Line(a.x, a.y, b.x, b.y, 1, cut ? kCut : kInner);
            }
        }
    }
    // The 0-1 square and its corners' names.
    const Vector2f s0 = pixel(Vector2f{0, 0});
    const Vector2f s1 = pixel(Vector2f{1, 1});
    canvas.Line(s0.x, s0.y, s1.x, s0.y, 2, kSquare);
    canvas.Line(s1.x, s0.y, s1.x, s1.y, 2, kSquare);
    canvas.Line(s1.x, s1.y, s0.x, s1.y, 2, kSquare);
    canvas.Line(s0.x, s1.y, s0.x, s0.y, 2, kSquare);
    canvas.Text(static_cast<i32>(s0.x) + 4, static_cast<i32>(s0.y) + 4, "0,0", 2, kSquare);
    canvas.Text(static_cast<i32>(s1.x) - 40, static_cast<i32>(s1.y) - 18, "1,1", 2, kSquare);
    canvas.Text(8, image.size - 22, "UV set " + std::to_string(set) + "  u right, v down", 2, kLabel);
    image.png = canvas.Png();
    if (image.png.empty())
        image.error = "the PNG encoder failed";
    return image;
}

} // namespace whiteout::flakes::mcp
