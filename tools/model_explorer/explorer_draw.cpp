#include "explorer_draw.h"
#include "explorer_text.h"
#include "imgui_dp.h"
#include "imgui_palette.h"
#include "string_util.h"

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::tools {

StorageFileKind KindOf(io::BrowseType type, std::string_view name) {
    if (type == io::BrowseType::Textures)
        return StorageFileKind::Texture;
    const auto dot = name.find_last_of('.');
    const std::string ext = dot == std::string_view::npos ? std::string() : ToLowerAscii(name.substr(dot + 1));
    if (ext == "pkb")
        return StorageFileKind::Pkb;
    if (ext == "pkfx")
        return StorageFileKind::Pkfx;
    if (ext == "particles")
        return StorageFileKind::D2rEffect;
    if (ext == "mdl")
        return StorageFileKind::Mdl;
    if (ext == "m2")
        return StorageFileKind::M2;
    if (ext == "wmo")
        return StorageFileKind::Wmo;
    if (ext == "m3")
        return StorageFileKind::M3;
    if (ext == "m3a")
        return StorageFileKind::M3a;
    if (ext == "facefx" || ext == "facefx_ingame")
        return StorageFileKind::FaceFx;
    // The browser lists a `.json` only when it is a unit file.
    if (ext == "json")
        return StorageFileKind::D2rUnit;
    if (ext == "model")
        return StorageFileKind::D2rModel;
    return StorageFileKind::Mdx;
}

bool IsEffectKind(StorageFileKind kind) {
    return kind == StorageFileKind::Pkb || kind == StorageFileKind::Pkfx || kind == StorageFileKind::D2rEffect;
}

bool IsPlateKind(StorageFileKind kind) {
    return kind == StorageFileKind::FaceFx || kind == StorageFileKind::M3a;
}

const char* GameLabel(const BrowseTarget& target) {
    switch (target.game) {
    case ProductId::Wow:
        return "World of Warcraft";
    case ProductId::Sc2:
        return target.heroes ? "Heroes of the Storm" : "StarCraft II";
    case ProductId::Wc3:
        return "Warcraft III";
    case ProductId::D3:
        return "Diablo III";
    case ProductId::D2r:
        return "Diablo II Resurrected";
    case ProductId::D4:
        return "Diablo IV";
    case ProductId::Overwatch:
        return "Overwatch";
    default:
        return Tx(Say::Folder);
    }
}

std::string FitLabel(std::string_view text, float width) {
    const auto wide = [](std::string_view s) { return ImGui::CalcTextSize(s.data(), s.data() + s.size()).x; };
    if (wide(text) <= width)
        return std::string(text);
    // ASCII dots, not U+2026: the standalone explorer bakes the Latin range alone.
    constexpr std::string_view kCut = "...";
    const float dots = wide(kCut);
    std::size_t lo = 0, hi = text.size();
    while (lo < hi) {
        const std::size_t mid = (lo + hi + 1) / 2;
        if (wide(text.substr(0, mid)) + dots <= width)
            lo = mid;
        else
            hi = mid - 1;
    }
    while (lo > 0 && (static_cast<unsigned char>(text[lo]) & 0xC0) == 0x80)
        --lo; // never cut a UTF-8 sequence in half
    return std::string(text.substr(0, lo)) + std::string(kCut);
}

bool DrawLabel(ImDrawList* dl, ImVec2 at, float width, ImU32 color, std::string_view text, bool centred) {
    if (text.empty() || width <= 0.0f)
        return false;
    const std::string label = FitLabel(text, width);
    if (centred)
        at.x += std::floor(std::max(0.0f, (width - ImGui::CalcTextSize(label.c_str()).x) * 0.5f));
    dl->AddText(at, color, label.c_str());
    return label.size() != text.size() || label != text;
}

void DrawHeading(ImDrawList* dl, ImVec2 at, float width, std::string_view text, float alpha) {
    ImVec4 ink = ui::ChromeInk(ImVec4(0.85f, 0.72f, 0.35f, 1.0f));
    ink.w *= alpha;
    DrawLabel(dl, at, width, ImGui::GetColorU32(ink), text);
    const float from = at.x + ImGui::CalcTextSize(text.data(), text.data() + text.size()).x + ui::Dp(8.0f);
    const float y = std::floor(at.y + ImGui::GetTextLineHeight() * 0.5f);
    if (from < at.x + width)
        dl->AddLine(ImVec2(from, y), ImVec2(at.x + width, y), ImGui::GetColorU32(ImGuiCol_Separator));
}

std::string CountText(std::size_t count) {
    std::string out = std::to_string(count);
    for (int at = static_cast<int>(out.size()) - 3; at > 0; at -= 3)
        out.insert(static_cast<std::size_t>(at), 1, ',');
    return out;
}

void DrawAlphaCheckers(ImDrawList* dl, const ImVec2& p0, const ImVec2& p1, float alpha) {
    // Sized off the cell, so the squares look the same at any zoom.
    const float sq = std::max(4.0f, (p1.x - p0.x) / 12.0f);
    dl->AddRectFilled(p0, p1, ImGui::GetColorU32(ImVec4(0.22f, 0.23f, 0.25f, alpha)));
    const ImU32 light = ImGui::GetColorU32(ImVec4(0.30f, 0.31f, 0.34f, alpha));
    dl->PushClipRect(p0, p1, true);
    int row = 0;
    for (float y = p0.y; y < p1.y; y += sq, ++row) {
        for (int col = (row & 1);; col += 2) {
            const float x = p0.x + static_cast<float>(col) * sq;
            if (x >= p1.x)
                break;
            dl->AddRectFilled(ImVec2(x, y), ImVec2(std::min(x + sq, p1.x), std::min(y + sq, p1.y)), light);
        }
    }
    dl->PopClipRect();
}

void FitRect(const ImVec2& p0, const ImVec2& p1, int w, int h, ImVec2& outMin, ImVec2& outMax) {
    const float boxW = p1.x - p0.x;
    const float boxH = p1.y - p0.y;
    if (w <= 0 || h <= 0 || boxW <= 0.0f || boxH <= 0.0f) {
        outMin = p0;
        outMax = p1;
        return;
    }
    const float scale = std::min(boxW / static_cast<float>(w), boxH / static_cast<float>(h));
    const float dw = static_cast<float>(w) * scale;
    const float dh = static_cast<float>(h) * scale;
    outMin = ImVec2(p0.x + (boxW - dw) * 0.5f, p0.y + (boxH - dh) * 0.5f);
    outMax = ImVec2(outMin.x + dw, outMin.y + dh);
}

void DrawFolder(ImDrawList* dl, const ImVec2& p0, float edge, float hover, bool pressed, float alpha, bool made) {
    const float scale = 1.0f + 0.07f * hover - (pressed ? 0.05f : 0.0f);
    const ImVec2 centre(p0.x + edge * 0.5f, p0.y + edge * 0.5f);
    const auto at = [&](float fx, float fy) { // in the square, scaled about its centre
        return ImVec2(centre.x + (p0.x + edge * fx - centre.x) * scale, centre.y + (p0.y + edge * fy - centre.y) * scale);
    };
    if (hover > 0.004f) {
        dl->AddRectFilled(at(0.06f, 0.06f), at(0.94f, 0.94f),
                          ImGui::GetColorU32(ImVec4(0.40f, 0.66f, 1.0f, 0.16f * hover * alpha)), edge * 0.06f);
        dl->AddRect(at(0.06f, 0.06f), at(0.94f, 0.94f),
                    ImGui::GetColorU32(ImVec4(0.46f, 0.73f, 1.0f, 0.75f * hover * alpha)), edge * 0.06f, 0, 1.5f);
    }
    ImVec4 ink(0.85f, 0.72f, 0.35f, alpha);
    if (!made) {
        const ImU32 fill = ImGui::GetColorU32(ink);
        dl->AddRectFilled(at(0.16f, 0.34f), at(0.84f, 0.72f), fill, edge * 0.05f); // body
        dl->AddRectFilled(at(0.16f, 0.26f), at(0.46f, 0.36f), fill, edge * 0.04f); // tab
        return;
    }
    // The same outline, walked in dashes.
    ink = ui::ChromeInk(ink);
    const ImU32 line = ImGui::GetColorU32(ink);
    const ImVec2 corner[] = {at(0.16f, 0.72f), at(0.16f, 0.27f), at(0.43f, 0.27f), at(0.48f, 0.35f),
                             at(0.84f, 0.35f), at(0.84f, 0.72f), at(0.16f, 0.72f)};
    const float dash = std::max(3.0f, edge * 0.045f), width = std::max(1.0f, edge * 0.016f);
    float left = dash;
    bool on = true;
    for (std::size_t i = 0; i + 1 < std::size(corner); ++i) {
        const ImVec2 a = corner[i], b = corner[i + 1];
        const float length = std::hypot(b.x - a.x, b.y - a.y);
        for (float t = 0.0f; t < length;) {
            const float step = std::min(left, length - t);
            const auto along = [&](float s) {
                return ImVec2(a.x + (b.x - a.x) * s / length, a.y + (b.y - a.y) * s / length);
            };
            if (on)
                dl->AddLine(along(t), along(t + step), line, width);
            t += step;
            left -= step;
            if (left <= 0.0f) {
                on = !on;
                left = dash;
            }
        }
    }
}

void DrawFolderCover(ImDrawList* dl, const ImVec2& p0, float edge, float hover, bool pressed, float alpha, bool made,
                     ImTextureID picture) {
    const float grow = edge * (0.02f * hover - (pressed ? 0.02f : 0.0f));
    const ImVec2 a(p0.x + edge * 0.04f - grow, p0.y + edge * 0.04f - grow);
    const float size = edge * 0.92f + grow * 2.0f, tab = size * 0.09f, round = size * 0.04f;
    ImVec4 ink(0.85f, 0.72f, 0.35f, alpha);
    // One the game does not have is paler, as its dashes are where it has no picture.
    if (made)
        ink = ImVec4(0.58f, 0.52f, 0.36f, alpha);
    const auto lit = [&](float from, float to) { return from + (to - from) * 0.4f * hover; };
    const ImU32 fill = ImGui::GetColorU32(ImVec4(lit(ink.x, 1.0f), lit(ink.y, 0.90f), lit(ink.z, 0.55f), alpha));
    dl->AddRectFilled(a, ImVec2(a.x + size * 0.44f, a.y + tab * 2.0f), fill, round);
    dl->AddRectFilled(ImVec2(a.x, a.y + tab), ImVec2(a.x + size, a.y + size), fill, round);
    // The picture is square: what does not fit is cut above and below.
    const float rim = std::max(2.0f, size * 0.03f), high = size - tab - rim * 2.0f, wide = size - rim * 2.0f;
    const float cut = (1.0f - high / wide) * 0.5f;
    const ImVec2 q0(a.x + rim, a.y + tab + rim);
    dl->AddImage(picture, q0, ImVec2(q0.x + wide, q0.y + high), ImVec2(0.0f, cut), ImVec2(1.0f, 1.0f - cut),
                 ImGui::GetColorU32(ImVec4(1.0f, 1.0f, 1.0f, alpha)));
}

void DrawArrow(ImDrawList* dl, const ImVec2& p, float size, bool open, ImU32 color) {
    const ImVec2 c(p.x + size * 0.5f, p.y + size * 0.5f);
    const float r = size * 0.28f;
    if (open)
        dl->AddTriangleFilled(ImVec2(c.x - r, c.y - r * 0.6f), ImVec2(c.x + r, c.y - r * 0.6f),
                              ImVec2(c.x, c.y + r * 0.8f), color);
    else
        dl->AddTriangleFilled(ImVec2(c.x - r * 0.6f, c.y - r), ImVec2(c.x + r * 0.8f, c.y),
                              ImVec2(c.x - r * 0.6f, c.y + r), color);
}

ImVec2 DrawBadge(ImDrawList* dl, const ImVec2& corner, const char* text, float alpha, bool lit) {
    const ImVec2 pad(ui::Dp(5.0f), ui::Dp(1.0f));
    const ImVec2 words = ImGui::CalcTextSize(text);
    const ImVec2 size(words.x + pad.x * 2.0f, words.y + pad.y * 2.0f);
    const ImVec2 p0(corner.x - size.x, corner.y);
    // Over a picture, whose colours are anybody's: a plate of its own.
    dl->AddRectFilled(p0, ImVec2(corner.x, corner.y + size.y),
                      ImGui::GetColorU32(lit ? ImVec4(0.20f, 0.42f, 0.70f, 0.95f * alpha)
                                             : ImVec4(0.08f, 0.09f, 0.11f, 0.82f * alpha)),
                      size.y * 0.35f);
    dl->AddText(ImVec2(p0.x + pad.x, p0.y + pad.y), ImGui::GetColorU32(ImVec4(0.92f, 0.94f, 0.97f, alpha)), text);
    return size;
}

ImU32 ChangeInk(io::StorageChange change, float alpha) {
    const ImVec4 ink = change == io::StorageChange::New ? ImVec4(0.45f, 0.85f, 0.50f, alpha)
                                                        : ImVec4(0.95f, 0.75f, 0.35f, alpha);
    return ImGui::GetColorU32(ui::ChromeInk(ink));
}

float SwitchOfTwoWidth(const char* a, const char* b) {
    return ImGui::CalcTextSize(a).x + ImGui::CalcTextSize(b).x + ImGui::GetStyle().FramePadding.x * 4.0f;
}

bool SwitchOfTwo(const char* id, const char* a, const char* b, bool& first) {
    bool changed = false;
    ImGui::PushID(id);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, ImGui::GetStyle().ItemSpacing.y));
    const auto half = [&](const char* label, bool on) {
        // The half in use wears the pressed colour, whatever the pointer does.
        const ImVec4 ground = ImGui::GetStyleColorVec4(on ? ImGuiCol_ButtonActive : ImGuiCol_FrameBg);
        ImGui::PushStyleColor(ImGuiCol_Button, ground);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered,
                              on ? ground : ImGui::GetStyleColorVec4(ImGuiCol_FrameBgHovered));
        if (!on)
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        const bool pressed = ImGui::SmallButton(label);
        ImGui::PopStyleColor(on ? 2 : 3);
        return pressed && !on;
    };
    ImGui::BeginGroup();
    if (half(a, first)) {
        first = changed = true;
    }
    ImGui::SameLine();
    if (half(b, !first) && !changed) {
        first = false;
        changed = true;
    }
    ImGui::EndGroup();
    ImGui::PopStyleVar();
    ImGui::PopID();
    return changed;
}

} // namespace whiteout::flakes::tools
