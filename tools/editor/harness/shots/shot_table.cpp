#include "harness/shots/shot_table.h"

#include <cstdio>
#include <string>

namespace whiteout::flakes::shots {

namespace {

constexpr const ShotScenario* kScenarios[] = {
    &kShellShots, &kEffectsShots, &kNodesShots,   &kMaterialsShots,  &kMeshShots,    &kSkinShots,
    &kProfilesShots, &kPhysicsShots, &kUvShots, &kAnimationsShots, &kNormalsShots, &kWorkshopShots,
    &kPreviewShots, &kFitCurvesShots,
};

void Quoted(std::string& out, std::string_view text) {
    out += '"';
    for (const char c : text) {
        if (c == '"' || c == '\\') {
            out += '\\';
            out += c;
        } else if (static_cast<unsigned char>(c) < 0x20) {
            char escaped[8];
            std::snprintf(escaped, sizeof escaped, "\\u%04x", static_cast<unsigned>(c));
            out += escaped;
        } else {
            out += c;
        }
    }
    out += '"';
}

/// @p text cut at @p at, as a JSON array of the non-empty parts.
void Split(std::string& out, std::string_view text, char at) {
    out += '[';
    bool first = true;
    while (!text.empty()) {
        const usize end = text.find(at);
        const std::string_view part = text.substr(0, end);
        if (!part.empty()) {
            if (!first)
                out += ',';
            Quoted(out, part);
            first = false;
        }
        text = end == std::string_view::npos ? std::string_view() : text.substr(end + 1);
    }
    out += ']';
}

} // namespace

std::span<const ShotScenario* const> ShotScenarios() {
    return kScenarios;
}

bool IsListedShot(std::string_view name) {
    for (const ShotScenario* scenario : kScenarios)
        for (const ShotInstance& shot : scenario->instances)
            if (shot.name == name)
                return true;
    return false;
}

std::optional<bool> OpenListed(const ShotHost& host, std::string_view panel) {
    for (const ShotScenario* scenario : kScenarios)
        if (scenario->open)
            for (const ShotInstance& shot : scenario->instances)
                if (shot.name == panel)
                    return scenario->open(host, panel);
    return std::nullopt;
}

std::optional<bool> AfterSettleListed(const ShotHost& host, std::string_view panel) {
    for (const ShotScenario* scenario : kScenarios)
        if (scenario->afterSettle)
            for (const ShotInstance& shot : scenario->instances)
                if (shot.name == panel)
                    return scenario->afterSettle(host, panel);
    return std::nullopt;
}

i32 PrintShotList() {
    for (const ShotScenario* scenario : kScenarios) {
        for (const ShotInstance& shot : scenario->instances) {
            std::string line = "{\"id\":";
            Quoted(line, shot.id.empty() ? shot.name : shot.id);
            line += ",\"panel\":";
            Quoted(line, shot.name);
            line += ",\"scenario\":";
            Quoted(line, scenario->name);
            line += ",\"args\":";
            Split(line, shot.args, ' ');
            line += ",\"model\":";
            Split(line, shot.model, '|');
            line += ",\"env\":{";
            std::string_view env = shot.env;
            bool first = true;
            while (!env.empty()) {
                const usize end = env.find('\n');
                const std::string_view pair = env.substr(0, end);
                const usize eq = pair.find('=');
                if (!first)
                    line += ',';
                Quoted(line, pair.substr(0, eq));
                line += ':';
                Quoted(line, eq == std::string_view::npos ? std::string_view() : pair.substr(eq + 1));
                first = false;
                env = end == std::string_view::npos ? std::string_view() : env.substr(end + 1);
            }
            line += "},\"byEye\":";
            Quoted(line, shot.byEye);
            line += "}\n";
            std::fputs(line.c_str(), stdout);
        }
    }
    std::fflush(stdout);
    return 0;
}

} // namespace whiteout::flakes::shots
