#pragma once

// ============================================================================
// Every editor verb as a named command with a schema (MCP_SERVER_PLAN.md M1.2,
// R§6.1): what `command_find` searches, `command_run` runs and `edit_batch`
// sequences. Device-free, so command_registry_test drives it on a headless
// session.
//
// A command touches the document only, through the session's journal. What
// needs the renderer or the app (`render`, `doc_*`, `texture_import`) is a
// curated MCP tool in mcp/ instead. The MCP layer validates a command's
// arguments against its schema, and wraps each call in a journal group.
// ============================================================================

#include "edit/edit_session.h"
#include "edit/handle_table.h"

#include <whiteout/models/gltf/json.h>

#include <cstddef>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes::edit {
struct ElementViews;
}

namespace whiteout::flakes::edit::commands {

namespace json = ::whiteout::models::gltf::json;

struct CommandHints {
    bool readOnly = false;
    bool destructive = false;
    bool idempotent = false;
    /// Runs on the task thread and reports progress (M3): only its curated
    /// tool may run it, which runs it as a job.
    bool job = false;
    /// With @ref job: the `mode` values that run long; the others run inline
    /// from anywhere. Empty: every call is a job.
    std::span<const std::string_view> jobModes;
};

struct CommandContext {
    EditSession& session;
    /// The element levels' views, refreshed for the meshes a call names
    /// (M2.1); null for a command that reads none.
    ElementViews* views = nullptr;
};

struct CommandResult {
    bool ok = true;
    /// One line the model reads first: what changed, in numbers.
    std::string text;
    /// structuredContent.
    json::Value data = json::Value::object();
    /// When !ok: the value, the range, and what to call next.
    std::string error;

    static CommandResult Fail(std::string why) {
        CommandResult r;
        r.ok = false;
        r.error = std::move(why);
        return r;
    }
};

using CommandRun = CommandResult (*)(CommandContext& context, const json::Value& args);

/// Told of every command run, after it: what the command log writes
/// (MAINTAINABILITY_REDESIGN_PLAN.md M6). Null in the viewer.
using CommandObserver = void (*)(std::string_view name, const json::Value& args, const CommandResult& result);
void SetCommandObserver(CommandObserver observer);

/// Where the viewer found one of the document's textures: what scene_query
/// lists beside its path. Only the viewer can say, so a headless run leaves
/// the columns out.
struct TextureLookup {
    std::string resolved; ///< The loose file a read takes, or `storage:<path>`; empty for none.
    std::string status;   ///< loaded, missing, pending, unused or replaceable.
    std::string reason;   ///< Why it is missing, and what stands in; empty when loaded.
};
using TextureLookupFn = std::function<TextureLookup(const EditSession& session, u32 texture)>;
/// Set by the viewer while it serves calls; empty clears it.
void SetTextureLookup(TextureLookupFn lookup);
const TextureLookupFn& TextureLookupHook();

/// The bones of the face the document plays, by name, which scene_reduce_bones
/// leaves in. Set and cleared as the texture lookup is.
using FaceBonesFn = std::function<std::vector<std::string>(const EditSession& session)>;
void SetFaceBones(FaceBonesFn bones);
const FaceBonesFn& FaceBonesHook();

/// A command's function as the registry holds it: a call runs it and tells the observer.
struct CommandRunner {
    CommandRun function = nullptr;
    std::string name;
    CommandResult operator()(CommandContext& context, const json::Value& args) const;
    friend bool operator==(const CommandRunner& runner, std::nullptr_t) {
        return runner.function == nullptr;
    }
};

struct CommandSpec {
    std::string name;
    std::string summary;
    json::Value schema;
    CommandHints hints;
    CommandRunner run;
    /// The domain it registered under (`node`, `anim`, `pose`, ...): what
    /// `?ext=<area>` lists.
    std::string area;
};

/// Whether @p args make a job command run long (`CommandHints::jobModes`).
bool RunsAsJob(const CommandSpec& spec, const json::Value& args);

class CommandRegistry {
public:
    /// @p schema is a JSON object literal; a malformed one is reported in
    /// @ref Errors and the command left out.
    void Add(std::string name, std::string summary, std::string_view schema, CommandHints hints, CommandRun run);
    /// The area every later @ref Add stamps.
    void SetArea(std::string area) {
        area_ = std::move(area);
    }

    const CommandSpec* Get(std::string_view name) const;
    /// Ranked by how many query words the name and summary hold, name first.
    std::vector<const CommandSpec*> Find(std::string_view query, usize limit) const;
    const std::vector<CommandSpec>& All() const {
        return commands_;
    }
    const std::vector<std::string>& Errors() const {
        return errors_;
    }

private:
    std::vector<CommandSpec> commands_;
    std::vector<std::string> errors_;
    std::string area_;
};

/// The editor's commands, registered once, in a fixed order.
const CommandRegistry& Registry();

// One per domain file, each adding its verbs in order.
void RegisterNodeCommands(CommandRegistry& registry);
void RegisterMaterialCommands(CommandRegistry& registry);
void RegisterAnimCommands(CommandRegistry& registry);
void RegisterSelectionCommands(CommandRegistry& registry);
void RegisterMeshCommands(CommandRegistry& registry);
void RegisterCheckCommands(CommandRegistry& registry);
void RegisterUvCommands(CommandRegistry& registry);
void RegisterRigCommands(CommandRegistry& registry);
void RegisterSkinCommands(CommandRegistry& registry);
void RegisterPoseCommands(CommandRegistry& registry);
void RegisterEffectCommands(CommandRegistry& registry);
void RegisterRecordCommands(CommandRegistry& registry);
void RegisterPhysicsCommands(CommandRegistry& registry);
void RegisterSceneCommands(CommandRegistry& registry);
void RegisterStageCommands(CommandRegistry& registry);
void RegisterProfileCommands(CommandRegistry& registry);
void RegisterReposeCommands(CommandRegistry& registry);
void RegisterSceneEditCommands(CommandRegistry& registry);
void RegisterNormalsCommands(CommandRegistry& registry);
void RegisterTvAnimCommands(CommandRegistry& registry);
void RegisterGroupCommands(CommandRegistry& registry);
void RegisterSoftCommands(CommandRegistry& registry);
void RegisterCurveCommands(CommandRegistry& registry);

/// A teaching error for a handle, and a JSON value of a list of handles.
json::Value HandleList(const EditSession& session, HandleKind kind, const std::vector<u32>& indices);

} // namespace whiteout::flakes::edit::commands
