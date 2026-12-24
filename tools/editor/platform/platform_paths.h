#pragma once

// ============================================================================
// What the process has to settle with its platform before any device exists:
// a UTF-8 argv, the MoltenVK environment, the pipeline cache and the backend a
// platform can actually start; and the file browser a file is shown in, and
// the web browser a page is.
// ============================================================================

#include "whiteout/flakes/gfx_types.h"

#include <filesystem>
#include <string>
#include <vector>

namespace whiteout::flakes::renderer {
class RenderSettings;
}

namespace whiteout::flakes::platform {

/// The arguments after the program name, as UTF-8. On Windows they are re-read
/// from the wide command line: main's argv is in the ANSI code page, so a path
/// with non-Latin characters is already mangled by the time it arrives.
std::vector<std::string> Utf8Arguments(int argc, char* argv[]);

/// macOS: point the Vulkan loader at the bundled MoltenVK ICD and opt into
/// Metal argument buffers. Before any Vulkan call. A no-op elsewhere.
void ConfigureVulkanEnvironment();

/// The backend this platform can start: Linux ships Vulkan alone, macOS
/// Vulkan, Metal and (with Dawn) WebGPU. Also coerces the stored default, so
/// saving settings does not carry an unusable choice forward.
gfx::GfxApi CoerceBackendToPlatform(gfx::GfxApi requested, renderer::RenderSettings& settings);

/// Where the Vulkan pipeline cache lives — beside the exe on Windows, a per-user
/// cache directory on Linux and macOS, where the AppImage and the .app bundle
/// are read-only — seeding `pso_trace.bin` from the shipped copy the first
/// time. Hands the path to the gfx layer.
void ConfigurePipelineCache();

/// The platform's file browser opened on @p file's folder, @p file selected
/// where it can be (Explorer, Finder).
void RevealInFileBrowser(const std::filesystem::path& file);

/// @p page, an HTML file on disk, in the system's web browser: whatever the
/// platform opens such a file with.
void OpenInBrowser(const std::filesystem::path& page);

/// The language the user's system is set to, as it names it (`de-DE`,
/// `pt_BR.UTF-8`); empty when it says none. `i18n::languageFromLocale` reads it.
std::string SystemLanguageCode();

/// @p text in the system's own message box, for a failure that leaves no
/// window to say it in. On stderr alone where there is no such box to call.
void ShowFailure(const std::string& title, const std::string& text);

/// Whether the system already trades the mouse's two buttons before the
/// program sees them. Windows says; elsewhere false, as nothing asks.
bool SystemSwapsMouseButtons();

} // namespace whiteout::flakes::platform
