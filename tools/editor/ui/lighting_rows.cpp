#include "ui/lighting_rows.h"

#include "localization.h"
#include "number_fields.h"
#include "renderer/dnc/dnc_catalog.h"
#include "renderer/dnc/dnc_service.h"
#include "renderer/model/model_loader.h"
#include "renderer/render_service.h"
#include "renderer/render_settings.h"
#include "renderer/scene_manager.h"
#include "renderer/shadow/shadow_service.h"
#if WDX_ENABLE_D4
#include "io/d4/d4_weather.h"
#endif
#if WDX_ENABLE_M2
#include "io/wow/place_names.h"
#include "renderer/profiles/wow/wow_shadow.h"
#include "renderer/profiles/wow/wow_zone_light.h"
#endif
#if WDX_ENABLE_M3
#include "renderer/profiles/sc2_heroes/sc2_light_rig.h"
#include "renderer/profiles/sc2_heroes/sc2_event_data.h"
#include "renderer/profiles/sc2_heroes/sc2_model_catalog.h"
#endif
#include "settings/setting_descriptors.h"
#include "ui/pick_lists.h"
#include "ui/setting_rows.h"
#include "ui/ui_metrics.h"
#include "ui/wc3_tileset.h"
#include "ui/widgets.h"

#include <imgui.h>

#include <algorithm>
#include <cstdio>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace whiteout::flakes::ui {

namespace dnc = renderer::dnc;
namespace shadow = renderer::shadow;

namespace {

using renderer::RenderSettings;

constexpr std::array<const char*, 4> kIblKeys = {"ibl.portrait", "ibl.daynight", "ibl.dungeon", "ibl.sunset"};
/// `AoMethod`'s names, in its order.
constexpr std::array<const char*, 2> kAoMethodKeys = {"aomethod.gtao", "aomethod.assao"};
/// Off, then one to three cascades.
constexpr std::array<const char*, 4> kShadowKeys = {"shadow.off", "shadow.1", "shadow.2", "shadow.3"};
constexpr i32 kMaxShadowCascades = 3;

/// One of @p names, or @p byDefault for none, into @p current. True when
/// another was taken.
[[maybe_unused]] bool WeatherRow(const std::vector<std::string>& names, const char* byDefault, const char* tipKey,
                                 std::string& current) {
    if (names.empty()) {
        ImGui::TextDisabled("%s", i18n::tr("settings.general.weather.unloaded"));
        return false;
    }
    bool changed = false;
    ImGui::SetNextItemWidth(ui::kSettingsWideFieldWidth);
    if (ui::SearchCombo combo(i18n::tr("settings.general.weather"), current.empty() ? byDefault : current.c_str(),
                              names.size() + 1);
        combo) {
        if (combo.Row(byDefault, current.empty())) {
            current.clear();
            changed = true;
        }
        for (const std::string& name : names)
            if (combo.Row(name.c_str(), name == current)) {
                current = name;
                changed = true;
            }
    }
    ImGui::SetItemTooltip("%s", i18n::tr(tipKey));
    return changed;
}

/// A time of day in minutes, as a clock.
[[maybe_unused]] bool ClockRow(const char* tipKey, u32& current) {
    i32 minutes = static_cast<i32>(current);
    char clock[16];
    std::snprintf(clock, sizeof(clock), "%02d:%02d", minutes / 60, minutes % 60);
    const bool changed = ui::SliderInt(i18n::tr("settings.general.wow_time"), &minutes, 0, 1439, clock,
                                       ImGuiSliderFlags_AlwaysClamp);
    ImGui::SetItemTooltip("%s", i18n::tr(tipKey));
    if (changed)
        current = static_cast<u32>(minutes);
    return changed;
}

} // namespace

bool TakesExposure(renderer::RenderService& service, const renderer::SceneManager& scene) {
    switch (scene.Product()) {
    case ProductId::Wow:
    case ProductId::D3:
        // Both composite in gamma, straight to the picture.
        return false;
    case ProductId::Neutral:
    case ProductId::Wc3:
        return service.EffectiveRenderMode(scene) == RenderMode::HD || service.EffectiveSceneHdrInSd(scene);
    default:
        return true;
    }
}

bool Wc3TimeOfDayRows(renderer::RenderService& service) {
    bool changed = false;
    if (auto* dnc = service.GetDncService()) {
        const f32 hoursPerDay = dnc->GetHoursPerDay();
        f32 tod = dnc->GetTimeOfDay();
        if (ui::SliderFloat(i18n::tr("settings.general.time_of_day"), &tod, 0.0f, hoursPerDay, "%.2f h",
                            ImGuiSliderFlags_AlwaysClamp)) {
            dnc->SetTimeOfDay(tod);
            changed = true;
        }
        bool animating = dnc->GetTodScale() > 0.0f;
        if (ImGui::Checkbox(i18n::tr("settings.general.animate_tod"), &animating)) {
            dnc->SetTodScale(animating ? 1.0f : 0.0f);
            changed = true;
        }
    }
    return changed;
}

bool Wc3IblRow(RenderSettings& render) {
    i32 sel = static_cast<i32>(render.GetIblMode());
    if (!ui::KeyCombo(i18n::tr("settings.general.ibl"), sel, kIblKeys))
        return false;
    render.SetIblMode(static_cast<IblMode>(sel));
    return true;
}

bool Wc3ShadowRow(renderer::RenderService& service) {
    auto* shadow = service.GetShadowService();
    i32 sel = (shadow && shadow->IsEnabled()) ? std::clamp(shadow->Params().cascadeCount, 0, kMaxShadowCascades) : 0;
    const bool picked = ui::KeyCombo(i18n::tr("settings.general.shadows"), sel, kShadowKeys);
    ImGui::SetItemTooltip("%s", i18n::tr("settings.general.shadows.tip"));
    if (!picked || !shadow)
        return false;
    shadow::ShadowParams p = shadow->Params();
    p.enabled = sel > 0;
    p.cascadeCount = sel > 0 ? sel : 1;
    shadow->SetParams(p);
    return true;
}

bool Wc3AoRows(RenderSettings& render) {
    bool changed = false;
    ImGui::BeginDisabled(!render.AoEnabled());
    i32 method = static_cast<i32>(render.GetAoMethod());
    if (ui::KeyCombo(i18n::tr("settings.general.ao_method"), method, kAoMethodKeys)) {
        render.SetAoMethod(static_cast<AoMethod>(method));
        changed = true;
    }
    ImGui::SetItemTooltip("%s", i18n::tr("settings.general.ao_method.tip"));
    if (render.GetAoMethod() == AoMethod::Assao)
        changed |= ui::SettingCheckbox(render, settings::kAoFullUpClose);
    ImGui::EndDisabled();
    return changed;
}

bool Wc3LightRigRows(renderer::RenderService& service) {
    bool changed = false;
    // The stock DNC set is small and fully enumerable (dnc_catalog.h), so this
    // is two combos instead of a free-text path: which light rig, and which mod
    // layer to read it from. A path the catalog does not know — an older ini, a
    // hand-edited one — still shows and still loads.
    if (auto* dnc = service.GetDncService()) {
        // Until one is picked, it is the tileset's.
        const auto catalog = dnc::DncCatalog();
        const std::string current = dnc->UnitMdlPath();
        const bool followed = dnc::DncFollowsTileset(current);
        const i32 sel = dnc::DncCatalogIndexOf(dnc->RigPath());
        const dnc::DncVariant variant = dnc::DncVariantOf(current);
        char follow[160];
        std::snprintf(follow, sizeof(follow), i18n::tr("settings.general.dnc_from_tileset"),
                      ui::TilesetLabel(io::GetCurrentTileset()));

        ImGui::SetNextItemWidth(ui::kSettingsWideFieldWidth);
        const std::string preview = followed ? follow : sel >= 0 ? dnc::DncEntryLabel(catalog[sel]) : current;
        if (ImGui::BeginCombo(i18n::tr("settings.general.dnc_model"), preview.c_str())) {
            if (ImGui::Selectable(follow, followed)) {
                dnc->SetUnitMdl(dnc::DncPathForVariant({}, variant));
                changed = true;
            }
            ImGui::Separator();
            for (usize i = 0; i < catalog.size(); ++i) {
                const auto& e = catalog[i];
                if (ImGui::Selectable(dnc::DncEntryLabel(e).c_str(), !followed && static_cast<i32>(i) == sel)) {
                    dnc->SetUnitMdl(dnc::DncPathForVariant(e.path, variant));
                    changed = true;
                }
                if (ImGui::IsItemHovered()) {
                    std::string letters;
                    for (const auto& ts : dnc::DncTilesets())
                        if (ts.family == e.family)
                            letters += ts.code;
                    ImGui::SetTooltip("%.*s\n%s %s", static_cast<i32>(e.path.size()), e.path.data(),
                                      i18n::tr("settings.general.dnc_tilesets"), ui::TilesetLabels(letters).c_str());
                }
            }
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        if (ImGui::Button(i18n::tr("settings.general.dnc_reset"))) {
            dnc->SetUnitMdl({});
            changed = true;
        }

        // Auto follows the scene's art tier; SD/HD/DE pin the path to one layer.
        // Only Lordaeron's legacy target rig is SD-only, so the overlay entries
        // are greyed out rather than hidden.
        const bool hasSd = sel < 0 || catalog[sel].hasSd;
        const bool hasHd = sel < 0 || catalog[sel].hasHd;
        const bool hasDe = sel < 0 || catalog[sel].hasDe;
        const char* variantLabels[] = {i18n::tr("settings.general.dnc_variant_auto"), "SD", "HD", "DE"};
        ImGui::SetNextItemWidth(ui::kSettingsWideFieldWidth);
        if (ImGui::BeginCombo(i18n::tr("settings.general.dnc_variant"), variantLabels[static_cast<usize>(variant)])) {
            const bool enabled[] = {true, hasSd, hasHd, hasDe};
            for (usize i = 0; i < std::size(variantLabels); ++i) {
                ImGui::BeginDisabled(!enabled[i]);
                if (ImGui::Selectable(variantLabels[i], i == static_cast<usize>(variant))) {
                    dnc->SetUnitMdl(dnc::DncPathForVariant(current, static_cast<dnc::DncVariant>(i)));
                    changed = true;
                }
                ImGui::EndDisabled();
            }
            ImGui::EndCombo();
        }
    }
    return changed;
}

// The light InGame shades with, each game's from the lights its editor files
// under LightGroup:Tilesets, as the install the last model came from has them,
// and under them its portraits' once the model catalog has been read.
bool Sc2TilesetRows([[maybe_unused]] renderer::RenderService& service, [[maybe_unused]] std::optional<bool> only) {
    bool changed = false;
#if WDX_ENABLE_M3
    RenderSettings& render = service.Settings();
    const auto& rigs = service.Loader().Sc2LightRigs();
    if (rigs.Tilesets(false).empty() && rigs.Tilesets(true).empty()) {
        ImGui::TextDisabled("%s", i18n::tr("settings.general.sc2_light.unloaded"));
        return false;
    }
    auto& catalog = service.Loader().Sc2Catalog();
    const renderer::profiles::sc2_heroes::Sc2EventData* data = catalog.Loaded() ? catalog.Events() : nullptr;
    for (const bool heroes : {false, true}) {
        const auto& ids = rigs.Tilesets(heroes);
        if (ids.empty() || (only && *only != heroes))
            continue;
        const std::string& current = render.Sc2TilesetLight(heroes);
        // A portrait's own light, while the scene has one.
        const std::string& portrait = service.Scene().Sc2PortraitLight();
        const std::string_view fallback = heroes == rigs.Heroes() && !portrait.empty()
                                              ? std::string_view(portrait)
                                              : renderer::profiles::sc2_heroes::DefaultTileset(heroes);
        static const std::vector<std::string> kNone;
        const auto& daily = data ? data->dailyLights[heroes ? 1 : 0] : kNone;
        std::vector<std::string> campaign;
        std::copy_if(daily.begin(), daily.end(), std::back_inserter(campaign), [&](const std::string& id) {
            return std::find(ids.begin(), ids.end(), id) == ids.end();
        });
        char byDefault[160];
        std::snprintf(byDefault, sizeof(byDefault), "%s (%.*s)", i18n::tr("settings.general.sc2_light_default"),
                      static_cast<i32>(fallback.size()), fallback.data());
        ImGui::SetNextItemWidth(ui::kSettingsWideFieldWidth);
        const char* label = i18n::tr(heroes ? "settings.general.heroes_light" : "settings.general.sc2_light");
        if (ImGui::BeginCombo(label, current.empty() ? byDefault : current.c_str())) {
            if (ImGui::Selectable(byDefault, current.empty())) {
                render.SetSc2TilesetLight(heroes, {});
                changed = true;
            }
            const auto list = [&](const std::vector<std::string>& lights) {
                for (const std::string& id : lights) {
                    if (ImGui::Selectable(id.c_str(), id == current)) {
                        render.SetSc2TilesetLight(heroes, id);
                        changed = true;
                    }
                }
            };
            list(ids);
            // The campaigns' lights that change over the day.
            if (!campaign.empty()) {
                ImGui::SeparatorText(i18n::tr("settings.general.wow_time"));
                list(campaign);
            }
            if (data && !data->portraitLights[heroes ? 1 : 0].empty()) {
                ImGui::SeparatorText(i18n::tr("settings.general.sc2_light.portraits"));
                list(data->portraitLights[heroes ? 1 : 0]);
            }
            ImGui::EndCombo();
        }
        ImGui::SetItemTooltip("%s", i18n::tr("settings.general.sc2_light.tip"));
        if (std::find(daily.begin(), daily.end(), render.Sc2TilesetLight(heroes)) != daily.end()) {
            u32 minutes = render.Sc2TimeOfDayMinutes();
            ImGui::PushID(heroes ? "heroes" : "sc2");
            if (ClockRow("settings.general.sc2_time.tip", minutes)) {
                render.SetSc2TimeOfDayMinutes(minutes);
                changed = true;
            }
            ImGui::PopID();
        }
    }
#endif
    return changed;
}

bool D3WeatherRow([[maybe_unused]] renderer::RenderService& service) {
    bool changed = false;
#if WDX_ENABLE_D3
    static const std::vector<std::string> none;
    const bool here = service.Scene().Product() == ProductId::D3;
    std::string name = service.Settings().D3Weather();
    changed = WeatherRow(here ? service.Loader().D3WeatherNames() : none,
                         i18n::tr("settings.general.sc2_light_default"), "settings.general.d3_weather.tip", name);
    if (changed)
        service.Settings().SetD3Weather(std::move(name));
#endif
    return changed;
}

bool D4WeatherRows([[maybe_unused]] renderer::RenderService& service) {
    bool changed = false;
#if WDX_ENABLE_D4
    static const std::vector<std::string> none;
    RenderSettings& render = service.Settings();
    auto& loader = service.Loader();
    const bool here = service.Scene().Product() == ProductId::D4;
    const std::string byDefault = std::string(i18n::tr("settings.general.sc2_light_default")) + " (" +
                                  std::string(io::D4Weathers::kDefault) + ")";
    std::string name = render.D4Weather();
    if (WeatherRow(here ? loader.D4Weathers().Names(loader.D4Cache()) : none, byDefault.c_str(),
                   "settings.general.d4_weather.tip", name)) {
        render.SetD4Weather(std::move(name));
        changed = true;
    }
    u32 minutes = render.D4TimeOfDayMinutes();
    if (ClockRow("settings.general.d4_time.tip", minutes)) {
        render.SetD4TimeOfDayMinutes(minutes);
        changed = true;
    }
#endif
    return changed;
}

// 12.1's Shadow Quality: each preset sets the shadow mode, the map's size, soft
// shadows and the cascades together. Shadow mapping itself is not part of one.
bool WowShadowRow([[maybe_unused]] RenderSettings& render) {
    bool changed = false;
#if WDX_ENABLE_M2
    namespace wow = renderer::profiles::wow;
    static const char* const kQualities[wow::kWowShadowQualityCount] = {
        "settings.general.wow_shadows.0", "settings.general.wow_shadows.1",
        "settings.general.wow_shadows.2", "settings.general.wow_shadows.3",
        "settings.general.wow_shadows.4", "settings.general.wow_shadows.5"};
    const i32 current = wow::WowShadowQualityOf(render.GetWowShadows());
    const char* preview =
        current < 0 ? "settings.general.wow_shadows.custom" : kQualities[current];
    if (ImGui::BeginCombo(i18n::tr("settings.general.wow_shadows"), i18n::tr(preview))) {
        for (u32 q = 0; q < wow::kWowShadowQualityCount; ++q) {
            if (ImGui::Selectable(i18n::tr(kQualities[q]), static_cast<i32>(q) == current)) {
                RenderSettings::WowShadows s = wow::WowShadowQuality(q);
                s.useShadowMapping = render.GetWowShadows().useShadowMapping;
                render.SetWowShadows(s);
                changed = true;
            }
        }
        ImGui::EndCombo();
    }
    ImGui::SetItemTooltip("%s", i18n::tr("settings.general.wow_shadows.tip"));
#endif
    return changed;
}

// 12.1's SSAO dropdown, which only means something while the shadows are on.
bool WowSsaoRow([[maybe_unused]] RenderSettings& render) {
    bool changed = false;
#if WDX_ENABLE_M2
    namespace wow = renderer::profiles::wow;
    static const char* const kLevels[wow::kWowSsaoLevelCount] = {
        "settings.general.wow_ssao.0", "settings.general.wow_ssao.1", "settings.general.wow_ssao.2",
        "settings.general.wow_ssao.3", "settings.general.wow_ssao.4"};
    const u32 current = render.WowSsao();
    ImGui::BeginDisabled(!wow::WowShadowsEnabled(render.GetWowShadows()));
    if (ImGui::BeginCombo(i18n::tr("settings.general.wow_ssao"), i18n::tr(kLevels[current]))) {
        for (u32 level = 0; level < wow::kWowSsaoLevelCount; ++level) {
            if (ImGui::Selectable(i18n::tr(kLevels[level]), level == current)) {
                render.SetWowSsao(level);
                changed = true;
            }
        }
        ImGui::EndCombo();
    }
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("%s", i18n::tr("settings.general.wow_ssao.tip"));
#endif
    return changed;
}

#if WDX_ENABLE_M2
namespace {

/// `Kul Tiras (1643)`: for a list that is of rows, not of places.
std::string WithId(const io::wow::NamedRow& row) {
    return row.name + " (" + std::to_string(row.id) + ")";
}

/// The game's own places. One sets where the models stand, and in which area.
bool WowPlaceRow(RenderSettings& render, const io::wow::LightTables& tables, const io::wow::PlaceNames& names) {
    using Place = RenderSettings::WowZonePlace;
    const Place place = render.GetWowZonePlace();
    const auto stand = [&render](const Place& at, u32 light, u32 area) {
        render.SetWowZonePlace(at);
        render.SetWowLightId(light);
        RenderSettings::WowPlayerState state = render.GetWowPlayerState();
        state.areaId = area;
        render.SetWowPlayerState(state);
    };

    const char* byDefault = i18n::tr("settings.general.wow_place.default");
    const bool untouched = place == Place{};
    std::string preview = byDefault;
    if (const io::wow::PlaceRow* picked = names.FindPlace(place.placeId)) {
        preview = picked->name;
    } else if (!untouched) {
        const io::wow::PlaceRow* around = names.PlaceAround(place.mapId, {place.x, place.y, place.z});
        const std::string& where = around ? around->name
                                          : io::wow::PlaceNames::NameOf(names.Maps(), static_cast<u32>(place.mapId));
        preview = i18n::Formatted("settings.general.wow_place.custom", where.empty() ? "-" : where.c_str());
    }

    bool changed = false;
    ImGui::SetNextItemWidth(ui::kSettingsWideFieldWidth);
    if (ui::SearchCombo combo(i18n::tr("settings.general.wow_place"), preview.c_str(), names.Places().size() + 1);
        combo) {
        if (combo.Row(byDefault, untouched)) {
            stand({}, 1, 0);
            changed = true;
        }
        std::optional<u32> header;
        for (const io::wow::PlaceRow& p : names.Places()) {
            if (header != p.continent && combo.Shows(p.name.c_str())) {
                header = p.continent;
                const std::string& continent = names.ContinentName(p.continent);
                ImGui::SeparatorText(continent.empty() ? i18n::tr("storage.smart.wow.other") : continent.c_str());
            }
            ImGui::PushID(static_cast<int>(p.id));
            if (combo.Row(p.name.c_str(), p.id == place.placeId)) {
                const auto spot = renderer::profiles::wow::FindWowZoneSpot(tables, p.mapId, p.lo, p.hi);
                stand({p.mapId, spot.position.x, spot.position.y, spot.position.z, p.id}, spot.lightId, p.areaId);
                changed = true;
            }
            ImGui::PopID();
        }
    }
    ImGui::SetItemTooltip("%s", i18n::tr("settings.general.wow_place.tip"));
    return changed;
}

/// One of @p rows by name into @p id, with its id where @p ids; @p none, when
/// given, is a first row for 0. Without names, the number itself.
template <typename Offered>
bool WowNamedRow(const char* labelKey, const char* tipKey, const std::vector<io::wow::NamedRow>& rows, bool ids,
                 const char* none, i32& id, Offered&& offered) {
    bool changed = false;
    if (rows.empty()) {
        i32 typed = id;
        if (ui::InputInt(i18n::tr(labelKey), &typed) && typed >= 0) {
            id = typed;
            changed = true;
        }
        ImGui::SetItemTooltip("%s", i18n::tr(tipKey));
        return changed;
    }
    const auto label = [ids](const io::wow::NamedRow& row) { return ids ? WithId(row) : row.name; };
    const auto current = std::find_if(rows.begin(), rows.end(),
                                      [&id](const io::wow::NamedRow& r) { return static_cast<i32>(r.id) == id; });
    const std::string preview = none && id == 0        ? std::string(none)
                                : current == rows.end() ? std::to_string(id)
                                                        : label(*current);
    ImGui::SetNextItemWidth(ui::kSettingsWideFieldWidth);
    if (ui::SearchCombo combo(i18n::tr(labelKey), preview.c_str(), rows.size()); combo) {
        if (none && combo.Row(none, id == 0)) {
            changed = id != 0;
            id = 0;
        }
        for (const io::wow::NamedRow& row : rows) {
            if (!offered(row))
                continue;
            ImGui::PushID(static_cast<int>(row.id));
            if (combo.Row(label(row).c_str(), static_cast<i32>(row.id) == id)) {
                id = static_cast<i32>(row.id);
                changed = true;
            }
            ImGui::PopID();
        }
    }
    ImGui::SetItemTooltip("%s", i18n::tr(tipKey));
    return changed;
}

/// The same place in the numbers the light is evaluated at.
bool WowExactPlaceRows(RenderSettings& render, const io::wow::LightTables& tables,
                       const io::wow::PlaceNames& names) {
    bool changed = false;
    // A `Light` row is a shortcut to where it stands; the map and the position
    // decide the light, which blends every row that reaches there.
    i32 id = static_cast<i32>(render.WowLightId());
    if (ui::InputInt(i18n::tr("settings.general.wow_light"), &id) && id >= 0) {
        render.SetWowLightId(static_cast<u32>(id));
        if (const io::wow::LightRow* row = tables.FindLight(static_cast<u32>(id)))
            render.SetWowZonePlace({row->continentId, row->gameCoords.x, row->gameCoords.y, row->gameCoords.z});
        changed = true;
    }
    ImGui::SetItemTooltip("%s", i18n::tr("settings.general.wow_light.tip"));
    if (!tables.Loaded())
        ImGui::TextDisabled("%s", i18n::tr("settings.general.wow_light.unloaded"));
    else if (!tables.FindLight(render.WowLightId()))
        ImGui::TextDisabled("%s", i18n::tr("settings.general.wow_light.missing"));

    const auto any = [](const io::wow::NamedRow&) { return true; };
    RenderSettings::WowZonePlace place = render.GetWowZonePlace();
    bool moved = WowNamedRow("settings.general.wow_zone_map", "settings.general.wow_zone_map.tip", names.Maps(), true,
                             nullptr, place.mapId, any);
    f32 position[3] = {place.x, place.y, place.z};
    if (ui::InputFloat3(i18n::tr("settings.general.wow_zone_position"), position, "%.2f")) {
        place.x = position[0];
        place.y = position[1];
        place.z = position[2];
        moved = true;
    }
    ImGui::SetItemTooltip("%s", i18n::tr("settings.general.wow_zone_position.tip"));
    if (moved) {
        place.placeId = 0;
        render.SetWowZonePlace(place);
        changed = true;
    }

    RenderSettings::WowPlayerState state = render.GetWowPlayerState();
    i32 area = static_cast<i32>(state.areaId);
    if (WowNamedRow("settings.general.wow_area", "settings.general.wow_area.tip", names.Areas(), true,
                    i18n::tr("settings.general.wow_none"), area,
                    [&place](const io::wow::NamedRow& row) { return row.mapId == place.mapId; })) {
        state.areaId = static_cast<u32>(area);
        render.SetWowPlayerState(state);
        changed = true;
    }
    return changed;
}

} // namespace
#endif

// The zone light every `.m2` is lit by and its time of day. 12.1 takes the
// place from the player and the time from the game clock; the viewer has
// neither, so both are picked here.
bool WowLightRows([[maybe_unused]] renderer::RenderService& service) {
    bool changed = false;
#if WDX_ENABLE_M2
    RenderSettings& render = service.Settings();
    auto& tables = service.Loader().WowLightTables();
    auto& names = service.Loader().WowPlaceNames();
    if (auto* provider = service.Scene().ActiveContentProvider(); provider && !names.Loaded()) {
        if (tables.Load(*provider))
            names.Load(*provider);
    }
    if (names.Loaded())
        changed |= WowPlaceRow(render, tables, names);

    u32 minutes = render.WowTimeOfDayMinutes();
    if (ClockRow("settings.general.wow_time.tip", minutes)) {
        render.SetWowTimeOfDayMinutes(minutes);
        changed = true;
    }

    // The player's state 12.1 also lights by. The storm is the only weather
    // light 12.1's `Weather` rows name.
    RenderSettings::WowPlayerState state = render.GetWowPlayerState();
    bool restated = ImGui::Checkbox(i18n::tr("settings.general.wow_ghost"), &state.ghost);
    ImGui::SetItemTooltip("%s", i18n::tr("settings.general.wow_ghost.tip"));
    bool storm = state.weather == 0;
    if (ImGui::Checkbox(i18n::tr("settings.general.wow_storm"), &storm)) {
        state.weather = storm ? 0 : 1;
        restated = true;
    }
    ImGui::SetItemTooltip("%s", i18n::tr("settings.general.wow_storm.tip"));
    ImGui::BeginDisabled(!storm);
    restated |= ui::SliderFloat(i18n::tr("settings.general.wow_storm_intensity"), &state.weatherIntensity, 0.0f,
                                1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
    ImGui::SetItemTooltip("%s", i18n::tr("settings.general.wow_storm_intensity.tip"));
    ImGui::EndDisabled();
    restated |= ImGui::Checkbox(i18n::tr("settings.general.wow_underwater"), &state.underwater);
    ImGui::SetItemTooltip("%s", i18n::tr("settings.general.wow_underwater.tip"));
    ImGui::BeginDisabled(!state.underwater);
    i32 liquid = static_cast<i32>(state.liquidType);
    if (WowNamedRow("settings.general.wow_liquid_type", "settings.general.wow_liquid_type.tip", names.Liquids(),
                    false, i18n::tr("settings.general.wow_none"), liquid,
                    [](const io::wow::NamedRow&) { return true; })) {
        state.liquidType = static_cast<u32>(liquid);
        restated = true;
    }
    restated |= ui::InputFloat(i18n::tr("settings.general.wow_liquid_depth"), &state.liquidDepth, 1.0f, 10.0f,
                               "%.1f");
    ImGui::SetItemTooltip("%s", i18n::tr("settings.general.wow_liquid_depth.tip"));
    ImGui::EndDisabled();
    if (restated) {
        render.SetWowPlayerState(state);
        changed = true;
    }

    // Folded away under the names, or all there is without them.
    if (!names.Loaded()) {
        changed |= WowExactPlaceRows(render, tables, names);
    } else if (ImGui::TreeNode("##exact", "%s", i18n::tr("settings.general.wow_place.exact"))) {
        changed |= WowExactPlaceRows(render, tables, names);
        ImGui::TreePop();
    }
#endif
    return changed;
}

} // namespace whiteout::flakes::ui
