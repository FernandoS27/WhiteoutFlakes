// Materials and textures as commands (MCP_SERVER_PLAN.md M1.5), over the edits
// the Materials workspace commits. A layer is edited through the native block
// of the profile the session edits, as the material form does.

#include "edit/commands/command_args.h"

#include "edit/layer_clipboard.h"
#include "edit/material_edits.h"
#include "edit/texture_sets.h"
#include "export/sc2_layer_rest.h"

#include <whiteout/models/wem/native/mdx_native.h>

#include <algorithm>
#include <iterator>
#include <span>
#include <type_traits>
#include <variant>

namespace whiteout::flakes::edit::commands {

namespace {

namespace native = ::whiteout::models::wem::native;

u32 Bound(const wem::Model& model, wem::ProfileId profile, u32 slot) {
    const wem::ProfileMaterialSet* set = model.setFor(profile);
    if (!set || slot >= set->slotBindings.size() || set->slotBindings[slot].byLook.empty())
        return wem::kInvalidIndex;
    return set->slotBindings[slot].byLook[0];
}

/// An HD layer's maps as the commands name them, by position; the first is
/// every layer's colour map.
constexpr const char* kMapNames[] = {"diffuse", "normal", "orm", "emissive", "team"};

/// Which of a layer's maps a set command edits: "slot", the colour map by default.
u32 MapArg(Args& args) {
    return args.Enum("slot", {{"diffuse", 0u}, {"normal", 1u}, {"orm", 2u}, {"emissive", 3u}, {"team", 4u}}, 0u);
}

/// One map's texture set as a command reports it: its kind, a loop's frames
/// and clip, a keyed set's textures and how many keys name them.
json::Value TextureSetSummary(const EditSession& session, u32 slot, u32 layer, u32 map) {
    const wem::Document& document = session.Document();
    const HandleTable& handles = session.Handles();
    const TextureSetView view = TextureSetOf(document, session.ModelIndex(), session.Profile(), slot, layer, map);
    json::Value out = json::Value::object();
    const auto texture = [&](u32 index) {
        return index < document.textures.size() ? Str(handles.HandleOf(HandleKind::Texture, index)) : json::Value{};
    };
    if (view.kind == TextureSetKind::Loop) {
        out.set("kind", Str("loop"));
        out.set("loop", Str(handles.HandleOf(HandleKind::Clip, view.loop)));
        out.set("loop_ms", Num(LoopMs(view.frames)));
        json::Value frames = json::Value::array();
        for (const LoopFrame& frame : view.frames) {
            json::Value f = json::Value::object();
            f.set("texture", texture(frame.texture));
            f.set("ms", Num(frame.ms));
            frames.push(std::move(f));
        }
        out.set("frames", std::move(frames));
    } else if (view.kind == TextureSetKind::Keyed) {
        out.set("kind", Str("keyed"));
        out.set("default", texture(view.texture));
        json::Value textures = json::Value::array();
        for (const SetMember& member : view.members) {
            json::Value m = json::Value::object();
            m.set("texture", texture(member.texture));
            m.set("keys", Num(member.keys));
            m.set("clips", Num(member.clips));
            textures.push(std::move(m));
        }
        out.set("textures", std::move(textures));
    } else {
        out.set("kind", Str("single"));
    }
    return out;
}

json::Value MaterialSummary(const EditSession& session, u32 slot) {
    const wem::Document& document = session.Document();
    const wem::Model& model = document.models[session.ModelIndex()];
    json::Value out = json::Value::object();
    out.set("handle", Str(session.Handles().HandleOf(HandleKind::Material, slot)));
    const u32 material = Bound(model, session.Profile(), slot);
    const wem::ProfileMaterialSet* set = model.setFor(session.Profile());
    if (!set || material >= set->materials.size())
        return out;
    if (const auto* block = std::get_if<native::MdxMaterial>(&set->materials[material].Native())) {
        json::Value layers = json::Value::array();
        for (const native::MdxLayer& layer : block->layers) {
            json::Value l = json::Value::object();
            const u32 index = static_cast<u32>(&layer - block->layers.data());
            l.set("texture_set", TextureSetSummary(session, slot, index, 0));
            // An HD layer's other slots, where one has a set of its own.
            json::Value slots = json::Value::object();
            bool any = false;
            for (u32 map = 1; map < std::size(kMapNames) && map < layer.subTextures.size(); ++map) {
                const TextureSetKind kind =
                    TextureSetOf(document, session.ModelIndex(), session.Profile(), slot, index, map).kind;
                if (kind == TextureSetKind::Single)
                    continue;
                slots.set(kMapNames[map], TextureSetSummary(session, slot, index, map));
                any = true;
            }
            if (any)
                l.set("slot_texture_sets", std::move(slots));
            const u32 texture = ColourMapOfLayer(layer);
            l.set("texture", texture < document.textures.size()
                                 ? Str(session.Handles().HandleOf(HandleKind::Texture, texture))
                                 : json::Value{});
            l.set("filter_mode", Str(native::ToString(layer.filterMode)));
            l.set("alpha", Num(layer.alpha));
            l.set("hd", json::Value::boolean(layer.isHd));
            l.set("two_sided", json::Value::boolean((static_cast<u32>(layer.shadingFlags) & static_cast<u32>(native::MdxShadingFlag::TwoSided)) != 0));
            l.set("unshaded", json::Value::boolean((static_cast<u32>(layer.shadingFlags) & static_cast<u32>(native::MdxShadingFlag::Unshaded)) != 0));
            layers.push(std::move(l));
        }
        out.set("layers", std::move(layers));
    }
    return out;
}

CommandResult TextureAdd(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const std::string path = args.String("path");
    if (path.empty())
        return CommandResult::Fail("path is required: a texture path as the game names it, e.g. "
                                   "Textures\\\\Footman.blp, or ReplaceableTextures\\\\TeamColor\\\\TeamColor00.blp.");
    wem::TextureRef texture;
    texture.path = path;
    texture.replaceableId = static_cast<u32>(args.Number("replaceable", 0.0f));
    // Wrapped, as the Materials workspace makes one: an empty word is clamp.
    texture.flags = args.Bool("wrap", true) ? 0x3u : 0u;
    wem::Document& document = session.Document();
    if (const u32 existing = FindTexture(document, texture); existing != wem::kInvalidIndex) {
        CommandResult result;
        result.text = "The document already holds that texture.";
        result.data.set("handle", Str(session.Handles().HandleOf(HandleKind::Texture, existing)));
        return result;
    }
    TextureAddEdit add = AddTexture(document, texture);
    if (add.empty())
        return CommandResult::Fail("The texture could not be added.");
    const u32 index = add.texture;
    session.Commit(std::move(add));
    CommandResult result;
    result.text = "Added texture '" + session.Handles().HandleOf(HandleKind::Texture, index) + "'.";
    result.data.set("handle", Str(session.Handles().HandleOf(HandleKind::Texture, index)));
    return result;
}

/// The StarCraft kinds `material_add` makes, as its `kind` names them.
constexpr std::pair<std::string_view, native::M3MaterialKind> kM3Kinds[] = {
    {"standard", native::M3MaterialKind::Standard},
    {"displacement", native::M3MaterialKind::Displacement},
    {"composite", native::M3MaterialKind::Composite},
    {"terrain", native::M3MaterialKind::Terrain},
    {"creep", native::M3MaterialKind::Creep},
    {"volume", native::M3MaterialKind::Volume},
    {"volume_noise", native::M3MaterialKind::VolumeNoise},
    {"splat_terrain_bake", native::M3MaterialKind::SplatTerrainBake},
    {"reflection", native::M3MaterialKind::Reflection},
    {"lens_flare", native::M3MaterialKind::LensFlare},
};

CommandResult MaterialAdd(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const std::optional<u32> texture = args.OptionalHandle(HandleKind::Texture, "texture");
    const native::M3MaterialKind kind =
        args.Enum("kind", std::span<const std::pair<std::string_view, native::M3MaterialKind>>(kM3Kinds),
                  native::M3MaterialKind::Standard);
    const std::vector<u32> sections =
        args.Has("sections") ? args.Handles(HandleKind::Material, "sections") : std::vector<u32>{};
    if (!args.Ok())
        return CommandResult::Fail(args.Error() + " texture_add adds a texture first.");
    const bool standard = kind == native::M3MaterialKind::Standard;
    if (standard && !texture)
        return CommandResult::Fail("A standard material is made over a texture: name one (texture_add adds one first).");
    MaterialAddEdit add =
        standard ? AddMaterial(session.Document(), session.ModelIndex(), *texture)
                 : AddM3Material(session.Document(), session.ModelIndex(), kind, texture.value_or(wem::kInvalidIndex),
                                 sections);
    if (add.empty())
        return CommandResult::Fail(standard ? "The material could not be made over that texture."
                                            : "Refused: that kind is a StarCraft II or Heroes material, and the model "
                                              "carries neither profile.");
    const u32 slot = add.slot;
    session.Commit(std::move(add));
    CommandResult result;
    result.data = MaterialSummary(session, slot);
    result.text = "Added material '" + session.Handles().HandleOf(HandleKind::Material, slot) + "'";
    if (texture)
        result.text += " over '" + session.Handles().HandleOf(HandleKind::Texture, *texture) + "'";
    result.text += standard ? "." : ", in the StarCraft II and Heroes profiles the model carries; material_m3 sets "
                                    "its fields and material_m3_layer its maps.";
    return result;
}

CommandResult MaterialAssign(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 slot = args.Handle(HandleKind::Material, "material");
    const std::vector<u32> meshes = args.Handles(HandleKind::Mesh, "meshes");
    std::optional<wem::ProfileId> profile;
    if (args.Has("profile"))
        profile = args.Enum("profile",
                            {{"wc3_reforged", wem::ProfileId::Wc3Reforged},
                             {"wc3_definitive", wem::ProfileId::Wc3Definitive},
                             {"wc3_classic", wem::ProfileId::Wc3Classic},
                             {"sc2", wem::ProfileId::Sc2},
                             {"heroes", wem::ProfileId::Heroes},
                             {"generic", wem::ProfileId::Generic}},
                            session.Profile());
    if (!args.Ok())
        return args.Failed();
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    std::vector<SectionRef> sections;
    for (const u32 mesh : meshes)
        for (u32 s = 0; s < model.meshes[mesh].sections.size(); ++s)
            sections.push_back({mesh, s});
    CommandResult result;
    // In one profile: the other profiles keep what the meshes wore.
    if (profile) {
        std::vector<ProfileMaterialEdit> edits =
            SetSectionMaterialsIn(session.Document(), session.ModelIndex(), sections, *profile, slot);
        if (edits.empty()) {
            result.text = "Nothing changed: those meshes already wear it in " + std::string(wem::ToString(*profile)) +
                          ", the profile draws none of them, or it does not bind the material.";
            return result;
        }
        usize own = 0;
        for (ProfileMaterialEdit& edit : edits) {
            own += edit.block.empty() ? 0u : 1u;
            session.Commit(std::move(edit.own));
            session.Commit(std::move(edit.block));
            session.Commit(std::move(edit.sections));
        }
        result.text = "The meshes wear '" + session.Handles().HandleOf(HandleKind::Material, slot) + "' in " +
                      std::string(wem::ToString(*profile)) + " and what they wore in the other profiles.";
        if (own != 0)
            result.text += " A section has one material, so they have " + std::to_string(own) +
                           " of their own now, its block in that profile a copy of the named one: scene_query "
                           "materials lists it.";
        result.data.set("meshes", HandleList(session, HandleKind::Mesh, meshes));
        return result;
    }
    SectionMaterialEdit edit = SetSectionMaterials(session.Document(), session.ModelIndex(), sections, slot);
    if (edit.empty()) {
        result.text = "Those meshes already wear that material (or a profile they draw in does not bind it).";
        return result;
    }
    session.Commit(std::move(edit));
    result.text = "Assigned '" + session.Handles().HandleOf(HandleKind::Material, slot) + "' to " +
                  std::to_string(meshes.size()) + " mesh(es).";
    result.data.set("meshes", HandleList(session, HandleKind::Mesh, meshes));
    return result;
}

CommandResult MaterialLayer(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 slot = args.Handle(HandleKind::Material, "material");
    const std::optional<u32> texture = args.OptionalHandle(HandleKind::Texture, "texture");
    const u32 index = static_cast<u32>(args.Number("layer", 0.0f));
    if (!args.Ok())
        return args.Failed();
    wem::Document& document = session.Document();
    const wem::Model& model = document.models[session.ModelIndex()];
    const u32 material = Bound(model, session.Profile(), slot);
    const wem::ProfileMaterialSet* set = model.setFor(session.Profile());
    const native::MdxMaterial* found =
        set && material < set->materials.size() ? std::get_if<native::MdxMaterial>(&set->materials[material].Native())
                                                : nullptr;
    if (!found)
        return CommandResult::Fail("That material has no Warcraft III block in the profile being edited; "
                                   "material_set add makes one over a texture.");
    native::MdxMaterial block = *found;
    if (index >= block.layers.size())
        return CommandResult::Fail("layer " + std::to_string(index) + " is past the material's " +
                                   std::to_string(block.layers.size()) + " layer(s); they count from 0.");
    native::MdxLayer& layer = block.layers[index];
    // A v900+ layer reads its colour from subTextures[0], SD or HD.
    if (texture)
        SetColourMap(layer, *texture);
    if (args.Has("filter_mode"))
        layer.filterMode = args.Enum("filter_mode",
                                     {{"none", native::MdxFilterMode::None},
                                      {"transparent", native::MdxFilterMode::Transparent},
                                      {"blend", native::MdxFilterMode::Blend},
                                      {"additive", native::MdxFilterMode::Additive},
                                      {"add_alpha", native::MdxFilterMode::AddAlpha},
                                      {"modulate", native::MdxFilterMode::Modulate},
                                      {"modulate_2x", native::MdxFilterMode::Modulate2x}},
                                     layer.filterMode);
    const auto flag = [&](std::string_view key, native::MdxShadingFlag bit) {
        if (!args.Has(key))
            return;
        const u32 flags = static_cast<u32>(layer.shadingFlags);
        layer.shadingFlags = static_cast<native::MdxShadingFlag>(args.Bool(key, false) ? flags | static_cast<u32>(bit)
                                                                                       : flags & ~static_cast<u32>(bit));
    };
    flag("two_sided", native::MdxShadingFlag::TwoSided);
    flag("unshaded", native::MdxShadingFlag::Unshaded);
    flag("unfogged", native::MdxShadingFlag::Unfogged);
    if (args.Has("alpha"))
        layer.alpha = std::clamp(args.Number("alpha", 1.0f), 0.0f, 1.0f);
    if (!args.Ok())
        return args.Failed();
    std::string why;
    MaterialValueEdit edit =
        SetMaterialBlock(document, session.ModelIndex(), session.Profile(), material, block, {}, &why);
    CommandResult result;
    if (edit.empty()) {
        if (!why.empty())
            return CommandResult::Fail("The layer was refused: " + why);
        result.text = "The layer already says that.";
    } else {
        session.Commit(std::move(edit));
        result.text = "Set layer " + std::to_string(index) + " of '" +
                      session.Handles().HandleOf(HandleKind::Material, slot) + "'.";
    }
    result.data = MaterialSummary(session, slot);
    return result;
}

CommandResult MaterialRename(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 slot = args.Handle(HandleKind::Material, "material");
    const std::string name = args.String("name");
    if (!args.Ok())
        return args.Failed();
    MaterialRenameEdit edit = RenameMaterial(session.Document(), session.ModelIndex(), slot, name);
    if (edit.empty())
        return CommandResult::Fail("That name is refused, or is the one the material has.");
    session.Commit(std::move(edit));
    CommandResult result;
    result.text = "Renamed the material to '" + session.Handles().HandleOf(HandleKind::Material, slot) + "'.";
    return result;
}

CommandResult MaterialRemove(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    std::vector<u32> slots = args.Handles(HandleKind::Material, "materials");
    const std::optional<u32> replacement = args.OptionalHandle(HandleKind::Material, "replacement");
    if (!args.Ok())
        return args.Failed();
    json::Value removed = HandleList(session, HandleKind::Material, slots);
    std::string why;
    MaterialRemoveEdit edit = RemoveMaterialSlots(session.Document(), session.ModelIndex(), slots,
                                                  replacement.value_or(wem::kInvalidIndex), &why);
    if (edit.empty())
        return CommandResult::Fail("Refused: " + (why.empty() ? std::string("nothing to remove") : why) +
                                   ". A material that meshes wear needs a replacement.");
    session.Commit(std::move(edit));
    CommandResult result;
    result.text = "Removed " + std::to_string(slots.size()) + " material(s).";
    result.data.set("removed", std::move(removed));
    return result;
}

// ---- The layer stack, shaders, copies and profiles (MCP_NEXT_PLAN.md 5.5) ---------------

/// The block @p slot is bound to in the profile being edited: its index in the
/// set, and a copy of it; nothing when the profile does not bind it.
std::optional<std::pair<u32, native::MdxMaterial>> BlockOf(const EditSession& session, u32 slot, std::string& error) {
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const u32 material = Bound(model, session.Profile(), slot);
    const wem::ProfileMaterialSet* set = model.setFor(session.Profile());
    const native::MdxMaterial* found =
        set && material < set->materials.size() ? std::get_if<native::MdxMaterial>(&set->materials[material].Native())
                                                : nullptr;
    if (!found) {
        error = "That material has no Warcraft III block in the profile being edited; material_set add_to_profile "
                "binds it there.";
        return std::nullopt;
    }
    return std::make_pair(material, *found);
}

CommandResult MaterialDone(EditSession& session, u32 slot, MaterialValueEdit edit, const std::string& why,
                           std::string done) {
    if (edit.empty())
        return CommandResult::Fail(why.empty() ? std::string("Nothing changed: it already is so.") : "Refused: " + why);
    session.Commit(std::move(edit));
    CommandResult result;
    result.data = MaterialSummary(session, slot);
    result.text = std::move(done);
    return result;
}

// ---- StarCraft II and Heroes (EDIT_MODE_SC2_PROFILE_PLAN.md S4.12) ----------------------

/// The StarCraft block @p slot is bound to in the profile being edited.
std::optional<std::pair<u32, native::M3Material>> M3BlockOf(const EditSession& session, u32 slot,
                                                            std::string& error) {
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const u32 material = Bound(model, session.Profile(), slot);
    const wem::ProfileMaterialSet* set = model.setFor(session.Profile());
    const native::M3Material* found =
        set && material < set->materials.size() ? std::get_if<native::M3Material>(&set->materials[material].Native())
                                                : nullptr;
    if (!found) {
        error = "That material has no StarCraft II or Heroes block in the profile being edited.";
        return std::nullopt;
    }
    return std::make_pair(material, *found);
}

/// A Standard material's flag @p bit set or cleared from a bool argument.
void M3Flag(const Args& args, std::string_view key, u32 bit, native::M3Standard& standard) {
    if (!args.Has(key))
        return;
    const u32 word = static_cast<u32>(standard.flags);
    standard.flags = static_cast<native::M3MaterialFlag>(args.Bool(key, false) ? word | bit : word & ~bit);
}

/// `material_m3`'s fields on a kind other than Standard, each where the kind
/// has it. False, with the reason, for a field the kind lacks.
bool SetM3KindFields(Args& args, native::M3Material& block) {
    // The fields every kind but Standard takes, by the kinds that have each.
    static constexpr std::string_view kKeys[] = {
        "priority",   "strength",      "density",         "blend",           "falloff_type",
        "alpha_test", "cast_shadows",  "near_plane",      "falloff",         "noise_frequency",
        "noise_amplitude", "draw_before_transparency", "noise_translation", "noise_rotation", "noise_scale",
        "noise_scroll", "creep_on_low", "reflection_strength", "reflection_offset", "displacement_strength",
        "blur_angle", "blur_distance", "displacement", "strength_map", "blur", "blur_mask", "transparent_pass",
        "frames_x", "frames_y", "distance_fade", "hdr_scale", "intensity", "colour_tint", "size_scale", "library",
        "sprites"};
    std::vector<std::string_view> taken;
    const auto take = [&](std::string_view key) {
        taken.push_back(key);
        return args.Has(key);
    };
    constexpr u32 kNoShadowCast = 0x20u;
    const auto shadows = [&](u32 word) {
        return take("cast_shadows") ? (args.Bool("cast_shadows", false) ? word & ~kNoShadowCast : word | kNoShadowCast)
                                    : word;
    };
    const auto falloffType = [&](native::M3VolumeFalloffType was) {
        return take("falloff_type") ? args.Enum("falloff_type",
                                                {{"linear", native::M3VolumeFalloffType::Linear},
                                                 {"exponential", native::M3VolumeFalloffType::Exponential}},
                                                was)
                                    : was;
    };
    const auto vec3 = [&](std::string_view key, native::M3AnimRef<Vector3f>& ref, f32 scale) {
        if (!take(key))
            return;
        if (const std::optional<Vector3f> v = args.Vec3(key))
            ref.initValue = *v * scale;
    };
    std::visit(
        [&](auto& body) {
            using B = std::decay_t<decltype(body)>;
            if constexpr (std::is_same_v<B, native::M3Displacement> || std::is_same_v<B, native::M3Composite>) {
                if (take("priority"))
                    body.priority = static_cast<u32>(std::max(args.Number("priority", 0.0f), 0.0f));
            }
            if constexpr (std::is_same_v<B, native::M3Displacement>) {
                if (take("strength"))
                    body.strength.initValue = args.Number("strength", body.strength.initValue);
            }
            if constexpr (std::is_same_v<B, native::M3Volume> || std::is_same_v<B, native::M3VolumeNoise>) {
                if (take("density"))
                    body.density.initValue = std::max(args.Number("density", body.density.initValue), 0.0f);
                if (take("alpha_test"))
                    body.alphaThreshold = static_cast<u32>(std::clamp(args.Number("alpha_test", 0.0f), 0.0f, 255.0f));
                if constexpr (std::is_same_v<B, native::M3Volume>)
                    body.flags = shadows(body.flags);
                else
                    body.flags = static_cast<native::M3VolumeNoiseMaterialFlag>(shadows(static_cast<u32>(body.flags)));
            }
            if constexpr (std::is_same_v<B, native::M3Volume>) {
                if (take("blend"))
                    body.blendMode = args.Enum<u32>("blend", {{"blend", 0u}, {"add", 1u}, {"mod", 2u}}, body.blendMode);
                body.falloffType = falloffType(body.falloffType);
            }
            if constexpr (std::is_same_v<B, native::M3VolumeNoise>) {
                if (take("near_plane"))
                    body.nearPlane.initValue = std::max(args.Number("near_plane", 0.0f), 0.0f);
                if (take("falloff"))
                    body.falloff.initValue = std::max(args.Number("falloff", 0.0f), 0.0f);
                if (take("draw_before_transparency"))
                    body.drawTransparency = args.Bool("draw_before_transparency", false)
                                                ? native::M3VolumeNoiseCameraMode::Outside
                                                : native::M3VolumeNoiseCameraMode::Inside;
                // Both noise maps read the one frequency and amplitude.
                for (std::optional<native::M3TextureLayer>* noise : {&body.noiseMap1, &body.noiseMap2}) {
                    if (!*noise)
                        continue;
                    if (args.Has("noise_frequency"))
                        (*noise)->noiseFrequency = std::clamp(args.Number("noise_frequency", 0.5f), 0.0f, 1.0f);
                    if (args.Has("noise_amplitude"))
                        (*noise)->noiseAmplitude = std::clamp(args.Number("noise_amplitude", 0.9f), 0.0f, 1.0f);
                }
                take("noise_frequency");
                take("noise_amplitude");
                vec3("noise_translation", body.position, 1.0f);
                vec3("noise_rotation", body.rotation, 3.14159265358979f / 180.0f);
                vec3("noise_scale", body.scale, 1.0f);
                vec3("noise_scroll", body.scrollRate, 1.0f);
            }
            if constexpr (std::is_same_v<B, native::M3Creep>) {
                if (take("creep_on_low"))
                    body.creepLow = args.Bool("creep_on_low", false) ? 1u : 0u;
            }
            if constexpr (std::is_same_v<B, native::M3Reflection>) {
                const auto animated = [&](std::string_view key, native::M3AnimRef<f32>& ref, f32 low, f32 high) {
                    if (take(key))
                        ref.initValue = std::clamp(args.Number(key, ref.initValue), low, high);
                };
                animated("reflection_strength", body.reflectionStrength, -1000.0f, 1000.0f);
                animated("reflection_offset", body.reflectionOffset, -1000.0f, 1000.0f);
                animated("displacement_strength", body.displacementStrength, -1000.0f, 1000.0f);
                animated("blur_angle", body.blurAngle, 0.1f, 89.99f);
                animated("blur_distance", body.blurDistanceMax, 0.0f, 10.0f);
                // The switches as the exporter writes them; the record names
                // the first two for its layers, the normal and strength maps.
                u32 word = static_cast<u32>(body.flags);
                for (const auto& [key, bit] : {std::pair<std::string_view, u32>{"displacement", 0x1u},
                                               {"strength_map", 0x2u},
                                               {"transparent_pass", 0x4u},
                                               {"blur", 0x8u},
                                               {"blur_mask", 0x10u}})
                    if (take(key))
                        word = args.Bool(key, false) ? word | bit : word & ~bit;
                body.flags = static_cast<native::M3ReflectionMaterialFlag>(word);
            }
            if constexpr (std::is_same_v<B, native::M3LensFlare>) {
                if (take("frames_x"))
                    body.columns = static_cast<u32>(std::clamp(args.Number("frames_x", 1.0f), 1.0f, 8.0f));
                if (take("frames_y"))
                    body.rows = static_cast<u32>(std::clamp(args.Number("frames_y", 1.0f), 1.0f, 8.0f));
                if (take("distance_fade"))
                    body.distanceFade = std::clamp(args.Number("distance_fade", 0.0f), 0.0f, 100000.0f);
                if (take("hdr_scale"))
                    body.hdrScale.initValue = std::clamp(args.Number("hdr_scale", 1.0f), 0.0f, 100.0f);
                if (take("intensity"))
                    body.intensity.initValue = std::max(args.Number("intensity", 1.0f), 0.0f);
                if (take("size_scale"))
                    body.size.initValue = std::max(args.Number("size_scale", 1.0f), 0.0f);
                if (take("library"))
                    body.libName = args.String("library");
                const auto byte = [](f32 v) { return static_cast<u8>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); };
                const auto channel = [&](const json::Value& v, std::size_t i) {
                    return byte(v.size() > i ? v.at(i).asF32(1.0f) : 1.0f);
                };
                if (take("colour_tint")) {
                    const json::Value& c = *args.Raw("colour_tint");
                    body.color.initValue =
                        native::M3ColorBGRA{channel(c, 2), channel(c, 1), channel(c, 0), channel(c, 3)};
                }
                if (take("sprites")) {
                    // The whole list, each sprite from the rollup's defaults.
                    const json::Value& list = *args.Raw("sprites");
                    body.subFlares.clear();
                    for (std::size_t i = 0; i < list.size() && i < kM3FlareSprites; ++i) {
                        const json::Value& e = list.at(i);
                        native::M3SubFlare sprite = NewM3FlareSprite();
                        const auto pair = [&](std::string_view key, const Vector2f& was) {
                            const json::Value& v = e.arrayOf(key);
                            return v.size() >= 2 ? Vector2f(v.at(0).asF32(), v.at(1).asF32()) : was;
                        };
                        sprite.index = std::min(e.u32Of("frame", sprite.index), 128u);
                        sprite.position = std::clamp(e.f32Of("position", sprite.position), -5.0f, 5.0f);
                        sprite.sizeXY = pair("size", sprite.sizeXY);
                        sprite.scaleXY = pair("scale", sprite.scaleXY);
                        sprite.faceCenter = e.boolOf("face_center", false) ? 1u : 0u;
                        sprite.fadeIn = M3FlareFadeRate(pair("fade_in", M3FlareFade(sprite.fadeIn)));
                        sprite.fadeOut = M3FlareFadeRate(pair("fade_out", M3FlareFade(sprite.fadeOut)));
                        sprite.offset = M3FlareOffsetVector(
                            Vector2f(e.f32Of("offset_angle", 0.0f), e.f32Of("offset_distance", 0.0f)));
                        const json::Value& c = e.arrayOf("colour");
                        sprite.colorAlpha = native::M3ColorBGRA{channel(c, 2), channel(c, 1), channel(c, 0),
                                                                byte(e.f32Of("alpha", 1.0f))};
                        body.subFlares.push_back(sprite);
                    }
                }
            }
        },
        block.body);
    for (const std::string_view key : kKeys)
        if (args.Has(key) && std::find(taken.begin(), taken.end(), key) == taken.end())
            args.Fail(std::string(key) + " is not a field of a " + native::ToString(block.kind) + " material.");
    for (const std::string_view key : {"class", "specular", "two_sided", "unshaded", "unfogged", "no_shadows_cast",
                                       "geometry_visible"})
        if (args.Has(key))
            args.Fail(std::string(key) + " is a Standard material's field, not a " + native::ToString(block.kind) +
                      " material's.");
    return args.Ok();
}

CommandResult MaterialM3(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 slot = args.Handle(HandleKind::Material, "material");
    if (!args.Ok())
        return args.Failed();
    std::string error;
    auto found = M3BlockOf(session, slot, error);
    if (!found)
        return CommandResult::Fail(error);
    native::M3Material block = found->second;
    auto* standard = std::get_if<native::M3Standard>(&block.body);
    if (std::holds_alternative<native::M3DataDriven>(block.body))
        return CommandResult::Fail("A MADD's fields are its shader graph's; it converts to Standard first "
                                   "(material_convert_madd).");
    if (!standard) {
        if (!SetM3KindFields(args, block))
            return args.Failed();
        std::string why;
        return MaterialDone(session, slot,
                            SetM3MaterialBlock(session.Document(), session.ModelIndex(), session.Profile(),
                                               found->first, block, &why),
                            why, "Material set.");
    }
    for (const std::string_view key :
         {"strength", "density", "falloff_type", "cast_shadows", "near_plane", "falloff", "noise_frequency",
          "noise_amplitude", "draw_before_transparency", "noise_translation", "noise_rotation", "noise_scale",
          "noise_scroll", "creep_on_low", "reflection_strength", "reflection_offset", "displacement_strength",
          "blur_angle", "blur_distance", "displacement", "strength_map", "blur", "blur_mask", "transparent_pass",
          "frames_x", "frames_y", "distance_fade", "hdr_scale", "intensity", "colour_tint", "size_scale", "library",
          "sprites"})
        if (args.Has(key))
            return CommandResult::Fail(std::string(key) + " is not a field of a Standard material.");
    if (args.Has("blend"))
        standard->blendMode = args.Enum("blend",
                                        {{"opaque", native::M3BlendMode::Opaque},
                                         {"blend", native::M3BlendMode::AlphaBlend},
                                         {"add", native::M3BlendMode::Add},
                                         {"blend_add", native::M3BlendMode::AlphaAdd},
                                         {"mod", native::M3BlendMode::Mod},
                                         {"mod_2x", native::M3BlendMode::Mod2x}},
                                        standard->blendMode);
    if (args.Has("class"))
        standard->materialClass = args.Enum("class",
                                            {{"unit", native::M3MaterialClass::Unit},
                                             {"building", native::M3MaterialClass::Building},
                                             {"doodad", native::M3MaterialClass::Doodad},
                                             {"fx", native::M3MaterialClass::SpecialFX}},
                                            standard->materialClass);
    if (args.Has("priority"))
        standard->priority = static_cast<i32>(args.Number("priority", 0.0f));
    if (args.Has("specular"))
        standard->specularExponent = args.Number("specular", standard->specularExponent);
    if (args.Has("alpha_test"))
        standard->alphaTestThreshold =
            static_cast<u32>(std::clamp(args.Number("alpha_test", 0.0f), 0.0f, 255.0f));
    M3Flag(args, "two_sided", 0x8u, *standard);
    M3Flag(args, "unshaded", 0x10u, *standard);
    M3Flag(args, "unfogged", 0x2000u, *standard);
    M3Flag(args, "no_shadows_cast", 0x20u, *standard);
    M3Flag(args, "geometry_visible", 0x80000000u, *standard);
    if (!args.Ok())
        return args.Failed();
    std::string why;
    return MaterialDone(session, slot,
                        SetM3MaterialBlock(session.Document(), session.ModelIndex(), session.Profile(),
                                           found->first, block, &why),
                        why, "Material set.");
}

CommandResult MaterialM3Layer(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 slot = args.Handle(HandleKind::Material, "material");
    const std::optional<u32> texture = args.OptionalHandle(HandleKind::Texture, "texture");
    const std::string slotName = args.String("slot", "diffuse");
    if (!args.Ok())
        return args.Failed();
    std::string error;
    auto found = M3BlockOf(session, slot, error);
    if (!found)
        return CommandResult::Fail(error);
    native::M3Material block = found->second;
    // Each kind names its own slots (a Displacement's normal and strength, a
    // Volume's colour, ...).
    const std::span<const M3SlotInfo> slots = M3SlotsOf(block);
    u32 layerSlot = 0;
    while (layerSlot < slots.size() && slotName != slots[layerSlot].command)
        ++layerSlot;
    if (layerSlot == slots.size()) {
        std::string names;
        for (const M3SlotInfo& info : slots)
            names += (names.empty() ? "" : ", ") + std::string(info.command);
        return CommandResult::Fail(names.empty() ? std::string("That kind of material has no layer slots.")
                                                 : "slot '" + slotName + "' is not one of this " +
                                                       native::ToString(block.kind) + " material's: " + names + ".");
    }
    const wem::Document& document = session.Document();
    std::optional<native::M3TextureLayer>& layer = *M3LayerAt(block, layerSlot);
    // The source changes only where asked: by name, by a texture, or by a
    // colour given alone.
    const std::string source = args.String("source", "");
    if (!source.empty() && source != "texture" && source != "colour" && source != "noise")
        return CommandResult::Fail("source must be 'texture', 'colour' or 'noise'.");
    const bool colour = source == "colour" || (source.empty() && !texture && args.Has("colour"));
    const bool noise = source == "noise";
    if ((colour || noise) && texture)
        return CommandResult::Fail("A colour or noise layer samples no texture: give source 'texture' with a texture.");
    if (noise && !M3SlotTakesNoise(block, layerSlot))
        return CommandResult::Fail("The game draws noise only in a Volume Noise material's noise1 and noise2 slots.");
    if (args.Bool("clear", false)) {
        layer.reset();
    } else {
        if (!layer) {
            // Filled as the form fills a slot: a layer as the export makes
            // one, reading what the slot reads.
            const u32 over = colour || noise ? wem::kInvalidIndex : texture.value_or(0u);
            if (!colour && !noise && over >= document.textures.size())
                return CommandResult::Fail("The slot is empty and the document has no texture to fill it over.");
            layer = NewM3SlotLayer(document, session.ModelIndex(), session.Profile(), slots[layerSlot], over);
            if (noise)
                SetM3LayerNoise(*layer);
        } else if (colour) {
            SetM3LayerColour(*layer);
        } else if (noise) {
            SetM3LayerNoise(*layer);
        } else if (texture) {
            SetM3LayerTexture(*layer, document.textures[*texture].path);
        } else if (source == "texture" && (IsM3ColourLayer(*layer) || IsM3NoiseLayer(*layer))) {
            if (document.textures.empty())
                return CommandResult::Fail("The document has no texture for the layer to sample.");
            SetM3LayerTexture(*layer, document.textures.front().path);
        }
        if (args.Has("colour")) {
            if (!IsM3ColourLayer(*layer))
                return CommandResult::Fail("colour is a colour layer's: give source 'colour' too.");
            const json::Value* rgba = args.Raw("colour");
            bool numbers = rgba && rgba->isArray() && rgba->size() == 4;
            for (usize i = 0; numbers && i < 4; ++i)
                numbers = rgba->at(i).isNumber();
            if (!numbers)
                return CommandResult::Fail("colour takes four numbers, red, green, blue and alpha, from 0 to 1.");
            const auto byte = [&](usize i) {
                return static_cast<u8>(std::clamp(rgba->at(i).asF32(), 0.0f, 1.0f) * 255.0f + 0.5f);
            };
            native::M3ColorBGRA& value = layer->color.initValue;
            value.r = byte(0);
            value.g = byte(1);
            value.b = byte(2);
            value.a = byte(3);
        }
        if (args.Has("noise_amplitude") || args.Has("noise_frequency")) {
            if (!IsM3NoiseLayer(*layer))
                return CommandResult::Fail("The noise's amplitude and frequency are a noise layer's: give source "
                                           "'noise' too.");
            if (args.Has("noise_amplitude"))
                layer->noiseAmplitude = std::clamp(args.Number("noise_amplitude", 0.8f), 0.0f, 1.0f);
            if (args.Has("noise_frequency"))
                layer->noiseFrequency = std::clamp(args.Number("noise_frequency", 0.5f), 0.0f, 1.0f);
        }
        if (args.Has("alpha"))
            layer->mapAlpha.initValue = std::clamp(args.Number("alpha", 1.0f), 0.0f, 1.0f);
        if (args.Has("rgb_multiply")) {
            layer->rgbMultiply.initValue = args.Number("rgb_multiply", 1.0f);
            sc2layer::MakeRead(*layer, sc2layer::kReadsMultiply);
        }
        if (args.Has("rgb_add")) {
            layer->rgbAdd.initValue = args.Number("rgb_add", 0.0f);
            sc2layer::MakeRead(*layer, sc2layer::kReadsAdd);
        }
        if (args.Has("offset_u"))
            layer->uvOffset.initValue.x = args.Number("offset_u", 0.0f);
        if (args.Has("offset_v"))
            layer->uvOffset.initValue.y = args.Number("offset_v", 0.0f);
        if (args.Has("tiling_u"))
            layer->uvTiling.initValue.x = args.Number("tiling_u", 1.0f);
        if (args.Has("tiling_v"))
            layer->uvTiling.initValue.y = args.Number("tiling_v", 1.0f);
        if (args.Has("angle"))
            layer->uvAngle.initValue.z = args.Number("angle", 0.0f) * 3.14159265358979f / 180.0f;
    }
    std::string why;
    return MaterialDone(session, slot,
                        SetM3MaterialBlock(session.Document(), session.ModelIndex(), session.Profile(),
                                           found->first, block, &why),
                        why, "Layer set.");
}

CommandResult MaterialConvertMadd(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 slot = args.Handle(HandleKind::Material, "material");
    if (!args.Ok())
        return args.Failed();
    std::string error;
    auto found = M3BlockOf(session, slot, error);
    if (!found)
        return CommandResult::Fail(error);
    if (!std::holds_alternative<native::M3DataDriven>(found->second.body))
        return CommandResult::Fail("That material is not a MADD.");
    const MaddRestore restore = RestoreMadd(found->second);
    if (restore.state == MaddRestore::State::Refused)
        return CommandResult::Fail("This MADD has no Standard form; it is kept as the file holds it.");
    std::string why;
    return MaterialDone(session, slot,
                        ConvertMaddToStandard(session.Document(), session.ModelIndex(), session.Profile(),
                                              found->first, &why),
                        why,
                        restore.state == MaddRestore::State::Exact
                            ? "Converted: the Standard material it was made from."
                            : "Converted to the likeness it is drawn as; what its shader graph did beyond that "
                              "is gone.");
}

/// The layers a stack command names, ascending: `layers`, `layer` or both.
/// Empty with @p error for none, or one past the @p count there are.
std::vector<u32> LayersArg(const Args& args, u32 count, std::string& error) {
    std::vector<u32> layers;
    if (const json::Value* list = args.Raw("layers"); list && list->isArray())
        for (usize i = 0; i < list->size(); ++i)
            layers.push_back(list->at(i).asU32());
    if (args.Raw("layer"))
        layers.push_back(static_cast<u32>(args.Number("layer", 0.0f)));
    if (layers.empty()) {
        error = "Name the layer as layer, or several as layers; they count from 0.";
        return {};
    }
    std::sort(layers.begin(), layers.end());
    layers.erase(std::unique(layers.begin(), layers.end()), layers.end());
    if (layers.back() < count)
        return layers;
    error = "layer " + std::to_string(layers.back()) + " is past the material's " + std::to_string(count) +
            " layer(s); they count from 0.";
    return {};
}

/// Add, duplicate, remove or move layers: the block rewritten with the
/// layer remap the form passes, so the layers' channels follow them.
CommandResult LayerStack(CommandContext& context, const json::Value& json, int verb) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 slot = args.Handle(HandleKind::Material, "material");
    if (!args.Ok())
        return args.Failed();
    std::string error;
    const auto block = BlockOf(session, slot, error);
    if (!block)
        return CommandResult::Fail(error);
    const u32 count = static_cast<u32>(block->second.layers.size());
    const u32 after = static_cast<u32>(args.Number("after", static_cast<f32>(count - 1)));
    const std::vector<u32> layers = verb == 0 ? std::vector<u32>{std::min(after, count - 1)}
                                              : LayersArg(args, count, error);
    if (layers.empty())
        return CommandResult::Fail(error);
    const bool up = args.String("direction", "up") == "up";
    // Several move together to before the one above the first of them, or to
    // after the one below the last; `before` puts them anywhere.
    const u32 before = args.Raw("before") ? static_cast<u32>(args.Number("before", 0.0f))
                       : up               ? (layers.front() > 0 ? layers.front() - 1 : 0)
                                          : layers.back() + 2;
    const LayerEdit op = verb == 0   ? AddLayer(block->second, layers.front())
                         : verb == 1 ? DuplicateLayers(block->second, layers)
                         : verb == 2 ? RemoveLayers(block->second, layers)
                                     : MoveLayers(block->second, layers, std::min(before, count));
    if (!op.ok)
        return CommandResult::Fail(verb == 2   ? "A material keeps its last layer."
                                   : verb == 3 ? "That is where the layers are already."
                                               : "The layer could not be made.");
    std::string why;
    MaterialValueEdit edit = SetMaterialBlock(session.Document(), session.ModelIndex(), session.Profile(), block->first,
                                              op.block, op.remap, &why);
    static constexpr const char* kDone[] = {"Added a layer.", "Duplicated the layer.", "Removed the layer.",
                                            "Moved the layer."};
    static constexpr const char* kSeveral[] = {"Added a layer.", "Duplicated the layers.", "Removed the layers.",
                                               "Moved the layers."};
    return MaterialDone(session, slot, std::move(edit), why, (layers.size() > 1 ? kSeveral : kDone)[verb]);
}

/// Which layer a clipboard command names: a Warcraft III material's by number,
/// a StarCraft II one's by its slot's name.
std::optional<u32> M3SlotArg(const Args& args, const native::M3Material& block, std::string& error) {
    const std::string name = args.String("slot", "diffuse");
    const std::span<const M3SlotInfo> slots = M3SlotsOf(block);
    for (u32 i = 0; i < slots.size(); ++i)
        if (name == slots[i].command)
            return i;
    error = "slot '" + name + "' is not one of this material's:";
    for (const M3SlotInfo& info : slots)
        error += std::string(" ") + info.command;
    return std::nullopt;
}

CommandResult LayerCopy(CommandContext& context, const json::Value& json) {
    const EditSession& session = context.session;
    Args args(json, session);
    const u32 slot = args.Handle(HandleKind::Material, "material");
    if (!args.Ok())
        return args.Failed();
    std::string error;
    LayerClipboard copied;
    if (const auto m3 = M3BlockOf(session, slot, error)) {
        const std::optional<u32> at = M3SlotArg(args, m3->second, error);
        if (!at)
            return CommandResult::Fail(error);
        copied = CopyM3LayerToClipboard(m3->second, *at);
    } else if (const auto block = BlockOf(session, slot, error)) {
        std::vector<u32> layers;
        if (const json::Value* list = args.Raw("layers"); list && list->isArray())
            for (usize i = 0; i < list->size(); ++i)
                layers.push_back(list->at(i).asU32());
        std::sort(layers.begin(), layers.end());
        layers.erase(std::unique(layers.begin(), layers.end()), layers.end());
        if (layers.empty())
            for (u32 i = 0; i < block->second.layers.size(); ++i)
                layers.push_back(i);
        copied = CopyLayersToClipboard(session.Document(), block->second, layers);
    } else {
        return CommandResult::Fail(error);
    }
    if (!args.Ok())
        return args.Failed();
    if (copied.empty())
        return CommandResult::Fail("Nothing was copied: that slot is empty, or no layer has that number.");
    const usize count = copied.m3 ? 1u : copied.layers.size();
    SharedLayerClipboard() = std::move(copied);
    CommandResult result;
    result.text = "Copied " + std::to_string(count) + " layer(s). material_layer_paste puts them in another material, "
                  "of this document or another one.";
    result.data.set("layers", Num(count));
    return result;
}

CommandResult LayerPaste(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 slot = args.Handle(HandleKind::Material, "material");
    if (!args.Ok())
        return args.Failed();
    std::string error;
    LayerPasteOutcome pasted;
    if (const auto m3 = M3BlockOf(session, slot, error)) {
        const std::optional<u32> at = M3SlotArg(args, m3->second, error);
        if (!at)
            return CommandResult::Fail(error);
        pasted = PasteM3Layer(session.Document(), session.ModelIndex(), session.Profile(), m3->first, *at,
                              SharedLayerClipboard());
    } else if (const auto block = BlockOf(session, slot, error)) {
        const f32 last = static_cast<f32>(block->second.layers.size()) - 1.0f;
        pasted = PasteLayers(session.Document(), session.ModelIndex(), session.Profile(), block->first,
                             static_cast<u32>(args.Number("after", last)), SharedLayerClipboard());
    } else {
        return CommandResult::Fail(error);
    }
    switch (pasted.refusal) {
    case LayerPasteRefusal::None:
    case LayerPasteRefusal::Block:
        break;
    case LayerPasteRefusal::Empty:
        return CommandResult::Fail("Nothing to paste: material_layer_copy puts layers on the clipboard first.");
    case LayerPasteRefusal::Game:
        return CommandResult::Fail("Not pasted: the copied layer is another game's.");
    case LayerPasteRefusal::Shader:
        return CommandResult::Fail("Not pasted: this material or this profile does not draw that kind of layer.");
    case LayerPasteRefusal::Slot:
        return CommandResult::Fail("Not pasted: that slot does not take noise, or takes a texture alone.");
    }
    return MaterialDone(session, slot, std::move(pasted.edit), pasted.why, "Pasted the clipboard's layers.");
}

CommandResult MaterialShader(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 slot = args.Handle(HandleKind::Material, "material");
    const u32 layer = static_cast<u32>(args.Number("layer", 0.0f));
    const native::MdxShaderType shader = args.Enum("shader",
                                                   {{"sd", native::MdxShaderType::SD},
                                                    {"hd", native::MdxShaderType::HD},
                                                    {"sd_on_hd", native::MdxShaderType::SDOnHD},
                                                    {"crystal", native::MdxShaderType::Crystal}},
                                                   native::MdxShaderType::SD);
    if (!args.Ok())
        return args.Failed();
    std::string error;
    const auto block = BlockOf(session, slot, error);
    if (!block)
        return CommandResult::Fail(error);
    if (layer >= block->second.layers.size())
        return CommandResult::Fail("layer " + std::to_string(layer) + " is past the material's layers.");
    if (!ShaderAllowed(block->second, session.Profile(), shader))
        return CommandResult::Fail("That shader is refused here: Classic draws SD alone, and a file older than "
                                   "v1100 takes an HD shader on one layer only.");
    return MaterialDone(session, slot,
                        SetLayerShader(session.Document(), session.ModelIndex(), session.Profile(), block->first, layer,
                                       shader),
                        {}, "Set the layer's shader; an HD layer reads six slots.");
}

CommandResult MaterialStockSlot(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 slot = args.Handle(HandleKind::Material, "material");
    const u32 layer = static_cast<u32>(args.Number("layer", 0.0f));
    const u32 which = MapArg(args);
    if (!args.Ok())
        return args.Failed();
    std::string error;
    const auto block = BlockOf(session, slot, error);
    if (!block)
        return CommandResult::Fail(error);
    if (layer >= block->second.layers.size() || which >= block->second.layers[layer].subTextures.size())
        return CommandResult::Fail("That layer has no such slot: only an HD layer has its six.");
    return MaterialDone(session, slot,
                        SetSlotToStock(session.Document(), session.ModelIndex(), session.Profile(), block->first, layer,
                                       which),
                        {}, "The slot reads the stock texture.");
}

CommandResult MaterialTextureAnimation(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 slot = args.Handle(HandleKind::Material, "material");
    const u32 layer = static_cast<u32>(args.Number("layer", 0.0f));
    if (!args.Ok())
        return args.Failed();
    return MaterialDone(session, slot,
                        AddTextureAnimation(session.Document(), session.ModelIndex(), session.Profile(), slot, layer),
                        "the layer is past the material's, or it has a texture animation already",
                        "Added a texture animation to the layer: key its uvTranslate, uvRotate and uvScale with "
                        "track_edit key.");
}

CommandResult MaterialFresnel(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 slot = args.Handle(HandleKind::Material, "material");
    const u32 layer = static_cast<u32>(args.Number("layer", 0.0f));
    if (!args.Ok())
        return args.Failed();
    return MaterialDone(session, slot,
                        AddFresnel(session.Document(), session.ModelIndex(), session.Profile(), slot, layer),
                        "the layer is past the material's, is not a Reforged layer, or has a fresnel already",
                        "Added a fresnel to the layer, unkeyed: scene_query {kind: tracks} lists its colour, "
                        "opacity and team colour tracks for track_edit key.");
}

// ---- A layer's texture set (EDIT_MODE_MATERIALS_DESIGN.md §7.6) -------------------------

/// What a set command answers with: the material's layers, the set among them.
CommandResult SetDone(EditSession& session, u32 slot, TextureSetEdit edit, const std::string& why, const char* label,
                      std::string done, std::string unchanged) {
    CommandResult result;
    if (edit.empty()) {
        if (!why.empty())
            return CommandResult::Fail("Refused: " + why + ".");
        result.text = std::move(unchanged);
    } else {
        CommitTextureSet(session, std::move(edit), label);
        result.text = std::move(done);
    }
    result.data = MaterialSummary(session, slot);
    return result;
}

CommandResult MaterialTextureLoop(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 slot = args.Handle(HandleKind::Material, "material");
    const u32 layer = static_cast<u32>(args.Number("layer", 0.0f));
    const u32 map = MapArg(args);
    const u32 ms = static_cast<u32>(args.Number("ms", 100.0f));
    const json::Value* list = args.Raw("frames");
    std::vector<LoopFrame> frames;
    // In order, and one texture as often as it shows: a list of handles would
    // fold the repeats.
    for (usize i = 0; list && i < list->size(); ++i) {
        Args frame(list->at(i), session);
        const u32 texture = frame.Handle(HandleKind::Texture, "texture");
        if (!frame.Ok())
            return CommandResult::Fail("frames[" + std::to_string(i) + "]: " + frame.Error());
        frames.push_back({texture, static_cast<u32>(frame.Number("ms", static_cast<f32>(ms)))});
    }
    if (!args.Ok())
        return args.Failed();
    std::string why;
    TextureSetEdit edit =
        SetTextureLoop(session.Document(), session.ModelIndex(), session.Profile(), slot, layer, map, frames, &why);
    return SetDone(session, slot, std::move(edit), why, "Texture loop",
                   "The layer's " + std::string(kMapNames[map]) + " texture loops over " +
                       std::to_string(frames.size()) + " frame(s), " +
                       std::to_string(LoopMs(frames)) + " ms a loop, on a global loop of its own clock.",
                   "The layer already loops over those frames.");
}

CommandResult MaterialTextureLoopNumbered(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 slot = args.Handle(HandleKind::Material, "material");
    const u32 layer = static_cast<u32>(args.Number("layer", 0.0f));
    const u32 map = MapArg(args);
    const std::string first = args.String("first");
    const u32 count = static_cast<u32>(args.Number("count", 1.0f));
    const u32 ms = static_cast<u32>(args.Number("ms", 100.0f));
    if (!args.Ok())
        return args.Failed();
    const std::vector<std::string> paths = NumberedPaths(first, count);
    if (paths.empty())
        return CommandResult::Fail("first needs a number in its file name to count up from, e.g. "
                                   "Textures\\\\Water0001.blp.");
    std::string why;
    TextureSetEdit edit = AppendLoopFrames(session.Document(), session.ModelIndex(), session.Profile(), slot, layer,
                                           map, paths, args.Bool("wrap", true) ? 0x3u : 0u, ms, &why);
    return SetDone(session, slot, std::move(edit), why, "Texture loop",
                   "Added " + std::to_string(paths.size()) + " frame(s), " + paths.front() + " to " + paths.back() +
                       ", to the layer's texture loop.",
                   "Nothing was added.");
}

CommandResult MaterialTextureSetClear(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 slot = args.Handle(HandleKind::Material, "material");
    const u32 layer = static_cast<u32>(args.Number("layer", 0.0f));
    const u32 map = MapArg(args);
    if (!args.Ok())
        return args.Failed();
    TextureSetEdit edit =
        ClearTextureSet(session.Document(), session.ModelIndex(), session.Profile(), slot, layer, map);
    return SetDone(session, slot, std::move(edit), {}, "Remove texture set",
                   "The slot shows its one texture again: its texture keys are gone from every clip.",
                   "The slot has no texture set: nothing keys its texture.");
}

CommandResult MaterialTextureSetReplace(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 slot = args.Handle(HandleKind::Material, "material");
    const u32 layer = static_cast<u32>(args.Number("layer", 0.0f));
    const u32 map = MapArg(args);
    const u32 from = args.Handle(HandleKind::Texture, "from");
    const u32 to = args.Handle(HandleKind::Texture, "to");
    if (!args.Ok())
        return args.Failed();
    TextureSetEdit edit =
        ReplaceSetTexture(session.Document(), session.ModelIndex(), session.Profile(), slot, layer, map, from, to);
    return SetDone(session, slot, std::move(edit), {}, "Replace set texture",
                   "Every key of the slot's texture that named '" +
                       session.Handles().HandleOf(HandleKind::Texture, from) + "' names the other, and the slot's "
                       "own texture with them when that was it.",
                   "Nothing on that slot names that texture.");
}

CommandResult MaterialCopy(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 slot = args.Handle(HandleKind::Material, "material");
    if (!args.Ok())
        return args.Failed();
    MaterialAddEdit add = CopyMaterial(session.Document(), session.ModelIndex(), slot);
    if (add.empty())
        return CommandResult::Fail("The material could not be copied.");
    const u32 copy = add.slot;
    session.Commit(std::move(add));
    CommandResult result;
    result.data = MaterialSummary(session, copy);
    result.text = "Copied the material as '" + session.Handles().HandleOf(HandleKind::Material, copy) +
                  "', its keys with it.";
    return result;
}

CommandResult MaterialAddToProfile(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 slot = args.Handle(HandleKind::Material, "material");
    const wem::ProfileId profile = args.Enum("profile",
                                             {{"wc3_reforged", wem::ProfileId::Wc3Reforged},
                                              {"wc3_definitive", wem::ProfileId::Wc3Definitive},
                                              {"wc3_classic", wem::ProfileId::Wc3Classic},
                                              {"sc2", wem::ProfileId::Sc2},
                                              {"heroes", wem::ProfileId::Heroes}},
                                             session.Profile());
    if (!args.Ok())
        return args.Failed();
    MaterialBindEdit bind = AddMaterialToProfile(session.Document(), session.ModelIndex(), slot, profile);
    if (bind.empty())
        return CommandResult::Fail("Refused: the document does not carry that profile, the material is bound there "
                                   "already, or no other profile gives it a colour map to start from.");
    session.Commit(std::move(bind));
    CommandResult result;
    result.text = "The material has a block in " + std::string(wem::ToString(profile)) + " now, over its colour map.";
    return result;
}

CommandResult TextureCopy(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 texture = args.Handle(HandleKind::Texture, "texture");
    if (!args.Ok())
        return args.Failed();
    TextureAddEdit add = CopyTexture(session.Document(), texture);
    if (add.empty())
        return CommandResult::Fail("The texture could not be copied.");
    const u32 copy = add.texture;
    session.Commit(std::move(add));
    CommandResult result;
    result.text = "Copied the texture as '" + session.Handles().HandleOf(HandleKind::Texture, copy) + "'.";
    result.data.set("handle", Str(session.Handles().HandleOf(HandleKind::Texture, copy)));
    return result;
}

CommandResult TextureRemove(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const std::vector<u32> textures = args.Handles(HandleKind::Texture, "textures");
    const std::optional<u32> replacement = args.OptionalHandle(HandleKind::Texture, "replacement");
    if (!args.Ok())
        return args.Failed();
    json::Value removed = HandleList(session, HandleKind::Texture, textures);
    std::string why;
    TextureRemoveEdit edit =
        RemoveTextures(session.Document(), textures, replacement.value_or(wem::kInvalidIndex), &why);
    if (edit.empty())
        return CommandResult::Fail("Refused: " + (why.empty() ? std::string("nothing to remove") : why) +
                                   ". A texture something reads needs a replacement.");
    session.Commit(std::move(edit));
    CommandResult result;
    result.text = "Removed " + std::to_string(textures.size()) + " texture(s); what read them reads the replacement.";
    result.data.set("removed", std::move(removed));
    return result;
}

} // namespace

void RegisterMaterialCommands(CommandRegistry& r) {
    r.Add("texture_add", "Add a texture by its game path (e.g. Textures\\\\Footman.blp); returns its handle.",
          R"({"type":"object","properties":{"path":{"type":"string"},
            "replaceable":{"type":"integer","minimum":0,"maximum":100,"description":"1 team colour, 2 team glow."},
            "wrap":{"type":"boolean","default":true,"description":"Repeat past the 0-1 square; false clamps."}},
            "required":["path"],"additionalProperties":false})",
          {false, false, true, false}, TextureAdd);
    r.Add("material_add", "Add a material over a texture, in every Warcraft III, StarCraft II or Heroes profile "
                          "the document carries; on a StarCraft II or Heroes model, kind makes one of the Art "
                          "Tools' other material types, in those profiles alone.",
          R"({"type":"object","properties":{"texture":{"type":"string",
              "description":"Required for a standard material (its diffuse); a displacement's normal map, a splat terrain bake's diffuse or a lens flare's atlas."},
            "kind":{"type":"string","enum":["standard","displacement","composite","terrain","creep","volume","volume_noise",
              "splat_terrain_bake","reflection","lens_flare"],"default":"standard"},
            "sections":{"description":"A composite's materials, a handle or a list: each drawn at full opacity, in order."}},
            "additionalProperties":false})",
          {}, MaterialAdd);
    r.Add("material_assign", "Make meshes wear a material, every section of each; with profile, in that profile "
                             "alone, by a material of their own where the profiles differ.",
          R"({"type":"object","properties":{"material":{"type":"string"},
            "meshes":{"description":"A mesh handle or a list."},
            "profile":{"type":"string","enum":["wc3_reforged","wc3_definitive","wc3_classic","sc2","heroes","generic"],
              "description":"Only what this profile draws; the others keep what the meshes wore."}},
            "required":["material","meshes"],"additionalProperties":false})",
          {false, false, true, false}, MaterialAssign);
    r.Add("material_layer", "Set a material layer's texture, filter mode, alpha, two-sided, unshaded or unfogged.",
          R"({"type":"object","properties":{"material":{"type":"string"},
            "layer":{"type":"integer","minimum":0,"maximum":15,"default":0},
            "texture":{"type":"string"},
            "filter_mode":{"type":"string","enum":["none","transparent","blend","additive","add_alpha","modulate",
                           "modulate_2x"]},
            "alpha":{"type":"number","minimum":0,"maximum":1},
            "two_sided":{"type":"boolean"},"unshaded":{"type":"boolean"},"unfogged":{"type":"boolean"}},
            "required":["material"],"additionalProperties":false})",
          {false, false, true, false}, MaterialLayer);
    r.Add("material_rename", "Rename a material.",
          R"({"type":"object","properties":{"material":{"type":"string"},"name":{"type":"string","minLength":1}},
            "required":["material","name"],"additionalProperties":false})",
          {false, false, true, false}, MaterialRename);
    r.Add("material_remove", "Remove materials; the meshes that wore them take the replacement.",
          R"({"type":"object","properties":{"materials":{"description":"A material handle or a list."},
            "replacement":{"type":"string"}},"required":["materials"],"additionalProperties":false})",
          {false, true, false, false}, MaterialRemove);

    // The layer stack, shaders, copies and profiles (MCP_NEXT_PLAN.md 5.5).
    const std::string material = R"("material":{"type":"string"})";
    const std::string layer = R"("layer":{"type":"integer","minimum":0,"maximum":15})";
    const std::string layers =
        layer + R"(,"layers":{"type":"array","minItems":1,"maxItems":16,"items":{"type":"integer","minimum":0,"maximum":15}})";
    r.Add("material_layer_add", "Add a layer after another (the last by default), over the same colour map at Blend.",
          R"({"type":"object","properties":{)" + material +
              R"(,"after":{"type":"integer","minimum":0,"maximum":15}},"required":["material"],"additionalProperties":false})",
          {}, [](CommandContext& c, const json::Value& j) { return LayerStack(c, j, 0); });
    r.Add("material_layer_duplicate", "Duplicate a layer, or each of several, the copy right after it.",
          R"({"type":"object","properties":{)" + material + "," + layers +
              R"(},"required":["material"],"additionalProperties":false})",
          {}, [](CommandContext& c, const json::Value& j) { return LayerStack(c, j, 1); });
    r.Add("material_layer_copy", "Copy a material's layers onto the layers' clipboard, with the textures they draw but "
                                 "not what animates them. A Warcraft III material's by number, all of them when absent; "
                                 "a StarCraft II material's by its slot. The model does not change.",
          R"({"type":"object","properties":{)" + material +
              R"(,"layers":{"type":"array","items":{"type":"integer","minimum":0,"maximum":15}},
              "slot":{"type":"string","default":"diffuse"}},"required":["material"],"additionalProperties":false})",
          {true, false, true, false}, LayerCopy);
    r.Add("material_layer_paste", "Paste the clipboard's layers into a material of this document or another one: after "
                                  "a layer (the last by default) of a Warcraft III material, or in place of a slot's "
                                  "of a StarCraft II one.",
          R"({"type":"object","properties":{)" + material +
              R"(,"after":{"type":"integer","minimum":0,"maximum":15},
              "slot":{"type":"string","default":"diffuse"}},"required":["material"],"additionalProperties":false})",
          {}, LayerPaste);
    r.Add("material_layer_remove", "Remove a layer or several; a material keeps its last one.",
          R"({"type":"object","properties":{)" + material + "," + layers +
              R"(},"required":["material"],"additionalProperties":false})",
          {.destructive = true}, [](CommandContext& c, const json::Value& j) { return LayerStack(c, j, 2); });
    r.Add("material_layer_move", "Move a layer, or several together, up (drawn earlier) or down, or to before "
                                 "another; the keys go with them.",
          R"({"type":"object","properties":{)" + material + "," + layers +
              R"(,"direction":{"type":"string","enum":["up","down"],"default":"up"},
              "before":{"type":"integer","minimum":0,"maximum":16}},"required":["material"],"additionalProperties":false})",
          {}, [](CommandContext& c, const json::Value& j) { return LayerStack(c, j, 3); });
    r.Add("material_shader", "Set a layer's shader: sd, hd (six slots), sd_on_hd or crystal (Reforged only).",
          R"({"type":"object","properties":{)" + material + "," + layer +
              R"(,"shader":{"type":"string","enum":["sd","hd","sd_on_hd","crystal"]}},"required":["material","shader"],"additionalProperties":false})",
          {.idempotent = true}, MaterialShader);
    r.Add("material_stock_slot", "Point an HD layer's slot at the stock texture (a flat normal, a neutral ORM, ...).",
          R"({"type":"object","properties":{)" + material + "," + layer +
              R"(,"slot":{"type":"string","enum":["diffuse","normal","orm","emissive","team"]}},"required":["material","slot"],"additionalProperties":false})",
          {.idempotent = true}, MaterialStockSlot);
    r.Add("material_texture_animation", "Give a layer a texture animation, unkeyed: track_edit keys its UV channels.",
          R"({"type":"object","properties":{)" + material + "," + layer +
              R"(},"required":["material"],"additionalProperties":false})",
          {}, MaterialTextureAnimation);
    r.Add("material_fresnel",
          "Give a Reforged layer a fresnel to key where its static strength is zero: track_edit keys its colour, "
          "opacity and team colour.",
          R"({"type":"object","properties":{)" + material + "," + layer +
              R"(},"required":["material"],"additionalProperties":false})",
          {}, MaterialFresnel);
    // A layer's texture set (EDIT_MODE_MATERIALS_DESIGN.md §7.6), one per slot of an HD layer.
    const std::string map =
        R"("slot":{"type":"string","enum":["diffuse","normal","orm","emissive","team"],"default":"diffuse",
            "description":"Which of an HD or Crystal layer's textures; any layer has diffuse, its colour map."})";
    r.Add("material_texture_loop",
          "Make a layer's texture a looping set: frames shown in order on a global loop of their own, under every "
          "animation (water, fire). A keyed set's keys go first.",
          R"({"type":"object","properties":{)" + material + "," + layer + "," + map +
              R"(,"frames":{"type":"array","minItems":1,"maxItems":512,"items":{"type":"object","properties":{
                "texture":{"type":"string"},"ms":{"type":"integer","minimum":1,"maximum":600000}},
                "required":["texture"],"additionalProperties":false},
                "description":"In order; a texture may show more than once."},
              "ms":{"type":"integer","minimum":1,"maximum":600000,"default":100,
                "description":"How long a frame without its own ms shows."}},
              "required":["material","frames"],"additionalProperties":false})",
          {.idempotent = true}, MaterialTextureLoop);
    r.Add("material_texture_loop_numbered",
          "Append frames to a layer's texture loop over a numbered run of files counting up from the first, by "
          "the last number in its name (Water0001.blp, Water0002.blp, ... or Water_0001_Normal.tif, ...); textures "
          "the document lacks are added.",
          R"({"type":"object","properties":{)" + material + "," + layer + "," + map +
              R"(,"first":{"type":"string","minLength":1,"description":"The first file's game path."},
              "count":{"type":"integer","minimum":1,"maximum":512},
              "ms":{"type":"integer","minimum":1,"maximum":600000,"default":100},
              "wrap":{"type":"boolean","default":true,"description":"For a texture this adds; false clamps."}},
              "required":["material","first","count"],"additionalProperties":false})",
          {}, MaterialTextureLoopNumbered);
    r.Add("material_texture_set_clear",
          "Back to one texture: remove a layer slot's texture keys from every clip, and its loop when nothing else "
          "runs on it.",
          R"({"type":"object","properties":{)" + material + "," + layer + "," + map +
              R"(},"required":["material"],"additionalProperties":false})",
          {.destructive = true, .idempotent = true}, MaterialTextureSetClear);
    r.Add("material_texture_set_replace",
          "Point every key of a layer slot's texture set that names one texture at another, and the slot's own "
          "texture when it is that one.",
          R"({"type":"object","properties":{)" + material + "," + layer + "," + map +
              R"(,"from":{"type":"string"},"to":{"type":"string"}},
              "required":["material","from","to"],"additionalProperties":false})",
          {.idempotent = true}, MaterialTextureSetReplace);
    r.Add("material_copy", "Copy a material, its blocks in every profile and their keys, as '<name> copy'.",
          R"({"type":"object","properties":{)" + material + R"(},"required":["material"],"additionalProperties":false})",
          {}, MaterialCopy);
    r.Add("material_add_to_profile", "Give a material a block in a profile that does not bind it yet.",
          R"({"type":"object","properties":{)" + material +
              R"(,"profile":{"type":"string","enum":["wc3_reforged","wc3_definitive","wc3_classic","sc2","heroes"]}},"required":["material","profile"],"additionalProperties":false})",
          {}, MaterialAddToProfile);
    // StarCraft II and Heroes (EDIT_MODE_SC2_PROFILE_PLAN.md S4.12).
    r.Add("material_m3", "Set a StarCraft II or Heroes material's fields: a Standard's blend, class, priority, "
                         "specular, alpha test and flags; a Displacement's priority and strength; a Composite's "
                         "priority; a Volume's blend (blend, add or mod), falloff type, density, alpha test and "
                         "shadows; a Volume Noise's density, near plane, falloff, alpha test, shadows, draw order and "
                         "noise; a Creep's creep_on_low; a Reflection's strengths, offset, blur and switches; a Lens "
                         "flare's atlas grid, fade, tracks and sprites.",
          R"({"type":"object","properties":{)" + material +
              R"(,"blend":{"type":"string","enum":["opaque","blend","add","blend_add","mod","mod_2x"]},
              "class":{"type":"string","enum":["unit","building","doodad","fx"]},
              "priority":{"type":"integer"},"specular":{"type":"number","minimum":0},
              "alpha_test":{"type":"integer","minimum":0,"maximum":255},
              "two_sided":{"type":"boolean"},"unshaded":{"type":"boolean"},"unfogged":{"type":"boolean"},
              "no_shadows_cast":{"type":"boolean"},"geometry_visible":{"type":"boolean"},
              "strength":{"type":"number","description":"Displacement: how far it distorts; negative reverses it."},
              "density":{"type":"number","minimum":0},
              "falloff_type":{"type":"string","enum":["linear","exponential"]},
              "cast_shadows":{"type":"boolean"},
              "near_plane":{"type":"number","minimum":0},"falloff":{"type":"number","minimum":0},
              "noise_frequency":{"type":"number","minimum":0,"maximum":1},
              "noise_amplitude":{"type":"number","minimum":0,"maximum":1},
              "draw_before_transparency":{"type":"boolean"},
              "noise_translation":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},
              "noise_rotation":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3,
                "description":"Degrees."},
              "noise_scale":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},
              "noise_scroll":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},
              "creep_on_low":{"type":"boolean"},
              "reflection_strength":{"type":"number"},"reflection_offset":{"type":"number",
                "description":"Reflection: moves the mirror plane along its normal."},
              "displacement_strength":{"type":"number","description":"Reflection: how far the normal map bends it."},
              "blur_angle":{"type":"number","minimum":0.1,"maximum":89.99},
              "blur_distance":{"type":"number","minimum":0,"maximum":10},
              "displacement":{"type":"boolean","description":"Reflection: the normal map bends it."},
              "strength_map":{"type":"boolean","description":"Reflection: the strength map's alpha scales it."},
              "blur":{"type":"boolean"},"blur_mask":{"type":"boolean"},"transparent_pass":{"type":"boolean"},
              "frames_x":{"type":"integer","minimum":1,"maximum":8},"frames_y":{"type":"integer","minimum":1,"maximum":8},
              "distance_fade":{"type":"number","minimum":0},"hdr_scale":{"type":"number","minimum":0},
              "intensity":{"type":"number","minimum":0},"size_scale":{"type":"number","minimum":0},
              "colour_tint":{"type":"array","items":{"type":"number","minimum":0,"maximum":1},"minItems":3,"maxItems":4},
              "library":{"type":"string"},
              "sprites":{"type":"array","maxItems":8,
                "description":"Lens flare: every sprite, replacing them; a field left out takes the Art Tools' default.",
                "items":{"type":"object","properties":{
                  "frame":{"type":"integer","minimum":0,"maximum":128},
                  "position":{"type":"number","minimum":-5,"maximum":5,
                    "description":"1 on the light, 0 the screen centre, -1 opposite."},
                  "colour":{"type":"array","items":{"type":"number","minimum":0,"maximum":1},"minItems":3,"maxItems":3},
                  "alpha":{"type":"number","minimum":0,"maximum":1},
                  "size":{"type":"array","items":{"type":"number","minimum":0},"minItems":2,"maxItems":2},
                  "scale":{"type":"array","items":{"type":"number","minimum":0},"minItems":2,"maxItems":2},
                  "face_center":{"type":"boolean"},
                  "fade_in":{"type":"array","items":{"type":"number","minimum":0,"maximum":1},"minItems":2,"maxItems":2},
                  "fade_out":{"type":"array","items":{"type":"number","minimum":0,"maximum":1},"minItems":2,"maxItems":2},
                  "offset_angle":{"type":"number","minimum":0,"maximum":360},
                  "offset_distance":{"type":"number","minimum":0,"maximum":10}},
                  "additionalProperties":false}}},
              "required":["material"],"additionalProperties":false})",
          {.idempotent = true}, MaterialM3);
    r.Add("material_m3_layer", "Fill, set or clear one of a StarCraft II or Heroes material's layer slots (a "
                               "Standard's eighteen; a Displacement's normal and strength; a Terrain's or Creep's "
                               "mask; a Volume's colour; a Volume Noise's colour, noise1 and noise2; a Splat terrain "
                               "bake's diffuse, normal and specular; a Reflection's normal, strength and blur_mask; a "
                               "Lens flare's atlas and dirty_lens): its source (a texture, the game's Perlin noise, "
                               "which only a Volume Noise's noise1 and noise2 take, or one constant colour as the Art "
                               "Tools' SC2 Color), colour, noise amplitude and frequency, "
                               "texture, alpha, RGB multiply and add, and UV offset, tiling and angle (degrees).",
          R"({"type":"object","properties":{)" + material +
              R"(,"slot":{"type":"string","enum":["diffuse","decal","specular","gloss","emissive","emissive2",
                "environment","environment_mask","alpha_mask","alpha_mask2","normal","height","lightmap","ao",
                "normal_blend_mask","normal_blend_mask2","normal_blend","normal_blend2","strength","mask","colour",
                "noise1","noise2","blur_mask","atlas","dirty_lens"],
                "default":"diffuse"},
              "texture":{"type":"string"},"clear":{"type":"boolean","default":false},
              "source":{"type":"string","enum":["texture","colour","noise"]},
              "colour":{"type":"array","items":{"type":"number","minimum":0,"maximum":1},"minItems":4,"maxItems":4},
              "noise_amplitude":{"type":"number","minimum":0,"maximum":1},
              "noise_frequency":{"type":"number","minimum":0,"maximum":1},
              "alpha":{"type":"number","minimum":0,"maximum":1},"rgb_multiply":{"type":"number"},
              "rgb_add":{"type":"number"},"offset_u":{"type":"number"},"offset_v":{"type":"number"},
              "tiling_u":{"type":"number"},"tiling_v":{"type":"number"},"angle":{"type":"number"}},
              "required":["material"],"additionalProperties":false})",
          {.idempotent = true}, MaterialM3Layer);
    r.Add("material_convert_madd", "Replace a Heroes MADD material with the Standard material it is drawn as.",
          R"({"type":"object","properties":{)" + material + R"(},"required":["material"],"additionalProperties":false})",
          {}, MaterialConvertMadd);
    r.Add("texture_copy", "Copy a texture entry (path, team colour, wrap) as a new one.",
          R"({"type":"object","properties":{"texture":{"type":"string"}},"required":["texture"],"additionalProperties":false})",
          {}, TextureCopy);
    r.Add("texture_remove",
          "Remove textures; every layer, emitter and flipbook key that read one reads the replacement.",
          R"({"type":"object","properties":{"textures":{"description":"A texture handle or a list."},
            "replacement":{"type":"string"}},"required":["textures"],"additionalProperties":false})",
          {.destructive = true}, TextureRemove);
}

} // namespace whiteout::flakes::edit::commands
