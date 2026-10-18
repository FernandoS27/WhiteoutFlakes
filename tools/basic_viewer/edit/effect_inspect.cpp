#include "edit/effect_inspect.h"

#include <algorithm>
#include <iterator>

namespace whiteout::flakes::edit {

Flightline BackProject(const Vector3f& p, const Vector3f& v, f32 age, f32 gravity, const Vector3f& zG) {
    // v₀ = v + g·a·Ẑ_G;  p₀ = p − v·a − ½·g·a²·Ẑ_G
    Flightline line;
    line.launch = v + zG * (gravity * age);
    line.birth = p - v * age - zG * (0.5f * gravity * age * age);
    return line;
}

Vector3f FlightlineAt(const Flightline& line, f32 gravity, const Vector3f& zG, f32 t) {
    return line.birth + line.launch * t - zG * (0.5f * gravity * t * t);
}

Vector4f AgeColour(f32 age, f32 lifespan, f32 middle) {
    // Young cyan, middle magenta, old white: no kind wears these.
    const Vector3f stops[3] = {{0.25f, 0.85f, 1.0f}, {1.0f, 0.3f, 0.85f}, {1.0f, 1.0f, 1.0f}};
    const f32 u = lifespan > 0.0f ? std::clamp(age / lifespan, 0.0f, 1.0f) : 0.0f;
    const f32 m = std::clamp(middle, 1e-3f, 1.0f - 1e-3f);
    const Vector3f c = u < m ? stops[0] + (stops[1] - stops[0]) * (u / m)
                             : stops[1] + (stops[2] - stops[1]) * ((u - m) / (1.0f - m));
    return {c.x, c.y, c.z, 1.0f};
}

Vector4f LayerColour(u32 layer) {
    static constexpr f32 kPalette[][3] = {{1.0f, 0.55f, 0.25f}, {0.35f, 0.8f, 1.0f},  {0.6f, 1.0f, 0.4f},
                                          {1.0f, 0.4f, 0.75f},  {1.0f, 0.9f, 0.35f},  {0.65f, 0.55f, 1.0f},
                                          {0.4f, 1.0f, 0.85f},  {1.0f, 0.35f, 0.35f}};
    const f32* c = kPalette[layer % std::size(kPalette)];
    return {c[0], c[1], c[2], 1.0f};
}

void BoundsWindow::Add(f64 now, const Vector3f& lo, const Vector3f& hi) {
    frames_.push_back({now, lo, hi});
}

void BoundsWindow::Trim(f64 now, f64 span) {
    while (!frames_.empty() && frames_.front().time < now - span)
        frames_.pop_front();
}

void SeenPaths::Begin() {
    for (auto& [key, track] : tracks_)
        track.seen = false;
}

void SeenPaths::See(u64 key, const Vector3f& at) {
    Track& track = tracks_[key];
    track.seen = true;
    // A still particle adds nothing: the track is where it went.
    if (!track.points.empty() && (track.points.back() - at).length() <= 1e-6f)
        return;
    if (track.points.size() >= kMaxPoints)
        track.points.erase(track.points.begin());
    track.points.push_back(at);
}

void SeenPaths::End() {
    std::erase_if(tracks_, [](const auto& entry) { return !entry.second.seen; });
}

const std::vector<Vector3f>* SeenPaths::Of(u64 key) const {
    const auto found = tracks_.find(key);
    return found == tracks_.end() ? nullptr : &found->second.points;
}

bool BoundsWindow::Union(Vector3f& lo, Vector3f& hi) const {
    if (frames_.empty())
        return false;
    lo = frames_.front().lo;
    hi = frames_.front().hi;
    for (const Frame& f : frames_) {
        lo = {std::min(lo.x, f.lo.x), std::min(lo.y, f.lo.y), std::min(lo.z, f.lo.z)};
        hi = {std::max(hi.x, f.hi.x), std::max(hi.y, f.hi.y), std::max(hi.z, f.hi.z)};
    }
    return true;
}

} // namespace whiteout::flakes::edit
