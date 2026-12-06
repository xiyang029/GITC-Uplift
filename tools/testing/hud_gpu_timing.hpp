#pragma once

#include "color/hud_composer_d3d12.hpp"
#include "sources/nr_pipeline.hpp"

namespace uplift::testing {

// Observe the real report windows without consuming samples or adding a runtime queue/callback.
struct HudGpuTimingProbe {
  static std::vector<color::HudGpuSample> Samples(color::HudGpuTimingD3D12& timer) {
    timer.Poll();
    std::vector<color::HudGpuSample> samples;
    for (const auto& window : timer.report_) samples.insert(samples.end(), window.samples.begin(), window.samples.end());
    return samples;
  }
  static std::vector<color::HudGpuSample> Samples(color::HudComposerD3D12& composer) {
    return composer.timing_ ? Samples(*composer.timing_) : std::vector<color::HudGpuSample>{};
  }
  static std::vector<color::HudGpuSample> Samples(sources::NrPipeline& pipeline) {
    return pipeline.present_timing_ ? Samples(*pipeline.present_timing_) : std::vector<color::HudGpuSample>{};
  }
};

}  // namespace uplift::testing
