#include "renderer/effects/d4_effect_player.h"

#include "io/d4/d4_animation.h"

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::renderer::effects {

namespace {

/// A group's AddEffectGroups nest at most this deep: data names groups in
/// cycles, which the game breaks on its own budget.
constexpr i32 kMaxDepth = 8;

/// DT_RANGE as a base and a spread [inferred from `tSpeedMultRange`'s use].
f32 Draw(const sno::d4::Range& r, particle::d3::MwcRng& rng) {
    return r.b != 0.0f ? r.a + rng.NextUnit() * r.b : r.a;
}

bool Holds(const std::vector<i32>& list, i32 v) {
    return std::find(list.begin(), list.end(), v) != list.end();
}

} // namespace

D4ItemChoice ChooseD4Items(const io::D4EffectGroupPlan& g, const io::D4EffectActor& actor,
                           particle::d3::MwcRng& rng, std::vector<bool>& played) {
    D4ItemChoice out;
    const usize n = g.items.size();
    // Each method walks `arSortedEffectIndices`; the quality cut-off that can
    // end the walk early is the highest setting here.
    const auto each = [&](auto&& pass) {
        for (usize i = 0; i < n; ++i)
            if (pass(g.items[i]))
                out.items.push_back(i);
    };
    // Methods 14 and 15: the items naming the actor's value, else the open ones.
    const auto namedElseOpen = [&](auto&& names, auto&& list) {
        bool named = false;
        for (const io::D4EffectItem& item : g.items)
            named = named || names(item);
        each([&](const io::D4EffectItem& item) { return named ? names(item) : list(item).empty(); });
    };
    switch (g.weightMethod) {
    case 2:
        each([](const io::D4EffectItem&) { return true; });
        return out;
    case 0: {
        // `sub_140A72160`: one item by weight, off the MWC stream; under flag
        // 0x1 the ones already played sit out until a single one is left.
        if (n == 0)
            return out;
        played.resize(n, false);
        const bool noRepeat = (g.flags & 0x1u) != 0;
        std::vector<usize> open;
        u32 total = 0;
        for (usize i = 0; i < n; ++i)
            if (!noRepeat || !played[i]) {
                open.push_back(i);
                total += g.items[i].weight;
            }
        if (total == 0)
            total = 1;
        const u32 word = rng.Next();
        const u32 r = (total & (total - 1)) == 0 ? word & (total - 1) : word % total;
        usize pick = 0;
        u32 sum = 0;
        for (usize i : open) {
            sum += g.items[i].weight;
            if (r < sum) {
                pick = i;
                break;
            }
        }
        if (noRepeat) {
            if (open.size() == 1)
                std::fill(played.begin(), played.end(), false);
            else
                played[pick] = true;
        }
        out.items.push_back(pick);
        return out;
    }
    case 10:
        each([&](const io::D4EffectItem& item) { return item.hash == 0 || item.hash == actor.hash; });
        break;
    case 12:
        each([&](const io::D4EffectItem& item) {
            return item.topology.empty() || Holds(item.topology, actor.topology);
        });
        break;
    case 14:
        // `sub_140A73320`: the surface under the actor; none plays the open items.
        namedElseOpen(
            [&](const io::D4EffectItem& item) { return actor.surface != -1 && Holds(item.surfaces, actor.surface); },
            [](const io::D4EffectItem& item) -> const std::vector<i32>& { return item.surfaces; });
        break;
    case 15:
        // `sub_140A73630`: the main hand's and the off hand's item types.
        namedElseOpen(
            [&](const io::D4EffectItem& item) {
                return (actor.weapons[0] != -1 && Holds(item.weaponItemTypes, actor.weapons[0])) ||
                       (actor.weapons[1] != -1 && Holds(item.weaponItemTypes, actor.weapons[1]));
            },
            [](const io::D4EffectItem& item) -> const std::vector<i32>& { return item.weaponItemTypes; });
        break;
    case 21:
        each([&](const io::D4EffectItem& item) {
            return item.variantTypes.empty() || Holds(item.variantTypes, actor.variant);
        });
        break;
    default:
        // Not ported: no group an actor reaches uses them.
        break;
    }
    out.fallback = out.items.empty();
    return out;
}

void D4EffectPlayer::Bind(std::shared_ptr<const io::D4EffectPlan> plan, u32 seed) {
    plan_ = std::move(plan);
    rng_ = particle::d3::MwcRng::Seed(seed);
    instances_.clear();
    loose_.clear();
    played_.assign(plan_ ? plan_->groups.size() : 0, {});
}

usize D4EffectPlayer::ObjectCount() const {
    usize n = loose_.size();
    for (const auto& in : instances_)
        n += in->children.size();
    return n;
}

D4EffectPlayer::Instance& D4EffectPlayer::NewInstance(i32 group, const Frame& frame, u32 overrideLink, i32 depth) {
    auto in = std::make_unique<Instance>();
    in->id = nextId_++;
    in->group = group;
    in->frame = frame;
    in->overrideLink = overrideLink;
    in->depth = depth;
    in->rng = particle::d3::MwcRng::Seed(rng_.Next());
    instances_.push_back(std::move(in));
    return *instances_.back();
}

void D4EffectPlayer::PlayEvents(std::vector<io::D4EffectEvent> events, bool repeat, D4EffectHost& host) {
    if (!plan_ || events.empty())
        return;
    Instance& in = NewInstance(-1, {}, 0, 0);
    in.events = std::move(events);
    in.repeat = repeat;
    Start(in);
    FireDue(in, host);
}

u32 D4EffectPlayer::PlayClipGroup(i32 group, f32 duration, u32 link, f32 timeScale, D4EffectHost& host) {
    if (!plan_ || group < 0 || static_cast<usize>(group) >= plan_->groups.size())
        return 0;
    Instance& in = NewInstance(group, {}, link, 0);
    in.clip = true;
    if (plan_->groups[static_cast<usize>(group)].flags & 0x20u)
        in.timeScale = timeScale;
    Start(in);
    // `AnimPermutation_PlayEffectGroup`: the group lasts the clip.
    in.end = std::round(duration * 60.0f) / 60.0f;
    FireDue(in, host);
    return in.id;
}

void D4EffectPlayer::EndClipGroup(u32 instance, D4EffectHost& host) {
    EndTree(instance, Ending::Animation, host);
}

u32 D4EffectPlayer::PlayGroup(i32 group, D4EffectHost& host) {
    if (!plan_ || group < 0 || static_cast<usize>(group) >= plan_->groups.size())
        return 0;
    Instance& in = NewInstance(group, {}, 0, 0);
    Start(in);
    FireDue(in, host);
    return in.id;
}

void D4EffectPlayer::Start(Instance& in) {
    in.time = 0.0f;
    in.end = -1.0f;
    in.stopped = false;
    in.pending.clear();
    in.subs.clear();
    const auto schedule = [&](const std::vector<io::D4EffectEvent>& events) {
        for (const io::D4EffectEvent& e : events) {
            // The chance is rolled as the event plays, off the instance's draws.
            if (e.chance < 1.0f && !(in.rng.NextUnit() < e.chance))
                continue;
            in.pending.push_back({&e, std::max(e.delay, 0.0f)});
        }
    };
    if (in.group < 0) {
        schedule(in.events);
        return;
    }
    const io::D4EffectGroupPlan& g = plan_->groups[static_cast<usize>(in.group)];
    const D4ItemChoice choice = ChooseD4Items(g, plan_->actor, in.rng, played_[static_cast<usize>(in.group)]);
    for (usize i : choice.items)
        schedule(g.items[i].events);
    if (choice.fallback)
        schedule(g.fallback.events);
    if (g.duration > 0.0f) {
        const f32 d = g.duration + Draw(g.loopDelay, in.rng);
        in.end = std::round(d * 60.0f) / 60.0f;
    }
}

void D4EffectPlayer::FireDue(Instance& in, D4EffectHost& host) {
    if (in.stopped)
        return;
    // Fired in time order; a Group event may append instances, never to this one.
    std::stable_sort(in.pending.begin(), in.pending.end(),
                     [](const Pending& a, const Pending& b) { return a.at < b.at; });
    usize fired = 0;
    while (fired < in.pending.size() && in.pending[fired].at <= in.time)
        ++fired;
    std::vector<Pending> due(in.pending.begin(), in.pending.begin() + static_cast<std::ptrdiff_t>(fired));
    in.pending.erase(in.pending.begin(), in.pending.begin() + static_cast<std::ptrdiff_t>(fired));
    const u32 id = in.id;
    for (const Pending& p : due) {
        // A Group event may grow the instance list; find this one again.
        Instance* self = Find(id);
        if (!self)
            return;
        Fire(*self, *p.event, host);
    }
}

D4EffectPlayer::Frame D4EffectPlayer::Place(const Instance& in, const io::D4EffectEvent& e) const {
    Frame f;
    const Matrix44f local = io::D4PrsMatrix(e.transform);
    const sno::d4::HardpointLink& l = e.links[0];
    const io::D4EffectGroupPlan* g =
        in.group >= 0 ? &plan_->groups[static_cast<usize>(in.group)] : nullptr;
    const io::D4EffectGroupPlan::Hardpoint* own = nullptr;
    if (g && l.hash != 0)
        for (const auto& h : g->hardpoints)
            if (h.link.hash == l.hash)
                own = &h;
    if (l.hash == io::kD4HardpointInherit && !(l.flag & 1u)) {
        f.link = in.frame.link;
        f.above = in.frame.offset;
    } else if (own) {
        f.link = in.frame.link;
        f.above = io::D4PrsMatrix(own->transform) * in.frame.offset;
    } else {
        f.link = l.hash;
    }
    f.offset = local * f.above;
    if (in.overrideLink != 0)
        f.link = in.overrideLink;
    // `Attach_CreateObject`: the owner's scale times the AddEffectGroups'
    // `vecScale`, unless `dwTriggerFlags` 0x10000.
    f.scale = (e.flags & 0x10000u) ? 1.0f : in.frame.scale;
    f.groupScale = (e.flags & 0x10000u) ? Vector3f{1.0f, 1.0f, 1.0f} : in.frame.groupScale;
    f.detached = in.frame.detached || e.doNotParent || e.spawn;
    return f;
}

void D4EffectPlayer::Fire(Instance& in, const io::D4EffectEvent& e, D4EffectHost& host) {
    const Frame f = Place(in, e);
    if (e.kind == io::D4EffectKind::Group) {
        if (e.group < 0 || in.depth + 1 > kMaxDepth)
            return;
        Frame sub = f;
        sub.scale = f.scale * e.groupScale.x;
        sub.groupScale = {f.groupScale.x * e.groupScale.x, f.groupScale.y * e.groupScale.y,
                          f.groupScale.z * e.groupScale.z};
        const u32 parent = in.id;
        // `EffectGroup_PlayItemEvent`: an override replaces every item's
        // links; an outer one holds over the group's own.
        u32 link = in.overrideLink;
        if (link == 0 && e.overrideHardpoint)
            link = e.links[0].hash;
        Instance& child = NewInstance(e.group, sub, link, in.depth + 1);
        child.timeScale = in.timeScale;
        if (e.overrideScalars)
            child.scalar = e.scalar;
        const u32 childId = child.id;
        Start(child);
        if (Instance* p = Find(parent))
            p->subs.push_back(childId);
        if (Instance* c = Find(childId))
            FireDue(*c, host);
        return;
    }
    D4EffectSpawn s;
    s.event = &e;
    s.link = f.link;
    s.offset = f.offset;
    s.local = io::D4PrsMatrix(e.transform);
    s.above = f.above;
    s.scale = f.scale * e.scale;
    s.inputScale = (e.flags & 0x10000u) ? Vector3f{e.scale, e.scale, e.scale} : f.groupScale;
    s.detached = f.detached;
    s.scalar = in.scalar.value_or(e.scalar);
    s.seed = in.rng.Next();
    const u32 object = host.Start(s);
    if (object == 0)
        return;
    in.children.push_back({object, &e, e.spawn ? 0.0f : e.duration});
}

void D4EffectPlayer::Cleanup(Instance& in, Ending ending, D4EffectHost& host) {
    for (Child& c : in.children) {
        const sno::d4::TriggerCleanup& rule = c.event->cleanup;
        switch (ending == Ending::Sequence ? rule.onSequenceEnd : rule.onAnimationEnd) {
        case 1:
            host.Remove(c.object);
            continue;
        case 2:
            host.Outro(c.object);
            c.remaining = 0.0f;
            break;
        case 3:
            host.Detach(c.object);
            break;
        default:
            break;
        }
        c.event = nullptr;
        loose_.push_back(c);
    }
    in.children.clear();
}

void D4EffectPlayer::EndTree(u32 instance, Ending ending, D4EffectHost& host) {
    Instance* in = Find(instance);
    if (!in)
        return;
    Cleanup(*in, ending, host);
    in->stopped = true;
    in->repeat = false;
    in->pending.clear();
    const std::vector<u32> subs = in->subs;
    for (u32 s : subs)
        EndTree(s, ending, host);
}

D4EffectPlayer::Instance* D4EffectPlayer::Find(u32 id) {
    for (auto& in : instances_)
        if (in->id == id)
            return in.get();
    return nullptr;
}

bool D4EffectPlayer::Idle(const Instance& in, D4EffectHost& host) {
    if (!in.pending.empty() ||
        std::any_of(in.children.begin(), in.children.end(), [&](const Child& c) { return !host.Outlives(c.object); }))
        return false;
    for (u32 s : in.subs)
        if (Find(s))
            return false;
    return true;
}

void D4EffectPlayer::Tick(f32 dt, D4EffectHost& host) {
    if (!plan_)
        return;
    // What would stand until its owner goes ends with the instance that let it
    // go: here the owner, the shown actor, never does. [my call]
    const auto age = [&](std::vector<Child>& list, f32 step, bool owned) {
        for (Child& c : list)
            if (c.remaining > 0.0f) {
                // `Attach_TickDurations`: at 0 the object gets its outro.
                c.remaining -= step;
                if (c.remaining <= 0.0f) {
                    c.remaining = 0.0f;
                    host.Outro(c.object);
                }
            }
        list.erase(std::remove_if(list.begin(), list.end(),
                                  [&](const Child& c) {
                                      if (host.Alive(c.object) && (owned || !host.Outlives(c.object)))
                                          return false;
                                      host.Remove(c.object);
                                      return true;
                                  }),
                   list.end());
    };
    // Indexed: a Group event appends instances as this walks.
    for (usize i = 0; i < instances_.size(); ++i) {
        Instance* in = instances_[i].get();
        const f32 step = dt * in->timeScale;
        in->time += step;
        const u32 id = in->id;
        FireDue(*in, host);
        in = Find(id);
        age(in->children, step, true);
        if (!in->stopped && in->end >= 0.0f && in->time >= in->end) {
            // SequenceEnded.
            Cleanup(*in, Ending::Sequence, host);
            const io::D4EffectGroupPlan& g = plan_->groups[static_cast<usize>(in->group)];
            if (!in->clip && g.duration > 0.0f && (g.flags & 0x8u)) {
                const f32 over = in->time - in->end;
                Start(*in);
                in->time = over;
                FireDue(*in, host);
                in = Find(id);
            } else {
                in->stopped = true;
                in->pending.clear();
            }
        }
        // A one-shot in a looping preview starts over once all it made has
        // ended; not sooner than a second, so a play that makes nothing does
        // not spin.
        if (in->repeat && in->time >= 1.0f && Idle(*in, host)) {
            for (const Child& c : in->children)
                host.Remove(c.object);
            in->children.clear();
            Start(*in);
            FireDue(*in, host);
        }
    }
    age(loose_, dt, false);
    instances_.erase(std::remove_if(instances_.begin(), instances_.end(),
                                    [&](const std::unique_ptr<Instance>& in) {
                                        return !in->repeat && in->children.empty() && in->pending.empty() &&
                                               (in->stopped || in->end < 0.0f);
                                    }),
                     instances_.end());
}

void D4EffectPlayer::Clear(D4EffectHost& host) {
    for (auto& in : instances_)
        for (const Child& c : in->children)
            host.Remove(c.object);
    for (const Child& c : loose_)
        host.Remove(c.object);
    instances_.clear();
    loose_.clear();
}

} // namespace whiteout::flakes::renderer::effects
