#include "edit/envelope_preview.h"

#include "edit/edit_session.h"

#include <algorithm>
#include <span>
#include <utility>

namespace whiteout::flakes::edit {

namespace {

/// Both end it after the session let go of the gesture.
void Journal(EditSession& session, EnvelopePreview& preview) {
    preview.open = false;
    SkinEdit made = MakeSkinEdit(session.Document().models[session.ModelIndex()], std::move(preview.before));
    if (!made.empty())
        session.Commit(std::move(made));
}

void PutBack(EditSession& session, EnvelopePreview& preview) {
    preview.open = false;
    RestoreSkin(session.Document().models[session.ModelIndex()], preview.before);
    session.MarkWritten();
}

SkinCapture CaptureEveryPoint(const EditSession& session, const wem::Model& model) {
    SkinCapture capture;
    const std::span<const wem::skinning::PointTable> points = session.AllPoints();
    for (u32 mesh = 0; mesh < model.meshes.size() && mesh < points.size(); ++mesh) {
        BrushDab whole;
        whole.points.resize(points[mesh].pointCount);
        for (u32 point = 0; point < points[mesh].pointCount; ++point)
            whole.points[point] = point;
        CaptureDab(capture, model, mesh, points, whole);
    }
    return capture;
}

} // namespace

void WriteEnvelopePreview(EditSession& session, std::shared_ptr<EnvelopePreview>& preview) {
    if (preview && preview->open) {
        RestoreSkin(session.Document().models[session.ModelIndex()], preview->before);
    } else {
        preview = std::make_shared<EnvelopePreview>();
        EditSession::HostGesture gesture;
        gesture.apply = [preview](EditSession& s) { Journal(s, *preview); };
        gesture.cancel = [preview](EditSession& s) { PutBack(s, *preview); };
        gesture.token = preview.get();
        // Before the capture: it settles whatever else was open.
        session.BeginHostGesture(std::move(gesture));
        preview->before = CaptureEveryPoint(session, session.Document().models[session.ModelIndex()]);
        preview->session = session.Serial();
        preview->open = true;
        for (const SkinCapture::MeshEntry& entry : preview->before.meshes)
            preview->meshes.push_back(entry.mesh);
    }
    preview->bone = session.PrimaryBone();
    preview->result = ApplyEnvelopes(session.Document().models[session.ModelIndex()], session.SkinPicks(),
                                     session.AllPoints(), {})
                          .result;
    session.MarkWritten();
}

void ApplyEnvelopePreview(EditSession& session, EnvelopePreview& preview) {
    if (!preview.open)
        return;
    session.EndHostGesture(&preview);
    Journal(session, preview);
}

void CancelEnvelopePreview(EditSession& session, EnvelopePreview& preview) {
    if (!preview.open)
        return;
    session.EndHostGesture(&preview);
    PutBack(session, preview);
}

void CommitEnvelope(EditSession& session, std::shared_ptr<EnvelopePreview>& preview, SkinSetupEdit setup) {
    if (setup.empty())
        return;
    const bool previewing = preview && preview->open && preview->session == session.Serial();
    const u32 bone = previewing ? preview->bone : wem::kInvalidNode;
    if (previewing)
        CancelEnvelopePreview(session, *preview);
    session.Commit(std::move(setup));
    if (!previewing)
        return;
    WriteEnvelopePreview(session, preview);
    // Still of the bone it was of, though the selection may have moved on.
    preview->bone = bone;
}

wem::Envelope TypedEnvelope(const wem::Envelope& base, const wem::Envelope& shown,
                            const wem::Envelope& next) {
    wem::Envelope out = shown;
    out.falloff = next.falloff;
    const auto end = [&](f32 wem::Envelope::* inner, f32 wem::Envelope::* outer) {
        if (next.*inner != shown.*inner) {
            out.*inner = std::max(next.*inner, 0.0f);
            out.*outer = std::max(base.*outer, out.*inner);
        } else if (next.*outer != shown.*outer) {
            out.*outer = std::max(next.*outer, 0.0f);
            out.*inner = std::min(base.*inner, out.*outer);
        }
    };
    end(&wem::Envelope::innerStart, &wem::Envelope::outerStart);
    end(&wem::Envelope::innerEnd, &wem::Envelope::outerEnd);
    return out;
}

} // namespace whiteout::flakes::edit
