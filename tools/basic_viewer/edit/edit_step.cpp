#include "edit/edit_step.h"

namespace whiteout::flakes::edit {

namespace {

template <class... Ts>
struct Overloaded : Ts... {
    using Ts::operator()...;
};
template <class... Ts>
Overloaded(Ts...) -> Overloaded<Ts...>;

} // namespace

bool Empty(const EditStep& edit) {
    return std::visit([](const auto& step) { return step.empty(); }, edit);
}

void UndoEdit(wem::Document& document, const EditStep& edit, u32 model) {
    std::visit([&](const auto& step) { Undo(document, step, model); }, edit);
}

void RedoEdit(wem::Document& document, const EditStep& edit, u32 model) {
    std::visit([&](const auto& step) { Redo(document, step, model); }, edit);
}

void UndoEdit(wem::NodeTree& tree, const EditStep& edit) {
    std::visit(
        [&](const auto& step) {
            if constexpr (requires { Undo(tree, step); })
                Undo(tree, step);
        },
        edit);
}

void RedoEdit(wem::NodeTree& tree, const EditStep& edit) {
    std::visit(
        [&](const auto& step) {
            if constexpr (requires { Redo(tree, step); })
                Redo(tree, step);
        },
        edit);
}

bool RenumbersNodes(const EditStep& edit) {
    return std::visit(Overloaded{
                          [](const NodeRestEdit&) { return false; },
                          [](const NodePropsEdit&) { return false; },
                          [](const NodeAddEdit&) { return false; },
                          [](const NodeCopyEdit&) { return false; },
                          [](const NodeRemoveEdit&) { return true; },
                          [](const NodeLinkEdit& link) { return !link.remap.empty(); },
                          [](const MaterialAddEdit&) { return false; },
                          [](const MaterialBindEdit&) { return false; },
                          [](const MaterialRenameEdit&) { return false; },
                          [](const MaterialValueEdit&) { return false; },
                          [](const MaterialRemoveEdit&) { return false; },
                          [](const SectionMaterialEdit&) { return false; },
                          [](const TextureAddEdit&) { return false; },
                          [](const TextureValueEdit&) { return false; },
                          [](const TextureRemoveEdit&) { return false; },
                          [](const AnimEdit&) { return false; },
                          [](const ClipAddEdit&) { return false; },
                          [](const ClipRemoveEdit&) { return false; },
                          [](const ExtentEdit&) { return false; },
                          [](const MeshPropsEdit&) { return false; },
                          [](const MeshMergeEdit&) { return false; },
                          [](const SkinEdit&) { return false; },
                          [](const SkinSetupEdit&) { return false; },
                          [](const NewPartEdit&) { return false; },
                      },
                      edit);
}

bool RenumbersMaterials(const EditStep& edit) {
    return std::visit(Overloaded{
                          [](const NodeRestEdit&) { return false; },
                          [](const NodePropsEdit&) { return false; },
                          [](const NodeAddEdit&) { return false; },
                          [](const NodeCopyEdit&) { return false; },
                          [](const NodeRemoveEdit&) { return false; },
                          [](const NodeLinkEdit&) { return false; },
                          [](const MaterialAddEdit&) { return true; },
                          [](const MaterialBindEdit&) { return false; },
                          [](const MaterialRenameEdit&) { return false; },
                          [](const MaterialValueEdit&) { return false; },
                          [](const MaterialRemoveEdit&) { return true; },
                          [](const SectionMaterialEdit&) { return false; },
                          [](const TextureAddEdit&) { return true; },
                          [](const TextureValueEdit&) { return false; },
                          [](const TextureRemoveEdit&) { return true; },
                          [](const AnimEdit&) { return false; },
                          [](const ClipAddEdit&) { return false; },
                          [](const ClipRemoveEdit&) { return false; },
                          [](const ExtentEdit&) { return false; },
                          [](const MeshPropsEdit&) { return false; },
                          [](const MeshMergeEdit&) { return false; },
                          [](const SkinEdit&) { return false; },
                          [](const SkinSetupEdit&) { return false; },
                          [](const NewPartEdit&) { return false; },
                      },
                      edit);
}

bool RenumbersClips(const EditStep& edit) {
    return std::visit(Overloaded{
                          [](const NodeRestEdit&) { return false; },
                          [](const NodePropsEdit&) { return false; },
                          [](const NodeAddEdit&) { return false; },
                          [](const NodeCopyEdit&) { return false; },
                          [](const NodeRemoveEdit&) { return false; },
                          [](const NodeLinkEdit&) { return false; },
                          [](const MaterialAddEdit&) { return false; },
                          [](const MaterialBindEdit&) { return false; },
                          [](const MaterialRenameEdit&) { return false; },
                          [](const MaterialValueEdit&) { return false; },
                          [](const MaterialRemoveEdit&) { return false; },
                          [](const SectionMaterialEdit&) { return false; },
                          [](const TextureAddEdit&) { return false; },
                          [](const TextureValueEdit&) { return false; },
                          [](const TextureRemoveEdit&) { return false; },
                          [](const AnimEdit&) { return false; },
                          [](const ClipAddEdit&) { return true; },
                          [](const ClipRemoveEdit&) { return true; },
                          [](const ExtentEdit&) { return false; },
                          [](const MeshPropsEdit&) { return false; },
                          [](const MeshMergeEdit&) { return false; },
                          [](const SkinEdit&) { return false; },
                          [](const SkinSetupEdit&) { return false; },
                          [](const NewPartEdit&) { return false; },
                      },
                      edit);
}

bool RenumbersMeshes(const EditStep& edit) {
    return std::visit(Overloaded{
                          [](const NodeRestEdit&) { return false; },
                          [](const NodePropsEdit&) { return false; },
                          [](const NodeAddEdit&) { return false; },
                          [](const NodeCopyEdit&) { return false; },
                          [](const NodeRemoveEdit&) { return false; },
                          [](const NodeLinkEdit&) { return false; },
                          [](const MaterialAddEdit&) { return false; },
                          [](const MaterialBindEdit&) { return false; },
                          [](const MaterialRenameEdit&) { return false; },
                          [](const MaterialValueEdit&) { return false; },
                          [](const MaterialRemoveEdit&) { return false; },
                          [](const SectionMaterialEdit&) { return false; },
                          [](const TextureAddEdit&) { return false; },
                          [](const TextureValueEdit&) { return false; },
                          [](const TextureRemoveEdit&) { return false; },
                          [](const AnimEdit&) { return false; },
                          [](const ClipAddEdit&) { return false; },
                          [](const ClipRemoveEdit&) { return false; },
                          [](const ExtentEdit&) { return false; },
                          [](const MeshPropsEdit&) { return false; },
                          [](const MeshMergeEdit&) { return true; },
                          [](const SkinEdit&) { return false; },
                          [](const SkinSetupEdit&) { return false; },
                          [](const NewPartEdit&) { return false; },
                      },
                      edit);
}

} // namespace whiteout::flakes::edit
