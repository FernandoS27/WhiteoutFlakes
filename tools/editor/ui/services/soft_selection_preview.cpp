#include "ui/services/soft_selection_preview.h"

#include "edit/edit_session.h"
#include "edit/element_edits.h"
#include "edit/element_view.h"
#include "renderer/render_service.h"

#include <algorithm>
#include <utility>

namespace whiteout::flakes::ui {

std::vector<u64> SoftSelectionPreview::KeyOf(const edit::ElementScope& scope, edit::MeshLevel level, u32 hidden,
                                    bool across) const {
    const edit::EditSession& session = scope.session;
    std::vector<u64> key{session.Serial(), session.SelectionSerial(), static_cast<u64>(level), hidden, across ? 1u : 0u};
    for (u32 m = 0; m < scope.views.views.size(); ++m) {
        const edit::PreparedMesh* view = scope.views.Of(m);
        const bool offered = m < scope.offered.size() && scope.offered[m] != 0;
        if (!view || !offered) {
            key.push_back(0);
            continue;
        }
        key.insert(key.end(), {(static_cast<u64>(view->key.topology) << 32) | view->key.positions,
                               view->key.meshNumbering, view->key.skinPrint, view->posedAt});
    }
    return key;
}

void SoftSelectionPreview::Drop() {
    field_.reset();
    key_.clear();
    reached_ = 0;
    if (!weights_.empty())
        ++serial_;
    weights_.clear();
}

void SoftSelectionPreview::Update(const edit::ElementScope& scope, edit::MeshLevel level, const edit::MoveDrag* drag,
                         u32 hidden, bool shown) {
    edit::SoftSelection settings = scope.session.State<edit::SoftSelection>();
    // A drag keeps the field it was weighed over, and has none to show when
    // it began with the setting off.
    if (!shown || !edit::Reaches(settings) || (drag && !drag->field)) {
        Drop();
        return;
    }
    // Which way the view looks is nothing to a reach not measured across it.
    if (settings.distance != edit::SoftDistance::View)
        settings.sight = {0, 0, 0};
    bool moved = false;
    if (drag) {
        moved = field_ != drag->field;
        field_ = drag->field;
        key_.clear();
    } else if (std::vector<u64> key = KeyOf(scope, level, hidden, settings.acrossMeshes); !field_ || key != key_) {
        moved = true;
        field_ = std::make_shared<const edit::SoftField>(edit::SoftFieldOf(scope, level, settings.acrossMeshes));
        key_ = std::move(key);
    }
    if (!moved && settings == by_)
        return;
    by_ = settings;
    const edit::SoftWeights weights = edit::WeighSoft(*field_, settings);
    reached_ = weights.reached;
    weights_.assign(scope.views.views.size(), {});
    // With nothing past the selection there is nothing the selection's own
    // colour does not say.
    if (reached_ != 0)
        for (const edit::SoftField::Mesh& mesh : field_->meshes)
            if (mesh.mesh < weights_.size())
                weights_[mesh.mesh] = edit::VertexWeights(mesh, weights);
    ++serial_;
}

void SoftSelectionPreview::Publish(renderer::RenderService& service, u32 actor, const edit::ElementViews& views, u32 maps) {
    if (sentSerial_ == serial_ && sentMaps_ == maps)
        return;
    std::vector<i32> now;
    std::vector<f32> drawn;
    for (u32 m = 0; m < views.drawn.size(); ++m) {
        if (!On(m))
            continue;
        for (const edit::DrawnMap& map : views.drawn[m]) {
            drawn.resize(map.vertexOf.size());
            for (usize v = 0; v < drawn.size(); ++v)
                drawn[v] = map.vertexOf[v] < weights_[m].size() ? weights_[m][map.vertexOf[v]] : 0.0f;
            service.SetGeosetSoftWeights(actor, static_cast<i32>(map.geoset), drawn);
            now.push_back(static_cast<i32>(map.geoset));
        }
    }
    for (const i32 geoset : sent_)
        if (std::find(now.begin(), now.end(), geoset) == now.end())
            service.SetGeosetSoftWeights(actor, geoset, {});
    sent_ = std::move(now);
    sentSerial_ = serial_;
    sentMaps_ = maps;
}

void SoftSelectionPreview::Unpublish(renderer::RenderService& service, u32 actor) {
    for (const i32 geoset : sent_)
        service.SetGeosetSoftWeights(actor, geoset, {});
    sent_.clear();
    sentSerial_ = sentMaps_ = ~0u;
}

} // namespace whiteout::flakes::ui
