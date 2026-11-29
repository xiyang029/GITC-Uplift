#include "ui/controls_coalescer.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

#include "ui/settings_schema.hpp"

namespace uplift::ui {
namespace {

bool ApplyValue(Settings& settings, const SettingDescriptor& row, double value) {
  if (!std::isfinite(value)) return false;
  if (row.special != value) value = std::clamp(value, row.min, DescriptorMax(row));
  const double previous = row.get(settings);
  if (value == previous) return false;
  row.set(settings, value);
  return row.get(settings) != previous;
}

}  // namespace

double NumericEdit::Preview(const SettingDescriptor& row, double fallback) const {
  return draft_ && draft_->row == &row ? draft_->value : fallback;
}

bool NumericEdit::Update(Settings& settings, const SettingDescriptor& row, double value, bool edited, bool active) {
  bool changed = false;
  if (edited) {
    if (draft_ && draft_->row != &row) changed = Commit(settings);
    if ((row.flags & setting_flags::APPLY_ON_RELEASE) == 0u) return ApplyValue(settings, row, value) || changed;
    if (!draft_) draft_ = Draft{&row, row.get(settings), value};
    else draft_->value = value;
  }
  if (draft_ && draft_->row == &row) {
    seen_ = true;
    if (!active) changed |= Commit(settings);
  }
  return changed;
}

bool NumericEdit::EndFrame(Settings& settings) {
  return !seen_ && Commit(settings);
}

bool NumericEdit::Commit(Settings& settings) {
  const auto draft = std::exchange(draft_, std::nullopt);
  return draft && draft->row->get(settings) == draft->original && ApplyValue(settings, *draft->row, draft->value);
}

void NumericEdit::Cancel(const SettingDescriptor& row) {
  if (draft_ && draft_->row == &row) Cancel();
}

}  // namespace uplift::ui
