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
#include "io/ow/ow_game_program.h"
#include "io/ow/ow_material.h"
#include "io/ow/ow_skins.h"
#include "whiteout/flakes/types.h"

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
class OwNames;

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

    /// @brief The listfile's names; null without one.
    std::shared_ptr<const OwNames> Names() const;

    /// @brief A file's bytes; empty when it is not to be had.
    std::vector<u8> Read(Guid guid);
    /// @brief The same, as a model's parser asks for its vertex files.
    models::ow::FetchFile Fetch();
    /// @brief A model at its most detailed, which some keep in a file of its own;
    ///        nothing when it cannot be read, and the reasons go to @p issues.
    std::optional<models::ow::Model> Model(Guid guid) {
        return Model(guid, Read(guid));
    }
    /// @brief The same of a model whose @p bytes the caller has; @p guid may be 0.
    std::optional<models::ow::Model> Model(Guid guid, std::span<const u8> bytes,
                                           std::vector<std::string>* issues = nullptr);

    /// @brief Have @p model opened with @p look from now on; 0 for the one it has.
    ///        A @p model of 0 is every one that nothing is chosen for.
    void ChooseLook(Guid model, Guid look);
    Guid ChosenLook(Guid model) const;
    /// @brief Have what is opened as @p file, a skin or a model that skins bring, wear
    ///        @p skin from now on.
    void ChooseSkin(Guid file, Guid skin);
    Guid ChosenSkin(Guid file) const; ///< 0 for none.

    /// @brief What models are lit with, read on the first ask.
    const OwEnvironment& Environment();

    /// @brief The language the install has @p text in, or its texts at all; empty for
    ///        none.
    const std::string& Locale(Guid text);

    /// @brief What the skins change, read on the first ask.
    const OwSkins& Skins();

    std::shared_ptr<const models::ow::Look> Look(Guid guid);
    /// @brief @p guids' materials in order, those not read yet together; null
    ///        where one is not to be had. With @p worn, as they are in that skin.
    std::vector<std::shared_ptr<const OwMaterial>> Materials(std::span<const Guid> guids,
                                                             const OwWorn& worn = {});

    /// Whether models opened from now on come with the game's own programs too, for a
    /// host that draws with them.
    void SetGamePrograms(bool on) {
        readsGamePrograms_ = on;
    }
    bool ReadsGamePrograms() const {
        return readsGamePrograms_;
    }
    /// @brief The same of @p materials, in order; null for one that has none here.
    std::vector<std::shared_ptr<const OwGameMaterial>> GameMaterials(
        std::span<const std::shared_ptr<const OwMaterial>> materials);

private:
    /// @brief What the team of @p skin has its materials be made of; null without one.
    std::shared_ptr<const models::ow::MaterialData> TeamOf(Guid skin);
    /// Fills OwMaterial::program.
    void ReadPrograms(std::span<OwMaterial> materials);
    /// Fills OwMaterial::picture.
    void FindPictures(std::span<OwMaterial> materials);

    IContentProvider* provider_ = nullptr;
    InstallRef install_; ///< Whose files these are.
    std::function<ClipLabels()> clipLabels_;
    std::filesystem::path catalogFile_;
    std::unique_ptr<OwCatalog> catalog_;
    bool catalogTried_ = false;
    std::optional<OwEnvironment> environment_;
    std::string locale_;
    std::unique_ptr<OwSkins> skins_;
    std::unordered_map<Guid, std::shared_ptr<const models::ow::Look>> looks_;
    /// By the skin as well: 0 for one that does not change them.
    std::map<std::pair<Guid, Guid>, std::shared_ptr<const OwMaterial>> materials_;
    std::unordered_map<Guid, std::shared_ptr<const models::ow::MaterialData>> teams_; ///< By skin.
    /// By shader group; null for one the install does not give.
    std::unordered_map<Guid, std::shared_ptr<const OwProgram>> programs_;
    bool readsGamePrograms_ = false;
    /// The same.
    std::unordered_map<Guid, std::shared_ptr<const OwGameProgram>> gamePrograms_;
    std::unordered_map<Guid, bool> isPicture_; ///< By texture.
    std::unordered_map<Guid, Guid> chosenLooks_; ///< By model.
    std::unordered_map<Guid, Guid> chosenSkins_; ///< By what was opened.
};

} // namespace whiteout::flakes::io
