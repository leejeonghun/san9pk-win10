// Copyright 2016 jeonghun

#include "code_patcher.h"

bool code_patcher::apply(void *addr_ptr, const void *code_ptr, uint32_t length) {
  bool apply = false;

  if (addr_ptr != nullptr && code_ptr != nullptr && length > 0) {
    DWORD protect_flag = 0;
    if (VirtualProtect(addr_ptr, length, PAGE_EXECUTE_READWRITE, &protect_flag) != FALSE) {
      protect_flag_ = protect_flag;
      addr_ptr_ = addr_ptr;
      backup_.resize(length);
      memcpy(backup_.data(), addr_ptr_, length);
      memcpy(addr_ptr, code_ptr, length);
      FlushInstructionCache(GetCurrentProcess(), addr_ptr, length);
      apply = true;
    }
  }

  return apply;
}

bool code_patcher::undo() {
  bool undo = false;

  if (protect_flag_ != 0) {
    memcpy(addr_ptr_, backup_.data(), backup_.size());
    FlushInstructionCache(GetCurrentProcess(), addr_ptr_, backup_.size());
    DWORD protect_flag = 0;
    if (VirtualProtect(addr_ptr_, backup_.size(), protect_flag_, &protect_flag) != FALSE) {
      backup_.clear();
      addr_ptr_ = nullptr;
      protect_flag_ = 0;
      undo = true;
    }
  }

  return undo;
}

bool code_patcher::write_bytes(uintptr_t addr, const void *data, uint32_t length) {
  if (addr == 0 || data == nullptr || length == 0) {
    return false;
  }

  void *ptr = reinterpret_cast<void *>(addr);
  DWORD old_protect = 0;
  if (VirtualProtect(ptr, length, PAGE_EXECUTE_READWRITE, &old_protect) == FALSE) {
    return false;
  }

  memcpy(ptr, data, length);
  FlushInstructionCache(GetCurrentProcess(), ptr, length);

  DWORD unused = 0;
  VirtualProtect(ptr, length, old_protect, &unused);
  return true;
}

bool code_patcher::write_u8(uintptr_t addr, uint8_t value) {
  return write_bytes(addr, &value, sizeof(value));
}

bool code_patcher::write_u16(uintptr_t addr, uint16_t value) {
  return write_bytes(addr, &value, sizeof(value));
}

bool code_patcher::write_i32(uintptr_t addr, int32_t value) {
  return write_bytes(addr, &value, sizeof(value));
}

bool code_patcher::add_i32(uintptr_t addr, int32_t delta) {
  if (addr == 0) {
    return false;
  }

  int32_t value = 0;
  memcpy(&value, reinterpret_cast<const void *>(addr), sizeof(value));
  value += delta;
  return write_i32(addr, value);
}

bool code_patcher::write_call(uintptr_t site_va, const void *target) {
  if (site_va == 0 || target == nullptr) {
    return false;
  }

  const uintptr_t target_va = reinterpret_cast<uintptr_t>(target);
  const int32_t rel = static_cast<int32_t>(target_va - (site_va + 5));
  uint8_t buf[5];
  buf[0] = 0xE8;
  memcpy(buf + 1, &rel, sizeof(rel));
  return write_bytes(site_va, buf, sizeof(buf));
}

bool code_patcher::write_jmp(uintptr_t site_va, const void *target) {
  if (site_va == 0 || target == nullptr) {
    return false;
  }

  const uintptr_t target_va = reinterpret_cast<uintptr_t>(target);
  const int32_t rel = static_cast<int32_t>(target_va - (site_va + 5));
  uint8_t buf[5];
  buf[0] = 0xE9;
  memcpy(buf + 1, &rel, sizeof(rel));
  return write_bytes(site_va, buf, sizeof(buf));
}
