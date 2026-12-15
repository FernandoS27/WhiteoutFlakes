#pragma once

// ============================================================================
// The Language menu's commands for a user's own translations
// (LANGUAGE_PACKS_DESIGN.md D10): install a pack, write a template to
// translate, open the folder packs live in, read them all again. Each is also a
// command in the hotkeys registry.
// ============================================================================

#include <filesystem>
#include <string>
#include <vector>

namespace whiteout::flakes {

struct UiContext;

class LanguagePacks {
public:
    explicit LanguagePacks(UiContext& ctx) : ctx_(ctx) {}

    /// Install Language Pack…: a picked `<code>.ini` copied into the packs
    /// folder, asking before it replaces one, and made the language.
    void Install();
    /// Create Translation Template…: Localizer::translationTemplate() saved
    /// where the user picks.
    void SaveTemplate();
    /// Open Languages Folder, made first if need be.
    void OpenFolder();
    /// Reload Languages: every catalog read again.
    void Reload();

    /// The replace prompt and the install's report, at the top level each frame.
    void Build();

private:
    enum class Prompt : unsigned char { None, Replace, Report, Error };

    /// @p file as a pack: its name checked, then copied, or asked about first.
    void Offer(const std::filesystem::path& file);
    /// The offered file into the packs folder, then the language switched.
    void Copy();
    void Fail(const char* key, std::string arg);

    UiContext& ctx_;
    Prompt prompt_ = Prompt::None;
    bool raise_ = false;
    std::filesystem::path file_;
    std::string code_;
    /// The prompt's `%s`: the pack replaced, the name refused, the folder.
    std::string arg_;
    const char* errorKey_ = nullptr;
    /// The report's figures, worded each frame in the language now shown.
    int percent_ = 100;
    unsigned dropped_ = 0;
    std::vector<unsigned> undrawable_;
};

/// The `--ui-shot` harness: the file the next Install or template dialog
/// answers, so a walk never waits on a native dialog.
void SetLanguagePackFileForShot(std::filesystem::path file);

} // namespace whiteout::flakes
