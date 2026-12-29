// The builds of one install side by side: which there are, which are ticked, and
// what reads the files of each.

#include "explorer_text.h"
#include "storage_explorer.h"

#include "io/file_content_provider.h"
#include "io/product_detect.h"

#include "whiteout/flakes/util/path_utf8.h"

#include <imgui.h>

#include <algorithm>
#include <string>
#include <utility>

namespace whiteout::flakes::tools {

namespace {

bool Has(const std::vector<std::string>& products, const std::string& product) {
    return std::find(products.begin(), products.end(), product) != products.end();
}

} // namespace

void StorageExplorer::FindBuilds(const std::string& root, std::optional<io::StorageKind> kind) {
    builds_.clear();
    // What a pick hands on is a bare path, which the build of the settings reads.
    if (gameLocked_ || (kind && *kind != io::StorageKind::Casc))
        return;
    builds_ = io::OpenableBuilds(root);
    if (builds_.size() < 2 || (!kind && io::ClassifyStorage(root) != io::StorageKind::Casc)) {
        builds_.clear();
        return;
    }
    const std::string& code = builds_.front().product;
    buildsOf_ = {io::ProductIdFromBuildProduct(code), io::IsHeroesBuildProduct(code)};
}

const std::string& StorageExplorer::OwnBuild() const {
    return productCode_.empty() && !builds_.empty() ? builds_.front().product : productCode_;
}

std::vector<std::string> StorageExplorer::TickedBuilds() const {
    std::vector<std::string> out;
    for (const io::InstallBuild& build : builds_)
        if (std::find(ticked_.begin(), ticked_.end(), ExplorerBuild{buildsOf_, build.product}) != ticked_.end())
            out.push_back(build.product);
    if (out.empty())
        out.push_back(OwnBuild());
    return out;
}

void StorageExplorer::KeepTicked(const std::vector<std::string>& products) {
    std::erase_if(ticked_, [&](const ExplorerBuild& build) { return build.target == buildsOf_; });
    if (products.size() == 1 && products.front() == OwnBuild())
        return; // whichever Settings names, now and later
    for (const std::string& product : products)
        ticked_.push_back({buildsOf_, product});
}

void StorageExplorer::RequestBuilds() {
    request_.builds.clear();
    request_.own = true;
    if (builds_.empty())
        return;
    const std::vector<std::string> ticked = TickedBuilds();
    request_.own = Has(ticked, OwnBuild());
    for (const std::string& product : ticked)
        if (product != OwnBuild())
            request_.builds.push_back({product, io::BuildName(product)});
}

void StorageExplorer::TickBuild(const std::string& product, bool on) {
    const std::vector<std::string> was = TickedBuilds();
    std::vector<std::string> now;
    for (const io::InstallBuild& build : builds_)
        if (build.product == product ? on : Has(was, build.product))
            now.push_back(build.product);
    if (now.empty() || now == was)
        return;
    notice_.clear();
    KeepTicked(now);
    RequestBuilds();
    // What shows stays, and changes once.
    request_.whole = true;
    StartLoad();
}

bool StorageExplorer::TickBuildOf(const ExplorerMark& mark) {
    if (builds_.empty())
        return false;
    const std::string top = mark.path.substr(0, mark.path.find('\\'));
    std::string product = OwnBuild();
    for (const io::InstallBuild& build : builds_)
        if (build.product != OwnBuild() && io::BuildName(build.product) == top)
            product = build.product;
    const bool installed = std::any_of(builds_.begin(), builds_.end(),
                                       [&](const io::InstallBuild& build) { return build.product == product; });
    if (!installed || Has(TickedBuilds(), product))
        return false;
    TickBuild(product, true);
    goingTo_ = mark;
    return true;
}

bool StorageExplorer::FollowBuilds(const io::StorageList& list) {
    std::vector<BuildSource> now;
    bool added = false;
    for (std::size_t i = 1; i < list.builds.size(); ++i) {
        const std::string& product = list.builds[i].product;
        const auto had = std::find_if(buildSources_.begin(), buildSources_.end(),
                                      [&](const BuildSource& source) { return source.product == product; });
        added = added || had == buildSources_.end();
        now.push_back(had != buildSources_.end() ? *had : BuildSource{product, ProviderOfBuild(product)});
    }
    const bool dropped = std::any_of(buildSources_.begin(), buildSources_.end(), [&](const BuildSource& source) {
        return std::none_of(now.begin(), now.end(),
                            [&](const BuildSource& other) { return other.product == source.product; });
    });
    buildSources_ = std::move(now);
    // A thumbnail still loading waits for a provider that is pumped no more.
    if (dropped)
        Stage([this] {
            pool_->Clear();
            textures_->Clear();
        });
    return added;
}

std::vector<std::shared_ptr<io::IContentProvider>> StorageExplorer::ShownProviders() const {
    std::vector<std::shared_ptr<io::IContentProvider>> out;
    if (request_.own || buildSources_.empty())
        out.push_back(provider_);
    for (const BuildSource& source : buildSources_)
        out.push_back(source.provider);
    return out;
}

std::shared_ptr<io::FileContentProvider> StorageExplorer::OtherSourceOf(u32 file) const {
    const u32 build = browser_.List()->BuildOf(file);
    return build == 0 || build > buildSources_.size() ? nullptr : buildSources_[build - 1].provider;
}

io::FileContentProvider& StorageExplorer::SourceOf(u32 file) const {
    const std::shared_ptr<io::FileContentProvider> other = OtherSourceOf(file);
    return other ? *other : *provider_;
}

// Beside the type boxes, on their line where there is room.
void StorageExplorer::BuildBuildsButton(float rightEdge) {
    if (builds_.empty())
        return;
    const std::vector<std::string> ticked = TickedBuilds();
    // The count when it is not simply the build Settings names.
    const bool asSet = ticked.size() == 1 && ticked.front() == OwnBuild();
    const std::string label =
        (asSet ? std::string(Tx(Say::Builds))
               : Tx(Say::BuildsSome, std::to_string(ticked.size()) + " / " + std::to_string(builds_.size()))) +
        "###builds";
    const ImGuiStyle& style = ImGui::GetStyle();
    const float width = ImGui::CalcTextSize(label.c_str(), nullptr, true).x + style.FramePadding.x * 2.0f;
    if (ImGui::GetItemRectMax().x + style.ItemSpacing.x + width < rightEdge)
        ImGui::SameLine();
    if (ImGui::Button(label.c_str()))
        ImGui::OpenPopup("##builds_list");
    ImGui::SetItemTooltip("%s", Tx(Say::BuildsTip));
    // Below the button, whose count follows the ticks.
    ImGui::SetNextWindowPos({ImGui::GetItemRectMin().x, ImGui::GetItemRectMax().y + style.ItemSpacing.y},
                            ImGuiCond_Appearing);
    if (!ImGui::BeginPopup("##builds_list"))
        return;
    if (ImGui::BeginTable("##builds_rows", 2, ImGuiTableFlags_SizingFixedFit)) {
        for (const io::InstallBuild& build : builds_) {
            bool on = Has(ticked, build.product);
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::PushID(build.product.c_str());
            // Something is always shown.
            ImGui::BeginDisabled(on && ticked.size() == 1);
            if (ImGui::Checkbox(io::BuildName(build.product).c_str(), &on))
                Stage([this, product = build.product, on] { TickBuild(product, on); });
            ImGui::EndDisabled();
            ImGui::PopID();
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("%s", build.version.c_str());
        }
        ImGui::EndTable();
    }
    ImGui::EndPopup();
}

std::shared_ptr<io::FileContentProvider> StorageExplorer::DetachedProvider() const {
    return ProviderOfBuild(provider_->CascProductCode());
}

std::shared_ptr<io::FileContentProvider> StorageExplorer::ProviderOfBuild(const std::string& product) const {
    // Game first: the rest belongs to its slot (SettleOn). The storages
    // themselves are shared per install, so this opens nothing twice.
    auto out = std::make_shared<io::FileContentProvider>();
    out->SetGame(provider_->Game());
    out->SetListfilePath(FsPathFromUtf8(provider_->ListfilePath()));
    out->SetTactKeyPath(FsPathFromUtf8(provider_->TactKeyPath()));
    out->SetCascProductCode(product);
    out->SetInstallPath(provider_->InstallPath());
    out->SetHotsInstallPath(provider_->HotsInstallPath());
    out->SetArtTier(provider_->ArtTier());
    return out;
}

void StorageExplorer::LoadFailed(const std::string& why) {
    if (request_.own) {
        OpenFailed(why);
        return;
    }
    // Only other builds were asked for, and none of them opens: back to the one
    // that always shows, or the panel would fail the same way every time.
    std::string names;
    for (const io::StorageLoadRequest::Build& build : request_.builds)
        names += (names.empty() ? "" : ", ") + build.name;
    KeepTicked({OwnBuild()});
    RequestBuilds();
    StartLoad();
    notice_ = Tx(Say::BuildNotOpened, names);
    noticeTip_ = why;
}

} // namespace whiteout::flakes::tools
