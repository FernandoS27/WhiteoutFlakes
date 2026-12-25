#include "edit/held_memory.h"

#include <whiteout/models/wem/geometry/mesh.h>
#include <whiteout/models/wem/reflect.h>
#include <whiteout/utils/shared_array.h>

#include <memory>
#include <optional>
#include <string>
#include <type_traits>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

namespace whiteout::flakes::edit {

namespace {

/// Walks a value and adds up what it holds outside itself. A WEM record is
/// walked by its own `reflect()`, whose visitor this is; the edits' records by
/// the lists at the end.
class Weigher {
public:
    static constexpr bool kReading = false;

    explicit Weigher(HeldMemory& out) : out_(out), sink_(&out.own) {}

    template <class... T>
    void operator()(const T&... values) {
        (Add(values), ...);
    }

    // ---- reflect() ----
    template <class T>
    void field(const char*, T& value) {
        Add(value);
    }
    template <class T>
    void optional(const char*, std::optional<T>& value) {
        Add(value);
    }
    template <class T>
    void inlineList(const char*, std::vector<T>& value) {
        Add(value);
    }
    template <class C>
    void count(const char*, const C&) {}
    template <class T>
    void chunk(const char*, T& value) {
        Add(value);
    }
    template <class Alt, class Variant>
    void chunkAlternative(const char*, Variant& value, u32&) {
        if (const Alt* held = std::get_if<Alt>(&value))
            Add(*held);
    }
    Weigher& since(u32) {
        return *this;
    }
    template <class T, class F>
    void fieldOr(const char*, T& value, F&&) {
        Add(value);
    }

private:
    template <class T>
    void Add(const T& value) {
        if constexpr (!std::is_trivially_copyable_v<T>) {
            if constexpr (wem::kHasReflect<T>)
                const_cast<T&>(value).reflect(*this); // Only read here.
            else
                Parts(value);
        }
    }
    void Add(const std::string& value) {
        if (value.capacity() > std::string().capacity())
            *sink_ += value.capacity() + 1;
    }
    template <class T>
    void Add(const std::vector<T>& values) {
        *sink_ += values.capacity() * sizeof(T);
        if constexpr (!std::is_trivially_copyable_v<T>)
            for (const T& value : values)
                Add(value);
    }
    template <class T>
    void Add(const std::optional<T>& value) {
        if (value)
            Add(*value);
    }
    template <class A, class B>
    void Add(const std::pair<A, B>& value) {
        Add(value.first);
        Add(value.second);
    }
    template <class... T>
    void Add(const std::variant<T...>& value) {
        std::visit([&](const auto& held) { Add(held); }, value);
    }
    template <class T>
    void Add(const ::whiteout::utils::SharedArray<T>& values) {
        static_assert(std::is_trivially_copyable_v<T>);
        if (!values.empty() && seen_.insert(values.identity()).second)
            out_.shared.push_back({values.identity(), values.bytes()});
    }
    template <class T>
    void Add(const std::shared_ptr<T>& value) {
        if (!value || !seen_.insert(value.get()).second)
            return;
        u64 bytes = sizeof(T);
        u64* const outer = std::exchange(sink_, &bytes);
        Add(*value);
        sink_ = outer;
        out_.shared.push_back({value.get(), bytes});
    }
    void Add(const wem::Mesh& mesh) {
        const_cast<wem::Mesh&>(mesh).reflect(*this); // Only read here.
        mesh.topology().forEachArray([&](const auto& array) { Add(array); });
    }

    // ---- What reflect() does not know ----
    void Parts(const IndexSelection& s) {
        Add(s.Held());
    }
    void Parts(const ElementSelection& s) {
        (*this)(s.vertices, s.edges, s.borders, s.polygons);
    }
    void Parts(const ElementSelections& s) {
        (*this)(s.meshes);
    }
    void Parts(const UvSelection& s) {
        (*this)(s.corners, s.edges, s.faces);
    }
    void Parts(const UvSelections& s) {
        (*this)(s.meshes);
    }
    void Parts(const SkinSelection& s) {
        (*this)(s.meshes);
    }
    void Parts(const PhysicsSelection& s) {
        (*this)(s.items, s.spans);
    }
    void Parts(const TestPoseState& s) {
        (*this)(s.hand);
    }
    void Parts(const ViewHiding& s) {
        (*this)(s.nodes, s.frozenNodes, s.seeThroughNodes, s.physics, s.geosets, s.frozenGeosets, s.seeThroughGeosets);
    }
    void Parts(const SelectionState& s) {
        (*this)(s.nodes, s.meshes, s.elements, s.uv, s.skin, s.keys, s.physics, s.pose, s.hiding);
    }
    void Parts(const SelectionStep& s) {
        (*this)(s.before, s.after);
    }
    void Parts(const EditStep& s) {
        (*this)(s.kind);
    }

    void Parts(const NodeRestState& s) {
        (*this)(s.poses, s.poseMatrices);
    }
    void Parts(const NodeRestEdit::FollowedTrack& s) {
        (*this)(s.before, s.after);
    }
    void Parts(const NodeRestEdit& e) {
        (*this)(e.before, e.after, e.followed);
    }
    void Parts(const NodeProps& s) {
        (*this)(s.name, s.payload, s.billboards, s.shadowBox);
    }
    void Parts(const NodePropsEdit& e) {
        (*this)(e.before, e.after, e.rest);
    }
    void Parts(const NodeAddEdit& e) {
        (*this)(e.value);
    }
    void Parts(const CopiedTrack& s) {
        (*this)(s.track);
    }
    void Parts(const CopiedEvent& s) {
        (*this)(s.event);
    }
    void Parts(const NodeCopyEdit& e) {
        (*this)(e.nodes, e.channels, e.tracks, e.events);
    }
    void Parts(const NodeGraphState& s) {
        (*this)(s.nodes, s.skins, s.sections, s.channelNodes, s.channelSubs, s.eventNodes, s.blastNodes, s.stages,
                s.physics, s.poses);
    }
    void Parts(const NodeRemoveEdit& e) {
        (*this)(e.removed, e.remap, e.before, e.after);
    }
    void Parts(const NodeLinkEdit& e) {
        (*this)(e.nodes, e.remap, e.before, e.after);
    }

    void Parts(const MaterialAddEdit::SetMaterial& s) {
        (*this)(s.material);
    }
    void Parts(const MaterialAddEdit::Track& s) {
        (*this)(s.track);
    }
    void Parts(const MaterialAddEdit& e) {
        (*this)(e.name, e.materials, e.textures, e.channels, e.tracks);
    }
    void Parts(const MaterialBindEdit& e) {
        (*this)(e.material, e.textures);
    }
    void Parts(const MaterialRenameEdit& e) {
        (*this)(e.before, e.after);
    }
    void Parts(const MaterialValueEdit& e) {
        (*this)(e.before, e.after, e.targetsBefore, e.targetsAfter, e.textures, e.channels, e.tracks);
    }
    void Parts(const MaterialAxisState& s) {
        (*this)(s.slots, s.sets, s.sectionSlots, s.linkNodes, s.linkPayloads, s.channelTargets, s.soft);
    }
    void Parts(const MaterialRemoveEdit& e) {
        (*this)(e.removed, e.remap, e.before, e.after);
    }
    void Parts(const SectionMaterialEdit& e) {
        (*this)(e.changes);
    }
    void Parts(const TextureAddEdit& e) {
        (*this)(e.value);
    }
    void Parts(const TextureValueEdit::Rederived& s) {
        (*this)(s.before, s.after);
    }
    void Parts(const TextureValueEdit& e) {
        (*this)(e.before, e.after, e.materials);
    }
    void Parts(const TextureAxisState::Payload& s) {
        (*this)(s.payload);
    }
    void Parts(const TextureAxisState::InitValue& s) {
        (*this)(s.value);
    }
    void Parts(const SubTrackValues& s) {
        (*this)(s.values);
    }
    void Parts(const TextureAxisState& s) {
        (*this)(s.textures, s.materials, s.payloads, s.initValues, s.tracks);
    }
    void Parts(const TextureRemoveEdit& e) {
        (*this)(e.removed, e.remap, e.before, e.after);
    }

    void Parts(const ContainerChange& s) {
        (*this)(s.orderBefore, s.orderAfter, s.before, s.after);
    }
    void Parts(const ClipChange& s) {
        (*this)(s.containers, s.fieldsBefore, s.fieldsAfter);
    }
    void Parts(const AnimEdit& e) {
        (*this)(e.clips, e.appended, e.moved);
    }
    void Parts(const ClipAddEdit& e) {
        (*this)(e.clip);
    }
    void Parts(const ClipRemoveEdit& e) {
        (*this)(e.clip, e.setsBefore, e.setsAfter, e.posesBefore, e.posesAfter);
    }
    void Parts(const ClipOrderEdit& e) {
        (*this)(e.remap);
    }
    void Parts(const AnimTransferEdit& e) {
        (*this)(e.clipsBefore, e.clipsAfter, e.channelsBefore, e.channelsAfter, e.setsBefore, e.setsAfter,
                e.posesBefore, e.posesAfter);
    }
    void Parts(const TrackSetState& s) {
        (*this)(s.sets, s.uses, s.defaults);
    }
    void Parts(const TrackSetEdit& e) {
        (*this)(e.before, e.after, e.appended);
    }
    void Parts(const StageState& s) {
        (*this)(s.stages, s.channels, s.clips, s.nodes);
    }
    void Parts(const StageEdit& e) {
        (*this)(e.before, e.after);
    }
    void Parts(const ChannelInit& s) {
        (*this)(s.before, s.after);
    }
    void Parts(const EffectValueEdit& e) {
        (*this)(e.props, e.keys, e.inits);
    }
    void Parts(const PoseLibraryEdit& e) {
        (*this)(e.before, e.after);
    }

    void Parts(const ModelExtents& s) {
        (*this)(s.meshes, s.sections, s.clips);
    }
    void Parts(const ExtentEdit& e) {
        (*this)(e.before, e.after);
    }
    void Parts(const MeshProps& s) {
        (*this)(s.name, s.meshName);
    }
    void Parts(const MeshPropsEdit::Change& s) {
        (*this)(s.before, s.after, s.sectionsBefore, s.sectionsAfter);
    }
    void Parts(const MeshPropsEdit& e) {
        (*this)(e.changes);
    }
    void Parts(const MeshAxisState::Shape& s) {
        (*this)(s.sections);
    }
    void Parts(const MeshAxisState& s) {
        (*this)(s.sections, s.gates, s.shapes, s.physics, s.physicsChannels, s.stageCloths, s.rawGeosets);
    }
    void Parts(const MeshMergeEdit& e) {
        (*this)(e.meshes, e.before, e.after, e.meshRemap, e.axisBefore, e.axisAfter);
    }
    void Parts(const MeshRemoveEdit::Channel& s) {
        (*this)(s.channel);
    }
    void Parts(const MeshRemoveEdit::Track& s) {
        (*this)(s.track);
    }
    void Parts(const MeshRemoveEdit& e) {
        (*this)(e.meshes, e.before, e.meshRemap, e.channels, e.tracks, e.axisBefore, e.axisAfter, e.hiddenBefore,
                e.frozenBefore, e.seeThroughBefore);
    }
    void Parts(const LodExportEdit& e) {
        (*this)(e.before, e.after);
    }
    void Parts(const MeshGeometryEdit::Change& s) {
        (*this)(s.before, s.after, s.prepared);
    }
    void Parts(const MeshGeometryEdit::AddedChannel::Track& s) {
        (*this)(s.track);
    }
    void Parts(const MeshGeometryEdit::AddedChannel& s) {
        (*this)(s.channel, s.tracks);
    }
    void Parts(const SymmetryChange& s) {
        (*this)(s.before, s.after);
    }
    void Parts(const MeshGeometryEdit& e) {
        (*this)(e.changes, e.selectionBefore, e.selectionAfter, e.softBefore, e.softAfter, e.addedChannels, e.symmetry);
    }
    void Parts(const UvSetEdit::MeshChange& s) {
        (*this)(s.before, s.after);
    }
    void Parts(const UvSetEdit::MaterialChange& s) {
        (*this)(s.before, s.after);
    }
    void Parts(const UvSetEdit& e) {
        (*this)(e.meshes, e.materials, e.textures);
    }
    void Parts(const UvEdit& e) {
        (*this)(e.changes, e.selectionBefore, e.selectionAfter);
    }

    void Parts(const SkinVertexChange& s) {
        (*this)(s.before, s.after);
    }
    void Parts(const SkinMeshChange& s) {
        (*this)(s.vertices, s.beforeWhole, s.afterWhole);
    }
    void Parts(const SkinEdit& e) {
        (*this)(e.meshes);
    }
    void Parts(const SkinLayerChange& s) {
        (*this)(s.layer, s.before, s.after);
    }
    void Parts(const SkinSetupEdit& e) {
        (*this)(e.nodesBefore, e.nodesAfter, e.posesBefore, e.posesAfter, e.layers);
    }
    void Parts(const NewPartEdit& e) {
        (*this)(e.node, e.skin);
    }
    void Parts(const RigEdit& e) {
        (*this)(e.before, e.after);
    }
    void Parts(const DisplayEdit& e) {
        (*this)(e.before, e.after);
    }
    void Parts(const NodeGroupState& s) {
        (*this)(s.groups, s.members);
    }
    void Parts(const NodeGroupEdit& e) {
        (*this)(e.before, e.after);
    }
    void Parts(const ReferenceEdit& e) {
        (*this)(e.before, e.after);
    }
    void Parts(const RebindEdit& e) {
        (*this)(e.before, e.after, e.clipsBefore, e.clipsAfter, e.extents);
    }

    void Parts(const ProfileAxisState::Tracks& s) {
        (*this)(s.tracks);
    }
    void Parts(const ProfileAxisState::ModelState& s) {
        (*this)(s.sets, s.masks, s.nodeMasks, s.channels);
    }
    void Parts(const ProfileAxisState& s) {
        (*this)(s.profiles, s.models, s.tracks);
    }
    void Parts(const ProfileEdit& e) {
        (*this)(e.before, e.after, e.imageBefore, e.imageAfter);
    }
    void Parts(const ProfileMaskEdit& e) {
        (*this)(e.nodes, e.sections);
    }

    void Parts(const ForceState& s) {
        (*this)(s.field);
    }
    void Parts(const MovableLayer& s) {
        (*this)(s.layer);
    }
    void Parts(const KeptLayer& s) {
        (*this)(s.name, s.layer);
    }
    void Parts(const PhysicsState& s) {
        (*this)(s.physics, s.channels, s.stages, s.forces, s.pins, s.layers, s.meshes, s.clips);
    }
    void Parts(const PhysicsEdit& e) {
        (*this)(e.before, e.after);
    }
    void Parts(const SceneImageEdit& e) {
        (*this)(e.before, e.after);
    }
    void Parts(const ScenePlaceEdit& e) {
        (*this)(e.nodesBefore, e.nodesAfter, e.meshes, e.channelsBefore, e.channelsAfter, e.clipsBefore, e.clipsAfter,
                e.appended, e.stagesBefore, e.stagesAfter, e.physicsBefore, e.physicsAfter);
    }
    void Parts(const PortraitCameraEdit& e) {
        (*this)(e.before, e.after);
    }

    HeldMemory& out_;
    /// What the bytes of the value walked now count towards: the entry's own,
    /// or the shared piece it is in.
    u64* sink_;
    std::unordered_set<const void*> seen_;
};

} // namespace

HeldMemory MemoryOf(const JournalEntry& entry) {
    HeldMemory out;
    out.own = sizeof(JournalEntry);
    Weigher weigher(out);
    weigher(entry);
    return out;
}

} // namespace whiteout::flakes::edit
