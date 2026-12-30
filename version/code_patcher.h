// Copyright 2016 jeonghun

#ifndef SAN9PK_WIN10_VERSION_CODE_PATCHER_H_
#define SAN9PK_WIN10_VERSION_CODE_PATCHER_H_

#include <cstddef>
#include <cstdint>
#include <vector>

class code_patcher final {
 public:
  code_patcher() = default;
  ~code_patcher() = default;

  bool apply(void *addr_ptr, const void *code_ptr, uint32_t length);
  bool undo();

  static bool is_range_readable(uintptr_t addr, size_t len);
  static bool write_bytes(uintptr_t addr, const void *data, uint32_t length);

 private:
  std::vector<uint8_t> backup_;
  void *addr_ptr_ = nullptr;
  uint32_t protect_flag_ = 0;
};

class patch_txn final {
 public:
  ~patch_txn();

  bool write_bytes(uintptr_t addr, const void *data, uint32_t length);
  bool write_u8(uintptr_t addr, uint8_t value);
  bool write_u16(uintptr_t addr, uint16_t value);
  bool write_i32(uintptr_t addr, int32_t value);
  bool add_i32(uintptr_t addr, int32_t delta);
  bool write_call(uintptr_t site_va, const void *target);
  bool write_jmp(uintptr_t site_va, const void *target);
  bool write_jmp_with_nops(uintptr_t site_va, const void *target,
                           uint32_t total_len);
  bool write_nops(uintptr_t addr, uint32_t length);
  void commit();

 private:
  struct backup {
    uintptr_t addr = 0;
    std::vector<uint8_t> bytes;
  };

  bool write_rel32_branch(uint8_t opcode, uintptr_t site_va,
                          const void *target);
  void rollback();

  std::vector<backup> backups_;
  bool committed_ = false;
};

#endif  // SAN9PK_WIN10_VERSION_CODE_PATCHER_H_
