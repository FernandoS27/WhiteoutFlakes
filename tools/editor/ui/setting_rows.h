#pragma once

// ============================================================================
// Settings page rows drawn from a setting's descriptor
// (settings/setting_descriptors.h): the label, tooltip, range and format come
// from the one place the ini load and save read them too.
// ============================================================================

#include "settings/setting_descriptors.h"
#include "settings_ini.h"

namespace whiteout::flakes::ui {

/// A checkbox, with the descriptor's tooltip. True when toggled.
bool SettingCheckbox(renderer::RenderSettings& settings, const settings::BoolSetting& setting);
/// A slider over the descriptor's range and format. True when moved.
bool SettingSlider(renderer::RenderSettings& settings, const settings::FloatSetting& setting);
/// The same for a setting that is unset below its range, where @p unset shows.
bool SettingSlider(renderer::RenderSettings& settings, const settings::FloatSetting& setting, f32 unset);

/// The colour behind the scene: a field for each channel beside its swatch, or
/// the swatch alone for a menu. True when changed.
bool BackgroundRow(renderer::RenderSettings& settings, bool swatchAlone = false);

/// What a conversion to WEM optimizes, a checkbox a step, and whether entering
/// Edit Mode asks: the Settings page's rows, and the ones Edit asks with. True
/// when one changed.
bool ConversionOptimizeRows(ConversionOptimize& optimize);

/// What entering Edit Mode does to a shipped StarCraft II or Heroes `.m3`
/// (EDIT_MODE_SC2_RIG_REBUILD_PLAN.md R6), and whether it asks: the Settings
/// page's rows, and the ones Edit asks with. True when one changed.
bool Sc2EntryRows(Sc2EntryChoices& choices);

} // namespace whiteout::flakes::ui
