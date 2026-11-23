// A host's `CORN` nodes crossed: each one's effect fitted, its clips
// played, its records assembled (P1.18, D§14).

#include "host_plan.h"

#include <cctype>
#include <set>

namespace whiteout::flakes::corn_fit {

std::optional<std::vector<u8>> ReadCornEffect(const std::string& path, const ReadFn& read) {
    std::optional<std::vector<u8>> bytes = read(path);
    if (const std::size_t dot = path.find_last_of('.');
        (!bytes || bytes->empty()) && dot != std::string::npos) {
        std::string extension = path.substr(dot);
        for (char& c : extension)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (extension == ".pkfx" || extension == ".pkb")
            bytes = read(path.substr(0, dot) + (extension == ".pkb" ? ".pkfx" : ".pkb"));
    }
    if (bytes && bytes->empty())
        bytes.reset();
    return bytes;
}

std::vector<std::string> CornTextures(const wem::Document& document, const ReadFn& read) {
    std::vector<std::string> out;
    if (document.models.empty())
        return out;
    std::set<std::string> seen;
    for (const wem::Node& node : document.models.front().nodes.nodes) {
        const auto* corn = std::get_if<wem::Wc3CornEmitterPayload>(&node.payload);
        if (node.kind != wem::NodeKind::Wc3CornEmitter || corn == nullptr ||
            !seen.insert(corn->effect.path).second)
            continue;
        const std::optional<std::vector<u8>> bytes = ReadCornEffect(corn->effect.path, read);
        if (!bytes)
            continue;
        const corn_read::ReadResult effect = corn_read::ReadEffect(*bytes);
        if (!effect.model)
            continue;
        for (const corn_read::Layer& layer : effect.model->layers)
            if (layer.Drawn())
                for (const corn_read::Renderer& renderer : layer.renderers)
                    if (renderer.enabled && !renderer.diffuse.empty() &&
                        std::find(out.begin(), out.end(), renderer.diffuse) == out.end())
                        out.push_back(renderer.diffuse);
    }
    return out;
}

std::vector<std::string> CornDistortionMaps(const wem::Document& document, const ReadFn& read) {
    std::vector<std::string> out;
    if (document.models.empty())
        return out;
    std::set<std::string> seen;
    for (const wem::Node& node : document.models.front().nodes.nodes) {
        const auto* corn = std::get_if<wem::Wc3CornEmitterPayload>(&node.payload);
        if (node.kind != wem::NodeKind::Wc3CornEmitter || corn == nullptr ||
            !seen.insert(corn->effect.path).second)
            continue;
        const std::optional<std::vector<u8>> bytes = ReadCornEffect(corn->effect.path, read);
        if (!bytes)
            continue;
        const corn_read::ReadResult effect = corn_read::ReadEffect(*bytes);
        if (!effect.model)
            continue;
        for (const corn_read::Layer& layer : effect.model->layers)
            if (layer.Drawn())
                for (const corn_read::Renderer& renderer : layer.renderers)
                    if (const corn_read::RendererProperty* map =
                            renderer.Property("Distortion.DistortionMap");
                        renderer.enabled && renderer.distortion && map != nullptr &&
                        !map->text.empty() &&
                        std::find(out.begin(), out.end(), map->text) == out.end())
                        out.push_back(map->text);
    }
    return out;
}

HostPlan::HostPlan(wem::Document& staged, const ReadFn& read, wem::Diagnostics& diagnostics,
                   const TextureName& texture, std::vector<CornNodeFate>* fates,
                   const TrailSpeed& trail, const SpriteProfile& sprite,
                   const WeatherPatch& weather)
    : staged(staged), read(read), diagnostics(diagnostics), texture(texture), fates(fates),
      trail(trail) {
    base.trail = trail;
    base.sprite = sprite;
    base.weather = weather;
    base.attributes = GameAttributes(weather);
    for (const wem::Clip& clip : staged.clips)
        base.clips.push_back({clip.duration});
}

std::vector<cross::Sc2CornCrossing> CrossCorn(
    wem::Document& staged, const ReadFn& read, wem::Diagnostics& diagnostics,
    const TextureName& texture, std::vector<CornNodeFate>* fates, const TrailSpeed& trail,
    const SpriteProfile& sprite, const WeatherPatch& weather, CornFlipbooks* flipbooks) {
    if (staged.models.empty())
        return {};
    HostPlan host(staged, read, diagnostics, texture, fates, trail, sprite, weather);
    host.flipbooks = flipbooks;
    host.base.flipbook = flipbooks != nullptr && flipbooks->bake;
    PlanNodes(host);
    SettleFirstLap(host);
    AddDeath(host);
    KeepFlipbooks(host);
    CrossNodes(host);
    return std::move(host.out);
}

} // namespace whiteout::flakes::corn_fit
