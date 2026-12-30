// Copyright 2016 jeonghun

#include "code_patcher.h"
#include <cstring>
#include <utility>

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

bool code_patcher::is_range_readable(uintptr_t addr, size_t len) {
  size_t done = 0;
  while (done < len) {
    MEMORY_BASIC_INFORMATION mbi = {};
    if (VirtualQuery(reinterpret_cast<LPCVOID>(addr + done), &mbi,
                     sizeof(mbi)) == 0) {
      return false;
    }
    if (mbi.State != MEM_COMMIT ||
        (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) != 0) {
      return false;
    }
    const uintptr_t region_end =
        reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
    const size_t avail = region_end - (addr + done);
    done += (len - done < avail) ? (len - done) : avail;
  }
  return true;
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

patch_txn::~patch_txn() {
  if (!committed_) {
    rollback();
  }
}

bool patch_txn::write_bytes(uintptr_t addr, const void *data, uint32_t length) {
  if (addr == 0 || data == nullptr || length == 0) {
    return false;
  }

  backup entry;
  entry.addr = addr;
  entry.bytes.resize(length);
  memcpy(entry.bytes.data(), reinterpret_cast<const void *>(addr), length);

  if (!code_patcher::write_bytes(addr, data, length)) {
    return false;
  }

  backups_.push_back(std::move(entry));
  return true;
}

bool patch_txn::write_u8(uintptr_t addr, uint8_t value) {
  return write_bytes(addr, &value, sizeof(value));
}

bool patch_txn::write_u16(uintptr_t addr, uint16_t value) {
  return write_bytes(addr, &value, sizeof(value));
}

bool patch_txn::write_i32(uintptr_t addr, int32_t value) {
  return write_bytes(addr, &value, sizeof(value));
}

bool patch_txn::add_i32(uintptr_t addr, int32_t delta) {
  if (addr == 0) {
    return false;
  }

  int32_t value = 0;
  memcpy(&value, reinterpret_cast<const void *>(addr), sizeof(value));
  value += delta;
  return write_i32(addr, value);
}

bool patch_txn::write_rel32_branch(uint8_t opcode, uintptr_t site_va,
                                   const void *target) {
  if (site_va == 0 || target == nullptr) {
    return false;
  }

  const uintptr_t target_va = reinterpret_cast<uintptr_t>(target);
  const int32_t rel = static_cast<int32_t>(target_va - (site_va + 5));
  uint8_t buf[5];
  buf[0] = opcode;
  memcpy(buf + 1, &rel, sizeof(rel));
  return write_bytes(site_va, buf, sizeof(buf));
}

bool patch_txn::write_call(uintptr_t site_va, const void *target) {
  return write_rel32_branch(0xE8, site_va, target);
}

bool patch_txn::write_jmp(uintptr_t site_va, const void *target) {
  return write_rel32_branch(0xE9, site_va, target);
}

bool patch_txn::write_jmp_with_nops(uintptr_t site_va, const void *target,
                                    uint32_t total_len) {
  if (site_va == 0 || target == nullptr || total_len < 5) {
    return false;
  }

  std::vector<uint8_t> buf(total_len, 0x90);
  buf[0] = 0xE9;
  const int32_t rel = static_cast<int32_t>(
      reinterpret_cast<uintptr_t>(target) - (site_va + 5));
  memcpy(buf.data() + 1, &rel, sizeof(rel));
  return write_bytes(site_va, buf.data(), total_len);
}

bool patch_txn::write_nops(uintptr_t addr, uint32_t length) {
  std::vector<uint8_t> nops(length, 0x90);
  return write_bytes(addr, nops.data(), length);
}

void patch_txn::commit() {
  committed_ = true;
  backups_.clear();
}

void patch_txn::rollback() {
  for (auto it = backups_.rbegin(); it != backups_.rend(); ++it) {
    code_patcher::write_bytes(
        it->addr, it->bytes.data(), static_cast<uint32_t>(it->bytes.size()));
  }
  backups_.clear();
}
