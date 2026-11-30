#pragma once

#include <chrono>
#include <cstdint>
#include <optional>
#include <string_view>

#include "addon/hud_tags.hpp"

namespace uplift::addon {

// HUD-less (design §3): can this Present's HUD-less image be used. Pure: the Present fills the facts.

// Use starts only after this many usable Presents in a row (design §3, condition 2). Checked against the owner's
// Witcher 3 trace before release.
inline constexpr uint32_t HUD_SETTLE_PRESENTS = 8u;

struct HudFrameFacts {
  uint32_t width = 0;
  uint32_t height = 0;
  uint32_t format = 0;  // the backbuffer's DXGI_FORMAT or VkFormat
  TagApi api = TagApi::UNKNOWN;
  bool early = false;               // ReShade sits before frame generation
  bool effects_on = false;          // frame_facts.effects_on, read before BeginFrame
  bool technique_expected = false;  // an Uplift technique is expected this frame
};

// USABLE when every condition holds, else the first that fails. `use_wanted`: UICorrection On.
// `frame_generation_reads`: FgInput::FrameGenerationReads.
[[nodiscard]] HudReason DecideHudFrame(bool use_wanted, bool frame_generation_reads, const TakeResult& taken, const HudFrameFacts& back_buffer);

// The reason's English (text/hudless_messages.hpp), for Details and the log.
[[nodiscard]] std::string_view HudReasonText(HudReason reason);
// A Present that did not use correction is not always a dropout: when frame generation does not read
// Uplift's output there was no correction to lose, so it must not consume the retry budget.
[[nodiscard]] constexpr bool IsHudDropoutReason(HudReason reason) noexcept {
  return reason != HudReason::NOT_READ;
}
// Logs the three formats behind a FORMAT reason, once for each new set of them: the reason alone does not say which one NR cannot use.
void NoteHudFormats(HudReason reason, const TakeResult& taken, const HudFrameFacts& back_buffer);

class HudSettle {
 public:
  // Usable once the last HUD_SETTLE_PRESENTS Presents, this one included, were all usable.
  HudReason Check(HudReason reason) noexcept;
  // Called when a Present that used correction did not use it this frame. NOT_READ is a design-time
  // no-use, so it is ignored here rather than consuming a retry. One real loss is allowed; a second
  // within the retry window keeps the ordinary backbuffer path until reset.
  bool OnDropout(HudReason reason, std::chrono::steady_clock::time_point now) noexcept;
  void Reset() noexcept;

 private:
  uint32_t usable_ = 0;
  std::optional<std::chrono::steady_clock::time_point> last_dropout_;
  bool unstable_ = false;
};

}  // namespace uplift::addon
