#include <Windows.h>
#include <d3d12.h>
#include <d3d12sdklayers.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <array>
#include <cmath>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <variant>
#include <vector>

#include <DirectXPackedVector.h>
#include "native_nr_test_gpu.hpp"
#include "native_nr_parameter_view.hpp"
#include "addon/device_context.hpp"
#include "addon/frame_config.hpp"
#include "addon/ngx_bridge.hpp"
#include "addon/sl_nr_viewports.hpp"
#include "ngx_hooks/dlss_capture.hpp"
#include "nr/host.hpp"
#include "nr/keys.hpp"
#include "sources/after_dlss_source.hpp"
#include "sources/work_size.hpp"
#include "ui/settings_schema.hpp"

using Microsoft::WRL::ComPtr;
using namespace uplift;
using namespace uplift::native_nr_test;
namespace {
void NativeModes() {
  constexpr std::array<std::string_view, 3> keys = {"OverrideNativeNrParameters", "UpliftAfterNativeNr", "ReplaceNativeNr"};
  const auto apply = [&](ui::Settings& settings, size_t mode, bool on) {
    const auto* descriptor = ui::FindSetting(keys[mode]);
    Check(descriptor != nullptr, "native NR setting not found");
    descriptor->set(settings, on ? 1.0 : 0.0);
  };
  const auto selected = [&](const ui::Settings& settings) {
    size_t count = 0u;
    for (const auto key : keys) count += ui::FindSetting(key)->get(settings) == 1.0;
    return count;
  };
  for (const bool enabled : {false, true}) for (const bool parameter_only : {false, true}) {
    ui::Settings settings; settings.enabled = enabled; settings.native_nr_mode = parameter_only ? ui::NativeNrMode::PARAMETERS : ui::NativeNrMode::OFF;
    settings.style = 2u; settings.intensity = .4f; settings.local_tone = .3f; settings.local_structure = .2f;
    settings.skin_structure = .1f; settings.auto_mask = false; settings.mask_blend_mode = 3u;
    const auto controls = ui::NativeNrParameterOverrides(settings);
    Check(controls.has_value() == (enabled && parameter_only), "native parameter override ignored the master switch");
    if (controls) Check(*controls == nr::Controls{.intensity = .4f, .local_tone = .3f, .local_structure = .2f,
        .auto_mask = false, .skin_structure = .1f, .style = 2u, .mask_blend_mode = 3u}, "native parameter controls changed");
    Check(ui::ToSessionOptions(settings).enabled == enabled, "native mode overrode the master switch for fallback");
    const auto frame = addon::BuildFrameSettings({.settings = &settings});
    Check(frame.native_nr_mode == settings.native_nr_mode, "frame settings lost the selected native NR mode");
    Check(frame.session.enabled == enabled, "frame settings lost the ordinary fallback session");
  }
  for (size_t previous = 0u; previous < keys.size(); ++previous) for (size_t next = 0u; next < keys.size(); ++next) {
    ui::Settings settings; settings.enabled = true; apply(settings, previous, true); apply(settings, next, true);
    Check(selected(settings) == 1u && ui::FindSetting(keys[next])->get(settings) == 1.0, "native NR modes were not mutually exclusive");
    Check(ui::ToSessionOptions(settings).enabled, "native mode disabled the ordinary fallback session");
    Check(ui::NativeNrParameterOverrides(settings).has_value() == (next == 0u), "non-parameter mode retained native parameter overrides");
    apply(settings, (next + 1u) % keys.size(), false);
    Check(ui::FindSetting(keys[next])->get(settings) == 1.0, "clearing an inactive key cleared the selected native NR mode");
    apply(settings, next, false);
    Check(selected(settings) == 0u && ui::ToSessionOptions(settings).enabled && !ui::NativeNrParameterOverrides(settings),
          "leaving a native mode did not restore ordinary Uplift");
  }
  struct Store final : ui::ConfigStore {
    unsigned modes = 0u;
    std::optional<std::string> Get(std::string_view key) const override {
      if (key == "Enabled") return "1";
      if (key == "OverrideNativeNrParameters") return (modes & 1u) ? "1" : "0";
      if (key == "UpliftAfterNativeNr") return (modes & 2u) ? "1" : "0";
      if (key == "ReplaceNativeNr") return (modes & 4u) ? "1" : "0";
      return std::nullopt;
    }
    void Set(std::string_view, std::string_view) override {}
  } store;
  for (store.modes = 1u; store.modes < 8u; ++store.modes) {
    const auto settings = ui::LoadSettings(store, nullptr);
    Check(selected(settings) == 1u, "persisted native NR modes could stack");
    const size_t expected = (store.modes & 4u) ? 2u : (store.modes & 2u) ? 1u : 0u;
    Check(ui::FindSetting(keys[expected])->get(settings) == 1.0, "config mode conflict did not follow schema order");
    Check(ui::ToSessionOptions(settings).enabled, "loaded native mode disabled the ordinary fallback session");
    Check(ui::NativeNrParameterOverrides(settings).has_value() == (expected == 0u),
          "loaded native parameter override did not select the merged mode");
  }
  std::cout << "PASS native NR master switch, parameter-only mode, exclusive After/Replace and persisted conflicts\n";
}
void ParameterViews() {
  Parameters original; original.Set("unknown-native-key", 42u); original.Set(nr::keys::RESET, 0);
  original.Set(nr::keys::MVEC_SCALE_X, .5f);
  original.Set(nr::keys::COLOR.resource, static_cast<ID3D12Resource*>(nullptr));
  const auto before = original.values;
  {
    ParameterView view(original); view.Set(nr::keys::RESET, 1u); view.Set(nr::keys::MVEC_SCALE_X, 2.f);
    const auto pointer = reinterpret_cast<ID3D12Resource*>(uintptr_t{0x1234u}); view.Set(nr::keys::COLOR.resource, pointer);
    unsigned value = 0u; int flag = 0; float scale = 0.f; void* read_pointer = nullptr;
    Check(NVSDK_NGX_SUCCEED(view.Get("unknown-native-key", &value)) && value == 42u, "overlay lost unknown native parameter");
    Check(NVSDK_NGX_SUCCEED(view.Get(nr::keys::RESET, &flag)) && flag == 1, "overlay signed/unsigned flag mismatch");
    Check(NVSDK_NGX_SUCCEED(view.Get(nr::keys::MVEC_SCALE_X, &scale)) && scale == 2.f, "overlay scalar override lost");
    Check(NVSDK_NGX_SUCCEED(view.Get(nr::keys::COLOR.resource, &read_pointer)) && read_pointer == pointer, "overlay resource pointer representation mismatch");
    view.Reset();
    Check(NVSDK_NGX_SUCCEED(view.Get(nr::keys::RESET, &flag)) && flag == 0, "overlay Reset changed source");
  }
  Check(original.values == before, "call-local overlay mutated the original native block");
  std::cout << "PASS native parameter overlay: unknown keys, pointer types, flags and unchanged original block\n";
}
void NativeDepthDirection() {
  const std::array<std::optional<bool>, 3> choices = {std::nullopt, false, true};
  for (const bool signed_flag : {false, true}) for (const bool snapshot_inverted : {false, true}) {
    ngx_hooks::FeatureRecord record;
    record.snapshot.flags = snapshot_inverted ? NVSDK_NGX_DLSS_Feature_Flags_DepthInverted : 0;
    for (const auto native_depth : choices) {
      Parameters parameters;
      if (native_depth) {
        if (signed_flag) parameters.Set(nr::keys::DEPTH_INVERTED, int(*native_depth));
        else parameters.Set(nr::keys::DEPTH_INVERTED, unsigned(*native_depth));
      }
      const auto frame = ngx_hooks::CaptureNativeNrFrame(parameters, nullptr, record);
      Check(frame.native_nr->depth_inverted == native_depth, "native depth flag capture lost false, missing or integer type");
      for (const bool replacing : {false, true}) for (const auto override_depth : choices) {
        sources::AfterDlssConfig config;
        config.replace_native_nr = replacing;
        config.depth_inverted = override_depth;
        const bool expected = override_depth ? *override_depth : native_depth ? *native_depth : snapshot_inverted;
        const auto game = sources::ReadGameFrame(frame, nullptr, {}, false, config);
        Check(game.inputs.depth_inverted == int(expected), replacing
            ? "Replace ignored native depth direction, explicit override or missing-flag fallback"
            : "After ignored native depth direction, explicit override or missing-flag fallback");
        auto ordinary = frame;
        ordinary.native_nr.reset();
        const auto dlss = sources::ReadGameFrame(ordinary, nullptr, {}, false, config);
        Check(dlss.inputs.depth_inverted == int(override_depth ? *override_depth : snapshot_inverted),
              "ordinary DLSS depth direction changed");
      }
    }
  }
  std::cout << "PASS native After/Replace depth direction, signed/unsigned flags, explicit overrides and fallback\n";
}

struct Runtime final : nr::Host {
  nr::EvaluateInputs last; bool fail = false;
  nr::CreateInfo last_create;
  nr::Controls last_controls;
  struct Feature final : nr::FeatureInterface {
    Runtime& host; nr::Size size; bool created = false;
    explicit Feature(Runtime& value) : host(value) {}
    NVSDK_NGX_Result Create(ID3D12GraphicsCommandList*, const nr::CreateInfo& info) override { host.last_create = info; size = info.capacity; created = true; return NVSDK_NGX_Result_Success; }
    NVSDK_NGX_Result Evaluate(ID3D12GraphicsCommandList* list, const nr::EvaluateInputs& inputs, const nr::Controls& controls) override {
      host.last = inputs; host.last_controls = controls; if (host.fail) return NVSDK_NGX_Result_Fail;
      Barrier(list, inputs.color, READ, D3D12_RESOURCE_STATE_COPY_SOURCE); Barrier(list, inputs.output, UAV, D3D12_RESOURCE_STATE_COPY_DEST);
      list->CopyResource(inputs.output, inputs.color); Barrier(list, inputs.color, D3D12_RESOURCE_STATE_COPY_SOURCE, READ);
      Barrier(list, inputs.output, D3D12_RESOURCE_STATE_COPY_DEST, UAV); return NVSDK_NGX_Result_Success;
    }
    NVSDK_NGX_Result Release() override { created = false; return NVSDK_NGX_Result_Success; }
    void Abandon() override { created = false; }
    bool Created() const override { return created; } nr::Size Capacity() const override { return size; }
  };
  NVSDK_NGX_Result LoadRuntime() override { return NVSDK_NGX_Result_Success; }
  void UnloadRuntime() override {} void AbandonRuntime() override {}
  std::unique_ptr<nr::FeatureInterface> NewFeature() override { return std::make_unique<Feature>(*this); }
  nr::MemoryInfo QueryMemory() override { return {32ull << 30u, 0u}; }
  std::optional<uint64_t> QueryRuntimeBytes() override { return std::nullopt; }
  std::chrono::steady_clock::time_point Now() override { return std::chrono::steady_clock::now(); }
  void Transition(ID3D12GraphicsCommandList* list, ID3D12Resource* image, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) override { Barrier(list, image, before, after); }
};
void CaptureAndPolicy(Gpu& gpu) {
  std::vector<uint32_t> pixels(size_t(672u) * 384u, 0xff404040u);
  auto color = gpu.Texture(672u, 384u, DXGI_FORMAT_R8G8B8A8_UNORM, pixels.data(), 4u);
  auto output = gpu.Texture(672u, 384u, DXGI_FORMAT_R8G8B8A8_UNORM, pixels.data(), 4u, UAV);
  auto mask = gpu.Texture(672u, 384u, DXGI_FORMAT_R8G8B8A8_UNORM, pixels.data(), 4u);
  Parameters parameters; parameters.Set(nr::keys::COLOR.resource, color.Get()); parameters.Set(nr::keys::OUTPUT.resource, output.Get());
  parameters.Set(nr::keys::COLOR.subrect.base_x, 32u); parameters.Set(nr::keys::COLOR.subrect.base_y, 24u);
  parameters.Set(nr::keys::OUTPUT.subrect.width, 640u); parameters.Set(nr::keys::OUTPUT.subrect.height, 360u);
  parameters.Set(nr::keys::CONTROL_MASK.resource, mask.Get()); parameters.Set(nr::keys::DEPTH.resource, mask.Get());
  parameters.Set(nr::keys::MVEC.resource, mask.Get()); parameters.Set(nr::keys::BACKBUFFER.resource, color.Get());
  parameters.Set(nr::keys::UI.resource, mask.Get()); parameters.Set(nr::keys::UI_ALPHA.resource, mask.Get());
  parameters.Set(nr::keys::UI_ALPHA.subrect.base_x, 8u); parameters.Set(nr::keys::UI_ALPHA.subrect.width, 640u);
  parameters.Set(nr::keys::DEPTH_INVERTED, 1u); parameters.Set(nr::keys::UI_CORRECTION, 1); parameters.Set(nr::keys::RESET, 1u);
  const auto original = ngx_hooks::CaptureNativeNrFrame(parameters, nullptr, {});
  Check(original.color_region.width == 640u && original.color_region.height == 360u && original.reset, "native region remainder or unsigned reset lost");
  Check(ngx_hooks::NativeNrEnabled(original) && original.native_nr->depth_inverted.value_or(false)
      && original.native_nr->ui_correction, "native flags lost");
  Check(original.native_nr->color_state == READ, "distinct native Color did not use the NGX shader-read contract");
  sources::AfterDlssConfig config; config.replace_native_nr = true;
  const auto game = sources::ReadGameFrame(original, output.Get(), original.output_region, original.reset, config);
  Check(game.target.source.resource == color.Get() && game.target.resource == output.Get() && game.inputs.depth_inverted == 1
      && game.inputs.depth.resource == mask.Get() && game.inputs.motion.resource == mask.Get()
      && game.inputs.control_mask.resource == mask.Get() && game.inputs.backbuffer.resource == color.Get()
      && game.inputs.ui.resource == mask.Get() && game.inputs.ui_alpha.resource == mask.Get()
      && game.inputs.ui_alpha.rect.x == 8u && game.inputs.ui_alpha.rect.width == 640u
      && game.inputs.ui_correction, "native bindings or UI correction did not reach the replacement unchanged");
  config.depth_inverted = false;
  Check(sources::ReadGameFrame(original, output.Get(), original.output_region, false, config).inputs.depth_inverted == 0,
        "explicit panel depth direction was overridden");
  config.motion_vectors = false;
  Check(!sources::ReadGameFrame(original, output.Get(), original.output_region, false, config).inputs.motion.resource,
        "panel motion-disable was ignored");
  parameters.Set(nr::keys::COLOR.resource, output.Get());
  const auto alias = ngx_hooks::CaptureNativeNrFrame(parameters, nullptr, {});
  Check(alias.native_nr->color_state == UAV, "aliased Color/Output did not use the output UAV contract");
  parameters.Set(nr::keys::ENABLED, 0u);
  Check(!ngx_hooks::NativeNrEnabled(ngx_hooks::CaptureNativeNrFrame(parameters, nullptr, {})), "unsigned disabled native NR was enabled");
  parameters.Set(nr::keys::ENABLED, 1);
  Check(ngx_hooks::NativeNrEnabled(ngx_hooks::CaptureNativeNrFrame(parameters, nullptr, {})), "signed enabled native NR was disabled");
  parameters.Set(nr::keys::UI.resource, static_cast<ID3D12Resource*>(nullptr));
  parameters.Set(nr::keys::UI_ALPHA.resource, static_cast<ID3D12Resource*>(nullptr));
  const auto missing = ngx_hooks::CaptureNativeNrFrame(parameters, nullptr, {});
  const auto missing_game = sources::ReadGameFrame(missing, output.Get(), missing.output_region, false, config);
  Check(!missing_game.inputs.ui.resource && !missing_game.inputs.ui_alpha.resource && missing_game.inputs.ui_correction,
        "capture changed the game's optional bindings or UI correction request");
  parameters.Set(nr::keys::UI_CORRECTION, 0u);
  Check(!ngx_hooks::CaptureNativeNrFrame(parameters, nullptr, {}).native_nr->ui_correction, "game UI correction Off was ignored");
  gpu.Submit(); std::cout << "PASS native capture, subrects, enabled flags, alias states and unchanged auxiliary forwarding\n";
}
// Independent double-precision oracle: invert the density integral by bisection,
// rather than repeating the shader's four-step Newton inverse.
double WarpAxis(double n, const nr::foveation::Axis& axis) {
  if (axis.packed == 0u) return n;
  const double t = 2.0 * n - 1.0;
  return .5 + .5 * (t < 0.0 ? -1.0 : 1.0) * nr::foveation::G(std::abs(t), nr::foveation::Decode(axis.packed)) / axis.gmax;
}
double UnwarpAxis(double v, const nr::foveation::Axis& axis) {
  if (axis.packed == 0u) return v;
  const double target = std::abs(2.0 * v - 1.0) * axis.gmax;
  const auto decoded = nr::foveation::Decode(axis.packed);
  double lo = 0.0, hi = 8.0;
  for (unsigned i = 0u; i < 64u; ++i) {
    const double mid = (lo + hi) * .5;
    if (nr::foveation::G(mid, decoded) < target) lo = mid; else hi = mid;
  }
  return .5 + .5 * (v < .5 ? -1.0 : 1.0) * ((lo + hi) * .5);
}
void CheckFoveatedPixels(const nr::foveation::Plan& plan, nr::Rect region,
                        const Gpu::Read& depth, const Gpu::Read& mask, const Gpu::Read& backbuffer,
                        const Gpu::Read& ui, const Gpu::Read& alpha, const Gpu::Read& motion,
                        const std::vector<float>& depth_pixels, const std::vector<uint8_t>& mask_pixels,
                        const std::vector<uint32_t>& backbuffer_pixels, const std::vector<uint32_t>& ui_pixels,
                        const std::vector<uint8_t>& alpha_pixels, const std::vector<float>& motion_pixels, UINT source_width) {
  unsigned checked = 0u, offscreen = 0u, moving = 0u;
  for (UINT y = 0u; y < plan.height; y += 29u) for (UINT x = 0u; x < plan.width; x += 37u) {
    const double vx = (x + .5) / plan.width, vy = (y + .5) / plan.height;
    const double nx = UnwarpAxis(vx, plan.grid.x), ny = UnwarpAxis(vy, plan.grid.y);
    const double px = nx * region.width, py = ny * region.height;
    // Nearest-sample ties can fall on opposite sides after fp32 rounding.
    if (std::abs(px - std::round(px)) < .02 || std::abs(py - std::round(py)) < .02) continue;
    const UINT sx = region.x + std::min<UINT>(region.width - 1u, static_cast<UINT>(px));
    const UINT sy = region.y + std::min<UINT>(region.height - 1u, static_cast<UINT>(py));
    const size_t index = size_t(sy) * source_width + sx;
    Check(std::abs(depth.At<float>(x, y) - depth_pixels[index]) < 1e-6f, "patterned depth sampled wrong FOV coordinate");
    Check(mask.At<uint8_t>(x, y) == mask_pixels[index], "patterned control mask sampled wrong FOV coordinate");
    Check(backbuffer.At<uint32_t>(x, y) == backbuffer_pixels[index], "backbuffer mapping/table mismatch");
    Check(ui.At<uint32_t>(x, y) == ui_pixels[index], "patterned UI lost raw colour/alpha or sampled wrong coordinate");
    Check(alpha.At<uint8_t>(x, y) == alpha_pixels[index], "UI alpha mapping/table mismatch");
    const double prev_x = nx + motion_pixels[2u * index] * .75 / region.width;
    const double prev_y = ny + motion_pixels[2u * index + 1u] * -1.25 / region.height;
    const std::array expected = {(WarpAxis(prev_x, plan.grid.x) - vx) * plan.width,
                                 (WarpAxis(prev_y, plan.grid.y) - vy) * plan.height};
    for (UINT channel = 0u; channel < 2u; ++channel) {
      const float actual = DirectX::PackedVector::XMConvertHalfToFloat(motion.At<uint16_t>(x, y, 2u, channel));
      Check(std::abs(actual - expected[channel]) <= .03 + std::abs(expected[channel]) * .001,
            "nonzero FOV motion endpoint/scale/origin mismatch");
    }
    ++checked;
    if (prev_x < 0.0 || prev_x > 1.0 || prev_y < 0.0 || prev_y > 1.0) ++offscreen;
    if (std::abs(expected[0]) + std::abs(expected[1]) > 1.0) ++moving;
  }
  Check(checked > 150u && offscreen > 0u && moving > 100u, "FOV oracle did not cover enough motion/offscreen samples");
  std::cout << "PASS patterned FOV inputs and nonzero motion: " << checked << " coordinates, " << offscreen << " offscreen endpoints\n";
}
void ViewportLifetime() {
  addon::slnr::ViewportOptions<uint32_t> options;
  for (uint32_t id = 0u; id < 8u; ++id) {
    const auto entry = options.GetOrInsert(id);
    Check(entry != nullptr, "viewport slot rejected before cap");
    *entry = id + 1u;
  }
  Check(!options.GetOrInsert(8u), "viewport cap not enforced");
  sl::ViewportHandle freed(3u);
  sl::ViewportHandle kept(4u);
  sl::BaseStructure chain({}, sl::kStructVersion1);
  chain.next = &freed;
  const sl::BaseStructure* inputs[] = {nullptr, &chain};
  const auto current = [&] { return addon::slnr::FindEvaluateViewport(inputs, 2u); };
  Check(current() == &freed && *options.Find(*current()) == 4u, "NR evaluate did not find its own viewport's options");
  const auto on_free = [&](sl::Feature feature, sl::Result result) {
    if (addon::slnr::FreedNrViewport(feature, freed, result)) options.Erase(freed);
  };
  on_free(sl::kFeatureDLSS_NR, sl::Result::eErrorInvalidParameter);
  on_free(sl::kFeatureDLSS, sl::Result::eOk);
  Check(options.Find(*current()) && !options.GetOrInsert(8u), "failed/other-feature release invalidated NR options");
  Check(!addon::slnr::FreedNrViewport(sl::kFeatureDLSS_NR, chain, sl::Result::eOk), "non-viewport free was accepted");
  on_free(sl::kFeatureDLSS_NR, sl::Result::eOk);
  Check(!options.Find(*current()) && options.GetOrInsert(8u), "freed options still replayable or viewport slot not reclaimed");
  chain.next = &kept;
  Check(current() == &kept && *options.Find(*current()) == 5u, "free evicted another viewport's options");
  inputs[1] = nullptr;
  Check(!current(), "missing NR viewport selected an unrelated cache entry");
  std::cout << "PASS Streamline NR viewport selection, free success/failure isolation and cache reuse\n";
}

void PresetRestoreRetry() {
  addon::slnr::PresetSubmission state;
  const auto now = addon::slnr::PresetSubmission::Clock::now();
  const auto error = sl::Result::eErrorInvalidParameter;
  using namespace std::chrono_literals;
  Check(state.ShouldReplay(2u, now), "initial panel choice was not pending");
  state.Complete(2u, 0x80000002u, false, sl::Result::eOk, now);
  Check(!state.ShouldReplay(2u, now), "accepted choice remained pending");
  state.Complete(0u, 0x80000001u, false, error, now);
  Check(state.accepted == 2u && state.effective == 0x80000002u && !state.ShouldReplay(0u, now + 999ms),
        "failed restore changed the effective preset or ignored backoff");
  Check(state.ShouldReplay(0u, now + 1s) && state.ShouldReplay(2u, now), "failed restore was abandoned or blocked a new choice");
  state.Complete(0u, 0x80000001u, false, sl::Result::eOk, now + 1s);
  Check(!state.ShouldReplay(0u, now + 2s) && state.effective == 0x80000001u, "successful restore was not committed");
  state.Complete(2u, 0x80000001u, true, error, now + 2s);
  Check(!state.refused && state.ShouldReplay(2u, now + 3s), "failed fallback was treated as an accepted refusal");
  state.Complete(2u, 0x80000001u, true, sl::Result::eOk, now + 3s);
  Check(state.refused == 2u && !state.ShouldReplay(2u, now + 4s), "successful fallback kept retrying a rejected override");
  std::cout << "PASS Streamline NR preset restore failure, backoff and successful retry\n";
}

void FrameReservation() {
  addon::NativeNrFrame frame;
  Check(!frame.ReservesGameListRoute(), "idle native NR reserved an ordinary DLSS frame");
  frame.native_site = true;
  Check(frame.ReservesGameListRoute() && !frame.NativeOwns(),
        "an actual enabled native site failed to reserve its frame");
  Check(frame.Close().ReservesGameListRoute() && !frame.ReservesGameListRoute(),
        "a native reservation leaked past its Present boundary");
  frame.ordinary_dlss_applied = true;
  int first_output = 0, second_output = 0;
  Check(!frame.CanApplyNative(&first_output),
        "a late native handle could run NR again after ordinary DLSS had applied it");
  (void)frame.Close();
  for (const bool reverse : {false, true}) {
    const void* other = reverse ? &first_output : &second_output;
    const void* main = reverse ? &second_output : &first_output;
    frame.MarkGameOutput(other);
    Check(frame.CanApplyNative(main) && !frame.CanApplyNative(other), "successful original call claimed another output");
    frame.MarkGameOutput(main);
    Check(frame.ReservesGameListRoute(), "a native game output did not reserve the DLSS route");
    Check(!frame.CanApplyNative(main) && frame.Close().GameOwns(main), "same-output duplicate escaped ownership");
  }
}

void NativeRoutingAndOwnership(Gpu& gpu) {
  auto fake = std::make_unique<Runtime>();
  Runtime* const runtime = fake.get();
  std::string error;
  auto context = addon::DeviceContext::Create(gpu.device.Get(), {}, &error, {.host = std::move(fake)});
  Check(context != nullptr, error.c_str());
  constexpr UINT width = 672u, height = 384u;
  std::vector<uint32_t> source(size_t(width) * height, 0xff303030u), sentinel(size_t(width) * height, 0xffb0b0b0u);
  for (UINT y = 12u; y < 372u; ++y) for (UINT x = 16u; x < 656u; ++x) source[size_t(y) * width + x] = 0xff606060u;
  auto color = gpu.Texture(width, height, DXGI_FORMAT_R8G8B8A8_UNORM, source.data(), 4u);
  auto output = gpu.Texture(width, height, DXGI_FORMAT_R8G8B8A8_UNORM, sentinel.data(), 4u, UAV);
  auto alias = gpu.Texture(width, height, DXGI_FORMAT_R8G8B8A8_UNORM, source.data(), 4u, UAV);
  auto backbuffer = gpu.Texture(640u, 360u, DXGI_FORMAT_R8G8B8A8_UNORM, sentinel.data(), 4u, D3D12_RESOURCE_STATE_PRESENT,
      D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
  struct Host final : sources::DlssFrameHost, addon::FrameHost {
    ID3D12GraphicsCommandList* list = nullptr;
    ID3D12Resource* target = nullptr;
    std::vector<uint64_t> tokens;
    std::vector<std::shared_ptr<sources::NrTimingSlot>> timings;
    ID3D12GraphicsCommandList* NativeList() override { return list; }
    bool StateKnown() override { return true; }
    void ReplayState(state::RestoreMode) override {}
    void AttachToken(uint64_t token) override { tokens.push_back(token); }
    void HoldTiming(const std::shared_ptr<sources::NrTimingSlot>& t) override { timings.push_back(t); }
    void FlushPending() override {}
    void TargetBarrier(D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) override { Barrier(list, target, before, after); }
  } host;
  host.list = gpu.list.Get();
  host.target = backbuffer.Get();
  addon::FrameSettings settings;
  settings.session.enabled = true;
  settings.session.pass_count = 2u;
  settings.session.performance = 5u;
  settings.controls.mask_blend_mode = 2u;
  settings.source = ui::PlacementSource::PRESENT;
  settings.native_nr_mode = ui::NativeNrMode::REPLACE;
  settings.encoding = color::Encoding::SRGB;
  const addon::FrameFacts facts = {.game_facing_present = true, .effects_on = true, .split_capable = true};
  const auto now = [] { return std::chrono::steady_clock::now(); };
  const auto begin = [&](bool marker = false) { return context->BeginFrame(gpu.queue.Get(), settings, facts, {.resource = backbuffer.Get()}, marker, now()); };
  const auto submit = [&] {
    gpu.Submit();
    context->SubmitTokens(host.tokens, gpu.queue.Get(), GetCurrentThreadId(), now());
    context->StampThread(GetCurrentThreadId());
    host.tokens.clear();
    host.timings.clear();
  };
  const auto check_present = [&] {
    const auto point = begin();
    Check(point == addon::TriggerPoint::PRESENT && context->FrameReady(), "inactive native NR did not restore Source = Present");
    const auto status = context->Status();
    Check(status.group_count == 1u && status.groups[0].stage == addon::Stage::PRESENT && status.groups[0].count == 2u,
          "ordinary Present did not configure the full Session chain");
    Check(context->OnBeginEffects(false) == addon::TriggerPoint::NONE && context->OnTechnique(true) == addon::TriggerPoint::NONE,
          "ordinary Present also armed an effects trigger");
    return point;
  };
  for (unsigned i = 0u; i < 1000u && context->NrState() != nr::SessionState::ACTIVE; ++i) { begin(); Sleep(1u); }
  Check(context->NrState() == nr::SessionState::ACTIVE, "native routing runtime did not load");
  ngx_hooks::DlssFrame frame = {.color = color.Get(), .output = output.Get(), .color_region = {16u, 12u, 640u, 360u},
                                .output_region = {8u, 4u, 640u, 360u}};
  frame.native_nr.emplace().enabled = false;
  for (const auto mode : {ui::NativeNrMode::PARAMETERS, ui::NativeNrMode::AFTER, ui::NativeNrMode::REPLACE}) {
    settings.native_nr_mode = mode;
    begin();
    context->MarkNativeNrPassthrough(frame);
    const auto idle = context->Run(&host, D3D12_RESOURCE_STATE_PRESENT, check_present());
    Check(idle.nr_applied && idle.passes_run == 2u, "disabled native call blocked ordinary Uplift NR");
    Check(runtime->last_create.performance == 5u && runtime->last_controls.mask_blend_mode == 2u,
          "restored NR options did not reach Session creation and evaluation");
    submit();
    frame.native_nr->enabled = true;
    context->MarkNativeNrPassthrough(frame);
    Check(begin() == addon::TriggerPoint::NONE && !context->FrameReady(), "ordinary NR stacked on an active native frame");
    check_present();
    frame.native_nr->enabled = false;
  }
  frame.native_nr->enabled = true;
  const auto replace = [&](ngx_hooks::DlssFrame input) {
    return context->OnNativeNrEvaluate(input, host, now(), addon::NativeNrPath::REPLACE);
  };
  const auto check_no_retry = [&] {
    const auto point = begin(true);
    Check(point == addon::TriggerPoint::NONE && !context->FrameReady(), "failed native NR armed a Present retry");
    Check(!context->Run(&host, D3D12_RESOURCE_STATE_PRESENT, addon::TriggerPoint::PRESENT).nr_applied,
          "failed native NR ran through a stale Present callback");
    Check(context->OnBeginEffects(true) == addon::TriggerPoint::NONE && context->OnTechnique(true) == addon::TriggerPoint::NONE,
          "failed native NR armed a delayed effects retry");
  };
  auto invalid = frame;
  invalid.color = nullptr;
  Check(replace(invalid).reason == nr::SkipReason::INVALID_INPUT, "replacement treated missing Color as the output image");
  check_no_retry();
  invalid = frame; invalid.color_region.width = 639u;
  Check(replace(invalid).reason == nr::SkipReason::INVALID_INPUT, "pipeline admitted mismatched native colour/output extents");
  check_no_retry();
  invalid = frame; invalid.output = backbuffer.Get(); invalid.output_region = {0u, 0u, 640u, 360u};
  Check(replace(invalid).reason == nr::SkipReason::INVALID_INPUT, "pipeline admitted an output without UAV capability");
  check_no_retry();
  runtime->fail = true;
  Check(!replace(frame).nr_applied, "failed replacement would skip the original call");
  auto read = gpu.Readback(output.Get(), UAV); submit();
  Check(read.At<uint32_t>(8u, 4u) == 0xffb0b0b0u, "failed replacement modified Output");
  runtime->fail = false;
  // Even when the original produces no output, a failed replacement never moves the chain to Present.
  check_no_retry();
  read = gpu.Readback(backbuffer.Get(), D3D12_RESOURCE_STATE_PRESENT); submit();
  Check(read.At<uint32_t>(0u, 0u) == 0xffb0b0b0u, "failed replacement changed the presented image");
  const auto ran = replace(frame);
  Check(ran.nr_applied && ran.passes_run == 2u, "distinct Color/Output replacement did not apply the full native slice");
  read = gpu.Readback(output.Get(), UAV); submit();
  Check(read.At<uint32_t>(8u, 4u) == 0xff606060u && read.At<uint32_t>(0u, 0u) == 0xffb0b0b0u,
        "replacement read stale Output or wrote outside the active region");
  Check(!replace(frame).nr_applied, "second evaluate replaced an already claimed frame");
  Check(begin() == addon::TriggerPoint::NONE && !context->FrameReady(), "Present reprocessed a replaced native frame");
  check_present();  // ownership did not leak through a Present which did not call Run
  frame.color = frame.output = alias.Get();
  Check(replace(frame).nr_applied, "aliased Color/Output replacement did not apply");
  read = gpu.Readback(alias.Get(), UAV); submit();
  Check(read.At<uint32_t>(8u, 4u) == 0xff606060u, "aliased replacement ignored the input origin");
  Check(begin() == addon::TriggerPoint::NONE, "aliased replacement did not claim the frame");
  context->MarkNativeNrPassthrough(frame);  // The enabled original succeeded; no Uplift host was needed.
  Check(!replace(frame).nr_applied, "replacement overwrote an earlier native success");
  Check(begin() == addon::TriggerPoint::NONE && !context->FrameReady(), "successful native frame ownership was lost");
  check_present();
  context->MarkNativeNrPassthrough(frame);
  context->CloseNativeNrFrame();  // outer Present rejected before BeginFrame
  check_present();
  auto auxiliary = frame;
  auxiliary.output = output.Get();
  auxiliary.color_region.width = auxiliary.output_region.width = 320u;
  auxiliary.color_region.height = auxiliary.output_region.height = 240u;
  for (const bool auxiliary_first : {false, true}) {
    const auto offer_auxiliary = [&] {
      Check(!context->IsNativeNrPresentCandidate(auxiliary) && !context->OnNativeNrEvaluate(auxiliary, host, now(), addon::NativeNrPath::REPLACE).nr_applied,
            "auxiliary DLSS-NR output entered the primary temporal chain");
      context->MarkNativeNrPassthrough(auxiliary);
    };
    if (auxiliary_first) offer_auxiliary();
    Check(replace(frame).nr_applied, "auxiliary evaluation prevented the primary DLSS-NR replacement");
    if (!auxiliary_first) offer_auxiliary();
    submit();
    Check(begin() == addon::TriggerPoint::NONE, "primary recording did not own Present");
  }
  context->MarkNativeNrPassthrough(auxiliary);
  check_present();  // a successful auxiliary evaluate does not own the primary image
  context->MarkNativeNrPassthrough(frame);
  Check(begin() == addon::TriggerPoint::NONE, "full-frame passthrough without a tracked host armed Present fallback");
  Check(begin(true) == addon::TriggerPoint::NONE && context->FrameReady(), "ordinary Present did not arm its marker");
  context->NoteNativeNrSite();  // a new handle appeared after the ordinary effects trigger was armed
  context->MarkNativeNrPassthrough(frame);
  const auto marker = context->OnTechnique(true);
  Check(marker == addon::TriggerPoint::MARKER && !context->Run(&host, D3D12_RESOURCE_STATE_PRESENT, marker).nr_applied,
        "a delayed effects trigger applied NR after a successful native evaluate");
  Check(begin() == addon::TriggerPoint::NONE && !context->FrameReady(), "effects trigger discarded ownership before Present");
  Check(begin(true) == addon::TriggerPoint::NONE && context->FrameReady(), "ordinary Present did not restore its marker");
  runtime->fail = true;
  Check(!replace(frame).nr_applied, "late native failure unexpectedly completed");
  runtime->fail = false;
  frame.native_nr->enabled = false;
  context->MarkNativeNrPassthrough(frame);
  frame.native_nr->enabled = true;
  const auto failed_marker = context->OnTechnique(true);
  Check(failed_marker == addon::TriggerPoint::MARKER
        && !context->Run(&host, D3D12_RESOURCE_STATE_PRESENT, failed_marker).nr_applied,
        "a delayed effects trigger retried a failed native replacement");
  submit();
  check_no_retry();

  settings.native_nr_mode = ui::NativeNrMode::REPLACE;
  begin();
  frame.serial = 17u;
  frame.native_nr->enabled = true;
  frame.reset = true;
  const auto replaced = context->OnNativeNrEvaluate(frame, host, now(), addon::NativeNrPath::REPLACE);
  Check(replaced.nr_applied && replaced.first_pass_reset, "native replacement did not report the actual first-pass reset");
  const auto duplicate = context->OnNativeNrEvaluate(frame, host, now(), addon::NativeNrPath::REPLACE);
  Check(!duplicate.nr_applied && !duplicate.recorded && duplicate.reason == nr::SkipReason::INACTIVE,
        "a duplicate replacement recorded a second NR chain");
  submit();
  Check(begin() == addon::TriggerPoint::NONE, "recovered replacement armed Present");
  frame.reset = false;

  // Source = Present still observes DLSS before native NR, with or without the pre-SR hook.
  // Observation/input capture must not toggle temporal ownership or reset a continuous native history.
  auto observed_dlss = frame;
  observed_dlss.native_nr.reset();
  observed_dlss.feature = NVSDK_NGX_Feature_SuperSampling;
  observed_dlss.serial = 41u;
  for (const auto mode : {ui::NativeNrMode::AFTER, ui::NativeNrMode::REPLACE}) {
    settings.native_nr_mode = mode;
    settings.source = ui::PlacementSource::PRESENT;
    for (const bool pre_upscale : {false, true}) {
      settings.pre_upscale = pre_upscale;
      begin();
      for (unsigned interval = 0u; interval < 3u; ++interval) {
        if (pre_upscale) Check(context->BeforeDlssEvaluate(observed_dlss, host, now()) == nullptr,
            "Source = Present unexpectedly ran pre-SR NR");
        Check(!context->OnDlssEvaluate(observed_dlss, host, now()).nr_applied,
            "Source = Present unexpectedly ran ordinary DLSS-stage NR");
        const auto result = context->OnNativeNrEvaluate(frame, host, now(),
            mode == ui::NativeNrMode::REPLACE ? addon::NativeNrPath::REPLACE : addon::NativeNrPath::AFTER);
        Check(result.nr_applied, "DLSS observation prevented native NR");
        if (interval != 0u) Check(!result.first_pass_reset, "DLSS input capture reset continuous native history");
        submit();
        Check(begin() == addon::TriggerPoint::NONE, "continuous native recording armed Present");
      }
    }
  }
  std::cout << "PASS continuous native history with Source = Present and pre/post-SR observation\n";

  std::vector<float> depth_pixels(size_t(width) * height, .5f);
  auto depth = gpu.Texture(width, height, DXGI_FORMAT_R32_FLOAT, depth_pixels.data(), sizeof(float));
  auto depth_frame = frame;
  depth_frame.depth = depth.Get();
  depth_frame.depth_region = frame.output_region;
  settings.pre_upscale = false;
  const std::array<std::optional<bool>, 3> depth_choices = {std::nullopt, false, true};
  for (const auto mode : {ui::NativeNrMode::AFTER, ui::NativeNrMode::REPLACE}) {
    settings.native_nr_mode = mode;
    for (const bool create_inverted : {false, true}) for (const auto native_depth : depth_choices) {
      depth_frame.snapshot.flags = create_inverted ? NVSDK_NGX_DLSS_Feature_Flags_DepthInverted : 0;
      depth_frame.native_nr->depth_inverted = native_depth;
      for (const auto override_depth : depth_choices) {
        settings.depth_inverted = override_depth;
        begin();
        const auto result = context->OnNativeNrEvaluate(depth_frame, host, now(),
            mode == ui::NativeNrMode::REPLACE ? addon::NativeNrPath::REPLACE : addon::NativeNrPath::AFTER);
        Check(result.nr_applied && result.passes_run == 2u, "native depth-direction check did not run the chain");
        const bool expected = override_depth ? *override_depth : native_depth ? *native_depth : create_inverted;
        Check(runtime->last.depth_inverted == int(expected) && runtime->last.depth.resource == depth.Get(),
              "native After/Replace lost depth direction or binding before runtime evaluation");
        submit();
      }
    }
  }
  settings.depth_inverted.reset();
  std::cout << "PASS native After/Replace depth direction reaches runtime with bound depth and two passes\n";

  settings.source = ui::PlacementSource::DLSS;
  auto dlss = frame;
  dlss.native_nr.reset();
  (void)context->OnDlssEvaluate(dlss, host, now());  // first main DLSS sighting
  for (const auto mode : {ui::NativeNrMode::PARAMETERS, ui::NativeNrMode::AFTER, ui::NativeNrMode::REPLACE}) {
    settings.native_nr_mode = mode;
    for (const bool pre_upscale : {false, true}) for (const bool native_first : {false, true}) for (const bool enabled : {false, true}) {
      settings.pre_upscale = pre_upscale;
      dlss.feature = NVSDK_NGX_Feature_SuperSampling;
      begin();
      (void)context->OnDlssEvaluate(dlss, host, now());
      submit();
      begin();
      frame.native_nr->enabled = true;
      context->MarkNativeNrPassthrough(frame);
      Check(begin() == addon::TriggerPoint::NONE && !context->FrameReady(), "active native NR did not own the frame");
      frame.native_nr->enabled = enabled;
      const auto native_call = [&] {
        if (enabled) context->NoteNativeNrSite();
        if (mode != ui::NativeNrMode::PARAMETERS) {
          const auto path = mode == ui::NativeNrMode::REPLACE ? addon::NativeNrPath::REPLACE : addon::NativeNrPath::AFTER;
          const auto result = context->OnNativeNrEvaluate(frame, host, now(), path);
          Check(result.nr_applied == (enabled && native_first), "native recording ignored current-interval Source ownership");
          if (!result.nr_applied) Check(!result.recorded && result.reason == nr::SkipReason::INACTIVE,
              "disabled or late native call recorded extra Uplift work");
        }
        context->MarkNativeNrPassthrough(frame);
      };
      if (native_first) native_call();
      if (native_first && enabled) {
        frame.native_nr->enabled = false;
        context->MarkNativeNrPassthrough(frame);
        Check(context->BeforeDlssEvaluate(dlss, host, now()) == nullptr
              && !context->OnDlssEvaluate(dlss, host, now()).nr_applied, "later disabled call discarded this interval's native ownership");
      } else if (pre_upscale) {
        Check(context->BeforeDlssEvaluate(dlss, host, now()) != nullptr, "previous native frame blocked Source before upscaling");
        Check(!context->OnDlssEvaluate(dlss, host, now()).nr_applied, "pre-upscale Source ran a second NR after DLSS");
      } else {
        Check(context->OnDlssEvaluate(dlss, host, now()).nr_applied, "previous native frame blocked Source after DLSS");
      }
      if (!native_first) native_call();
      submit();
      const auto point = begin();
      Check(!context->FrameReady() && !context->Run(&host, D3D12_RESOURCE_STATE_PRESENT, point).nr_applied,
            "ordinary DLSS ran again at Present");
    }
  }
  context->Teardown();
  std::cout << "PASS ordinary Source routing, no native failure retries, replacement pixels/failure/alias and one-frame ownership\n";
  std::cout << "PASS previous native activity never blocks Source: three modes, Enabled On/Off, pre/post-SR and both call orders\n";
}

void NativeBridgeDispatch(Gpu& gpu) {
  struct Routing final : addon::NgxRouting {
    unsigned calls = 0u, overrides = 0u, after = 0u;
    bool enabled = false;
    const void* device = nullptr;
    ngx_hooks::SrOverrides DlssPresetOverrides() override { return {}; }
    ngx_hooks::SrOverrides RrPresetOverrides() override { return {}; }
    std::optional<nr::Controls> NativeNrParameterOverrides() override { ++overrides; return nr::Controls{}; }
    bool BeforeNativeNrEvaluate(ID3D12GraphicsCommandList*, const ngx_hooks::DlssFrame& frame) override {
      ++calls; enabled = ngx_hooks::NativeNrEnabled(frame);
      return true;
    }
    void OnNativeNrEvaluate(const void*, ID3D12GraphicsCommandList*, const ngx_hooks::DlssFrame&) override { ++after; }
    const void* DeviceOf(ID3D12GraphicsCommandList*) override { return device; }
    nr::Size SwapchainSize(const void*) override { return {640u, 360u}; }
    bool IsOwnCode(const void*) override { return false; }
    void OnMainEvaluate(const void*, ID3D12GraphicsCommandList*, const ngx_hooks::DlssFrame&) override {}
  } routing;
  routing.device = gpu.device.Get();
  addon::NgxBridge bridge(routing);
  Parameters parameters;
  int handle_identity = 0;
  auto* const handle = reinterpret_cast<NVSDK_NGX_Handle*>(&handle_identity);
  const ngx_hooks::CreateCall create{.list = gpu.list.Get(), .feature = NVSDK_NGX_Feature_Reserved18, .parameters = &parameters};
  bridge.AfterCreate(create, handle, NVSDK_NGX_Result_Success);
  for (const bool no_list : {false, true}) for (const bool enabled : {true, false}) for (const bool unsigned_flag : {false, true}) {
    if (unsigned_flag) parameters.Set(nr::keys::ENABLED, static_cast<unsigned>(enabled));
    else parameters.Set(nr::keys::ENABLED, static_cast<int>(enabled));
    const unsigned before = routing.calls, overrides = routing.overrides;
    const auto original = parameters.values;
    ngx_hooks::EvaluateCall call{.list = no_list ? nullptr : gpu.list.Get(), .handle = handle, .parameters = &parameters};
    bridge.BeforeEvaluate(&call);
    const bool dispatched = enabled && !no_list;
    Check(routing.calls == before + unsigned(dispatched) && (!dispatched || routing.enabled),
          "disabled or list-less native call entered replacement routing");
    Check(call.native_nr_controls.has_value() == enabled && routing.overrides == overrides + unsigned(enabled),
          "disabled native state received parameter overrides");
    Check(call.skip_original == (enabled && !no_list), "disabled or list-less native call skipped its original evaluate");
    bridge.AfterEvaluate(ngx_hooks::NgxApi::D3D12, call.list, handle, &parameters, NVSDK_NGX_Result_Success, !call.skip_original);
    Check(parameters.values == original, "native state dispatch changed the game's Enabled parameter");
  }
  Check(routing.after == 2u, "disabled native state entered the enabled After path");
  bridge.BeforeRelease(handle);
  std::cout << "PASS native bridge dispatch: signed/unsigned Enabled, enabled-only routing and original passthrough\n";
}

void Pixels(Gpu& gpu) {
  Runtime runtime; nr::Timeline timeline([] { return UINT64_MAX; }, [](auto*, auto) {}, [](auto, auto) { return true; });
  nr::Session session(runtime, timeline); session.SetEnabled(true); session.NoteFrameSize({640u, 360u});
  for (unsigned i = 0u; i < 1000u && session.State() != nr::SessionState::ACTIVE; ++i) { session.Tick(); Sleep(1u); }
  Check(session.State() == nr::SessionState::ACTIVE, "identity NR did not load");
  {
    sources::NrPipeline pipeline(gpu.device.Get(), session, timeline); std::string error; Check(pipeline.Initialize(&error), error.c_str());
    constexpr UINT width = 672u, height = 384u;
    std::vector<uint32_t> color_pixels(size_t(width) * height, 0x7f303030u), output_pixels(size_t(width) * height, 0xffb0b0b0u);
    for (UINT y = 12u; y < 372u; ++y) for (UINT x = 16u; x < 656u; ++x) color_pixels[size_t(y) * width + x] = 0x7f606060u;
    auto color = gpu.Texture(width, height, DXGI_FORMAT_R8G8B8A8_UNORM, color_pixels.data(), 4u);
    auto output = gpu.Texture(width, height, DXGI_FORMAT_R8G8B8A8_UNORM, output_pixels.data(), 4u, UAV);
    sources::UavTarget target{.resource = output.Get(), .region = {8u, 4u, 640u, 360u}, .encoding = color::Encoding::SRGB,
        .source = {color.Get(), {16u, 12u, 640u, 360u}}};
    Check(pipeline.RecordUav(gpu.list.Get(), target, {}, {}).nr_applied, "separate Color/Output did not run");
    auto input_read = gpu.Readback(color.Get(), READ), output_read = gpu.Readback(output.Get(), UAV); gpu.Submit();
    Check(output_read.At<uint32_t>(8u, 4u) == 0x7f606060u && output_read.At<uint32_t>(647u, 363u) == 0x7f606060u, "replacement read stale Output or lost source alpha/origin");
    Check(output_read.At<uint32_t>(0u, 0u) == 0xffb0b0b0u && input_read.At<uint32_t>(16u, 12u) == 0x7f606060u, "replacement modified source or pixels outside Output region");
    Barrier(gpu.list.Get(), color.Get(), READ, UAV); target.source_state = UAV;
    Check(pipeline.RecordUav(gpu.list.Get(), target, {}, {}).nr_applied, "separate UAV Color did not run");
    input_read = gpu.Readback(color.Get(), UAV); gpu.Submit(); // validation verifies Color returned to UAV
    runtime.fail = true; Check(!pipeline.RecordUav(gpu.list.Get(), target, {}, {}).nr_applied, "failed NR reported replacement success");
    output_read = gpu.Readback(output.Get(), UAV); input_read = gpu.Readback(color.Get(), UAV); gpu.Submit();
    Check(output_read.At<uint32_t>(8u, 4u) == 0x7f606060u, "failed replacement wrote Output"); runtime.fail = false;
    // Same texture, different regions: copying the source first is required for overlapping areas.
    sources::UavTarget alias{.resource = color.Get(), .region = {0u, 0u, 640u, 360u}, .encoding = color::Encoding::SRGB,
        .source = {color.Get(), {16u, 12u, 640u, 360u}}, .source_state = UAV};
    Check(pipeline.RecordUav(gpu.list.Get(), alias, {}, {}).nr_applied, "aliased atlas replacement failed");
    input_read = gpu.Readback(color.Get(), UAV); gpu.Submit(); Check(input_read.At<uint32_t>(0u, 0u) == 0x7f606060u, "aliased source origin lost");
    // Original RGBA32F UAV support must survive the split source/target refactor.
    std::vector<float> float_pixels(size_t(640u) * 360u * 4u, .25f);
    auto float_image = gpu.Texture(640u, 360u, DXGI_FORMAT_R32G32B32A32_FLOAT, float_pixels.data(), 16u, UAV);
    Check(pipeline.RecordUav(gpu.list.Get(), {.resource = float_image.Get(), .encoding = color::Encoding::SRGB}, {}, {}).nr_applied, "RGBA32F UAV support regressed");
    gpu.Submit();
    // All five optional inputs use independent descriptor tables and follow the foveated work grid.
    std::vector<float> depth_pixels(size_t(width) * height, 1.f), motion_pixels(size_t(width) * height * 2u, 0.f);
    std::vector<uint8_t> mask_pixels(size_t(width) * height, 0u), alpha_pixels(size_t(width) * height, 0u);
    std::vector<uint32_t> ui_pixels(size_t(width) * height, 0u), backbuffer_pixels(size_t(width) * height, 0u);
    for (UINT y = 12u; y < 372u; ++y) for (UINT x = 16u; x < 656u; ++x) {
      const size_t i = size_t(y) * width + x;
      depth_pixels[i] = .1f + .007f * ((7u * x + 13u * y) % 101u);
      mask_pixels[i] = static_cast<uint8_t>((x / 11u + 3u * (y / 7u)) % 256u);
      alpha_pixels[i] = static_cast<uint8_t>((5u * x + y / 3u) % 256u);
      ui_pixels[i] = 0x31000000u | ((x % 256u) << 16u) | ((y % 256u) << 8u) | ((x + y) % 256u);
      backbuffer_pixels[i] = 0xa5000000u | ((3u * x + y) % 0x1000000u);
      motion_pixels[2u * i] = float(int((x / 73u) % 3u) - 1) * 140.f + float(y % 7u) * .2f;
      motion_pixels[2u * i + 1u] = float(int((y / 47u) % 3u) - 1) * 90.f + float(x % 5u) * .3f;
    }
    auto motion = gpu.Texture(width, height, DXGI_FORMAT_R32G32_FLOAT, motion_pixels.data(), 8u);
    auto depth = gpu.Texture(width, height, DXGI_FORMAT_R32_FLOAT, depth_pixels.data(), 4u);
    auto mask = gpu.Texture(width, height, DXGI_FORMAT_R8_UNORM, mask_pixels.data(), 1u);
    auto ui = gpu.Texture(width, height, DXGI_FORMAT_R8G8B8A8_UNORM, ui_pixels.data(), 4u);
    auto backbuffer = gpu.Texture(width, height, DXGI_FORMAT_R8G8B8A8_UNORM, backbuffer_pixels.data(), 4u);
    auto alpha = gpu.Texture(width, height, DXGI_FORMAT_R8_UNORM, alpha_pixels.data(), 1u);
    const auto plan = sources::FoveatedWorkPlan(true, {55u, 55u, 28u, 15u, 50u, 50u}, {1280u, 720u}, {1024u, 576u});
    Check(plan.grid.active(), "test did not exercise foveation"); session.NoteFrameSize({plan.width, plan.height});
    const nr::Rect aux_region{16u, 12u, 640u, 360u};
    nr::FrameInputs inputs; inputs.depth = {depth.Get(), aux_region}; inputs.control_mask = {mask.Get(), aux_region};
    inputs.motion = {motion.Get(), aux_region};
    inputs.backbuffer = {backbuffer.Get(), aux_region}; inputs.ui = {ui.Get(), aux_region}; inputs.ui_alpha = {alpha.Get(), aux_region};
    inputs.motion_scale_x = .75f; inputs.motion_scale_y = -1.25f;
    inputs.native_nr = true; inputs.ui_correction = true;
    std::vector<uint32_t> large_pixels(size_t(1280u) * 720u, 0x7f606060u);
    auto large_color = gpu.Texture(1280u, 720u, DXGI_FORMAT_R8G8B8A8_UNORM, large_pixels.data(), 4u);
    auto large_output = gpu.Texture(1280u, 720u, DXGI_FORMAT_R8G8B8A8_UNORM, large_pixels.data(), 4u, UAV);
    sources::UavTarget large_target{.resource = large_output.Get(), .encoding = color::Encoding::SRGB, .source = {large_color.Get(), {0u, 0u, 1280u, 720u}}};
    sources::PipelineResult foveated;
    for (unsigned retry = 0u; retry < 8u; ++retry) {
      foveated = pipeline.RecordUav(gpu.list.Get(), large_target, inputs, {}, {.image = {plan.width, plan.height}, .foveation = plan.grid});
      if (foveated.reason != nr::SkipReason::RESIZING) break;
      gpu.Submit(); session.Tick();
    }
    if (!foveated.nr_applied) throw std::runtime_error("foveated native NR did not run: reason " + std::to_string(static_cast<uint32_t>(foveated.reason))
        + ", work " + std::to_string(plan.width) + "x" + std::to_string(plan.height) + ", session " + session.Status().message);
    const auto forwarded = runtime.last;
    Check(forwarded.depth.resource && forwarded.control_mask.resource && forwarded.backbuffer.resource && forwarded.ui.resource && forwarded.ui_alpha.resource
        && forwarded.ui_correction, "foveated optional inputs were lost");
    Check(forwarded.depth.resource != depth.Get() && forwarded.depth.rect.width == plan.width && forwarded.ui.rect.height == plan.height, "optional inputs kept the unwarped grid");
    Check(forwarded.motion.resource && forwarded.motion.resource != motion.Get() && forwarded.motion.resource->GetDesc().Width == plan.width
        && forwarded.motion_scale_x == 1.f && forwarded.motion_scale_y == 1.f, "native motion did not follow the warped colour");
    auto depth_read = gpu.Readback(forwarded.depth.resource, READ); auto mask_read = gpu.Readback(forwarded.control_mask.resource, READ);
    auto backbuffer_read = gpu.Readback(forwarded.backbuffer.resource, READ); auto ui_read = gpu.Readback(forwarded.ui.resource, READ);
    auto alpha_read = gpu.Readback(forwarded.ui_alpha.resource, READ); auto motion_read = gpu.Readback(forwarded.motion.resource, READ); gpu.Submit();
    CheckFoveatedPixels(plan, aux_region, depth_read, mask_read, backbuffer_read, ui_read, alpha_read, motion_read,
                        depth_pixels, mask_pixels, backbuffer_pixels, ui_pixels, alpha_pixels, motion_pixels, width);
    auto unsupported_mask = gpu.Texture(width, height, DXGI_FORMAT_R8_UINT, mask_pixels.data(), 1u);
    inputs.control_mask = {unsupported_mask.Get(), aux_region};
    Check(pipeline.RecordUav(gpu.list.Get(), large_target, inputs, {}, {.image = {plan.width, plan.height}, .foveation = plan.grid}).nr_applied
        && !runtime.last.control_mask.resource && runtime.last.depth.resource && runtime.last.ui.resource, "unsupported warped mask blocked NR or left a stale binding");
    gpu.Submit();
    inputs.ui = {}; inputs.ui_alpha = {unsupported_mask.Get(), aux_region};
    Check(pipeline.RecordUav(gpu.list.Get(), large_target, inputs, {}, {.image = {plan.width, plan.height}, .foveation = plan.grid}).nr_applied
        && !runtime.last.ui.resource && !runtime.last.ui_alpha.resource && !runtime.last.ui_correction
        && runtime.last.backbuffer.resource, "failed HUD remapping did not disable UI correction");
    gpu.Submit();
    // A subsequent frame with missing resources clears every binding instead of reusing last frame's game inputs.
    inputs = {}; inputs.native_nr = true;
    Check(pipeline.RecordUav(gpu.list.Get(), large_target, inputs, {}, {.image = {plan.width, plan.height}, .foveation = plan.grid}).nr_applied, "missing optional resources blocked NR");
    Check(!runtime.last.depth.resource && !runtime.last.control_mask.resource && !runtime.last.backbuffer.resource
        && !runtime.last.ui.resource && !runtime.last.ui_alpha.resource && !runtime.last.ui_correction, "missing native resources left stale bindings"); gpu.Submit();
    pipeline.ReleaseIntermediates(); timeline.Flush(std::chrono::milliseconds(0));
  }
  session.OnDeviceDestroyed();
  std::cout << "PASS separate/aliased Color-Output pixels, atlas regions, UAV restoration, failed evaluate, RGBA32F and foveated auxiliary inputs\n";
}
}
int main() { try {
  NativeModes(); ParameterViews(); NativeDepthDirection(); ViewportLifetime(); PresetRestoreRetry(); FrameReservation(); Gpu gpu; CaptureAndPolicy(gpu); NativeRoutingAndOwnership(gpu); NativeBridgeDispatch(gpu); Pixels(gpu); std::cout << "PASS native NR replacement regression\n"; return 0; }
  catch (const std::exception& error) { std::cerr << "FAIL: " << error.what() << '\n'; return 1; } }
