#pragma once

namespace DisplayScale {
inline constexpr double Minimum = 0.1;
inline constexpr double Maximum = 3.0;
inline constexpr bool Valid(double value) { return value >= Minimum && value <= Maximum; }

// GLFW cannot create a window with a zero or negative dimension.
inline constexpr float FromConfig(float value) { return Valid(value) ? value : 1.0f; }
}  // namespace DisplayScale
