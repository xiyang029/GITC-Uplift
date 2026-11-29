#pragma once

#include <chrono>
#include <cstring>
#include <optional>

#include "addon/nvapi_query.hpp"
#include "addon/reflex_override.hpp"

namespace uplift::addon::reflex {

inline uint32_t CapToIntervalUs(uint32_t fps) {
  return fps == 0u ? 0u : static_cast<uint32_t>((1'000'000ull + fps / 2ull) / fps);
}

inline nvapi::SleepModeParams NativeOptions(nvapi::SleepModeParams params, Choices choices) {
  if (choices.mode != ReflexModeOverride::GAME) {
    params.bLowLatencyMode = choices.mode == ReflexModeOverride::ON || choices.mode == ReflexModeOverride::BOOST;
    params.bLowLatencyBoost = choices.mode == ReflexModeOverride::BOOST;
  }
  const uint32_t interval = CapToIntervalUs(choices.fps);
  if (interval > params.minimumIntervalUs) params.minimumIntervalUs = interval;
  return params;
}

// Replay only known native settings. Pace Present if the driver has not accepted an equal or stricter cap.
class DeviceLimiter {
 public:
  using Clock = std::chrono::steady_clock;

  template<class Submit>
  nvapi::Status OnNative(nvapi::SleepModeParams* params, Choices choices, Submit submit,
                         Clock::time_point now = Clock::now()) {
    if (params == nullptr || params->version != NV_SET_SLEEP_MODE_PARAMS_VER) {
      const auto result = submit(params);
      if (result == nvapi::kOk) {
        native_.reset();
        live_.reset();  // We cannot interpret what the driver accepted.
        last_native_choices_ = {};
        present_can_replay_ = false;
        retry_at_.reset();
        refused_primary_.reset();
        refused_mode_only_.reset();
        rejected_ = false;
      }
      return result;
    }
    const auto game = *params;
    // Keep overriding the mode in native calls, but do not install a persistent FPS cap on
    // a device whose settings we have not been able to replay from Present.
    const Choices applied{choices.mode, present_can_replay_ ? choices.fps : 0u};
    const bool cap_retry_pending = applied != choices && retry_at_ && last_native_choices_ == choices;
    const auto result = ApplyNative(params, applied, now, submit);
    if (result == nvapi::kOk) {
      native_ = game;
      if (!cap_retry_pending) last_native_choices_ = applied;
      if (NativeCapCovers(choices.fps)) paced_fps_ = 0u;
    }
    // A successful fallback is not a successful override. Repeated game calls must not
    // postpone the retry, and a successful mode-only write must not cancel a pending cap retry.
    rejected_ |= cap_retry_pending;
    if (!rejected_) retry_at_.reset();
    else if (!retry_at_) retry_at_ = now + kRetryDelay;
    return result;
  }

  template<class Submit>
  Clock::time_point OnPresent(Choices choices, Clock::time_point now, Submit submit, bool before_frame_generation = false) {
    if (native_) {
      if (last_native_choices_ != choices || (retry_at_ && now >= *retry_at_)) {
        last_native_choices_ = choices;
        auto game = *native_;
        ApplyNative(&game, choices, now, submit);
        if (rejected_) retry_at_ = now + kRetryDelay;
        else {
          retry_at_.reset();
          present_can_replay_ = true;
        }
      }
    }

    const uint32_t software_fps = NativeCapCovers(choices.fps) ? 0u : choices.fps;
    if (software_fps == 0u || paced_fps_ == 0u || before_frame_generation_ != before_frame_generation) {
      last_present_ = now;
    } else {
      const auto deadline = last_present_ + std::chrono::microseconds(CapToIntervalUs(software_fps));
      last_present_ = deadline > now ? deadline : now;  // Never catch up after a slow frame.
    }
    paced_fps_ = software_fps;
    before_frame_generation_ = before_frame_generation;
    return last_present_;
  }

  [[nodiscard]] LiveState State() const {
    LiveState state{.known = live_.has_value(), .rejected = rejected_};
    if (live_) {
      state.mode = live_->bLowLatencyMode == 0u ? 0u : (live_->bLowLatencyBoost == 0u ? 1u : 2u);
      const uint32_t interval = live_->minimumIntervalUs;
      state.fps_cap = interval == 0u ? 0u : static_cast<uint32_t>((1'000'000ull + interval / 2ull) / interval);
    }
    if (paced_fps_ != 0u) {
      state.fps_cap = paced_fps_;
      state.software_cap = true;
      state.software_before_frame_generation = before_frame_generation_;
    }
    return state;
  }

 private:
  static constexpr auto kRetryDelay = std::chrono::seconds(1);

  [[nodiscard]] bool NativeCapCovers(uint32_t fps) const {
    return fps == 0u || (live_ && live_->minimumIntervalUs >= CapToIntervalUs(fps));
  }

  static bool ModeDiffers(const nvapi::SleepModeParams& a, const nvapi::SleepModeParams& b) {
    return a.bLowLatencyMode != b.bLowLatencyMode || a.bLowLatencyBoost != b.bLowLatencyBoost;
  }

  struct RefusedPacket {
    nvapi::SleepModeParams options;
    nvapi::Status status;
    Clock::time_point until;
  };

  template<class Submit>
  static nvapi::Status SubmitOverride(nvapi::SleepModeParams& options, Clock::time_point now,
                                      std::optional<RefusedPacket>& refused, Submit& submit) {
    if (refused && now < refused->until) {
      const auto& prev = refused->options;
      if (prev.version == options.version && !ModeDiffers(prev, options) && prev.minimumIntervalUs == options.minimumIntervalUs &&
          prev.bUseMarkersToOptimize == options.bUseMarkersToOptimize && prev.bUseMinQueueTime == options.bUseMinQueueTime &&
          std::memcmp(prev.rsvd, options.rsvd, sizeof(options.rsvd)) == 0) return refused->status;
    }
    const auto packet = options;
    const auto result = submit(&options);
    if (result == nvapi::kOk) refused.reset();
    else refused = RefusedPacket{packet, result, now + kRetryDelay};
    return result;
  }

  template<class Submit>
  nvapi::Status ApplyNative(nvapi::SleepModeParams* game, Choices choices, Clock::time_point now, Submit& submit) {
    auto options = NativeOptions(*game, choices);
    const bool cap_changed = game->minimumIntervalUs != options.minimumIntervalUs;
    const bool mode_changed = ModeDiffers(*game, options);
    auto* applied = (cap_changed || mode_changed) ? &options : game;
    auto result = applied == game ? submit(game) : SubmitOverride(options, now, refused_primary_, submit);
    rejected_ = result != nvapi::kOk;
    if (rejected_ && cap_changed && mode_changed) {
      options = NativeOptions(*game, {choices.mode, 0u});
      result = SubmitOverride(options, now, refused_mode_only_, submit);
    }
    if (rejected_ && result != nvapi::kOk && applied != game) {
      applied = game;
      result = submit(game);
    }
    if (result == nvapi::kOk) {
      live_ = *applied;
    }
    return result;
  }

  std::optional<nvapi::SleepModeParams> native_;
  std::optional<nvapi::SleepModeParams> live_;
  Choices last_native_choices_{};
  std::optional<Clock::time_point> retry_at_;
  std::optional<RefusedPacket> refused_primary_;
  std::optional<RefusedPacket> refused_mode_only_;
  Clock::time_point last_present_{};
  uint32_t paced_fps_ = 0u;
  bool before_frame_generation_ = false;
  bool present_can_replay_ = false;
  bool rejected_ = false;
};

}  // namespace uplift::addon::reflex
