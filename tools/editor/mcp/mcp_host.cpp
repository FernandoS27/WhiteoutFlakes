#include "mcp/mcp_host.h"

#include "app/platform_window.h"
#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "edit/checkpoint_restore.h"
#include "edit/commands/command_registry.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "features/face_files.h"
#include "mcp/agent_render.h"
#include "mcp/agent_scene.h"
#include "mcp/http_transport.h"
#if defined(WDX_HAVE_LUA)
#include "mcp/lua_runner.h"
#endif
#include "mcp/mcp_token.h"
#include "mcp/schema_check.h"
#include "mcp/stdio_fds.h"
#include "mcp/stdio_transport.h"
#include "mcp/tool_defs.h"
#include "mcp/tools.h"
#include "io/file_content_provider.h"
#include "renderer/render_service.h"
#include "settings_ini.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <imgui.h>

#include <algorithm>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace whiteout::flakes::mcp {

namespace fs = std::filesystem;

namespace {

/// The drain's share of a frame (MCP_SERVER_PLAN.md M0.5); one call always runs.
constexpr auto kDrainBudget = std::chrono::milliseconds(8);
constexpr auto kApprovalWait = std::chrono::seconds(60);
constexpr usize kLogCap = 500;
/// Claude Code truncates the server's instructions past this.
constexpr usize kInstructionsCap = 2048;

fs::path McpDir() {
    return AssetDir() / "mcp";
}

std::string ReadText(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file)
        return {};
    std::ostringstream text;
    text << file.rdbuf();
    std::string out = text.str();
    // Saved on Windows, read by a model: one line ending.
    out.erase(std::remove(out.begin(), out.end(), '\r'), out.end());
    return out;
}

/// What scene_query lists beside a texture's path: the renderer's load state
/// and the loose file the document's provider reads, so a white texture says why.
edit::commands::TextureLookup LookUpTexture(ViewerApp& app, const edit::EditSession& session, u32 index) {
    edit::commands::TextureLookup found;
    const auto& texture = session.Document().textures[index];
    if (texture.replaceableId != 0) {
        found.status = "replaceable";
        return found;
    }
    const DocumentManager& documents = app.Documents();
    const Document* doc = nullptr;
    for (i32 i = 0; i < documents.Count() && !doc; ++i)
        if (documents.At(i)->state.edit.get() == &session)
            doc = documents.At(i);
    const auto* files = doc ? dynamic_cast<const io::FileContentProvider*>(doc->provider.get()) : nullptr;
    const fs::path loose = files && !texture.path.empty() ? files->LooseFileFor(texture.path) : fs::path{};
    if (!loose.empty())
        found.resolved = io::PathToUtf8(loose);

    using Fetch = renderer::RenderService::TextureFetch;
    switch (texture.path.empty() ? Fetch::Missing : app.Service().TextureFetchState(texture.path)) {
    case Fetch::Loaded:
        found.status = "loaded";
        if (loose.empty())
            found.resolved = "storage:" + texture.path;
        return found;
    case Fetch::Pending:
        found.status = "pending";
        return found;
    case Fetch::Unrequested:
        found.status = "unused";
        found.reason = "no material layer draws it yet";
        return found;
    case Fetch::Missing:
        break;
    }
    if (!loose.empty()) {
        // Missed before the file was there (or before a save gave the model a folder).
        app.Service().RetryUnloadedAssets();
        found.status = "pending";
        found.reason = "found now: loading it again";
        return found;
    }
    found.status = "missing";
    const fs::path base = files ? files->BasePath() : fs::path{};
    if (texture.path.empty())
        found.reason = "the path is empty; white stands in";
    else if (base.empty() && io::FsPathFromUtf8(texture.path).is_relative())
        found.reason = "the model has no folder yet, so a relative path is looked for beside the program and in the "
                       "game storages only: doc_save the model beside the texture, or give an absolute path; white "
                       "stands in";
    else
        found.reason = "not found beside " + (base.empty() ? std::string("the program") : io::PathToUtf8(base)) +
                       " nor in the open game storages; white stands in";
    return found;
}

std::string HeadingOf(const std::string& text, const std::string& fallback) {
    const usize at = text.find("# ");
    if (at != 0)
        return fallback;
    const usize end = text.find('\n');
    return text.substr(2, end == std::string::npos ? std::string::npos : end - 2);
}

bool IsPageName(std::string_view name) {
    if (name.empty() || name.size() > 64)
        return false;
    for (char c : name)
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_'))
            return false;
    return true;
}

std::vector<ResourceDef> ManualPages() {
    std::vector<ResourceDef> pages;
    std::error_code ec;
    for (const fs::directory_entry& entry : fs::directory_iterator(McpDir() / "manual", ec)) {
        if (entry.path().extension() != ".md")
            continue;
        const std::string stem = io::PathToUtf8(entry.path().stem());
        if (!IsPageName(stem))
            continue;
        ResourceDef page;
        page.uri = "whiteout://manual/" + stem;
        page.name = stem;
        page.title = HeadingOf(ReadText(entry.path()), stem);
        page.description = "The editor's manual: " + page.title;
        pages.push_back(std::move(page));
    }
#if defined(WDX_HAVE_LUA)
    // The commands a script reaches, made from the registry, so it cannot drift.
    ResourceDef api;
    api.uri = "whiteout://manual/lua-api";
    api.name = "lua-api";
    api.title = "Lua API: the commands a script reaches";
    api.description = "script_run's cmd.<name>{...}: every registry command, its arguments and what it does.";
    pages.push_back(std::move(api));
#endif
    // Directory order is the file system's; the list is the same every run.
    std::sort(pages.begin(), pages.end(), [](const ResourceDef& a, const ResourceDef& b) {
        // The overview first: it is the page that points at the others.
        if ((a.name == "overview") != (b.name == "overview"))
            return a.name == "overview";
        return a.name < b.name;
    });
    return pages;
}

std::string Clock24() {
    const std::time_t now = std::time(nullptr);
    std::tm local{};
#if defined(_WIN32)
    localtime_s(&local, &now);
#else
    localtime_r(&now, &local);
#endif
    char text[16];
    std::snprintf(text, sizeof(text), "%02d:%02d:%02d", local.tm_hour, local.tm_min, local.tm_sec);
    return text;
}

std::string FirstText(const ToolResult& result) {
    for (usize i = 0; i < result.content.size(); ++i)
        if (result.content.at(i).stringOf("type") == "text")
            return result.content.at(i).stringOf("text");
    return result.content.size() ? "(image)" : "";
}

/// A `mutates` tool's call whose action only reads (`history list`).
bool ReadsOnly(const CallSlot& slot) {
    const std::string& action = slot.arguments.stringOf("action");
    const std::vector<std::string>& actions = slot.tool->readOnlyActions;
    return !action.empty() && std::find(actions.begin(), actions.end(), action) != actions.end();
}

std::string Shorten(std::string text, usize limit) {
    if (const usize nl = text.find('\n'); nl != std::string::npos)
        text.resize(nl);
    if (text.size() > limit) {
        text.resize(limit);
        text += "...";
    }
    return text;
}

} // namespace

McpHost::McpHost(ViewerApp& app) : app_(app) {
    queue_.SetOnQueued([&window = app.Window()] { window.Wake(); });
    runs_ = {
        {"editor_status", RunEditorStatus},
        {"scene_query", RunSceneQuery},
        {"render", RunRender},
        {"effect_forecast", RunEffectForecast},
        {"select", RunCommandTool},
        {"selection_get", RunCommandTool},
        {"transform", RunCommandTool},
        {"node_edit", RunCommandTool},
        {"material_set", RunCommandTool},
        {"clip_edit", RunClipEdit},
        {"mesh_op", RunCommandTool},
        {"mesh_create", RunCommandTool},
        {"mesh_info", RunCommandTool},
        {"uv_unwrap", RunCommandTool},
        {"rig_build", RunCommandTool},
        {"skin_auto", RunSkinAuto},
        {"skin_op", RunCommandTool},
        {"pose_key", RunCommandTool},
        {"ik_reach", RunCommandTool},
        {"pose_query", RunCommandTool},
        {"job_status", RunJobStatus},
        {"validate", RunValidate},
        {"texture_import", RunTextureImport},
        {"asset_find", RunAssetFind},
        {"history", RunHistory},
        {"edit_batch", RunEditBatch},
        {"doc_new", RunDocNew},
        {"doc_open", RunDocOpen},
        {"doc_save", RunDocSave},
        {"wardrobe", RunWardrobe},
        {"command_find", RunCommandFind},
        {"command_run", RunCommandRun},
        {"docs_search", RunDocsSearch},
        {"physics_query", RunCommandTool},
        {"physics_body", RunCommandTool},
        {"physics_joint", RunCommandTool},
        {"physics_rig", RunCommandTool},
        {"physics_cloth", RunCommandTool},
        {"physics_force", RunCommandTool},
        {"physics_sim", RunPhysicsSim},
#if defined(WDX_HAVE_LUA)
        {"script_run", RunScriptTool},
#endif
        {"track_edit", RunCommandTool},
        {"stage_edit", RunCommandTool},
        {"profile_edit", RunCommandTool},
        {"repose", RunCommandTool},
        {"uv_edit", RunCommandTool},
        {"skin_edit", RunCommandTool},
        {"scene_edit", RunSceneEdit},
        {"soft_body", RunSoftBody},
    };
}

McpHost::~McpHost() {
    Shutdown();
}

bool McpHost::Start(const McpOptions& options, std::string& error) {
    options_ = options;
    std::vector<std::string> problems;
    std::vector<ToolDef> tools = BuildCuratedTools(&problems);
    for (const std::string& problem : problems)
        std::fprintf(stderr, "[mcp] tool definition: %s\n", problem.c_str());

    ServerIdentity identity;
    identity.instructions = ReadText(McpDir() / "instructions.md");
    if (identity.instructions.size() > kInstructionsCap) {
        std::fprintf(stderr, "[mcp] instructions.md is %zu characters; clients keep %zu\n",
                     identity.instructions.size(), kInstructionsCap);
        identity.instructions.resize(kInstructionsCap);
    }
    server_ = std::make_unique<McpServer>(std::move(identity), std::move(tools), ManualPages(), *this,
                                          BuildExtendedTools());
    renderer_ = std::make_unique<AgentRenderer>(app_.Service());
    scene_ = std::make_unique<AgentScene>(app_.Service());
    edit::commands::SetTextureLookup([this](const edit::EditSession& session, u32 index) {
        return LookUpTexture(app_, session, index);
    });
    edit::commands::SetFaceBones([this](const edit::EditSession& session) {
        return &session == app_.Edit().Session() ? ActiveFaceBones(app_) : std::vector<std::string>{};
    });
    if (!options_.hidden)
        queue_.SetAllowed(LoadMcpSettings().allowed);

    if (options_.stdio) {
        const StdioFds fds = TakenStdioFds();
        if (!fds.Taken()) {
            error = "--mcp-stdio: the protocol pipes were not taken (see the log)";
            return false;
        }
        stdio_ = std::make_unique<StdioTransport>(fds.in, fds.out, *server_);
        stdio_->Start();
    }
    if (options_.http) {
        std::string why;
        const u16 port = options_.port ? *options_.port : LoadMcpSettings().port;
        if (!StartHttp(port, why)) {
            if (!stdio_) {
                error = why;
                return false;
            }
            std::fprintf(stderr, "[mcp] http not started: %s\n", why.c_str());
        }
    }
    return stdio_ || HttpRunning();
}

bool McpHost::StartHttp(u16 port, std::string& error) {
    StopHttp();
    GuardConfig guard;
    guard.token = LoadOrCreateToken();
    if (options_.hidden && options_.noToken) {
        std::fprintf(stderr, "[mcp] http takes calls with no token (--mcp-test-no-token)\n");
        guard.token.clear();
    } else if (guard.token.empty()) {
        error = "cannot read or write the token file " + io::PathToUtf8(TokenPath());
        return false;
    }
    shutdown_ = false;
    http_ = std::make_unique<HttpTransport>(*server_, guard);
    if (!http_->Start(port, error)) {
        http_.reset();
        return false;
    }
    return true;
}

void McpHost::StopHttp() {
    if (!http_)
        return;
    // A request thread may be waiting on a call; fail what is queued so the
    // transport's join can finish.
    if (!stdio_)
        StopCalls();
    http_->Stop();
    http_.reset();
}

void McpHost::Shutdown() {
    if (shutdown_.exchange(true))
        return;
    StopCalls();
    edit::commands::SetTextureLookup({});
    edit::commands::SetFaceBones({});
    if (http_) {
        http_->Stop();
        http_.reset();
    }
    if (stdio_)
        stdio_->Stop();
    if (renderer_)
        renderer_->Release();
    if (scene_)
        scene_->Release();
}

bool McpHost::HttpRunning() const {
    return http_ && http_->Running();
}

u16 McpHost::HttpPort() const {
    return http_ ? http_->Port() : 0;
}

bool McpHost::StdinClosed() const {
    return stdio_ && stdio_->Closed();
}

void McpHost::Flush() {
    if (stdio_)
        stdio_->WaitIdle(std::chrono::seconds(2));
}

bool McpHost::Idle() const {
    return queue_.Empty() && deferred_.empty() && parked_.empty();
}

bool McpHost::Busy() const {
    return !Idle() || running_ != nullptr ||
           std::any_of(jobs_.begin(), jobs_.end(), [](const auto& job) { return !job->finished; });
}

void McpHost::WaitForWork(std::chrono::milliseconds timeout) {
    queue_.WaitForWork(timeout);
}

// ---- Calls -----------------------------------------------------------------------

ToolResult McpHost::CallTool(const ToolDef& tool, json::Value arguments, CallInfo& info) {
    if (shutdown_)
        return ErrorResult("The editor is closing; no further calls are served.");
    const std::string client = info.clientName.empty() ? "an MCP client" : info.clientName;
    if (info.context->transport == Transport::Http && !options_.hidden) {
        const Approval approval = queue_.Ask(client, kApprovalWait);
        if (approval != Approval::Allowed)
            return ErrorResult("The user has not allowed '" + client +
                               "' to use the WhiteoutFlakes+ Editor. Ask them to accept the prompt in the editor, "
                               "then call again.");
    }

    auto slot = std::make_shared<CallSlot>();
    slot->tool = &tool;
    slot->arguments = std::move(arguments);
    slot->transport = info.context->transport;
    slot->requestId = info.requestId;
    slot->progressToken = info.progressToken;
    slot->clientName = client;
    slot->modern = info.modern;
    slot->enqueued = Clock::now();
    slot->keptAlive = slot->enqueued;
    if (info.waitSeconds >= 0.0)
        slot->userWait = std::chrono::duration_cast<Clock::duration>(std::chrono::duration<f64>(
            (std::min)(info.waitSeconds, std::chrono::duration<f64>(kUserWaitMost).count())));
    slot->serial = nextSerial_++;
    slot->document = std::move(info.document);
    slot->revision = info.revision;
    queue_.Push(slot);

    std::vector<json::Value> events;
    for (;;) {
        const bool done = queue_.Wait(*slot, events, std::chrono::milliseconds(200));
        for (const json::Value& event : events)
            if (info.context->notify)
                info.context->notify(event);
        events.clear();
        if (done)
            break;
        if (shutdown_)
            return ErrorResult("The editor is closing; the call did not finish.");
        if (info.context->listening && !info.context->listening())
            slot->cancelled = true;
    }
    // Done was read under the queue's lock, and the main thread never touches
    // a completed slot again.
    return std::move(slot->result);
}

void McpHost::Cancel(Transport transport, const json::Value& requestId) {
    queue_.Cancel(transport, requestId);
}

bool McpHost::ReadResource(std::string_view uri, std::string& mimeType, std::string& text) {
    constexpr std::string_view kManual = "whiteout://manual/";
    if (uri.substr(0, kManual.size()) != kManual)
        return false;
    const std::string_view name = uri.substr(kManual.size());
    if (!IsPageName(name))
        return false;
#if defined(WDX_HAVE_LUA)
    // Made from the registry, which is static and read-only: safe here.
    if (name == "lua-api") {
        text = LuaApiText();
        mimeType = "text/markdown";
        return true;
    }
#endif
    const fs::path path = McpDir() / "manual" / (std::string(name) + ".md");
    std::error_code ec;
    if (!fs::is_regular_file(path, ec))
        return false;
    text = ReadText(path);
    mimeType = "text/markdown";
    return true;
}

void McpHost::Progress(CallSlot& slot, f64 progress, f64 total, const std::string& message) {
    if (slot.progressToken.isNull())
        return;
    json::Value params = json::Value::object();
    params.set("progressToken", slot.progressToken);
    params.set("progress", json::Value::number(progress));
    if (total > 0.0)
        params.set("total", json::Value::number(total));
    if (!message.empty())
        params.set("message", json::Value::string(message));
    queue_.Post(slot, MakeNotification("notifications/progress", std::move(params)));
}

// ---- The frame -------------------------------------------------------------------

bool McpHost::UserBusy() const {
    if (options_.hidden)
        return false;
    if (const edit::EditSession* session = app_.Edit().Session())
        if (session->HasLive() || session->HostToken())
            return true;
    if (ImGui::GetCurrentContext())
        for (int button = 0; button < 3; ++button)
            if (ImGui::GetIO().MouseDown[button])
                return true;
    return false;
}

void McpHost::Drain() {
    if (!server_)
        return;
    // The jobs' progress, as their tasks left it.
    for (const std::shared_ptr<JobState>& job : jobs_) {
        const u32 done = job->done.load();
        if (job->finished || done == job->posted)
            continue;
        job->posted = done;
        Progress(*job->slot, done, job->total.load(), job->tool + " (job " + job->id + ")");
    }
    const Clock::time_point start = Clock::now();
    std::vector<std::shared_ptr<CallSlot>> waiting = std::move(deferred_);
    deferred_.clear();
    usize next = 0;
    bool ran = false;
    for (;;) {
        if (ran && Clock::now() - start > kDrainBudget)
            break;
        std::shared_ptr<CallSlot> slot = next < waiting.size() ? waiting[next++] : queue_.Pop();
        if (!slot)
            break;
        if (slot->cancelled) {
            Finish(*slot, ErrorResult("Cancelled before it ran; nothing changed."), Clock::now());
            continue;
        }
        if (slot->tool->mutates && !ReadsOnly(*slot) && UserBusy()) {
            const Clock::time_point now = Clock::now();
            const f64 waited = std::chrono::duration<f64>(now - slot->enqueued).count();
            if (now - slot->enqueued > slot->userWait) {
                Finish(*slot,
                       ErrorResult("The user is editing in the viewport (a drag or a tool is open); nothing changed "
                                   "in " + std::to_string(static_cast<i32>(waited)) +
                                   " s of waiting. Retry in a moment, or pass wait_s (up to 120) to wait longer."),
                       now);
                continue;
            }
            // About once a second, so the client's own timeout does not end
            // the wait first. Only a call with a progressToken can hear it.
            if (now - slot->keptAlive >= std::chrono::seconds(1)) {
                slot->keptAlive = now;
                Progress(*slot, waited, std::chrono::duration<f64>(slot->userWait).count(),
                         "waiting for the user's gesture to end");
            }
            deferred_.push_back(slot);
            continue;
        }
        Run(slot);
        ran = true;
    }
    // Calls the budget left over keep their order ahead of the queue.
    for (; next < waiting.size(); ++next)
        deferred_.push_back(waiting[next]);
}

void McpHost::Run(const std::shared_ptr<CallSlot>& slot) {
    NoteClient(slot->clientName);
    const Clock::time_point started = Clock::now();
    const ToolRun run = Find(slot->tool->name);
    if (!run) {
        Finish(*slot, ErrorResult(slot->tool->name + " is not available in this build."), started);
        return;
    }
    if (slot->tool->pinned) {
        // Checked as it runs, not as it was queued: a tab switch or an edit
        // while it waited for the user's gesture counts.
        if (std::optional<std::string> refused = PinRefusal(PinNow(*slot), slot->document, slot->revision)) {
            Finish(*slot, ErrorResult(std::move(*refused)), started);
            return;
        }
        if (const Document* active = app_.Documents().Active())
            slot->ranOn = active->scene;
    }
    running_ = slot;
    ToolContext context{app_, *this, *slot, slot->arguments, slot};
    ToolOutcome outcome = run(context);
    running_.reset();
    if (outcome.job)
        return;
    if (outcome.render) {
        parked_.push_back({slot, std::move(outcome.render), started});
        return;
    }
    Finish(*slot, std::move(outcome.result), started);
}

bool McpHost::RenderParked() {
    if (parked_.empty())
        return false;
    std::vector<Parked> parked = std::move(parked_);
    parked_.clear();
    for (Parked& p : parked) {
        ToolResult result = p.slot->cancelled ? ErrorResult("Cancelled before it rendered.") : p.render();
        Finish(*p.slot, std::move(result), p.started);
    }
    return true;
}

void McpHost::NoteUserSteps(const CallSlot& slot, ToolResult& result) {
    const edit::EditSession* session = app_.Edit().Session();
    if (!session)
        return;
    const SeenJournal now{session->Serial(), session->UserPushes(), session->UserSelections()};
    auto it = std::find_if(seen_.begin(), seen_.end(), [&](const auto& s) { return s.first == slot.clientName; });
    if (it != seen_.end() && it->second.session == now.session && now.pushes > it->second.pushes) {
        const u64 selections = now.selections - it->second.selections;
        const u64 edits = now.pushes - it->second.pushes - selections;
        json::Value steps = json::Value::object();
        steps.set("edits", json::Value::number(static_cast<f64>(edits)));
        steps.set("selections", json::Value::number(static_cast<f64>(selections)));
        if (result.structured.isNull())
            result.structured = json::Value::object();
        if (result.structured.isObject())
            result.structured.set("user_steps_since_your_last_call", std::move(steps));
        json::Value note = json::Value::object();
        note.set("type", json::Value::string("text"));
        note.set("text", json::Value::string("Since your last call the user made " + std::to_string(edits) +
                                             " edit(s) and " + std::to_string(selections) +
                                             " selection(s); history list shows them."));
        result.content.push(std::move(note));
    }
    if (it == seen_.end())
        seen_.emplace_back(slot.clientName, now);
    else
        it->second = now;
}

PinState McpHost::PinNow(const CallSlot& slot) const {
    PinState now;
    const DocumentManager& documents = app_.Documents();
    const Document* active = documents.Active();
    if (active) {
        now.active = DocumentId(*active);
        now.activeTitle = active->title;
        if (active->state.edit)
            now.revision = active->state.edit->Revision();
    }
    for (i32 i = 0; i < documents.Count(); ++i)
        if (const Document* doc = documents.At(i); doc != active && DocumentId(*doc) == slot.document)
            now.pinnedTitle = doc->title;
    return now;
}

void McpHost::StampDocument(const CallSlot& slot, ToolResult& result) const {
    const DocumentManager& documents = app_.Documents();
    for (i32 i = 0; slot.ranOn && i < documents.Count(); ++i) {
        const Document* doc = documents.At(i);
        if (doc->scene != slot.ranOn)
            continue;
        if (result.structured.isNull())
            result.structured = json::Value::object();
        // document_status names its own `document`; its journal holds the revision.
        if (!result.structured.isObject() || result.structured.find("document"))
            return;
        result.structured.set("document", json::Value::string(DocumentId(*doc)));
        if (doc->state.edit)
            result.structured.set("revision", json::Value::number(static_cast<f64>(doc->state.edit->Revision())));
        return;
    }
}

void McpHost::Finish(CallSlot& slot, ToolResult result, Clock::time_point started) {
    StampDocument(slot, result);
    NoteUserSteps(slot, result);
    const f32 ms = std::chrono::duration<f32, std::milli>(Clock::now() - started).count();
    Record(slot, result, ms);
    queue_.Complete(slot, std::move(result));
}

void McpHost::Record(const CallSlot& slot, const ToolResult& result, f32 ms) {
    CallRecord row;
    row.serial = slot.serial;
    row.time = Clock24();
    row.client = slot.clientName;
    row.tool = slot.tool ? slot.tool->name : "?";
    row.arguments = Excerpt(slot.arguments, 160);
    row.outcome = Shorten(FirstText(result), 160);
    row.ms = ms;
    row.error = result.isError;
    row.children = slot.children;
    log_.push_back(std::move(row));
    // The cap counts rows, a script's children with it.
    usize rows = 0;
    for (const CallRecord& r : log_)
        rows += 1 + r.children.size();
    usize drop = 0;
    while (drop + 1 < log_.size() && rows > kLogCap)
        rows -= 1 + log_[drop++].children.size();
    log_.erase(log_.begin(), log_.begin() + static_cast<std::ptrdiff_t>(drop));
}

void McpHost::NoteClient(const std::string& client) {
    auto it = std::find(clients_.begin(), clients_.end(), client);
    if (it != clients_.end())
        clients_.erase(it);
    clients_.insert(clients_.begin(), client);
}

ToolRun McpHost::Find(const std::string& name) const {
    for (const auto& [tool, run] : runs_)
        if (tool == name)
            return run;
    // `?ext=all`'s tools: the server only lets a listed one through.
    if (name.rfind("cmd_", 0) == 0)
        return RunExtendedCommand;
    return nullptr;
}

void McpHost::StopCalls() {
    const auto fail = [&](CallSlot& slot) {
        Finish(slot, ErrorResult("Stopped by the user in the editor; nothing further ran."), Clock::now());
    };
    for (const std::shared_ptr<CallSlot>& slot : queue_.TakeQueued())
        fail(*slot);
    for (const std::shared_ptr<CallSlot>& slot : deferred_)
        fail(*slot);
    deferred_.clear();
    for (Parked& p : parked_)
        fail(*p.slot);
    parked_.clear();
    if (running_)
        running_->cancelled = true;
    // A job's task asks its slot between bones, and stops.
    for (const std::shared_ptr<JobState>& job : jobs_)
        if (!job->finished)
            job->slot->cancelled = true;
}

std::shared_ptr<JobState> McpHost::StartJob(const std::string& tool, const std::shared_ptr<CallSlot>& slot) {
    auto job = std::make_shared<JobState>();
    job->id = "j" + std::to_string(nextJob_++);
    job->tool = tool;
    job->slot = slot;
    job->started = Clock::now();
    // The finished ones beyond a few are history nobody asks about.
    constexpr usize kKept = 16;
    while (jobs_.size() >= kKept) {
        const auto old = std::find_if(jobs_.begin(), jobs_.end(), [](const auto& j) { return j->finished; });
        if (old == jobs_.end())
            break;
        jobs_.erase(old);
    }
    jobs_.push_back(job);
    return job;
}

void McpHost::FinishJob(const std::shared_ptr<JobState>& job, ToolResult result) {
    if (!job || job->finished)
        return;
    job->finished = true;
    job->failed = result.isError;
    job->outcome = Shorten(FirstText(result), 200);
    Finish(*job->slot, std::move(result), job->started);
}

// ---- Approval --------------------------------------------------------------------

std::optional<std::string> McpHost::PendingApproval() const {
    return queue_.PendingApproval();
}

void McpHost::AnswerApproval(const std::string& client, Approval answer) {
    // Either answer holds for the rest of this run; Always Allow is also saved,
    // by the modal, to the ini.
    queue_.Answer(client, answer, true);
}

void McpHost::ForgetApprovals() {
    queue_.ForgetApprovals();
}

AgentRenderer& McpHost::Renderer() {
    return *renderer_;
}

AgentScene& McpHost::Scene() {
    return *scene_;
}

std::vector<std::string> McpHost::Roots() const {
    std::vector<std::string> roots = options_.roots;
    // The hidden instance never reads the ini (C7); the editor reads it at
    // each save, so a folder added in Preferences counts at once.
    if (!options_.hidden)
        for (const std::string& root : LoadMcpSettings().roots)
            roots.push_back(root);
    return roots;
}

const Checkpoint& McpHost::AddCheckpoint(u64 session, usize cursor, std::shared_ptr<const edit::CheckpointData> data) {
    // The last 8 keep their snapshots; older ones keep their position.
    constexpr usize kKept = 8;
    usize held = 0;
    for (auto it = checkpoints_.rbegin(); it != checkpoints_.rend(); ++it)
        if (it->data && ++held >= kKept)
            it->data.reset();
    Checkpoint c;
    c.id = "cp" + std::to_string(checkpoints_.size() + 1);
    c.session = session;
    c.cursor = cursor;
    c.data = std::move(data);
    checkpoints_.push_back(std::move(c));
    return checkpoints_.back();
}

const Checkpoint* McpHost::FindCheckpoint(std::string_view id) const {
    for (const Checkpoint& c : checkpoints_)
        if (c.id == id)
            return &c;
    return nullptr;
}

} // namespace whiteout::flakes::mcp
