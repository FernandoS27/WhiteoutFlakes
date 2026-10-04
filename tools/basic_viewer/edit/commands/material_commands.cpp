// Materials and textures as commands (MCP_SERVER_PLAN.md M1.5), over the edits
// the Materials workspace commits. A layer is edited through the native block
// of the profile the session edits, as the material form does.

#include "edit/commands/command_args.h"

#include "edit/material_edits.h"

#include <whiteout/models/wem/native/mdx_native.h>

#include <algorithm>

namespace whiteout::flakes::edit::commands {

namespace {

namespace native = ::whiteout::models::wem::native;

u32 Bound(const wem::Model& model, wem::ProfileId profile, u32 slot) {
    const wem::ProfileMaterialSet* set = model.setFor(profile);
    if (!set || slot >= set->slotBindings.size() || set->slotBindings[slot].byLook.empty())
        return wem::kInvalidIndex;
    return set->slotBindings[slot].byLook[0];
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
            const u32 texture = layer.isHd && !layer.subTextures.empty() ? layer.subTextures[0].textureId : layer.textureId;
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

CommandResult MaterialAdd(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 texture = args.Handle(HandleKind::Texture, "texture");
    if (!args.Ok())
        return CommandResult::Fail(args.Error() + " texture_add adds one first.");
    MaterialAddEdit add = AddMaterial(session.Document(), session.ModelIndex(), texture);
    if (add.empty())
        return CommandResult::Fail("The material could not be made over that texture.");
    const u32 slot = add.slot;
    session.Commit(std::move(add));
    CommandResult result;
    result.data = MaterialSummary(session, slot);
    result.text = "Added material '" + session.Handles().HandleOf(HandleKind::Material, slot) + "' over '" +
                  session.Handles().HandleOf(HandleKind::Texture, texture) + "'.";
    return result;
}

CommandResult MaterialAssign(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const u32 slot = args.Handle(HandleKind::Material, "material");
    const std::vector<u32> meshes = args.Handles(HandleKind::Mesh, "meshes");
    if (!args.Ok())
        return args.Failed();
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    std::vector<SectionRef> sections;
    for (const u32 mesh : meshes)
        for (u32 s = 0; s < model.meshes[mesh].sections.size(); ++s)
            sections.push_back({mesh, s});
    SectionMaterialEdit edit = SetSectionMaterials(session.Document(), session.ModelIndex(), sections, slot);
    CommandResult result;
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
    if (texture) {
        if (layer.isHd && !layer.subTextures.empty())
            layer.subTextures[0].textureId = *texture;
        else
            layer.textureId = *texture;
    }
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

} // namespace

void RegisterMaterialCommands(CommandRegistry& r) {
    r.Add("texture_add", "Add a texture by its game path (e.g. Textures\\\\Footman.blp); returns its handle.",
          R"({"type":"object","properties":{"path":{"type":"string"},
            "replaceable":{"type":"integer","minimum":0,"maximum":100,"description":"1 team colour, 2 team glow."},
            "wrap":{"type":"boolean","default":true,"description":"Repeat past the 0-1 square; false clamps."}},
            "required":["path"],"additionalProperties":false})",
          {false, false, true, false}, TextureAdd);
    r.Add("material_add", "Add a material over a texture, in every Warcraft III profile the document carries.",
          R"({"type":"object","properties":{"texture":{"type":"string"}},
            "required":["texture"],"additionalProperties":false})",
          {}, MaterialAdd);
    r.Add("material_assign", "Make meshes wear a material, every section of each.",
          R"({"type":"object","properties":{"material":{"type":"string"},
            "meshes":{"description":"A mesh handle or a list."}},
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
}

} // namespace whiteout::flakes::edit::commands
