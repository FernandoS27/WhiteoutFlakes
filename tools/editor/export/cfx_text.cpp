#include "cfx_text.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>

namespace whiteout::flakes {

void CfxWriter::Line(std::string_view text) {
    text_.append(static_cast<std::size_t>(depth_) * 4, ' ');
    text_.append(text);
    text_ += '\n';
}

void CfxWriter::Open(std::string_view head) {
    Line(std::string(head) + " {");
    ++depth_;
}

void CfxWriter::Close() {
    if (depth_ > 0) {
        --depth_;
    }
    Line("}");
}

void CfxWriter::Blank() {
    text_ += '\n';
}

void CfxOpenLook(CfxWriter& w, std::string_view geometry, bool distorts) {
    if (distorts) {
        w.Line("material = \"Popcorn/Library/PopcornFXCore/Materials/Distortion_" + std::string(geometry) + ".pkma\";");
        w.Line("Distortion = true;");
        return;
    }
    w.Line("Transparent = true;");
    w.Line("Diffuse = true;");
}

void CfxBlend(CfxWriter& w, std::string_view type, bool sorted, bool distorts) {
    if (distorts) {
        return;
    }
    if (!type.empty()) {
        w.Line("Transparent.Type = " + std::string(type) + ";");
    }
    if (sorted) {
        w.Line("Transparent.SortMode = 1;");
    }
}

std::string CfxFloat(f32 value) {
    if (std::isnan(value)) {
        return "0.0";
    }
    if (std::isinf(value)) {
        return value > 0.0f ? "inf" : "-inf";
    }
    char buffer[48];
    const auto result = std::to_chars(buffer, buffer + sizeof(buffer), value);
    std::string text(buffer, result.ptr);
    if (text.find_first_of(".eE") == std::string::npos) {
        text += ".0";
    }
    return text;
}

std::string CfxVec3(f32 x, f32 y, f32 z) {
    return "#f32x3(" + CfxFloat(x) + ", " + CfxFloat(y) + ", " + CfxFloat(z) + ")";
}

bool CfxReserved(std::string_view word) {
    static constexpr std::array<std::string_view, 28> kReserved = {
        "let",   "store", "do",   "void",  "true", "false", "nan",       "inf",   "neg",   "lnot",
        "select", "swz",  "ctor", "reint", "conv", "reg",   "call",      "raw",   "ext",   "as",
        "transmute", "self", "scene", "effect", "radians", "fast", "std", "Wc3"};
    if (std::find(kReserved.begin(), kReserved.end(), word) != kReserved.end()) {
        return true;
    }
    // The compiler's own temporaries: `v` and digits.
    return word.size() > 1 && word[0] == 'v' &&
           std::all_of(word.begin() + 1, word.end(), [](char c) { return c >= '0' && c <= '9'; });
}

std::string CfxIdent(std::string_view prefix, std::string_view name) {
    std::string out(prefix);
    for (const char c : name) {
        const bool keep = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                          c == '_';
        out += keep ? c : '_';
    }
    if (out.empty() || (out[0] >= '0' && out[0] <= '9') || CfxReserved(out)) {
        out = "w_" + out;
    }
    return out;
}

std::string CfxCurve(std::string_view name, u32 channels, const std::vector<CfxCurveKey>& keys) {
    CfxWriter w;
    w.Open("sampler " + std::string(name) + " : Curve");
    if (channels != 1) {
        w.Line("ValueType = " + std::to_string(channels) + ";");
    }
    w.Line("Interpolator = Linear;");
    w.Open("keys " + std::to_string(keys.size()));
    for (const CfxCurveKey& key : keys) {
        std::string line = CfxFloat(key.time) + " = ";
        if (channels == 1) {
            line += CfxFloat(key.values.empty() ? 0.0f : key.values[0]);
        } else {
            line += "(";
            for (u32 c = 0; c < channels; ++c) {
                line += (c ? ", " : "") + CfxFloat(c < key.values.size() ? key.values[c] : 0.0f);
            }
            line += ")";
        }
        w.Line(line);
    }
    w.Close();
    w.Close();
    return w.Text();
}

namespace {

std::vector<f32> Extrapolate(const std::vector<f32>& a, const std::vector<f32>& b, f32 ta, f32 tb,
                             f32 at) {
    std::vector<f32> out(a.size());
    const f32 span = tb - ta;
    const f32 pct = span != 0.0f ? (at - ta) / span : 0.0f;
    for (std::size_t c = 0; c < a.size(); ++c) {
        out[c] = (c < b.size() ? b[c] - a[c] : 0.0f) * pct + a[c];
    }
    return out;
}

} // namespace

std::vector<CfxCurveKey> CfxLifetimeKeys(const std::vector<f32>& times,
                                         const std::vector<std::vector<f32>>& values) {
    std::vector<CfxCurveKey> keys;
    const std::size_t n = std::min(times.size(), values.size());
    if (n == 0) {
        return keys;
    }
    if (n == 1) {
        keys.push_back({0.0f, values[0]});
        return keys;
    }
    if (n == 2) {
        keys.push_back({0.0f, values[0]});
        keys.push_back({1.0f, values[1]});
        return keys;
    }
    if (n == 3) {
        keys.push_back({0.0f, values[0]});
        keys.push_back({times[1], values[1]});
        keys.push_back({1.0f, values[2]});
    } else {
        if (times[0] > 0.0f) {
            keys.push_back({0.0f, Extrapolate(values[0], values[1], times[0], times[1], 0.0f)});
        }
        for (std::size_t k = 0; k < n; ++k) {
            keys.push_back({times[k], values[k]});
        }
        if (times[n - 1] < 1.0f) {
            keys.push_back(
                {1.0f, Extrapolate(values[n - 2], values[n - 1], times[n - 2], times[n - 1], 1.0f)});
        }
    }
    // A curve's times rise strictly; a key standing on the one before it moves
    // up by the smallest step there is.
    for (std::size_t k = 1; k < keys.size(); ++k) {
        if (keys[k].time <= keys[k - 1].time) {
            keys[k].time = std::nextafter(keys[k - 1].time, 2.0f);
        }
    }
    return keys;
}

u64 ContentHash(std::vector<std::pair<std::string, std::string>> files) {
    std::sort(files.begin(), files.end());
    u64 hash = 14695981039346656037ull;
    const auto feed = [&hash](std::string_view bytes) {
        for (const char c : bytes) {
            hash ^= static_cast<unsigned char>(c);
            hash *= 1099511628211ull;
        }
        hash ^= 0;
        hash *= 1099511628211ull;
    };
    for (const auto& [path, text] : files) {
        feed(path);
        feed(text);
    }
    return hash;
}

} // namespace whiteout::flakes
