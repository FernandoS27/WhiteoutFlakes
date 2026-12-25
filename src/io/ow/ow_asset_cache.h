#pragma once

// OwAssetCache — what Overwatch models share: looks, materials, the light they
// stand in, and the catalog that says which files go together. By GUID, each
// read and parsed once.
//
// Owned by the loader and used on its thread, as D2rAssetCache is. A file the
// install cannot give (its key is unknown, or it is not shipped) is remembered
// as missing.

#include "io/install_ref.h"
#include "io/ow/ow_catalog.h"
#include "io/ow/ow_environment.h"
#include "io/ow/ow_skins.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/ow/material.h>
#include <whiteout/models/ow/model.h>

#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace whiteout::flakes::io {

class IContentProvider;

/// A material and the file that holds its textures and constants.
struct OwMaterial {
    models::ow::Material material;
    models::ow::MaterialData data;
    /// The UV set hair's opacity is laid out on, 0 being the first.
    u8 hairOpacityUvSet = 0;
};

class OwAssetCache {
public:
    using Guid = models::ow::Guid;

    explicit OwAssetCache(IContentProvider* provider);

    /// @brief Re-point at another provider. Implies @ref Clear unless it reads
    ///        the same install: a model opened from the Storage Explorer comes
    ///        with a provider of its own, and the catalog takes seconds.
    void SetContentProvider(IContentProvider* provider);
    void Clear();
    IContentProvider* Provider() const {
        return provider_;
    }

    /// @brief The install's catalog, read on the first ask, which takes a few
    ///        seconds: a host reads it apart and adopts it. Null, remembered,
    ///        without an Overwatch storage.
    const OwCatalog* Catalog();
    bool CatalogTried() const {
        return catalogTried_;
    }
    void AdoptCatalog(std::unique_ptr<OwCatalog> catalog);

    /// Where the host keeps the catalog between runs (OwCatalog::Read); empty,
    /// as it starts, for nowhere.
    void SetCatalogFile(std::filesystem::path file) {
        catalogFile_ = std::move(file);
    }
    const std::filesystem::path& CatalogFile() const {
        return catalogFile_;
    }

    /// What the host calls the clips that play over the rest clip, asked at each
    /// load: the answer follows the interface's language.
    struct ClipLabels {
        std::string partial = "Partial";
        std::string additive = "Additive";
    };
    void SetClipLabels(std::function<ClipLabels()> labels) {
        clipLabels_ = std::move(labels);
    }
    ClipLabels GetClipLabels() const {
        return clipLabels_ ? clipLabels_() : ClipLabels{};
    }

    /// @brief A file's bytes; empty when it is not to be had.
    std::vector<u8> Read(Guid guid);
    /// @brief The same, as a model's parser asks for its vertex files.
    models::ow::FetchFile Fetch();

    /// @brief What models are lit with, read on the first ask.
    const OwEnvironment& Environment();

    /// @brief What the skins change, read on the first ask.
    const OwSkins& Skins();

    std::shared_ptr<const models::ow::Look> Look(Guid guid);
    /// @brief @p guids' materials in order, those not read yet together; null
    ///        where one is not to be had. With @p worn, as they are in that skin.
    std::vector<std::shared_ptr<const OwMaterial>> Materials(std::span<const Guid> guids,
                                                             const OwWorn& worn = {});

private:
    /// Fills OwMaterial::hairOpacityUvSet. Only the shaders know it.
    void ReadHairUvSets(std::span<OwMaterial> materials);

    IContentProvider* provider_ = nullptr;
    InstallRef install_; ///< Whose files these are.
    std::function<ClipLabels()> clipLabels_;
    std::filesystem::path catalogFile_;
    std::unique_ptr<OwCatalog> catalog_;
    bool catalogTried_ = false;
    std::optional<OwEnvironment> environment_;
    std::unique_ptr<OwSkins> skins_;
    std::unordered_map<Guid, std::shared_ptr<const models::ow::Look>> looks_;
    /// By the skin as well: 0 for one that does not change them.
    std::map<std::pair<Guid, Guid>, std::shared_ptr<const OwMaterial>> materials_;
    std::unordered_map<Guid, u8> hairUvSets_; ///< By shader group.
};

} // namespace whiteout::flakes::io
