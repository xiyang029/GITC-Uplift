#include <array>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <unordered_set>

#include "ui/overlay.hpp"
#include "ui/panel_context.hpp"

namespace {
void Check(bool value, const char* why) { if (!value) throw std::runtime_error(why); }

class Sink final : public uplift::ui::PanelFrameSink {
 public:
  uint64_t CreateAtlas(const void* rgba, uint32_t width, uint32_t height, uint32_t pitch) override {
    Check(rgba && width && height && pitch >= width * 4u, "invalid font atlas");
    textures.insert(++next);
    return next;
  }
  bool UpdateAtlas(uint64_t id, const void* rgba, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t) override {
    Check(textures.contains(id) && rgba, "update of an unknown atlas");
    return true;
  }
  void RetireAtlas(uint64_t id) override { textures.erase(id); }
  void Draw(uint64_t texture, const float clip[4], const ImDrawVert* vertices,
            std::span<const unsigned short> indices) override {
    Check(textures.contains(texture) && vertices && !indices.empty(), "invalid panel draw");
    for (unsigned i = 0; i < 4; ++i) Check(std::isfinite(clip[i]), "non-finite panel clipping");
    ++draws;
  }
  unsigned draws = 0;
 private:
  uint64_t next = 0;
  std::unordered_set<uint64_t> textures;
};
}  // namespace

int main() try {
  using namespace uplift::ui;
  OverlayView diagnostics;
  diagnostics.AddBeforeFgNote({.id = uplift::text::BeforeFgNote::DX12_PRESENT});
  diagnostics.AddBeforeFgNote({.id = uplift::text::BeforeFgNote::DETAIL, .detail = "recorded"});
  Check(diagnostics.details_note.empty(), "diagnostics included Before FG progress absent from upstream Details");
  const uplift::text::BeforeFgMessage unavailable{.id = uplift::text::BeforeFgNote::NO_STREAMLINE_PRESENT};
  diagnostics.AddBeforeFgNote(unavailable);
  Check(diagnostics.details_note == unavailable.Text(), "diagnostics omitted upstream Before FG unavailability");
  diagnostics.details_note = "chain routing reason";
  diagnostics.AddBeforeFgNote(unavailable);
  Check(diagnostics.details_note == "chain routing reason", "Before FG replaced the upstream-priority chain note");
  Sink sink;
  PanelContext panel;
  Settings settings;
  settings.enabled = true;
  settings.pass_count = 10u;
  settings.passes[0].follow_pass1 = false;
  settings.passes[0].transfer_strength = .4f;
  settings.passes[0].color_strength = .7f;
  settings.foveation = true;
  settings.resolution_mode = ResolutionMode::CUSTOM;
  settings.resolution_asymmetric = true;
  settings.look.enabled = true;
  settings.look.stabilize = uplift::look::StabilizeMode::MOTION;
  settings.look.stabilize_detail = true;
  settings.look.stabilize_change = true;
  settings.fg_hud_inputs_only = true;
  OverlayView view;
  view.output_size = {2560u, 1440u};
  view.status_line = "Port verification";
  view.output_space = uplift::color::ColorSpace::HDR10_ST2084;
  view.details_backend = "Direct3D 12";
  view.frame_generation_active = true;
  view.frame_generation_value = "On (3x)";
  view.card.before_fg_note = "Before FG: waiting for the game's HUD-less image";
  view.hudless_line = "left as the game made it (NR did not change this image)";
  view.chain_note = "Pass 1 runs at After DLSS: frame generation is on";
  view.details_note = view.chain_note;
  view.intermediate_bytes = 56u * 1024u * 1024u;
  view.runtime_bytes = 356u * 1024u * 1024u;
  view.mask_note = "NR mask: UPLIFT_MASK (2560x1440)";
  view.lumenite_motion = true;
  view.stage_runs[3] = {.first = 0u, .count = 1u, .resolution = {1280u, 864u},
      .motion = uplift::sources::MotionSource::LAUNCHPAD, .planned = 2u, .skip = "Budget"};
  OverlayState state;
  OpenPanel(&state);
  PanelInput input{.width = 1920.f, .height = 1080.f, .dt = 1.f / 60.f,
      .mouse_x = -100.f, .mouse_y = -100.f, .focused = true};
  for (const auto language : {Language::ENGLISH, Language::SIMPLIFIED_CHINESE}) {
    settings.language = language;
    for (bool built_in : {false, true}) for (int tab = 0; tab != 6; ++tab) {
      state.defaults_view = built_in;
      state.panel_tab = tab;
      const auto saved = settings;
      const unsigned before = sink.draws;
      for (unsigned frame = 0; frame != 20; ++frame) panel.DrawFrame(input, sink, nullptr, view, &settings, &state);
      Check(state.panel_drew && sink.draws > before, "panel tab produced no geometry");
      Check(settings == saved, "drawing the comparison preview modified saved settings");
    }
  }
  state.panel_tab = 5;
  view.activity = OverlayView::Activity{60u, 120u, 60u};
  panel.DrawFrame(input, sink, nullptr, view, &settings, &state);
  state.activity_since -= std::chrono::milliseconds(1100);
  view.activity = OverlayView::Activity{120u, 240u, 120u};
  panel.DrawFrame(input, sink, nullptr, view, &settings, &state);
  Check(state.activity_delta.real == 60u && state.activity_delta.reshade == 120u && state.activity_delta.passes == 60u,
        "advanced panel did not restore the FG activity sample");
  const auto click = [&](float x, float y) {
    input.mouse_x = x;
    input.mouse_y = y;
    panel.DrawFrame(input, sink, nullptr, view, &settings, &state);
    input.mouse_down[0] = true;
    panel.DrawFrame(input, sink, nullptr, view, &settings, &state);
    input.mouse_down[0] = false;
    input.mouse_released[0] = true;
    panel.DrawFrame(input, sink, nullptr, view, &settings, &state);
    input.mouse_released[0] = false;
  };
  // Points inside the first tab and close button in the 1920x1080 fixture at 96 DPI.
  constexpr float general_x = 80.f, general_y = 140.f;
  constexpr float close_x = 1194.f, close_y = 99.f;
  click(general_x, general_y);
  Check(state.panel_tab == 0, "mouse click did not select the General tab");
  const auto quick_click = [&](float x, float y) {
    input.mouse_x = x;
    input.mouse_y = y;
    input.mouse_released[0] = true;  // Down and up both landed between host frames.
    panel.DrawFrame(input, sink, nullptr, view, &settings, &state);
    input.mouse_released[0] = false;
    input.mouse_x = -100.f;  // Moving away after the click should not discard its queued release.
    input.mouse_y = -100.f;
    panel.DrawFrame(input, sink, nullptr, view, &settings, &state);
  };
  state.panel_tab = 5;
  quick_click(general_x, general_y);
  Check(state.panel_tab == 0, "quick mouse click did not select the General tab");
  state.defaults_view = true;
  quick_click(close_x, close_y);
  Check(!state.panel_open, "quick mouse click did not close the panel");
  Check(state.defaults_view, "closing the panel cleared built-in comparison");
  panel.Suspend();
  OpenPanel(&state);
  Check(state.defaults_view, "reopening the panel cleared built-in comparison");
  for (unsigned frame = 0; frame != 20; ++frame) panel.DrawFrame(input, sink, nullptr, view, &settings, &state);
  click(close_x, close_y);
  Check(!state.panel_open, "mouse click did not close the reopened panel");
  Check(state.defaults_view, "closing the reopened panel cleared built-in comparison");
  panel.Suspend();
  std::cout << "PASS upstream diagnostic-note priority, all six panel tabs in English and Chinese, mouse clicks, persistent Built-in comparison, atlas lifecycle and valid draw geometry\n";
  return 0;
} catch (const std::exception& error) {
  std::cerr << "FAIL: " << error.what() << '\n';
  return 1;
}
