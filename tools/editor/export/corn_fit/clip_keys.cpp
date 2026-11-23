// What a record keys per clip of its host (D§14): births, a head's life, a
// fade, a vanish.

#include "clip_keys.h"

#include <cstdlib>
#include <cstring>

namespace whiteout::flakes::corn_fit {

namespace {

/// A time's slack, in seconds, against a clip's length or a clip's key.
constexpr f64 kClipSlack = 1e-6;
/// A time's slack, in seconds, against another time of the same reading.
constexpr f64 kTimeSlack = 1e-9;

/// @p track held from its last key to @p clipEnd, at its last value (a rate) or
/// at 0 (a squirt, whose every key fires): StarCraft II wraps a track at its
/// own last key while a sequence loops, so a rate keyed to start or stop, or a
/// squirt keyed past 0, would play again each lap of its keys.
wem::SubTrack HeldToEnd(wem::SubTrack track, f32 clipEnd, bool zero) {
    if (!track.times.empty() && track.times.back() < clipEnd && track.values.size() >= 4) {
        track.times.push_back(clipEnd);
        u32 held = 0; // 0 as an f32 and as a u32
        if (!zero)
            std::memcpy(&held, track.values.data() + track.values.size() - sizeof held,
                        sizeof held);
        const auto* raw = reinterpret_cast<const u8*>(&held);
        track.values.insert(track.values.end(), raw, raw + sizeof held);
    }
    return track;
}

/// The squirts @p births fires in @p play, seconds into it: from the start
/// where the effect starts; where it runs on, only a periodic one goes on
/// (its phase lost); each period again to the clip's end. @p before: what
/// the starting clip fired ahead of them.
std::vector<std::pair<f64, u32>> FiredIn(const Births& births, const ClipPlay& play, u64& before) {
    // The most squirts one clip fires.
    constexpr std::size_t kMostFired = 4096;
    std::vector<std::pair<f64, u32>> fired;
    before = 0;
    if (play.on && !play.fires.empty()) {
        // A spawn's: from each fire, the rest of it where it goes on, a
        // periodic one again to the fire's end.
        for (const Fire& fire : play.fires) {
            const std::size_t first = fired.size();
            for (const auto& [at, count] : births.squirts) {
                const f64 t = fire.start + at - fire.played;
                if (at < fire.played - kTimeSlack)
                    before += &fire == &play.fires.front() ? count : 0;
                else if (t <= fire.end + kClipSlack)
                    fired.emplace_back(t, count);
            }
            if (!(births.period > 0.0) || births.squirts.empty())
                continue;
            f64 t = fired.size() > first ? fired.back().first
                                         : fire.start + births.squirts.back().first - fire.played;
            if (fired.size() == first) {
                while (t < fire.start - kTimeSlack)
                    t += births.period;
                if (t > fire.end + kClipSlack)
                    continue;
                fired.emplace_back(t, births.squirts.back().second);
            }
            for (t += births.period; t < fire.end && fired.size() < kMostFired; t += births.period)
                fired.emplace_back(t, births.squirts.back().second);
        }
        return fired;
    }
    if (play.on && play.starts) {
        fired = births.squirts;
    } else if (play.on && play.after > 0.0f && !births.squirts.empty() &&
               (!births.first || births.lasts > 0.0)) {
        // The rest of the starting clip's, that much earlier; a periodic
        // one on in its phase. An endless rate's first birth is not: each
        // lap would fire it again.
        for (const auto& [at, count] : births.squirts)
            if (at >= play.after - kTimeSlack)
                fired.emplace_back(at - play.after, count);
            else
                before += count;
        if (fired.empty() && births.period > 0.0) {
            f64 t = births.squirts.back().first;
            while (t < play.after - kTimeSlack)
                t += births.period;
            fired = {{t - play.after, births.squirts.back().second}};
        }
    } else if (play.on && births.period > 0.0 && !births.squirts.empty()) {
        fired = {{0.0, births.squirts.back().second}};
    }
    if (births.period > 0.0 && !fired.empty())
        for (f64 t = fired.back().first + births.period;
             t < play.seconds && fired.size() < kMostFired; t += births.period)
            fired.emplace_back(t, births.squirts.back().second);
    return fired;
}

} // namespace

void KeyBirths(cross::Sc2ParticleSpec& spec, const Births& births,
               const std::vector<ClipPlay>& clips) {
    m3::ParticleEmitter& record = spec.record;
    spec.keys.clear();
    record.squirtAmount.animId = 0;
    record.emissionRate.animId = 0;
    record.emissionRate.initValue = births.rate;
    cross::Sc2Keyed squirts, rates;
    bool rateKeyed = false;
    for (u32 clipIndex = 0; clipIndex < clips.size(); ++clipIndex) {
        const ClipPlay& play = clips[clipIndex];
        if (play.global)
            continue;
        // The node's multiplier at @p t on what reads it; the guide's off
        // reaches all.
        const auto scale = [&](f64 t, bool reads) {
            f32 v = play.on ? 1.0f : 0.0f;
            if (play.on && reads)
                for (const auto& [at, value] : play.rate)
                    if (at <= t + kClipSlack)
                        v = value;
            return v;
        };

        // Each squirt is the record's share of the births so far less its
        // share before them, so a layer's records sum to each; StarCraft II
        // fires each key the playhead crosses.
        u64 soFar = 0;
        const std::vector<std::pair<f64, u32>> fired = FiredIn(births, play, soFar);
        wem::SubTrack squirt;
        const auto share = [&](u64 total) {
            const f64 t = static_cast<f64>(total);
            return std::llround(t * (births.before + births.weight)) -
                   std::llround(t * births.before);
        };
        for (const auto& [at, count] : fired) {
            const u32 n = static_cast<u32>(share(soFar + count) - share(soFar));
            soFar += count;
            if (n > 0 && at <= play.seconds + kClipSlack &&
                scale(at, births.first ? births.rateReads : births.squirtsRead) > 0.0f)
                StepKey(squirt, at, n);
        }
        // What is born once the effect stops, from the start of a clip that
        // stops it (D§7.3).
        const bool stopping = !play.on && play.stops;
        if (stopping)
            for (const auto& [at, n] : births.stopped.squirts)
                if (n > 0 && at <= play.seconds + kClipSlack)
                    StepKey(squirt, at, n);
        if (!squirt.times.empty())
            squirts.emplace_back(clipIndex, squirt.times.size() == 1 && squirt.times[0] == 0.0f
                                                ? squirt
                                                : HeldToEnd(squirt, play.seconds, true));

        // The rate, stepped: from the spawner's birth to its death where the
        // effect starts; where it runs on, on unless it has died; times the
        // multiplier.
        std::vector<std::pair<f64, f32>> base;
        if (stopping && births.stopped.rate > 0.0f) {
            const Births::Stopped& stopped = births.stopped;
            if (stopped.delay > 0.0)
                base.emplace_back(0.0, 0.0f);
            base.emplace_back(stopped.delay, stopped.rate);
            if (stopped.lasts > 0.0)
                base.emplace_back(stopped.delay + stopped.lasts, 0.0f);
        } else if (!play.on) {
            base = {{0.0, 0.0f}};
        } else if (!play.fires.empty()) {
            // A spawn's: from each fire, the rest of it where it goes on, to
            // the fire's end, where the spawn goes.
            base = {{0.0, 0.0f}};
            for (const Fire& fire : play.fires) {
                const f64 from = std::max<f64>(fire.start, fire.start + births.delay - fire.played);
                const f64 to =
                    births.lasts > 0.0
                        ? std::min<f64>(fire.end, fire.start + births.delay - fire.played + births.lasts)
                        : fire.end;
                if (to > from) {
                    base.emplace_back(from, births.rate);
                    base.emplace_back(to, 0.0f);
                }
            }
        } else if (play.starts) {
            // An endless rate that starts past the clip's end starts on its
            // last key: held there, the clip keeps the effect running, as
            // the source's runs on whatever its host plays.
            const f64 from = births.lasts > 0.0 || !(births.rate > 0.0f)
                                 ? births.delay
                                 : std::min<f64>(births.delay, play.seconds);
            if (from > 0.0)
                base.emplace_back(0.0, 0.0f);
            base.emplace_back(from, births.rate);
            if (births.lasts > 0.0)
                base.emplace_back(births.delay + births.lasts, 0.0f);
        } else if (play.after > 0.0f && births.lasts > 0.0) {
            // A window: the rest of it. An endless rate runs on as below, so
            // no lap starts with its delay.
            const f64 from = births.delay - play.after, to = from + births.lasts;
            if (to <= 0.0) {
                base = {{0.0, 0.0f}};
            } else {
                if (from > 0.0)
                    base.emplace_back(0.0, 0.0f);
                base.emplace_back(std::max(0.0, from), births.rate);
                base.emplace_back(to, 0.0f);
            }
        } else {
            base = {{0.0, births.lasts > 0.0 ? 0.0f : births.rate}};
        }
        if (births.beforeEnd > 0.0 && play.on) {
            std::erase_if(base, [&](const auto& b) { return b.first >= play.seconds - births.beforeEnd; });
            base.emplace_back(std::max(0.0, play.seconds - births.beforeEnd), 0.0f);
        }
        std::vector<f64> times;
        for (const auto& [at, v] : base)
            times.push_back(at);
        if (births.rateReads)
            for (const auto& [at, v] : play.rate)
                times.push_back(at);
        std::sort(times.begin(), times.end());
        wem::SubTrack rate;
        f32 last = -1.0f;
        for (const f64 t : times) {
            if (t > play.seconds + kClipSlack && !rate.times.empty())
                break;
            f32 baseRate = 0.0f;
            for (const auto& [at, v] : base)
                if (at <= t + kTimeSlack)
                    baseRate = v;
            const f32 v = baseRate * (stopping ? 1.0f : scale(t, births.rateReads));
            if (rate.times.empty() || v != last)
                StepKey(rate, t, v);
            last = v;
        }
        rateKeyed = rateKeyed || rate.times.size() != 1 || last != births.rate;
        rates.emplace_back(clipIndex, HeldToEnd(std::move(rate), play.seconds, false));
    }
    if (!squirts.empty()) {
        spec.keys.push_back(std::move(squirts));
        record.squirtAmount.animId = static_cast<u32>(spec.keys.size());
    }
    if (rateKeyed && (births.rate > 0.0f || births.stopped.rate > 0.0f)) {
        spec.keys.push_back(std::move(rates));
        record.emissionRate.animId = static_cast<u32>(spec.keys.size());
    }
}

void KeyLife(cross::Sc2BakedSprite& sprite, const LayerFit::Life& life,
             const std::vector<ClipPlay>& clips) {
    sprite.path.clear();
    if (life.places.empty())
        return;
    // A key within this share of the path's span of the line is dropped, and
    // none nearer than the least.
    constexpr f64 kSpanShare = 0.002;
    constexpr f64 kLeastTolerance = 1e-4;
    // A hold's key lies `kHoldLead` seconds before the birth it holds to,
    // where the last key lies more than `kHoldGap` before that birth.
    constexpr f64 kHoldLead = 1e-3;
    constexpr f64 kHoldGap = 2e-3;
    // A key a line through its neighbours draws within a five-hundredth of
    // the path's span is dropped, as the lib's loops drop theirs.
    f64 span = 0.0;
    for (const Vector3f& place : life.places)
        for (std::size_t l = 0; l < 3; ++l)
            span = std::max(
                span, std::abs(static_cast<f64>(place.data[l] - life.places.front().data[l])));
    const f64 tolerance = std::max(kLeastTolerance, kSpanShare * span);
    for (u32 clipIndex = 0; clipIndex < clips.size(); ++clipIndex) {
        const ClipPlay& play = clips[clipIndex];
        if (play.global)
            continue;
        u64 before = 0;
        const std::vector<std::pair<f64, u32>> fired = FiredIn(life.births, play, before);
        std::vector<std::pair<f64, Vector3f>> keys;
        for (std::size_t i = 0; i < fired.size(); ++i) {
            const f64 from = fired[i].first;
            if (from > play.seconds + kClipSlack)
                break;
            const f64 until = i + 1 < fired.size() ? fired[i + 1].first : play.seconds;
            // Held where the last life ended, up to this one's birth.
            if (!keys.empty() && keys.back().first < from - kHoldGap)
                keys.emplace_back(from - kHoldLead, keys.back().second);
            keys.emplace_back(from, life.places.front());
            for (std::size_t k = 0; k < life.places.size(); ++k) {
                const f64 at = from + static_cast<f64>(k + 1) * life.step;
                if (at > until + kTimeSlack)
                    break;
                keys.emplace_back(at, life.places[k]);
            }
        }
        if (keys.empty())
            continue;
        if (keys.front().first > kClipSlack)
            keys.insert(keys.begin(), {0.0, keys.front().second});
        if (keys.back().first < play.seconds - kClipSlack)
            keys.emplace_back(play.seconds, keys.back().second);
        // Greedy: from each kept key, as far as a line to a later one draws
        // every key between.
        std::vector<std::size_t> kept{0};
        for (std::size_t start = 0; start + 1 < keys.size();) {
            std::size_t reach = start + 1;
            for (std::size_t end = start + 2; end < keys.size(); ++end) {
                bool fits = true;
                for (std::size_t mid = start + 1; mid < end && fits; ++mid) {
                    const f64 along = (keys[mid].first - keys[start].first) /
                                      (keys[end].first - keys[start].first);
                    for (std::size_t l = 0; l < 3; ++l) {
                        const f64 from = keys[start].second.data[l], to = keys[end].second.data[l];
                        fits = fits && std::abs(from + (to - from) * along -
                                                keys[mid].second.data[l]) <= tolerance;
                    }
                }
                if (!fits)
                    break;
                reach = end;
            }
            kept.push_back(reach);
            start = reach;
        }
        wem::SubTrack track;
        track.interp = wem::Interpolation::Linear;
        for (const std::size_t k : kept) {
            track.times.push_back(static_cast<f32>(keys[k].first));
            const f32 v[3] = {keys[k].second.x, keys[k].second.y, keys[k].second.z};
            const auto* raw = reinterpret_cast<const u8*>(v);
            track.values.insert(track.values.end(), raw, raw + sizeof v);
        }
        sprite.path.emplace_back(clipIndex, std::move(track));
    }
}

void KeyBorn(cross::Sc2BakedSprite& sprite, const Births& births,
             const std::vector<ClipPlay>& clips) {
    sprite.born.clear();
    for (u32 clipIndex = 0; clipIndex < clips.size(); ++clipIndex) {
        const ClipPlay& play = clips[clipIndex];
        if (play.global)
            continue;
        u64 before = 0;
        std::vector<f32> times;
        for (const auto& [at, count] : FiredIn(births, play, before))
            if (count > 0 && at < play.seconds - kClipSlack)
                times.push_back(static_cast<f32>(std::max(at, 0.0)));
        std::sort(times.begin(), times.end());
        times.erase(std::unique(times.begin(), times.end()), times.end());
        for (const f32 at : times)
            sprite.born.emplace_back(clipIndex, at);
        if (times.empty() &&
            std::find(sprite.hidden.begin(), sprite.hidden.end(), clipIndex) == sprite.hidden.end())
            sprite.hidden.push_back(clipIndex);
    }
    std::sort(sprite.hidden.begin(), sprite.hidden.end());
}

void KeyVanish(cross::Sc2ParticleSpec& spec, const LayerFit::Life& life,
               const std::vector<ClipPlay>& clips) {
    if (life.places.empty())
        return;
    // Its last place is found a step past its life; the step after, nothing.
    const f64 lives = static_cast<f64>(life.places.size() + 1) * life.step;
    for (u32 clipIndex = 0; clipIndex < clips.size(); ++clipIndex) {
        const ClipPlay& play = clips[clipIndex];
        if (play.global)
            continue;
        u64 before = 0;
        const std::vector<std::pair<f64, u32>> fired = FiredIn(life.births, play, before);
        // Shown up to the first birth: what lives then came before the clip.
        std::vector<std::pair<f64, f32>> shown{{0.0, 1.0f}};
        for (std::size_t i = 0; i < fired.size() && fired[i].first <= play.seconds + kClipSlack;
             ++i) {
            const f64 from = fired[i].first, until = from + lives;
            if (shown.back().second == 0.0f)
                shown.emplace_back(from, 1.0f);
            if (until < play.seconds && (i + 1 == fired.size() || fired[i + 1].first > until))
                shown.emplace_back(until, 0.0f);
        }
        if (shown.size() == 1)
            continue;
        // A fade keys only the clips that stop the effect (`KeyFade`), and
        // a head is born only in those that play it: no clip has both.
        for (cross::Sc2Keyed* keyed : {&spec.colourKeys, &spec.coverageKeys}) {
            if (std::any_of(keyed->begin(), keyed->end(),
                            [&](const auto& k) { return k.first == clipIndex; }))
                continue;
            wem::SubTrack track;
            for (const auto& [at, v] : shown)
                StepKey(track, at, v);
            keyed->emplace_back(clipIndex,
                                HeldToEnd(std::move(track), static_cast<f32>(play.seconds), false));
        }
    }
}

void KeyFade(cross::Sc2ParticleSpec& spec, const Fade& fade, const std::vector<ClipPlay>& clips,
             bool defaultOn) {
    const auto keyed = [&](const std::vector<std::pair<f64, f32>>& keys, cross::Sc2Keyed& out) {
        out.clear();
        if (keys.empty())
            return;
        for (u32 clipIndex = 0; clipIndex < clips.size(); ++clipIndex) {
            const ClipPlay& play = clips[clipIndex];
            if (play.on || play.global)
                continue;
            const bool held = defaultOn && !play.stops;
            const f32 end = play.seconds;
            wem::SubTrack track;
            track.interp = wem::Interpolation::Linear;
            const auto put = [&track](f64 at, f32 v) {
                track.times.push_back(static_cast<f32>(at));
                const auto* raw = reinterpret_cast<const u8*>(&v);
                track.values.insert(track.values.end(), raw, raw + sizeof v);
            };
            if (held || end <= 0.0f) {
                put(0.0, held ? keys.back().second : keys.front().second);
            } else {
                for (std::size_t k = 0; k < keys.size(); ++k) {
                    if (keys[k].first <= end + kClipSlack) {
                        put(keys[k].first, keys[k].second);
                        continue;
                    }
                    const auto& [t0, v0] = keys[k - 1];
                    const auto& [t1, v1] = keys[k];
                    put(end, static_cast<f32>(v0 + (v1 - v0) * (end - t0) / (t1 - t0)));
                    break;
                }
            }
            out.emplace_back(clipIndex, HeldToEnd(std::move(track), end, false));
        }
    };
    keyed(fade.colour, spec.colourKeys);
    keyed(fade.coverage, spec.coverageKeys);
}

void KeyResidual(cross::Sc2ParticleSpec& spec, const Residual& residual, const Births& births,
                 const std::vector<ClipPlay>& clips) {
    if (residual.at.empty() || !(residual.life > 0.0))
        return;
    for (u32 clipIndex = 0; clipIndex < clips.size(); ++clipIndex) {
        const ClipPlay& play = clips[clipIndex];
        if (play.global)
            continue;
        u64 before = 0;
        std::vector<f64> bursts;
        for (const auto& [at, count] : FiredIn(births, play, before))
            if (count > 0 && at <= play.seconds + kClipSlack &&
                (bursts.empty() || at > bursts.back() + kTimeSlack))
                bursts.push_back(at);
        if (bursts.empty())
            continue;
        for (const auto& [keyed, factors] : {std::pair{&spec.colourKeys, &residual.colour},
                                             std::pair{&spec.coverageKeys, &residual.coverage}}) {
            // A clip a fade or a vanish keys already keeps its keys.
            if (factors->size() != residual.at.size() ||
                std::any_of(keyed->begin(), keyed->end(),
                            [&](const auto& k) { return k.first == clipIndex; }))
                continue;
            wem::SubTrack track;
            track.interp = wem::Interpolation::Linear;
            const auto put = [&track](f64 at, f32 v) {
                if (!track.times.empty() && at <= track.times.back() + kTimeSlack)
                    return;
                track.times.push_back(static_cast<f32>(at));
                const auto* raw = reinterpret_cast<const u8*>(&v);
                track.values.insert(track.values.end(), raw, raw + sizeof v);
            };
            // Each burst's life in clip time, until the next burst.
            put(0.0, factors->front());
            for (std::size_t b = 0; b < bursts.size(); ++b) {
                const f64 until = b + 1 < bursts.size() ? bursts[b + 1] : play.seconds;
                for (std::size_t i = 0; i < residual.at.size(); ++i) {
                    const f64 at = bursts[b] + residual.at[i] * residual.life;
                    if (at > until + kClipSlack)
                        break;
                    put(at, (*factors)[i]);
                }
            }
            keyed->emplace_back(clipIndex,
                                HeldToEnd(std::move(track), static_cast<f32>(play.seconds), false));
        }
    }
}

} // namespace whiteout::flakes::corn_fit
