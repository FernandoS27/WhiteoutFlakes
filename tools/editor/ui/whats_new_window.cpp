#include "ui/whats_new_window.h"

#include "imgui_palette.h"
#include "localization.h"
#include "settings_ini.h"
#include "ui/form_kit.h"
#include "ui/hotkeys.h"
#include "ui/ui_metrics.h"
#include "ui/widgets.h"
#include "wdx_version.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <system_error>

namespace whiteout::flakes {

namespace {

using changelog::Block;
using changelog::Line;
using changelog::Span;
using changelog::Style;
using form_kit::Id;
using form_kit::T;

/// While the window is being judged it opens at every launch. False before a
/// release, and it opens after an update alone.
constexpr bool kEveryLaunch = false;

constexpr const char* kPopup = "###whats_new";

/// The version's and a chapter's headings against the text.
constexpr f32 kTitleScale = 1.5f;
constexpr f32 kHeadingScale = 1.2f;

std::filesystem::path NotesFile() {
    return AssetDir() / "changelog.md";
}

ImU32 Color(ImGuiCol slot) {
    return ImGui::GetColorU32(slot);
}

/// Prose sits a step back from the full ink, which is left to what is marked.
ImU32 BodyInk() {
    return ui::Toward(Color(ImGuiCol_Text), Color(ImGuiCol_PopupBg), 0.2f);
}

/// The atlas has one weight, so bold is the text drawn twice.
f32 BoldOffset() {
    return std::max(1.0f, std::floor(ImGui::GetFontSize() / 20.0f));
}

f32 PieceWidth(std::string_view text, Style style) {
    const f32 wide = ImGui::CalcTextSize(text.data(), text.data() + text.size()).x;
    if (style == Style::Bold)
        return wide + BoldOffset();
    return style == Style::Code ? wide + ImGui::GetFontSize() * 0.5f : wide;
}

void DrawPiece(ImDrawList* dl, ImVec2 at, f32 width, std::string_view text, Style style, ImU32 ink) {
    const char* begin = text.data();
    const char* end = begin + text.size();
    const f32 font = ImGui::GetFontSize();
    if (style == Style::Code) {
        // A key's cap, or a name as a program has it.
        dl->AddRectFilled(at, ImVec2(at.x + width, at.y + font), Color(ImGuiCol_FrameBg), font * 0.2f);
        at.x += font * 0.25f;
    }
    dl->AddText(at, style == Style::Plain ? ink : Color(ImGuiCol_Text), begin, end);
    if (style == Style::Bold)
        dl->AddText(ImVec2(at.x + BoldOffset(), at.y), Color(ImGuiCol_Text), begin, end);
}

struct Piece {
    std::string_view text;
    Style style;
    f32 width;
};

/// @p line wrapped at @p width from @p at, in the current font; its height.
/// A word is what spaces part, whatever styles it is made of. A null @p dl
/// measures.
f32 Flow(ImDrawList* dl, ImVec2 at, f32 width, const Line& line, ImU32 ink) {
    const f32 space = ImGui::CalcTextSize(" ").x;
    const f32 lineHeight = std::floor(ImGui::GetFontSize() * 1.25f);
    f32 x = 0.0f;
    f32 y = 0.0f;
    std::vector<Piece> word;
    const auto endWord = [&] {
        f32 wide = 0.0f;
        for (const Piece& piece : word)
            wide += piece.width;
        if (x > 0.0f && x + wide > width) {
            x = 0.0f;
            y += lineHeight;
        }
        for (const Piece& piece : word) {
            const ImVec2 lo(at.x + x, at.y + y);
            if (dl && ImGui::IsRectVisible(lo, ImVec2(lo.x + piece.width, lo.y + lineHeight)))
                DrawPiece(dl, lo, piece.width, piece.text, piece.style, ink);
            x += piece.width;
        }
        word.clear();
    };
    for (const Span& span : line) {
        std::string_view rest = span.text;
        while (!rest.empty()) {
            if (rest.front() == ' ') {
                endWord();
                x += x > 0.0f ? space : 0.0f;
                rest.remove_prefix(1);
                continue;
            }
            const std::string_view text = rest.substr(0, rest.find(' '));
            word.push_back({text, span.style, PieceWidth(text, span.style)});
            rest.remove_prefix(text.size());
        }
    }
    endWord();
    return y + lineHeight;
}

/// @p line as an item @p width wide, @p indent in.
void FlowItem(const Line& line, f32 indent, f32 width, ImU32 ink) {
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const f32 tall = Flow(ImGui::GetWindowDrawList(), ImVec2(at.x + indent, at.y), width - indent, line, ink);
    ImGui::Dummy(ImVec2(width, tall));
}

/// A larger heading stands out by its size; one of the text's size is bold.
void Heading(const Line& line, f32 scale, f32 width) {
    ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * scale);
    Line words = line;
    for (Span& span : words)
        span.style = scale > 1.0f ? Style::Plain : Style::Bold;
    FlowItem(words, 0.0f, width, Color(ImGuiCol_Text));
    ImGui::PopFont();
}

/// The rows of a two-column table from @p first; the row after its last.
usize Table(const std::vector<Block>& blocks, usize first, f32 width) {
    usize end = first + 1;
    while (end < blocks.size() && blocks[end].kind == Block::Kind::TableRow)
        ++end;
    const f32 gap = ImGui::GetFontSize();
    // The names in one column as wide as the widest, a third at the most.
    f32 names = 0.0f;
    for (usize i = first; i < end; ++i) {
        f32 wide = 0.0f;
        for (const Span& span : blocks[i].cells.front())
            wide += PieceWidth(span.text, span.style);
        names = std::max(names, wide);
    }
    names = std::ceil(std::min(names, width / 3.0f));
    for (usize i = first; i < end; ++i) {
        const std::vector<Line>& cells = blocks[i].cells;
        const ImU32 ink = blocks[i].kind == Block::Kind::TableHead ? Color(ImGuiCol_TextDisabled) : BodyInk();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 at = ImGui::GetCursorScreenPos();
        f32 tall = Flow(dl, at, names, cells.front(), ink);
        if (cells.size() > 1)
            tall = std::max(tall, Flow(dl, ImVec2(at.x + names + gap, at.y), width - names - gap, cells[1], ink));
        ImGui::Dummy(ImVec2(width, tall));
        const f32 rule = at.y + tall + std::floor(ImGui::GetStyle().ItemSpacing.y * 0.5f);
        dl->AddLine(ImVec2(at.x, rule), ImVec2(at.x + width, rule), Color(ImGuiCol_Separator));
    }
    return end;
}

/// A version's row in the list; the one being made has no number yet.
const char* RowName(const changelog::Release& release) {
    return release.name == changelog::kNext ? T("update.this_version") : release.name.c_str();
}

} // namespace

bool WhatsNewWindow::Available() {
    std::error_code ec;
    return std::filesystem::is_regular_file(NotesFile(), ec);
}

void WhatsNewWindow::Open() {
    if (releases_.empty()) {
        std::ifstream file(NotesFile(), std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        releases_ = changelog::Parse(text);
    }
    wanted_ = !releases_.empty();
    shown_ = 0;
    turned_ = true;
}

void WhatsNewWindow::OpenAtLaunch(bool welcoming) {
    const std::string seen = LoadLastVersion();
    if (seen != WDX_VERSION)
        SaveLastVersion(WDX_VERSION);
    if (kEveryLaunch || (!welcoming && changelog::UpdatedSince(seen, WDX_VERSION)))
        Open();
}

bool WhatsNewWindow::OpenForShot(usize index) {
    Open();
    if (releases_.empty())
        return false;
    shown_ = std::min(index, releases_.size() - 1);
    return true;
}

void WhatsNewWindow::Build() {
    if (!wanted_)
        return;
    if (!ImGui::IsPopupOpen(kPopup)) {
        if (ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel))
            return;
        ImGui::OpenPopup(kPopup);
    }
    const ImGuiViewport* view = ImGui::GetMainViewport();
    const f32 font = ImGui::GetFontSize();
    ImGui::SetNextWindowSize(ImVec2(std::floor(std::min(font * 58.0f, view->WorkSize.x - font * 2.0f)),
                                    std::floor(std::min(font * 44.0f, view->WorkSize.y - font * 2.0f))),
                             ImGuiCond_Appearing);
    bool visible = true;
    if (!ui::BeginModal(T("whats_new.title"), kPopup,
                        ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
                            ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse,
                        &visible)) {
        wanted_ = wanted_ && visible;
        return;
    }

    const ImGuiStyle& style = ImGui::GetStyle();
    const f32 footer = ImGui::GetFrameHeight() + style.ItemSpacing.y * 2.0f + style.SeparatorSize;
    const f32 body = std::max(ImGui::GetContentRegionAvail().y - footer, ImGui::GetFrameHeight());
    // Both on the window's own ground: a plate of their own would end where
    // the words begin.
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
    BuildVersions(body);
    ImGui::SameLine(0.0f, style.ItemSpacing.x * 3.0f);
    if (turned_) {
        ImGui::SetNextWindowScroll(ImVec2(0.0f, 0.0f));
        turned_ = false;
    }
    if (ImGui::BeginChild("##notes", ImVec2(0.0f, body)))
        BuildNotes(releases_[shown_]);
    ImGui::EndChild();
    ImGui::PopStyleColor();
    ImGui::Separator();

    const f32 width = std::max(f32{ui::kDialogCancelWidth},
                               ImGui::CalcTextSize(T("app.close")).x + style.FramePadding.x * 2.0f);
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - width);
    if (ImGui::Button(Id("app.close").c_str(), ImVec2(width, 0.0f)) ||
        (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
         hotkeys::Pressed(hotkeys::Hotkey::Cancel))) {
        wanted_ = false;
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

void WhatsNewWindow::BuildVersions(f32 height) {
    const ImGuiStyle& style = ImGui::GetStyle();
    f32 wide = ImGui::GetFontSize() * 7.0f;
    for (const changelog::Release& release : releases_)
        wide = std::max(wide, ImGui::CalcTextSize(RowName(release)).x + style.FramePadding.x * 4.0f);
    if (ImGui::BeginChild("##versions", ImVec2(std::floor(wide), height))) {
        const f32 row = ImGui::GetFrameHeight();
        for (usize i = 0; i < releases_.size(); ++i) {
            ImGui::PushID(static_cast<int>(i));
            if (ImGui::Selectable("##version", shown_ == i, 0, ImVec2(0.0f, row)) && shown_ != i) {
                shown_ = i;
                turned_ = true;
            }
            // Its name set in from the highlight's edge.
            const ImVec2 lo = ImGui::GetItemRectMin();
            const f32 tall = ImGui::GetItemRectSize().y;
            ImGui::GetWindowDrawList()->AddText(
                ImVec2(lo.x + style.FramePadding.x * 2.0f, lo.y + std::floor((tall - ImGui::GetFontSize()) * 0.5f)),
                Color(ImGuiCol_Text), RowName(releases_[i]));
            ImGui::PopID();
        }
    }
    ImGui::EndChild();
    // A rule between the versions and the notes.
    const ImVec2 lo = ImGui::GetItemRectMin();
    const ImVec2 hi = ImGui::GetItemRectMax();
    const f32 x = hi.x + std::floor(style.ItemSpacing.x * 1.5f);
    ImGui::GetWindowDrawList()->AddLine(ImVec2(x, lo.y), ImVec2(x, hi.y), Color(ImGuiCol_Separator));
}

void WhatsNewWindow::BuildNotes(const changelog::Release& release) {
    using Kind = Block::Kind;
    const f32 font = ImGui::GetFontSize();
    // Room for a scrollbar whether one shows or not, and lines no longer than
    // the eye follows back.
    const f32 width = std::floor(
        std::min(ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ScrollbarSize, font * 52.0f));
    const std::string number = release.name == changelog::kNext ? std::string(WDX_VERSION) : release.name;
    Heading({{"WhiteoutFlakes+ " + number}}, kTitleScale, width);
    const std::vector<Block>& blocks = release.blocks;
    for (usize i = 0; i < blocks.size();) {
        const Block& block = blocks[i];
        if (block.kind == Kind::TableHead || block.kind == Kind::TableRow) {
            i = Table(blocks, i, width);
            continue;
        }
        const Line& line = block.cells.front();
        switch (block.kind) {
        case Kind::Heading:
            ImGui::Dummy(ImVec2(0.0f, font * 0.5f));
            Heading(line, kHeadingScale, width);
            break;
        case Kind::Subheading:
            ImGui::Dummy(ImVec2(0.0f, font * 0.25f));
            Heading(line, 1.0f, width);
            break;
        case Kind::Bullet: {
            const ImVec2 at = ImGui::GetCursorScreenPos();
            ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(at.x + font * 0.45f, at.y + font * 0.55f),
                                                        font * 0.14f, BodyInk());
            FlowItem(line, font * 1.1f, width, BodyInk());
            break;
        }
        default:
            // The first line under the title is when it was made.
            FlowItem(line, 0.0f, width, i == 0 && blocks.size() > 1 ? Color(ImGuiCol_TextDisabled) : BodyInk());
            break;
        }
        ++i;
    }
}

} // namespace whiteout::flakes
