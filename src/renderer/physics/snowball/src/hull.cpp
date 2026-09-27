#include "snowball/hull.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include "snowball/alloc.h"

namespace snowball {
namespace {

constexpr f32 kConflictTolerance = 0.005f;
constexpr f32 kTiny = 1.1754944e-35f;
constexpr f32 kFltMax = 3.4028235e38f;
constexpr f32 kMergeCosine = 0.9961947f;   ///< cos 5 degrees, BuildSimplified's group merge
constexpr f32 kOneSixth = 0.16666667f;
/// The builder's horizon, visited-face and new-face arrays are fixed at 128 entries, unchecked.
constexpr usize kScratchCapacity = 128;

f32 Dot(const Vec4& a, const Vec4& b) { return (a.x * b.x + a.y * b.y) + a.z * b.z; }

Vec4 Scale(const Vec4& v, f32 s) { return {s * v.x, s * v.y, s * v.z, s * v.w}; }

Vec4 Min3(const Vec4& a, const Vec4& b) {
    return {std::fmin(a.x, b.x), std::fmin(a.y, b.y), std::fmin(a.z, b.z), 0.0f};
}

Vec4 Max3(const Vec4& a, const Vec4& b) {
    return {std::fmax(a.x, b.x), std::fmax(a.y, b.y), std::fmax(a.z, b.z), 0.0f};
}

Vec4 Normalize(const Vec4& v) { return Scale(v, 1.0f / std::sqrt(Dot(v, v))); }

// Face states: live, freed, visible from the eye (being replaced), or deferred to the second,
// looser merge pass.
enum : i32 { kLive = 0, kFreed = 1, kVisible = 2, kDeferred = 3, kDead = 4 };

struct Vertex {
    Vec4 pos{};
    i32 heap{0};
    f32 key{0.0f};
    i32 prev{-1};   ///< conflict list links
    i32 next{-1};
    i32 face{-1};
    i32 index{-1};
    i32 edge{-1};   ///< an outgoing edge, set by Compact
    bool duplicate{false};
};

struct Edge {
    i32 vertex{-1};
    i32 face{-1};
    i32 prev{-1};
    i32 next{-1};
    i32 twin{-1};
};

struct Face {
    i32 first{-1};
    i32 conflicts{-1};
    i32 prev{-1};   ///< face list links
    i32 next{-1};
    Vec4 normal{};
    Vec4 centroid{};
    f32 area{0.0f};
    i32 count{0};
    i32 state{kLive};
    i32 id{-1};    ///< position in the face list once built
};

/// Modern Domino's quickhull (`dmHull::Build`), transcribed for its output order: vertex
/// numbering, face order and each face's start vertex are all observable downstream.
class QuickHull {
public:
    Vector<Vertex> verts;   ///< compacted to the hull's own once built
    Vector<Edge> edges;
    Vector<Face> faces;
    Vector<i32> heap;
    i32 head{-1};
    f32 planeTolerance{0.0f};
    Vec4 centroid{};   ///< mass properties (`dmHull::ComputeMassProperties`)
    f32 area{0.0f};
    f32 volume{0.0f};

    bool Build(std::span<const Vec4> points, i32 maxVertices, bool simplify);

private:
    Vector<i32> horizon_;
    Vector<i32> newFaces_;
    Vector<i32> visited_;
    i32 orphans_{-1};
    // The arena holds 6(m - 2) faces and three edges each, bump-allocated and unchecked; past
    // that, or past the 128-entry scratch arrays, the engine writes over its own memory.
    i32 faceBudget_{0};
    bool overflow_{false};

    f32 Distance(const Vec4& p, i32 f) const {
        return Dot(p - faces[static_cast<usize>(f)].centroid, faces[static_cast<usize>(f)].normal);
    }
    Edge& E(i32 e) { return edges[static_cast<usize>(e)]; }
    Face& F(i32 f) { return faces[static_cast<usize>(f)]; }
    Vertex& V(i32 v) { return verts[static_cast<usize>(v)]; }

    void ComputePlane(i32 f);
    void LinkTwin(i32 a, i32 b);
    i32 NewTriangle(i32 a, i32 b, i32 c);
    void PushFace(i32 f);
    void UnlinkFace(i32 f);
    void ReleaseEdges(i32 f);
    void FreeFace(i32 f);
    void SiftDown(i32 i);
    void SiftUp(i32 i, f32 key);
    void UpdateKey(i32 i, f32 key);
    void HeapRemove(i32 v);
    void PushConflict(i32 f, i32 v);
    void ReassignConflicts(i32 from, i32 to);
    void Weld();
    bool InitialHull();
    void FindHorizon(const Vec4& eye, i32 entry, i32 f);
    void BuildCone(i32 eye);
    void RemoveDoubleEdges(i32 f);
    bool MergeFace(i32 f, i32 mode);
    void AddVertex(i32 v);
    void Compact();
    void ComputeMassProperties();
    bool BuildQuickHull(std::span<const Vec4> points, i32 maxVertices);
    bool BuildSimplified(std::span<const Vec4> points, i32 maxVertices);
    bool BuildDual(const QuickHull& dual, const Vec4& reference);
};

void QuickHull::ComputePlane(i32 f) {
    Face& face = F(f);
    const i32 e0 = face.first;
    const Vec4 o = V(E(e0).vertex).pos;
    Vec4 n{};
    Vec4 c{};
    i32 k = 0;
    i32 e = e0;
    do {
        ++k;
        const Vec4 a = V(E(e).vertex).pos - o;
        e = E(e).next;
        const Vec4 b = V(E(e).vertex).pos - o;
        c = c + a;
        n = Cross3(a, b) + n;
    } while (e != e0);
    const f32 l2 = Dot(n, n);
    const f32 length = std::sqrt(l2);
    face.area = length * 0.5f;
    face.count = k;
    face.normal = l2 <= kTiny ? Vec4{} : Scale(n, 1.0f / length);
    face.centroid = Scale(c, 1.0f / static_cast<f32>(k)) + o;
}

void QuickHull::LinkTwin(i32 a, i32 b) {
    if (E(a).twin != -1) {
        E(E(a).twin).twin = -1;
    }
    if (E(b).twin != -1) {
        E(E(b).twin).twin = -1;
    }
    E(a).twin = b;
    E(b).twin = a;
}

i32 QuickHull::NewTriangle(i32 a, i32 b, i32 c) {
    const i32 f = static_cast<i32>(faces.size());
    faces.push_back(Face{});
    const i32 base = static_cast<i32>(edges.size());
    const i32 vs[3] = {a, b, c};
    for (i32 i = 0; i < 3; ++i) {
        Edge e;
        e.vertex = vs[i];
        e.face = f;
        e.next = base + (i + 1) % 3;
        e.prev = base + (i + 2) % 3;
        edges.push_back(e);
    }
    F(f).first = base;
    ComputePlane(f);
    if (f >= faceBudget_) {
        overflow_ = true;
    }
    return f;
}

void QuickHull::PushFace(i32 f) {
    F(f).next = head;
    if (head != -1) {
        F(head).prev = f;
    }
    head = f;
}

void QuickHull::UnlinkFace(i32 f) {
    Face& face = F(f);
    if (face.prev != -1) {
        F(face.prev).next = face.next;
    }
    if (face.next != -1) {
        F(face.next).prev = face.prev;
    }
    if (f == head) {
        head = face.next;
    }
}

void QuickHull::ReleaseEdges(i32 f) {
    const i32 first = F(f).first;
    i32 e = first;
    while (e != -1) {
        const i32 t = E(e).twin;
        const i32 n = E(e).next;
        if (t != -1 && E(t).twin == e) {
            E(t).twin = -1;
        }
        E(e) = Edge{};
        e = n;
        if (e == first) {
            break;
        }
    }
    F(f).first = -1;
}

void QuickHull::FreeFace(i32 f) {
    ReleaseEdges(f);
    UnlinkFace(f);
    F(f).prev = -1;
    F(f).next = -1;
    F(f).state = kFreed;
}

// -- the conflict heap: a min-heap on -distance, so the root is the farthest point ----------

void QuickHull::SiftDown(i32 i) {
    const i32 n = static_cast<i32>(heap.size());
    for (;;) {
        const i32 l = 2 * i + 1;
        const i32 r = 2 * i + 2;
        i32 m = i;
        if (l < n && V(heap[static_cast<usize>(l)]).key < V(heap[static_cast<usize>(m)]).key) {
            m = l;
        }
        if (r < n && V(heap[static_cast<usize>(r)]).key < V(heap[static_cast<usize>(m)]).key) {
            m = r;
        }
        if (m == i) {
            return;
        }
        std::swap(heap[static_cast<usize>(i)], heap[static_cast<usize>(m)]);
        V(heap[static_cast<usize>(i)]).heap = i;
        V(heap[static_cast<usize>(m)]).heap = m;
        i = m;
    }
}

void QuickHull::SiftUp(i32 i, f32 key) {
    while (i > 0) {
        const i32 p = (i - 1) / 2;
        if (key >= V(heap[static_cast<usize>(p)]).key) {
            return;
        }
        std::swap(heap[static_cast<usize>(p)], heap[static_cast<usize>(i)]);
        V(heap[static_cast<usize>(p)]).heap = p;
        V(heap[static_cast<usize>(i)]).heap = i;
        i = p;
    }
}

void QuickHull::UpdateKey(i32 i, f32 key) {
    Vertex& v = V(heap[static_cast<usize>(i)]);
    if (key >= v.key) {
        if (key > v.key) {
            v.key = key;
            SiftDown(i);
        }
    } else {
        v.key = key;
        SiftUp(i, key);
    }
}

void QuickHull::HeapRemove(i32 v) {
    const i32 i = V(v).heap;
    const i32 last = static_cast<i32>(heap.size()) - 1;
    if (last == 0 || i == last) {
        heap.pop_back();
        return;
    }
    const i32 moved = heap.back();
    heap.pop_back();
    heap[static_cast<usize>(i)] = moved;
    V(moved).heap = i;
    const f32 key = V(moved).key;
    V(moved).key = V(v).key;
    UpdateKey(i, key);
    V(v).heap = -1;
}

void QuickHull::PushConflict(i32 f, i32 v) {
    V(v).face = f;
    V(v).prev = -1;
    V(v).next = F(f).conflicts;
    if (F(f).conflicts != -1) {
        V(F(f).conflicts).prev = v;
    }
    F(f).conflicts = v;
}

void QuickHull::ReassignConflicts(i32 from, i32 to) {
    i32 v = F(from).conflicts;
    while (v != -1) {
        const i32 next = V(v).next;
        V(v).next = -1;
        V(v).prev = -1;
        V(v).face = -1;
        const f32 d = Distance(V(v).pos, to);
        if (d <= kConflictTolerance) {
            V(v).next = orphans_;
            orphans_ = v;
        } else {
            PushConflict(to, v);
            UpdateKey(V(v).heap, -d);
        }
        v = next;
    }
    F(from).conflicts = -1;
}

void QuickHull::Weld() {
    Vec4 mn = Vec4::Splat(3.4028235e38f);
    Vec4 mx = Vec4::Splat(-3.4028235e38f);
    for (const Vertex& v : verts) {
        mn = Min3(mn, v.pos);
        mx = Max3(mx, v.pos);
    }
    const Vec4 extent = mx - mn;
    const f32 tol[3] = {std::fmax(1e-5f * extent.x, 0.005f), std::fmax(1e-5f * extent.y, 0.005f),
                        std::fmax(1e-5f * extent.z, 0.005f)};
    const usize n = verts.size();
    for (usize i = 0; i < n; ++i) {
        if (verts[i].duplicate) {
            continue;
        }
        for (usize j = i + 1; j < n; ++j) {
            const Vec4 d = verts[j].pos - verts[i].pos;
            if (!verts[j].duplicate && std::abs(d.x) < tol[0] && std::abs(d.y) < tol[1] &&
                std::abs(d.z) < tol[2]) {
                verts[j].duplicate = true;
            }
        }
    }
    Vector<Vertex> kept;
    for (const Vertex& v : verts) {
        if (!v.duplicate) {
            kept.push_back(v);
        }
    }
    verts.swap(kept);
}

bool QuickHull::InitialHull() {
    const i32 n = static_cast<i32>(verts.size());
    if (n < 4) {
        return false;
    }
    Vec4 mn = verts[0].pos;
    Vec4 mx = verts[0].pos;
    i32 lo[3] = {0, 0, 0};
    i32 hi[3] = {0, 0, 0};
    for (i32 i = 1; i < n; ++i) {
        const Vec4& p = verts[static_cast<usize>(i)].pos;
        for (i32 ax = 0; ax < 3; ++ax) {
            if ((&mx.x)[ax] < (&p.x)[ax]) {
                hi[ax] = i;
            } else if ((&p.x)[ax] < (&mn.x)[ax]) {
                lo[ax] = i;
            }
        }
        mn = Min3(mn, p);
        mx = Max3(mx, p);
    }
    const f32 s = (std::fmax(std::abs(mn.x), std::abs(mx.x)) +
                   std::fmax(std::abs(mn.y), std::abs(mx.y))) +
                  std::fmax(std::abs(mn.z), std::abs(mx.z));
    planeTolerance = s * 3.5762787e-7f;

    f32 best = 0.0f;
    i32 axis = 0;
    for (i32 k = 0; k < 3; ++k) {
        const f32 d = (&V(hi[k]).pos.x)[k] - (&V(lo[k]).pos.x)[k];
        if (best < d) {
            best = d;
            axis = k;
        }
    }
    if (best < planeTolerance) {
        return false;
    }
    const i32 a = hi[axis];
    i32 b = lo[axis];
    const Vec4 dir = Normalize(V(b).pos - V(a).pos);
    best = 0.0f;
    i32 c = -1;
    Vec4 normal{};
    for (i32 i = 0; i < n; ++i) {
        const Vec4 x = Cross3(dir, V(i).pos - V(a).pos);
        const f32 l2 = Dot(x, x);
        if (best < l2) {
            best = l2;
            c = i;
            normal = x;
        }
    }
    if (best <= (s * s) * 1.2789769e-9f) {
        return false;
    }
    const Vec4 unit = Normalize(normal);
    best = 0.0f;
    i32 d = -1;
    for (i32 i = 0; i < n; ++i) {
        const f32 x = std::abs(Dot(V(i).pos - V(c).pos, unit));
        if (best < x) {
            best = x;
            d = i;
        }
    }
    if (best < planeTolerance * 100.0f) {
        return false;
    }
    if (0.0f < Dot(V(d).pos - V(c).pos, unit)) {
        std::swap(b, c);
    }
    const i32 f0 = NewTriangle(a, b, c);
    const i32 f1 = NewTriangle(d, b, a);
    const i32 f2 = NewTriangle(d, c, b);
    const i32 f3 = NewTriangle(d, a, c);
    const auto first = [&](i32 f) { return F(f).first; };
    const auto next = [&](i32 e) { return E(e).next; };
    LinkTwin(first(f0), next(first(f1)));
    LinkTwin(next(first(f0)), next(first(f2)));
    LinkTwin(next(next(first(f0))), next(first(f3)));
    LinkTwin(first(f1), next(next(first(f2))));
    LinkTwin(first(f2), next(next(first(f3))));
    LinkTwin(first(f3), next(next(first(f1))));
    for (const i32 f : {f0, f1, f2, f3}) {
        PushFace(f);
    }
    for (i32 v = 0; v < n; ++v) {
        if (v == a || v == b || v == c || v == d) {
            continue;
        }
        i32 bestFace = -1;
        f32 bestDistance = kConflictTolerance;
        for (const i32 f : {f0, f1, f2, f3}) {
            const f32 x = Distance(V(v).pos, f);
            if (x > bestDistance) {
                bestFace = f;
                bestDistance = x;
            }
        }
        if (bestFace != -1) {
            PushConflict(bestFace, v);
            V(v).heap = static_cast<i32>(heap.size());
            heap.push_back(v);
            V(v).key = -bestDistance;
        }
    }
    for (i32 i = static_cast<i32>(heap.size()) / 2 - 1; i >= 0; --i) {
        SiftDown(i);
    }
    return true;
}

void QuickHull::FindHorizon(const Vec4& eye, i32 entry, i32 f) {
    F(f).state = kVisible;
    visited_.push_back(f);
    const i32 start = entry;
    i32 e = E(entry).next;
    do {
        const i32 neighbour = E(E(e).twin).face;
        if (F(neighbour).state == kLive) {
            if (Distance(eye, neighbour) <= planeTolerance) {
                horizon_.push_back(e);
            } else {
                FindHorizon(eye, E(e).twin, neighbour);
            }
        }
        e = E(e).next;
    } while (e != start);
}

void QuickHull::BuildCone(i32 eye) {
    i32 firstE0 = -1;
    i32 prevE2 = -1;
    for (const i32 h : horizon_) {
        const i32 f = NewTriangle(eye, E(h).vertex, E(E(h).next).vertex);
        newFaces_.push_back(f);
        PushFace(f);
        const i32 e1 = E(F(f).first).next;
        LinkTwin(e1, E(h).twin);
        if (prevE2 != -1) {
            LinkTwin(E(e1).prev, prevE2);
        } else {
            firstE0 = E(e1).prev;
        }
        prevE2 = E(e1).next;
    }
    LinkTwin(prevE2, firstE0);
}

void QuickHull::RemoveDoubleEdges(i32 f) {
    for (;;) {
        i32 e = F(f).first;
        i32 n = E(e).next;
        bool changed = false;
        for (;;) {
            const i32 t = E(e).twin;
            const i32 tn = E(n).twin;
            const i32 g = E(t).face;
            if (g == E(tn).face) {
                if (F(g).count == 3) {
                    const i32 far = E(E(t).next).twin;
                    ReassignConflicts(g, f);
                    ReleaseEdges(g);
                    UnlinkFace(g);
                    F(g).prev = -1;
                    F(g).next = -1;
                    F(g).state = kFreed;
                    if (n == F(f).first) {
                        F(f).first = e;
                    }
                    E(e).next = E(n).next;
                    E(E(n).next).prev = e;
                    E(e).twin = far;
                    E(far).twin = e;
                } else {
                    if (F(g).first == t) {
                        F(g).first = tn;
                    }
                    E(tn).next = E(t).next;
                    E(E(t).next).prev = tn;
                    if (n == F(f).first) {
                        F(f).first = e;
                    }
                    E(e).next = E(n).next;
                    E(E(n).next).prev = e;
                    E(e).twin = tn;
                    E(tn).twin = e;
                    ComputePlane(g);
                }
                changed = true;
                break;
            }
            e = n;
            n = E(n).next;
            if (e == F(f).first) {
                break;
            }
        }
        if (!changed) {
            return;
        }
    }
}

bool QuickHull::MergeFace(i32 f, i32 mode) {
    const i32 e0 = F(f).first;
    i32 e = e0;
    i32 t = -1;
    i32 other = -1;
    bool deferred = false;
    const f32 tol = -planeTolerance;
    for (;;) {
        t = E(e).twin;
        other = E(t).face;
        const f32 d1 = Dot(F(other).centroid - F(f).centroid, F(f).normal);
        const f32 d2 = Dot(F(f).centroid - F(other).centroid, F(other).normal);
        bool merge = false;
        if (mode == 1) {
            merge = d1 > tol || d2 > tol;
        } else if (F(other).area < F(f).area) {
            if (d1 > tol) {
                merge = true;
            } else if (d2 > tol) {
                deferred = true;
            }
        } else {
            if (d2 > tol) {
                merge = true;
            } else if (d1 > tol) {
                deferred = true;
            }
        }
        if (merge) {
            break;
        }
        e = E(e).next;
        if (e == e0) {
            if (deferred) {
                F(f).state = kDeferred;
            }
            return false;
        }
    }
    i32 ep = E(e).prev;
    i32 tn = E(t).next;
    i32 en = E(e).next;
    i32 tp = E(t).prev;
    while (E(ep).twin == tn) {
        ep = E(ep).prev;
        tn = E(tn).next;
    }
    while (E(en).twin == tp) {
        en = E(en).next;
        tp = E(tp).prev;
    }
    for (i32 x = E(ep).next; x != en;) {
        const i32 y = E(x).next;
        E(x) = Edge{};
        x = y;
    }
    E(ep).next = -1;
    E(en).prev = -1;
    for (i32 x = E(tp).next; x != tn;) {
        const i32 y = E(x).next;
        E(x) = Edge{};
        x = y;
    }
    E(tp).next = -1;
    E(tn).prev = -1;
    for (i32 x = tn; x != -1; x = E(x).next) {
        E(x).face = f;
    }
    F(f).first = en;
    E(en).prev = tp;
    E(tp).next = en;
    E(tn).prev = ep;
    E(ep).next = tn;
    RemoveDoubleEdges(f);
    ComputePlane(f);
    ReassignConflicts(other, f);
    F(other).first = -1;
    FreeFace(other);
    return true;
}

void QuickHull::AddVertex(i32 v) {
    orphans_ = -1;
    const i32 fv = V(v).face;
    if (v == F(fv).conflicts) {
        F(fv).conflicts = V(v).next;
    } else {
        V(V(v).prev).next = V(v).next;
        if (V(v).next != -1) {
            V(V(v).next).prev = V(v).prev;
        }
    }
    V(v).face = -1;
    visited_.clear();
    horizon_.clear();
    newFaces_.clear();
    F(fv).state = kVisible;
    visited_.push_back(fv);
    const Vec4 eye = V(v).pos;
    i32 e = F(fv).first;
    do {
        const i32 neighbour = E(E(e).twin).face;
        if (F(neighbour).state == kLive) {
            if (Distance(eye, neighbour) <= planeTolerance) {
                horizon_.push_back(e);
            } else {
                FindHorizon(eye, E(e).twin, neighbour);
            }
        }
        e = E(e).next;
    } while (e != F(fv).first);
    if (horizon_.size() > kScratchCapacity || visited_.size() > kScratchCapacity) {
        overflow_ = true;
    }
    BuildCone(v);
    for (const i32 f : visited_) {
        if (F(f).conflicts != -1) {
            i32 tail = F(f).conflicts;
            while (V(tail).next != -1) {
                tail = V(tail).next;
            }
            V(tail).next = orphans_;
            orphans_ = F(f).conflicts;
            F(f).conflicts = -1;
        }
        UnlinkFace(f);
        ReleaseEdges(f);
        F(f).state = kDead;
    }
    for (const i32 f : newFaces_) {
        if (F(f).state == kLive) {
            while (MergeFace(f, 0)) {
            }
        }
    }
    for (const i32 f : newFaces_) {
        if (F(f).state == kDeferred) {
            F(f).state = kLive;
            while (MergeFace(f, 1)) {
            }
        }
    }
    for (i32 w = orphans_; w != -1;) {
        const i32 next = V(w).next;
        i32 bestFace = -1;
        f32 bestDistance = kConflictTolerance;
        for (const i32 f : newFaces_) {
            if (F(f).state != kFreed) {
                const f32 d = Distance(V(w).pos, f);
                if (d > bestDistance) {
                    bestDistance = d;
                    bestFace = f;
                }
            }
        }
        if (bestFace != -1) {
            UpdateKey(V(w).heap, -bestDistance);
            PushConflict(bestFace, w);
        } else {
            HeapRemove(w);
            V(w).face = -1;
            V(w).prev = -1;
            V(w).next = -1;
        }
        w = next;
    }
    orphans_ = -1;
}

/// `dmHull::CompactVertices`: keep the vertices a face uses, in array order. Each keeps the
/// outgoing edge the face-list walk saw last, which is where `BuildDual` starts its fan.
void QuickHull::Compact() {
    for (Vertex& v : verts) {
        v.index = -1;
        v.edge = -1;
    }
    for (i32 f = head; f != -1; f = F(f).next) {
        i32 e = F(f).first;
        do {
            V(E(e).vertex).edge = e;
            e = E(e).next;
        } while (e != F(f).first);
    }
    i32 k = 0;
    for (Vertex& v : verts) {
        if (v.edge != -1) {
            v.index = k++;
        }
    }
    for (i32 f = head; f != -1; f = F(f).next) {
        i32 e = F(f).first;
        do {
            E(e).vertex = V(E(e).vertex).index;
            e = E(e).next;
        } while (e != F(f).first);
    }
    for (usize i = 0; i < verts.size(); ++i) {
        if (verts[i].index >= 0) {
            verts[static_cast<usize>(verts[i].index)] = verts[i];
        }
    }
    verts.resize(static_cast<usize>(k));
}

/// `dmHull::ComputeMassProperties` (0x1434ac1d0): a fan per face, summed in list order.
void QuickHull::ComputeMassProperties() {
    f32 sixVolume = 0.0f;
    Vec4 moment{};
    area = 0.0f;
    for (i32 f = head; f != -1; f = F(f).next) {
        const i32 e0 = F(f).first;
        const Vec4 a = V(E(e0).vertex).pos;
        const Vec4 aa = a * a;
        Vec4 b = V(E(E(e0).next).vertex).pos;
        i32 e = E(E(e0).next).next;
        do {
            const Vec4 c = V(E(e).vertex).pos;
            e = E(e).next;
            const Vec4 n = Cross3(b - a, c - a);
            const Vec4 ab = b + a;
            const Vec4 abc = ab + c;
            sixVolume = sixVolume + abc.x * n.x;
            moment = moment + (((ab * b) + aa) + abc * c) * n;
            b = c;
        } while (e != e0);
        area = area + F(f).area;
    }
    volume = kOneSixth * sixVolume;
    const f32 v2 = (volume * volume + volume * volume) + volume * volume;
    if (v2 <= kTiny) {
        centroid = Vec4{};
        return;
    }
    const Vec4 m = Scale(Scale(moment, 0.25f), kOneSixth);
    centroid = Vec4{m.x / volume, m.y / volume, m.z / volume, m.w / volume};
}

/// `dmHull::BuildQuickHull` (0x1434ae190). At most m - 4 insertions, m = min(count, maxVerts),
/// so the cap is on insertions: a capped hull can leave points outside it.
bool QuickHull::BuildQuickHull(std::span<const Vec4> points, i32 maxVertices) {
    const i32 n = static_cast<i32>(points.size());
    const i32 m = std::min(n, maxVertices);
    // The arena, 80(n + 21(m - 2)) bytes, is sized in 32 bits.
    if (80 * (static_cast<i64>(n) + 21 * (static_cast<i64>(m) - 2)) > 0xFFFFFFFFll) {
        return false;
    }
    faceBudget_ = 6 * (m - 2);
    for (const Vec4& p : points) {
        Vertex v;
        v.pos = p;
        verts.push_back(v);
    }
    Weld();
    if (!InitialHull() || overflow_) {
        return false;
    }
    for (i32 step = 0; step < m - 4 && !heap.empty(); ++step) {
        const i32 v = heap.front();
        V(v).heap = -1;
        const i32 last = heap.back();
        heap.pop_back();
        if (!heap.empty()) {
            heap.front() = last;
            V(last).heap = 0;
            SiftDown(0);
        }
        AddVertex(v);
        if (overflow_) {
            return false;
        }
    }
    Compact();
    ComputeMassProperties();
    i32 id = 0;
    for (i32 f = head; f != -1; f = F(f).next) {
        F(f).id = id++;
    }
    return true;
}

/// `dmHull::BuildSimplified` (0x1434ae8f0): group faces whose normals are within 5 degrees,
/// push each group's plane out to the farthest vertex, and hull the planes in the dual. Any
/// step that cannot finish, or a result whose area or volume moved by more than 20%, keeps the
/// plain quickhull instead -- so once that has built, this always succeeds.
bool QuickHull::BuildSimplified(std::span<const Vec4> points, i32 maxVertices) {
    QuickHull base;
    if (!base.BuildQuickHull(points, maxVertices)) {
        return false;
    }
    struct Group {
        Vec4 normal{};
        Vector<i32> faces;
        f32 best{-kFltMax};   ///< the closest later group, as the engine's full scan finds it
        i32 partner{-1};
    };
    Vector<Group> groups;
    for (i32 f = base.head; f != -1; f = base.F(f).next) {
        groups.push_back(Group{base.F(f).normal, {f}});
    }
    const i32 count = static_cast<i32>(groups.size());
    const auto group = [&](i32 i) -> Group& { return groups[static_cast<usize>(i)]; };
    // The engine rescans every pair each round; keeping each row's best (the first later group
    // with the largest dot) picks the same pair without the cubic cost.
    const auto rescan = [&](i32 i) {
        Group& g = group(i);
        g.best = -kFltMax;
        g.partner = -1;
        for (i32 j = i + 1; j < count; ++j) {
            if (!group(j).faces.empty()) {
                const f32 d = Dot(group(j).normal, g.normal);
                if (g.best < d) {
                    g.best = d;
                    g.partner = j;
                }
            }
        }
    };
    for (i32 i = 0; i < count; ++i) {
        rescan(i);
    }
    const auto keep = [&] {
        *this = std::move(base);
        return true;
    };
    // The iteration cap, count squared, is a 32-bit product in the engine.
    const i32 cap = static_cast<i32>(static_cast<u32>(count) * static_cast<u32>(count));
    i32 merges = 0;
    for (;;) {
        f32 best = -kFltMax;
        i32 a = -1;
        for (i32 i = 0; i < count; ++i) {
            if (!group(i).faces.empty() && best < group(i).best) {
                best = group(i).best;
                a = i;
            }
        }
        if (a == -1 || best < kMergeCosine) {
            break;
        }
        const i32 b = group(a).partner;
        group(a).faces.insert(group(a).faces.end(), group(b).faces.begin(), group(b).faces.end());
        group(b).faces.clear();
        Vec4 sum{};
        for (const i32 f : group(a).faces) {
            sum = sum + Scale(base.F(f).normal, base.F(f).area);
        }
        const f32 l2 = Dot(sum, sum);
        if (l2 <= kTiny) {
            return keep();
        }
        group(a).normal = Scale(sum, 1.0f / std::sqrt(l2));
        if (++merges == cap) {
            return keep();
        }
        for (i32 i = 0; i < count; ++i) {
            Group& g = group(i);
            if (g.faces.empty() || (i > a && g.partner != b)) {
                continue;
            }
            if (i >= a || g.partner == a || g.partner == b) {
                rescan(i);
                continue;
            }
            // Only the pair with the merged group changed; the first later index wins a tie.
            const f32 d = Dot(group(a).normal, g.normal);
            if (g.best < d || (d == g.best && a < g.partner)) {
                g.best = d;
                g.partner = a;
            }
        }
    }
    if (merges == 0) {
        return keep();
    }
    Vector<Vec4> duals;
    for (Group& g : groups) {
        if (g.faces.empty()) {
            continue;
        }
        f32 offset = -kFltMax;
        for (const Vertex& v : base.verts) {
            const f32 d = Dot(v.pos - base.centroid, g.normal);
            offset = offset > d ? offset : d;
        }
        // The reference point must be strictly inside every plane.
        if (offset < kTiny) {
            return keep();
        }
        duals.push_back(Vec4{g.normal.x / offset, g.normal.y / offset, g.normal.z / offset,
                             g.normal.w / offset});
    }
    if (duals.size() < 4) {
        return keep();
    }
    QuickHull dual;
    QuickHull out;
    if (!dual.BuildQuickHull(duals, static_cast<i32>(duals.size())) ||
        !out.BuildDual(dual, base.centroid)) {
        return keep();
    }
    const bool similar = out.area >= base.area * 0.8f && base.area * 1.2f >= out.area &&
                         out.volume >= base.volume * 0.8f && base.volume * 1.2f >= out.volume;
    if (!similar) {
        return keep();
    }
    *this = std::move(out);
    return true;
}

/// `dmHull::BuildDual` (0x1434ae520): the dual hull's faces become vertices (in face-list order)
/// and its vertices faces (in vertex order), each face fanned around its vertex from the edge
/// `Compact` left there.
bool QuickHull::BuildDual(const QuickHull& dual, const Vec4& reference) {
    i32 vertexCount = 0;
    for (i32 f = dual.head; f != -1; f = dual.faces[static_cast<usize>(f)].next) {
        const Face& face = dual.faces[static_cast<usize>(f)];
        if (Dot(face.centroid, face.normal) < kTiny) {
            return false;
        }
        ++vertexCount;
    }
    const i32 faceCount = static_cast<i32>(dual.verts.size());
    if (faceCount < 4 || vertexCount < 4) {
        return false;
    }
    const auto D = [&](i32 e) -> const Edge& { return dual.edges[static_cast<usize>(e)]; };
    for (i32 f = dual.head; f != -1; f = dual.faces[static_cast<usize>(f)].next) {
        const Face& face = dual.faces[static_cast<usize>(f)];
        const f32 d = Dot(face.normal, face.centroid);
        Vertex v;
        v.pos = Vec4{face.normal.x / d, face.normal.y / d, face.normal.z / d,
                     face.normal.w / d} + reference;
        v.index = static_cast<i32>(verts.size());
        verts.push_back(v);
    }
    Vector<i32> across;   ///< per edge, the face on its far side
    for (i32 j = 0; j < faceCount; ++j) {
        Face face;
        face.id = j;
        face.first = static_cast<i32>(edges.size());
        face.prev = j > 0 ? j - 1 : -1;
        face.next = j + 1 < faceCount ? j + 1 : -1;
        faces.push_back(face);
        const i32 start = dual.verts[static_cast<usize>(j)].edge;
        i32 e = start;
        do {
            Edge edge;
            edge.face = j;
            edge.vertex = dual.faces[static_cast<usize>(D(D(e).twin).face)].id;
            edges.push_back(edge);
            across.push_back(dual.verts[static_cast<usize>(D(D(e).twin).vertex)].index);
            e = D(D(e).prev).twin;
        } while (e != start);
        const i32 first = F(j).first;
        const i32 k = static_cast<i32>(edges.size()) - first;
        for (i32 i = 0; i < k; ++i) {
            E(first + i).prev = first + (i + k - 1) % k;
            E(first + i).next = first + (i + 1) % k;
        }
        ComputePlane(j);
    }
    head = 0;
    for (i32 j = 0; j < faceCount; ++j) {
        for (i32 i = 0; i < F(j).count; ++i) {
            const i32 e = F(j).first + i;
            if (E(e).twin != -1) {
                continue;
            }
            const i32 g = across[static_cast<usize>(e)];
            for (i32 t = F(g).first; t < F(g).first + F(g).count; ++t) {
                if (across[static_cast<usize>(t)] == j) {
                    E(e).twin = t;
                    E(t).twin = e;
                    break;
                }
            }
        }
    }
    ComputeMassProperties();
    return true;
}

/// `dmHull::Build` (0x1434af3f0): refuse a cloud thinner than 0.02 on any axis, then build about
/// the bounding box's centre and put the frame back.
bool QuickHull::Build(std::span<const Vec4> points, i32 maxVertices, bool simplify) {
    // A deliberate difference (DOMINO_SPEC 1.9, V10): an infinite coordinate makes the centre or
    // the extent NaN, every InitialHull guard then compares false and vertex -1 is written; the
    // engine faults there too. A NaN the bounds would drop is refused with it.
    for (const Vec4& p : points) {
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) {
            return false;
        }
    }
    Vec4 mn = Vec4::Splat(kFltMax);
    Vec4 mx = Vec4::Splat(-kFltMax);
    for (const Vec4& p : points) {
        mn = Min3(mn, p);
        mx = Max3(mx, p);
    }
    const Vec4 centre = (mx + mn) * 0.5f;
    const Vec4 half = (mx - mn) * 0.5f;
    if (std::fmin(std::fmin(half.y, half.z), half.x) < 0.01f) {
        return false;
    }
    Vector<Vec4> local;
    for (const Vec4& p : points) {
        local.push_back(Vec4{p.x - centre.x, p.y - centre.y, p.z - centre.z, 0.0f});
    }
    if (!(simplify ? BuildSimplified(local, maxVertices) : BuildQuickHull(local, maxVertices))) {
        return false;
    }
    const Vec4 shift{centre.x, centre.y, centre.z, 0.0f};
    for (Vertex& v : verts) {
        v.pos = Vec4{v.pos.x + centre.x, v.pos.y + centre.y, v.pos.z + centre.z, 0.0f};
    }
    for (i32 f = head; f != -1; f = F(f).next) {
        F(f).centroid = F(f).centroid + shift;
    }
    centroid = centroid + shift;
    return true;
}

u32 WangHash(u32 k) {
    u32 h = ~k + (k << 15);
    h ^= h >> 12;
    h *= 5;
    h ^= h >> 4;
    h *= 2057;
    h ^= h >> 16;
    return h;
}

/// `dmPolytopeData::BuildEdges`: directed edges into a hash map, emitted in bucket order as
/// twin pairs, and each face's loop started at its lowest-numbered half-edge.
void BuildEdges(Hull& hull, const Vector<Vector<i32>>& loops) {
    const i32 faceCount = static_cast<i32>(loops.size());
    const i32 edgeCount = static_cast<i32>(hull.vertices.size()) + faceCount - 2;
    u32 capacity = static_cast<u32>(edgeCount);
    if ((capacity & (capacity - 1)) != 0) {
        u32 c = capacity - 1;
        for (const u32 shift : {1u, 2u, 4u, 8u, 16u}) {
            c |= c >> shift;
        }
        capacity = c + 1;
    }
    struct Node {
        u32 key{0};
        i32 chain{-1};
        HalfEdge first{};
        HalfEdge second{};
    };
    Vector<i32> buckets(capacity, -1);
    Vector<Node> nodes;
    const auto find = [&](u32 key) {
        for (i32 n = buckets[WangHash(key) & (capacity - 1)]; n != -1;
             n = nodes[static_cast<usize>(n)].chain) {
            if (nodes[static_cast<usize>(n)].key == key) {
                return n;
            }
        }
        return -1;
    };
    for (i32 f = 0; f < faceCount; ++f) {
        const Vector<i32>& loop = loops[static_cast<usize>(f)];
        const usize k = loop.size();
        for (usize i = 0; i < k; ++i) {
            const u32 a = static_cast<u32>(loop[i]);
            const u32 b = static_cast<u32>(loop[(i + 1) % k]);
            i32 n = find(a | (b << 16));
            if (n != -1) {
                nodes[static_cast<usize>(n)].second.face = f;
                continue;
            }
            const u32 key = b | (a << 16);
            n = find(key);
            if (n == -1) {
                n = static_cast<i32>(nodes.size());
                nodes.push_back(Node{});
                const u32 bucket = WangHash(key) & (capacity - 1);
                nodes[static_cast<usize>(n)].chain = buckets[bucket];
                buckets[bucket] = n;
            }
            Node& node = nodes[static_cast<usize>(n)];
            node.key = key;
            node.first = HalfEdge{static_cast<i32>(a), -1, f, -1};
            node.second = HalfEdge{static_cast<i32>(b), -1, -1, -1};
        }
    }
    hull.edges.clear();
    for (u32 bucket = 0; bucket < capacity; ++bucket) {
        for (i32 n = buckets[bucket]; n != -1; n = nodes[static_cast<usize>(n)].chain) {
            const i32 at = static_cast<i32>(hull.edges.size());
            HalfEdge first = nodes[static_cast<usize>(n)].first;
            HalfEdge second = nodes[static_cast<usize>(n)].second;
            first.twin = at + 1;
            second.twin = at;
            hull.edges.push_back(first);
            hull.edges.push_back(second);
        }
    }
    for (i32 f = 0; f < faceCount; ++f) {
        Vector<i32> own;
        for (i32 e = 0; e < static_cast<i32>(hull.edges.size()); ++e) {
            if (hull.edges[static_cast<usize>(e)].face == f) {
                own.push_back(e);
            }
        }
        hull.faces[static_cast<usize>(f)].firstEdge = own.front();
        i32 current = own.front();
        for (usize step = 1; step < own.size(); ++step) {
            const HalfEdge& edge = hull.edges[static_cast<usize>(current)];
            const i32 headVertex = hull.edges[static_cast<usize>(edge.twin)].origin;
            for (const i32 candidate : own) {
                if (hull.edges[static_cast<usize>(candidate)].origin == headVertex) {
                    hull.edges[static_cast<usize>(current)].next = candidate;
                    current = candidate;
                    break;
                }
            }
        }
        hull.edges[static_cast<usize>(current)].next = own.front();
    }
}

}  // namespace

Vector<i32> Hull::FaceVertices(i32 face) const {
    Vector<i32> out;
    if (face < 0 || face >= static_cast<i32>(faces.size())) {
        return out;
    }
    const i32 first = faces[static_cast<usize>(face)].firstEdge;
    i32 e = first;
    do {
        out.push_back(edges[static_cast<usize>(e)].origin);
        e = edges[static_cast<usize>(e)].next;
    } while (e != first && out.size() <= edges.size());
    return out;
}

Hull BuildHull(std::span<const Vec4> points, i32 maxVertices, bool simplify) {
    QuickHull q;
    if (points.size() < 4 || points.size() > static_cast<usize>(INT32_MAX) ||
        !q.Build(points, maxVertices, simplify)) {
        return Hull{};
    }
    // `dmPolytopeData::BuildFromHull` (0x143492d70) stores every index in a byte and refuses a
    // hull that would not fit, rather than wrapping.
    const i32 vertexCount = static_cast<i32>(q.verts.size());
    i32 faceCount = 0;
    for (i32 f = q.head; f != -1; f = q.faces[static_cast<usize>(f)].next) {
        ++faceCount;
    }
    if (vertexCount >= kHullVertexLimit || faceCount >= kHullFaceLimit ||
        vertexCount + faceCount - 2 >= kHullEdgeLimit) {
        return Hull{};
    }
    // The builder has compacted its vertices to the hull's own, in input order.
    Hull hull;
    for (const Vertex& v : q.verts) {
        hull.vertices.push_back(v.pos);
    }
    Vector<Vector<i32>> loops;
    for (i32 f = q.head; f != -1; f = q.faces[static_cast<usize>(f)].next) {
        const auto& face = q.faces[static_cast<usize>(f)];
        Vector<i32> loop;
        i32 e = face.first;
        do {
            loop.push_back(q.edges[static_cast<usize>(e)].vertex);
            e = q.edges[static_cast<usize>(e)].next;
        } while (e != face.first);
        loops.push_back(std::move(loop));
        HullFace out;
        out.normal = face.normal;
        out.offset = Dot(face.normal, face.centroid);
        hull.faces.push_back(out);
    }
    BuildEdges(hull, loops);
    return hull;
}

Hull BuildHull(std::span<const Vec4> points) {
    return BuildHull(points, static_cast<i32>(std::min(points.size(), usize{INT32_MAX})), false);
}

void ScaleHull(Hull& hull, f32 scale) {
    // A negative scale point-reflects the vertices but leaves every plane facing inward (V10).
    if (!(scale >= 0.0f) || !std::isfinite(scale)) {
        hull = Hull{};
        return;
    }
    for (Vec4& v : hull.vertices) {
        v = Vec4{v.x * scale, v.y * scale, v.z * scale, 0.0f};
    }
    for (HullFace& f : hull.faces) {
        f.offset *= scale;
    }
}

}  // namespace snowball
