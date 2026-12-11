#include "edit/physics_game_line.h"

#include <whiteout/models/wem/physics/bake.h>
#include <whiteout/models/wem/physics/crossing.h>
#include <whiteout/models/wem/physics/switches.h>

#include <algorithm>

namespace whiteout::flakes::edit {

namespace {

/// The rule's steps: the bake's own rate.
constexpr f32 kStep = 1.0f / 30.0f;

/// Each body's switch at each 30 Hz step of @p clip, handed to @p each.
template <class Each>
void Steps(const wem::Document& document, u32 model, u32 clip, wem::SwitchScope scope, Each each) {
    const wem::SwitchReader reader(document, model, clip, scope);
    std::vector<wem::BodySwitch> previous, now;
    const f32 length = clip < document.clips.size() ? document.clips[clip].duration : 0.0f;
    for (f32 t = 0.0f; t <= length + 1e-4f; t += kStep) {
        reader.read(t, previous, now);
        if (each(reader, t, now))
            return;
        previous = now;
    }
}

} // namespace

GameLine GameLineOf(const wem::Document& document, u32 model, wem::ProfileId profile) {
    GameLine line;
    line.profile = profile;
    if (model >= document.models.size())
        return line;
    const wem::PhysicsSet& physics = document.models[model].physics;
    if (wem::GameOf(profile) == wem::Game::StarCraft) {
        // When each body goes, as the game reads it in the Clip scope.
        std::vector<wem::BodySwitch> rest;
        wem::SwitchReader(document, model, wem::kInvalidIndex, wem::SwitchScope::Clip).read(0.0f, {}, rest);
        // A body's own keys let it go in any animation (a fracture's, say).
        std::vector<u8> inDeath(physics.bodies.size(), 0);
        std::vector<u8> inOther(physics.bodies.size(), 0);
        for (u32 c = 0; c < document.clips.size(); ++c) {
            if (document.clips[c].model != model)
                continue;
            std::vector<u8>& seen = wem::IsDeathClipName(document.clips[c].name) ? inDeath : inOther;
            Steps(document, model, c, wem::SwitchScope::Clip,
                  [&](const wem::SwitchReader&, f32, const std::vector<wem::BodySwitch>& now) {
                      for (usize i = 0; i < now.size() && i < seen.size(); ++i)
                          seen[i] |= now[i].active ? 1 : 0;
                      return std::all_of(seen.begin(), seen.end(), [](u8 on) { return on != 0; });
                  });
        }
        for (usize i = 0; i < physics.bodies.size(); ++i) {
            if (i < rest.size() && rest[i].active)
                ++line.onFromStart;
            else if (inDeath[i] != 0)
                ++line.letGoInDeath;
            else if (inOther[i] != 0)
                ++line.letGoInOther;
            else
                ++line.neverOn;
        }
        // What the export's fit restates or leaves out, on a copy.
        wem::Document copy = document;
        wem::Diagnostics diagnostics;
        wem::FitPhysicsToProfile(copy, profile, diagnostics);
        for (const wem::Diagnostic& each : diagnostics.all())
            line.exportChanges.push_back(
                {each.code, each.where.kind == wem::ElementKind::PhysicsRecord ? each.where.index : 0u,
                 each.severity >= wem::Severity::Warning});
        return line;
    }
    // Warcraft III plays keys: the animations something simulates in, and
    // their bakes. Simulate's scope runs a baked clip from its source.
    for (u32 c = 0; c < document.clips.size(); ++c) {
        if (document.clips[c].model != model)
            continue;
        bool simulates = false;
        Steps(document, model, c, wem::SwitchScope::Simulate,
              [&](const wem::SwitchReader& reader, f32 t, const std::vector<wem::BodySwitch>& now) {
                  simulates = std::any_of(now.begin(), now.end(), [](const wem::BodySwitch& b) { return b.active; });
                  for (u32 k = 0; !simulates && k < physics.cloths.size(); ++k)
                      simulates = reader.clothActive(k, t);
                  return simulates;
              });
        if (!simulates)
            continue;
        ++line.simulated;
        const wem::Clip& clip = document.clips[c];
        if (clip.physics && clip.physics->baked) {
            ++line.baked;
            line.inDate += wem::BakeInDate(document, c) ? 1 : 0;
        }
    }
    return line;
}

} // namespace whiteout::flakes::edit
