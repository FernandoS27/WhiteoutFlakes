#include "ui/services/node_paste_dialog.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/element_selection.h"
#include "edit/node_clipboard.h"
#include "imgui_ribbon.h"
#include "localization.h"
#include "ui/form_kit.h"
#include "ui/hotkeys.h"
#include "ui/services/element_overlay.h"
#include "ui/ui_context.h"
#include "ui/ui_layout.h"
#include "ui/ui_metrics.h"
#include "ui/widgets.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <utility>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

using form_kit::T;

constexpr const char* kAskPopup = "##node.paste.ask";
constexpr const char* kRefusalPopup = "##node.paste.refused";

/// How long a note stands, then how long it takes to go: one smooth fade,
/// never a blink (photosensitivity).
constexpr f64 kNoteHold = 1.5;
constexpr f64 kNoteFade = 0.6;

/// One of @p key's lines, for a count that is not zero.
void AddLine(std::string& detail, const char* key, u32 a, u32 b = 0) {
    char line[256];
    std::snprintf(line, sizeof(line), T(key), static_cast<int>(a), static_cast<int>(b));
    if (!detail.empty())
        detail += '\n';
    detail += line;
}

std::string Line(const char* key, u32 count) {
    char line[256];
    std::snprintf(line, sizeof(line), T(key), static_cast<int>(count));
    return line;
}

bool InMesh(UiContext& ctx) {
    return ctx.app.Documents().ActiveState().workspace == Workspace::Mesh;
}

} // namespace

NodePasteDialog::NodePasteDialog(UiContext& ctx, ElementOverlay& elements) : ctx_(ctx), elements_(elements) {}

void NodePasteDialog::Copy() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    if (InMesh(ctx_)) {
        // An open preview is applied first, as every other command applies it.
        session->Settle();
        const edit::MeshLevel level = session->Level();
        if (!edit::CopyToClipboard(elements_.CommandScope(*session), level)) {
            Note(false, T("mesh.clip.nothing"), {});
            return;
        }
        const wem::Model& kept = edit::SharedNodeClipboard().document.models.front();
        u32 polygons = 0;
        for (const wem::Mesh& mesh : kept.meshes)
            polygons += mesh.faceCount();
        Note(false,
             level == edit::MeshLevel::Polygon ? Line("mesh.clip.copied_polygons", polygons)
                                               : Line("mesh.clip.copied", static_cast<u32>(kept.meshes.size())),
             {});
        return;
    }
    if (!edit::CopyToClipboard(*session, session->Selection().Nodes())) {
        Note(false, T("node.clip.nothing"), {});
        return;
    }
    Note(false, Line("node.clip.copied", edit::SharedNodeClipboard().document.models.front().nodes.size()), {});
}

void NodePasteDialog::Note(bool paste, std::string text, std::string detail) {
    note_ = std::move(text);
    noteDetail_ = std::move(detail);
    notePaste_ = paste;
    noteAt_ = ImGui::GetTime();
}

void NodePasteDialog::Request() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    const edit::NodeClipboard& clip = edit::SharedNodeClipboard();
    if (!session)
        return;
    if (clip.empty()) {
        refusal_ = InMesh(ctx_) ? "mesh.paste.refused.empty" : "node.paste.refused.empty";
        openRefusal_ = true;
        return;
    }
    session->Settle();
    const wem::Document& document = session->Document();
    const u32 model = session->ModelIndex();
    if (!edit::PasteAsks(clip, session->Serial(), model)) {
        edit::PasteOptions options;
        options.materials = edit::PasteMaterials::Link;
        Paste(options);
        return;
    }
    const edit::PasteReview review = edit::ReviewPaste(clip, document, model);
    nodes_ = review.nodes;
    meshes_ = review.meshes;
    slots_ = review.slots;
    textures_ = review.textures;
    texturesHere_ = review.texturesHere;
    copyMaterials_ = true;
    rows_.clear();
    ours_.clear();
    if (meshes_ != 0) {
        rows_ = edit::MeshBones(clip);
        assigned_ = edit::GuessBones(clip, document, model);
        bones_ = edit::DefaultBones(clip, document, model);
        const wem::NodeTree& tree = document.models[model].nodes;
        for (u32 n = 0; n < tree.size(); ++n)
            if (!tree.nodes[n].removed && tree.nodes[n].kind == wem::NodeKind::Bone)
                ours_.push_back(n);
    }
    session_ = session->Serial();
    asking_ = true;
    openAsk_ = true;
}

void NodePasteDialog::Paste(const edit::PasteOptions& options) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    const edit::PasteOutcome outcome = edit::Paste(*session, edit::SharedNodeClipboard(), options);
    if (!outcome.ok) {
        if (outcome.refusal) {
            refusal_ = outcome.refusal;
            openRefusal_ = true;
        }
        return;
    }
    std::string detail;
    if (!outcome.meshes.empty() && !outcome.made.empty())
        AddLine(detail, options.bones == edit::PasteBones::NewBone ? "mesh.clip.bones_made" : "mesh.clip.bones_copied",
                static_cast<u32>(outcome.made.size()));
    if (outcome.slots != 0 || outcome.textures != 0)
        AddLine(detail, "node.clip.added", outcome.slots, outcome.textures);
    if (outcome.unlinked != 0)
        AddLine(detail, "node.clip.unlinked", outcome.unlinked);
    if (outcome.keysLeft != 0)
        AddLine(detail, "node.clip.keys_left", outcome.keysLeft);
    if (outcome.demoted != 0)
        AddLine(detail, "node.clip.demoted", outcome.demoted);
    Note(true,
         outcome.meshes.empty() ? Line("node.clip.pasted", static_cast<u32>(outcome.made.size()))
                                : Line("mesh.clip.pasted", static_cast<u32>(outcome.meshes.size())),
         std::move(detail));
}

void NodePasteDialog::BuildNote() {
    if (noteAt_ < 0.0)
        return;
    const f64 age = ImGui::GetTime() - noteAt_;
    if (age >= kNoteHold + kNoteFade || !ctx_.app.Edit().Session()) {
        noteAt_ = -1.0;
        return;
    }
    const f32 alpha = age <= kNoteHold ? 1.0f : static_cast<f32>(1.0 - (age - kNoteHold) / kNoteFade);
    // At the foot of the view, in the middle: the hints keep its left corner.
    const ui::Rect view = ui::ViewportRectAboveTray(ctx_.app);
    const ImGuiStyle& style = ImGui::GetStyle();
    ImGui::SetNextWindowPos(ImVec2((view.min.x + view.max.x) * 0.5f, view.max.y - ImGui::GetFrameHeight() * 2.0f),
                            ImGuiCond_Always, ImVec2(0.5f, 1.0f));
    ImGui::SetNextWindowBgAlpha(0.85f);
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, alpha);
    constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                                        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                                        ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoInputs;
    if (ImGui::Begin("##node.clip.note", nullptr, kFlags)) {
        const f32 size = ImGui::GetFrameHeight();
        const ImVec2 at = ImGui::GetCursorScreenPos();
        ui::DrawIcon(ImGui::GetWindowDrawList(), notePaste_ ? ui::Icon::Paste : ui::Icon::Copy,
                     ImVec2(std::floor(at.x + size * 0.5f), std::floor(at.y + size * 0.5f)), std::floor(size * 0.9f),
                     ImGui::GetColorU32(ImGuiCol_Text));
        ImGui::Dummy(ImVec2(size, size));
        ImGui::SameLine(0.0f, style.ItemSpacing.x);
        ImGui::BeginGroup();
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(note_.c_str());
        if (!noteDetail_.empty())
            ImGui::TextDisabled("%s", noteDetail_.c_str());
        ImGui::EndGroup();
    }
    ImGui::End();
    ImGui::PopStyleVar();
}

bool NodePasteDialog::BuildMeshQuestion() {
    const edit::EditSession* session = ctx_.app.Edit().Session();
    const wem::NodeTree* tree = session ? session->Nodes() : nullptr;
    const edit::NodeClipboard& clip = edit::SharedNodeClipboard();
    if (!tree || clip.document.models.empty())
        return false;
    char line[512];
    ImGui::TextUnformatted(T("mesh.paste.title"));
    ImGui::Separator();
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 28.0f);
    std::snprintf(line, sizeof(line), T("mesh.paste.ask"), static_cast<int>(meshes_));
    ImGui::TextUnformatted(line);
    ImGui::PopTextWrapPos();
    if (slots_ != 0 || textures_ != 0) {
        ImGui::Spacing();
        ImGui::Checkbox(T("mesh.paste.materials"), &copyMaterials_);
        ui::Tooltip(T("mesh.paste.materials.tip"));
        ImGui::Indent();
        if (slots_ != 0) {
            std::snprintf(line, sizeof(line), T("node.paste.materials"), static_cast<int>(slots_));
            ImGui::BulletText("%s", line);
        }
        if (textures_ != 0) {
            std::snprintf(line, sizeof(line), T("node.paste.textures"), static_cast<int>(textures_),
                          static_cast<int>(texturesHere_));
            ImGui::BulletText("%s", line);
        }
        ImGui::Unindent();
    }
    if (rows_.empty())
        return true;

    ImGui::Spacing();
    ImGui::TextUnformatted(T("mesh.paste.bones"));
    const auto choice = [&](const char* key, edit::PasteBones value, bool enabled) {
        ImGui::BeginDisabled(!enabled);
        if (ImGui::RadioButton(T(key), bones_ == value))
            bones_ = value;
        ImGui::EndDisabled();
        const std::string tip = std::string(key) + ".tip";
        ui::Tooltip(enabled ? T(tip.c_str()) : T("mesh.paste.bones.none"));
    };
    choice("mesh.paste.bones.new", edit::PasteBones::NewBone, true);
    choice("mesh.paste.bones.copy", edit::PasteBones::Copy, true);
    choice("mesh.paste.bones.assign", edit::PasteBones::Assign, !ours_.empty());
    if (bones_ != edit::PasteBones::Assign)
        return true;

    // One row per bone the meshes are skinned to, and the one of ours each
    // becomes: by name where we have it, else the nearest, as first guessed.
    const wem::NodeTree& theirs = clip.document.models.front().nodes;
    const f32 rowHeight = ImGui::GetFrameHeightWithSpacing();
    const f32 height = rowHeight * static_cast<f32>(std::min<usize>(rows_.size(), 10) + 1);
    const f32 comboWidth = ImGui::GetFontSize() * 14.0f;
    bool complete = true;
    constexpr ImGuiTableFlags kFlags =
        ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerH;
    if (ImGui::BeginTable("##mesh.paste.bones", 2, kFlags, ImVec2(0.0f, height))) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn(T("mesh.paste.bones.theirs"));
        ImGui::TableSetupColumn(T("mesh.paste.bones.ours"), ImGuiTableColumnFlags_WidthFixed, comboWidth);
        ImGui::TableHeadersRow();
        for (const u32 row : rows_) {
            if (row >= theirs.size() || row >= assigned_.size())
                continue;
            ImGui::PushID(static_cast<int>(row));
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(theirs.nodes[row].name.c_str());
            ImGui::TableNextColumn();
            const u32 picked = assigned_[row];
            const bool valid = picked < tree->size();
            complete = complete && valid;
            ImGui::SetNextItemWidth(comboWidth);
            if (ImGui::BeginCombo("##ours", valid ? tree->nodes[picked].name.c_str() : "",
                                  ImGuiComboFlags_HeightLarge)) {
                for (const u32 bone : ours_) {
                    const bool selected = bone == picked;
                    if (ImGui::Selectable(tree->nodes[bone].name.c_str(), selected))
                        assigned_[row] = bone;
                    if (selected)
                        ImGui::SetItemDefaultFocus();
                }
                ImGui::EndCombo();
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    return complete;
}

void NodePasteDialog::Build() {
    BuildNote();
    if (openAsk_) {
        ImGui::OpenPopup(kAskPopup);
        openAsk_ = false;
    }
    if (openRefusal_) {
        ImGui::OpenPopup(kRefusalPopup);
        openRefusal_ = false;
    }

    if (ImGui::BeginPopupModal(kRefusalPopup, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted(T(refusal_ && std::string(refusal_).rfind("mesh.", 0) == 0 ? "mesh.paste.title"
                                                                                            : "node.paste.title"));
        ImGui::Separator();
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 28.0f);
        ImGui::TextUnformatted(refusal_ ? T(refusal_) : "");
        ImGui::PopTextWrapPos();
        if (ImGui::Button(T("app.close"), ImVec2(ui::kDialogCancelWidth, 0.0f)) ||
            hotkeys::Pressed(hotkeys::Hotkey::Cancel))
            ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }

    // Asked about one tab: another one up is another question.
    const edit::EditSession* session = ctx_.app.Edit().Session();
    if (asking_ && (!session || session->Serial() != session_)) {
        asking_ = false;
        if (ImGui::IsPopupOpen(kAskPopup))
            ImGui::OpenPopup(kAskPopup); // reached below, and closed there
    }
    if (!ImGui::BeginPopupModal(kAskPopup, nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        return;
    if (!asking_) {
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return;
    }

    enum class Answer : u8 { None, Copy, Link, Paste, Cancel };
    Answer answer = Answer::None;
    if (meshes_ != 0) {
        // Meshes: the materials and the bones, then one Paste.
        const bool complete = BuildMeshQuestion();
        ImGui::Separator();
        const char* paste = T("mesh.paste.paste");
        const f32 w = std::max(ui::kDialogButtonWidth,
                               ImGui::CalcTextSize(paste).x + ImGui::GetStyle().FramePadding.x * 2.0f);
        if (ImGui::IsWindowAppearing())
            ImGui::SetKeyboardFocusHere();
        ImGui::BeginDisabled(!complete);
        if (ImGui::Button(paste, ImVec2(w, 0.0f)))
            answer = Answer::Paste;
        ImGui::EndDisabled();
    } else {
        char line[512];
        ImGui::TextUnformatted(T("node.paste.title"));
        ImGui::Separator();
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 28.0f);
        std::snprintf(line, sizeof(line), T("node.paste.ask"), static_cast<int>(nodes_));
        ImGui::TextUnformatted(line);
        ImGui::PopTextWrapPos();
        if (slots_ != 0) {
            std::snprintf(line, sizeof(line), T("node.paste.materials"), static_cast<int>(slots_));
            ImGui::BulletText("%s", line);
        }
        if (textures_ != 0) {
            std::snprintf(line, sizeof(line), T("node.paste.textures"), static_cast<int>(textures_),
                          static_cast<int>(texturesHere_));
            ImGui::BulletText("%s", line);
        }
        ImGui::Separator();
        const char* copy = T("node.paste.copy");
        const char* link = T("node.paste.link");
        const f32 pad = ImGui::GetStyle().FramePadding.x * 2.0f;
        const f32 w =
            std::max({ui::kDialogButtonWidth, ImGui::CalcTextSize(copy).x + pad, ImGui::CalcTextSize(link).x + pad});
        if (ImGui::IsWindowAppearing())
            ImGui::SetKeyboardFocusHere();
        if (ImGui::Button(copy, ImVec2(w, 0.0f)))
            answer = Answer::Copy;
        ui::Tooltip(T("node.paste.copy.tip"));
        ImGui::SameLine();
        if (ImGui::Button(link, ImVec2(w, 0.0f)))
            answer = Answer::Link;
        ui::Tooltip(T("node.paste.link.tip"));
    }
    ImGui::SameLine();
    if (ImGui::Button(T("app.cancel"), ImVec2(ui::kDialogCancelWidth, 0.0f)) ||
        hotkeys::Pressed(hotkeys::Hotkey::Cancel))
        answer = Answer::Cancel;
    if (answer != Answer::None) {
        asking_ = false;
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();

    // Outside the popup: a refusal opens one of its own.
    edit::PasteOptions options;
    if (answer == Answer::Paste) {
        options.materials = copyMaterials_ ? edit::PasteMaterials::Copy : edit::PasteMaterials::Link;
        options.bones = bones_;
        options.assigned = assigned_;
        Paste(options);
    } else if (answer == Answer::Copy || answer == Answer::Link) {
        options.materials = answer == Answer::Copy ? edit::PasteMaterials::Copy : edit::PasteMaterials::Link;
        Paste(options);
    }
}

} // namespace whiteout::flakes
