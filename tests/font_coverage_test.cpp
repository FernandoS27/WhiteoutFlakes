// ============================================================================
// The fonts the viewer bakes (tools/common/imgui_theme.cpp), on the CPU with no
// device. Every letter of every alphabet a language pack can be written in is
// in the atlas; the 11 shipped catalogs draw from the fonts they drew from
// before; and the atlas fits 8192 x 8192, WebGPU's default limit and the
// smallest among our backends, up to a 300 % display; and a rebuild bakes a
// catalog written after the first bake (LANGUAGE_PACKS_PLAN.md P3). It also writes
// font_proof.png beside the test: a line per script after SC's own Latin, at
// 100 % and 200 %, which is what each merged font's scale is set by
// (LANGUAGE_PACKS_PLAN.md P1).
// ============================================================================

#include "imgui_theme.h"

#include "whiteout/textures/png/writer.h"
#include "whiteout/textures/texture.h"

#include <catch2/catch_test_macros.hpp>

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

using namespace whiteout::flakes;
namespace fs = std::filesystem;

namespace {

std::vector<unsigned> CodePoints(std::string_view utf8) {
    std::vector<unsigned> out;
    const char* p = utf8.data();
    const char* end = p + utf8.size();
    while (p < end) {
        unsigned c = 0;
        p += ImTextCharFromUtf8(&c, p, end);
        out.push_back(c);
    }
    return out;
}

std::vector<unsigned> CodePoints(const char8_t* utf8) {
    return CodePoints(std::string_view(reinterpret_cast<const char*>(utf8)));
}

// One baked atlas at a display scale, in a context of its own.
struct Atlas {
    explicit Atlas(float scale) : ctx(ImGui::CreateContext()) {
        ImGui::SetCurrentContext(ctx);
        FontExtras extras;
        extras.catalogDirs = {WDX_LANG_DIR};
        ApplyImGuiDpiScale(scale, WDX_FONTS_DIR, extras);
        ImFontAtlas* fonts = ImGui::GetIO().Fonts;
        fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
        font = fonts->Fonts[0];
        baked = font->GetFontBaked(font->LegacySize);
        // What the bake left out stays out: a lookup here must not load it.
        font->Flags |= ImFontFlags_NoLoadGlyphs;
    }
    ~Atlas() { ImGui::DestroyContext(ctx); }
    Atlas(const Atlas&) = delete;
    Atlas& operator=(const Atlas&) = delete;

    /// The source loaded from @p file, -1 when there is none.
    int Source(std::string_view file) const {
        for (int i = 0; i < font->Sources.Size; ++i)
            if (std::string_view(font->Sources[i]->Name).starts_with(file))
                return i;
        return -1;
    }
    /// Whether @p source's font has a glyph for @p c, baked or not.
    bool Has(int source, unsigned c) const {
        ImFontConfig* src = font->Sources[source];
        const ImFontLoader* loader = src->FontLoader ? src->FontLoader : font->OwnerAtlas->FontLoader;
        return loader->FontSrcContainsGlyph(font->OwnerAtlas, src, static_cast<ImWchar>(c));
    }
    /// The baked glyph for @p c, null when the bake left it out.
    const ImFontGlyph* Glyph(unsigned c) const {
        const auto w = static_cast<ImWchar>(c);
        return baked->IsGlyphLoaded(w) ? baked->FindGlyphNoFallback(w) : nullptr;
    }

    ImGuiContext* ctx;
    unsigned char* pixels = nullptr;
    int width = 0;
    int height = 0;
    ImFont* font = nullptr;
    ImFontBaked* baked = nullptr;
};

struct Alphabet {
    const char* name;
    const char8_t* letters;
};

// Design §2.1's languages, both columns: what draws today and what did not.
const Alphabet kAlphabets[] = {
    {"Basic Latin", u8"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789"},
    {"Spanish", u8"ÁÉÍÑÓÚÜáéíñóúü¡¿"},
    {"French", u8"ÀÂÆÇÈÉÊËÎÏÔŒÙÛÜŸàâæçèéêëîïôœùûüÿ"},
    {"Italian", u8"ÀÈÉÌÒÙàèéìòù"},
    {"Portuguese", u8"ÁÂÃÀÇÉÊÍÓÔÕÚáâãàçéêíóôõú"},
    {"German", u8"ÄÖÜẞäöüß"},
    {"Dutch", u8"ĲĳËÏëï"},
    {"Nordic", u8"ÆØÅæøåÄÖäö"},
    {"Icelandic", u8"ÁÐÉÍÓÚÝÞÆÖáðéíóúýþæö"},
    {"Vietnamese", u8"ĂÂĐÊÔƠƯăâđêôơưÀÁÃÈÉÌÍÒÓÕÙÚÝàáãèéìíòóõùúý"
                   u8"ẠẢẤẦẨẪẬẮẰẲẴẶẸẺẼẾỀỂỄỆỈỊỌỎỐỒỔỖỘỚỜỞỠỢỤỦỨỪỬỮỰỲỴỶỸ"
                   u8"ạảấầẩẫậắằẳẵặẹẻẽếềểễệỉịọỏốồổỗộớờởỡợụủứừửữựỳỵỷỹ"},
    {"Polish", u8"ĄĆĘŁŃÓŚŹŻąćęłńóśźż"},
    {"Czech", u8"ÁČĎÉĚÍŇÓŘŠŤÚŮÝŽáčďéěíňóřšťúůýž"},
    {"Slovak", u8"ÁÄČĎÉÍĹĽŇÓÔŔŠŤÚÝŽáäčďéíĺľňóôŕšťúýž"},
    {"Hungarian", u8"ÁÉÍÓÖŐÚÜŰáéíóöőúüű"},
    {"Romanian", u8"ĂÂÎȘȚăâîșț"},
    {"Turkish", u8"ÇĞİÖŞÜçğıöşü"},
    {"Croatian", u8"ČĆĐŠŽčćđšž"},
    {"Slovene", u8"ČŠŽčšž"},
    {"Latvian", u8"ĀČĒĢĪĶĻŅŠŪŽāčēģīķļņšūž"},
    {"Lithuanian", u8"ĄČĘĖĮŠŲŪŽąčęėįšųūž"},
    {"Estonian", u8"ÄÕÖÜŠŽäõöüšž"},
    {"Greek", u8"ΑΒΓΔΕΖΗΘΙΚΛΜΝΞΟΠΡΣΤΥΦΧΨΩαβγδεζηθικλμνξοπρσςτυφχψω"
              u8"ΆΈΉΊΌΎΏΪΫάέήίόύώϊϋΐΰ"},
    {"Russian", u8"АБВГДЕЁЖЗИЙКЛМНОПРСТУФХЦЧШЩЪЫЬЭЮЯабвгдеёжзийклмнопрстуфхцчшщъыьэюя"},
    {"Ukrainian", u8"ҐЄІЇґєії"},
    {"Belarusian", u8"ЎўІі"},
    {"Serbian", u8"ЂЈЉЊЋЏђјљњћџ"},
    {"Macedonian", u8"ЃЅЌѓѕќ"},
    {"Kazakh", u8"ӘҒҚҢӨҰҮҺІәғқңөұүһі"},
    {"Armenian", u8"ԱԲԳԴԵԶԷԸԹԺԻԼԽԾԿՀՁՂՃՄՅՆՇՈՉՊՋՌՍՎՏՐՑՒՓՔՕՖ"
                 u8"աբգդեզէըթժիլխծկհձղճմյնշոչպջռսվտրցւփքօֆև՚՛՜՝՞։"},
    {"Georgian", u8"აბგდევზთიკლმნოპჟრსტუფქღყშჩცძწჭხჯჰ"},
    {"Thai", u8"กขฃคฅฆงจฉชซฌญฎฏฐฑฒณดตถทธนบปผฝพฟภมยรฤลฦวศษสหฬอฮ"
             u8"ะัาำิีึืฺุู฿เแโใไๅๆ็่้๊๋์ํ๎๐๑๒๓๔๕๖๗๘๙"},
    {"Devanagari", u8"ऄअआइईउऊऋऌऍऎएऐऑऒओऔकखगघङचछजझञटठडढणतथदधनऩपफबभमयरऱलळऴवशषसह"
                   u8"़ऽािीुूृॄॅॆेैॉॊोौ्ॐ॒॑क़ख़ग़ज़ड़ढ़फ़य़ॠॡॢॣ।॥०१२३४५६७८९"},
    {"Arabic", u8"ءآأؤإئابةتثجحخدذرزسشصضطظعغفقكلمنهوىي"
               u8"ًٌٍَُِّْ٠١٢٣٤٥٦٧٨٩،؛؟"},
    {"Persian", u8"پچژکگی۰۱۲۳۴۵۶۷۸۹"},
    {"Urdu", u8"ٹڈڑںھہےۓ"},
    {"Hebrew", u8"אבגדהוזחטיךכלםמןנסעףפץצקרשתְֱֲֳִֵֶַָֹֻּ"},
};

// The whole blocks imgui_theme.cpp merges, by the font that draws them.
struct Block {
    const char* font;
    unsigned first;
    unsigned last;
};
const Block kBlocks[] = {
    {"SourceSans3-Medium.ttf", 0x0100, 0x024F},        {"SourceSans3-Medium.ttf", 0x0300, 0x036F},
    {"SourceSans3-Medium.ttf", 0x0370, 0x03FF},        {"SourceSans3-Medium.ttf", 0x0400, 0x052F},
    {"SourceSans3-Medium.ttf", 0x1E00, 0x1EFF},        {"NotoSansArmenian-Medium.ttf", 0x0530, 0x058F},
    {"NotoSansGeorgian-Medium.ttf", 0x10A0, 0x10FF},   {"NotoSansThai-Medium.ttf", 0x0E00, 0x0E7F},
    {"NotoSansDevanagari-Medium.ttf", 0x0900, 0x097F}, {"NotoSansArabicUI-Medium.ttf", 0x0600, 0x06FF},
    {"NotoSansHebrew-Medium.ttf", 0x0590, 0x05FF},
};

std::string Hex(unsigned c) {
    char buf[16];
    std::snprintf(buf, sizeof(buf), "U+%04X ", c);
    return buf;
}

// Every letter kAlphabets lists that the atlas left out, by alphabet.
std::string MissingLetters(const Atlas& atlas) {
    std::string missing;
    for (const Alphabet& a : kAlphabets)
        for (unsigned c : CodePoints(a.letters))
            if (!atlas.Glyph(c))
                missing += std::string(a.name) + " " + Hex(c);
    return missing;
}

// Every character of the shipped catalogs.
std::set<unsigned> CatalogCharacters() {
    std::set<unsigned> out;
    for (const auto& entry : fs::directory_iterator(WDX_LANG_DIR)) {
        if (entry.path().extension() != ".ini")
            continue;
        std::ifstream f(entry.path(), std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        for (unsigned c : CodePoints(text))
            if (c >= 0x20)
                out.insert(c);
    }
    return out;
}

} // namespace

TEST_CASE("Every letter of every alphabet a pack can be written in is baked") {
    Atlas atlas(1.0f);
    REQUIRE(atlas.Source("NotoSansSC-Medium.ttf") == 0);
    REQUIRE(atlas.Source("NotoSansKR-Medium.ttf") == 1);
    CHECK(MissingLetters(atlas).empty());
    INFO(MissingLetters(atlas));
}

TEST_CASE("Each merged font's blocks are baked whole") {
    Atlas atlas(1.0f);
    for (const Block& b : kBlocks) {
        const int src = atlas.Source(b.font);
        INFO(b.font);
        REQUIRE(src >= 2);
        std::string missing;
        int drawn = 0;
        for (unsigned c = b.first; c <= b.last; ++c) {
            if (!atlas.Has(src, c))
                continue;
            ++drawn;
            if (!atlas.Glyph(c))
                missing += Hex(c);
        }
        INFO(missing);
        CHECK(missing.empty());
        CHECK(drawn > 0);
    }
}

TEST_CASE("The shipped catalogs draw from SC and KR, as before") {
    Atlas atlas(1.0f);
    std::string moved;
    for (unsigned c : CatalogCharacters()) {
        if (!atlas.Has(0, c) && !atlas.Has(1, c))
            continue;
        const ImFontGlyph* g = atlas.Glyph(c);
        if (!g || g->SourceIdx > 1)
            moved += Hex(c);
    }
    INFO(moved);
    CHECK(moved.empty());
}

TEST_CASE("The atlas fits 8192 x 8192 at 100, 200 and 300 percent") {
    const std::set<unsigned> catalog = CatalogCharacters();
    for (float scale : {1.0f, 2.0f, 3.0f}) {
        Atlas atlas(scale);
        std::printf("font atlas at %.0f%%: %d x %d, %d glyphs\n", scale * 100.0f, atlas.width, atlas.height,
                    atlas.baked->Glyphs.Size);
        INFO("scale " << scale);
        CHECK(atlas.width <= 8192);
        CHECK(atlas.height <= 8192);
        // A full atlas drops glyphs rather than failing: nothing may be left out.
        CHECK(MissingLetters(atlas).empty());
        std::string dropped;
        for (unsigned c : catalog)
            if ((atlas.Has(0, c) || atlas.Has(1, c)) && !atlas.Glyph(c))
                dropped += Hex(c);
        INFO(dropped);
        CHECK(dropped.empty());
    }
}

TEST_CASE("A rebuild bakes the letters of a catalog written since") {
    const fs::path packs = fs::temp_directory_path() / "wdx_font_rebuild_test";
    fs::remove_all(packs);
    fs::create_directories(packs);
    ImGuiContext* ctx = ImGui::CreateContext();
    ImGui::SetCurrentContext(ctx);
    FontExtras extras;
    extras.catalogDirs = {WDX_LANG_DIR, packs.string()};
    ApplyImGuiDpiScale(1.0f, WDX_FONTS_DIR, extras);
    const auto bake = [] {
        unsigned char* pixels = nullptr;
        int w = 0, h = 0;
        ImGui::GetIO().Fonts->GetTexDataAsRGBA32(&pixels, &w, &h);
        ImFont* font = ImGui::GetIO().Fonts->Fonts[0];
        return std::pair{font, font->GetFontBaked(font->LegacySize)};
    };
    auto [font, baked] = bake();

    // A Han character SC draws that no shipped catalog holds, so the first
    // bake left it out.
    unsigned han = 0;
    for (unsigned c = 0x4E00; c <= 0x9FFF && !han; ++c)
        if (font->IsGlyphInFont(static_cast<ImWchar>(c)) && !baked->IsGlyphLoaded(static_cast<ImWchar>(c)))
            han = c;
    REQUIRE(han != 0);
    std::printf("rebuild: U+%04X, left out by the first bake\n", han);
    char utf8[5] = {};
    ImTextCharToUtf8(utf8, han);
    // Malayalam, which no bundled font has: never a letter a rebuild could add.
    const std::string text = std::string(utf8) + reinterpret_cast<const char*>(u8"അ");
    CHECK(MissingGlyphs(text) == std::vector<unsigned>{han});

    std::ofstream(packs / "xx.ini", std::ios::binary) << "language.name=" << utf8 << "\n";
    const int sources = font->Sources.Size;
    RebuildFontAtlas();
    std::tie(font, baked) = bake();
    CHECK(baked->IsGlyphLoaded(static_cast<ImWchar>(han)));
    CHECK(MissingGlyphs(text).empty());
    // The old fonts went: the same fonts again, not a second set beside them.
    CHECK(ImGui::GetIO().Fonts->Fonts.Size == 1);
    CHECK(font->Sources.Size == sources);

    // What Install Language Pack reports: Malayalam and an emoji past ImWchar,
    // not the Han letter, Polish, a joiner or a direction mark, which draw.
    const std::string pack = text + reinterpret_cast<const char*>(u8"ł‍‏😀 അ");
    CHECK(UndrawableGlyphs(pack) == std::vector<unsigned>{0x0D05, 0x1F600});

    ImGui::DestroyContext(ctx);
    fs::remove_all(packs);
}

namespace {

// Each line opens with SC's own Latin, so every script's height is read
// against it.
const char8_t* const kProofLines[] = {
    u8"Hxgp Latin: Zażółć gęślą jaźń. Příliš žluťoučký kůň úpěl ďábelské ódy.",
    u8"Hxgp Latin: Ağaç ışığı İstanbul. Șoseaua țării. Tiếng Việt. Ĳsselmeer. Őrült Ünő.",
    u8"Hxgp Greek: Ελληνικά άέήίόύώ ΐΰ. Cyrillic: Українська ґєії. Српски ђјљњћџ. Қазақ әғқңөұүһ.",
    u8"Hxgp Armenian: Հայերեն լեզու, Երևան",
    u8"Hxgp Georgian: ქართული ენა, თბილისი",
    u8"Hxgp Thai: ภาษาไทย สวัสดีครับ ปิ่น ญู ฎู",
    u8"Hxgp Devanagari: हिन्दी भाषा नमस्ते ॐ",
    u8"Hxgp Arabic: العربية فارسی اردو ١٢٣",
    u8"Hxgp Hebrew: עברית שָׁלוֹם",
    u8"Hxgp CJK: 中文 漢字 日本語 한국어",
};

struct Rgb {
    float r, g, b;
};

class Sheet {
public:
    Sheet(int w, int h) : w_(w), h_(h), px_(static_cast<size_t>(w) * h, Rgb{0.11f, 0.12f, 0.14f}) {}

    void Fill(int x0, int y0, int x1, int y1, Rgb c) {
        for (int y = std::max(y0, 0); y < std::min(y1, h_); ++y)
            for (int x = std::max(x0, 0); x < std::min(x1, w_); ++x)
                px_[static_cast<size_t>(y) * w_ + x] = c;
    }
    void Blend(int x, int y, float a, Rgb c) {
        if (x < 0 || y < 0 || x >= w_ || y >= h_ || a <= 0.0f)
            return;
        Rgb& d = px_[static_cast<size_t>(y) * w_ + x];
        d = {d.r + (c.r - d.r) * a, d.g + (c.g - d.g) * a, d.b + (c.b - d.b) * a};
    }
    bool Write(const fs::path& path) const {
        using whiteout::textures::PixelFormat;
        using whiteout::textures::Texture;
        Texture t = Texture::create2D(PixelFormat::RGBA8, static_cast<uint32_t>(w_), static_cast<uint32_t>(h_), 1);
        auto dst = t.mipData(0);
        for (size_t i = 0; i < px_.size(); ++i) {
            const auto byte = [](float v) { return static_cast<uint8_t>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); };
            dst[i * 4 + 0] = byte(px_[i].r);
            dst[i * 4 + 1] = byte(px_[i].g);
            dst[i * 4 + 2] = byte(px_[i].b);
            dst[i * 4 + 3] = 255;
        }
        whiteout::textures::png::Writer writer;
        return writer.write(path.string(), t) && !writer.hasIssues();
    }

private:
    int w_, h_;
    std::vector<Rgb> px_;
};

// The atlas's alpha at a texel position, bilinear, as the GPU samples it.
float SampleAlpha(const Atlas& atlas, float tx, float ty) {
    const auto at = [&](int x, int y) {
        x = std::clamp(x, 0, atlas.width - 1);
        y = std::clamp(y, 0, atlas.height - 1);
        return atlas.pixels[(static_cast<size_t>(y) * atlas.width + x) * 4 + 3] / 255.0f;
    };
    tx -= 0.5f;
    ty -= 0.5f;
    const int x = static_cast<int>(std::floor(tx));
    const int y = static_cast<int>(std::floor(ty));
    const float fx = tx - x;
    const float fy = ty - y;
    return (at(x, y) * (1 - fx) + at(x + 1, y) * fx) * (1 - fy) + (at(x, y + 1) * (1 - fx) + at(x + 1, y + 1) * fx) * fy;
}

// Draws @p text with its top at @p top, over the band one line of the font
// fills, with the baseline marked. A glyph the bake left out is a red box.
int DrawLine(Sheet& sheet, const Atlas& atlas, int left, int top, const char8_t* text, bool measureOnly) {
    const float size = atlas.baked->Size;
    if (!measureOnly) {
        sheet.Fill(left, top, left + 4000, top + static_cast<int>(size), {0.16f, 0.18f, 0.22f});
        const int base = top + static_cast<int>(std::lround(atlas.baked->Ascent));
        sheet.Fill(left, base, left + 4000, base + 1, {0.30f, 0.24f, 0.18f});
    }
    float pen = static_cast<float>(left);
    for (unsigned c : CodePoints(text)) {
        const ImFontGlyph* g = atlas.Glyph(c);
        if (!g) {
            if (!measureOnly)
                sheet.Fill(static_cast<int>(pen) + 1, top + 2, static_cast<int>(pen + size * 0.5f) - 1,
                           top + static_cast<int>(size) - 2, {0.8f, 0.1f, 0.1f});
            pen += size * 0.5f;
            continue;
        }
        if (!measureOnly && g->Visible) {
            const float x0 = pen + g->X0, y0 = top + g->Y0, x1 = pen + g->X1, y1 = top + g->Y1;
            for (int y = static_cast<int>(std::floor(y0)); y < static_cast<int>(std::ceil(y1)); ++y)
                for (int x = static_cast<int>(std::floor(x0)); x < static_cast<int>(std::ceil(x1)); ++x) {
                    const float u = g->U0 + (x + 0.5f - x0) / (x1 - x0) * (g->U1 - g->U0);
                    const float v = g->V0 + (y + 0.5f - y0) / (y1 - y0) * (g->V1 - g->V0);
                    if (u < g->U0 || u > g->U1 || v < g->V0 || v > g->V1)
                        continue;
                    sheet.Blend(x, y, SampleAlpha(atlas, u * atlas.width, v * atlas.height), {0.92f, 0.93f, 0.95f});
                }
        }
        pen += g->AdvanceX;
    }
    return static_cast<int>(std::ceil(pen)) - left;
}

} // namespace

TEST_CASE("The proof sheet is written") {
    Atlas one(1.0f);
    int width = 0;
    Sheet probe(1, 1);
    for (const char8_t* line : kProofLines)
        width = std::max(width, DrawLine(probe, one, 0, 0, line, true));
    const float size1 = one.baked->Size;
    const int gap = 12;
    const int height1 = static_cast<int>(std::size(kProofLines) * (size1 * 1.6f));

    const int sheetW = width * 2 + gap * 2;
    const int sheetH = gap + height1 + gap + height1 * 2 + gap;
    Sheet sheet(sheetW, sheetH);
    int top = gap;
    for (const char8_t* line : kProofLines) {
        DrawLine(sheet, one, gap, top, line, false);
        top += static_cast<int>(size1 * 1.6f);
    }
    {
        Atlas two(2.0f);
        top += gap;
        for (const char8_t* line : kProofLines) {
            DrawLine(sheet, two, gap, top, line, false);
            top += static_cast<int>(two.baked->Size * 1.6f);
        }
    }
    const fs::path out = fs::path(WDX_TEST_OUTPUT_DIR) / "font_proof.png";
    INFO(out.string());
    CHECK(sheet.Write(out));
    std::printf("font proof: %s\n", out.string().c_str());
}
