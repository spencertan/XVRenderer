#pragma once

#include <XVUtilities/Types.h>

#include <string>
#include <variant>
#include <vector>

namespace XV::Platform
{

// Engine key codes (layout-independent physical keys, US-QWERTY naming).
// Deliberately not GLFW key codes (audit C5).
enum class Key : u16
{
  Unknown = 0,
  // clang-format off
  A, B, C, D, E, F, G, H, I, J, K, L, M, N, O, P, Q, R, S, T, U, V, W, X, Y, Z,
  Num0, Num1, Num2, Num3, Num4, Num5, Num6, Num7, Num8, Num9,
  F1, F2, F3, F4, F5, F6, F7, F8, F9, F10, F11, F12,
  Escape, Enter, Tab, Backspace, Space, Insert, Delete, Home, End, PageUp, PageDown,
  Left, Right, Up, Down,
  LeftShift, RightShift, LeftControl, RightControl, LeftAlt, RightAlt, LeftSuper, RightSuper,
  Minus, Equal, LeftBracket, RightBracket, Backslash, Semicolon, Apostrophe, Comma, Period, Slash, GraveAccent,
  CapsLock, PrintScreen, Pause, Menu,
  // clang-format on
  Count,
};

enum class KeyAction : u8
{
  Press,
  Release,
  Repeat,
};

enum class MouseButton : u8
{
  Left,
  Right,
  Middle,
  X1,
  X2,
  Other,
};

enum class Modifiers : u8
{
  None = 0,
  Shift = 1u << 0,
  Control = 1u << 1,
  Alt = 1u << 2,
  Super = 1u << 3,
};

[[nodiscard]] constexpr Modifiers operator|( Modifiers lhs, Modifiers rhs ) noexcept
{
  return static_cast<Modifiers>( static_cast<u8>( lhs ) | static_cast<u8>( rhs ) );
}

[[nodiscard]] constexpr bool HasModifier( Modifiers value, Modifiers flag ) noexcept
{
  return ( static_cast<u8>( value ) & static_cast<u8>( flag ) ) != 0;
}

namespace Events
{
struct WindowResized
{
  u32 width = 0; // window coordinates (may differ from pixels on HiDPI)
  u32 height = 0;
};
struct FramebufferResized
{
  u32 width = 0; // pixels: use this for swapchains
  u32 height = 0;
};
struct ContentScaleChanged
{
  f32 x = 1.0f;
  f32 y = 1.0f;
};
struct CloseRequested
{
};
struct Minimized
{
  bool minimized = false;
};
struct FocusChanged
{
  bool focused = false;
};
struct KeyInput
{
  Key key = Key::Unknown;
  i32 scancode = 0;
  KeyAction action = KeyAction::Press;
  Modifiers mods = Modifiers::None;
};
struct CharInput
{
  u32 codepoint = 0;
};
struct MouseButtonInput
{
  MouseButton button = MouseButton::Left;
  bool pressed = false;
  Modifiers mods = Modifiers::None;
};
struct MouseMoved
{
  f64 x = 0.0;
  f64 y = 0.0;
};
struct MouseScrolled
{
  f64 dx = 0.0;
  f64 dy = 0.0;
};
struct MouseEntered
{
  bool entered = false;
};
struct FilesDropped
{
  std::vector<std::string> paths;
};
} // namespace Events

using Event =
    std::variant<Events::WindowResized, Events::FramebufferResized, Events::ContentScaleChanged, Events::CloseRequested,
                 Events::Minimized, Events::FocusChanged, Events::KeyInput, Events::CharInput, Events::MouseButtonInput,
                 Events::MouseMoved, Events::MouseScrolled, Events::MouseEntered, Events::FilesDropped>;

} // namespace XV::Platform
