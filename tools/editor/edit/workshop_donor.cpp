#include "edit/workshop_donor.h"

#include "io/file_content_provider.h"
#include "io/file_resolver.h"

#include "io/mdx_model_adapter.h"
#include "io/wem/wem_export.h"
#include "io/wem/interchange_import.h"
#include "io/wem/wem_import.h"
#include "whiteout/flakes/content_provider.h"
#include "whiteout/flakes/content_ref.h"
#include "whiteout/flakes/util/path_utf8.h"

#if WDX_ENABLE_M2
#include "io/m2/m2_model_adapter.h"
#endif
#if WDX_ENABLE_M3
#include "io/m3/m3_model_adapter.h"
#include "renderer/profiles/sc2_heroes/sc2_model_catalog.h"
#endif
#if WDX_ENABLE_D3
#include "io/d3/d3_model_adapter.h"
#include "io/d3/d3_sno_cache.h"
#endif

#include <whiteout/models/mdx/parser.h>
#include <whiteout/models/wem/retarget.h>
#include <whiteout/models/wem/rigging/detect.h>

#include <cctype>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <optional>
#include <span>
#include <vector>

namespace whiteout::flakes::edit {

namespace {

std::string LowerExtension(const std::filesystem::path& file) {
    std::string ext = io::PathToUtf8(file.extension());
    for (char& c : ext)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return ext;
}

DonorModel Refused(const char* key, std::string detail = {}) {
    DonorModel out;
    out.refusal = key;
    out.detail = std::move(detail);
    return out;
}

/// The document's rigs detected, as every model entering the editor has them,
/// and the first model with nodes named; with @p needNodes, none is a refusal.
DonorModel Finish(wem::Document document, std::string name, bool needNodes, wem::RigConvention rig) {
    DonorModel out;
    // A donor's channels land on the target's, which mean an offset about a
    // pivot or a whole local by the target's rig: one of the other convention
    // is restated as the target's first, or its rest is not its bind.
    bool same = true;
    for (const wem::Model& model : document.models)
        same = same && model.nodes.rig == rig;
    if (!same) {
        const wem::ProfileId as =
            rig == wem::RigConvention::ExplicitBind ? wem::ProfileId::Sc2 : wem::ProfileId::Wc3Reforged;
        if (!wem::RetargetSkeleton(document, as).ok)
            return Refused("workshop.donor.failed", "the skeleton could not be restated as the model's rig");
    }
    for (wem::Model& model : document.models)
        wem::EnsureRig(model);
    out.model = 0;
    for (u32 m = 0; m < document.models.size(); ++m)
        if (document.models[m].nodes.size() > 0) {
            out.model = m;
            break;
        }
    if (document.models.empty() || (needNodes && document.models[out.model].nodes.size() == 0)) {
        out.refusal = document.models.empty() ? "workshop.donor.failed" : "workshop.donor.no_nodes";
        return out;
    }
    out.name = std::move(name);
    out.document = std::make_shared<const wem::Document>(std::move(document));
    return out;
}

/// The core both reads share: @p data, named @p path (a disk path or an
/// archive path), through the adapter its extension names. @p provider reads
/// what the model names beside itself.
DonorModel LoadDonorBytes(const std::string& path, std::span<const u8> data, io::IContentProvider* provider,
                          bool needNodes, wem::RigConvention rig,
                          std::optional<wem::ProfileId> m3Profile = std::nullopt,
                          renderer::profiles::sc2_heroes::Sc2ModelCatalog* catalog = nullptr) {
    const std::filesystem::path named = io::FsPathFromUtf8(path);
    const std::string name = io::PathToUtf8(named.stem());
    const std::string ext = LowerExtension(named);
    if (data.empty())
        return Refused("workshop.donor.unreadable");

    if (io::LooksLikeWem(data)) {
        std::shared_ptr<io::WemDocument> parsed = io::ParseWemDocument(data, name);
        if (!parsed)
            return Refused("workshop.donor.failed");
        return Finish(std::move(parsed->document), name, needNodes, rig);
    }

    const ContentRef ref = ContentRef::FromPath(path);
#if WDX_ENABLE_D3
    // The donor's own, and declared first so it outlives the adapter that
    // points at it: the scene's would be left on a provider that dies with
    // the pick, and cleared.
    io::D3SnoCache d3(provider);
#endif
    std::shared_ptr<renderer::model::IModelSource> source;
    if (ext == ".mdx" || ext == ".mdl") {
        mdx::Parser parser;
        mdx::Model model = parser.parse(data, ext == ".mdl" ? mdx::MDLXFormat::MDL : mdx::MDLXFormat::MDX);
        source = std::make_shared<io::MdxModelAdapter>(std::move(model), named.parent_path(), provider);
    }
#if WDX_ENABLE_M3
    else if (ext == ".m3") {
        auto m3 = io::M3ModelAdapter::Load(ref, data);
        // A hero's own `.m3` holds next to none of its animations: the game
        // reads them off its catalog entry, and so does the donor.
        if (m3 && catalog) {
            catalog->SetContentProvider(provider);
            catalog->Apply(*m3, ref);
        }
        source = std::move(m3);
    }
#endif
#if WDX_ENABLE_M2
    else if (ext == ".m2") {
        // Its `.skin` and `.anim` siblings come through the provider, every
        // animation read now: a donor is read for them.
        source = io::M2ModelAdapter::Load(ref, data, provider, /*lazyAnimations=*/false);
    }
#endif
#if WDX_ENABLE_D3
    else if (ext == ".acr" || ext == ".app") {
        if (io::D3GroupFor(ref, data) == io::d3n::Group::Actor)
            source = io::D3ModelAdapter::LoadActor(ref, data, d3, /*lazyClips=*/false);
        else
            source = io::D3ModelAdapter::LoadAppearance(ref, data, d3);
    }
#endif
    else {
        return Refused("workshop.donor.unknown");
    }
    if (!source || !io::CanExportModelToWem(*source))
        return Refused("workshop.donor.failed");

    io::WemExportOptions options;
    options.documentName = name;
    // Laid out as the model it gives to is, so its nodes go by the same names.
    options.m3ForEditing = true;
    options.m3Profile = m3Profile;
    io::WemExportResult exported = io::ExportModelToWem(*source, provider, options);
    if (!exported.ok())
        return Refused("workshop.donor.failed", exported.error);
    if (!exported.diagnostics.empty())
        std::fprintf(stderr, "[viewer] Workshop: %zu conversion diagnostic(s) reading %s\n",
                     exported.diagnostics.size(), name.c_str());
    return Finish(std::move(*exported.document), name, needNodes, rig);
}

} // namespace

DonorModel LoadDonorModel(const std::filesystem::path& file, io::IContentProvider* provider, bool needNodes,
                          wem::RigConvention rig) {
    // glTF reads its buffers beside itself, so it takes the path.
    if (io::LooksLikeGltfPath(file)) {
        std::shared_ptr<io::WemDocument> parsed = io::ParseGltfFile(file);
        if (!parsed)
            return Refused("workshop.donor.failed");
        return Finish(std::move(parsed->document), io::PathToUtf8(file.stem()), needNodes, rig);
    }
    // So do the DCC formats: an OBJ's materials are a second file.
    if (io::LooksLikeInterchangePath(file)) {
        std::shared_ptr<io::WemDocument> parsed = io::ParseInterchangeFile(file);
        if (!parsed)
            return Refused("workshop.donor.failed");
        return Finish(std::move(parsed->document), io::PathToUtf8(file.stem()), needNodes, rig);
    }
    std::ifstream in(file, std::ios::binary);
    if (!in)
        return Refused("workshop.donor.unreadable");
    const std::vector<u8> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return LoadDonorBytes(io::PathToUtf8(file), std::span<const u8>(bytes.data(), bytes.size()), provider,
                          needNodes, rig);
}

DonorModel LoadStorageDonor(const std::string& archivePath, io::IContentProvider& provider, bool needNodes,
                            wem::RigConvention rig, renderer::profiles::sc2_heroes::Sc2ModelCatalog* catalog) {
    const std::optional<std::vector<u8>> bytes = provider.ReadFile(archivePath);
    if (!bytes)
        return Refused("workshop.donor.unreadable");
    // Heroes and StarCraft II write one format at overlapping versions, so the
    // install's root says which game it is; a loose file keeps the version rule.
    std::optional<wem::ProfileId> game;
    if (const auto* files = dynamic_cast<const io::FileContentProvider*>(&provider);
        files != nullptr && files->Game() == ProductId::Sc2)
        if (const std::string root = files->RootOf(archivePath); !root.empty())
            game = files->IsHeroesRoot(root) ? wem::ProfileId::Heroes : wem::ProfileId::Sc2;
    return LoadDonorBytes(archivePath, std::span<const u8>(bytes->data(), bytes->size()), &provider, needNodes, rig,
                          game, catalog);
}

DonorModel DonorFromDocument(const wem::Document& document, std::string name, bool needNodes,
                             wem::RigConvention rig) {
    return Finish(document, std::move(name), needNodes, rig);
}

void RebaseDonorTextures(wem::Document& donor, const std::filesystem::path& donorFile,
                         const std::filesystem::path& hostFile) {
    const io::FileResolver theirs(donorFile.parent_path());
    const io::FileResolver ours(hostFile.empty() ? std::filesystem::path{} : hostFile.parent_path());
    for (wem::TextureRef& texture : donor.textures) {
        auto* key = std::get_if<wem::TexturePath>(&texture.key);
        const std::string named = key && !key->value.empty() ? key->value : texture.path;
        if (named.empty() || !ours.ResolveTexture(named).empty())
            continue;
        const std::filesystem::path found = theirs.ResolveTexture(named);
        if (found.empty())
            continue;
        std::error_code error;
        std::filesystem::path rebased;
        if (!hostFile.empty())
            rebased = std::filesystem::relative(found, hostFile.parent_path(), error);
        if (error || rebased.empty())
            rebased = std::filesystem::absolute(found, error);
        texture.path = io::PathToUtf8(rebased);
        if (key)
            key->value = texture.path;
    }
}

} // namespace whiteout::flakes::edit
