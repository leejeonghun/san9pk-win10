// Copyright 2026 jeonghun

#ifndef SAN9PK_WIN10_VERSION_RESOLUTION_CONFIG_H_
#define SAN9PK_WIN10_VERSION_RESOLUTION_CONFIG_H_

#include <cstdint>

namespace resolution {

constexpr int32_t kOrigWidth = 1024;
constexpr int32_t kOrigHeight = 768;
constexpr int32_t kBottomBarHeight = 32;
constexpr int32_t kOrigRightPanelX = 0x283;
constexpr int32_t kMaxDimension = 0x7FFF;  // Fits signed/unsigned 16-bit width fields.

struct metrics {
  int32_t width = kOrigWidth;
  int32_t height = kOrigHeight;
  int32_t work_height = kOrigHeight - kBottomBarHeight;
  int32_t delta_w = 0;
  int32_t delta_h = 0;
  int32_t offset_x = 0;
  int32_t offset_y = 0;
  int32_t half_w = kOrigWidth / 2;
  int32_t half_h = kOrigHeight / 2;
  int32_t right_panel_x = kOrigRightPanelX;
};

inline bool is_supported_resolution(int32_t width, int32_t height) {
  return width >= kOrigWidth && height >= kOrigHeight &&
         (width > kOrigWidth || height > kOrigHeight) &&
         width <= kMaxDimension && height <= kMaxDimension;
}

inline metrics compute_metrics(int32_t width, int32_t height) {
  metrics m;
  m.width = width;
  m.height = height;
  m.work_height = height - kBottomBarHeight;
  m.delta_w = width - kOrigWidth;
  m.delta_h = height - kOrigHeight;
  m.offset_x = m.delta_w / 2;
  m.offset_y = m.delta_h / 2;
  m.half_w = width / 2;
  m.half_h = height / 2;
  m.right_panel_x = kOrigRightPanelX + m.delta_w;
  return m;
}

}  // namespace resolution

#endif  // SAN9PK_WIN10_VERSION_RESOLUTION_CONFIG_H_
