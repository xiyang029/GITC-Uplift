#pragma once

#include <optional>

namespace uplift::ui {

struct SettingDescriptor;
struct Settings;

// Apply live controls immediately; keep one draft for a release-only control.
class NumericEdit {
 public:
  void BeginFrame() { seen_ = false; }
  double Preview(const SettingDescriptor& row, double fallback) const;
  bool Update(Settings& settings, const SettingDescriptor& row, double value, bool edited, bool active);
  bool EndFrame(Settings& settings);  // the page or row can disappear before ImGui reports release
  bool Commit(Settings& settings);
  void Cancel() { draft_.reset(); }
  void Cancel(const SettingDescriptor& row);

 private:
  struct Draft {
    const SettingDescriptor* row;
    double original;
    double value;
  };
  std::optional<Draft> draft_;
  bool seen_ = false;
};

}  // namespace uplift::ui
