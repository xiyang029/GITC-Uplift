#include "addon/swapchain_selector.hpp"

namespace uplift::addon {

bool SwapchainSelector::OnPresent(const void* swapchain, std::chrono::steady_clock::time_point now) {
  if (primary_ == nullptr || (swapchain != primary_ && pacing_ == 0u && now - last_present_ >= handover_)) {
    primary_ = swapchain;
  }
  if (swapchain != primary_) return false;
  last_present_ = now;
  return true;
}

void SwapchainSelector::EndPacing(std::chrono::steady_clock::time_point now) {
  if (pacing_ == 0u) return;
  --pacing_;
  if (now > last_present_) last_present_ = now;
}

void SwapchainSelector::Forget(const void* swapchain) {
  if (primary_ != swapchain) return;
  primary_ = nullptr;
  pacing_ = 0u;
}

}  // namespace uplift::addon
