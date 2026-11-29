#include <d3d11.h>
#include <d3d12.h>
#include <wrl/client.h>

#include <chrono>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "addon/reflex_limiter.hpp"
#include "addon/swapchain_selector.hpp"

using namespace uplift::addon;
using Microsoft::WRL::ComPtr;

namespace {

void Check(bool ok, const char* why) { if (!ok) throw std::runtime_error(why); }

void Restore177FpsCap() {
  using namespace std::chrono_literals;
  const auto now = reflex::DeviceLimiter::Clock::time_point{};
  const reflex::Choices cap177{reflex::ReflexModeOverride::ON, 177u};
  const reflex::Choices cap150{reflex::ReflexModeOverride::ON, 150u};
  const reflex::Choices off{reflex::ReflexModeOverride::ON, 0u};
  reflex::DeviceLimiter native, present;
  nvapi::SleepModeParams game{.version = NV_SET_SLEEP_MODE_PARAMS_VER, .bLowLatencyMode = 1u};
  std::vector<uint32_t> intervals;
  const auto submit = [&](const auto* params) { intervals.push_back(params->minimumIntervalUs); return nvapi::kOk; };
  Check(native.OnNative(&game, cap177, submit) == nvapi::kOk && intervals == std::vector<uint32_t>{0u},
        "an unpaired SetSleepMode call installed a persistent 177 FPS cap");
  present.OnPresent(cap177, now, submit);
  Check(present.OnPresent(cap177, now + 1ms, submit) == now + 5650us && present.State().software_cap,
        "unmatched Present did not pace at 177 FPS in software");
  present.OnPresent(cap150, now + 6ms, submit);
  Check(present.State().fps_cap == 150u && present.OnPresent(off, now + 7ms, submit) == now + 7ms
        && !present.State().software_cap && intervals == std::vector<uint32_t>{0u},
        "changing or clearing the software cap wrote a native interval or kept pacing");

  native.OnPresent(cap177, now, submit);
  native.OnNative(&game, cap177, submit);
  native.OnPresent(cap150, now + 1ms, submit);
  native.OnPresent(off, now + 2ms, submit);
  Check(intervals == std::vector<uint32_t>{0u, 5650u, 5650u, 6667u, 0u}
        && native.State().known && native.State().mode == 1u && native.State().fps_cap == 0u,
        "matched Present did not change or clear the native cap while preserving Reflex mode");
  std::cout << "PASS 177 FPS cap changes and clears with matching or unmatched device identities\n";
}

void BoostToOnAndRestore() {
  using reflex::ReflexModeOverride;
  reflex::DeviceLimiter limiter;
  nvapi::SleepModeParams game{.version = NV_SET_SLEEP_MODE_PARAMS_VER, .bLowLatencyMode = 1u,
      .bLowLatencyBoost = 1u, .minimumIntervalUs = 2000u, .bUseMarkersToOptimize = 1u};
  std::vector<nvapi::SleepModeParams> requests;
  const auto accept = [&](const auto* params) { requests.push_back(*params); return nvapi::kOk; };
  const auto now = reflex::DeviceLimiter::Clock::time_point{};
  Check(limiter.OnNative(&game, {ReflexModeOverride::ON, 0u}, accept, now) == nvapi::kOk
        && requests.size() == 1u && requests.back().bLowLatencyMode && !requests.back().bLowLatencyBoost
        && requests.back().minimumIntervalUs == 2000u && requests.back().bUseMarkersToOptimize
        && game.bLowLatencyBoost && limiter.State().mode == 1u,
        "On retained the game's Boost or changed the original packet/cap/markers");
  limiter.OnPresent({ReflexModeOverride::BOOST, 0u}, now, accept);
  Check(requests.size() == 2u && requests.back().bLowLatencyBoost && limiter.State().mode == 2u,
        "live Boost did not restore maximum-clock mode");
  limiter.OnPresent({ReflexModeOverride::ON, 0u}, now, accept);
  Check(requests.size() == 3u && !requests.back().bLowLatencyBoost && limiter.State().mode == 1u,
        "live On did not clear Boost");
  limiter.OnPresent({ReflexModeOverride::OFF, 0u}, now, accept);
  Check(requests.size() == 4u && !requests.back().bLowLatencyMode && !requests.back().bLowLatencyBoost,
        "Off retained low latency or Boost");
  limiter.OnPresent({ReflexModeOverride::GAME, 0u}, now, accept);
  Check(requests.size() == 5u && requests.back().bLowLatencyMode && requests.back().bLowLatencyBoost
        && requests.back().minimumIntervalUs == game.minimumIntervalUs && limiter.State().mode == 2u,
        "Game failed to restore the game's original Boost and cap");
  std::cout << "PASS native and live Boost-to-On changes, Off and original Boost restoration\n";
}

void NativeModeAndRetry() {
  using namespace std::chrono_literals;
  using reflex::ReflexModeOverride;
  const auto now = reflex::DeviceLimiter::Clock::time_point{};
  const reflex::Choices cap{ReflexModeOverride::BOOST, 177u};
  reflex::DeviceLimiter limiter;
  nvapi::SleepModeParams game{.version = NV_SET_SLEEP_MODE_PARAMS_VER, .bLowLatencyMode = 1u,
                              .minimumIntervalUs = 2000u, .bUseMarkersToOptimize = 1u};
  std::vector<nvapi::SleepModeParams> requests;
  const auto accept = [&](const auto* params) { requests.push_back(*params); return nvapi::kOk; };
  limiter.OnNative(&game, {ReflexModeOverride::OFF, 0u}, accept, now);
  Check(requests.size() == 1 && !requests.back().bLowLatencyMode && requests.back().minimumIntervalUs == 2000u,
        "mode-only override did not apply before any Present replay");
  Check(limiter.State().known && limiter.State().mode == 0u, "accepted native Off was not recorded");
  limiter.OnNative(&game, cap, accept, now);
  Check(requests.size() == 2 && requests.back().bLowLatencyBoost && requests.back().minimumIntervalUs == 2000u
        && requests.back().bUseMarkersToOptimize && !game.bLowLatencyBoost && limiter.State().mode == 2u,
        "unmatched device lost mode override or received an Uplift driver cap");

  limiter.OnPresent(cap, now, accept);
  Check(requests.size() == 3 && requests.back().minimumIntervalUs == 5650u && !limiter.State().software_cap,
        "matching Present did not take over from the mode-only packet");
  const auto refuse_cap = [&](const auto* params) {
    requests.push_back(*params);
    return params->minimumIntervalUs == 5650u ? NVAPI_ERROR : nvapi::kOk;
  };
  Check(limiter.OnNative(&game, cap, refuse_cap, now + 1ms) == nvapi::kOk && requests.size() == 5
        && limiter.State().rejected && requests[3].minimumIntervalUs == 5650u && requests.back().minimumIntervalUs == 2000u
        && requests.back().bLowLatencyBoost && requests.back().bUseMarkersToOptimize && limiter.State().mode == 2u,
        "rejected game-thread cap did not keep the requested mode and original game interval");
  limiter.OnNative(&game, cap, refuse_cap, now + 400ms);
  limiter.OnPresent(cap, now + 500ms, accept);
  Check(requests.size() == 6 && limiter.State().software_cap && limiter.State().rejected
        && limiter.State().known && limiter.State().mode == 2u,
        "fallback retried too soon or stopped software pacing");
  limiter.OnPresent(cap, now + 1001ms, accept);
  Check(requests.size() == 7 && requests.back().minimumIntervalUs == 5650u && limiter.State().mode == 2u
        && !limiter.State().software_cap && !limiter.State().rejected,
        "game-thread fallback canceled or repeatedly postponed the Present retry");
  const auto refuse_boost = [&](const auto* params) {
    requests.push_back(*params);
    return params->bLowLatencyBoost ? NVAPI_ERROR : nvapi::kOk;
  };
  limiter.OnNative(&game, cap, refuse_boost, now + 1100ms);
  Check(requests.size() == 10, "the cap and mode-only fallback were not both tried");
  limiter.OnNative(&game, cap, refuse_boost, now + 1200ms);
  Check(requests.size() == 11 && !requests.back().bLowLatencyBoost && requests.back().minimumIntervalUs == 2000u,
        "identical refused overrides were re-submitted, or the original game packet was not forwarded");
  game.bUseMarkersToOptimize = 0u;
  limiter.OnNative(&game, cap, refuse_boost, now + 1300ms);
  Check(requests.size() == 14 && !requests[11].bUseMarkersToOptimize && !requests[12].bUseMarkersToOptimize,
        "a changed native packet did not bypass the refusal cache");
  std::cout << "PASS pending native Reflex mode, mode-only fallback, and identical-packet retry backoff\n";
}

void SoftwareCapKeepsNativeMode() {
  using reflex::ReflexModeOverride;
  const auto now = reflex::DeviceLimiter::Clock::time_point{};
  for (uint32_t mode = 0u; mode <= 2u; ++mode) for (bool real_frames : {false, true}) {
    reflex::DeviceLimiter limiter;
    nvapi::SleepModeParams game{.version = NV_SET_SLEEP_MODE_PARAMS_VER,
        .bLowLatencyMode = mode != 0u, .bLowLatencyBoost = mode == 2u};
    const auto refuse_cap = [](const auto* params) { return params->minimumIntervalUs ? NVAPI_ERROR : nvapi::kOk; };
    Check(limiter.OnNative(&game, {}, refuse_cap, now) == nvapi::kOk, "native mode was not accepted");
    limiter.OnPresent({ReflexModeOverride::GAME, 60u}, now, refuse_cap, real_frames);
    const auto state = limiter.State();
    Check(state.known && state.mode == mode && state.software_cap && state.fps_cap == 60u
          && state.software_before_frame_generation == real_frames && state.rejected,
          "software cap hid or invented the last accepted native mode");
    limiter.OnPresent({}, now, refuse_cap);
    Check(limiter.State().known && limiter.State().mode == mode && !limiter.State().software_cap,
          "clearing software cap lost the native mode");
  }
  std::cout << "PASS software cap retains accepted native Off/On/Boost and real-frame scope\n";
}

void Policy() {
  using namespace std::chrono_literals;
  const auto now = reflex::DeviceLimiter::Clock::time_point{};
  reflex::DeviceLimiter limiter, other;
  std::vector<nvapi::SleepModeParams> requests;
  const auto accept = [&](const auto* params) { requests.push_back(*params); return nvapi::kOk; };
  const auto refuse = [&](const auto* params) { requests.push_back(*params); return NVAPI_ERROR; };
  const reflex::Choices cap{reflex::ReflexModeOverride::BOOST, 60u};
  Check(limiter.OnPresent({}, now, accept) == now, "an uncapped device waited");
  Check(limiter.OnPresent(cap, now, accept) == now && limiter.State().software_cap && limiter.State().fps_cap == 60u,
        "first software present did not arm the cap");
  Check(limiter.OnPresent(cap, now + 1ms, accept) == now + 16667us && !other.State().software_cap,
        "software cap did not wait for its deadline or affected another device");
  Check(limiter.OnPresent({{}, 90u}, now + 17ms, accept) == now + 27778us, "changing the cap did not change its cadence");
  Check(limiter.OnPresent(cap, now + 50ms, accept) == now + 50ms
        && limiter.OnPresent(cap, now + 51ms, accept) == now + 66667us, "software cap tried to catch up after a slow frame");
  Check(limiter.OnPresent({}, now + 52ms, accept) == now + 52ms && !limiter.State().software_cap && requests.empty(),
        "software cap wrote NVAPI settings for a device whose original packet is unknown");

  nvapi::SleepModeParams game{.version = NV_SET_SLEEP_MODE_PARAMS_VER};
  game.minimumIntervalUs = 20000u;  // A stricter 50 FPS native cap, even with Reflex off.
  game.bUseMarkersToOptimize = 1u;
  limiter.OnPresent(cap, now + 53ms, accept);
  limiter.OnNative(&game, cap, accept, now + 53ms);
  limiter.OnPresent(cap, now + 53ms, accept);
  Check(limiter.State().known && !limiter.State().software_cap && limiter.State().fps_cap == 50u && game.bLowLatencyMode == 0u
        && requests.back().bLowLatencyBoost && requests.back().bUseMarkersToOptimize,
        "native takeover changed the game packet or discarded its settings");
  Check(limiter.OnPresent({}, now + 54ms, accept) == now + 54ms && requests.back().minimumIntervalUs == 20000u && !requests.back().bLowLatencyMode,
        "clearing Uplift's settings also cleared the game's cap");
  game.version = 0u;
  const auto count = requests.size();
  other.OnNative(&game, cap, accept);
  other.OnPresent({{}, 90u}, now, accept);
  Check(requests.size() == count + 1 && other.State().software_cap && !other.State().known && requests.back().version == 0u,
        "unknown game ABI was rewritten or used to replay a request");

  reflex::DeviceLimiter failed_native;
  game = {.version = NV_SET_SLEEP_MODE_PARAMS_VER};
  const size_t before_fallback = requests.size();
  const auto refuse_rewrite = [&](const auto* params) {
    requests.push_back(*params);
    return params->minimumIntervalUs ? NVAPI_ERROR : nvapi::kOk;
  };
  Check(failed_native.OnNative(&game, cap, refuse_rewrite, now) == nvapi::kOk && requests.size() == before_fallback + 1,
        "native override was attempted before verifying the Present device");
  Check(failed_native.OnPresent(cap, now, refuse_rewrite, true) == now && requests.size() == before_fallback + 3
        && failed_native.State().rejected && requests.back().minimumIntervalUs == 0u && requests.back().bLowLatencyBoost,
        "rejected native replay did not keep the requested mode and arm software pacing");
  failed_native.OnNative(&game, cap, refuse_rewrite, now + 1ms);
  Check(failed_native.OnPresent(cap, now + 1ms, refuse_rewrite, true) == now + 16667us
        && failed_native.State().software_cap && failed_native.State().rejected
        && failed_native.State().software_before_frame_generation && failed_native.State().fps_cap == 60u,
        "repeated native refusal disabled or reset software pacing or lost its real-frame status");
  Check(failed_native.OnPresent(cap, now + 20ms, refuse_rewrite) == now + 20ms
        && !failed_native.State().software_before_frame_generation,
        "switching away from the early route did not update the software cap status");
  Check(failed_native.OnPresent(cap, now + 1s, accept) == now + 1s && !failed_native.State().software_cap,
        "an accepted native cap did not take over from software pacing");
  const auto before_restore = requests.size();
  failed_native.OnPresent({}, now + 1010ms, refuse);
  Check(requests.size() == before_restore + 1 && failed_native.State().rejected && failed_native.State().fps_cap == 60u,
        "a failed restore was not reported or replaced the last accepted cap");
  failed_native.OnPresent({}, now + 1500ms, accept);
  Check(requests.size() == before_restore + 1, "a failed restore retried too soon");
  failed_native.OnPresent({}, now + 2010ms, accept);
  Check(requests.size() == before_restore + 2 && !failed_native.State().rejected && failed_native.State().fps_cap == 0u,
        "a failed restore was not retried or did not clear the cap after success");

  Check(failed_native.OnPresent(cap, now + 3s, refuse_rewrite) == now + 3s
        && failed_native.OnPresent(cap, now + 3s + 1ms, refuse_rewrite) == now + 3s + 16667us,
        "native replay refusal did not start software pacing");
  game.minimumIntervalUs = 20000u;
  const auto refuse_boost = [&](const auto* params) { requests.push_back(*params); return params->bLowLatencyBoost ? NVAPI_ERROR : nvapi::kOk; };
  const auto before_boost_refusal = requests.size();
  const reflex::Choices stricter{cap.mode, 30u};
  failed_native.OnNative(&game, stricter, refuse_boost, now + 3s + 2ms);
  Check(requests.size() == before_boost_refusal + 3 && requests[before_boost_refusal].minimumIntervalUs == 33333u
        && requests[before_boost_refusal + 1].minimumIntervalUs == 20000u && requests[before_boost_refusal + 1].bLowLatencyBoost
        && !requests.back().bLowLatencyBoost && requests.back().minimumIntervalUs == 20000u,
        "after refusing both overrides, driver did not receive the unmodified game packet");
  Check(failed_native.OnPresent(cap, now + 3s + 3ms, refuse_boost) == now + 3s + 3ms
        && failed_native.State().rejected && !failed_native.State().software_cap && failed_native.State().fps_cap == 50u,
        "a refused mode triggered software pacing despite the stricter native cap");
  std::cout << "PASS software cap fallback, real-frame scope, native handover and restoration retry\n";
}

void PrimaryPacing() {
  using namespace std::chrono_literals;
  const auto now = std::chrono::steady_clock::time_point{};
  const int primary = 0, secondary = 1;
  SwapchainSelector selector;
  Check(selector.OnPresent(&primary, now), "first Present was not selected");
  selector.BeginPacing();
  Check(!selector.OnPresent(&secondary, now + 1001ms), "1 FPS pacing handed off the primary swapchain");
  selector.EndPacing(now + 1002ms);
  Check(!selector.OnPresent(&secondary, now + 2001ms) && selector.OnPresent(&secondary, now + 2002ms),
        "pacing completion did not restart the handoff timeout");
  selector.BeginPacing();
  selector.Forget(&primary);
  Check(selector.Primary() == &secondary, "forgetting a non-primary runtime lost the owner");
  selector.Forget(&secondary);
  Check(selector.OnPresent(&primary, now + 2003ms) && selector.OnPresent(&secondary, now + 3003ms),
        "forgetting the owner left pacing or ownership behind");
  std::cout << "PASS primary swapchain stays selected during 1 FPS pacing\n";
}

void Hardware(IUnknown* device, const char* api) {
  using namespace std::chrono_literals;
  reflex::SetDesired(reflex::ReflexModeOverride::BOOST, 60u);
  const auto start = reflex::DeviceLimiter::Clock::now();
  for (int frame = 0; frame <= 6; ++frame) reflex::OnPresent(device, reflex::Desired());
  Check(reflex::DeviceLimiter::Clock::now() - start >= 95ms, "the software cap did not pace Present calls");
  auto live = reflex::ReadLiveState(device);
  Check(live.software_cap && !live.known && live.fps_cap == 60u, "no software cap without a native request");
  reflex::SetDesired({}, 90u);
  reflex::OnPresent(device, reflex::Desired());
  live = reflex::ReadLiveState(device);
  Check(live.software_cap && live.fps_cap == 90u, "software cap did not update");
  reflex::SetDesired({}, 0u);
  reflex::OnPresent(device, reflex::Desired());
  live = reflex::ReadLiveState(device);
  Check(!live.known && !live.software_cap && !live.rejected && live.fps_cap == 0u, "software cap did not clear");
  reflex::OnDestroyDevice(device);
  std::cout << "PASS " << api << " software timing, 60 FPS, 90 FPS, and clear without a native Reflex call\n";
}

template<class Device>
void HardwareNative(ComPtr<Device>& device, IUnknown* other, const char* api) {
  const auto set_sleep_mode = nvapi::Interface<decltype(&NvAPI_D3D_SetSleepMode)>(nvapi::SetSleepModeId());
  const auto init = nvapi::Interface<decltype(&NvAPI_Initialize)>(nvapi::InterfaceId("NvAPI_Initialize"));
  if (!set_sleep_mode || !init || init() != nvapi::kOk) {
    std::cout << "SKIP " << api << " native Reflex: NVAPI is unavailable\n";
    return;
  }
  reflex::EnsureReflexHook([] { return true; });  // the test executable remains loaded until process exit
  Check(reflex::HookInstalled(), "the native Reflex detour did not install");
  reflex::SetDesired({}, 0u);
  nvapi::SleepModeParams game{.version = NV_SET_SLEEP_MODE_PARAMS_VER};
  const auto status = set_sleep_mode(device.Get(), &game);
  if (status != nvapi::kOk) {
    std::cout << "SKIP " << api << " native Reflex lifecycle: the driver declined a test device (" << status << ")\n";
    return;
  }
  Check(reflex::ReadLiveState(device.Get()).known && reflex::ReadLiveState(device.Get()).known,
        "native settings did not stay attached across reads of the same device");
  reflex::SetDesired(reflex::ReflexModeOverride::ON, 0u);
  Check(!reflex::ReadLiveState(other).known, "an unmatched Present device inherited another device's Reflex state");
  reflex::OnDestroyDevice(device.Get());
  Check(reflex::ReadLiveState(device.Get()).known, "ReShade teardown erased state before this native device was released");
  device.Reset();
  Check(!reflex::ReadLiveState(other).known, "released native device left behind state on another device");
  reflex::SetDesired({}, 0u);
  std::cout << "PASS " << api << " native Reflex capture and device-owned lifetime\n";
}

}  // namespace

int main(int argc, char** argv) try {
  Restore177FpsCap();
  BoostToOnAndRestore();
  NativeModeAndRetry();
  SoftwareCapKeepsNativeMode();
  Policy();
  PrimaryPacing();
  if (argc == 2 && std::string_view(argv[1]) == "--hardware") {
    ComPtr<ID3D11Device> dx11;
    Check(SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0u, nullptr, 0u, D3D11_SDK_VERSION,
                                      &dx11, nullptr, nullptr)), "could not make hardware D3D11 device");
    Hardware(dx11.Get(), "D3D11");
    ComPtr<ID3D12Device> dx12;
    Check(SUCCEEDED(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&dx12))), "could not make hardware D3D12 device");
    Hardware(dx12.Get(), "D3D12");
    HardwareNative(dx11, dx12.Get(), "D3D11");
    // Create an unmatched probe for D3D12 even if the D3D11 lifecycle test released its device.
    Check(SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0u, nullptr, 0u, D3D11_SDK_VERSION,
                                      dx11.ReleaseAndGetAddressOf(), nullptr, nullptr)), "could not make a D3D11 probe device");
    HardwareNative(dx12, dx11.Get(), "D3D12");
  }
  return 0;
} catch (const std::exception& error) {
  std::cerr << error.what() << '\n';
  return 1;
}
