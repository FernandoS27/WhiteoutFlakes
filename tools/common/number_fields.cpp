#include "number_fields.h"

#include <imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>

namespace whiteout::flakes::ui {

namespace {

constexpr int kMostParts = 4;

/// The types a double holds every value of.
bool Whole(ImGuiDataType type) {
    return type < ImGuiDataType_S64;
}

template <class T>
T Read(const void* p) {
    T v;
    std::memcpy(&v, p, sizeof(T));
    return v;
}

double AsDouble(ImGuiDataType type, const void* p) {
    switch (type) {
    case ImGuiDataType_S8:
        return Read<std::int8_t>(p);
    case ImGuiDataType_U8:
        return Read<std::uint8_t>(p);
    case ImGuiDataType_S16:
        return Read<std::int16_t>(p);
    case ImGuiDataType_U16:
        return Read<std::uint16_t>(p);
    case ImGuiDataType_S32:
        return Read<std::int32_t>(p);
    case ImGuiDataType_U32:
        return Read<std::uint32_t>(p);
    case ImGuiDataType_Float:
        return Read<float>(p);
    default:
        return Read<double>(p);
    }
}

template <class T>
void Fit(double v, void* p) {
    const double held =
        std::clamp(std::round(v), static_cast<double>(std::numeric_limits<T>::lowest()),
                   static_cast<double>(std::numeric_limits<T>::max()));
    const T value = static_cast<T>(held);
    std::memcpy(p, &value, sizeof(T));
}

void StoreWhole(ImGuiDataType type, double v, void* p) {
    switch (type) {
    case ImGuiDataType_S8:
        return Fit<std::int8_t>(v, p);
    case ImGuiDataType_U8:
        return Fit<std::uint8_t>(v, p);
    case ImGuiDataType_S16:
        return Fit<std::int16_t>(v, p);
    case ImGuiDataType_U16:
        return Fit<std::uint16_t>(v, p);
    case ImGuiDataType_S32:
        return Fit<std::int32_t>(v, p);
    default:
        return Fit<std::uint32_t>(v, p);
    }
}

void StoreDecimal(ImGuiDataType type, double v, void* p) {
    const float single = static_cast<float>(v);
    if (type == ImGuiDataType_Float)
        std::memcpy(p, &single, sizeof(single));
    else
        std::memcpy(p, &v, sizeof(v));
}

/// Whether @p v would be drawn as `-0.00`.
bool PrintsMinusZero(double v, const char* format) {
    if (!(std::signbit(v) && v > -1.0))
        return false;
    char trimmed[32];
    const char* bare =
        ImParseFormatTrimDecorations(format ? format : "%.3f", trimmed, sizeof(trimmed));
    if (bare[0] != '%')
        return false;
    char text[64];
    std::snprintf(text, sizeof(text), bare, v);
    return std::strpbrk(text, "123456789") == nullptr;
}

struct Limits {
    double lo = 0.0;
    double hi = 0.0;
    const double* least = nullptr;
    const double* most = nullptr;

    Limits(ImGuiDataType type, const void* from, const void* to) {
        if (from) {
            lo = AsDouble(type, from);
            least = &lo;
        }
        if (to) {
            hi = AsDouble(type, to);
            most = &hi;
        }
    }
    Limits(const Limits&) = delete;
    Limits& operator=(const Limits&) = delete;
};

/// The range a typed number is held to, once it is known to be one. ImGui
/// holds it first, which makes an `inf` the range's end and lets a `nan`
/// through; so while a field is typed in, ImGui is told of no range.
struct Hold {
    bool on = false;
    Limits range;

    Hold(ImGuiDataType type, const void* lo, const void* hi, ImGuiSliderFlags flags)
        : range(type, lo, hi) {
        const bool both = range.least && range.most;
        on = (flags & ImGuiSliderFlags_ClampOnInput) && (!both || range.lo <= range.hi) &&
             // A drag from 0 to 0 has no range, unless it is said to be one.
             (!both || range.lo != range.hi || range.lo != 0.0 ||
              (flags & ImGuiSliderFlags_ClampZeroRange));
    }
    double operator()(double v) const {
        if (!on)
            return v;
        v = range.least ? std::max(v, range.lo) : v;
        return range.most ? std::min(v, range.hi) : v;
    }
    static ImGuiSliderFlags Without(ImGuiSliderFlags flags) {
        return flags & ~ImGuiSliderFlags_AlwaysClamp;
    }
};

/// @p draw over a copy of @p v's @p parts numbers, those it changed taken back
/// when they are numbers, held to @p hold when there is one.
template <class Draw>
bool Checked(ImGuiDataType type, void* v, int parts, const char* format, const Hold* hold,
             Draw&& draw) {
    if (type != ImGuiDataType_Float && type != ImGuiDataType_Double)
        return draw(v);
    parts = std::min(parts, kMostParts);
    const std::size_t size = ImGui::DataTypeGetInfo(type)->Size;
    alignas(double) unsigned char shown[sizeof(double) * kMostParts] = {};
    unsigned char before[sizeof(shown)] = {};
    std::memcpy(shown, v, size * static_cast<std::size_t>(parts));
    for (int i = 0; i < parts; ++i)
        if (PrintsMinusZero(AsDouble(type, shown + size * i), format))
            std::memset(shown + size * i, 0, size);
    std::memcpy(before, shown, sizeof(shown));

    const bool said = draw(shown);
    bool refused = false;
    for (int i = 0; i < parts; ++i) {
        const std::size_t at = size * static_cast<std::size_t>(i);
        if (std::memcmp(shown + at, before + at, size) == 0)
            continue;
        const double typed = AsDouble(type, shown + at);
        refused = refused || !std::isfinite(typed);
        if (!std::isfinite(typed))
            continue;
        if (const double held = hold ? (*hold)(typed) : typed; held != typed)
            StoreDecimal(type, held, shown + at);
        std::memcpy(static_cast<unsigned char*>(v) + at, shown + at, size);
    }
    return said && !refused;
}

/// The same for whole numbers read as decimal ones, which is what a `1e9` or a
/// `2.5` needs: ImGui scans a whole number to its first other character.
/// @p entered: @p draw says when Enter was pressed, not when a number changed.
template <class Draw>
bool TypedWhole(ImGuiDataType type, void* v, int parts, bool entered, const Hold* hold,
                Draw&& draw) {
    parts = std::min(parts, kMostParts);
    const std::size_t size = ImGui::DataTypeGetInfo(type)->Size;
    double shown[kMostParts] = {};
    double before[kMostParts] = {};
    for (int i = 0; i < parts; ++i)
        before[i] = shown[i] = AsDouble(type, static_cast<unsigned char*>(v) + size * i);
    const bool said = draw(shown);
    bool refused = false;
    bool changed = false;
    for (int i = 0; i < parts; ++i) {
        if (shown[i] == before[i])
            continue;
        if (!std::isfinite(shown[i])) {
            refused = true;
            continue;
        }
        StoreWhole(type, hold ? (*hold)(shown[i]) : shown[i],
                   static_cast<unsigned char*>(v) + size * i);
        changed = changed || AsDouble(type, static_cast<unsigned char*>(v) + size * i) != before[i];
    }
    return entered ? said && !refused : changed;
}

/// Whether a drag or a slider of this label is being typed in. It is the whole
/// number's own widget at any other time: a slider's grab is sized by its type.
bool Typing(const char* label) {
    return ImGui::TempInputIsActive(ImGui::GetID(label));
}

/// The same of a field of @p parts, each under the ID ImGui gives it.
bool Typing(const char* label, int parts) {
    bool typing = false;
    ImGui::PushID(label);
    for (int i = 0; i < parts; ++i) {
        ImGui::PushID(i);
        typing = typing || Typing("");
        ImGui::PopID();
    }
    ImGui::PopID();
    return typing;
}

bool PlainWhole(const char* format) {
    return !format || std::strcmp(format, "%d") == 0 || std::strcmp(format, "%u") == 0;
}

} // namespace

bool DragScalar(const char* label, ImGuiDataType type, void* v, float speed, const void* lo,
                const void* hi, const char* format, ImGuiSliderFlags flags) {
    if (!Typing(label))
        return Checked(type, v, 1, format, nullptr, [&](void* shown) {
            return ImGui::DragScalar(label, type, shown, speed, lo, hi, format, flags);
        });
    const Hold hold(type, lo, hi, flags);
    flags = Hold::Without(flags);
    if (Whole(type))
        return TypedWhole(type, v, 1, false, &hold, [&](double* shown) {
            return ImGui::DragScalar(label, ImGuiDataType_Double, shown, speed, hold.range.least,
                                     hold.range.most, "%.0f", flags);
        });
    return Checked(type, v, 1, format, &hold, [&](void* shown) {
        return ImGui::DragScalar(label, type, shown, speed, lo, hi, format, flags);
    });
}

bool DragScalarN(const char* label, ImGuiDataType type, void* v, int components, float speed,
                 const void* lo, const void* hi, const char* format, ImGuiSliderFlags flags) {
    IM_ASSERT(components <= kMostParts);
    const Hold hold(type, lo, hi, flags);
    const bool typing = Typing(label, components);
    if (typing)
        flags = Hold::Without(flags);
    return Checked(type, v, components, format, typing ? &hold : nullptr, [&](void* shown) {
        return ImGui::DragScalarN(label, type, shown, components, speed, lo, hi, format, flags);
    });
}

bool DragFloat(const char* label, float* v, float speed, float lo, float hi, const char* format,
               ImGuiSliderFlags flags) {
    return DragScalar(label, ImGuiDataType_Float, v, speed, &lo, &hi, format, flags);
}

bool DragFloat2(const char* label, float v[2], float speed, float lo, float hi, const char* format,
                ImGuiSliderFlags flags) {
    return DragScalarN(label, ImGuiDataType_Float, v, 2, speed, &lo, &hi, format, flags);
}

bool DragFloat3(const char* label, float v[3], float speed, float lo, float hi, const char* format,
                ImGuiSliderFlags flags) {
    return DragScalarN(label, ImGuiDataType_Float, v, 3, speed, &lo, &hi, format, flags);
}

bool DragInt(const char* label, int* v, float speed, int lo, int hi, const char* format,
             ImGuiSliderFlags flags) {
    return DragScalar(label, ImGuiDataType_S32, v, speed, &lo, &hi, format, flags);
}

bool SliderScalar(const char* label, ImGuiDataType type, void* v, const void* lo, const void* hi,
                  const char* format, ImGuiSliderFlags flags) {
    if (!Typing(label))
        return Checked(type, v, 1, format, nullptr, [&](void* shown) {
            return ImGui::SliderScalar(label, type, shown, lo, hi, format, flags);
        });
    const Hold hold(type, lo, hi, flags);
    flags = Hold::Without(flags);
    if (Whole(type))
        return TypedWhole(type, v, 1, false, &hold, [&](double* shown) {
            return ImGui::SliderScalar(label, ImGuiDataType_Double, shown, hold.range.least,
                                       hold.range.most, "%.0f", flags);
        });
    return Checked(type, v, 1, format, &hold, [&](void* shown) {
        return ImGui::SliderScalar(label, type, shown, lo, hi, format, flags);
    });
}

bool SliderFloat(const char* label, float* v, float lo, float hi, const char* format,
                 ImGuiSliderFlags flags) {
    return SliderScalar(label, ImGuiDataType_Float, v, &lo, &hi, format, flags);
}

bool SliderAngle(const char* label, float* radians, float loDegrees, float hiDegrees,
                 const char* format, ImGuiSliderFlags flags) {
    // As ImGui's own, over the field above.
    constexpr float kPerTurn = 6.28318530717958647692f;
    float degrees = *radians * 360.0f / kPerTurn;
    if (!SliderFloat(label, &degrees, loDegrees, hiDegrees, format, flags))
        return false;
    *radians = degrees * kPerTurn / 360.0f;
    return true;
}

bool SliderInt(const char* label, int* v, int lo, int hi, const char* format,
               ImGuiSliderFlags flags) {
    return SliderScalar(label, ImGuiDataType_S32, v, &lo, &hi, format, flags);
}

bool SliderInt3(const char* label, int v[3], int lo, int hi, const char* format,
                ImGuiSliderFlags flags) {
    if (!Typing(label, 3))
        return ImGui::SliderInt3(label, v, lo, hi, format, flags);
    const Hold hold(ImGuiDataType_S32, &lo, &hi, flags);
    return TypedWhole(ImGuiDataType_S32, v, 3, false, &hold, [&](double* shown) {
        return ImGui::SliderScalarN(label, ImGuiDataType_Double, shown, 3, hold.range.least,
                                    hold.range.most, "%.0f", Hold::Without(flags));
    });
}

bool InputScalar(const char* label, ImGuiDataType type, void* v, const void* step,
                 const void* stepFast, const char* format, ImGuiInputTextFlags flags) {
    const bool entered = (flags & ImGuiInputTextFlags_EnterReturnsTrue) != 0;
    if (Whole(type) && PlainWhole(format) && !(flags & ImGuiInputTextFlags_CharsHexadecimal)) {
        const Limits steps(type, step, stepFast);
        return TypedWhole(type, v, 1, entered, nullptr, [&](double* shown) {
            return ImGui::InputScalar(label, ImGuiDataType_Double, shown, steps.least, steps.most,
                                      "%.0f", flags);
        });
    }
    return Checked(type, v, 1, format, nullptr, [&](void* shown) {
        return ImGui::InputScalar(label, type, shown, step, stepFast, format, flags);
    });
}

bool InputFloat(const char* label, float* v, float step, float stepFast, const char* format,
                ImGuiInputTextFlags flags) {
    return InputScalar(label, ImGuiDataType_Float, v, step > 0.0f ? &step : nullptr,
                       stepFast > 0.0f ? &stepFast : nullptr, format, flags);
}

bool InputFloat3(const char* label, float v[3], const char* format, ImGuiInputTextFlags flags) {
    return Checked(ImGuiDataType_Float, v, 3, format, nullptr, [&](void* shown) {
        return ImGui::InputFloat3(label, static_cast<float*>(shown), format, flags);
    });
}

bool InputInt(const char* label, int* v, int step, int stepFast, ImGuiInputTextFlags flags) {
    return InputScalar(label, ImGuiDataType_S32, v, step > 0 ? &step : nullptr,
                       stepFast > 0 ? &stepFast : nullptr,
                       (flags & ImGuiInputTextFlags_CharsHexadecimal) ? "%08X" : "%d", flags);
}

bool ColorEdit3(const char* label, float colour[3], ImGuiColorEditFlags flags) {
    return Checked(ImGuiDataType_Float, colour, 3, nullptr, nullptr, [&](void* shown) {
        return ImGui::ColorEdit3(label, static_cast<float*>(shown), flags);
    });
}

bool ColorEdit4(const char* label, float colour[4], ImGuiColorEditFlags flags) {
    return Checked(ImGuiDataType_Float, colour, 4, nullptr, nullptr, [&](void* shown) {
        return ImGui::ColorEdit4(label, static_cast<float*>(shown), flags);
    });
}

bool ReadNumber(const char* text, ImGuiDataType type, void* v, const char* format) {
    if (Whole(type) && !PlainWhole(format)) {
        // Over two different words: a text that is a number makes them one.
        std::uint32_t read[2] = {0, 1};
        for (std::uint32_t& word : read)
            ImGui::DataTypeApplyFromText(text, type, &word, format, nullptr);
        if (read[0] != read[1])
            return false;
        std::memcpy(v, &read[0], ImGui::DataTypeGetInfo(type)->Size);
        return true;
    }
    IM_ASSERT(type != ImGuiDataType_S64 && type != ImGuiDataType_U64);
    double number = std::numeric_limits<double>::quiet_NaN();
    ImGui::DataTypeApplyFromText(text, ImGuiDataType_Double, &number, "%lf", nullptr);
    if (type == ImGuiDataType_Float &&
        std::abs(number) > static_cast<double>(std::numeric_limits<float>::max()))
        return false;
    if (!std::isfinite(number))
        return false;
    if (Whole(type)) {
        StoreWhole(type, number, v);
    } else {
        StoreDecimal(type, number, v);
    }
    return true;
}

} // namespace whiteout::flakes::ui
