#pragma once

#include <d3d12.h>
#include <wrl/client.h>

#include <array>
#include <chrono>
#include <cstdint>
#include <vector>

#include "nr/timeline.hpp"

namespace uplift::testing { struct HudGpuTimingProbe; }

namespace uplift::color {

enum class HudGpuStage : uint32_t { TOTAL, SOURCE_COPY, ENCODE, NR, LOOK, FINAL_COPY, DECODE, COMPOSE, FUSED_DECODE, COUNT };
inline constexpr uint32_t HUD_GPU_STAGES = static_cast<uint32_t>(HudGpuStage::COUNT);

struct HudGpuSample {
  bool fused = false;
  bool hud = true;  // false: ordinary Present without HUD composition
  uint32_t width = 0u, height = 0u;
  DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
  std::array<double, HUD_GPU_STAGES> ms{};
  uint32_t stages = 0u;  // completed pairs only; an absent stage is not a zero-time measurement
  [[nodiscard]] double TailMs() const {
    return ms[static_cast<uint32_t>(HudGpuStage::FINAL_COPY)] + ms[static_cast<uint32_t>(HudGpuStage::DECODE)]
        + ms[static_cast<uint32_t>(HudGpuStage::COMPOSE)] + ms[static_cast<uint32_t>(HudGpuStage::FUSED_DECODE)];
  }
};

namespace detail {
// Bounded, non-overlapping windows; discarded windows require no percentile work.
struct HudGpuReportWindow {
  using Clock = std::chrono::steady_clock;
  static constexpr size_t SAMPLES = 120u;
  std::vector<HudGpuSample> samples;
  Clock::time_point last_report = Clock::now();
  bool Push(const HudGpuSample& sample, Clock::time_point now);
};
}  // namespace detail

// Timestamp/readback slots are reused after the owner fence or the existing Present timeline.
// Poll never waits, and a full ring simply drops a timing sample rather than slowing the game.
class HudGpuTimingD3D12 {
 public:
  bool Initialize(ID3D12Device* device, ID3D12Fence* completion_fence = nullptr);
  bool Begin(ID3D12GraphicsCommandList* list, bool fused, uint32_t width, uint32_t height, DXGI_FORMAT format, bool hud = true);
  void Stamp(ID3D12GraphicsCommandList* list, HudGpuStage stage, bool end);
  void SetFused(bool fused);
  void Finish(ID3D12GraphicsCommandList* list, bool applied);
  // Pass the value already signalled by the owner; 0 quarantines the slot. Never signals a queue.
  void Submitted(ID3D12CommandQueue* queue, uint64_t completion_value);
  // One-shot ordinary Present recording: use its existing frame completion, without another queue signal.
  void TrackPresent(nr::Timeline& timeline, const nr::Mark& mark, ID3D12CommandQueue* queue);
  void Poll();
  [[nodiscard]] uint64_t Dropped() const { return dropped_; }

 private:
  friend struct uplift::testing::HudGpuTimingProbe;
  static constexpr uint32_t RING = 16u, QUERIES = HUD_GPU_STAGES * 2u;
  struct Slot {
    HudGpuSample sample;
    uint32_t starts = 0u, ends = 0u;
    uint64_t fence = 0u, frequency = 0u;
    nr::Timeline* timeline = nullptr;
    nr::Mark mark;
    bool pending = false, resolved = false, applied = false;
  };
  void Report(const HudGpuSample& sample);
  Microsoft::WRL::ComPtr<ID3D12QueryHeap> heap_;
  Microsoft::WRL::ComPtr<ID3D12Resource> readback_;
  Microsoft::WRL::ComPtr<ID3D12Fence> fence_;
  std::array<Slot, RING> slots_{};
  std::array<detail::HudGpuReportWindow, 3> report_;  // HUD split, HUD fused, ordinary Present
  int current_ = -1;
  uint32_t next_ = 0u;
  uint64_t dropped_ = 0u;
};

}  // namespace uplift::color
