#include "features/ow_parts.h"

#include "documents/document_manager.h"
#include "io/ow/ow_model_adapter.h"
#include "renderer/model/model_loader.h"
#include "renderer/render_service.h"

#include <whiteout/models/ow/guid.h>

#include <algorithm>
#include <cstdio>

namespace whiteout::flakes {

namespace {

class OwPartsImpl final : public OwParts {
public:
    OwPartsImpl(renderer::RenderService& service, DocumentManager& documents)
        : service_(service), documents_(documents) {}

    Rows List() const override {
        Rows out;
        const auto adapter = Adapter();
        if (!adapter)
            return out;
        const auto parts = adapter->Parts();
        const auto hex = [](u64 number) {
            char text[24];
            std::snprintf(text, sizeof(text), "%llX", static_cast<unsigned long long>(number));
            return std::string(text);
        };
        for (u32 i = 0; i < parts.size(); ++i) {
            const io::OwModelAdapter::Part& part = parts[i];
            if (part.piece == 0 ? !part.id || WholeBody(*adapter, i) : part.id.has_value())
                continue;
            std::vector<Row>& rows = part.piece == 0 ? out.groups : out.carried;
            rows.push_back({static_cast<i32>(rows.size()) + 1,
                            hex(part.id ? *part.id
                                        : ::whiteout::models::ow::assetIndex(
                                              adapter->Pieces()[part.piece].entity)),
                            part.shown, i});
        }
        return out;
    }

    void SetShown(const Row& row, bool shown) override {
        const auto adapter = Adapter();
        if (!adapter)
            return;
        adapter->SetPartShown(row.part, shown);
        service_.Loader().RestyleOwModel(documents_.ActiveState().focusActor);
    }

private:
    static bool WholeBody(const io::OwModelAdapter& adapter, u32 part) {
        return std::ranges::all_of(adapter.Geosets(), [&](const auto& geoset) {
            return geoset.piece != 0 || std::ranges::find(geoset.parts, part) != geoset.parts.end();
        });
    }

    std::shared_ptr<io::OwModelAdapter> Adapter() const {
        return service_.Loader().OwAdapterOf(documents_.ActiveState().focusActor);
    }

    renderer::RenderService& service_;
    DocumentManager& documents_;
};

} // namespace

std::unique_ptr<OwParts> MakeOwParts(renderer::RenderService& service, DocumentManager& documents) {
    return std::make_unique<OwPartsImpl>(service, documents);
}

} // namespace whiteout::flakes
