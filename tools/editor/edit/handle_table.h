#pragma once

// ============================================================================
// Handles: the names an agent addresses a document's objects by
// (MCP_SERVER_PLAN.md M1.3, R§5.4). Indices shift on a removal and names
// repeat, so a handle is the object's name when that name is unique within its
// kind, else `name#k` (k counting that name's holders from 1, in index order);
// a nameless one is `<Kind><index>`.
//
// The table keeps that promise across edits: a handle is minted once and then
// moves with its object through every renumbering the session follows
// (C11). A rename mints a new handle and keeps the old one as an alias; a
// removed object's handle answers with what removed it.
//
// Device-free, like the rest of edit/.
// ============================================================================

#include "edit/handle_kind.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>

#include <array>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

/// `node`, `mesh`, ... as the tools spell a kind.
const char* HandleKindName(HandleKind kind);

/// The handle rule over one kind's names, in index order. @p nameless prefixes
/// the index of an object with an empty name (`Mesh` gives `Mesh3`).
std::vector<std::string> MintHandles(std::span<const std::string> names, std::string_view nameless);

/// The names @p kind's handles are minted from: node, mesh, material slot and
/// clip names, and a texture's file name.
std::vector<std::string> NamesOf(const wem::Document& document, u32 model, HandleKind kind);

/// Every handle of @p kind in @p document, in index order, minted afresh.
std::vector<std::string> HandlesOf(const wem::Document& document, u32 model, HandleKind kind);

/// Case-insensitive glob: `*` any run, `?` one character.
bool GlobMatch(std::string_view pattern, std::string_view text);

class HandleTable {
public:
    struct Lookup {
        u32 index = wem::kInvalidIndex;
        /// Why there is none: removed, or unknown with the nearest handles.
        std::string error;
        bool Found() const {
            return index != wem::kInvalidIndex;
        }
    };

    /// The kind's handles in index order. Call @ref Sync first.
    const std::vector<std::string>& Of(HandleKind kind) const {
        return handles_[static_cast<usize>(kind)];
    }
    /// Empty past the end.
    const std::string& HandleOf(HandleKind kind, u32 index) const;
    Lookup Resolve(HandleKind kind, std::string_view handle) const;

    /// Renumber @p kind through @p remap (old -> new, `kInvalidIndex` for one
    /// that went, which is remembered as removed by @p by). A new index no old
    /// one reaches is minted at the next Sync.
    void Remap(HandleKind kind, const std::vector<u32>& remap, std::string_view by);
    /// Catch up with @p document: objects past the end are minted, a shorter
    /// list drops its tail as removed by @p by, and a changed name re-mints
    /// with the old handle kept as an alias. The first call mints everything.
    void Sync(const wem::Document& document, u32 model, std::string_view by);
    void Clear();

private:
    struct Removed {
        std::string handle;
        std::string name;
        std::string by;
    };
    struct Kind {
        /// Parallel to the handles: the name each was minted from.
        std::vector<std::string> names;
        /// Old handle -> the handle it now resolves through.
        std::vector<std::pair<std::string, std::string>> aliases;
        std::vector<Removed> removed;
    };

    /// A step that laid a kind out afresh with no remap (a scene image: Reduce
    /// Bones, a fracture): each object whose name is one of a kind in both
    /// lists keeps its handle at its new index.
    void FollowMoved(HandleKind which, const std::vector<std::string>& names, std::string_view by);
    bool InUse(const Kind& kind, HandleKind which, std::string_view handle) const;
    std::string Mint(HandleKind which, const std::string& name, u32 index);

    std::array<std::vector<std::string>, static_cast<usize>(HandleKind::Count)> handles_;
    std::array<Kind, static_cast<usize>(HandleKind::Count)> kinds_;
    bool primed_ = false;
};

} // namespace whiteout::flakes::edit
