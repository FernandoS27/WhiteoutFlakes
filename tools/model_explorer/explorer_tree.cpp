// The tree view: the whole storage as an outline, beside one large preview.

#include "explorer_draw.h"
#include "explorer_text.h"
#include "imgui_dp.h"
#include "imgui_palette.h"
#include "storage_explorer.h"

#include <imgui.h>
#include <imgui_internal.h> // FocusItem, NavJustMovedToId

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>

namespace whiteout::flakes::tools {

namespace {

// Outline row indent per depth level, in logical pixels.
constexpr ui::Dp kTreeIndent{14.0f};

bool StandsForFile(const OutlineRow& row) {
    return row.kind == OutlineRow::Kind::Item || row.kind == OutlineRow::Kind::Variant;
}

// The file such a row stands for.
u32 FileOfRow(const io::StorageView& view, const OutlineRow& row) {
    return row.kind == OutlineRow::Kind::Item ? view.FileOf(row.id) : view.variants[row.id].file;
}

} // namespace

std::string StorageExplorer::PathOfRow(const OutlineRow& row) const {
    const io::StorageView& view = browser_.View();
    if (StandsForFile(row))
        return '*' + browser_.List()->PathOf(FileOfRow(view, row));
    if (row.kind == OutlineRow::Kind::Folder)
        return view.PathOf(row.id);
    return '=' + std::string(view.Heading(row.id)) + '=' + view.PathOf(view.FolderOfItem(row.id));
}

std::vector<u32> StorageExplorer::TreeFiles() const {
    std::vector<u32> files;
    for (const OutlineRow& row : outline_.Rows())
        if (StandsForFile(row))
            files.push_back(FileOfRow(browser_.View(), row));
    return files;
}

void StorageExplorer::BuildTree() {
    BuildSearchBar();
    BuildNotice();
    ImGui::Separator();

    // Outline | splitter | preview.
    const float splitter = ui::Dp(6.0f), minPane = ui::Dp(140.0f);
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    treeSplit_ = std::clamp(treeSplit_, minPane, (std::max)(minPane, avail.x - minPane - splitter));

    BuildTreePane(treeSplit_, avail.y);

    ImGui::SameLine(0.0f, 0.0f);
    const ImVec2 sp = ImGui::GetCursorScreenPos();
    const float barH = (std::max)(1.0f, avail.y);
    ImGui::InvisibleButton("##split", ImVec2(splitter, barH));
    if (ImGui::IsItemActive())
        treeSplit_ += ImGui::GetIO().MouseDelta.x;
    const bool grabbed = ImGui::IsItemHovered() || ImGui::IsItemActive();
    if (grabbed)
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
    ImGui::GetWindowDrawList()->AddRectFilled(
        ImVec2(sp.x + splitter * 0.5f - 1.0f, sp.y), ImVec2(sp.x + splitter * 0.5f + 1.0f, sp.y + barH),
        ImGui::GetColorU32(grabbed ? ImGuiCol_SeparatorActive : ImGuiCol_Separator));

    ImGui::SameLine(0.0f, 0.0f);
    BuildPreviewPane();
}

void StorageExplorer::BuildTreePane(float width, float height) {
    outline_.Update(browser_);
    const std::vector<OutlineRow>& rows = outline_.Rows();
    ImGui::BeginChild("outline", ImVec2(width, height), ImGuiChildFlags_Borders);

    if (rows.empty()) {
        ImGui::TextDisabled("%s", Tx(browser_.Narrowed() ? Say::NoMatch : Say::Nothing));
        ImGui::EndChild();
        return;
    }

    const float pitch = ImGui::GetTextLineHeightWithSpacing();
    // The uniform row pitch is what makes this a multiply rather than a measure.
    if (const std::string top = std::exchange(treeTop_, {}); !top.empty()) {
        for (std::size_t i = 0; i < rows.size(); ++i) {
            if (PathOfRow(rows[i]) != top)
                continue;
            ImGui::SetScrollY((static_cast<float>(i) + treeScroll_ - std::floor(treeScroll_)) * pitch);
            break;
        }
    }
    treeScroll_ = ImGui::GetScrollY() / pitch;
    if (treeScrollTo_) {
        if (const std::size_t row = outline_.Find(treeScrollTo_->kind, treeScrollTo_->id); row < rows.size()) {
            const float view = ImGui::GetContentRegionAvail().y, y = static_cast<float>(row) * pitch;
            // Where it is in sight already, nothing moves.
            if (y < ImGui::GetScrollY() || y + pitch > ImGui::GetScrollY() + view)
                ImGui::SetScrollY((std::max)(0.0f, y - view * 0.35f));
        }
    }

    if (std::exchange(selectAllRequested_, false))
        SelectAll(TreeFiles());

    treeFocused_ = rows.size();
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(rows.size()), pitch);
    // The row the keyboard goes to has to be drawn for it to take it.
    if (treeScrollTo_ && treeFocusRow_)
        if (const std::size_t row = outline_.Find(treeScrollTo_->kind, treeScrollTo_->id); row < rows.size())
            clipper.IncludeItemByIndex(static_cast<int>(row));
    while (clipper.Step())
        for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i)
            BuildTreeRow(static_cast<std::size_t>(i));
    treeScrollTo_.reset();
    treeFocusRow_ = false;
    TreeKeys();
    ImGui::EndChild();

    // Now that the rows are drawn: opening one makes them all again.
    if (treeToggle_)
        outline_.Toggle(browser_, *std::exchange(treeToggle_, std::nullopt));
}

void StorageExplorer::TreeKeys() {
    const std::vector<OutlineRow>& rows = outline_.Rows();
    if (treeFocused_ >= rows.size() || !ImGui::IsWindowFocused() || ImGui::GetIO().WantTextInput)
        return;
    const OutlineRow row = rows[treeFocused_];
    const bool opens = row.kind == OutlineRow::Kind::Folder ||
                       (row.kind == OutlineRow::Kind::Item && browser_.View().VariantCount(row.id) > 0);
    if (ImGui::Shortcut(ImGuiKey_RightArrow)) {
        if (opens && !row.open)
            treeToggle_ = row;
    } else if (ImGui::Shortcut(ImGuiKey_LeftArrow)) {
        if (opens && row.open && !(row.kind == OutlineRow::Kind::Folder && outline_.OpenedByFilter())) {
            treeToggle_ = row;
        } else if (const std::size_t parent = outline_.ParentOf(treeFocused_); parent != treeFocused_) {
            treeScrollTo_ = rows[parent];
            treeFocusRow_ = true;
        }
    }
}

void StorageExplorer::BuildTreeRow(std::size_t index) {
    const io::StorageList& list = *browser_.List();
    const io::StorageView& view = browser_.View();
    const OutlineRow& row = outline_.Rows()[index];
    if (row.kind == OutlineRow::Kind::Heading) {
        // A line to read: nothing to press, and the arrow keys pass over it.
        const float x = kTreeIndent * static_cast<float>(row.depth);
        ImGui::Dummy(ImVec2(ImGui::GetContentRegionAvail().x, ImGui::GetTextLineHeight()));
        const ImVec2 at = ImGui::GetItemRectMin();
        DrawHeading(ImGui::GetWindowDrawList(), ImVec2(at.x + x, at.y), ImGui::GetItemRectSize().x - x,
                    view.Heading(row.id));
        return;
    }
    const bool folder = row.kind == OutlineRow::Kind::Folder;
    const u32 file = folder ? kNone : FileOfRow(view, row);
    const ImGuiStyle& style = ImGui::GetStyle();
    const float glyph = ImGui::GetTextLineHeight(); // the arrow's column
    const float indent = kTreeIndent * static_cast<float>(row.depth);

    // By what it is rather than where it stands: the keyboard's row stays its row
    // when one above it opens.
    ImGui::PushID(static_cast<int>(row.kind));
    ImGui::PushID(static_cast<int>(row.id));
    // Guarded, because Indent(0.0f) does NOT indent by zero: ImGui reads 0 as
    // "unspecified" and applies style.IndentSpacing.
    if (indent > 0.0f)
        ImGui::Indent(indent);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float right = p.x + ImGui::GetContentRegionAvail().x;
    const bool pressed =
        ImGui::Selectable("##row", !folder && IsSelected(file), ImGuiSelectableFlags_AllowDoubleClick);
    const bool hovered = ImGui::IsItemHovered();
    if (treeFocusRow_ && treeScrollTo_ && treeScrollTo_->kind == row.kind && treeScrollTo_->id == row.id)
        ImGui::FocusItem();
    if (ImGui::IsItemFocused())
        treeFocused_ = index;
    const bool byKey = pressed && !ImGui::IsMouseReleased(ImGuiMouseButton_Left);
    const u32 variants = row.kind == OutlineRow::Kind::Item ? view.VariantCount(row.id) : 0;
    const u32 variant = folder ? kNone : row.kind == OutlineRow::Kind::Item ? VariantShown(row.id) : row.id;
    const bool onArrow = ImGui::GetIO().MousePos.x < p.x + glyph;
    if (folder) {
        if (ImGui::IsItemClicked() || byKey)
            treeToggle_ = row;
    } else if (ImGui::IsItemClicked()) {
        if (variants > 0 && onArrow)
            treeToggle_ = row;
        else
            ClickFile(file, variant, [this] { return TreeFiles(); });
    } else if (GImGui->NavJustMovedToId != 0 && GImGui->NavJustMovedToId == ImGui::GetItemID()) {
        SelectOnly(file, variant);
    }
    if (!folder && (byKey || (hovered && !(variants > 0 && onArrow) &&
                              ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))))
        Activate({file});
    if (hovered && ImGui::IsMouseReleased(ImGuiMouseButton_Right))
        ContextFor(file, folder ? row.id : kNone);

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImU32 ink = ImGui::GetColorU32(ImGuiCol_Text), dim = ImGui::GetColorU32(ImGuiCol_TextDisabled);
    if (folder || variants > 0) // drawn rather than typed: no arrow is in the font
        DrawArrow(dl, p, glyph, row.open,
                  folder ? ImGui::GetColorU32(ui::ChromeInk(ImVec4(0.85f, 0.72f, 0.35f, 1.0f))) : dim);

    float x = p.x + glyph + style.ItemInnerSpacing.x, end = right;
    const auto atRight = [&](const std::string& text, ImU32 color) {
        const float width = ImGui::CalcTextSize(text.c_str()).x;
        if (end - width < x + ui::Dp(60.0f))
            return; // the name comes first
        dl->AddText(ImVec2(end - width, p.y), color, text.c_str());
        end -= width + style.ItemSpacing.x;
    };
    std::string whole;
    bool cut = false;
    if (folder) {
        if (browser_.Look() == io::StorageLook::Smart)
            atRight(CountText(browser_.Below(row.id)), dim);
        whole = view.FolderName(row.id);
        cut = DrawLabel(dl, ImVec2(x, p.y), end - x, ink, whole);
    } else {
        if (variants > 1)
            atRight(CountText(variants), dim);
        if (const io::StorageChange change = list.files[file].Change(); change != io::StorageChange::None)
            atRight(Tx(change == io::StorageChange::New ? Say::MarkNew : Say::MarkChanged), ChangeInk(change));
        std::string_view name = list.Name(file);
        std::string_view title, note;
        if (row.kind == OutlineRow::Kind::Item) {
            title = view.Title(row.id);
            note = view.Note(row.id);
        } else if (view.variants[row.id].title != 0) {
            title = view.Text(view.variants[row.id].title);
            // The row above has the name they share.
            if (name == list.Name(view.FileOf(row.item)))
                name = {};
        }
        whole = title.empty() ? name : title;
        cut = DrawLabel(dl, ImVec2(x, p.y), end - x, ink, whole);
        // After the game's own name, the file's; and the mark.
        std::string second(title.empty() ? std::string_view() : name);
        if (!note.empty())
            second += (second.empty() ? "" : "  ") + std::string(note);
        x += ImGui::CalcTextSize(whole.c_str()).x + style.ItemSpacing.x * 1.5f;
        if (!second.empty() && x + ui::Dp(24.0f) < end)
            DrawLabel(dl, ImVec2(x, p.y), end - x, dim, second);
        whole = list.PathOf(file);
    }
    // The path is what this view is for, so hovering a file shows it in full; a
    // folder only its own name, when that had to be cut.
    if (hovered && (!folder || cut))
        ImGui::SetTooltip("%s", whole.c_str());

    if (indent > 0.0f)
        ImGui::Unindent(indent);
    ImGui::PopID();
    ImGui::PopID();
}

} // namespace whiteout::flakes::tools
