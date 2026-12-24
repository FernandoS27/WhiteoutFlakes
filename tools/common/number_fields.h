#pragma once

// ============================================================================
// ImGui's number fields, with what a person types read safely: `nan`, `inf`
// and a number too large to hold never reach the value (a key at a time, so
// `1e40` leaves the `1e4` on the way to it), `1e9` in a whole number is a
// thousand million rather than 1, and a value that prints as zero prints
// without a minus. Everything else is ImGui's own widget under the same
// ID, and the arguments are ImGui's.
//
// The only way a host's UI takes a number (number_fields_test scans for the
// calls that go around it). ImGui's own range does not hold what is typed
// unless the flags say `ImGuiSliderFlags_AlwaysClamp`; nor does it here.
// ============================================================================

#include <imgui.h>

namespace whiteout::flakes::ui {

bool DragFloat(const char* label, float* v, float speed = 1.0f, float lo = 0.0f, float hi = 0.0f,
               const char* format = "%.3f", ImGuiSliderFlags flags = 0);
bool DragFloat2(const char* label, float v[2], float speed = 1.0f, float lo = 0.0f, float hi = 0.0f,
                const char* format = "%.3f", ImGuiSliderFlags flags = 0);
bool DragFloat3(const char* label, float v[3], float speed = 1.0f, float lo = 0.0f, float hi = 0.0f,
                const char* format = "%.3f", ImGuiSliderFlags flags = 0);
bool DragInt(const char* label, int* v, float speed = 1.0f, int lo = 0, int hi = 0,
             const char* format = "%d", ImGuiSliderFlags flags = 0);
bool DragScalar(const char* label, ImGuiDataType type, void* v, float speed = 1.0f,
                const void* lo = nullptr, const void* hi = nullptr, const char* format = nullptr,
                ImGuiSliderFlags flags = 0);
/// Over at most 4 @p components.
bool DragScalarN(const char* label, ImGuiDataType type, void* v, int components, float speed = 1.0f,
                 const void* lo = nullptr, const void* hi = nullptr, const char* format = nullptr,
                 ImGuiSliderFlags flags = 0);

bool SliderFloat(const char* label, float* v, float lo, float hi, const char* format = "%.3f",
                 ImGuiSliderFlags flags = 0);
bool SliderAngle(const char* label, float* radians, float loDegrees = -360.0f,
                 float hiDegrees = 360.0f, const char* format = "%.0f deg",
                 ImGuiSliderFlags flags = 0);
bool SliderInt(const char* label, int* v, int lo, int hi, const char* format = "%d",
               ImGuiSliderFlags flags = 0);
bool SliderInt3(const char* label, int v[3], int lo, int hi, const char* format = "%d",
                ImGuiSliderFlags flags = 0);
bool SliderScalar(const char* label, ImGuiDataType type, void* v, const void* lo, const void* hi,
                  const char* format = nullptr, ImGuiSliderFlags flags = 0);

bool InputFloat(const char* label, float* v, float step = 0.0f, float stepFast = 0.0f,
                const char* format = "%.3f", ImGuiInputTextFlags flags = 0);
bool InputFloat3(const char* label, float v[3], const char* format = "%.3f",
                 ImGuiInputTextFlags flags = 0);
bool InputInt(const char* label, int* v, int step = 1, int stepFast = 100,
              ImGuiInputTextFlags flags = 0);
bool InputScalar(const char* label, ImGuiDataType type, void* v, const void* step = nullptr,
                 const void* stepFast = nullptr, const char* format = nullptr,
                 ImGuiInputTextFlags flags = 0);

/// A colour's channels are number fields too.
bool ColorEdit3(const char* label, float colour[3], ImGuiColorEditFlags flags = 0);
bool ColorEdit4(const char* label, float colour[4], ImGuiColorEditFlags flags = 0);

/// @p text into @p v as those fields read it. False, and @p v as it was, when
/// it is no number. @p format is what the field shows; hex is read as hex.
bool ReadNumber(const char* text, ImGuiDataType type, void* v, const char* format = nullptr);

} // namespace whiteout::flakes::ui
