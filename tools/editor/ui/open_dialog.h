#pragma once

// ============================================================================
// File ▸ Open, and the profile picker a `.wem` or glTF open goes through.
//
// A `.wem` does not open on the strength of its name: the profile it is opened
// AS decides the materials, the render path and the game whose storage its
// textures resolve against, and only the file can say what it offers. Not a
// question a default can answer — a document carrying two material sets over
// one geometry has two right answers, and the file does not say which the user
// meant.
//
// An FBX, OBJ or glTF also says what length its numbers are in, and the picker
// shows the size that makes of the model: a file whose declaration is wrong is
// one choice away from opening at its real size (FBX_OBJ_DESIGN §16).
// ============================================================================

#include "io/wem/wem_profiles.h"
#include "whiteout/flakes/types.h"

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace whiteout::flakes::io {
struct WemDocument;
}

namespace whiteout::flakes {

struct UiContext;

class OpenDialog {
public:
    explicit OpenDialog(UiContext& ctx);

    /// The native picker, then the open: through the profile picker for an
    /// interchange file, straight to the loader otherwise.
    void PickAndOpen();
    /// The open alone, for a file named some other way.
    void Open(const std::filesystem::path& path);
    /// A file is being read behind the progress modal; its picker comes next.
    bool Reading() const {
        return reading_;
    }
    /// The profile picker modal, and the notice of the files that could not be
    /// opened; draws nothing while there is neither.
    void Build();
    /// @p path could not be read; @p why is the reader's own line, or empty.
    void SayRefused(const std::filesystem::path& path, const std::string& why);

    /// The `--ui-shot` harness: the picker for the active document, which must
    /// be one.
    bool OpenForShot();

private:
    void Ask(const std::filesystem::path& path, std::shared_ptr<io::WemDocument> document);
    void Clear();
    /// What the file's numbers are read as, and the size that makes.
    void BuildUnits();
    void BuildRefused();

    UiContext& ctx_;
    // The document waiting on a profile, where it came from, the rows it offers
    // and which one is selected. All cleared when the picker closes, either way.
    std::shared_ptr<io::WemDocument> document_;
    std::filesystem::path path_;
    std::vector<io::WemProfileOption> options_;
    i32 selection_ = 0;
    /// Centimetres per file unit the numbers are read as on Open.
    f64 unitCentimetres_ = 1.0;
    bool openRequested_ = false;
    bool reading_ = false;

    struct Refused {
        std::string name;
        std::string why;
    };
    /// Every file refused since the notice was last closed: a drop brings several.
    std::vector<Refused> refused_;
};

} // namespace whiteout::flakes
