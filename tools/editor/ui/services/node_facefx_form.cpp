// A FaceFX node's form: the face at its path, read through FrostFace, how it
// fits the model, and Save as WFD (node_fields.h).

#include "ui/services/node_fields.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/facefx_edit.h"
#include "export/texture_io.h"
#include "features/face_files.h"
#include "imgui_palette.h"
#include "ui/form_kit.h"
#include "ui/text_layout.h"
#include "ui/ui_context.h"
#include "whiteout/flakes/content_provider.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <imgui.h>

#include <cstdio>
#include <optional>
#include <string>
#include <utility>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;

namespace {

using form_kit::T;

} // namespace

void NodeInspector::Fields::FaceStatus(std::string& path) {
    const ImVec4 warn = ImGui::GetStyleColorVec4(ImGuiCol_PlotHistogram);
    const auto warned = [&](const char* text) {
        ImGui::PushStyleColor(ImGuiCol_Text, ui::ChromeInk(warn));
        ui::WrappedText(text);
        ImGui::PopStyleColor();
    };
    const auto quiet = [](const char* text) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ui::WrappedText(text);
        ImGui::PopStyleColor();
    };
    // Only the first actor in the file is opened: say so on any other.
    for (u32 n = 0; n < node_; ++n) {
        if (tree_.nodes[n].kind != wem::NodeKind::Wc3FaceFx || tree_.nodes[n].removed)
            continue;
        char line[256];
        std::snprintf(line, sizeof(line), T("edit.facefx.not_first"),
                      NodeInspector::NodeLabel(tree_, n).c_str());
        warned(line);
        return;
    }
    if (path.empty()) {
        quiet(T("edit.facefx.none"));
        return;
    }
#if !WDX_HAVE_FACE
    quiet(T("edit.facefx.no_reader"));
#else
    NodeInspector::FaceActor& actor = panel_.ReadFaceActor(session_, path);
    if (!actor.rig) {
        warned(T("edit.facefx.unread"));
        if (!actor.error.empty()) {
            char why[512];
            std::snprintf(why, sizeof(why), T("edit.facefx.refused"), actor.error.c_str());
            quiet(why);
        }
        return;
    }
    const face::RigFit& fit = actor.fit;
    char line[512];
    if (fit.Fits()) {
        std::snprintf(line, sizeof(line), T("edit.facefx.binds"), static_cast<int>(fit.bones.size()));
        ui::WrappedText(line);
    } else {
        // A renamed bone is not found by its old name either.
        if (const u32 lost = fit.Missing() + fit.Renamed(); lost != 0) {
            i18n::Format(line, sizeof(line), "edit.facefx.lacks", static_cast<int>(lost),
                         static_cast<int>(fit.bones.size()));
            warned(line);
        }
        if (const u32 moved = fit.Reparented(); moved != 0) {
            std::snprintf(line, sizeof(line), T("edit.facefx.moved"), static_cast<int>(moved));
            warned(line);
        }
        if (const u32 rebound = fit.Rebound(); rebound != 0) {
            std::snprintf(line, sizeof(line), T("edit.facefx.rebound"), static_cast<int>(rebound));
            warned(line);
        }
        for (const face::BoneFit& bone : fit.bones)
            FaceChange(bone);
        if (const u32 rough = fit.Inexact(); rough != 0) {
            std::snprintf(line, sizeof(line), T("edit.facefx.inexact"), static_cast<int>(rough));
            quiet(line);
        }
    }
    // A shipped actor is left alone (Q3): what that means, said once.
    if (const u32 turning = fit.TurnsWithBones(); turning != 0) {
        std::snprintf(line, sizeof(line), T("edit.facefx.rebound_shipped"), static_cast<int>(turning));
        quiet(line);
    }
    SaveAsWfd(actor, path);
    Align(actor);
    FaceSummary(actor);
#endif
}

#if WDX_HAVE_FACE

void NodeInspector::Fields::Align(NodeInspector::FaceActor& actor) {
    if (actor.own || !actor.rig)
        return;
    edit::FaceFxAlignment plan;
    edit::AlignToFaceFxActor(session_, actor.rests, &plan, /*apply=*/false);
    const char* refusal = plan.refused ? plan.refused : plan.oriented == 0 ? "edit.facefx.align.none" : nullptr;
    ImGui::SameLine();
    ImGui::BeginDisabled(refusal != nullptr);
    const bool pressed = ImGui::Button(T("edit.facefx.align"));
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_DelayNormal))
        ImGui::SetTooltip("%s", T(refusal ? refusal : "edit.facefx.align.tip"));
    if (pressed && !refusal) {
        edit::FaceFxAlignment done;
        session_.Commit(edit::AlignToFaceFxActor(session_, actor.rests, &done));
        char line[256];
        i18n::Format(line, sizeof(line), "edit.facefx.align.done", static_cast<int>(done.oriented),
                     static_cast<int>(done.skipped));
        actor.notice = line;
        actor.noticeFailed = false;
    }
}

void NodeInspector::Fields::FaceChange(const face::BoneFit& bone) {
    if (!bone.Changes())
        return;
    char line[512];
    if (bone.missing) {
        std::snprintf(line, sizeof(line), T("edit.facefx.row.missing"), bone.bone.c_str());
    } else if (bone.reparented) {
        const std::string from = bone.oldParent.empty() ? T("edit.facefx.root") : bone.oldParent;
        const std::string to = bone.newParent.empty() ? T("edit.facefx.root") : bone.newParent;
        i18n::Format(line, sizeof(line), "edit.facefx.row.reparented", bone.bone.c_str(),
                     from.c_str(), to.c_str());
    } else if (bone.rebound) {
        std::snprintf(line, sizeof(line), T("edit.facefx.row.rebound"), bone.bone.c_str());
    } else {
        i18n::Format(line, sizeof(line), "edit.facefx.row.renamed", bone.bone.c_str(),
                     bone.renamedTo.c_str());
    }
    const bool rough = (bone.reparented || bone.rebound) && !bone.exact;
    if (rough)
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::Bullet();
    ImGui::SameLine();
    ui::WrappedText(line);
    if (rough) {
        ImGui::PopStyleColor();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
            ImGui::SetTooltip("%s",
                              T(bone.parentLost ? "edit.facefx.parent_lost.tip" : "edit.facefx.inexact.tip"));
    }
}

void NodeInspector::Fields::SaveAsWfd(NodeInspector::FaceActor& actor, std::string& path) {
    const DocumentState& state = panel_.ctx_.app.Documents().ActiveState();
    const std::filesystem::path folder = FaceFolderOf(state);
    // The model's own WFD that fits it is saved already.
    const char* refusal = face::IsWfdPath(path) && actor.own && actor.fit.Fits() ? "edit.facefx.regenerate.fits"
                          : folder.empty()                                      ? "edit.facefx.regenerate.no_folder"
                                                                                : nullptr;
    const std::string stored = edit::RegeneratedActorPath(
        FaceStemOf(state), path,
        [&](const std::string& name) {
            std::error_code ec;
            return !folder.empty() && std::filesystem::exists(folder / io::FsPathFromUtf8(name), ec);
        },
        ".wfd");
    bool save = false;
    ImGui::BeginDisabled(refusal != nullptr);
    save = ImGui::Button(T("edit.facefx.regenerate"));
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_DelayNormal)) {
        char tip[768];
        if (refusal)
            std::snprintf(tip, sizeof(tip), "%s", T(refusal));
        else
            std::snprintf(tip, sizeof(tip), T("edit.facefx.regenerate.tip"), stored.c_str());
        ImGui::SetTooltip("%s", tip);
    }

    // A game's actor just picked: whether to keep it or save it as this model's.
    const std::string ask = std::string(T("edit.facefx.ask.title")) + "###facefx_ask_wfd";
    if (panel_.faceAskWfd_) {
        panel_.faceAskWfd_ = false;
        if (!refusal && !face::IsWfdPath(path))
            ImGui::OpenPopup(ask.c_str());
    }
    if (ImGui::BeginPopupModal(ask.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        char prompt[768];
        i18n::Format(prompt, sizeof(prompt), "edit.facefx.ask.prompt", path.c_str(), stored.c_str());
        ui::WrappedText(prompt, ImGui::GetCursorPosX() + ImGui::GetFontSize() * 28.0f);
        if (ImGui::Button(T("edit.facefx.ask.save"))) {
            save = refusal == nullptr;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button(T("edit.facefx.ask.keep")) || ImGui::IsKeyPressed(ImGuiKey_Escape))
            ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }

    if (save && !refusal) {
        char line[512];
        const edit::FaceFxFitModels models = edit::FaceFxFitModelsOf(session_, path);
        std::string why;
        const std::optional<face::WrittenFace> made = face::WriteFace(
            *actor.rig, models.before, models.after, actor.own, face::FaceTarget::Wfd, "face", &why);
        if (!made) {
            std::snprintf(line, sizeof(line), T("edit.facefx.refused"), why.c_str());
            actor.notice = line;
            actor.noticeFailed = true;
        } else if (!WriteFileCreatingDirs(folder / io::FsPathFromUtf8(stored), made->files.front().bytes)) {
            std::snprintf(line, sizeof(line), T("edit.facefx.regenerate.failed"), stored.c_str());
            actor.notice = line;
            actor.noticeFailed = true;
        } else {
            i18n::Format(line, sizeof(line), "edit.facefx.regenerated", stored.c_str(),
                         static_cast<int>(made->fit.Missing()),
                         static_cast<int>(made->fit.Renamed()),
                         static_cast<int>(made->fit.Reparented()));
            std::string notice = line;
            // The repoint and the frames the new file fits at, one step: an
            // undo is the old face at the frames it fitted.
            edit::PointFaceFxAt(session_, stored, T("edit.facefx.regenerate"));
            ++panel_.faceActorSerial_;
            // Read again, and the notice kept across the re-read.
            NodeInspector::FaceActor& again = panel_.ReadFaceActor(session_, stored);
            again.notice = std::move(notice);
            again.noticeFailed = false;
            return;
        }
    }
    if (!actor.notice.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text,
                              actor.noticeFailed ? ui::ChromeInk(ImGui::GetStyleColorVec4(ImGuiCol_PlotHistogram))
                                                 : ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ui::WrappedText(actor.notice.c_str());
        ImGui::PopStyleColor();
    }
}

void NodeInspector::Fields::FaceSummary(const NodeInspector::FaceActor& actor) {
    if (!Begin("edit.facefx.section", true))
        return;
    const face::RigSummary& rig = actor.summary;
    char value[512];
    ImGui::LabelText(T("edit.facefx.name"), "%s", rig.name.c_str());
    // The file's own name in the row; where it was found on hover.
    const usize slash = actor.opened.find_last_of("/\\");
    const std::string leaf = slash == std::string::npos ? actor.opened : actor.opened.substr(slash + 1);
    ImGui::LabelText(T("edit.facefx.file"), "%s", leaf.c_str());
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
        ImGui::SetTooltip("%s", actor.opened.c_str());
    i18n::Format(value, sizeof(value), "edit.facefx.controls_value", static_cast<int>(rig.controls),
                 static_cast<int>(rig.poses));
    ImGui::LabelText(T("edit.facefx.controls"), "%s", value);
    // Names, each the file's own: listed as they are.
    const auto listed = [](const std::vector<std::string>& names) {
        std::string out;
        for (const std::string& name : names)
            out += (out.empty() ? "" : ", ") + name;
        return out.empty() ? std::string(T("edit.panel.none")) : out;
    };
    ImGui::LabelText(T("edit.facefx.lines"), "%s", listed(rig.lines).c_str());
    ImGui::LabelText(T("edit.facefx.maps"), "%s", listed(rig.maps).c_str());
    // Each bone, and the node it binds once regenerated where that changes.
    char header[128];
    std::snprintf(header, sizeof(header), T("edit.facefx.bone_list"), static_cast<int>(rig.bones.size()));
    if (ImGui::TreeNode("##facefx_bones", "%s", header)) {
        const ImVec4 warn = ui::ChromeInk(ImGui::GetStyleColorVec4(ImGuiCol_PlotHistogram));
        for (const face::BoneFit& bone : actor.fit.bones) {
            const bool lost = bone.missing || bone.renamed;
            if (lost)
                ImGui::PushStyleColor(ImGuiCol_Text, warn);
            if (bone.renamed)
                ImGui::BulletText("%s \xE2\x86\x92 %s", bone.bone.c_str(), bone.renamedTo.c_str());
            else
                ImGui::BulletText("%s", bone.bone.c_str());
            if (lost)
                ImGui::PopStyleColor();
        }
        ImGui::TreePop();
    }
    End();
}

NodeInspector::FaceActor& NodeInspector::ReadFaceActor(edit::EditSession& session, const std::string& path) {
    const Document* doc = ctx_.app.Documents().Active();
    const void* provider = doc ? doc->provider.get() : nullptr;
    FaceActor& actor = faceActor_;
    if (!actor.read || actor.path != path || actor.provider != provider || actor.serial != faceActorSerial_) {
        actor = FaceActor{};
        actor.read = true;
        actor.path = path;
        actor.provider = provider;
        actor.serial = faceActorSerial_;
        // A WFD is read beside the model, a game's actor through its storage.
        if (face::IsWfdPath(path)) {
            if (const std::filesystem::path folder = FaceFolderOf(ctx_.app.Documents().ActiveState()); !folder.empty())
                actor.rig = face::ReadWfdRig(folder / io::FsPathFromUtf8(path), &actor.error);
        } else if (doc && doc->provider) {
            const std::vector<std::string> candidates = face::Warcraft3RigCandidates(path);
            actor.rig = face::ReadRig(*doc->provider, face::FaceGame::Warcraft3, candidates, &actor.error);
        }
        if (actor.rig) {
            actor.opened = actor.rig->path;
            actor.summary = face::Summarize(*actor.rig);
            actor.rests = face::RestsOf(*actor.rig);
        }
    }
    if (actor.rig && (actor.fitSession != session.Serial() || actor.fitGeneration != session.Generation() ||
                      actor.fitRevision != session.Revision() || actor.fitNumbering != session.Numbering())) {
        actor.fitSession = session.Serial();
        actor.fitGeneration = session.Generation();
        actor.fitRevision = session.Revision();
        actor.fitNumbering = session.Numbering();
        actor.own = edit::IsOwnFaceFxActor(io::PathToUtf8(ctx_.app.Documents().ActiveState().modelPath.stem()), path);
        const edit::FaceFxFitModels models = edit::FaceFxFitModelsOf(session, path);
        actor.fit = face::PlanFit(*actor.rig, models.before, models.after, actor.own);
    }
    return actor;
}

#endif // WDX_HAVE_FACE

} // namespace whiteout::flakes
