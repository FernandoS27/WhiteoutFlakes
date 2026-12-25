#include "export/mdx_save.h"
#include "export/pose_stage_physics.h"

#include "export/lod_simplify.h"

#include "export/export_common.h"
#include "export/export_texture_set.h"
#include "export/texture_codec.h"
#include "export/texture_io.h"
#include "io/mdx_model_adapter.h"
#include "io/wem/wem_export.h"
#include "io/wem/wem_import.h"
#include "renderer/model/model_instance.h"
#include "renderer/model/model_template.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"
#include "string_util.h"
#include "whiteout/flakes/content_provider.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <whiteout/models/mdx/mdx.h>
#include <whiteout/textures/texture.h>

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <optional>
#include <span>
#include <system_error>
#include <vector>

namespace whiteout::flakes {

namespace model = renderer::model;
namespace wem = ::whiteout::models::wem;

namespace {

// Writes the model's file-backed textures into `targetDir`, preserving each
// texture's relative path. Warcraft III's own are left out, and keep the name
// the model gives them: the game has them already. A non-empty `formatExt`
// converts each texture to that format and rewrites the model's texture path
// to match (so the saved model references the exported files); "" keeps the
// referenced format (verbatim copy when the source bytes already match, else
// re-encoded to it — e.g. Reforged serves .dds for a .blp path). A classic
// model gets `.blp` in place of any format classic does not read, asked for or
// kept. Textures already present at the target are left untouched. `model` is
// mutated (path rewrites); the caller writes it after.
TextureExportCounters ExportModelTextures(renderer::RenderService& service, whiteout::mdx::Model& model,
                                          const std::filesystem::path& targetDir,
                                          const std::string& formatExt) {
    namespace fs = std::filesystem;
    TextureExportCounters st;
    io::IContentProvider* provider = service.Scene().ActiveContentProvider();

    for (auto& tex : model.textures) {
        // replaceableId != 0 → runtime team-color/glow/tileset, no source file.
        if (tex.replaceableId != 0 || tex.fileName.empty())
            continue;
        if (provider && provider->IsGameFile(ProductId::Wc3, tex.fileName)) {
            st.inGame++;
            continue;
        }

        const std::string origName = tex.fileName; // capture before any rewrite

        std::string relStr = origName;
        std::replace(relStr.begin(), relStr.end(), '\\', '/');
        const fs::path relPath(io::FsPathFromUtf8(relStr));
        const std::string srcExt = tools::ToLowerAscii(io::PathToUtf8(relPath.extension()));
        std::string targetExt = formatExt.empty() ? srcExt : formatExt;
        if (IsClassicMdx(model) && !IsClassicTextureExtension(targetExt))
            targetExt = ".blp";

        fs::path outRel = relPath;
        outRel.replace_extension(targetExt);
        const fs::path outFile = targetDir / outRel;

        // Point the saved model at the exported file when the format changed
        // (WC3 texture paths use backslashes).
        if (targetExt != srcExt) {
            std::string nn = origName;
            if (!srcExt.empty())
                nn.resize(nn.size() - srcExt.size());
            tex.fileName = nn + targetExt;
        }

        std::error_code ec;
        if (fs::exists(outFile, ec)) {
            st.skipped++;
            continue;
        }
        if (!provider) {
            st.failed++;
            continue;
        }

        std::string actualExt;
        std::optional<std::vector<u8>> bytes = provider->ReadFile(origName, &actualExt);
        if (!bytes || bytes->empty()) {
            std::fprintf(stderr, "[viewer] Export: source texture not found: %s\n",
                         origName.c_str());
            st.failed++;
            continue;
        }
        actualExt = tools::ToLowerAscii(actualExt);

        std::vector<u8> outBytes;
        if (targetExt == actualExt) {
            outBytes = std::move(*bytes);
        } else {
            const TextureDecode decoded = DecodeTexture(*bytes, actualExt);
            EncodedTexture encoded = decoded.texture ? EncodeWarcraftTextureAs(*decoded.texture, targetExt)
                                                     : EncodedTexture{{}, decoded.problem};
            if (!encoded) {
                std::fprintf(stderr, "[viewer] Export: convert failed %s -> %s\n", origName.c_str(),
                             targetExt.c_str());
                st.failed++;
                continue;
            }
            outBytes = std::move(encoded.bytes);
        }

        if (!WriteFileCreatingDirs(outFile, outBytes)) {
            st.failed++;
            continue;
        }
        st.exported++;
    }
    return st;
}

// The half both writes share: the textures beside the file, then the file.
// `model` is taken by value because exporting the textures rewrites its paths,
// and neither caller's model is theirs to change — one belongs to the live
// template, the other to a conversion result the caller still reports on.
// A null service is a write of the model alone: nothing resolves a texture.
bool WriteMdxModel(renderer::RenderService* service, whiteout::mdx::Model model,
                   const std::string& outPath, whiteout::mdx::MdlFormat dialect,
                   bool exportTextures, const std::string& formatExt) {
    if (exportTextures && service != nullptr) {
        const TextureExportCounters st = ExportModelTextures(
            *service, model, io::FsPathFromUtf8(outPath).parent_path(), formatExt);
        std::printf("[viewer] Textures: %d exported, %d skipped, %d failed, %d the game's own\n",
                    st.exported, st.skipped, st.failed, st.inGame);
    }
    SpellClassicPaths(model);
    try {
        // The writer makes the model one Warcraft III loads before it writes
        // it. For a conversion that is done and said already; for a model
        // saved as it was read, this is where a file another tool wrote with
        // a keyless event or ids out of order is repaired, and where it says.
        whiteout::mdx::Writer writer;
        writer.write(outPath, model, dialect);
        for (const whiteout::mdx::LoadFinding& finding : writer.lastReport().findings)
            std::printf("[viewer] %s: %s\n", finding.repaired ? "Repaired" : "Warning",
                        whiteout::mdx::describe(finding).c_str());
    } catch (const std::exception& e) {
        std::fprintf(stderr, "[viewer] Save As FAILED '%s': %s\n", outPath.c_str(), e.what());
        return false;
    }
    std::printf("[viewer] Saved model: %s\n", outPath.c_str());
    return true;
}

} // namespace

bool SaveModelAsMdx(renderer::RenderService& service, model::Actor* focus, const std::filesystem::path& modelPath,
                    const std::string& outPath, whiteout::mdx::MdlFormat dialect, bool exportTextures,
                    const std::string& formatExt) {
    // The active document's actor holds a strong ref to its template — the most
    // reliable source. Fall back to the (weak) path-keyed cache if there's no
    // focused actor.
    std::shared_ptr<model::ModelTemplate> tmpl;
    if (focus)
        tmpl = focus->sourceTemplate;
    if (!tmpl || !tmpl->adapter)
        tmpl = service.Scene().Templates().Lookup(io::PathToUtf8(modelPath));

    // Save As writes an MDX/MDL through whiteout::mdx::Writer, so it needs the
    // parsed MDX model and not a format-neutral snapshot. Refuse a non-MDX
    // source rather than writing something that is not the model the user is
    // looking at.
    const auto* mdxAdapter =
        tmpl ? dynamic_cast<const io::MdxModelAdapter*>(tmpl->adapter.get()) : nullptr;
    if (!mdxAdapter && focus) {
        // No template at all: the actor was spawned from a live source. A
        // document the viewer holds goes through SaveDocumentAsMdx instead and
        // never reaches here; what is left is a live source with no document
        // behind it, and its model is the only thing there is to write.
        mdxAdapter = dynamic_cast<const io::MdxModelAdapter*>(focus->animation.Source().get());
    }
    if (!mdxAdapter) {
        std::fprintf(stderr, "[viewer] Save As: this model is not MDX; nothing to write\n");
        return false;
    }
    // Copied by the callee, so the texture-path rewrites during export don't
    // touch the live template.
    return WriteMdxModel(&service, mdxAdapter->SourceModel(), outPath, dialect, exportTextures,
                         formatExt);
}

// SaveModelAsMdx's twin for a model the viewer holds as a DOCUMENT rather than
// as a parsed file. Not "the same write with a hop in front": the model on
// screen was built for the view — a Reforged session can show the classic skin
// (`skinAs`), and a texture addressed by id is named `#<id>` — so
// `ConvertWemToMdx` converts the document again, at `MdxVersionForWemProfile`.
bool SaveDocumentAsMdx(renderer::RenderService* service, const wem::Document& document,
                       wem::ProfileId profile, const std::string& outPath,
                       whiteout::mdx::MdlFormat dialect, bool exportTextures,
                       const std::string& formatExt, u32 skinProfile,
                       std::optional<bool> generateLods, std::optional<f32> reduceKeysPercent) {
    io::MdxExportOptions options;
    options.profile = profile;
    options.skinProfile = skinProfile;
    options.reduceKeys = ExportKeyReduction(reduceKeysPercent);
    // The ladder (EDIT_MODE_MODELLING_DESIGN.md §8.3): the model's own
    // setting, with `--save-mdx-lods` turning generation on or off over it.
    options.simplifyLod = MakeLodSimplifier();
    if (generateLods && !document.models.empty()) {
        wem::LodExport lods = document.models.front().lodExport;
        lods.generate = *generateLods;
        options.lodExport = lods;
    }

    // A ragdoll stage bakes through the host's physics, run afresh for the
    // export rather than from wherever the preview left it.
    StagePhysics bakePhysics;
    const wem::StageHooks bakeHooks = bakePhysics.Hooks();
    options.stageHooks = &bakeHooks;
    io::MdxExportResult converted = io::ConvertWemToMdx(document, options);
    if (!converted.diagnostics.empty())
        std::fprintf(stderr, "[viewer] Save As: %zu conversion diagnostic(s)\n%s",
                     converted.diagnostics.size(),
                     io::DescribeWemDiagnostics(converted.diagnostics).c_str());
    if (!converted.ok()) {
        std::fprintf(stderr, "[viewer] Save As FAILED '%s': %s\n", outPath.c_str(),
                     converted.error.c_str());
        return false;
    }
    std::printf("[viewer] Save As: %s, MDX v%u\n", wem::Profile(profile).displayName,
                converted.model->version);
    if (!converted.lods.line.empty())
        std::printf("[viewer] Save As: levels of detail: %s\n", converted.lods.line.c_str());
    if (converted.keys)
        std::printf("[viewer] Save As: keys: %s\n", io::DescribeKeyReduction(*converted.keys).c_str());
    // `toMdx` writes an entry per document texture, read or not. This write
    // names its textures by path, so the unread ones can go before it.
    PruneMdxTextures(*converted.model, MdxTexturesUsed(*converted.model));
    return WriteMdxModel(service, std::move(*converted.model), outPath, dialect, exportTextures,
                         formatExt);
}

// There's no editable model behind an effect — the viewer just plays it — so
// "save" writes the source bytes out verbatim. Only the on-disk case can be a
// plain copy; the rest is read back through the provider the effect loaded with.
bool SaveEffectCopy(renderer::RenderService& service, const std::filesystem::path& modelPath,
                    const std::string& outPath) {
    const std::filesystem::path& src = modelPath;

    std::error_code ec;
    if (std::filesystem::exists(src, ec) && !ec) {
        std::filesystem::copy_file(src, io::FsPathFromUtf8(outPath),
                                   std::filesystem::copy_options::overwrite_existing, ec);
        if (!ec) {
            std::printf("[viewer] Saved effect: %s\n", outPath.c_str());
            return true;
        }
    }

    const std::string rel = io::PathToUtf8(src);
    std::optional<std::vector<u8>> bytes;
    if (io::IContentProvider* provider = service.Scene().ActiveContentProvider())
        bytes = provider->ReadFile(rel);
    if (!bytes) {
        std::fprintf(stderr, "[viewer] Save As FAILED: cannot read effect '%s'\n", rel.c_str());
        return false;
    }

    std::ofstream out(io::FsPathFromUtf8(outPath), std::ios::binary);
    if (out)
        out.write(reinterpret_cast<const char*>(bytes->data()),
                  static_cast<std::streamsize>(bytes->size()));
    if (!out) {
        std::fprintf(stderr, "[viewer] Save As FAILED: cannot write '%s'\n", outPath.c_str());
        return false;
    }
    std::printf("[viewer] Saved effect: %s (%zu bytes)\n", outPath.c_str(), bytes->size());
    return true;
}

} // namespace whiteout::flakes
