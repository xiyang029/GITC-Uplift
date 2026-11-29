#include <array>
#include <chrono>
#include <cmath>
#include <limits>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

#include "addon/stage_math.hpp"
#include "bridge/private_device_bridge.hpp"
#include "client/timeout.hpp"
#include "d3d11_texture.hpp"
#include "ipc/settings_text.hpp"
#include "nvfp4/Nvfp4Support.h"
#include "sources/auto_exposure.hpp"
#include "sources/stage_sets.hpp"
#include "sources/pipeline_rules.hpp"
#include "ui/controls_coalescer.hpp"
#include "ui/localization.hpp"
#include "ui/overlay.hpp"
#include "ui/settings_schema.hpp"
#include "ui/status_text.hpp"

using namespace uplift;
void Check(bool condition, const char* why) { if (!condition) throw std::runtime_error(why); }

void Configuration() {
  constexpr std::array<std::string_view, 2> retired = {"DLSSQualityMode", "DLSSAutoExposure"};
  auto store = ipc::TextConfigStore::Parse(
      "DLSSQualityMode=obsolete\nDLSSAutoExposure=obsolete\nDynamicMFGTargetFps=97\nReflexFpsCap=117\n");
  std::vector<std::string> warnings;
  auto settings = ui::LoadSettings(store, &warnings);
  Check(warnings.empty(), "retired DLSS settings were parsed instead of ignored");
  for (const auto key : {"DynamicMFGTargetFps", "ReflexFpsCap"}) {
    const auto* descriptor = ui::FindSetting(key);
    Check(descriptor && descriptor->step == 1 && descriptor->fast_step == 32, "FPS increments are incorrect");
    Check(descriptor->get(settings) == (std::string_view(key) == "ReflexFpsCap" ? 117 : 97), "old config lost a live setting");
  }
  ipc::TextConfigStore saved;
  ui::SaveSettings(settings, &saved);
  for (const auto key : retired) Check(!saved.Get(key), "a retired DLSS setting was saved");
  const auto loaded = ui::LoadSettings(saved, &warnings);
  Check(ui::FindSetting("ReflexFpsCap")->get(loaded) == 117, "settings round trip lost the FPS cap");
  const auto zh = ui::Language::SIMPLIFIED_CHINESE;
  for (const auto line : {
       "Vulkan (64-bit): NR runs in Uplift's 64-bit helper (shared textures and fences, 12.5 MiB)",
       "Vulkan (64-bit): NR runs in Uplift's 64-bit helper (shared textures, CPU-ordered, 12.5 MiB): test"}) {
    const auto translated = ui::Localize(zh, line);
    Check(translated.find("共享纹理") != std::string::npos && translated.find("12.5 MiB") != std::string::npos,
          "current nested Vulkan status stopped translating");
  }
  std::cout << "PASS settings, FPS steps and live Vulkan translations\n";
}

void PresetSelectionText() {
  const auto* sr = ui::FindSetting("DLSSPresetDLAA");
  const auto* rr = ui::FindSetting("RayReconstructionPreset");
  const auto* fg = ui::FindSetting("DLSSFGPreset");
  Check(sr && rr && fg && sr->choices.size() == 5u && sr->choices[4] == "M", "SR preset M is missing from the shared choice table");
  const auto zh = ui::Language::SIMPLIFIED_CHINESE;
  for (size_t choice = 1u; choice < sr->choices.size(); ++choice) {
    const auto line = ui::FormatDlssLive("Quality", std::string(sr->choices[choice]), 1280u, 720u, 2560u, 1440u);
    Check(line.find("selected preset " + std::string(sr->choices[choice])) != std::string::npos
          && ui::Localize(zh, line).find("已选择预设") != std::string::npos
          && line.find("1280x720 -> 2560x1440") != std::string::npos, "SR selection was lost, mistranslated or presented as a backend model");
  }
  for (size_t choice = 1u; choice < rr->choices.size(); ++choice) {
    const auto line = ui::FormatRrLive(std::string(rr->choices[choice]));
    Check(line.find("selected preset") != std::string::npos && ui::Localize(zh, line).find("已选择预设") != std::string::npos,
          "RR selection was presented as a backend model or lost its translation");
  }
  for (size_t choice = 1u; choice < fg->choices.size(); ++choice) {
    for (const bool switching : {false, true}) {
      const auto line = ui::FormatFgPresetLive(std::string(fg->choices[choice]), switching);
      const auto translated = ui::Localize(zh, line);
      Check(line.find("selected") != std::string::npos && line.find("applied") == std::string::npos
            && line.find("one frame") == std::string::npos && translated.find("已选择") != std::string::npos
            && (translated.find("切换中") != std::string::npos) == switching,
            "FG selection claimed application/timing without evidence or lost the drain state");
    }
  }
  Check(ui::FormatRrLive("").empty() && ui::FormatFgPresetLive("", false).empty(), "Game selection fabricated a preset name");
  std::cout << "PASS shared SR/RR/FG choice labels including M, selected-only state and translations\n";
}

void ReflexCapConfiguration() {
  auto settings = ui::LoadSettings(ipc::TextConfigStore::Parse("ReflexFpsCap=117\n"), nullptr);
  Check(settings.reflex_fps_cap_enabled && settings.reflex_fps_cap_key == 0 && settings.EffectiveReflexFpsCap() == 117,
        "legacy Reflex cap must stay active with no default binding");
  Check(ui::Settings{}.EffectiveReflexFpsCap() == 0, "default settings must not apply a cap");
  Check(ui::HotkeyInUse(0x77u, 0x77u, 0x76u) && ui::HotkeyInUse(0x77u, 0x76u, 0x77u)
        && !ui::HotkeyInUse(0u, 0u, 0u) && !ui::HotkeyInUse(0x77u, 0x75u, 0x76u), "hotkey conflict check rejected a free key or allowed a duplicate");
  ui::OverlayState overlay;
  overlay.panel_open = true;
  auto input = ui::ConsumeHotkeyInput(&overlay);
  Check(!input.capture_owns_press && !input.text_owns_press, "opening the panel blocked hotkeys without an input owner");
  overlay.capturing_hotkey = "ReflexFpsCapKey";
  Check(ui::ConsumeHotkeyInput(&overlay).capture_owns_press, "pending capture did not hold off hotkeys");
  overlay.capturing_hotkey = {};
  overlay.key_captured_this_frame = true;
  overlay.text_input_this_frame = true;
  input = ui::ConsumeHotkeyInput(&overlay);
  Check(input.capture_owns_press && input.text_owns_press, "this frame's captured press or text focus was dropped");
  input = ui::ConsumeHotkeyInput(&overlay);
  Check(!input.capture_owns_press && !input.text_owns_press, "consumed input blocked a later press");

  settings.reflex_fps_cap_key = 0x77u;  // F8
  settings.reflex_fps_cap_enabled = false;
  settings.reflex_mode = ui::ReflexOverride::BOOST;
  ipc::TextConfigStore saved;
  ui::SaveSettings(settings, &saved);
  auto loaded = ui::LoadSettings(saved, nullptr);
  Check(loaded == settings && loaded.EffectiveReflexFpsCap() == 0, "disabled cap, target, mode or binding did not round trip");
  loaded.reflex_fps_cap_enabled = true;
  Check(loaded.EffectiveReflexFpsCap() == 117 && loaded.reflex_mode == ui::ReflexOverride::BOOST,
        "re-enabling did not restore the original target with the same Reflex mode");
  ui::RestoreAllDefaults(&loaded);
  Check(loaded.reflex_fps_cap_key == 0 && loaded.reflex_fps_cap_enabled && loaded.EffectiveReflexFpsCap() == 0,
        "reset did not clear the binding and restore uncapped defaults");
  const auto real_cap = ui::FormatReflexLive(false, 0u, 60u, true, true, false, true);
  Check(ui::Localize(ui::Language::SIMPLIFIED_CHINESE, real_cap) == "软件限帧（实帧）：60 FPS"
        && ui::FormatReflexLive(false, 0u, 60u, true, false, false, false) == "Software FPS cap: 60 FPS",
        "software cap status hid the fallback or mislabeled its scope");
  constexpr const char* native[] = {"Reflex: off", "Reflex: on", "Reflex: on + boost"};
  constexpr const char* chinese[] = {"Reflex：关闭", "Reflex：开启", "Reflex：开启 + 加速"};
  for (uint32_t mode = 0u; mode <= 2u; ++mode) for (bool real_frames : {false, true}) {
    const auto text = ui::FormatReflexLive(true, mode, 60u, true, true, false, real_frames);
    Check(text == std::string(native[mode]) + '\n' + (real_frames ? "Software cap (real frames): 60 FPS" : "Software FPS cap: 60 FPS"),
          "known native mode was hidden by software cap or incorrectly marked refused");
    const auto translated = ui::Localize(ui::Language::SIMPLIFIED_CHINESE, text);
    Check(translated == std::string(chinese[mode]) + '\n' + (real_frames ? "软件限帧（实帧）：60 FPS" : "软件限帧：60 FPS"),
          "combined Reflex mode and software cap did not translate");
  }
  std::cout << "PASS Reflex cap settings, hotkey conflicts and real-frame status\n";
}

void LookControlRanges() {
  auto settings = ui::DefaultSettings();
  settings.passes[0].follow_pass1 = false;
  ipc::TextConfigStore legacy;
  for (const std::string prefix : {"", "Pass2"}) {
    const auto* intensity = ui::FindSetting(prefix + "Intensity");
    Check(intensity && intensity->min == 0.0 && ui::SliderMax(*intensity) == 1.0 && ui::DescriptorMax(*intensity) == 1.0,
          "intensity does not use the 0-1 range");
    Check(ui::ApplySettingText(settings, *intensity, "1.01") == std::errc::result_out_of_range,
          "intensity accepted a value above 1");
    legacy.Set(intensity->key, "3");
    for (const auto* suffix : {"LocalStructure", "LocalTone", "SkinStructure"}) {
      const auto* row = ui::FindSetting(prefix + suffix);
      Check(row && row->min == 0.0 && ui::SliderMax(*row) == 2.0 && ui::DescriptorMax(*row) == 2.0,
            "detail control does not use the 0-2 range");
      Check(row->get(settings) == 1.0, "detail control default changed");
      Check(ui::ApplySettingText(settings, *row, "2.01") == std::errc::result_out_of_range, "detail control accepted a value above 2");
      Check(ui::ApplySettingText(settings, *row, "2") == std::errc{} && row->get(settings) == 2.0, "detail control rejected 2");
      legacy.Set(row->key, "10");
    }
  }
  const auto* skin = ui::FindSetting("SkinStructure");
  const auto migrated = ui::LoadSettings(legacy, nullptr);
  for (const std::string prefix : {"", "Pass2"}) {
    Check(ui::FindSetting(prefix + "Intensity")->get(migrated) == 1.0, "legacy intensity did not migrate to the new maximum");
    for (const auto* suffix : {"LocalStructure", "LocalTone", "SkinStructure"}) {
      Check(ui::FindSetting(prefix + suffix)->get(migrated) == 2.0, "legacy detail did not migrate to the new maximum");
    }
  }
  legacy.Set("LocalTone", "10.01");
  legacy.Set("SkinStructure", "-1");
  legacy.Set("Intensity", "10.01");
  const auto mixed = ui::LoadSettings(legacy, nullptr);
  Check(mixed.local_tone == 1.f && mixed.skin_structure == -1.f &&
        ui::FindSetting("Intensity")->get(mixed) == ui::FindSetting("Intensity")->get(ui::DefaultSettings()),
        "migration accepted a formerly invalid value or changed the skin sentinel");
  Check(ui::ApplySettingText(settings, *skin, "-1") == std::errc{}, "skin no longer follows structure");
  ipc::TextConfigStore saved;
  ui::SaveSettings(ui::Sanitized(settings), &saved);
  Check(ui::LoadSettings(saved, nullptr) == settings, "look values or the skin follow sentinel did not round trip");
  std::cout << "PASS look slider ranges, legacy migration and settings round trip\n";
}

void NumericControlEdits() {
  ui::Settings settings;
  ui::NumericEdit edit;
  const auto& resolution = *ui::FindSetting("ResolutionScale");
  const auto& structure = *ui::FindSetting("LocalStructure");
  const auto& pass_count = *ui::FindSetting("PassCount");
  for (const auto key : {"Intensity", "LocalStructure", "LocalTone", "SkinStructure", "ColorStrength", "Midtones", "Pass2Intensity"}) {
    const auto& row = *ui::FindSetting(key);
    for (const double value : {0.25, 0.5, 0.75}) {
      edit.BeginFrame();
      Check(edit.Update(settings, row, value, true, true) && row.get(settings) == value && !edit.EndFrame(settings),
            "live control did not apply while held");
    }
    Check(!edit.Update(settings, row, 0.75, false, false) && !edit.Commit(settings), "live control applied again on release");
  }
  Check(edit.Update(settings, structure, 4, true, true) && structure.get(settings) == 2, "live edit did not clamp");
  const auto& intensity = *ui::FindSetting("Intensity");
  Check(edit.Update(settings, intensity, 4, true, true) && intensity.get(settings) == 1, "live intensity exceeded 1");
  Check(!edit.Update(settings, structure, std::numeric_limits<double>::quiet_NaN(), true, true), "live edit accepted NaN");
  const auto& skin = *ui::FindSetting("SkinStructure");
  Check(edit.Update(settings, skin, skin.special.value(), true, true) && skin.get(settings) == skin.special.value(), "follow-structure sentinel was clamped");

  for (const auto key : {"ResolutionScale", "ResolutionScaleY", "ResolutionScaleAfterDlss", "ResolutionScalePresent"}) {
    const auto& row = *ui::FindSetting(key);
    const double original = row.get(settings);
    for (const double preview : {45.0, 50.0, 55.0}) {
      edit.BeginFrame();
      Check(!edit.Update(settings, row, preview, true, true) && !edit.EndFrame(settings), "resolution committed during drag");
      Check(row.get(settings) == original && edit.Preview(row, original) == preview, "resolution draft leaked or did not display");
    }
    edit.BeginFrame();
    Check(edit.Update(settings, row, 55, false, false) && row.get(settings) == 55 && !edit.EndFrame(settings),
          "resolution release did not commit exactly once");
  }

  edit.BeginFrame();
  Check(!edit.Update(settings, pass_count, 4, true, true) && !edit.EndFrame(settings) && pass_count.get(settings) == 1,
        "integer editing committed before focus loss");
  edit.BeginFrame();
  Check(edit.EndFrame(settings) && pass_count.get(settings) == 4 && !edit.Commit(settings), "hidden row did not commit its draft once");

  Check(!edit.Update(settings, resolution, 10, true, true) && edit.Commit(settings) && resolution.get(settings) == 25,
        "closing the panel did not commit the final value or clamp it");
  Check(!edit.Update(settings, resolution, 60, true, true), "resolution committed while held");
  edit.Cancel(resolution);
  Check(!edit.Commit(settings) && resolution.get(settings) == 25, "cancelled draft survived a reset");

  Check(!edit.Update(settings, pass_count, 6, true, true)
        && edit.Update(settings, structure, 1.5, true, true) && structure.get(settings) == 1.5 && pass_count.get(settings) == 6,
        "starting a live edit did not finish the previous release-only edit");
  std::cout << "PASS live numeric edits, release-only preview, focus loss and cancel\n";
}

void ExposureConfiguration() {
  auto store = ipc::TextConfigStore::Parse("AutoExposureMode=1\nAutoExposureBlend=0.8\n");
  auto settings = ui::LoadSettings(store, nullptr);
  Check(settings.auto_exposure_blend == 0.f && !ui::FindSetting("AutoExposureMode"), "Switch migration retained a runtime mode or old blend");
  ui::SaveSettings(settings, &store);
  settings.auto_exposure_blend = .35f;
  ui::SaveSettings(settings, &store);
  Check(ui::LoadSettings(store, nullptr).auto_exposure_blend == .35f, "legacy Switch key overrode a later blend edit");
  ipc::TextConfigStore fresh;
  ui::SaveSettings(settings, &fresh);
  Check(!fresh.Get("AutoExposureMode"), "new settings emitted the retired mode");
  for (const auto mode : {"0", "invalid", "2"}) {
    auto legacy = ipc::TextConfigStore::Parse(std::string("AutoExposureMode=") + mode + "\nAutoExposureBlend=0.4\n");
    Check(ui::LoadSettings(legacy, nullptr).auto_exposure_blend == .4f, "non-Switch legacy mode changed the blend");
  }
  const sources::ColorFixes defaults;
  const ui::Settings ui_defaults;
  Check(defaults.input_exposure == ui_defaults.input_exposure && defaults.auto_blend == ui_defaults.auto_exposure_blend
        && defaults.adapt_brighter == ui_defaults.adapt_brighter_stops && defaults.adapt_darker == ui_defaults.adapt_darker_stops,
        "pipeline and settings exposure defaults differ");
  settings.exposure_adapt = ui::ExposureAdapt::OFF;
  for (const auto key : {"ExposureAdapt", "AdaptBrighterStops", "AdaptDarkerStops", "AutoExposureBlend"}) {
    const auto& descriptor = *ui::FindSetting(key);
    const bool hidden = std::string_view(key).starts_with("Adapt");
    Check(descriptor.hidden(settings) == hidden && ui::ExposureRowHidden(descriptor, settings) == hidden,
          "exposure UI paths disagree about adaptation visibility");
  }
  std::cout << "PASS exposure migration, round trip, defaults and UI visibility\n";
}

void ExposureDecisions() {
  using namespace sources;
  for (const auto input : {color::InputExposure::AUTO, color::InputExposure::GAME, color::InputExposure::METERED, color::InputExposure::MANUAL}) {
    for (float blend : {0.f, .8f, 1.f}) for (bool game : {false, true}) for (bool meter : {false, true})
    for (bool state : {false, true}) for (bool latched : {false, true}) {
      ColorFixes fixes{.input_exposure = input, .auto_blend = blend};
      AutoExposure judge;
      if (latched) {
        const ExposureSample invalid{.texture_value = 64.f, .game = 64.f};
        for (unsigned n = 0; n < AutoExposure::SUSTAIN_SAMPLES; ++n) judge.Observe(invalid, n * .2);
        Check(judge.Latched(), "test failed to produce an invalid-game latch");
      }
      const auto decision = DecideExposure(fixes, game, meter, judge.Latched());
      const bool allocated = state && decision.WantsState();
      const auto outcome = PickExposure(decision, fixes, game, allocated, judge);
      ExposureSource expected = ExposureSource::NONE;
      bool probe = false;
      if (input == color::InputExposure::GAME) expected = ExposureSource::GAME;
      if (input == color::InputExposure::METERED && meter && allocated) expected = ExposureSource::STATE;
      if (input == color::InputExposure::AUTO) {
        if (!meter) expected = game ? ExposureSource::GAME : ExposureSource::NONE;
        else if (!game || latched) expected = allocated ? ExposureSource::STATE : ExposureSource::NONE;
        else {
          expected = blend == 0.f || !allocated ? ExposureSource::GAME : ExposureSource::STATE;
          probe = allocated && blend < 1.f;
        }
      }
      Check(outcome.source == expected && outcome.probe == probe, "exposure endpoint/capability/allocation matrix changed");
      Check(outcome.metered == (expected == ExposureSource::STATE), "exposure source and dispatch disagree");
      if (probe) Check(std::abs(outcome.game_weight - (1.f - blend)) < 1e-6f, "blend/direct-game history weight changed");
      if (input == color::InputExposure::AUTO && blend == 1.f && meter && allocated && !latched) {
        Check(!outcome.with_game && outcome.report.use == ExposureUse::METERED, "100% still binds/probes game exposure");
      }
    }
  }
  Check(AutoStops(0.f, false, 2.f, -2.f) == 2.f && AutoStops(1.f, false, 2.f, -2.f) == -2.f
        && AutoStops(.5f, false, 2.f, -2.f) == 0.f && AutoStops(0.f, true, 2.f, -2.f) == -2.f,
        "exposure blend/latch arithmetic changed");
  std::cout << "PASS exposure decision matrix and allocation fallbacks\n";
}

void ExposureValidity() {
  using namespace sources;
  ExposureSample unit;
  AutoExposure held;
  held.Observe(unit, 0.);
  unit.anchor_stops = 3.f;
  Check(held.Observe(unit, .5) && held.Reason() == AutoLatch::HELD, "unit exposure no longer detects scene movement");
  held.DiscardPending();
  Check(held.Latched() && held.HeldThroughMove(), "discard lost a permanent latch's diagnostics");
  AutoExposure candidate;
  unit.anchor_stops = 0.f;
  candidate.Observe(unit, 0.);
  // Product remains one and game EV barely changes; only the raw sentinel stops being unit.
  ExposureSample ordinary{.texture_value = 2.f, .factor = .5f, .game = 1.f, .anchor_stops = 3.f};
  Check(!candidate.Observe(ordinary, .1) && !candidate.HeldThroughMove(), "non-unit exposure retained Held tracking");
  unit.anchor_stops = 3.f;
  Check(!candidate.Observe(unit, .2), "ordinary exposure history contaminated a new unit candidate");
  unit.anchor_stops = 6.f;
  Check(candidate.Observe(unit, .3), "new unit candidate did not collect its own history");
  AutoExposure interrupted;
  unit.anchor_stops = 0.f;
  interrupted.Observe(unit, 0.);
  interrupted.DiscardPending();
  unit.anchor_stops = 3.f;
  Check(!interrupted.Observe(unit, .1), "interrupted probing retained Held history");
  AutoExposure unusable_sample;
  unit.anchor_stops = 0.f;
  unusable_sample.Observe(unit, 0.);
  ExposureSample unusable{.game = std::numeric_limits<float>::quiet_NaN()};
  Check(!unusable_sample.Observe(unusable, .1), "unusable sample latched exposure");
  unit.anchor_stops = 3.f;
  Check(unusable_sample.Observe(unit, .2) && unusable_sample.Reason() == AutoLatch::HELD,
        "unusable sample broke a pending unit exposure history");
  for (bool above : {false, true}) {
    AutoExposure judge;
    ExposureSample invalid{.texture_value = above ? 64.f : 1.f / 64.f, .game = above ? 64.f : 1.f / 64.f};
    // These samples may be polled together, but carry recording times one second apart.
    for (unsigned n = 0; n < AutoExposure::SUSTAIN_SAMPLES - 1; ++n) Check(!judge.Observe(invalid, n * .2), "sustained rule latched too early");
    Check(judge.Observe(invalid, 1.4) && judge.Reason() == (above ? AutoLatch::ABOVE : AutoLatch::BELOW), "sustained recording times lost");
  }
  AutoExposure short_run;
  ExposureSample invalid{.game = 64.f};
  for (unsigned n = 0; n < 20; ++n) Check(!short_run.Observe(invalid, n * .01), "sample count bypassed sustained duration");
  short_run.DiscardPending();
  Check(!short_run.Observe(invalid, 10.), "probe interruption retained invalid duration");
  std::cout << "PASS unit-only Held history, interrupted probes and sustained sample timing\n";
}

struct StageSet { struct { bool history_valid = true, change_valid = true; } look; };
void HistoryDecisions() {
  sources::LookConfig current;
  current.look.stabilize_change = true;
  std::array<StageSet, 3> sets;
  auto next = current;
  next.frame_seconds = .02f;
  sources::ApplyLookConfig(current, next, sets);
  for (const auto& set : sets) Check(set.look.history_valid && set.look.change_valid, "frame time reset histories");
  next.look.detail_radius += 1.f;
  sources::ApplyLookConfig(current, next, sets);
  for (const auto& set : sets) Check(!set.look.history_valid && set.look.change_valid, "radius change failed to reset every stage selectively");
  sets = {};
  next.look.stabilize_change = false;
  sources::ApplyLookConfig(current, next, sets);
  for (const auto& set : sets) Check(set.look.history_valid && !set.look.change_valid, "disabling change stabilization reset the wrong history");
  std::optional<sources::MeterBasis> basis;
  bool snap = false;
  Check(sources::UpdateMeterBasis(basis, snap, 0, color::Encoding::LINEAR_BT709, color::Primaries::AUTO, 1.f) && snap, "first meter basis did not snap");
  snap = false;
  Check(!sources::UpdateMeterBasis(basis, snap, 0, color::Encoding::LINEAR_BT709, color::Primaries::BT709, 1.f) && !snap,
        "equivalent resolved primaries reset the meter");
  Check(sources::UpdateMeterBasis(basis, snap, 1, color::Encoding::LINEAR_BT709, color::Primaries::BT709, 1.f) && snap,
        "moving stages retained a stale meter basis");
  snap = false;
  Check(sources::UpdateMeterBasis(basis, snap, 1, color::Encoding::LINEAR_BT709, color::Primaries::BT709, 2.f) && snap,
        "changing input units retained a stale meter basis");
  struct Owner {
    std::vector<int> order;
    void Main(int* value) { order.push_back(*value * 10); }
    void Look(int* value) { order.push_back(*value * 10 + 1); }
    void Faces(int* value) { order.push_back(*value * 10 + 2); }
    void Exposure(int* value) { order.push_back(*value * 10 + 3); }
  } owner;
  std::array<int, 3> retired = {0, 1, 2};
  sources::RetireStageSets(owner, retired, 1, &Owner::Main, &Owner::Look, &Owner::Faces, &Owner::Exposure);
  Check(owner.order == std::vector<int>{10, 11, 12, 13, 20, 21, 22, 23}, "retirement skipped its start or changed backend operation order");
  std::cout << "PASS selective history resets, meter basis and retirement order\n";
}

void LayoutAndTimeouts() {
  addon::FrameSettings settings;
  settings.resolution = ui::ResolutionMode::FULL;
  sources::WorkSizeSettle settle;
  const auto now = std::chrono::steady_clock::now();
  const auto full = addon::SettleStagePlan(settings, {1921, 1081}, addon::Stage::PRESENT, true, {}, false, settle, now);
  Check(full.width == 1921 && full.height == 1081, "Full lost odd output dimensions");
  settings.resolution = ui::ResolutionMode::CUSTOM;
  settings.resolution_scale = 50;
  const auto stale = addon::SettleStagePlan(settings, {1280, 720}, addon::Stage::PRESENT, true, {}, false, settle, now);
  Check(stale.width <= 1280 && stale.height <= 720, "stale layout escaped current source bounds");
  settings.resolution_scale = 75;
  const auto custom = addon::SettleStagePlan(settings, {1280, 720}, addon::Stage::PRESENT, true, {}, false, settle, now);
  Check(custom.width == 960 && custom.height == 540, "committed custom scale waited for automatic size stabilization");
  const auto changing = addon::SettleStagePlan(settings, {1600, 900}, addon::Stage::PRESENT, true, {}, false, settle, now);
  Check(changing.width == 960 && changing.height == 540, "output resize bypassed automatic size stabilization");
  const auto resized = addon::SettleStagePlan(settings, {1600, 900}, addon::Stage::PRESENT, true, {}, false, settle,
                                              now + std::chrono::milliseconds(500));
  Check(resized.width == 1200 && resized.height == 676, "automatic size stabilization did not settle");
  ngx_hooks::CreateSnapshot snapshot;
  snapshot.render = {1280, 720};
  settings.resolution = ui::ResolutionMode::MATCH_GAME;
  settle.Reset();
  const auto render = addon::SettleStagePlan(settings, {1920, 1080}, addon::Stage::AFTER_DLSS, true, snapshot, false, settle, now);
  Check(render.width == 1280 && render.height == 720, "Match game lost the create-time render size");
  settle.Reset();
  const auto off = addon::SettleStagePlan(settings, {1920, 1080}, addon::Stage::AFTER_DLSS, true, snapshot, true, settle, now);
  Check(off.width == 1920 && off.height == 1080, "DLSS off reused a stale render size");
  uint32_t consecutive = 0, stops = 0;
  auto stop = [&](const std::string& reason) { ++stops; Check(reason.find("3 times in a row") != std::string::npos, "timeout reason changed"); };
  client::CountTimeout(consecutive, "copy", std::chrono::milliseconds{2000}, stop);
  client::CountTimeout(consecutive, "copy", std::chrono::milliseconds{2000}, stop);
  Check(stops == 0, "transport stopped before its timeout threshold");
  client::CountTimeout(consecutive, "copy", std::chrono::milliseconds{2000}, stop);
  Check(stops == 1, "transport failed to stop at its timeout threshold");
  std::string latch;
  bridge::StopCrossApiWaits(latch, "first", nullptr, 7, nullptr, 9);
  bridge::StopCrossApiWaits(latch, "second", nullptr, 7, nullptr, 9);
  Check(latch == "first" && !d3d::TextureDesc11(nullptr), "CPU transport lost its first latch or accepted a null texture");
  std::cout << "PASS layout bounds, DLSS fallback and transport timeout threshold\n";
}

void Original() {}
void Detour() {}
void Dispatch() {
  struct State {
    std::recursive_mutex mutex;
    void (*createModule)() = nullptr, (*createFunction)() = nullptr, (*launch)() = nullptr,
         (*destroyModule)() = nullptr, (*destroyFunction)() = nullptr;
  } state, other;
  auto* original = static_cast<void*>(&Original);
  auto* detour = static_cast<void*>(&Detour);
  nvfp4::KernelDetours detours{detour, detour, detour, detour, detour};
  Check(nvfp4::WrapKernelNvapi(state, 0x24973538, nullptr, detours) == nullptr && !state.launch, "null original installed a detour");
  Check(nvfp4::WrapKernelNvapi(state, 0, original, detours) == original && !state.launch, "unknown NVAPI entry was intercepted");
  Check(nvfp4::WrapKernelNvapi(state, 0x24973538, original, detours) == detour && state.launch == &Original
        && !state.createModule && !other.launch, "dispatch mutated another entry or model state");
  std::cout << "PASS NVAPI null/unknown handling and per-model state isolation\n";
}

int main() {
  try {
    Configuration(); PresetSelectionText(); ReflexCapConfiguration(); LookControlRanges(); NumericControlEdits(); ExposureConfiguration(); ExposureDecisions(); ExposureValidity(); HistoryDecisions();
    LayoutAndTimeouts(); Dispatch(); return 0;
  }
  catch (const std::exception& e) { std::cerr << "FAIL " << e.what() << '\n'; return 1; }
}
