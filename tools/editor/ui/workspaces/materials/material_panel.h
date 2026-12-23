#pragma once

// ============================================================================
// The Materials workspace's right-edge panel (EDIT_MODE_MATERIALS_DESIGN.md
// §3): two tabs, Materials and Textures, because the two lists answer different
// questions and one per list keeps each form under the thing it edits. Each tab
// is a preview, the list, and the form of the selected row.
//
// It takes the frame the Nodes inspector takes (`ui::InspectorWidth`), so the
// view cube keeps its corner, and it is built right after the ribbon for the
// same reason the inspector is: its claim on the mouse has to be settled before
// anything below it hit-tests.
//
// Nothing here decides what an edit writes. Every command is one call into
// edit/material_edits.h and one `EditSession::Commit`.
// ============================================================================

#include "edit/list_picks.h"
#include "edit/texture_set_view.h"
#include "edit/uv_transfer.h"
#include "edit/anim_channels.h"
#include "edit/material_edits.h"
#include "edit/material_spread.h"
#include "ui/row_names.h"
#include "ui/track_controls.h"
#include "whiteout/flakes/types.h"

#include <memory>
#include <span>
#include <string>
#include <vector>

namespace whiteout::flakes::edit {
class EditSession;
struct LayerPasteOutcome;
}
namespace whiteout::flakes::tools {
class TextureThumbnailCache;
enum class TextureChannel : std::uint8_t;
}
namespace whiteout::flakes::renderer::model {
struct Actor;
}

namespace whiteout::flakes {

class CurveEditor;
class MaterialPreviewPool;
struct UiContext;
namespace shots {
struct MaterialsShots;
}

class ElementOverlay;

class MaterialPanel {
public:
    enum class Tab : u8 { Materials, Textures };

    MaterialPanel(UiContext& ctx, CurveEditor& curveEditor, ElementOverlay& elements);
    ~MaterialPanel();

    /// Opens @p tab on the next frame: a go-to button's jump. UV's link to
    /// Re-bake asks through `UiContext::texturesTabRequested`.
    void ShowTab(Tab tab) {
        showTab_ = static_cast<i32>(tab);
    }

    /// One frame. Draws nothing outside the Materials workspace.
    void Build();

    /// After the UI frame, before the main pass composites the draw data that
    /// samples them: decode the texture images the frame asked for. True when
    /// it changed the active scene, which the host then re-publishes.
    bool RenderOffscreen(f32 dt);
    /// Free every GPU resource the panel holds while the device is alive.
    void Shutdown();

    /// Which list is up — what the ribbon's Library group acts on, and what its
    /// captions say.
    Tab ActiveTab() const {
        return tab_;
    }

    // ---- The Library group (§2.3), on whichever list is up ----

    /// What the Library group can do right now, and why not when it cannot.
    struct LibraryState {
        bool canNew = false;
        /// The tooltip of a disabled New; null when it is enabled.
        const char* newRefusalKey = nullptr;
        /// New is a menu of the StarCraft material kinds (`edit::M3NewKinds`).
        bool kinds = false;
        /// A texture is selected for New to make a material over.
        bool texture = false;
        bool canCopy = false;
        bool canDelete = false;
        bool canRename = false;
        u32 unused = 0; ///< What Purge would remove.
    };
    LibraryState Library() const;

    /// New material over the selected texture (§4.1). The Textures tab's New is
    /// a popup of sources the ribbon draws, ending in @ref AddTextureFrom.
    void NewMaterial();
    /// New ▸ <kind> on a StarCraft model: over the selected texture, and a
    /// Composite drawing the selected material where it can.
    void NewM3Material(edit::wem::native::M3MaterialKind kind);
    /// Append @p texture unless the document has it already, in which case the
    /// existing entry is selected and the panel says so (§5.1).
    void AddTextureFrom(const edit::wem::TextureRef& texture);
    /// The same for a run of files picked at once, as one undo step: each path
    /// found or appended, in the order a numbered run reads.
    void AddTexturesFrom(std::vector<std::string> paths);
    /// New textures from the Storage Explorer (§5.5) or from files beside the
    /// model (§5.6). Either takes several at once: a whole sequence.
    void NewTextureFromStorage();
    void NewTextureFromDisk();
    /// Why Browse Disk is refused for the active document, or null: a model
    /// opened out of storage has no folder to be relative to.
    const char* DiskPickRefusalKey() const;
    void Copy();
    /// Delete the selected row: at once when nothing uses it, after a popup
    /// naming its users and asking for a replacement when something does.
    void RequestDelete();
    /// The Delete key: the picked layers while their list is the one last
    /// clicked, else @ref RequestDelete.
    void DeletePressed();
    /// Ctrl+C and Ctrl+V: the picked layers onto the program's clipboard, and
    /// off it into the material whose form is up (edit/layer_clipboard.h).
    void CopyLayers() {
        layerCopyRequested_ = tab_ == Tab::Materials;
    }
    void PasteLayers() {
        layerPasteRequested_ = tab_ == Tab::Materials;
    }
    /// Rename the selected material in its row (F2).
    void BeginRename();
    /// Purge, after a confirmation with the count.
    void RequestPurge();

    /// The selected material's preview in a window of its own, as large as it
    /// is dragged: the Preview group's Window and the pane's corner button.
    bool PreviewWindowOpen() const {
        return previewWindow_;
    }
    void TogglePreviewWindow() {
        previewWindow_ = !previewWindow_;
    }

private:
    /// Its shot scenarios (harness/shots/shots_materials.cpp).
    friend struct shots::MaterialsShots;

    /// The view's half: the material of the geoset under the pointer, every
    /// geoset wearing it lit, and a click selecting it. A drag stays the
    /// camera's pan.
    void HoverInView(edit::EditSession& session);
    void CastHover(edit::EditSession& session, const renderer::model::Actor& actor);
    void PickInView(edit::EditSession& session);
    /// No hover, and the lit geosets taken off the actor they are on.
    void ClearHover();
    void BuildBody(edit::EditSession& session);
    void BuildMaterialsTab(edit::EditSession& session);
    void BuildTexturesTab(edit::EditSession& session);
    /// Re-bake through UV set (EDIT_MODE_UV_REDESIGN.md §12): the UV
    /// workspace's Transfer, where the layers and images it rewrites live.
    void BuildRebake(edit::EditSession& session);
    const edit::UvTransferPlan& RebakePlan(edit::EditSession& session);
    void Rebake(edit::EditSession& session);
    void BuildMaterialList(edit::EditSession& session);
    void BuildTextureList(edit::EditSession& session);
    /// A slot the edited profile does not bind: one sentence and one button.
    void BuildUnbound(edit::EditSession& session, u32 slot);
    void BuildUsedBy(edit::EditSession& session, u32 slot);
    /// The same for a texture: the materials, texture sets and emitters that
    /// name it.
    void BuildTextureUsedBy(edit::EditSession& session, u32 texture);
    void BuildGeosetMaterials(edit::EditSession& session);
    void BuildDeletePopup(edit::EditSession& session);
    void BuildPurgePopup(edit::EditSession& session);
    /// The row being renamed, in place of its name. Commits on the way out.
    void BuildRenameField(edit::EditSession& session, u32 slot);
    /// The rows @ref Copy and @ref RequestDelete act on: the list's that is up.
    const edit::ListPicks& Picked() const {
        return tab_ == Tab::Materials ? slotPicks_ : texturePicks_;
    }

    // ---- The forms (material_forms.cpp, §7, §8) ----
    void BuildMaterialForm(edit::EditSession& session, u32 slot);
    /// A Warcraft III material's own fields, above its layers.
    void BuildMaterialHeader(edit::EditSession& session, u32 slot, u32 material,
                             const edit::wem::native::MdxMaterial& block);
    /// The name field, journalled on the way out.
    void BuildMaterialName(edit::EditSession& session, u32 slot);

    // ---- StarCraft II and Heroes (material_forms_sc2.cpp, EDIT_MODE_SC2_PROFILE_PLAN.md S4) ----
    void BuildM3MaterialForm(edit::EditSession& session, u32 slot, u32 material,
                             const edit::wem::native::M3Material& block);
    void BuildM3StandardForm(edit::EditSession& session, u32 material, const edit::wem::native::M3Material& block);
    /// Every kind's header but the Standard's and the Composite's, then its layers.
    void BuildM3KindForm(edit::EditSession& session, u32 material, const edit::wem::native::M3Material& block);
    /// A Lens flare's Dirty Lens: whether its mask slot holds a texture.
    void BuildM3DirtyLens(edit::EditSession& session, u32 material, edit::wem::native::M3Material& edited);
    /// A Lens flare's eight sprite rollups, as the Art Tools show them.
    void BuildM3FlareSprites(edit::EditSession& session, u32 material, const edit::wem::native::M3Material& block);
    /// A material's layer slots as rows, and the picked one's source (texture,
    /// noise or colour), Clear and form (material_forms_sc2_layer.cpp).
    void BuildM3LayerList(edit::EditSession& session, u32 material, const edit::wem::native::M3Material& block);
    void BuildM3LayerForm(edit::EditSession& session, u32 material, const edit::wem::native::M3Material& block);
    /// An SC2 Bitmap's own fields: its mapping's transform, flipbook, tri-planar pair and video.
    void BuildM3LayerMapForm(edit::EditSession& session, u32 material, const edit::wem::native::M3Material& block);
    /// The map form's UV transform, which a tri-planar mapping does not read.
    void BuildM3LayerUvForm(edit::EditSession& session, u32 material, const edit::wem::native::M3Material& block);
    /// The layer form's Fresnel rollup, as the Art Tools' SC2 Bitmap shows it.
    void BuildM3FresnelForm(edit::EditSession& session, u32 material, const edit::wem::native::M3Material& block);
    void BuildM3CompositeForm(edit::EditSession& session, u32 slot, u32 material,
                              const edit::wem::native::M3Material& block);
    void BuildMaddView(edit::EditSession& session, u32 material, const edit::wem::native::M3Material& block);
    using M3Verb = edit::MaterialSpread::Verb<edit::wem::native::M3Material>;
    void ContinuousWrite(edit::EditSession& session, u32 material, bool changed,
                         const edit::wem::native::M3Material& block, const M3Verb& verb = {});
    void DiscreteWrite(edit::EditSession& session, u32 material, const edit::wem::native::M3Material& block,
                       const M3Verb& verb = {});
    void BuildLayerStack(edit::EditSession& session, u32 slot, u32 material,
                         const edit::wem::native::MdxMaterial& block);
    void BuildLayerForm(edit::EditSession& session, u32 slot, u32 material,
                        edit::wem::native::MdxMaterial block);
    /// The form's maps: one colour map for a classic layer, six fixed rows for
    /// a Reforged one. @p flipbook is whether an animation keys the colour map.
    /// True when it wrote the document, whose block the caller then holds stale.
    bool BuildLayerMaps(edit::EditSession& session, u32 slot, u32 material, edit::wem::native::MdxMaterial& block,
                        bool flipbook);
    void BuildAnimation(edit::EditSession& session, u32 slot);
    /// The texture set of the form's layer and map (§7.6): which kind it is,
    /// and that kind's editor. True when it wrote the document, whose block the
    /// caller then holds stale.
    bool BuildTextureSet(edit::EditSession& session, u32 slot, u32 material,
                         const edit::wem::native::MdxMaterial& block);
    bool BuildLoopSet(edit::EditSession& session, u32 slot, const edit::TextureSetView& view);
    bool BuildNumberedFrames(edit::EditSession& session, u32 slot, const edit::TextureSetView& view);
    bool BuildKeyedSet(edit::EditSession& session, u32 slot, u32 material,
                       const edit::wem::native::MdxMaterial& block, const edit::TextureSetView& view);
    /// The set of the form's layer and map made @p to, asking first when that
    /// drops keys.
    bool ChangeSetKind(edit::EditSession& session, u32 slot, const edit::TextureSetView& view,
                       edit::TextureSetKind shown, edit::TextureSetKind to);
    bool BuildSetConfirm(edit::EditSession& session);
    /// The kind map @p map of @p layer shows as: its set's, or Keyed for one
    /// staged as a keyed set before its first key.
    edit::TextureSetKind SetKindShown(const edit::EditSession& session, u32 slot, u32 layer, u32 map) const;
    /// @p frames as the loop of map @p map of the form's layer.
    bool CommitLoop(edit::EditSession& session, u32 slot, u32 map, std::span<const edit::LoopFrame> frames);
    /// The curve button of the form's layer and map's texture track, as
    /// `TrackButton` draws one.
    void TextureTrackButton(edit::EditSession& session, u32 slot, const edit::TextureSetView& view);

    // ---- Animatable fields (material_forms_sets.cpp) ----
    /// The button beside an animatable field: its track in a Curve Editor
    /// window over Materials, the button framed red where an animation keys
    /// it. For a track the material lists no row for (a `.m3` ref no channel
    /// carries), "keyed" where @p fileKeyed says the file keys it, with no
    /// button. @p subs widens it to the rows of `sub` up to `sub + subs`,
    /// which one window shows together.
    void TrackButton(edit::EditSession& session, u32 slot, edit::wem::TrackTarget::Kind kind, u32 sub,
                     edit::wem::Channel channel, bool fileKeyed = false, u32 subs = 1);
    /// The same for a track of @p ordinal's feature of @p kind. A texture
    /// animation or fresnel the layer has not got yet is added by the click.
    void FeatureTrackButton(edit::EditSession& session, u32 slot, u32 ordinal, edit::wem::FeatureKind kind,
                            edit::wem::Channel channel, bool fileKeyed = false);
    /// The two above for a material track: @p sub is a layer's ordinal, a
    /// composite's section, or `kWholeMaterial` for the material's own; and for
    /// layer @p ordinal's fresnel.
    void MaterialCurves(edit::EditSession& session, u32 slot, u32 sub, edit::wem::Channel channel,
                        bool fileKeyed = false, u32 subs = 1);
    void FresnelCurves(edit::EditSession& session, u32 slot, u32 ordinal, edit::wem::Channel channel, bool fileKeyed);
    /// @p rows in one Curve Editor window, the workspace kept.
    void ShowTracks(std::span<const edit::TrackRow> rows);
    /// A curve button, framed red when @p keyed, as an animated value is in
    /// 3ds Max; its tip says what keyed means there.
    static bool CurveButton(const char* id, bool keyed);
    /// The material at @p slot's rows and whether each is keyed, read again
    /// when the document or the slot moves rather than once a field.
    struct FormTracks {
        const edit::EditSession* session = nullptr;
        u32 slot = edit::wem::kInvalidIndex;
        u32 revision = ~0u;
        edit::wem::ProfileId profile{};
        std::vector<edit::TrackRow> rows;
        std::vector<bool> keyed;
    };
    const FormTracks& FormTracksOf(edit::EditSession& session, u32 slot);
    /// A texture combo for one row of a set, @p width wide: the document's
    /// textures by label. True when another was picked.
    /// One of @p taken, which the set holds already, is listed and not offered.
    /// @p shared is how much of their names' start the set's rows have in
    /// common, which a narrow row leaves out.
    bool SetTextureCombo(const char* id, const edit::wem::Document& document, u32& texture, f32 width,
                         std::span<const u32> taken = {}, usize shared = 0);
    /// A whole-number field journalled once, on the way out: the value typed is
    /// held from the keystroke that parsed it to the frame the field is left,
    /// and until then the field shows the document's.
    bool CommittedInt(const char* id, int& value, int lowest, int highest, f32 width);
    void BuildTextureForm(edit::EditSession& session, u32 texture);
    /// The selected texture's picture, over checkers, fitted to the pane (§8.2).
    void BuildTexturePane(edit::EditSession& session, u32 texture);
    /// The large preview of the selected material (§9), or a line saying the
    /// window has it.
    void BuildPreviewPane(edit::EditSession& session, u32 slot);
    /// The window, built before the panel so the pane knows to give way.
    void BuildPreviewWindow(edit::EditSession& session);
    /// The preview of @p slot in a box at the cursor: its image, the profile it
    /// shows, and the orbit camera under the mouse. @p fill draws the whole
    /// box, where the pane draws a square in its middle. False when it drew
    /// nothing.
    bool BuildPreviewView(edit::EditSession& session, u32 slot, f32 width, f32 height, bool fill);
    /// Draw @p slot's still at (@p x, @p y), @p size across.
    void DrawMaterialThumbnail(edit::EditSession& session, u32 slot, f32 x, f32 y, f32 size);
    /// A texture combo: every document texture by its label. @p narrower is
    /// what leads it on its row, taken off its width so its label still lines
    /// up with the form's others.
    /// A colour of @p parts numbers, marked while @p mixed: the picked
    /// materials do not share it.
    bool FieldColour(const char* label, f32* colour, i32 parts, bool mixed);
    /// `InputInt`, without its steppers over several: a mark has nothing to
    /// step from.
    bool FieldInt(const char* label, i32& value, bool mixed);
    /// @p mixed: the picked materials do not share it, and any is a pick.
    bool TexturePicker(const char* id, const edit::wem::Document& document, u32& texture, bool mixed = false);
    /// A row's thumbnail of document texture @p texture, its top left at
    /// (@p x, @p y).
    void DrawTextureThumbnail(const edit::wem::Document& document, u32 texture, f32 x, f32 y,
                              f32 size = 32.0f);

    /// The Material section, its name with how many materials the form edits.
    bool MaterialSection();
    /// @p edits, the shown material's first, as the one entry they were set as.
    void CommitTogether(edit::EditSession& session, std::vector<edit::MaterialValueEdit> edits);
    /// A field about to be held: its material and the others the form edits as
    /// they are; and let go, one entry for them all.
    void BeginGesture(const edit::EditSession& session, u32 material);
    void EndGesture(edit::EditSession& session);
    /// A material write from a continuous widget: capture on activation, write
    /// live every frame the value moves, journal once on release (§6.2). The
    /// other picked materials take the change too (`edit::MaterialSpread`).
    void ContinuousWrite(edit::EditSession& session, u32 material, bool changed,
                         const edit::wem::native::MdxMaterial& block);
    /// A discrete one — a checkbox, a combo, a stack operation — journalled
    /// now. A stack operation is the one material's.
    void DiscreteWrite(edit::EditSession& session, u32 material,
                       const edit::wem::native::MdxMaterial& block,
                       const std::vector<u32>& remap = {});
    void CommitTexture(edit::EditSession& session, u32 texture, const edit::wem::TextureRef& value);
    /// The texture caches, on the active document's provider.
    void EnsureCaches();
    /// A pick delivered by the explorer or the file dialog, applied inside the
    /// panel's frame where the session is current.
    void ApplyPick(edit::EditSession& session);
    void CancelPick();

    /// The per-row user counts, recomputed only when the document moved.
    void RefreshCounts(const edit::EditSession& session);

    edit::EditSession* Session() const;

    UiContext& ctx_;
    /// Where a layer's texture animation is keyed: the tool window, in Animations.
    CurveEditor& curveEditor_;
    /// The element views Re-bake plans and runs over.
    ElementOverlay& elements_;
    Tab tab_ = Tab::Materials;
    /// `--ui-shot`'s: the tab pinned, since which tab is up is ImGui state the
    /// harness has no other way to reach; -1 leaves it free.
    i32 shotTab_ = -1;
    i32 showTab_ = -1;
    // ---- The view's hover ----
    /// The left button went down on the view, not on a window.
    bool viewPress_ = false;
    /// The material under the pointer, which a click selects.
    u32 hoverSlot_ = edit::wem::kInvalidIndex;
    /// The geosets wearing it, as the actor numbers them.
    std::vector<i32> litParts_;
    u32 markedActor_ = 0;
    u64 castKey_ = 0;
    f64 castSeconds_ = -1.0;
    /// Each mesh where the playing model has it, for the time `posedKey_` says.
    std::vector<std::vector<Vector3f>> posed_;
    u64 posedKey_ = 0;

    // ---- Re-bake ----
    u32 rebakeFrom_ = 0;
    u32 rebakeTo_ = 1;
    u32 rebakeResolution_ = 0;
    edit::UvTransferPlan rebakePlan_;
    u32 rebakeGeneration_ = ~0u;
    u64 rebakeSession_ = 0;
    u32 rebakeKey_ = ~0u;
    std::string rebakeReport_;
    /// `--ui-shot`'s: the layer form scrolled to its top (it is taller than the
    /// harness's window), the layer and map it opens on, and a run of files
    /// for New, added once the Textures tab is up as a pick's arrive there.
    bool shotScrollToLayer_ = false;
    u32 shotLayer_ = edit::wem::kInvalidIndex;
    u32 shotMap_ = edit::wem::kInvalidIndex;
    std::vector<std::string> shotAdd_;

    // ---- Requests made from outside the panel's window (the ribbon, a key),
    // honoured inside it, where the popups live ----
    bool deleteRequested_ = false;
    bool purgeRequested_ = false;
    bool renameRequested_ = false;

    /// The layer list was the last list clicked, so Delete is about its rows.
    bool layersActive_ = false;
    bool layerDeleteRequested_ = false;
    bool layerCopyRequested_ = false;
    bool layerPasteRequested_ = false;
    /// Why a paste of layers wrote nothing, as the panel's notice.
    void SayPasteRefused(const edit::LayerPasteOutcome& outcome);
    /// The layer list's Copy and Paste buttons; true for one pressed. The rows'
    /// menu has the two as well.
    void LayerClipButtons(bool canCopy);
    void LayerClipMenu();
    /// The forms ran, or had nothing to do it on: what was asked of the layers
    /// is over.
    void ForgetLayerRequests() {
        layerDeleteRequested_ = layerCopyRequested_ = layerPasteRequested_ = false;
    }

    // ---- The rows picked in each list, and the material's name being typed ----
    edit::ListPicks slotPicks_;
    edit::ListPicks texturePicks_;
    edit::ListPicks layerPicks_;
    ui::RowNames names_;

    // ---- Delete ----
    Tab deleteTab_ = Tab::Materials;
    std::vector<u32> deleteTargets_;
    u32 deleteReplacement_ = edit::wem::kInvalidIndex;
    std::string deleteRefusal_;

    /// A one-line note under the list: a duplicate found, a refusal explained.
    std::string notice_;

    // ---- The material form's scratch ----
    u32 formSlot_ = edit::wem::kInvalidIndex;
    u32 formLayer_ = 0;
    /// Which of the layer's maps the texture set below the rows is of (§7.6):
    /// 0 the colour map, the rest an HD layer's slots by position.
    u32 formMap_ = 0;
    std::string nameBuffer_;
    bool gestureActive_ = false;
    std::vector<edit::MaterialCapture> gestureCaptures_;
    /// The picked materials the form is drawn for, one or several.
    edit::MaterialSpread spread_;
    /// The layer slot the StarCraft layer form shows (`edit::M3LayerAt`).
    u32 m3Slot_ = 0;
    /// Clamp position as last ticked, for the layer (material << 8 | slot) it
    /// was ticked on: the one fresnel pair the file holds alike either way.
    bool fresnelClamp_ = false;
    u32 fresnelClampAt_ = ~0u;
    /// A MADD's restore, kept for the material and revision it was made at:
    /// the restore reads a shader graph, so not once a frame.
    edit::MaddRestore maddRestore_;
    u32 maddMaterial_ = edit::wem::kInvalidIndex;
    u32 maddRevision_ = ~0u;
    FormTracks formTracks_;

    // ---- The texture's Used by, found again when the document or the row moves ----
    edit::TextureUsers textureUsersOf_;
    const void* usersDocument_ = nullptr;
    u32 usersRevision_ = ~0u;
    u32 usersTexture_ = edit::wem::kInvalidIndex;

    // ---- The texture form's scratch ----
    u32 formTexture_ = edit::wem::kInvalidIndex;
    std::string pathBuffer_;
    /// Relink (F2, or the ribbon's button on this tab) puts the caret here.
    bool focusPath_ = false;
    std::uint8_t channel_ = 0; ///< `tools::TextureChannel`, as a byte.

    // ---- The texture set's scratch (§7.6) ----
    unsigned intField_ = 0; ///< The `ImGuiID` of the number being typed.
    int intValue_ = 0;
    /// Add numbered frames: the first file's path, how many, and each one's time.
    std::string numberedFirst_;
    int numberedCount_ = 8;
    int numberedMs_ = 100;
    u32 numberedSlot_ = edit::wem::kInvalidIndex;
    u32 numberedLayer_ = edit::wem::kInvalidIndex;
    u32 numberedMap_ = 0;
    /// Leaving a keyed set drops its keys in every animation: asked first.
    struct SetConfirm {
        u32 slot = edit::wem::kInvalidIndex;
        u32 layer = 0;
        u32 map = 0;
        edit::TextureSetKind to = edit::TextureSetKind::Single;
        u32 keys = 0;
        u32 clips = 0;
    };
    SetConfirm setConfirm_;
    track_ui::NoneConfirm setNoneConfirm_;

    // ---- Picking a file (§5.5, §5.6) ----
    enum class PickPurpose : u8 { None, NewTexture, Relink, LoopFirst };
    PickPurpose pickPurpose_ = PickPurpose::None;
    u32 pickTexture_ = edit::wem::kInvalidIndex;
    /// A loop's Browse: the material slot, layer and map its frames are for.
    struct PickMap {
        u32 slot = edit::wem::kInvalidIndex;
        u32 layer = 0;
        u32 map = 0;
    };
    PickMap pickMap_;
    bool pickArrived_ = false;
    /// What was picked: one path, or the several a New texture takes at once.
    std::vector<std::string> pickedPaths_;

    // ---- The material preview (§9) ----
    std::unique_ptr<MaterialPreviewPool> pool_;
    /// The profile the preview shows: the edited one, or the other set's
    /// material read-only (§9.5).
    bool previewOther_ = false;
    /// The window is open, and it drew the preview this frame. The pane gives
    /// way while it does: both would ask the pool's one large cell, at two sizes.
    bool previewWindow_ = false;
    bool previewWindowShown_ = false;

    // ---- Texture images ----
    std::unique_ptr<tools::TextureThumbnailCache> paneCache_;
    std::unique_ptr<tools::TextureThumbnailCache> rowCache_;
    const void* cacheProvider_ = nullptr;
    u64 frame_ = 0;
    /// The rows each list last drew as selected, so one selected from outside
    /// the list is scrolled to once rather than every frame.
    u32 listedSlot_ = edit::wem::kInvalidIndex;
    u32 listedTexture_ = edit::wem::kInvalidIndex;

    // ---- Cached counts ----
    u32 countsRevision_ = ~0u;
    const void* countsDocument_ = nullptr;
    std::vector<u32> slotUsers_;
    std::vector<u32> textureUsers_;
};

} // namespace whiteout::flakes
