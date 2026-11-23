// One `CORN` node's crossing assembled: how each clip of its host plays the
// effect, then its records, keyed per clip (D§14).

#include "host_plan.h"

#include <whiteout/models/wem/anim/track_read.h>

#include <cstdio>

namespace whiteout::flakes::corn_fit {

void NodeCrossing::Warn(const std::string& what) const {
    host.diagnostics.warn(wem::DiagCode::FeatureDropped, node.name + ": " + what,
                          wem::ElementRef());
}

void NodeCrossing::Stop(const std::string& why) {
    Warn(why);
    plan.fate.stop = why;
    if (host.fates != nullptr)
        host.fates->push_back(plan.fate);
}

namespace {

/// A clip this close to as long as what the stop births or fades shows it all.
constexpr f64 kLengthSlack = 1e-4;
/// A multiplier's first step this close to the clip's start is at its start.
constexpr f32 kAtStart = 1e-4f;

} // namespace

bool PlayClips(NodeCrossing& x) {
    HostPlan& host = x.host;
    wem::Document& staged = host.staged;
    const u32 removal = host.removal;
    NodePlan& plan = x.plan;
    std::vector<ClipPlay>& plays = x.plays;
    if (plan.fit == nullptr) {
        x.Stop(plan.fate.stop);
        return false;
    }
    // Each clip: on as the guide has it (an added Birth as the clip it is
    // the first lap of), keyed by the node's multiplier; started once in
    // the first clip played where the guide has the effect on from the
    // model's start, else at each clip it turns the effect on in. A spawn's
    // plays where the spawn does alone.
    plays.assign(staged.clips.size(), ClipPlay{});
    bool anyOn = false;
    for (u32 c = 0; c < staged.clips.size(); ++c) {
        const wem::Clip& clip = staged.clips[c];
        ClipPlay& play = plays[c];
        play.seconds = clip.duration;
        play.global = wem::IsGlobalLoop(clip);
        play.on = c != removal && EffectOn(host, plan, c);
        if (play.on)
            play.fires = FiresIn(clip, plan.fired);
        if (c < plan.rate.size())
            play.rate = plan.rate[c];
        anyOn = anyOn || play.on;
    }
    if (!anyOn) {
        x.Stop(plan.fired != 0 ? "its spawn plays in no clip its guide has the effect on in: not carried"
                               : "its guide has the effect on in no clip: not carried");
        return false;
    }
    return true;
}

bool MarkStops(NodeCrossing& x) {
    HostPlan& host = x.host;
    wem::Document& staged = host.staged;
    const u32 removal = host.removal;
    NodePlan& plan = x.plan;
    std::vector<ClipPlay>& plays = x.plays;
    // The game stops an effect on from the model's start as a clip the
    // guide has it off in starts: Death, or Decay where Death leaves it on,
    // or the added Death of its removal (D§7.3). One the guide turns on
    // clip by clip stops as that clip ends, in whatever clip comes next,
    // which no clip can key.
    bool deathOff = false;
    for (u32 c = 0; c < plays.size(); ++c)
        deathOff =
            deathOff || (c != removal && !plays[c].on && !plays[c].global &&
                         staged.clips[c].model == 0 && ClipIs(Wc3Name(staged.clips[c]), "death"));
    bool stopped = false;
    for (u32 c = 0; c < plays.size(); ++c) {
        ClipPlay& play = plays[c];
        play.stops = plan.fired == 0 && plan.guide.defaultOn && !play.on && !play.global &&
                     staged.clips[c].model == 0 &&
                     !(deathOff && ClipIs(Wc3Name(staged.clips[c]), "decay"));
        stopped = stopped || play.stops;
    }
    const f64 stopLength = StopLength(*plan.fit);
    if (!stopped && stopLength >= 0.0)
        x.Warn(plan.fired != 0 ? "spawn timing: what is born once the effect stops: it stops as its "
                                 "spawn ends, which no clip keys: not carried (D§7.3)"
               : plan.guide.defaultOn
                   ? "spawn timing: what is born once the effect stops: no clip stops it, and "
                     "the game stops it as it removes the model once its Death has played, "
                     "which no clip keys: not carried (D§7.3)"
                   : "spawn timing: what is born once the effect stops: its guide turns it "
                     "on clip by clip, and it stops in whatever clip comes next: not carried "
                     "(D§7.3)");
    // A clip that stops it ends before what is born or fades then has
    // shown: cut there if StarCraft II removes the model as that clip ends
    // (U4). The host's clip keeps its length.
    const f64 shows = std::max(stopLength, FadeLength(*plan.fit));
    if (stopped && shows >= 0.0) {
        std::string shorter;
        bool outlasts = false;
        for (u32 c = 0; c < plays.size(); ++c) {
            if (!plays[c].stops)
                continue;
            if (plays[c].seconds + kLengthSlack >= shows) {
                outlasts = true;
                break;
            }
            char text[32];
            std::snprintf(text, sizeof text, " (%.2f s)", plays[c].seconds);
            shorter += (shorter.empty() ? "'" : ", '") + staged.clips[c].name + "'" + text;
        }
        if (!outlasts) {
            char text[32];
            std::snprintf(text, sizeof text, "%.2f", shows);
            x.Warn(std::string("spawn timing: what is born or fades once the effect stops "
                               "shows for ") +
                   text + " s, longer than " + shorter +
                   ", which stops it: cut short there if StarCraft II removes the model as it "
                   "ends (D§7.3, U4)");
        }
    }
    return true;
}

bool MarkStarts(NodeCrossing& x) {
    HostPlan& host = x.host;
    wem::Document& staged = host.staged;
    const TrailSpeed& trail = host.trail;
    const u32 starter = host.starter;
    NodePlan& plan = x.plan;
    std::vector<ClipPlay>& plays = x.plays;
    std::string& laps = x.laps;
    // An effect that does nothing once runs on through a looping clip, so
    // its rate's first birth and its spawners' birth frames do not come
    // back each lap. A spawn's starts where it fires, each lap as the game.
    const bool once = plan.guide.defaultOn && plan.fired == 0 && starter != wem::kInvalidIndex &&
                      plays[starter].on;
    for (u32 c = 0; c < plays.size(); ++c) {
        plays[c].starts = (once ? c == starter : plays[c].on) &&
                          (plan.once || plan.fired != 0 || !staged.clips[c].looping);
        if (plan.once && plan.fired == 0 && plays[c].starts && staged.clips[c].looping)
            laps += (laps.empty() ? "'" : ", '") + staged.clips[c].name + "'";
    }
    // A missile lives for its flight, Birth then Stand: what the effect
    // does once past a short Birth plays in its Stand, which wraps its
    // keys each lap (D§14.2).
    if (once && plan.once && !trail.named.empty() &&
        ClipIs(Wc3Name(staged.clips[starter]), "birth"))
        for (u32 c = 0; c < plays.size(); ++c)
            if (c != starter && plays[c].on && !plays[c].starts &&
                ClipIs(Wc3Name(staged.clips[c]), "stand")) {
                plays[c].after = plays[starter].seconds;
                if (staged.clips[c].looping)
                    laps += (laps.empty() ? "'" : ", '") + staged.clips[c].name + "'";
            }
    return true;
}

bool ReportLedger(NodeCrossing& x) {
    NodePlan& plan = x.plan;
    std::string& laps = x.laps;
    const EffectFit& fit = *x.plan.fit;
    for (const LedgerLine& line : fit.ledger) {
        x.Warn(line.layer + ": " + line.what);
        if (plan.fate.stop.empty() && line.what.find("not carried") != std::string::npos)
            plan.fate.stop = line.layer + ": " + line.what;
    }
    plan.fate.ledger = fit.ledger;
    if (!laps.empty()) {
        const std::string what = "spawn timing: what the effect does once plays on every lap of " +
                                 laps + ", which its guide turns it on in (D§14.2)";
        x.Warn(what);
        plan.fate.ledger.push_back({{}, what});
    }
    plan.fate.crossed = static_cast<u32>(fit.layers.size());
    return true;
}

bool HideWhereOff(NodeCrossing& x) {
    HostPlan& host = x.host;
    wem::Document& staged = host.staged;
    NodePlan& plan = x.plan;
    std::vector<ClipPlay>& plays = x.plays;
    cross::Sc2CornCrossing& crossing = x.crossing;
    std::vector<u32>& hidden = x.hidden;
    std::vector<u32>& starved = x.starved;
    std::vector<ClipPlay>& starvedPlays = x.starvedPlays;
    crossing.node = plan.node;
    // A baked layer's sprites hide where the guide has the effect off;
    // the first of each, by layer, for its riders.
    for (u32 c = 0; c < plays.size(); ++c)
        if (!plays[c].on && !plays[c].global && staged.clips[c].model == 0)
            hidden.push_back(c);
    // A clip whose multiplier holds 0 throughout births nothing that reads
    // it: a bake born by it is absent there, its riders with it (F6).
    starvedPlays = plays;
    for (u32 c = 0; c < plays.size(); ++c) {
        const auto& rate = plays[c].rate;
        if (!plays[c].on || rate.empty() || rate.front().first > kAtStart ||
            std::any_of(rate.begin(), rate.end(),
                        [](const auto& step) { return step.second > 0.0f; }))
            continue;
        starved.push_back(c);
        starvedPlays[c].on = starvedPlays[c].starts = starvedPlays[c].stops = false;
    }
    return true;
}

bool TakeHeads(NodeCrossing& x) {
    std::vector<ClipPlay>& plays = x.plays;
    const EffectFit& fit = *x.plan.fit;
    cross::Sc2CornCrossing& crossing = x.crossing;
    std::map<std::string, std::size_t>& spritesOf = x.spritesOf;
    // The heads that draw nothing, for their riders (D§12.3).
    for (const LayerFit& head : fit.heads) {
        spritesOf.emplace(head.layer, crossing.sprites.size());
        for (std::size_t k = 0; k < head.sprites.size(); ++k) {
            cross::Sc2BakedSprite sprite = head.sprites[k];
            // One that lives and dies, keyed in the clips the host plays.
            if (k < head.lives.size())
                KeyLife(sprite, head.lives[k], plays);
            crossing.sprites.push_back(std::move(sprite));
        }
    }
    return true;
}

bool TakeLayers(NodeCrossing& x) {
    HostPlan& host = x.host;
    const TextureName& texture = host.texture;
    NodePlan& plan = x.plan;
    std::vector<ClipPlay>& plays = x.plays;
    const EffectFit& fit = *x.plan.fit;
    cross::Sc2CornCrossing& crossing = x.crossing;
    std::vector<u32>& hidden = x.hidden;
    std::vector<u32>& starved = x.starved;
    std::set<std::string>& multiplied = x.multiplied;
    std::map<std::string, std::size_t>& spritesOf = x.spritesOf;
    std::map<std::string, std::size_t>& firstOf = x.firstOf;
    std::vector<std::pair<std::size_t, LayerFit::Trail>>& links = x.links;
    u32& records = x.records;
    for (const LayerFit& layer : fit.layers) {
        if (!layer.riding.empty())
            continue;
        firstOf.emplace(layer.layer, crossing.particles.size());
        for (std::size_t k = 0; k < layer.particles.size(); ++k) {
            if (k < layer.trails.size() && !layer.trails[k].layer.empty())
                links.emplace_back(crossing.particles.size(), layer.trails[k]);
            cross::Sc2ParticleSpec spec = layer.particles[k];
            if (k < layer.births.size())
                KeyBirths(spec, layer.births[k], plays);
            if (k < layer.fades.size())
                KeyFade(spec, layer.fades[k], plays, plan.guide.defaultOn);
            if (k < layer.residuals.size() && k < layer.births.size())
                KeyResidual(spec, layer.residuals[k], layer.births[k], plays);
            if (k < layer.flipbooks.size() && !layer.flipbooks[k].name.empty())
                spec.look.texture = layer.flipbooks[k].name;
            else if (texture && !spec.look.texture.empty())
                spec.look.texture = texture(spec.look.texture);
            crossing.particles.push_back(std::move(spec));
            ++records;
        }
        if (!layer.sprites.empty())
            spritesOf.emplace(layer.layer, crossing.sprites.size());
        if (layer.bornByMultiplier && !starved.empty())
            multiplied.insert(layer.layer);
        for (std::size_t k = 0; k < layer.sprites.size(); ++k) {
            cross::Sc2BakedSprite sprite = layer.sprites[k];
            sprite.hidden = hidden;
            if (layer.bornByMultiplier) {
                sprite.hidden.insert(sprite.hidden.end(), starved.begin(), starved.end());
                std::sort(sprite.hidden.begin(), sprite.hidden.end());
            }
            // One that lives and dies, born in the clips the host plays.
            if (k < layer.lives.size())
                KeyBorn(sprite, layer.lives[k].births, plays);
            if (texture && !sprite.look.texture.empty())
                sprite.look.texture = texture(sprite.look.texture);
            crossing.sprites.push_back(std::move(sprite));
        }
    }
    for (const auto& [record, trail] : links)
        if (const auto it = firstOf.find(trail.layer); it != firstOf.end())
            crossing.particles[record].trailChild = static_cast<i32>(it->second + trail.record);
    return true;
}

bool TakeStrips(NodeCrossing& x) {
    HostPlan& host = x.host;
    const TextureName& texture = host.texture;
    std::vector<ClipPlay>& plays = x.plays;
    const EffectFit& fit = *x.plan.fit;
    cross::Sc2CornCrossing& crossing = x.crossing;
    u32& records = x.records;
    // Each layer's strips, their births keyed (D§13); a rider's ride its
    // sprites, below.
    for (const LayerFit& layer : fit.layers)
        for (const LayerFit::Strip& strip : layer.strips) {
            if (!layer.riding.empty())
                break;
            cross::Sc2ParticleSpec spec = strip.record;
            KeyBirths(spec, strip.births, plays);
            std::string why;
            if (std::optional<cross::Sc2RibbonSpec> ribbon =
                    RibbonOf(spec, why, [](std::string) {})) {
                if (texture && !ribbon->look.texture.empty())
                    ribbon->look.texture = texture(ribbon->look.texture);
                ribbon->textureTurns = strip.textureTurns;
                crossing.ribbons.push_back(std::move(*ribbon));
                ++records;
            }
        }
    return true;
}

bool TakeRiders(NodeCrossing& x) {
    HostPlan& host = x.host;
    const TextureName& texture = host.texture;
    NodePlan& plan = x.plan;
    std::vector<ClipPlay>& plays = x.plays;
    const EffectFit& fit = *x.plan.fit;
    cross::Sc2CornCrossing& crossing = x.crossing;
    std::vector<ClipPlay>& starvedPlays = x.starvedPlays;
    std::set<std::string>& multiplied = x.multiplied;
    std::map<std::string, std::size_t>& spritesOf = x.spritesOf;
    u32& records = x.records;
    // Each rider on the sprite whose place it is handed, keyed with its
    // births.
    for (const LayerFit& layer : fit.layers)
        for (const LayerFit::Ride& ride : layer.riding) {
            const auto firstSprite = spritesOf.find(ride.layer);
            if (firstSprite == spritesOf.end() ||
                firstSprite->second + ride.sprite >= crossing.sprites.size())
                continue;
            cross::Sc2BakedSprite& sprite = crossing.sprites[firstSprite->second + ride.sprite];
            const std::vector<ClipPlay>& ridePlays =
                multiplied.count(ride.layer) != 0 ? starvedPlays : plays;
            const LayerFit::Life* life = nullptr;
            for (const LayerFit& head : fit.heads)
                if (ride.vanishes && head.layer == ride.layer && ride.sprite < head.lives.size())
                    life = &head.lives[ride.sprite];
            for (std::size_t k = 0; k < layer.particles.size(); ++k) {
                cross::Sc2ParticleSpec spec = layer.particles[k];
                if (k < ride.births.size())
                    KeyBirths(spec, ride.births[k], ridePlays);
                if (k < layer.fades.size())
                    KeyFade(spec, layer.fades[k], plays, plan.guide.defaultOn);
                if (life != nullptr)
                    KeyVanish(spec, *life, plays);
                if (k < layer.residuals.size() && k < ride.births.size())
                    KeyResidual(spec, layer.residuals[k], ride.births[k], ridePlays);
                if (k < layer.flipbooks.size() && !layer.flipbooks[k].name.empty())
                    spec.look.texture = layer.flipbooks[k].name;
                else if (texture && !spec.look.texture.empty())
                    spec.look.texture = texture(spec.look.texture);
                sprite.riders.push_back(std::move(spec));
                ++records;
            }
            for (std::size_t k = 0; k < layer.strips.size() && k < ride.strips.size(); ++k) {
                cross::Sc2ParticleSpec spec = layer.strips[k].record;
                KeyBirths(spec, ride.strips[k], ridePlays);
                std::string why;
                if (std::optional<cross::Sc2RibbonSpec> ribbon =
                        RibbonOf(spec, why, [](std::string) {})) {
                    if (texture && !ribbon->look.texture.empty())
                        ribbon->look.texture = texture(ribbon->look.texture);
                    ribbon->textureTurns = layer.strips[k].textureTurns;
                    sprite.ribbons.push_back(std::move(*ribbon));
                    ++records;
                }
            }
        }
    return true;
}

namespace {

struct NodeStage {
    const char* name;
    bool (*run)(NodeCrossing&);
};

constexpr NodeStage kNodeStages[] = {
    {"PlayClips", PlayClips},       {"MarkStops", MarkStops},       {"MarkStarts", MarkStarts},
    {"ReportLedger", ReportLedger}, {"HideWhereOff", HideWhereOff}, {"TakeHeads", TakeHeads},
    {"TakeLayers", TakeLayers},     {"TakeStrips", TakeStrips},     {"TakeRiders", TakeRiders},
};

void CrossNode(HostPlan& host, NodePlan& plan) {
    NodeCrossing x{host, plan, host.staged.models.front().nodes.nodes[plan.node]};
    for (const NodeStage& stage : kNodeStages)
        if (!stage.run(x))
            return;
    plan.fate.records = x.records;
    if (host.fates != nullptr)
        host.fates->push_back(plan.fate);
    if (!x.crossing.particles.empty() || !x.crossing.sprites.empty() || !x.crossing.ribbons.empty())
        host.out.push_back(std::move(x.crossing));
}

} // namespace

void CrossNodes(HostPlan& host) {
    for (NodePlan& plan : host.plans)
        CrossNode(host, plan);
}

} // namespace whiteout::flakes::corn_fit
