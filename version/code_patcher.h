// Copyright 2016 jeonghun

#ifndef SAN9PK_WIN10_VERSION_CODE_PATCHER_H_
#define SAN9PK_WIN10_VERSION_CODE_PATCHER_H_

#include <cstdint>
#include <vector>

class code_patcher final {
 public:
  code_patcher() = default;
  ~code_patcher() = default;

  bool apply(void *addr_ptr, const void *code_ptr, uint32_t length);
  bool undo();

  static bool write_bytes(uintptr_t addr, const void *data, uint32_t length);
  static bool write_u8(uintptr_t addr, uint8_t value);
  static bool write_u16(uintptr_t addr, uint16_t value);
  static bool write_i32(uintptr_t addr, int32_t value);
  static bool add_i32(uintptr_t addr, int32_t delta);
  static bool write_call(uintptr_t site_va, const void *target);
  static bool write_jmp(uintptr_t site_va, const void *target);

 private:
  std::vector<uint8_t> backup_;
  void *addr_ptr_ = nullptr;
  uint32_t protect_flag_ = 0;
};

#endif  // SAN9PK_WIN10_VERSION_CODE_PATCHER_H_
