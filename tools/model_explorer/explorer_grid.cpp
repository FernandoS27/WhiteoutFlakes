// The grid view: one folder of the storage as a wall of live pictures.

#include "explorer_draw.h"
#include "explorer_selection.h"
#include "explorer_text.h"
#include "imgui_dp.h"
#include "imgui_palette.h"
#include "storage_explorer.h"

#include <imgui.h>
#include <imgui_internal.h> // NavJustMovedToId

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>

namespace whiteout::flakes::tools {

namespace {

// Live thumbnail cells the pool may hold. Sized to a screenful at the current
// icon size but never past this: every visible cell renders its own scene every
// frame, so the bound is a frame-time bound, not a memory one.
constexpr int kMinCells = 32;
constexpr int kMaxCells = 128;

constexpr float kMinIcon = 48.0f;

// The last item was pressed with the keyboard rather than clicked.
bool PressedByKey(bool pressed) {
    return pressed && !ImGui::IsMouseReleased(ImGuiMouseButton_Left);
}

// The arrow keys have just come to the last item.
bool ReachedByKey() {
    return GImGui->NavJustMovedToId != 0 && GImGui->NavJustMovedToId == ImGui::GetItemID();
}

} // namespace

struct StorageExplorer::GridShape {
    const io::StorageRows& rows;
    bool up;     // the first cell leads to the folder above
    float cell;  // edge of the square
    int lines;   // of text under it
    float alpha; // of the open transition
};

std::vector<u32> StorageExplorer::GridFiles() const {
    std::vector<u32> files;
    for (const u32 item : browser_.CurrentRows().items)
        files.push_back(cards_.FileOf(browser_.View(), item));
    return files;
}

void StorageExplorer::BuildGrid() {
    BuildSearchBar();
    BuildPlaceBar();
    // The grid has no preview pane to carry the button a selection of several
    // is used with.
    if (multiSelect_) {
        if (BuildActivateButton())
            ImGui::SameLine();
        ImGui::TextDisabled("%s", multiSelectHint_.c_str());
    }
    BuildNotice();
    ImGui::Separator();

    ImGui::BeginChild("grid", ImVec2(0, 0), false);

    // Ctrl+wheel zooms. ImGui leaves the wheel unclaimed while Ctrl is down
    // (UpdateMouseWheel returns early unless io.FontAllowUserScaling, which is
    // off), so reading it here does not also scroll the grid.
    const ImGuiIO& io = ImGui::GetIO();
    if (io.KeyCtrl && io.MouseWheel != 0.0f && ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows))
        SetIconSize(iconSize_ * std::pow(1.1f, io.MouseWheel));

    const ImGuiStyle& style = ImGui::GetStyle();
    const io::StorageRows& rows = browser_.CurrentRows();
    const io::StorageView& view = browser_.View();
    // The user picks the cell size; how many fit across follows from it. A cell
    // never exceeds the width available, so a narrow panel still shows one
    // column rather than clipping.
    const float avail = ImGui::GetContentRegionAvail().x;
    const float cell = (std::min)(iconSize_, (std::max)(kMinIcon, avail));
    const int cols =
        (std::max)(1, static_cast<int>((avail + style.ItemSpacing.x) / (cell + style.ItemSpacing.x)));

    // Open transition: when the listing changes the grid fades + slides up. dt
    // comes from ImGui so the panel needs no external clock.
    constexpr float kOpenDur = 0.16f;
    navAnimT_ = (std::min)(navAnimT_ + io.DeltaTime, kOpenDur);
    const float ot = navAnimT_ / kOpenDur;
    const float alpha = ot * ot * (3.0f - 2.0f * ot); // smoothstep ease-in
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + (1.0f - alpha) * 12.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, style.Alpha * alpha);

    const bool smart = browser_.Look() == io::StorageLook::Smart;
    const GridShape shape{rows, !browser_.CurrentPath().empty(), cell, smart ? 2 : 1, alpha};
    const std::size_t cells = (shape.up ? 1 : 0) + rows.folders.size() + rows.items.size();
    const float pitch = cell + style.ItemInnerSpacing.y +
                        ImGui::GetTextLineHeight() * static_cast<float>(shape.lines) + style.ItemSpacing.y * 2.0f;

    // Keep the pool able to hold everything on screen at once: a cell that finds
    // no free slot draws a placeholder forever, which at small icon sizes would
    // be most of the grid.
    const int screenful = cols * (static_cast<int>(ImGui::GetContentRegionAvail().y / pitch) + 2);
    pool_->SetCap(std::clamp(screenful, kMinCells, kMaxCells));
    // Several screenfuls of images, for the same reason but a different price:
    // a texture cell is an idle texture, not a scene rendered every frame, so
    // the cap can be generous — and generous is what makes scrolling back up
    // instant instead of a wall of re-decodes.
    textures_->SetCap((std::max)(512, screenful * 4));

    if (std::exchange(selectAllRequested_, false))
        SelectAll(GridFiles());

    // The cells under one heading are a grid of their own, and so are those
    // before the first. In most folders that is all of them.
    const std::size_t before = cells - rows.items.size();
    for (std::size_t first = 0; first < cells;) {
        std::size_t end = first < before ? before : first + 1;
        const std::string_view heading =
            first < before ? std::string_view() : view.Heading(rows.items[first - before]);
        while (end < cells && view.Heading(rows.items[end - before]) == heading)
            ++end;
        if (!heading.empty()) {
            const ImVec2 at = ImGui::GetCursorScreenPos();
            ImGui::Dummy(ImVec2(avail, ImGui::GetTextLineHeight()));
            if (ImGui::IsItemVisible())
                DrawHeading(ImGui::GetWindowDrawList(), at, avail, heading, alpha);
        }
        BuildCells(first, end, cols, pitch, shape);
        first = end;
    }
    ImGui::Dummy(ImVec2(0.0f, 0.0f)); // the cursor was moved by hand

    // An empty grid should say which kind of empty it is — a folder with nothing
    // in it reads exactly like a filter that matched nothing.
    if (rows.folders.empty() && rows.items.empty())
        ImGui::TextDisabled("%s", Tx(browser_.Narrowed() ? Say::NoMatchHere : Say::NothingHere));

    ImGui::PopStyleVar();
    if (variantsOf_ != kNone && variantsOf_ < view.ItemCount(*browser_.List()))
        BuildVariantsPopup(variantsOf_);
    ImGui::EndChild();
}

// Only the rows on screen are laid out at all: a folder of a game holds thousands
// of cells, and their text alone would overrun ImGui's 16-bit index buffer.
void StorageExplorer::BuildCells(std::size_t first, std::size_t end, int cols, float pitch, const GridShape& shape) {
    const ImVec2 origin = ImGui::GetCursorPos();
    const float step = shape.cell + ImGui::GetStyle().ItemSpacing.x;
    const std::size_t across = static_cast<std::size_t>(cols);
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>((end - first + across - 1) / across), pitch);
    while (clipper.Step()) {
        for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
            const std::size_t left = first + static_cast<std::size_t>(row) * across;
            for (std::size_t index = left; index < (std::min)(left + across, end); ++index) {
                ImGui::SetCursorPos(ImVec2(origin.x + static_cast<float>(index - left) * step,
                                           origin.y + static_cast<float>(row) * pitch));
                BuildCell(index, shape);
            }
            // The row is as high as the clipper was told, whatever was in it.
            ImGui::SetCursorPos(ImVec2(origin.x, origin.y + static_cast<float>(row + 1) * pitch));
        }
    }
}

// The picture on a folder of one unit in its looks: the first of them.
gfx::TextureHandle StorageExplorer::CoverOf(u32 folder, float cell) {
    const io::StorageView& view = browser_.View();
    const io::StorageFolder& in = view.folders[folder];
    if (!ready_ || (in.flags & io::StorageFolder::kUnit) == 0 || in.itemCount == 0)
        return gfx::TextureHandle::Invalid;
    const u32 file = view.FileOf(in.firstItem);
    const StorageFileKind kind = KindOfFile(file);
    if (IsPlateKind(kind) || kind == StorageFileKind::Texture)
        return gfx::TextureHandle::Invalid;
    return pool_->Acquire(browser_.List()->ArchivePath(file), IsEffectKind(kind), frameCounter_,
                          static_cast<int>(cell), OtherSourceOf(file));
}

void StorageExplorer::BuildCell(std::size_t index, const GridShape& shape) {
    const io::StorageList& list = *browser_.List();
    const io::StorageView& view = browser_.View();
    const io::StorageRows& rows = shape.rows;
    const float cell = shape.cell;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    const ImVec2 p1(p0.x + cell, p0.y + cell);
    const float line = ImGui::GetTextLineHeight();
    const float textY = p1.y + ImGui::GetStyle().ItemInnerSpacing.y;
    const ImU32 ink = ImGui::GetColorU32(ImGuiCol_Text), dim = ImGui::GetColorU32(ImGuiCol_TextDisabled);

    const bool up = shape.up && index == 0;
    std::size_t at = index - (shape.up && !up ? 1 : 0);
    if (up || at < rows.folders.size()) {
        const u32 folder = up ? 0 : rows.folders[at];
        ImGui::PushID(up ? -1 : static_cast<int>(folder));
        const bool pressed = ImGui::InvisibleButton("##f", ImVec2(cell, cell), ImGuiButtonFlags_EnableNav);
        const bool hovered = ImGui::IsItemHovered();
        if (PressedByKey(pressed) || (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))) {
            if (up)
                Stage([this] { GoUp(); });
            else
                Stage([this, path = view.PathOf(folder)] { Go(path); });
        }
        if (!up && hovered && ImGui::IsMouseReleased(ImGuiMouseButton_Right))
            ContextFor(kNone, folder);
        // It grows and lights up under the pointer. `##a` keys the per-folder
        // value in ImGui's state storage so each cell eases independently.
        float* ease = ImGui::GetStateStorage()->GetFloatRef(ImGui::GetID("##a"), 0.0f);
        *ease += ((hovered ? 1.0f : 0.0f) - *ease) * (std::min)(1.0f, ImGui::GetIO().DeltaTime * 14.0f);
        const bool made = !up && (view.folders[folder].flags & io::StorageFolder::kMade) != 0;
        if (const gfx::TextureHandle cover = up ? gfx::TextureHandle::Invalid : CoverOf(folder, cell);
            cover != gfx::TextureHandle::Invalid)
            DrawFolderCover(dl, p0, cell, *ease, ImGui::IsItemActive(), shape.alpha, made,
                            static_cast<ImTextureID>(static_cast<std::uint64_t>(cover)));
        else
            DrawFolder(dl, p0, cell, *ease, ImGui::IsItemActive(), shape.alpha, made);
        const std::string_view name = up ? std::string_view("..") : view.FolderName(folder);
        if (DrawLabel(dl, ImVec2(p0.x, textY), cell, ink, name, true))
            ImGui::SetItemTooltip("%s", name.data());
        if (!up && shape.lines > 1)
            DrawLabel(dl, ImVec2(p0.x, textY + line), cell, dim, CountText(browser_.Below(folder)), true);
        ImGui::PopID();
        return;
    }
    at -= rows.folders.size();
    const u32 item = rows.items[at], file = cards_.FileOf(view, item);
    const StorageFileKind kind = KindOfFile(file);
    const u32 variants = view.VariantCount(item);
    ImGui::PushID(static_cast<int>(item));
    ImGui::PushID("item");

    const std::string count = variants > 1 ? CountText(variants) : std::string();
    const bool pressed = ImGui::InvisibleButton("##m", ImVec2(cell, cell), ImGuiButtonFlags_EnableNav);
    const bool hovered = ImGui::IsItemHovered();
    // The number in the corner opens the list of variants; the rest of the card
    // is the model.
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const float badge = count.empty() ? 0.0f : ImGui::CalcTextSize(count.c_str()).x + ui::Dp(16.0f);
    const bool onBadge = hovered && mouse.x > p1.x - badge && mouse.y < p0.y + line + ui::Dp(10.0f);
    if (ImGui::IsItemClicked()) {
        if (onBadge) {
            variantsOf_ = item;
            variantsRequested_ = true;
        } else {
            ClickFile(file, VariantShown(item), [this] { return GridFiles(); });
        }
    } else if (ReachedByKey()) {
        SelectOnly(file, VariantShown(item));
    }
    if (PressedByKey(pressed) || (hovered && !onBadge && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)))
        Activate({file});
    if (hovered && ImGui::IsMouseReleased(ImGuiMouseButton_Right))
        ContextFor(file, kNone);

    // The picture. An image cell is the decoded file itself, so it needs the
    // source dimensions to letterbox with; a model cell renders square into its
    // own target, at its on-screen size so it stays crisp, and has none.
    const std::string path = list.ArchivePath(file);
    const TextureThumbnail* image = nullptr;
    gfx::TextureHandle tex = gfx::TextureHandle::Invalid;
    if (ready_ && !IsPlateKind(kind)) {
        if (kind == StorageFileKind::Texture) {
            image = &textures_->Acquire(path, frameCounter_, TextureChannel::Rgba, OtherSourceOf(file));
            tex = image->texture;
        } else {
            const std::string_view dressed = view.Dressed(VariantShown(item));
            tex = pool_->Acquire(dressed.empty() ? path : std::string(dressed), IsEffectKind(kind), frameCounter_,
                                 static_cast<int>(cell), OtherSourceOf(file));
        }
    }
    const std::string_view name = list.Name(view.FileOf(item));
    std::string tip;
    if (tex != gfx::TextureHandle::Invalid) {
        ImVec2 q0 = p0, q1 = p1;
        if (image) {
            FitRect(p0, p1, image->width, image->height, q0, q1);
            if (image->hasAlpha)
                DrawAlphaCheckers(dl, q0, q1, shape.alpha);
        }
        dl->AddImage(static_cast<ImTextureID>(static_cast<std::uint64_t>(tex)), q0, q1, ImVec2(0, 0), ImVec2(1, 1),
                     ImGui::GetColorU32(ImVec4(1, 1, 1, shape.alpha)));
    } else {
        dl->AddRectFilled(p0, p1, ImGui::GetColorU32(ImVec4(0.25f, 0.28f, 0.34f, shape.alpha)), 4.0f);
        // A texture that will not decode is a permanent state, not a pending
        // one — say so rather than leaving a placeholder that reads as "still
        // loading" forever.
        const bool failed = image && !image->error.empty();
        const char* word = failed                            ? "?"
                           : kind == StorageFileKind::FaceFx ? "FaceFX"
                           : kind == StorageFileKind::M3a    ? "M3A"
                                                             : "";
        const ImVec2 size = ImGui::CalcTextSize(word);
        dl->AddText(ImVec2(p0.x + (cell - size.x) * 0.5f, p0.y + (cell - size.y) * 0.5f),
                    failed ? ImGui::GetColorU32(ImVec4(0.75f, 0.45f, 0.45f, shape.alpha))
                           : ImGui::GetColorU32(ImVec4(0.70f, 0.73f, 0.78f, shape.alpha)),
                    word);
        if (failed)
            tip = image->error;
    }
    const float gap = ui::Dp(4.0f);
    if (!count.empty())
        DrawBadge(dl, ImVec2(p1.x - gap, p0.y + gap), count.c_str(), shape.alpha, onBadge);
    if (const io::StorageChange change = list.files[file].Change(); change != io::StorageChange::None) {
        const float r = ui::Dp(4.0f);
        dl->AddCircleFilled(ImVec2(p0.x + gap + r, p0.y + gap + r), r + 1.5f,
                            ImGui::GetColorU32(ImVec4(0.0f, 0.0f, 0.0f, 0.6f * shape.alpha)));
        dl->AddCircleFilled(ImVec2(p0.x + gap + r, p0.y + gap + r), r, ChangeInk(change, shape.alpha));
        tip += (tip.empty() ? "" : "\n") + std::string(Tx(change == io::StorageChange::New ? Say::MarkNew
                                                                                           : Say::MarkChanged));
    }
    if (IsSelected(file) || (ImGui::IsItemFocused() && GImGui->NavCursorVisible))
        dl->AddRect(p0, p1, ImGui::GetColorU32(ui::ChromeInk(ImVec4(0.4f, 0.7f, 1.0f, shape.alpha))), 4.0f, 0, 2.0f);

    const std::string_view title = view.Title(item), note = view.Note(item);
    bool cut = DrawLabel(dl, ImVec2(p0.x, textY), cell, ink, title.empty() ? name : title, true);
    if (shape.lines > 1 && variants <= 1) {
        // Under the game's own name the file's, else the mark that tells it from
        // another of the same name.
        std::string second(title.empty() ? note : name);
        if (!title.empty() && !note.empty())
            second += std::string("  ") + std::string(note);
        cut |= DrawLabel(dl, ImVec2(p0.x, textY + line), cell, dim, second, true);
    }
    if (hovered && (cut || !tip.empty())) {
        std::string whole(title.empty() ? name : title);
        if (!title.empty())
            whole += "\n" + std::string(name);
        if (!note.empty())
            whole += "\n" + std::string(note);
        ImGui::SetItemTooltip("%s%s%s", whole.c_str(), tip.empty() ? "" : "\n", tip.c_str());
    }
    if (onBadge)
        ImGui::SetItemTooltip("%s", Tx(Say::Variants, static_cast<int>(variants)).c_str());
    if (variants > 1)
        BuildCardSwitch(item, ImVec2(p0.x, textY + line), cell);
    ImGui::PopID();
    ImGui::PopID();
}

// The line under a card that stands for several files: which one it shows, with
// an arrow to the one before and the one after. The name opens the list of all.
void StorageExplorer::BuildCardSwitch(u32 item, const ImVec2& at, float width) {
    const io::StorageView& view = browser_.View();
    const u32 count = view.VariantCount(item), shown = cards_.VariantOf(view, item);
    const auto nameOf = [&](u32 v) {
        const io::StorageView::Variant& variant = view.variants[view.variantStart[item] + v];
        // One called what the card is says nothing: then its file does.
        const std::string_view title = view.Text(variant.title);
        return title.empty() || title == view.Title(item) ? browser_.List()->Name(variant.file) : title;
    };
    const float line = ImGui::GetTextLineHeight(), round = line * 0.25f;
    const ImU32 ink = ImGui::GetColorU32(ImGuiCol_Text), dim = ImGui::GetColorU32(ImGuiCol_TextDisabled);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(at, ImVec2(at.x + width, at.y + line), ImGui::GetColorU32(ImGuiCol_FrameBg), round);
    const auto part = [&](const char* id, float x, float wide) {
        ImGui::SetCursorScreenPos(ImVec2(at.x + x, at.y));
        const bool pressed = ImGui::InvisibleButton(id, ImVec2(wide, line));
        if (ImGui::IsItemHovered())
            dl->AddRectFilled(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(),
                              ImGui::GetColorU32(ImGuiCol_FrameBgHovered), round);
        return pressed;
    };
    const auto arrow = [&](const char* id, float x, ImGuiDir dir, u32 to) {
        const bool pressed = part(id, x, line);
        constexpr float kSmall = 0.7f; // which RenderArrow centres in as much less height
        ImGui::RenderArrow(dl, ImVec2(at.x + x, at.y + line * 0.5f * (1.0f - kSmall)),
                           ImGui::IsItemHovered() ? ink : dim, dir, kSmall);
        ImGui::SetItemTooltip("%s", std::string(nameOf(to)).c_str());
        if (pressed)
            TurnCard(item, to);
    };
    if (part("##which", line, (std::max)(1.0f, width - line * 2.0f))) {
        variantsOf_ = item;
        variantsRequested_ = true;
    }
    const std::string name(nameOf(shown));
    ImGui::SetItemTooltip("%s\n%s", name.c_str(), Tx(Say::Variants, static_cast<int>(count)).c_str());
    DrawLabel(dl, ImVec2(at.x + line, at.y), width - line * 2.0f, ink, name, true);
    arrow("##before", 0.0f, ImGuiDir_Left, (shown + count - 1) % count);
    arrow("##after", width - line, ImGuiDir_Right, (shown + 1) % count);
}

void StorageExplorer::TurnCard(u32 item, u32 variant) {
    const u32 before = cards_.FileOf(browser_.View(), item);
    cards_.Turn(browser_.View(), item, variant);
    const u32 file = cards_.FileOf(browser_.View(), item);
    if (!multiSelect_) {
        SelectOnly(file, VariantShown(item));
        return;
    }
    // Among several, a selected card stays selected, as what it shows now.
    if (!SwapSelected(selection_, anchor_, before, file))
        return;
    selected_ = {selection_.begin(), selection_.end()};
    ShowInPreview(file, VariantShown(item));
}

void StorageExplorer::BuildVariantsPopup(u32 item) {
    if (std::exchange(variantsRequested_, false))
        ImGui::OpenPopup("##variants");
    ImGui::SetNextWindowSizeConstraints(ImVec2(ui::Dp(180.0f), 0.0f), ImVec2(ui::Dp(420.0f), ui::Dp(360.0f)));
    if (!ImGui::BeginPopup("##variants")) {
        variantsOf_ = kNone;
        return;
    }
    const io::StorageList& list = *browser_.List();
    const io::StorageView& view = browser_.View();
    const u32 first = view.variantStart[item], shown = cards_.VariantOf(view, item);
    // A file name every variant has says nothing about any of them.
    const std::string_view shared = list.Name(view.FileOf(item));
    bool names = false;
    for (u32 v = first; v < view.variantStart[item + 1] && !names; ++v)
        names = view.variants[v].title != 0 && list.Name(view.variants[v].file) != shared;
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(view.VariantCount(item)));
    while (clipper.Step()) {
        for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
            const io::StorageView::Variant& variant = view.variants[first + static_cast<u32>(i)];
            const std::string_view name = list.Name(variant.file);
            const std::string_view title = variant.title != 0 ? view.Text(variant.title) : name;
            ImGui::PushID(i);
            const bool pressed = ImGui::Selectable("##v", static_cast<u32>(i) == shown,
                                                   ImGuiSelectableFlags_AllowDoubleClick |
                                                       ImGuiSelectableFlags_NoAutoClosePopups,
                                                   ImVec2(ui::Dp(names ? 380.0f : 200.0f), 0.0f));
            const ImVec2 p = ImGui::GetItemRectMin();
            if (ImGui::IsItemClicked() || ReachedByKey())
                TurnCard(item, static_cast<u32>(i));
            if (PressedByKey(pressed) ||
                (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)))
                Activate({variant.file});
            const float width = ImGui::GetItemRectSize().x;
            ImDrawList* dl = ImGui::GetWindowDrawList();
            const bool both = names && variant.title != 0;
            const float half = both ? width * 0.55f : width;
            DrawLabel(dl, p, half, ImGui::GetColorU32(ImGuiCol_Text), title);
            if (both)
                DrawLabel(dl, ImVec2(p.x + half + ui::Dp(8.0f), p.y), width - half - ui::Dp(8.0f),
                          ImGui::GetColorU32(ImGuiCol_TextDisabled), name);
            ImGui::PopID();
        }
    }
    ImGui::EndPopup();
}

} // namespace whiteout::flakes::tools
