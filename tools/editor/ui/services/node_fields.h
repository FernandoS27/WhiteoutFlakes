#pragma once

// The field kit of the Nodes inspector's payload forms (node_payload_forms.cpp),
// and the forms that are members of it: FaceFX (node_facefx_form.cpp), events
// (node_event_form.cpp), the visibility guide (node_visibility_guide.cpp).
// Only those files include this.

#include "ui/services/node_panel.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "edit/anim_curves.h"
#include "edit/edit_session.h"
#include "edit/effect_edits.h"
#include "edit/node_create.h"
#include "io/sc2/sc2_event_data.h"
#include "ui/form_kit.h"
#include "ui/mixed_fields.h"
#include "ui/services/curve_editor.h"
#include "ui/services/node_overlay.h"
#include "ui/ui_context.h"
#include "ui/widgets.h"

#include <imgui.h>
#include <imgui_stdlib.h>

#include <cstdio>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;
using GoTo = UiContext::GoToRequest::Kind;

/// One named bit of a StarCraft II flag word. The words keep the file's own
/// bits (`m3::ParticleFlag` and friends), so these are those enums' values.
struct BitName {
    u32 bit;
    const char* key;
};

/// A form's tooltip for the field keyed @p field.
struct FieldTip {
    const char* field;
    const char* tip;
};

/// The helpers every payload form is written in.
///
/// Two shapes, by §11.2:
///
/// - **Live** — a drag, a typed number, a colour. The widget edits a copy; the
///   gesture opens the frame the widget takes the mouse (or, for a change that
///   arrives with no activation at all — a colour picker's popup — the frame of
///   the first change, still before the write), the value is written every
///   frame it changes, and the gesture closes when the widget lets go.
/// - **Discrete** — a checkbox, a combo. One change, one entry, now.
///
/// With several nodes picked (`edit::NodeSpread`) a field shows a dash where
/// they differ, a vector's number by number and a word's bit by bit, and what
/// either shape writes goes to every one of them in the same entry.
class NodeInspector::Fields {
public:
    Fields(NodeInspector& panel, edit::EditSession& session, wem::NodeTree& tree, u32 node)
        : panel_(panel), session_(session), tree_(tree), node_(node), spread_(panel.spread_) {}

    // ---- Sections ----

    /// A collapsing section, with an ID scope of its own so a field that
    /// appears in two sections ("Middle time" in Size and in Colour) is two
    /// widgets and not one. Pair a true return with `End()`.
    bool Begin(const char* key, bool open = false);
    void End() {
        ImGui::PopID();
    }
    /// The tooltips of the fields drawn from here on.
    void Tips(std::span<const FieldTip> tips) {
        tips_ = tips;
    }
    /// Drawn in the Effects panel, under the aids that show parts of it.
    bool Embedded() const {
        return panel_.embedded_;
    }

    // ---- Live ----

    void Float(const char* key, f32& value, f32 speed, f32 lo = 0.0f, f32 hi = 0.0f,
               const char* format = "%.3f");
    /// A non-negative float: a rate, a size, a lifespan.
    void Positive(const char* key, f32& value, f32 speed) {
        Float(key, value, speed, 0.0f, FLT_MAX);
    }
    /// Radians in the payload, degrees on the screen.
    void Angle(const char* key, f32& radians);
    /// An angle the payload keeps as its cosine (a force cone's half angle):
    /// degrees on the screen, 0 to 180. @p label, where it is not @p key.
    void CosineAngle(const char* key, f32& cosine, const char* label = nullptr);
    void Vec2(const char* key, Vector2f& value, f32 speed);
    /// @p label, where it is not @p key: a list's numbered entries.
    void Vec3(const char* key, Vector3f& value, f32 speed, const char* label = nullptr);
    /// A MODEL-space point, shown and typed as an offset from the node — the
    /// frame every other value on the form is in.
    void Offset(const char* key, Vector3f& point, f32 speed);
    void Color3(const char* key, Vector3f& rgb) {
        Live(key, rgb, [&](Vector3f& v) { return Colour(key, v.data.data(), 3); });
    }
    void Color4(const char* key, Vector4f& rgba);
    void UInt(const char* key, u32& value, u32 lo = 0, u32 hi = 0xFFFFFFFFu, f32 speed = 0.2f);
    void U16(const char* key, u16& value);
    void U8(const char* key, u8& value);
    void Int(const char* key, i32& value) {
        Live(key, value, [&](i32& v) {
            constexpr std::numeric_limits<i32> kAny;
            return ui::MixedDragInt<i32>(form_kit::T(key), &v, 1, 0.2f, kAny.lowest(), kAny.max(), Marks());
        });
    }
    /// A force-channel mask: sixteen channels, so it reads as hex.
    void Mask16(const char* key, u16& value);
    /// A `u32` id the file keeps -1 in for "none", shown signed so it reads so.
    void Id(const char* key, u32& value);
    void Text(const char* key, std::string& text) {
        Live(key, text, [&](std::string& v) { return ui::MixedText(form_kit::T(key), v, mixed_); });
    }
    /// A `PRE2` flipbook run — first cell, last cell, repeats — on one row.
    void Interval(const char* key, wem::Wc3ParticleInterval& value);

    // ---- StarCraft II's animatable properties: the rest value, `initValue` ----
    //
    // `nullValue` sits behind Advanced. It is live — the engine counts an
    // emitter whose rate and squirt rest at theirs as done emitting — but every
    // shipped emitter rests it at zero, and a second number beside every field
    // would double the form to show a value nobody sets.

    // ---- StarCraft II's setup records (EDIT_MODE_SC2_PROFILE_PLAN.md S7.1) ----

    /// A record's animatable value at rest. Its keys, where the file has
    /// them, ride the record whole.
    void Rest(const char* key, wem::native::M3AnimRef<f32>& ref, f32 speed = 0.01f) {
        Float(key, ref.initValue, speed);
    }
    void RestAngle(const char* key, wem::native::M3AnimRef<f32>& ref) {
        Angle(key, ref.initValue);
    }
    void RestColor(const char* key, wem::native::M3AnimRef<Vector3f>& ref) {
        Color3(key, ref.initValue);
    }
    /// A pre-rotation, shown and typed as Euler angles.
    void Rotation(const char* key, Quaternion& q);
    /// One whole-node change as one entry: a record added or removed, or the
    /// first billboard's type, which the node's flags follow.
    template <class Change>
    void Commit(const char* id, Change&& change) {
        ImGui::PushID(id);
        edit::NodeProps before = edit::CaptureNodeProps(tree_, node_);
        change(tree_.nodes[node_]);
        panel_.CommitForm(session_, tree_, edit::MakePropsEdit(tree_, node_, std::move(before)));
        ImGui::PopID();
    }
    /// The node's billboards (`BBSC`): type, aim, and the two pre-rotations.
    void Billboards();
    /// A bone's shadow box (`SHBX`): the volume the unit's shadow is cast
    /// from, its three sizes at rest.
    void ShadowBox();

    /// The Advanced switch, at the head of a StarCraft II form. View state:
    /// it journals nothing.
    void Advanced();

    bool ShowingAdvanced() const {
        return panel_.showNulls_;
    }

    void Prop(const char* key, wem::Sc2Property<f32>& p, f32 speed = 0.01f) {
        Float(key, p.initValue, speed);
        Null(key, [&] { Float("edit.field.null", p.nullValue, speed); });
    }
    /// Radians in the record, degrees on the screen: a spread.
    void PropDegrees(const char* key, wem::Sc2Property<f32>& p) {
        Angle(key, p.initValue);
        Null(key, [&] { Angle("edit.field.null", p.nullValue); });
    }
    /// The `~` chip of a wave-capable row (§9.2), lit when its curve is not
    /// None; a click opens the pop-over: the curve, its amplitude and
    /// frequency, the period that gives, the plot, and the system's phase.
    void WaveChip(const char* key, wem::Sc2Variation& wave, wem::Sc2Property<f32>* phase);
    void Prop(const char* key, wem::Sc2Property<u32>& p) {
        UInt(key, p.initValue);
        Null(key, [&] { UInt("edit.field.null", p.nullValue); });
    }
    /// A flag the record keys as one, a ribbon's Active: a checkbox, with
    /// its curve button.
    void PropFlag(const char* key, wem::Sc2Property<u32>& p);
    void Prop(const char* key, wem::Sc2Property<Vector2f>& p, f32 speed = 0.01f) {
        Vec2(key, p.initValue, speed);
        Null(key, [&] { Vec2("edit.field.null", p.nullValue, speed); });
    }
    void Prop(const char* key, wem::Sc2Property<Vector3f>& p, f32 speed = 0.01f);
    void PropColor(const char* key, wem::Sc2Property<Vector4f>& p) {
        Color4(key, p.initValue);
        Null(key, [&] { Color4("edit.field.null", p.nullValue); });
    }
    /// One per-particle variation channel: its curve, amplitude and frequency.
    void Variation(const char* key, wem::Sc2Variation& v);

    // ---- Discrete ----

    void Check(const char* key, bool& value) {
        Discrete(key, value, [&](bool& v) { return ui::MixedCheckbox(form_kit::T(key), v, mixed_); });
    }
    /// A StarCraft II lane's mid (§8.2): a toggle, and its time while it is on,
    /// which a drag keeps short of reading as off. @p lane names it in the
    /// session's memory of what Off took away. True while it is on.
    bool Mid(const char* key, u32 lane, f32& midTime);
    /// One bit of a flag word, as a checkbox.
    template <class E>
    void FlagBit(const char* key, E& word, u32 bit) {
        Discrete(key, word, [&](E& v) {
            bool on = (static_cast<u32>(v) & bit) != 0;
            bits_ = bit;
            if (!ui::MixedCheckbox(form_kit::T(key), on, (spread_.MixedBits(&word, sizeof(E)) & bit) != 0))
                return false;
            v = static_cast<E>(on ? (static_cast<u32>(v) | bit) : (static_cast<u32>(v) & ~bit));
            return true;
        });
    }
    /// A `u32` the file uses as an on/off switch.
    void CheckU32(const char* key, u32& value);
    template <class E>
    void Enum(const char* key, E& value, std::span<const char* const> keys, i32 first = 0) {
        Discrete(key, value, [&](E& v) {
            i32 index = static_cast<i32>(v) - first;
            if (!ui::MixedKeyCombo(form_kit::T(key), index, keys, mixed_))
                return false;
            v = static_cast<E>(index + first);
            return true;
        });
    }
    /// One of @p values, each named by the key at its place in @p keys: the
    /// enum's values a game can write, where it cannot write them all.
    template <class E>
    void EnumOf(const char* key, E& value, std::span<const E> values, std::span<const char* const> keys) {
        Discrete(key, value, [&](E& v) {
            i32 index = static_cast<i32>(std::find(values.begin(), values.end(), v) - values.begin());
            if (!ui::MixedKeyCombo(form_kit::T(key), index, keys, mixed_))
                return false;
            v = values[static_cast<usize>(index)];
            return true;
        });
    }
    /// A flag word: a checkbox per named bit, then the word itself in hex, so a
    /// bit nobody has named is still reachable and still round-trips.
    /// A flag word's bits. Those in @p unread the runtime never reads: they
    /// show under Advanced alone, dimmed; those in @p noted too, with @p note
    /// for why (a shape that reads no inner shape).
    /// @p locked: bits that cannot be turned on now, @p lockNote says why.
    /// @p word is the field itself, a `u32` or an enum over one: a copy
    /// written back after the call would land outside the journal.
    template <class W>
    void Bits(const char* key, W& word, std::span<const BitName> names, u32 unread = 0, u32 noted = 0,
              const char* note = nullptr, u32 locked = 0, const char* lockNote = nullptr) {
        ImGui::PushID(key);
        ImGui::SeparatorText(form_kit::T(key));
        const u32 differ = spread_.MixedBits(&word, sizeof(W));
        for (const BitName& name : names) {
            const bool never = (name.bit & (unread | noted)) != 0;
            if (never && !ShowingAdvanced())
                continue;
            if (never)
                ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            const bool barred = (name.bit & locked) != 0 && (static_cast<u32>(word) & name.bit) == 0;
            ImGui::BeginDisabled(barred);
            Discrete(name.key, word, [&](W& v) {
                const u32 bits = static_cast<u32>(v);
                bool on = (bits & name.bit) != 0;
                bits_ = name.bit;
                if (!ui::MixedCheckbox(form_kit::T(name.key), on, (differ & name.bit) != 0))
                    return false;
                v = static_cast<W>(on ? (bits | name.bit) : (bits & ~name.bit));
                return true;
            });
            ImGui::EndDisabled();
            if (barred && lockNote && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("%s", form_kit::T(lockNote));
            if (never) {
                ImGui::PopStyleColor();
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
                    ImGui::SetTooltip("%s", form_kit::T((name.bit & noted) && note ? note : "edit.field.never_read"));
            }
        }
        Live("edit.field.flag_word", word, [&](W& v) {
            u32 bits = static_cast<u32>(v);
            if (!ui::MixedInput(form_kit::T("edit.field.flag_word"), bits, "%08X", ImGuiInputTextFlags_CharsHexadecimal,
                                mixed_))
                return false;
            v = static_cast<W>(bits);
            return true;
        });
        ImGui::PopID();
    }
    /// A collider's kind, through `SetCollisionKind`, so a switch to a sphere
    /// lands it on the node.
    void CollisionKind(const char* key, wem::CollisionShapeDesc& shape);
    /// A node flag that must not move the node (`SetNodePropsInPlace`).
    void NodeFlagInPlace(const char* key, wem::NodeFlags bit);
    /// A `Model::materialSlots` index. @p needed: a StarCraft II record, which
    /// draws nothing without one and which the export then leaves out.
    void Material(const char* key, u32& slot, bool needed = false);
    /// A `Document::textures` index.
    void Texture(const char* key, u32& texture);
    /// A node index. @p kind limits it to the kind the link has to point at
    /// (`EmitterLink`'s rule); `Count` takes any node.
    void NodeLink(const char* key, u32& target, wem::NodeKind kind);

    /// A StarCraft II system's channels and the fields that push it
    /// (`ui::BuildSc2Forces`); Show in Physics picks the field there.
    void Sc2Forces();

    /// A `PAR_`'s copies, each a go-to, and a bone picker that adds one on the
    /// bone picked. StarCraft II's only until a Heroes file shows one is read.
    void EmissionPoints();

    /// A spline ribbon end's speed, as the Art Tools' Speed: its tangent's
    /// length, which they export as 0.01 x the speed. The direction stays; a
    /// tangent with none takes the rest velocity's, straight up. @p id names
    /// the record's field, so a key on it is found.
    void TangentSpeed(const char* id, const char* label, Vector3f& tangent);

    /// A force field's shape (`FOR_`), through `edit::SetForceVolume`: a change
    /// to or from a cone carries its height across as Max's spinner does.
    void ForceShape(const char* key, wem::ForceFieldPayload& field);
    /// A force field's size as Max's spinner shows it: @p shown times the
    /// record's (a height and a length whole, of which the record keeps half),
    /// greyed where the shape reads none. @p id names the property's track.
    void ForceSize(const char* id, const char* label, f32& value, f32 shown, bool used);
    /// A field's channels as the Art Tools' Force Field Selection: Local 1-16,
    /// the World channels, and a World profile that sets those. The word
    /// itself under Advanced, so a bit past World 8 still round-trips.
    void ForceChannels(u32& channels);

    /// The end of a spline ribbon (§13): the node it bends to and the velocity
    /// it arrives with, which the Art Tools keep on their end point object.
    /// Drawn after the Emission rollout, and on the end point's own form.
    void SplineEnd();

    /// A file's path: typed, or browsed for on disk or in storage. A PopcornFX
    /// effect's, the model a `PREM` emits, or a FaceFX actor's.
    void Browsed(const char* key, std::string& path, NodeInspector::Browse kind);

    /// What the game will do with the actor at @p path: nothing where the file
    /// does not open or one of its bones is not a node here, by exact name
    /// (`ProcessFacialAnimation` binds all of them or none); a face off its
    /// bones where one hangs in another frame than the actor was fitted to.
    /// Then the button that fits the actor again, and what the file holds.
    void FaceStatus(std::string& path);

    /// Orient the model's bones as an actor that is not its own rests on them
    /// (EDIT_MODE_BIND_ORIENTATION_PLAN.md P11): one undo step, and refused as
    /// a turn is (the user's Q4). An own actor is carried by its fit instead.
    void Align(NodeInspector::FaceActor& actor);

    /// One bone the fit changes, as a row: what the model did to it.
    void FaceChange(const face::BoneFit& bone);

    /// Fit the face at @p path to the model as it stands, save it beside the
    /// model as WFD and name it here: one undo step for the name. Asked by
    /// itself once a game's actor is picked. The game's own file is never
    /// written over (`edit::RegeneratedActorPath`).
    void SaveAsWfd(NodeInspector::FaceActor& actor, std::string& path);

    /// What the actor file holds, as FrostFace reads it into WFD: its name, the
    /// file that opened, its bones, controls and poses, lines and maps.
    void FaceSummary(const NodeInspector::FaceActor& actor);

    /// What a Warcraft III event object plays: a category, and which row of
    /// that category's game table — picked from the rows the mounted game holds,
    /// through a list that narrows as it is typed into, or typed outright for a
    /// code no table has. Each pick is one entry, name and payload together
    /// (`edit::WithEvent`).
    void Event(const wem::EventPayload& event);

    /// What a StarCraft II event object fires: one of the engine's events and
    /// the option string its keys pass with it, set as one entry
    /// (`edit::WithSc2Event`), as the Art Tools' `SC2Event` helper holds them.
    void Sc2Event(wem::EventPayload& event);

    /// What @p fired's option names, as fields of its own under the typed one:
    /// one of the game's sounds, lights or splats, a model of its storage, one
    /// of this model's cameras or videos, a fade or a fog spelled out. A pick is
    /// one entry (@p set); a drag is one gesture on the option (`Live`).
    template <class Set>
    void Sc2Option(wem::EventPayload& event, const std::string& fired, const std::string& option, Set&& set);

    /// `Evt_RTT`: which of the model's cameras, and the channel it draws into.
    template <class Pick>
    void Sc2Rtt(wem::EventPayload& event, const std::string& option, Pick&& pick);

    /// A movie event: one of the videos the model's layers play, or every one.
    template <class Pick>
    void Sc2Video(const std::string& option, Pick&& pick);

    /// `Evt_Fade`, field by field: in or out, how long, to which colour, along
    /// which curve.
    template <class Pick>
    void Sc2Fade(wem::EventPayload& event, const std::string& option, Pick&& pick);

    /// `Evt_Fog`, field by field: on with its density, colour, falloff and
    /// starting height, or off.
    template <class Pick>
    void Sc2Fog(wem::EventPayload& event, const std::string& option, Pick&& pick);

    /// One of the game's lists behind a Which combo (`EventPicker`). Only a
    /// StarCraft II or Heroes storage holds one, so it waits for the session
    /// to read one, as it does for one of their models.
    template <class Pick>
    void Sc2ListPick(io::Sc2EventList list, const char* label, const std::string& picked, Pick&& pick);

    /// The lists of the install the session reads, read on a task the first
    /// time they are asked for: null while they are read (@p reading), and
    /// while the session reads another game.
    const io::Sc2EventLists* Sc2Lists(bool& reading);

    /// Where the event fires: an event that no animation keys never does.
    void FiresIn();

    /// The animation-visibility guide as the Max exporter's rollout edits it: a
    /// default, and the animations that flip it (edit/corn_guide.h). Every
    /// change writes the whole string, once.
    void VisibilityGuide(std::string& guide);

    wem::NodeTree& Tree() {
        return tree_;
    }
    u32 NodeIndex() const {
        return node_;
    }

    /// Which of a camera's two parts is picked, and so what a drag in the view
    /// moves (`edit::CameraPart`). View state, as hidden and frozen are: no
    /// journal. Not offered where the drawn profile aims a camera by its node.
    void PickedPart();

private:
    /// What is compared over the picked nodes for the field drawn next, and
    /// the numbers of it that differ.
    void Compare(const void* at, usize size, bool floats) {
        mixed_ = spread_.Several() && spread_.Mixed(at, size);
        marks_ = wrote_ = bits_ = 0;
        for (usize i = 0; mixed_ && floats && i < size / sizeof(f32); ++i)
            if (spread_.Mixed(static_cast<const f32*>(at) + i, sizeof(f32)))
                marks_ |= 1u << i;
    }
    /// The widget set @p field: what it wrote, though it may be what was there.
    void Wrote(const void* at, usize size) {
        if (wrote_ == 0 || bits_ != 0) {
            spread_.Touch(at, size, bits_);
            return;
        }
        for (u32 i = 0; i * sizeof(f32) < size; ++i)
            if ((wrote_ >> i & 1u) != 0)
                spread_.Touch(static_cast<const f32*>(at) + i, sizeof(f32));
    }
    /// The one number of a field that is one, marked or not.
    u32 Marks() const {
        return mixed_ ? 1u : 0u;
    }
    bool Colour(const char* key, f32* parts, i32 count);
    template <class V>
    static constexpr bool kFloats = std::is_same_v<V, f32> || std::is_same_v<V, Vector2f> ||
                                    std::is_same_v<V, Vector3f> || std::is_same_v<V, Vector4f>;

    /// @p row, a property's null, under its rest value while Advanced is on.
    template <class Row>
    void Null(const char* key, Row&& row) {
        if (!panel_.showNulls_)
            return;
        ImGui::PushID(key);
        ImGui::Indent();
        row();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
            ImGui::SetTooltip("%s", form_kit::T("edit.field.null.tip"));
        ImGui::Unindent();
        ImGui::PopID();
    }

    template <class V, class Widget>
    void Live(const char* id, V& field, Widget&& widget) {
        ImGui::PushID(id);
        V value = field;
        Compare(&field, sizeof(V), kFloats<V>);
        const bool changed = widget(value);
        if (ImGui::IsItemActivated())
            panel_.BeginGesture(tree_, node_, Gesture::Payload);
        if (changed) {
            // A change with no activation first still gets its "before":
            // nothing has been written yet, and BeginGesture is a no-op for a
            // gesture that is already open.
            panel_.BeginGesture(tree_, node_, Gesture::Payload);
            field = std::move(value);
            Wrote(&field, sizeof(V));
            spread_.Write(tree_);
            session_.MarkWritten();
        }
        if (ImGui::IsItemDeactivated())
            panel_.EndGesture(session_, tree_);
        CurveButton(id, field);
        FieldDrawn(id);
        ImGui::PopID();
    }

    /// @p key's tooltip over the item just drawn.
    void TipOf(const char* key);
    /// After a field: its tooltip, and what `NodeInspector::Reveal` asked of it.
    void FieldDrawn(const char* key);

    /// A field's track, keyed or not, by the form's key: `TrackRow::nameKey`
    /// names the same field (§7.4), within the wave (`ofKey`) and list element
    /// the form is drawing (`KeyedScope`).
    struct Track {
        const char* key;
        const char* of;
        u32 element;
        edit::TrackRow row;
        /// The animations and loops that key it: none, and it is not keyed.
        u32 animations;
    };
    const Track* TrackOf(const char* key);
public:
    /// The wave and list element whose fields the form draws until it ends.
    class KeyedScope {
    public:
        KeyedScope(Fields& f, const char* of, u32 element) : f_(f), of_(f.keyedOf_), element_(f.keyedElement_) {
            f.keyedOf_ = of;
            f.keyedElement_ = element;
        }
        ~KeyedScope() {
            f_.keyedOf_ = of_;
            f_.keyedElement_ = element_;
        }
        KeyedScope(const KeyedScope&) = delete;
        KeyedScope& operator=(const KeyedScope&) = delete;

    private:
        Fields& f_;
        const char* of_;
        u32 element_;
    };
    KeyedScope ScopeWave(const char* of) {
        return KeyedScope(*this, of, keyedElement_);
    }
    KeyedScope ScopeElement(u32 element) {
        return KeyedScope(*this, "", element);
    }

private:
    /// The curve button after a field with a track (`track_ui::CurveButton`):
    /// its track in a Curve Editor window over the workspace. A keyed float's
    /// right-click scales the whole track (effect_edits). The field stays the
    /// last item, for what follows it to ask about.
    template <class V>
    void CurveButton(const char* key, V& field) {
        if constexpr (std::is_same_v<V, f32>)
            TrackButton(key, &field);
        else
            TrackButton(key, nullptr);
    }
    void TrackButton(const char* key, f32* scaled);

    /// What a Which list is labelled and says: Warcraft III's four-letter
    /// codes, or a StarCraft II id as long as a sound's.
    struct PickerLook {
        const char* label = "edit.event.which";
        const char* none = "edit.event.no_tables";
        const char* custom = "edit.event.search.custom";
        const char* codeWidth = "WWWWWW";
        /// The nodes picked play different ones.
        bool mixed = false;
    };

    /// "Which": @p rows behind a combo whose list narrows to what is typed
    /// (`edit::SearchEventRows`), Enter taking the first row found. What was
    /// typed is itself offered as the code where it finds no row.
    template <class Set>
    void EventPicker(const PickerLook& look, const std::vector<io::EventRow>& rows, const io::EventRow* row,
                     wem::EventCategory category, const std::string& code, Set&& set);

    template <class V, class Widget>
    void Discrete(const char* id, V& field, Widget&& widget) {
        Discrete(id, field, widget, field);
    }
    /// The same for a widget that sets one value, @p said, of the @p field it
    /// is handed, and has the rest of it follow.
    template <class V, class Widget, class Said>
    void Discrete(const char* id, V& field, Widget&& widget, const Said& said) {
        ImGui::PushID(id);
        V value = field;
        Compare(&said, sizeof(Said), false);
        if (widget(value)) {
            edit::NodeProps before = edit::CaptureNodeProps(tree_, node_);
            field = std::move(value);
            Wrote(&said, sizeof(Said));
            panel_.CommitForm(session_, tree_, edit::MakePropsEdit(tree_, node_, std::move(before)));
        }
        FieldDrawn(id);
        ImGui::PopID();
    }

    /// An index into a list of @p count; with @p go, an arrow beside it opens
    /// what it names in that object's workspace.
    template <class Label>
    void Index(const char* key, u32& index, u32 count, Label&& label, GoTo go = GoTo::None) {
        Discrete(key, index, [&](u32& v) {
            bool changed = false;
            const std::string preview = mixed_      ? std::string(ui::kMixed)
                                        : v < count ? label(v)
                                                    : std::string(form_kit::T("edit.panel.none"));
            if (go != GoTo::None)
                ImGui::SetNextItemWidth(ui::GoToFieldWidth());
            if (ImGui::BeginCombo(go != GoTo::None ? "##value" : form_kit::T(key), preview.c_str())) {
                if (ImGui::Selectable(form_kit::T("edit.panel.none"), !mixed_ && v == wem::kInvalidIndex)) {
                    v = wem::kInvalidIndex;
                    changed = true;
                }
                for (u32 i = 0; i < count; ++i) {
                    ImGui::PushID(static_cast<i32>(i));
                    if (ImGui::Selectable(label(i).c_str(), !mixed_ && v == i)) {
                        v = i;
                        changed = true;
                    }
                    ImGui::PopID();
                }
                ImGui::EndCombo();
            } else {
                TipOf(key);
            }
            if (go != GoTo::None)
                ui::GoToThenLabel(panel_.ctx_, form_kit::T(key), go, v, v < count && !mixed_);
            return changed;
        });
    }

    NodeInspector& panel_;
    edit::EditSession& session_;
    wem::NodeTree& tree_;
    u32 node_;
    /// The nodes picked with it, and of the field being drawn: whether they
    /// differ on it, in which of its numbers, and which its widget wrote. A
    /// widget that sets some bits of a word alone names them in `bits_`.
    edit::NodeSpread& spread_;
    bool mixed_ = false;
    u32 marks_ = 0;
    u32 wrote_ = 0;
    u32 bits_ = 0;
    std::vector<Track> tracks_;
    bool tracksRead_ = false;
    const char* keyedOf_ = "";
    u32 keyedElement_ = 0;
    std::span<const FieldTip> tips_;
};

} // namespace whiteout::flakes
