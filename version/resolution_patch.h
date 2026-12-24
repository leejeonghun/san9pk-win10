// Copyright 2026 jeonghun

#ifndef SAN9PK_WIN10_VERSION_RESOLUTION_PATCH_H_
#define SAN9PK_WIN10_VERSION_RESOLUTION_PATCH_H_

#include <cstdint>

namespace resolution {

bool install();
bool is_applied();
int32_t target_width();
int32_t target_height();

}  // namespace resolution

#endif  // SAN9PK_WIN10_VERSION_RESOLUTION_PATCH_H_
