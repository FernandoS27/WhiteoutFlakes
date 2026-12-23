#include "io/d4/d4_effect_resolver.h"

#include <whiteout/sno/core_toc.h>
#include <whiteout/sno/d4/actor.h>
#include <whiteout/sno/d4/effect.h>
#include <whiteout/sno/d4/game.h>

#include <algorithm>
#include <set>
#include <variant>

namespace whiteout::flakes::io {

namespace d4 = sno::d4;
using sno::SnoGroup;

namespace {

/// What an AddObject or SpawnObject of @p group makes, when the viewer draws it.
bool KindOf(i32 group, D4EffectKind& kind) {
    switch (static_cast<SnoGroup>(group)) {
    case SnoGroup::Particle:
        kind = D4EffectKind::Particle;
        return true;
    case SnoGroup::Actor:
        kind = D4EffectKind::Actor;
        return true;
    case SnoGroup::Light:
        kind = D4EffectKind::Light;
        return true;
    default:
        return false;
    }
}

/// The groups an AddObject names that a viewer has no use for (census over
/// 35,340 groups and 2,475 actors: these and the three above are all there are).
const char* DroppedGroup(i32 group) {
    switch (group) {
    case -1:
        return "none";
    case static_cast<i32>(SnoGroup::Sound):
        return "Sound";
    case static_cast<i32>(SnoGroup::AmbientSound):
        return "AmbientSound";
    case static_cast<i32>(SnoGroup::Shake):
        return "Shake";
    case static_cast<i32>(SnoGroup::Vibration):
        return "Vibration";
    case static_cast<i32>(SnoGroup::FogVolume):
        return "FogVolume";
    case static_cast<i32>(SnoGroup::Weather):
        return "Weather";
    case static_cast<i32>(SnoGroup::Explosion):
        return "Explosion";
    case static_cast<i32>(SnoGroup::MarkerSet):
        return "MarkerSet";
    case static_cast<i32>(SnoGroup::Crowd):
        return "Crowd";
    default:
        return nullptr;
    }
}

class Resolver {
public:
    Resolver(const d4::Game& game, D4EffectPlan& plan) : game_(game), plan_(plan) {}

    i32 Group(i32 sno) {
        if (auto it = plan_.groupBySno.find(sno); it != plan_.groupBySno.end())
            return it->second;
        auto g = game_.effectGroup(sno);
        if (!g) {
            plan_.groupBySno[sno] = -1;
            return -1;
        }
        // Indexed before its items resolve, so a group that names itself, or
        // one above it, links back instead of recursing.
        const i32 index = static_cast<i32>(plan_.groups.size());
        plan_.groupBySno[sno] = index;
        plan_.groups.emplace_back();
        D4EffectGroupPlan out;
        out.sno = sno;
        if (const sno::TocEntry* e = game_.find(sno))
            out.name = std::string(e->name);
        out.duration = g->duration;
        out.flags = g->flags;
        out.loopDelay = g->loopDelay;
        out.weightMethod = g->weightMethod;
        // `EffectGroup_PlayItems` walks `arSortedEffectIndices`: an item it
        // does not list never plays.
        for (i32 i : g->sortedIndices)
            if (i >= 0 && static_cast<usize>(i) < g->items.size())
                out.items.push_back(Item(g->items[static_cast<usize>(i)]));
        out.fallback = Item(g->fallback);
        for (const d4::EffectGroupHardpoint& h : g->hardpoints)
            out.hardpoints.push_back({h.link, h.transform});
        plan_.groups[static_cast<usize>(index)] = std::move(out);
        return index;
    }

    // `EffectGroup_PlayItemEvent` is handed the item's first trigger event
    // (`ptTriggerEvent[0]`); every shipped item holds one.
    D4EffectItem Item(const d4::EffectItem& item) {
        D4EffectItem out;
        out.weight = item.weight;
        out.surfaces = item.surfaces;
        out.weaponItemTypes = item.weaponItemTypes;
        out.variantTypes = item.variantTypes;
        out.topology = item.topology;
        out.hash = item.hash;
        if (!item.events.events.empty())
            Event(item.events.events.front(), out.events);
        return out;
    }

    void Event(const d4::TriggerEvent& ev, std::vector<D4EffectEvent>& out) {
        D4EffectEvent e;
        e.chance = ev.conditions.chance;
        e.delay = ev.conditions.delay;
        if (const auto* o = std::get_if<d4::AddObjectEvent>(&ev.data)) {
            if (!Kind(o->group, "AddObject", e.kind))
                return;
            e.sno = o->sno;
            e.duration = o->duration;
            e.flags = o->flags;
            e.flagsEx = o->flagsEx;
            e.cleanup = o->cleanup;
            e.links = o->links;
            e.attractorVolume = o->attractorVolume;
            e.attractorRadius = o->attractorRadius;
            e.attractorHeight = o->attractorHeight;
            e.transform = o->transform;
            e.scale = o->scale;
            e.scalar = o->scalar;
            e.doNotParent = o->doNotParent;
            e.lookHash = o->lookHash;
            e.shaderMapOverride = o->shaderMapOverride;
        } else if (const auto* s = std::get_if<d4::SpawnObjectEvent>(&ev.data)) {
            if (!Kind(s->group, "SpawnObject", e.kind))
                return;
            e.sno = s->sno;
            e.spawn = true;
            e.doNotParent = true;
            e.flags = s->flags;
            e.flagsEx = s->flagsEx;
            e.links = s->links;
            e.transform = s->transform;
            e.scale = s->scale;
            e.scalar = s->scalar;
            e.lookHash = s->lookHash;
            e.shaderMapOverride = s->shaderMapOverride;
            e.life = s->life;
        } else if (const auto* g = std::get_if<d4::AddEffectGroupEvent>(&ev.data)) {
            e.kind = D4EffectKind::Group;
            e.sno = g->effectGroup;
            e.flags = g->flags;
            e.flagsEx = g->flagsEx;
            e.links = g->links;
            e.transform = g->transform;
            e.groupScale = g->scale;
            e.scalar = g->scalar;
            e.overrideScalars = g->overrideScalars;
            e.overrideHardpoint = g->overrideHardpoint;
            e.group = e.sno >= 0 ? Group(e.sno) : -1;
        } else if (const auto* t = std::get_if<d4::AddTrailEvent>(&ev.data)) {
            e.kind = D4EffectKind::Trail;
            e.sno = t->trail;
            e.duration = t->duration;
            e.flags = t->flags;
            e.flagsEx = t->flagsEx;
            e.cleanup = t->cleanup;
            e.links[0] = t->base;
            e.scalar = t->scalar;
            e.trailLinks.push_back(t->base);
            e.trailLinks.insert(e.trailLinks.end(), t->extraLinks.begin(), t->extraLinks.end());
        } else if (const auto* r = std::get_if<d4::AddRopeEvent>(&ev.data)) {
            e.kind = D4EffectKind::Rope;
            e.sno = r->rope;
            e.duration = r->duration;
            e.flags = r->flags;
            e.flagsEx = r->flagsEx;
            e.cleanup = r->cleanup;
            e.scalar = r->scalar;
            e.ropeLinks.push_back(r->ends[0]);
            e.ropeLinks.insert(e.ropeLinks.end(), r->extra.begin(), r->extra.end());
            e.ropeLinks.push_back(r->ends[1]);
            e.links = {r->ends[0].link, r->ends[1].link};
        } else {
            ++plan_.dropped[ev.typeName.empty() ? "TriggerEvent " + std::to_string(ev.type) : ev.typeName];
            return;
        }
        out.push_back(std::move(e));
    }

private:
    bool Kind(i32 group, const char* what, D4EffectKind& kind) {
        if (KindOf(group, kind))
            return true;
        if (const char* name = DroppedGroup(group))
            ++plan_.dropped[std::string(what) + ":" + name];
        else
            ++plan_.unknown;
        return false;
    }

    const d4::Game& game_;
    D4EffectPlan& plan_;
};

} // namespace

i32 AddD4EffectGroup(const d4::Game& game, D4EffectPlan& plan, i32 sno) {
    return sno < 0 ? -1 : Resolver(game, plan).Group(sno);
}

std::vector<D4EffectEvent> ResolveD4Message(const d4::Game& game, D4EffectPlan& plan,
                                            const std::vector<d4::MsgEvent>& events, i32 msgKey) {
    std::vector<D4EffectEvent> out;
    Resolver r(game, plan);
    for (const d4::MsgEvent& m : events)
        if (m.msgKey == msgKey)
            for (const d4::TriggerEvent& ev : m.events)
                r.Event(ev, out);
    return out;
}

std::vector<i32> D4MessageKeys(const d4::Actor& actor) {
    std::set<i32> keys;
    for (const d4::MsgEvent& m : actor.events)
        keys.insert(m.msgKey);
    return {keys.begin(), keys.end()};
}

std::vector<i32> D4PlanObjects(const D4EffectPlan& plan, const std::vector<D4EffectEvent>& roots,
                               D4EffectKind kind) {
    std::set<i32> out;
    const auto take = [&](const std::vector<D4EffectEvent>& events) {
        for (const D4EffectEvent& e : events)
            if (e.kind == kind && e.sno >= 0)
                out.insert(e.sno);
    };
    take(roots);
    for (const D4EffectGroupPlan& g : plan.groups) {
        for (const D4EffectItem& it : g.items)
            take(it.events);
        take(g.fallback.events);
    }
    return {out.begin(), out.end()};
}

} // namespace whiteout::flakes::io
