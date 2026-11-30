// A FaceFX node's form: the actor at its path, how it fits the model, and
// Regenerate (node_fields.h).

#include "ui/services/node_fields.h"

#include "app/storage_explorer_host.h"
#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/facefx_edit.h"
#include "edit/sc2_effect_fields.h"
#include "export/texture_io.h"
#include "imgui_palette.h"
#include "io/facefx_actor.h"
#include "io/load_task.h"
#include "io/sc2/sc2_event_data.h"
#include "session/storage_session.h"
#include "texture_thumbnail_cache.h"
#include "ui/form_kit.h"
#include "ui/sc2_forces_form.h"
#include "ui/services/curve_editor.h"
#include "ui/services/node_overlay.h"
#include "ui/ui_context.h"
#include "whiteout/flakes/content_provider.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <imgui.h>

#include <algorithm>
#include <cstdio>
#include <memory>
#include <optional>
#include <span>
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
        ImGui::TextWrapped("%s", text);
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
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped("%s", T("edit.facefx.none"));
        ImGui::PopStyleColor();
        return;
    }
    NodeInspector::FaceActor& actor = panel_.ReadFaceActor(session_, path);
    if (!actor.bones) {
        warned(T("edit.facefx.unread"));
        return;
    }
    const io::FaceFxFit& fit = actor.fit;
    char line[512];
    if (fit.Fits()) {
        std::snprintf(line, sizeof(line), T("edit.facefx.binds"), static_cast<int>(fit.bones.size()));
        ImGui::TextWrapped("%s", line);
    } else {
        // A renamed bone is not found by its old name either.
        if (const u32 lost = fit.Missing() + fit.Renamed(); lost != 0) {
            std::snprintf(line, sizeof(line), T("edit.facefx.lacks"), static_cast<int>(lost),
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
        for (const io::FaceFxBoneFit& bone : fit.bones)
            FaceChange(bone);
        if (const u32 rough = fit.Inexact(); rough != 0) {
            std::snprintf(line, sizeof(line), T("edit.facefx.inexact"), static_cast<int>(rough));
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            ImGui::TextWrapped("%s", line);
            ImGui::PopStyleColor();
        }
    }
    // A shipped actor is left alone (Q3): what that means, said once.
    if (const u32 turning = fit.TurnsWithBones(); turning != 0) {
        std::snprintf(line, sizeof(line), T("edit.facefx.rebound_shipped"), static_cast<int>(turning));
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped("%s", line);
        ImGui::PopStyleColor();
    }
    Regenerate(actor, path);
    Align(actor);
    FaceSummary(actor);
}

void NodeInspector::Fields::Align(NodeInspector::FaceActor& actor) {
    if (actor.own || !actor.archive)
        return;
    edit::FaceFxAlignment plan;
    edit::AlignToFaceFxActor(session_, *actor.archive, &plan, /*apply=*/false);
    const char* refusal = plan.refused ? plan.refused : plan.oriented == 0 ? "edit.facefx.align.none" : nullptr;
    ImGui::SameLine();
    ImGui::BeginDisabled(refusal != nullptr);
    const bool pressed = ImGui::Button(T("edit.facefx.align"));
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_DelayNormal))
        ImGui::SetTooltip("%s", T(refusal ? refusal : "edit.facefx.align.tip"));
    if (pressed && !refusal) {
        edit::FaceFxAlignment done;
        session_.Commit(edit::AlignToFaceFxActor(session_, *actor.archive, &done));
        char line[256];
        std::snprintf(line, sizeof(line), T("edit.facefx.align.done"), static_cast<int>(done.oriented),
                      static_cast<int>(done.skipped));
        actor.notice = line;
        actor.noticeFailed = false;
    }
}

void NodeInspector::Fields::FaceChange(const io::FaceFxBoneFit& bone) {
    if (!bone.Changes())
        return;
    char line[512];
    if (bone.missing) {
        std::snprintf(line, sizeof(line), T("edit.facefx.row.missing"), bone.bone.c_str());
    } else if (bone.reparented) {
        const std::string from = bone.oldParent.empty() ? T("edit.facefx.root") : bone.oldParent;
        const std::string to = bone.newParent.empty() ? T("edit.facefx.root") : bone.newParent;
        std::snprintf(line, sizeof(line), T("edit.facefx.row.reparented"), bone.bone.c_str(), from.c_str(),
                      to.c_str());
    } else if (bone.rebound) {
        std::snprintf(line, sizeof(line), T("edit.facefx.row.rebound"), bone.bone.c_str());
    } else {
        std::snprintf(line, sizeof(line), T("edit.facefx.row.renamed"), bone.bone.c_str(),
                      bone.renamedTo.c_str());
    }
    const bool rough = (bone.reparented || bone.rebound) && !bone.exact;
    if (rough)
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::Bullet();
    ImGui::SameLine();
    ImGui::TextWrapped("%s", line);
    if (rough) {
        ImGui::PopStyleColor();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
            ImGui::SetTooltip("%s",
                              T(bone.parentLost ? "edit.facefx.parent_lost.tip" : "edit.facefx.inexact.tip"));
    }
}

void NodeInspector::Fields::Regenerate(NodeInspector::FaceActor& actor, std::string& path) {
    const std::filesystem::path folder = panel_.DiskFolder();
    const char* refusal = actor.fit.Fits()    ? "edit.facefx.regenerate.fits"
                          : !actor.archive    ? "edit.facefx.regenerate.unread"
                          : folder.empty()    ? "edit.facefx.regenerate.no_folder"
                                              : nullptr;
    const std::filesystem::path& model = panel_.ctx_.app.Documents().ActiveState().modelPath;
    const std::string stored =
        edit::RegeneratedActorPath(io::PathToUtf8(model.stem()), path, [&](const std::string& name) {
            std::error_code ec;
            return !folder.empty() && std::filesystem::exists(folder / io::FsPathFromUtf8(name), ec);
        });
    ImGui::BeginDisabled(refusal != nullptr);
    const bool pressed = ImGui::Button(T("edit.facefx.regenerate"));
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_DelayNormal)) {
        char tip[768];
        if (refusal)
            std::snprintf(tip, sizeof(tip), "%s", T(refusal));
        else
            std::snprintf(tip, sizeof(tip), T("edit.facefx.regenerate.tip"), stored.c_str());
        ImGui::SetTooltip("%s", tip);
    }
    if (pressed && !refusal) {
        char line[512];
        const std::optional<edit::FaceFxRegenerated> made =
            edit::RegenerateFaceFxActor(session_, path, *actor.archive, actor.own);
        if (!made || !WriteFileCreatingDirs(folder / io::FsPathFromUtf8(stored), made->bytes)) {
            std::snprintf(line, sizeof(line), T("edit.facefx.regenerate.failed"), stored.c_str());
            actor.notice = line;
            actor.noticeFailed = true;
        } else {
            // The new file fits the model as it stands; the old one keeps
            // the rig it fitted, for an undo back to it.
            edit::NoteFaceFxRig(session_, stored);
            std::snprintf(line, sizeof(line), T("edit.facefx.regenerated"), stored.c_str(),
                          static_cast<int>(made->fit.Missing()), static_cast<int>(made->fit.Renamed()),
                          static_cast<int>(made->fit.Reparented()));
            std::string notice = line;
            // The repoint and the frames the new file fits at, one step:
            // an undo is the old actor at the frames it fitted.
            session_.BeginGroup(T("edit.facefx.regenerate"));
            Discrete("##regenerated", path, [&](std::string& v) {
                v = stored;
                return v != path;
            });
            session_.Commit(edit::ResetFaceFxFit(tree_));
            session_.EndGroup();
            ++panel_.faceActorSerial_;
            // Read again, and the notice kept across the re-read.
            NodeInspector::FaceActor& again = panel_.ReadFaceActor(session_, path);
            again.notice = std::move(notice);
            again.noticeFailed = false;
            return;
        }
    }
    if (!actor.notice.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text,
                              actor.noticeFailed ? ui::ChromeInk(ImGui::GetStyleColorVec4(ImGuiCol_PlotHistogram))
                                                 : ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped("%s", actor.notice.c_str());
        ImGui::PopStyleColor();
    }
}

void NodeInspector::Fields::FaceSummary(const NodeInspector::FaceActor& actor) {
    if (!Begin("edit.facefx.section", true))
        return;
    char value[512];
    ImGui::LabelText(T("edit.facefx.name"), "%s", actor.name.c_str());
    // The file's own name in the row; where it was found, and the SDK that
    // wrote it, on hover.
    const usize slash = actor.opened.find_last_of("/\\");
    const std::string leaf = slash == std::string::npos ? actor.opened : actor.opened.substr(slash + 1);
    ImGui::LabelText(T("edit.facefx.file"), "%s", leaf.c_str());
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
        if (actor.archive)
            std::snprintf(value, sizeof(value), T("edit.facefx.file_value"), actor.opened.c_str(),
                          static_cast<int>(actor.archive->header.sdk),
                          static_cast<int>(actor.archive->header.format));
        else
            std::snprintf(value, sizeof(value), "%s", actor.opened.c_str());
        ImGui::SetTooltip("%s", value);
    }
    if (actor.archive) {
        const io::FaceFxArchive& a = *actor.archive;
        const auto poses = std::count_if(a.graph.nodes.begin(), a.graph.nodes.end(),
                                         [](const io::FaceFxGraphNode& n) { return n.type == 4; });
        std::snprintf(value, sizeof(value), T("edit.facefx.graph_value"), static_cast<int>(a.graph.nodes.size()),
                      static_cast<int>(poses));
        ImGui::LabelText(T("edit.facefx.graph"), "%s", value);
        std::string anims;
        const auto list = [&](const io::FaceFxAnimGroup& group) {
            for (const io::FaceFxAnim& anim : group.anims)
                anims += (anims.empty() ? "" : ", ") + anim.name;
        };
        list(a.defaultGroup);
        for (const io::FaceFxAnimGroup& group : a.groups)
            list(group);
        if (anims.empty())
            anims = T("edit.panel.none");
        ImGui::LabelText(T("edit.facefx.anims"), "%s", anims.c_str());
        std::snprintf(value, sizeof(value), T("edit.facefx.phonemes_value"),
                      static_cast<int>(a.phonemes.map.size()), static_cast<int>(a.phonemes.targets.size()));
        ImGui::LabelText(T("edit.facefx.phonemes"), "%s", value);
    } else {
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        std::snprintf(value, sizeof(value), T("edit.facefx.partial"), actor.archiveError.c_str());
        ImGui::TextWrapped("%s", value);
        ImGui::PopStyleColor();
    }
    // Each bone and the model node the game moves with it.
    char header[128];
    std::snprintf(header, sizeof(header), T("edit.facefx.bone_list"), static_cast<int>(actor.bones->size()));
    if (ImGui::TreeNode("##facefx_bones", "%s", header)) {
        const ImVec4 warn = ui::ChromeInk(ImGui::GetStyleColorVec4(ImGuiCol_PlotHistogram));
        for (const io::FaceFxBoneFit& bone : actor.fit.bones) {
            const bool lost = bone.missing || bone.renamed;
            if (lost)
                ImGui::PushStyleColor(ImGuiCol_Text, warn);
            if (bone.node != bone.bone)
                ImGui::BulletText("%s \xE2\x86\x92 %s", bone.bone.c_str(), bone.node.c_str());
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
        // The first candidate that opens is the one the game takes, read or not.
        for (const std::string& candidate : io::FaceFxActorPaths(path)) {
            const std::optional<std::vector<u8>> bytes =
                doc && doc->provider ? doc->provider->ReadFile(candidate) : std::nullopt;
            if (!bytes)
                continue;
            actor.opened = candidate;
            actor.archive = io::ReadFaceFxArchive(*bytes, &actor.archiveError);
            if (actor.archive) {
                actor.name = actor.archive->name;
                actor.bones.emplace();
                for (const io::FaceFxBone& bone : actor.archive->bones)
                    actor.bones->push_back(bone.name);
            } else if (const std::optional<io::FaceFxActor> partial = io::ReadFaceFxActor(*bytes)) {
                actor.name = partial->name;
                actor.bones = partial->bones;
            }
            break;
        }
    }
    if (actor.bones && (actor.fitSession != session.Serial() || actor.fitGeneration != session.Generation() ||
                        actor.fitRevision != session.Revision() || actor.fitNumbering != session.Numbering())) {
        actor.fitSession = session.Serial();
        actor.fitGeneration = session.Generation();
        actor.fitRevision = session.Revision();
        actor.fitNumbering = session.Numbering();
        actor.own = edit::IsOwnFaceFxActor(io::PathToUtf8(ctx_.app.Documents().ActiveState().modelPath.stem()), path);
        actor.fit = edit::CheckFaceFxActor(session, path, *actor.bones, actor.own);
    }
    return actor;
}

} // namespace whiteout::flakes
