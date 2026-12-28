#pragma once

#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>
#include <whiteout/models/mdx/types.h>
#include "file_resolver.h"
#include "io/mdx_animation.h"
#include "whiteout/flakes/model_source.h"
#include "whiteout/flakes/types.h"

namespace whiteout::models::wem {
struct MdxExportMap;
}

namespace whiteout::flakes::io {

class IContentProvider;

class MdxModelAdapter : public ::whiteout::flakes::renderer::model::IModelSource {
public:
    explicit MdxModelAdapter(whiteout::mdx::Model model, std::filesystem::path basePath = {},
                             IContentProvider* contentProvider = nullptr);

    std::vector<::whiteout::flakes::renderer::model::MeshData> GetMeshes() override;
    /// @brief Geosets a host rewrites every frame (`MeshData::deformable`):
    ///        the editor's cloth, which hands the renderer the faces it moves.
    void SetDeformableGeosets(std::vector<i32> geosets) {
        deformable_ = std::move(geosets);
    }
    /// @brief The numbering of the conversion this model came out of, for a
    ///        host that edits the document it draws; null for any other model.
    void SetDrawnMap(std::shared_ptr<const ::whiteout::models::wem::MdxExportMap> map) {
        drawnMap_ = std::move(map);
    }
    const std::shared_ptr<const ::whiteout::models::wem::MdxExportMap>& DrawnMap() const {
        return drawnMap_;
    }
    /// @brief Reads a texture only normal or packed slots bind as linear,
    ///        whatever its file is called: an interchange file's maps follow no
    ///        naming of Warcraft III's.
    void ReadMapsBySlot();
    /// @brief Where the model was read from: which destructable's textures its
    ///        replaceable ones are. Without it they go by the model's own name.
    void SetModelPath(std::string path) {
        modelPath_ = std::move(path);
    }
    const std::string& ModelPath() const {
        return modelPath_;
    }
    std::vector<::whiteout::flakes::renderer::model::TextureData> GetTextures() override;
    std::vector<::whiteout::flakes::renderer::model::MaterialData> GetMaterials() override;
    ::whiteout::flakes::renderer::model::SkeletonData GetSkeleton() override;
    std::vector<::whiteout::flakes::renderer::model::SkinWeightData> GetSkinWeights() override;
    std::vector<::whiteout::flakes::renderer::ParticleEmitterConfig> GetParticleConfigs() override;
    std::vector<::whiteout::flakes::renderer::effects::RibbonEmitterConfig> GetRibbonConfigs()
        override;

    std::vector<::whiteout::flakes::renderer::model::CollisionShapeData> GetCollisionShapes()
        override;
    std::vector<::whiteout::flakes::renderer::model::AttachmentConfig> GetAttachmentConfigs()
        override;
    std::vector<::whiteout::flakes::renderer::model::PE1EmitterConfig> GetPE1Configs() override;
    std::vector<::whiteout::flakes::renderer::model::CornEmitterInit> GetCornEmitterInits()
        override;
    std::vector<::whiteout::flakes::renderer::model::EventObjectConfig> GetEventObjects() override;
    std::vector<u32> GetGlobalSequences() override;

    ::whiteout::flakes::renderer::model::FrameState Evaluate(
        const ::whiteout::flakes::PoseRequest& req) const override;

    std::vector<::whiteout::flakes::renderer::model::SequenceInfo> GetSequences() const override;

    /// @brief Warcraft III blends a switch over the model's `BlendTime`, from
    ///        the pose it froze (`SetSequence`, `TransformObjectView`). A unit's
    ///        own blend time (`uble`) replaces it in the game; nothing here
    ///        reads unit data.
    ::whiteout::flakes::TransitionPolicy DefaultTransition() const override;

    std::vector<::whiteout::flakes::renderer::model::CameraPreset> GetCameraPresets() override;

    /// Camera @p index's own values taken from @p values, in the file's space,
    /// its keys kept: an editor's move of it, which the next `GetCameraPresets`
    /// reads with no respawn. False when the model has no such camera.
    bool PlaceCamera(usize index, const whiteout::mdx::Camera& values);

    // The union of every non-excluded sequence's extent — the box the model
    // occupies as it *animates*, not its bind pose. Death / dissipate / birth
    // are skipped because they fling, collapse or scale the model and would
    // bloat the frame. Falls back to geoset extents, then the model extent.
    //
    // This is exactly the rule tools/common/thumbnail_framing.cpp applied by
    // reaching into SourceModel(); moving it here is what lets the framing code
    // stop being MDX-typed without changing a single WC3 camera.
    ::whiteout::flakes::ModelBounds GetBounds() override;

    // That sequence's own extent, falling back to the geosets' and then the
    // model's. The union above is centred about 30 units in front of Arthas's
    // face, where his Attack 2 swing reaches.
    ::whiteout::flakes::ModelBounds GetFramingBounds(i32 sequence) override;

    // The parsed source model, kept intact for animation Evaluate(). Exposed
    // so hosts can re-serialise it (Save As) without re-reading the file.
    const whiteout::mdx::Model& SourceModel() const {
        return model_;
    }

    /// The node numbering `Evaluate` answers in: what a host's override names
    /// a node by (`ObjectIdToNodeIndex`).
    const MdxHierarchy& Hierarchy() const {
        return hierarchy_;
    }

private:
    whiteout::mdx::Model model_;
    std::filesystem::path basePath_;
    FileResolver resolver_;
    IContentProvider* contentProvider_ = nullptr;
    MdxHierarchy hierarchy_;

    std::vector<i32> boneGateGeoset_;
    std::vector<i32> deformable_;
    std::shared_ptr<const ::whiteout::models::wem::MdxExportMap> drawnMap_;
    std::vector<bool> linear_; ///< By texture; empty leaves it to the file names.
    std::string modelPath_;

    /// The maps the materials take each file-backed replaceable texture as. An
    /// HD layer's three entries say only a number each, and the slot which file
    /// of it: an entry two kinds of slot share is drawn from two textures, the
    /// second one numbered past the model's own.
    struct ReplaceableEntry {
        u32 textureId;
        ReplaceableMap map;
        i32 drawnId;
    };
    std::vector<ReplaceableEntry> replaceableEntries_;
    void CollectReplaceableEntries();
    i32 DrawnTexture(i32 textureId, ReplaceableMap map) const;

    i32 MapPE2FilterMode(whiteout::u32 mdxMode) const;
    i32 MapShadingFlags(whiteout::mdx::Layer::ShadingFlag sf) const;
};

/// The roll the view turns by for the camera named @p name, looking from @p pos
/// to @p target in the adapter's space, when its roll track reads @p roll: a
/// `CAM_` camera's as it is, a plain one's restated about its line of sight, as
/// `GetCameraPresets` poses them.
f32 CameraViewRoll(std::string_view name, const Vector3f& pos, const Vector3f& target, f32 roll);

} // namespace whiteout::flakes::io
