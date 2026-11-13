#include "ui/merge_window_common.h"

#include "documents/document_manager.h"
#include "edit/node_filter.h"
#include "localization.h"

#include <whiteout/models/wem/anim/track_read.h>

#include <imgui.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace whiteout::flakes::merge_ui {

const char* T(const char* key) {
    return i18n::tr(key);
}

void Tip(const char* key) {
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", T(key));
}

void Note(const char* key) {
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("%s", T(key));
    ImGui::PopStyleColor();
}

std::string UseSentence(const edit::MergeClipUse& use, const wem::Document& donor) {
    const std::string from = use.donorClip < donor.clips.size() ? donor.clips[use.donorClip].name : std::string();
    char line[320];
    if (use.becomes == edit::ClipBecomes::New)
        std::snprintf(line, sizeof(line), T("merge.summary.use.new"), from.c_str(), use.name.c_str());
    else if (use.becomes == edit::ClipBecomes::Into)
        std::snprintf(line, sizeof(line), T("merge.summary.use.into"), from.c_str(), use.into.c_str());
    else
        std::snprintf(line, sizeof(line), T("merge.summary.use.skip"), from.c_str());
    std::string out = line;
    if (use.becomes == edit::ClipBecomes::Into) {
        out += ", ";
        if (use.fit == edit::ClipFit::Stretch) {
            out += T("merge.summary.use.stretched");
        } else {
            std::snprintf(line, sizeof(line), T("merge.summary.use.as_is"), static_cast<double>(use.offset));
            out += line;
        }
    }
    if (use.reverse) {
        out += ", ";
        out += T("merge.summary.use.reversed");
    }
    if (use.mirror) {
        out += ", ";
        out += T("merge.summary.use.mirrored");
    }
    return out;
}

wem::Document SoloEmitter(const wem::Document& donor, u32 model, u32 node) {
    wem::Document solo = donor;
    if (model >= solo.models.size())
        return solo;
    wem::Model& owner = solo.models[model];
    std::vector<u8> quiet(owner.nodes.size(), 0);
    for (u32 n = 0; n < owner.nodes.size(); ++n) {
        wem::Node& other = owner.nodes.nodes[n];
        const edit::NodeFamily family = edit::FamilyOf(other.kind);
        if (n == node || (family != edit::NodeFamily::Particles && family != edit::NodeFamily::Ribbons))
            continue;
        other.kind = wem::NodeKind::Helper;
        other.resetPayloadForKind();
        quiet[n] = 1;
    }
    std::erase_if(owner.animChannels.channels, [&](const wem::AnimChannel& channel) {
        const wem::TrackTarget& target = channel.target;
        return target.kind == wem::TrackTarget::Kind::Node && target.node < quiet.size() && quiet[target.node] &&
               target.channel != wem::Channel::Translation && target.channel != wem::Channel::Rotation &&
               target.channel != wem::Channel::Scale;
    });
    return solo;
}

i32 OpenTabPicker(const char* id, const DocumentManager& documents) {
    i32 picked = -1;
    if (ImGui::BeginCombo(id, T("merge.tab"), ImGuiComboFlags_WidthFitPreview)) {
        for (i32 t = 0; t < documents.Count(); ++t) {
            const Document* doc = documents.At(t);
            if (!doc)
                continue;
            ImGui::PushID(t);
            std::string label = doc->title;
            if (t == documents.ActiveIndex()) {
                label += ' ';
                label += T("merge.tab.this");
            }
            if (ImGui::Selectable(label.c_str()))
                picked = t;
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    Tip("merge.tab.tip");
    return picked;
}

u32 ClipShowing(const wem::Document& document, u32 model, u32 node) {
    if (model >= document.models.size())
        return wem::kInvalidIndex;
    const wem::AnimChannel* visibility = nullptr;
    for (const wem::AnimChannel& channel : document.models[model].animChannels.channels)
        if (channel.target.kind == wem::TrackTarget::Kind::Node && channel.target.node == node &&
            channel.target.channel == wem::Channel::Visibility)
            visibility = &channel;
    u32 first = wem::kInvalidIndex;
    for (u32 c = 0; c < document.clips.size(); ++c) {
        const wem::Clip& clip = document.clips[c];
        if (clip.model != model || wem::IsGlobalLoop(clip))
            continue;
        if (first == wem::kInvalidIndex)
            first = c;
        if (!visibility)
            return c;
        const wem::SubTrack* track = wem::FindSubTrack(clip, visibility->id);
        if (!track || track->times.empty())
            continue;
        // Shown anywhere in it: a key above the draw threshold.
        const usize element = wem::geom::AttrTypeSize(visibility->valueType);
        for (usize k = 0; k < track->times.size(); ++k) {
            const usize at = k * element * wem::ValuesPerKey(track->interp);
            if (visibility->valueType == wem::geom::AttrType::F32 && at + sizeof(f32) <= track->values.size()) {
                f32 v;
                std::memcpy(&v, track->values.data() + at, sizeof(f32));
                if (v > 0.5f)
                    return c;
            }
        }
    }
    return first;
}

} // namespace whiteout::flakes::merge_ui
