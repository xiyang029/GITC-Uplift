#pragma once

// The panel's style: the design tokens every control draws with (ui/overlay_widgets.hpp), and the scope that
// lends them to ImGui's global style for exactly one panel frame.
//
//   - `tokens` and `icons` are the shared vocabulary for built-in and hand-drawn controls.
//   - PanelStyle scopes those tokens to the draw in the panel's own context.
//
// The panel uses its own typeface and scopes its font size and spacing to its draw.

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "ui/localized_imgui.hpp"

namespace uplift::ui::style {

// Shared control colours and spacing.
namespace tokens {

constexpr ImVec4 Hex(std::uint32_t rgb, float alpha = 1.f) {
  return ImVec4(static_cast<float>((rgb >> 16) & 0xff) / 255.f,
                static_cast<float>((rgb >> 8) & 0xff) / 255.f,
                static_cast<float>(rgb & 0xff) / 255.f, alpha);
}

// Two colours blended, `t` weighting `to`: the pressed and active surfaces are the accent showing through
// a control, so there is one accent and no hand-picked second colour to drift away from it.
constexpr ImVec4 Mix(const ImVec4& from, const ImVec4& to, float t) {
  return ImVec4(from.x + (to.x - from.x) * t, from.y + (to.y - from.y) * t, from.z + (to.z - from.z) * t,
                from.w + (to.w - from.w) * t);
}

constexpr ImVec4 Fade(const ImVec4& color, float alpha) {
  return ImVec4(color.x, color.y, color.z, alpha);
}

constexpr ImVec4 kTransparent = ImVec4(0.f, 0.f, 0.f, 0.f);

// Low-contrast neutral surfaces; colour is reserved for active controls and status.
constexpr ImVec4 kBgWindow = Hex(0x0D0F13);
constexpr ImVec4 kBgPanel = Hex(0x15171C);
constexpr ImVec4 kBgControl = Hex(0x222429);
constexpr ImVec4 kBgPopup = Hex(0x1C1E24);
constexpr ImVec4 kBgControlHover = Hex(0x2B2E35);
constexpr ImVec4 kBgControlActive = Hex(0x33363E);
constexpr ImVec4 kBorder = Hex(0x2D3038);
constexpr ImVec4 kTextPrimary = Hex(0xF4F5F7);
constexpr ImVec4 kTextSecondary = Hex(0xC2C5CE);
constexpr ImVec4 kTextTertiary = Hex(0x9DA2AF);
constexpr ImVec4 kTextFaint = Hex(0x848997);
constexpr ImVec4 kBad = Hex(0xF18B89);
constexpr ImVec4 kAccent = Hex(0xA1ADFF);
constexpr ImVec4 kPrimary = Hex(0x4D5CB7);
constexpr ImVec4 kPrimaryHover = Hex(0x5765BF);
constexpr ImVec4 kPrimaryActive = Hex(0x424E9D);
constexpr ImVec4 kOnPrimary = Hex(0xFFFFFF);
constexpr ImVec4 kAccentHalo = Fade(kAccent, 0.22f);
constexpr ImVec4 kAccentStrong = Fade(kAccent, 0.70f);
constexpr ImVec4 kSelected = Mix(kBgPanel, kAccent, 0.09f);
constexpr ImVec4 kSurfaceHover = Fade(kTextPrimary, 0.065f);
constexpr ImVec4 kSurfaceActive = Fade(kTextPrimary, 0.12f);

constexpr float kBaseFont = 13.f;      // unit reference for the existing panel geometry
constexpr float kBodyFont = 19.f;      // body size in pixels at 96 DPI
constexpr float kTitleScale = 1.22f;
constexpr float kHeadingScale = 1.15f;
constexpr float kCaptionScale = 0.86f;
constexpr float kGroupHeadingScale = 1.08f;

// Row geometry measured in the body font; the width limit is relative to the current column.
constexpr float kLabelEm = 16.f;
constexpr float kLabelShare = 0.46f;
constexpr float kTooltipEm = 35.f;

}  // namespace tokens

namespace icons {
enum class Action { Reset, Previous, Next, Close };
}  // namespace icons

// Resolution only caps the effective DPI scale; multiplying both would enlarge the panel twice on HiDPI displays.
inline float PanelFontSize(float display_height, unsigned dpi) {
  const float requested = tokens::kBodyFont * (static_cast<float>(dpi ? dpi : 96u) / 96.f);
  const float limit = std::clamp(tokens::kBodyFont * display_height / 640.f, 14.f, 38.f);
  return std::round(std::clamp(requested, 14.f, limit));
}

// Round the scaled 4 px step once so repeated gaps stay integral at fractional font scales.
inline float Scale() { return gui::GetFontSize() / tokens::kBaseFont; }
inline float Px(float value) { return value * Scale(); }
inline float GridStep(float scale) { return (std::max)(1.f, std::round(4.f * scale)); }
inline float Units(float count) { return GridStep(Scale()) * count; }
inline float RowGap() { return Units(1); }
inline float BlockGap() { return Units(2); }
inline float CardInset() { return Units(3); }
inline float CardGap() { return Units(4); }
inline float SnapDown(float size) { const float step = Units(1); return std::floor(size / step) * step; }
inline float SnapUp(float size) { const float step = Units(1); return std::ceil(size / step) * step; }
inline float ControlRadius() { return Units(1.5f); }
inline float CardRadius() { return Units(2.f); }
inline float CapsuleRadius() { return 999.f; }
inline float Hairline() { return (std::max)(1.f, std::round(Px(0.8f))); }
inline float HeaderHeight() { return SnapUp(gui::GetFontSize() * 1.95f); }
inline float CloseSize() { return SnapUp(gui::GetFontSize() * 1.75f); }

inline ImU32 ToU32(const ImVec4& color) { return ImGui::GetColorU32(color); }

inline void PanelSurface(ImDrawList* draw, const ImVec2& lo, const ImVec2& hi) {
  draw->AddRectFilled(lo, hi, ToU32(tokens::kBgPanel), CardRadius());
}

// Small, ID-backed transitions keep animation state with ImGui's window and disappear with it.
inline ImGuiID AnimationID(const char* id) {
  ImGui::PushID(id);
  const ImGuiID animation_id = ImGui::GetID("##animation");
  ImGui::PopID();
  return animation_id;
}

inline float Animate(ImGuiID id, float target, float duration) {
  float* const value = ImGui::GetStateStorage()->GetFloatRef(id, target);
  const float delta = std::clamp(ImGui::GetIO().DeltaTime, 0.f, 0.1f);
  const float step = duration > 0.f ? std::min(1.f, delta / duration) : 1.f;
  *value += (target - *value) * step;
  if (std::abs(*value - target) < 0.001f) *value = target;
  return *value;
}

// The panel's transitions, one duration each, so the whole panel speeds up or slows down together.
namespace motion {
constexpr float kSliderFollow = 0.06f;  // the rail catching up with a knob that is being dragged, not a transition
constexpr float kToggle = 0.12f;
constexpr float kHover = 0.09f;
constexpr float kChoiceFeedback = 0.075f;
constexpr float kChoiceSlide = 0.16f;
constexpr float kTabSlide = 0.15f;
constexpr float kIntro = 0.22f;

constexpr float EaseOut(float t) { return 1.f - (1.f - t) * (1.f - t); }
}  // namespace motion

// Pushes and pops in one object, so a return from the middle of a panel cannot leave a colour or a variable
// on ReShade's stacks. The named pairs are the two control roles the panel draws: its primary action, and a
// quiet icon button.
class StyleScope {
 public:
  StyleScope() = default;
  StyleScope(const StyleScope&) = delete;
  StyleScope& operator=(const StyleScope&) = delete;
  ~StyleScope() {
    if (vars_ != 0) ImGui::PopStyleVar(vars_);
    if (colors_ != 0) ImGui::PopStyleColor(colors_);
  }
  StyleScope& Color(ImGuiCol index, const ImVec4& color) {
    ImGui::PushStyleColor(index, color);
    ++colors_;
    return *this;
  }
  StyleScope& Var(ImGuiStyleVar index, float value) {
    ImGui::PushStyleVar(index, value);
    ++vars_;
    return *this;
  }
  StyleScope& Var(ImGuiStyleVar index, const ImVec2& value) {
    ImGui::PushStyleVar(index, value);
    ++vars_;
    return *this;
  }
  StyleScope& AccentButton() {
    return Button(tokens::kPrimary, tokens::kPrimaryHover, tokens::kPrimaryActive, tokens::kOnPrimary);
  }
  // A button with no surface of its own: the reset arrows and other quiet icon actions.
  StyleScope& FlatButton(const ImVec4& text = tokens::kTextSecondary) {
    return Button(tokens::kTransparent, tokens::kSurfaceHover, tokens::kSurfaceActive, text);
  }
 private:
  // A button's four colours: its surface at rest, hovered and pressed, and the words on it.
  StyleScope& Button(const ImVec4& base, const ImVec4& hovered, const ImVec4& active, const ImVec4& text) {
    return Color(ImGuiCol_Button, base)
        .Color(ImGuiCol_ButtonHovered, hovered)
        .Color(ImGuiCol_ButtonActive, active)
        .Color(ImGuiCol_Text, text);
  }
  int colors_ = 0;
  int vars_ = 0;
};

namespace detail {

// Native widgets share the same roles as the custom-drawn controls.
struct SlotColor {
  ImGuiCol slot;
  ImVec4 color;
};

constexpr SlotColor kPalette[] = {
    {ImGuiCol_Text, tokens::kTextPrimary},
    {ImGuiCol_TextDisabled, tokens::kTextFaint},
    {ImGuiCol_TextLink, tokens::kTextSecondary},
    {ImGuiCol_WindowBg, tokens::kBgWindow},
    {ImGuiCol_PopupBg, tokens::kBgPopup},
    {ImGuiCol_Border, tokens::kBorder},
    {ImGuiCol_BorderShadow, tokens::kTransparent},

    // Text fields and native slider fallbacks.
    {ImGuiCol_FrameBg, tokens::kBgControl},
    {ImGuiCol_FrameBgHovered, tokens::kBgControlHover},
    {ImGuiCol_FrameBgActive, tokens::kBgControlActive},

    {ImGuiCol_Button, tokens::kBgControl},
    {ImGuiCol_ButtonHovered, tokens::kBgControlHover},
    {ImGuiCol_ButtonActive, tokens::kBgControlActive},

    // A thin, nearly invisible scrollbar: the panel is the content, the bar only a hint of it.
    {ImGuiCol_ScrollbarBg, tokens::Fade(tokens::kTextPrimary, 0.03f)},
    {ImGuiCol_ScrollbarGrab, tokens::Fade(tokens::kTextPrimary, 0.16f)},
    {ImGuiCol_ScrollbarGrabHovered, tokens::Fade(tokens::kTextPrimary, 0.26f)},
    {ImGuiCol_ScrollbarGrabActive, tokens::Fade(tokens::kTextPrimary, 0.36f)},

    // Native sliders remain available for narrow rows and for text input.
    {ImGuiCol_SliderGrab, tokens::kTextSecondary},
    {ImGuiCol_SliderGrabActive, tokens::kAccent},
    {ImGuiCol_InputTextCursor, tokens::kAccent},
    {ImGuiCol_NavCursor, tokens::kAccentStrong},
    {ImGuiCol_TextSelectedBg, tokens::kAccentHalo},

    {ImGuiCol_NavWindowingHighlight, tokens::Fade(tokens::kTextPrimary, 0.70f)},
    {ImGuiCol_NavWindowingDimBg, tokens::Fade(tokens::Hex(0x000000), 0.35f)},
    {ImGuiCol_ModalWindowDimBg, tokens::Fade(tokens::Hex(0x000000), 0.55f)},
};

// Override the metrics and palette for the panel and its controls.
inline void ApplyPanelStyle() {
  ImGuiStyle& style = ImGui::GetStyle();
  const float scale = Scale();
  style.WindowBorderSize = 0.f;
  style.ChildBorderSize = 0.f;
  style.FrameBorderSize = 0.f;
  style.PopupBorderSize = Hairline();

  const float step = GridStep(scale);
  style.WindowRounding = CardRadius();
  style.PopupRounding = CardRadius();
  style.ScrollbarRounding = ControlRadius();
  style.WindowPadding = ImVec2(3.f * step, 3.f * step);
  style.FramePadding = ImVec2(2.f * step, step);
  style.FrameRounding = ControlRadius();
  style.GrabRounding = ControlRadius();
  style.ItemSpacing = ImVec2(step, step);
  style.ItemInnerSpacing = ImVec2(step, step);

  style.ScrollbarSize = step;
  style.ScrollbarPadding = 0.f;
  style.WindowMinSize = ImVec2(32.f * scale, 32.f * scale);

  style.DisabledAlpha = 0.62f;

  for (const SlotColor& entry : kPalette) {
    style.Colors[entry.slot] = entry.color;
  }
}

}  // namespace detail

// Keep nested font and style overrides scoped to the panel frame.
class PanelStyle {
 public:
  explicit PanelStyle(float font_size) : saved_(ImGui::GetStyle()) {
    auto& style = ImGui::GetStyle();
    style.FontScaleMain = style.FontScaleDpi = 1.f;
    ImGui::PushFont(nullptr, font_size);
    detail::ApplyPanelStyle();
  }
  PanelStyle(const PanelStyle&) = delete;
  PanelStyle& operator=(const PanelStyle&) = delete;
  ~PanelStyle() {
    ImGui::PopFont();
    ImGui::GetStyle() = saved_;
  }

 private:
  ImGuiStyle saved_;
};

}  // namespace uplift::ui::style
