// The three things a layer is fitted as (`Role`).

#include "layer_role.h"

#include "layer_draft.h"

#include <cctype>
#include <string_view>

namespace whiteout::flakes::corn_fit {

namespace {

/// A drawn layer, as itself.
class DrawnRole final : public LayerRole {
public:
    bool LaysStrips() const override {
        return true;
    }
    bool Bakes() const override {
        return true;
    }
    bool Repeats() const override {
        return true;
    }
};

/// A head that draws nothing, fitted on a renderer that reads nothing to
/// carry a drawn layer's trail (P3.1).
class CarrierRole final : public LayerRole {
public:
    bool DrawsItsOwn() const override {
        return false;
    }
    void ReadAs(LayerDraft& d) const override {
        const corn_read::Layer& layer = d.layer;
        corn_dag::ClassifyOptions& classify = d.classify;
        // A head that draws nothing names no position input: its position
        // field's (`Position`, `pPosition`), the shortest name that ends so.
        if (classify.position.empty())
            for (const corn_read::Field& field : layer.fields) {
                std::string name = field.name;
                for (char& ch : name)
                    ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                constexpr std::string_view kEnds = "position";
                if (name.size() >= kEnds.size() &&
                    name.compare(name.size() - kEnds.size(), kEnds.size(), kEnds) == 0 &&
                    (classify.position.empty() || field.name.size() < classify.position.size()))
                    classify.position = field.name;
            }
    }
};

/// A trail laid behind its heads' particles: born at its head's place and
/// nothing of its own (D§7.4).
class TrailRole final : public LayerRole {
public:
    void ReadAs(LayerDraft& d) const override {
        const corn_read::EffectModel& model = d.fx.model;
        const corn_read::Layer& layer = d.layer;
        corn_dag::ClassifyOptions& classify = d.classify;
        // Read at its head's place, with what the head hands at its mean.
        classify.riding = true;
        classify.payload = corn_dag::HandedDown(model, layer).means;
    }
    bool Persists() const override {
        return false;
    }
    bool LaidByItsHeads() const override {
        return true;
    }
};

} // namespace

const LayerRole& RoleOf(Role role) {
    static const DrawnRole drawn;
    static const CarrierRole carrier;
    static const TrailRole trail;
    switch (role) {
    case Role::Carrier:
        return carrier;
    case Role::Trail:
        return trail;
    case Role::Drawn:
        break;
    }
    return drawn;
}

} // namespace whiteout::flakes::corn_fit
