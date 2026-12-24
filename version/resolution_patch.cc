// Copyright 2026 jeonghun

#include "resolution_patch.h"
#include <climits>
#include <cstdint>
#include <cstring>
#include <utility>
#include <vector>
#include "code_patcher.h"
#include "resolution_config.h"
#include "resolution_tables.h"

namespace resolution {
namespace {

using namespace tables;

volatile LONG g_applied = 0;
volatile LONG g_skipped = 0;
volatile LONG g_installing = 0;

metrics g_metrics = {};
// Plain scalars for direct memory access inside MSVC inline __asm trampolines.
int32_t g_offset_x = 0;
int32_t g_offset_y = 0;

bool is_skipped() {
  return InterlockedCompareExchange(&g_skipped, 0, 0) != 0;
}

bool query_monitor_resolution(int32_t* out_width, int32_t* out_height) {
  DEVMODEW dm = {};
  dm.dmSize = sizeof(dm);
  constexpr DWORD kRequiredFields = DM_PELSWIDTH | DM_PELSHEIGHT;
  if (EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &dm) &&
      (dm.dmFields & kRequiredFields) == kRequiredFields &&
      dm.dmPelsWidth > 0 && dm.dmPelsHeight > 0) {
    if (dm.dmPelsWidth > static_cast<DWORD>(INT_MAX) ||
        dm.dmPelsHeight > static_cast<DWORD>(INT_MAX)) {
      return false;
    }
    *out_width = static_cast<int32_t>(dm.dmPelsWidth);
    *out_height = static_cast<int32_t>(dm.dmPelsHeight);
    return true;
  }

  const int cx = GetSystemMetrics(SM_CXSCREEN);
  const int cy = GetSystemMetrics(SM_CYSCREEN);
  if (cx > 0 && cy > 0) {
    *out_width = static_cast<int32_t>(cx);
    *out_height = static_cast<int32_t>(cy);
    return true;
  }

  return false;
}

struct rect_i32 {
  int32_t left;
  int32_t top;
  int32_t right;
  int32_t bottom;
};

struct point_i32 {
  int32_t x;
  int32_t y;
};

bool is_range_readable(uintptr_t addr, size_t len) {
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

size_t global_patch_size(global_op op) {
  switch (op) {
    case global_op::set_u16_w:
      return 2;
    case global_op::add_xy:
    case global_op::add_dw_dy:
      return 8;
    case global_op::add_rect_xy:
      return 16;
    case global_op::set_w:
    case global_op::set_work_h:
    case global_op::add_dw:
    case global_op::add_dh:
    case global_op::add_dy:
      return 4;
  }
  return 0;
}

uintptr_t expected_call_target(call_kind kind) {
  switch (kind) {
    case call_kind::add_control_xy:
    case call_kind::add_control_x:
    case call_kind::add_control_y:
      return kFnAddControl;
    case call_kind::blit_xy:
      return kFnBlit;
    case call_kind::union_dirty_rect:
      return kFnUnionDirtyRect;
    case call_kind::ui_helper_53dac0_xy:
      return kFnUiHelper53dac0;
    case call_kind::ui_helper_411420_xy:
      return kFnUiHelper411420;
    case call_kind::cpoint_ctor_xy:
      return kFnCPointCtor;
    case call_kind::pos_helper_5c3250_xy:
      return kFnPosHelper5c3250;
    case call_kind::pos_helper_540aa0_xy:
      return kFnPosHelper540aa0;
    case call_kind::pos_helper_53ea70_xy_if_arg4_zero:
      return kFnPosHelper53ea70;
    case call_kind::pos_helper_594d70_eax:
      return kFnPosHelper594d70;
  }
  return 0;
}

class patch_txn final {
 public:
  ~patch_txn() {
    if (!committed_) {
      rollback();
    }
  }

  bool write_bytes(uintptr_t addr, const void* data, uint32_t length) {
    if (addr == 0 || data == nullptr || length == 0) {
      return false;
    }

    backup entry;
    entry.addr = addr;
    entry.bytes.resize(length);
    memcpy(entry.bytes.data(), reinterpret_cast<const void*>(addr), length);

    if (!code_patcher::write_bytes(addr, data, length)) {
      return false;
    }

    backups_.push_back(std::move(entry));
    return true;
  }

  bool write_u8(uintptr_t addr, uint8_t value) {
    return write_bytes(addr, &value, sizeof(value));
  }

  bool write_u16(uintptr_t addr, uint16_t value) {
    return write_bytes(addr, &value, sizeof(value));
  }

  bool write_i32(uintptr_t addr, int32_t value) {
    return write_bytes(addr, &value, sizeof(value));
  }

  bool add_i32(uintptr_t addr, int32_t delta) {
    if (addr == 0) {
      return false;
    }
    int32_t value = 0;
    memcpy(&value, reinterpret_cast<const void*>(addr), sizeof(value));
    value += delta;
    return write_i32(addr, value);
  }

  bool write_call(uintptr_t site_va, const void* target) {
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

  void commit() {
    committed_ = true;
    backups_.clear();
  }

 private:
  struct backup {
    uintptr_t addr = 0;
    std::vector<uint8_t> bytes;
  };

  void rollback() {
    for (auto it = backups_.rbegin(); it != backups_.rend(); ++it) {
      code_patcher::write_bytes(
          it->addr, it->bytes.data(), static_cast<uint32_t>(it->bytes.size()));
    }
    backups_.clear();
  }

  std::vector<backup> backups_;
  bool committed_ = false;
};

// Keep in sync with pre_init_text.bin/pre_init_data.bin checks.
bool verify_signature() {
  // Ensure the core SafeDisc-decrypted ranges are readable before inspecting bytes.
  if (!is_range_readable(kViewRectHookSite, 13) ||
      !is_range_readable(kSehPrologueHookSite, 5) ||
      !is_range_readable(kTemplateCopyLenSite, 1) ||
      !is_range_readable(kDerived198BaseImmVa, 4) ||
      !is_range_readable(kDerived214BaseImmVa, 4) ||
      !is_range_readable(kDerived198GlobalVa, 4) ||
      !is_range_readable(kDerived214GlobalVa, 4) ||
      !is_range_readable(kArg3OneToZeroSite, 1) ||
      !is_range_readable(kHitTestCenterSite, 40) ||
      !is_range_readable(kLoad929PlusDwSite, 5) ||
      !is_range_readable(kAdd95AndOffsetSite, 7) ||
      !is_range_readable(kRect401c70HookSite, 23) ||
      !is_range_readable(kRect4d56d0HookSite, 11) ||
      !is_range_readable(kRect4d58d0FuncVa, 0x28) ||
      !is_range_readable(kRect576c30HookSite, 32) ||
      !is_range_readable(kPointRect58e630Site, 31) ||
      !is_range_readable(kPoint592f20HookSite, 21)) {
    return false;
  }
  for (const uintptr_t fn : kCrtDerivedInitFuncs) {
    if (!is_range_readable(fn, 6)) {
      return false;
    }
  }
  // Check core function prologues and sites to ensure this is KR San9PK 1.0.1.0
  // and that SafeDisc has finished decrypting .text and .data.
  static constexpr uint8_t kViewRectOrig[13] = {
    0x8D, 0xBB, 0xC8, 0x00, 0x00, 0x00,
    0xB9, 0x0A, 0x00, 0x00, 0x00,
    0xF3, 0xA5
  };
  static constexpr uint8_t kSehOrig[5] = { 0x68, 0x2B, 0x57, 0x5F, 0x00 };
  static constexpr uint8_t kTmplLenOrig[1] = { 0x0A };

  if (memcmp(reinterpret_cast<const void*>(kViewRectHookSite),
             kViewRectOrig, sizeof(kViewRectOrig)) != 0) {
    return false;
  }
  if (memcmp(reinterpret_cast<const void*>(kSehPrologueHookSite),
             kSehOrig, sizeof(kSehOrig)) != 0) {
    return false;
  }
  if (memcmp(reinterpret_cast<const void*>(kTemplateCopyLenSite),
             kTmplLenOrig, sizeof(kTmplLenOrig)) != 0) {
    return false;
  }
  if (*reinterpret_cast<const int32_t*>(kDerived198BaseImmVa) != 0x40A ||
      *reinterpret_cast<const int32_t*>(kDerived214BaseImmVa) != 0x30A) {
    return false;
  }

  // Verify special patch sites (arg3 1->0, hit-test, 929 load, add_95, rects, points).
  if (*reinterpret_cast<const uint8_t*>(kArg3OneToZeroSite) != 0x01) {
    return false;
  }
  static constexpr uint8_t kHitTestOrig[8] = {
    0x85, 0xDB, 0x0F, 0x8C, 0xFE, 0x00, 0x00, 0x00
  };
  if (memcmp(reinterpret_cast<const void*>(kHitTestCenterSite),
             kHitTestOrig, sizeof(kHitTestOrig)) != 0) {
    return false;
  }
  static constexpr uint8_t kLoad929Orig[5] = { 0xB8, 0xA1, 0x03, 0x00, 0x00 };
  if (memcmp(reinterpret_cast<const void*>(kLoad929PlusDwSite),
             kLoad929Orig, sizeof(kLoad929Orig)) != 0) {
    return false;
  }
  static constexpr uint8_t kAdd95Orig[7] = {
    0x81, 0xC2, 0x95, 0x00, 0x00, 0x00, 0x52
  };
  if (memcmp(reinterpret_cast<const void*>(kAdd95AndOffsetSite),
             kAdd95Orig, sizeof(kAdd95Orig)) != 0) {
    return false;
  }
  static constexpr uint8_t kRect401Orig[6] = {
    0x89, 0x85, 0xC8, 0x01, 0x00, 0x00
  };
  if (memcmp(reinterpret_cast<const void*>(kRect401c70HookSite),
             kRect401Orig, sizeof(kRect401Orig)) != 0) {
    return false;
  }
  if (*reinterpret_cast<const uint8_t*>(kRect4d56d0HookSite) != 0xC3) {
    return false;
  }
  if (*reinterpret_cast<const int32_t*>(kRect4d58d0FuncVa + 0x06) != 0x0E6 ||
      *reinterpret_cast<const int32_t*>(kRect4d58d0FuncVa + 0x10) != 0x219 ||
      *reinterpret_cast<const int32_t*>(kRect4d58d0FuncVa + 0x1A) != 0x16A ||
      *reinterpret_cast<const int32_t*>(kRect4d58d0FuncVa + 0x24) != 0x296) {
    return false;
  }
  static constexpr uint8_t kRect576Orig[7] = {
    0x8B, 0x8C, 0x24, 0xB8, 0x00, 0x00, 0x00
  };
  if (memcmp(reinterpret_cast<const void*>(kRect576c30HookSite),
             kRect576Orig, sizeof(kRect576Orig)) != 0) {
    return false;
  }
  static constexpr uint8_t kPt58eOrig[5] = { 0x8D, 0x4C, 0x24, 0x14, 0xE8 };
  if (memcmp(reinterpret_cast<const void*>(kPointRect58e630Site),
             kPt58eOrig, sizeof(kPt58eOrig)) != 0) {
    return false;
  }
  static constexpr uint8_t kPt592Orig[6] = {
    0x8B, 0x7C, 0x24, 0x10, 0x85, 0xFF
  };
  if (memcmp(reinterpret_cast<const void*>(kPoint592f20HookSite),
             kPt592Orig, sizeof(kPt592Orig)) != 0) {
    return false;
  }

  // Verify every global patch target matches expected decrypted value.
  for (const auto& g : kGlobalPatches) {
    const size_t size = global_patch_size(g.op);
    if (size == 0 || !is_range_readable(g.va, size)) {
      return false;
    }
    if (g.op == global_op::set_u16_w) {
      const uint16_t cur = *reinterpret_cast<const uint16_t*>(g.va);
      if (cur != static_cast<uint16_t>(g.expected0)) {
        return false;
      }
    } else if (g.op == global_op::add_rect_xy) {
      const auto* cur = reinterpret_cast<const int32_t*>(g.va);
      if (cur[0] != g.expected0 || cur[1] != g.expected1 ||
          cur[2] != g.expected2 || cur[3] != g.expected3) {
        return false;
      }
    } else if (g.op == global_op::add_xy || g.op == global_op::add_dw_dy) {
      const auto* cur = reinterpret_cast<const int32_t*>(g.va);
      if (cur[0] != g.expected0 || cur[1] != g.expected1) {
        return false;
      }
    } else {
      const int32_t cur = *reinterpret_cast<const int32_t*>(g.va);
      if (cur != g.expected0) {
        return false;
      }
    }
  }

  // Verify every constant patch site matches expected original immediate.
  for (const auto& c : kConstPatches) {
    if (!is_range_readable(c.va, c.size)) {
      return false;
    }
    if (c.size == 2) {
      const uint16_t cur = *reinterpret_cast<const uint16_t*>(c.va);
      if (cur != static_cast<uint16_t>(c.orig_val)) {
        return false;
      }
    } else {
      const int32_t cur = *reinterpret_cast<const int32_t*>(c.va);
      if (cur != c.orig_val) {
        return false;
      }
    }
  }

  // Verify every E8 call site still starts with 0xE8 and targets the expected function.
  for (const auto& c : kCallRedirects) {
    if (!is_range_readable(c.site_va, 5)) {
      return false;
    }
    const uint8_t* p = reinterpret_cast<const uint8_t*>(c.site_va);
    if (p[0] != 0xE8) {
      return false;
    }
    int32_t rel = 0;
    memcpy(&rel, p + 1, sizeof(rel));
    const uintptr_t dst = c.site_va + 5 + static_cast<uintptr_t>(rel);
    if (dst != expected_call_target(c.kind)) {
      return false;
    }
  }

  // Verify vtable+0x10 hook sites.
  for (const auto& v : kVtableHooks) {
    const size_t max_len = (v.kind == vtable_kind::vtable_ecx_eax10_no_load) ? 24 : 16;
    if (v.length < 5 || v.length > max_len ||
        !is_range_readable(v.site_va, v.length)) {
      return false;
    }
    const uint8_t* p = reinterpret_cast<const uint8_t*>(v.site_va);
    switch (v.kind) {
      case vtable_kind::vtable_ecx_esi_edx10:
        if (p[0] != 0x8B || p[1] != 0xCE || p[2] != 0xFF || p[3] != 0x52 || p[4] != 0x10) return false;
        break;
      case vtable_kind::vtable_edi0_eax10:
        if (p[0] != 0x52 || p[1] != 0x57 || p[2] != 0xFF || p[3] != 0x50 || p[4] != 0x10) return false;
        break;
      case vtable_kind::vtable_ecx_eax10_no_load:
        if (p[0] != 0x8B || p[1] != 0x01 || p[2] != 0x52 || p[v.length - 3] != 0xFF || p[v.length - 2] != 0x50 || p[v.length - 1] != 0x10) return false;
        break;
      case vtable_kind::vtable_ecx_eax10:
        if (p[0] != 0x8B || p[1] != 0x01 || p[2] != 0xFF || p[3] != 0x60 || p[4] != 0x10) return false;
        break;
      case vtable_kind::vtable_ecx_edi_edx10:
        if (p[0] != 0x8B || p[1] != 0xCF || p[2] != 0xFF || p[3] != 0x52 || p[4] != 0x10) return false;
        break;
      case vtable_kind::vtable_push_esi_eax_edx10:
        if (p[0] != 0x56 || p[1] != 0x50 || p[2] != 0xFF || p[3] != 0x52 || p[4] != 0x10) return false;
        break;
      case vtable_kind::vtable_push_edx_esp14_ebx10:
        if (p[0] != 0x52 || p[1] != 0x8B || p[2] != 0x54 || p[3] != 0x24 || p[4] != 0x14 ||
            p[5] != 0x52 || p[6] != 0xFF || p[7] != 0x53 || p[8] != 0x10) return false;
        break;
      case vtable_kind::vtable_push_ebx_eax_edx10:
        if (p[0] != 0x53 || p[1] != 0x50 || p[2] != 0xFF || p[3] != 0x52 || p[4] != 0x10) return false;
        break;
      case vtable_kind::vtable_push_eax_edx_ebp10:
        if (p[0] != 0x50 || p[1] != 0x52 || p[2] != 0xFF || p[3] != 0x55 || p[4] != 0x10) return false;
        break;
      case vtable_kind::vtable_mov_ecx_eax_edx10:
        if (p[0] != 0x8B || p[1] != 0xC8 || p[2] != 0xFF || p[3] != 0x52 || p[4] != 0x10) return false;
        break;
      case vtable_kind::vtable_esi_eax10:
        if (p[0] != 0x8B || p[1] != 0xCE || p[2] != 0xFF || p[3] != 0x50 || p[4] != 0x10) return false;
        break;
    }
  }

  return true;
}

int32_t eval_const(const const_patch& c) {
  switch (c.formula) {
    case const_formula::w:
      return g_metrics.width;
    case const_formula::h:
      return g_metrics.height;
    case const_formula::work_h:
      return g_metrics.work_height;
    case const_formula::right_panel_x_add_dw:
      return g_metrics.right_panel_x;
    case const_formula::neg_right_panel_x_sub_dw:
      return -g_metrics.right_panel_x;
    case const_formula::add_dw:
      return c.orig_val + g_metrics.delta_w;
    case const_formula::add_dw_plus_6:
      return c.orig_val + g_metrics.delta_w + 6;
    case const_formula::add_dh:
      return c.orig_val + g_metrics.delta_h;
    case const_formula::add_dx:
      return c.orig_val + g_metrics.offset_x;
    case const_formula::add_dy:
      return c.orig_val + g_metrics.offset_y;
    case const_formula::half_w:
      return g_metrics.half_w;
    case const_formula::neg_half_w:
      return -g_metrics.half_w;
    case const_formula::half_h:
      return g_metrics.half_h;
    case const_formula::neg_half_h:
      return -g_metrics.half_h;
  }
  return c.orig_val;
}

// ============================================================================
// Helper functions called from naked trampolines
// ============================================================================

void __stdcall apply_view_rect_logic(rect_i32* r, uintptr_t caller_ret) {
  const bool force_offset =
      (caller_ret == kViewRectRet0 || caller_ret == kViewRectRet1 ||
       caller_ret == kViewRectRet2 || caller_ret == kViewRectRet3);
  if (!force_offset && r->left == 0 && r->top == 0) {
    r->right = g_metrics.width;
    r->bottom = g_metrics.height;
  } else {
    r->left += g_offset_x;
    r->top += g_offset_y;
    r->right += g_offset_x;
    r->bottom += g_offset_y;
  }
}

void __stdcall add_rect_offset(rect_i32* r) {
  r->left += g_offset_x;
  r->top += g_offset_y;
  r->right += g_offset_x;
  r->bottom += g_offset_y;
}

void __stdcall add_point_offset(point_i32* p) {
  p->x += g_offset_x;
  p->y += g_offset_y;
}

// MSVC inline __asm treats `constexpr` variables as memory operands rather than
// immediate constants (C2415 on `add [mem], const`). Unscoped enum enumerators
// have no storage and always assemble as immediates.
enum {
  ASM_FN_ADD_CONTROL     = static_cast<int32_t>(kFnAddControl),
  ASM_FN_BLIT            = static_cast<int32_t>(kFnBlit),
  ASM_FN_UNION_DIRTY     = static_cast<int32_t>(kFnUnionDirtyRect),
  ASM_FN_UI_53DAC0       = static_cast<int32_t>(kFnUiHelper53dac0),
  ASM_FN_UI_411420       = static_cast<int32_t>(kFnUiHelper411420),
  ASM_FN_CPOINT_CTOR     = static_cast<int32_t>(kFnCPointCtor),
  ASM_FN_POS_5C3250      = static_cast<int32_t>(kFnPosHelper5c3250),
  ASM_FN_POS_540AA0      = static_cast<int32_t>(kFnPosHelper540aa0),
  ASM_FN_POS_53EA70      = static_cast<int32_t>(kFnPosHelper53ea70),
  ASM_FN_POS_594D70      = static_cast<int32_t>(kFnPosHelper594d70),
  ASM_SEH_HANDLER        = static_cast<int32_t>(kSehHandlerAddr),
};

// ============================================================================
// Call-redirect trampolines (all preserve original calling convention/ECX)
// ============================================================================

__declspec(naked) void tr_add_control_xy() {
  __asm {
    mov eax, g_offset_x
    add dword ptr [esp + 8], eax
    mov eax, g_offset_y
    add dword ptr [esp + 0Ch], eax
    mov eax, ASM_FN_ADD_CONTROL
    jmp eax
  }
}

__declspec(naked) void tr_add_control_x() {
  __asm {
    mov eax, g_offset_x
    add dword ptr [esp + 8], eax
    mov eax, ASM_FN_ADD_CONTROL
    jmp eax
  }
}

__declspec(naked) void tr_add_control_y() {
  __asm {
    mov eax, g_offset_y
    add dword ptr [esp + 0Ch], eax
    mov eax, ASM_FN_ADD_CONTROL
    jmp eax
  }
}

__declspec(naked) void tr_blit_xy() {
  __asm {
    mov eax, g_offset_x
    add dword ptr [esp + 8], eax
    mov eax, g_offset_y
    add dword ptr [esp + 0Ch], eax
    mov eax, ASM_FN_BLIT
    jmp eax
  }
}

__declspec(naked) void tr_union_dirty_rect() {
  __asm {
    mov edx, dword ptr [esp + 4]
    mov eax, g_offset_x
    add dword ptr [edx], eax
    add dword ptr [edx + 8], eax
    mov eax, g_offset_y
    add dword ptr [edx + 4], eax
    add dword ptr [edx + 0Ch], eax
    mov eax, ASM_FN_UNION_DIRTY
    jmp eax
  }
}

__declspec(naked) void tr_ui_helper_53dac0_xy() {
  __asm {
    mov eax, g_offset_x
    add dword ptr [esp + 10h], eax
    mov eax, g_offset_y
    add dword ptr [esp + 14h], eax
    mov eax, ASM_FN_UI_53DAC0
    jmp eax
  }
}

__declspec(naked) void tr_ui_helper_411420_xy() {
  __asm {
    mov eax, g_offset_x
    add dword ptr [esp + 8], eax
    mov eax, g_offset_y
    add dword ptr [esp + 0Ch], eax
    mov eax, ASM_FN_UI_411420
    jmp eax
  }
}

__declspec(naked) void tr_cpoint_ctor_xy() {
  __asm {
    mov eax, g_offset_x
    add dword ptr [esp + 4], eax
    mov eax, g_offset_y
    add dword ptr [esp + 8], eax
    mov eax, ASM_FN_CPOINT_CTOR
    jmp eax
  }
}

__declspec(naked) void tr_pos_helper_5c3250_xy() {
  __asm {
    mov eax, g_offset_x
    add dword ptr [esp + 4], eax
    mov eax, g_offset_y
    add dword ptr [esp + 8], eax
    mov eax, ASM_FN_POS_5C3250
    jmp eax
  }
}

__declspec(naked) void tr_pos_helper_540aa0_xy() {
  __asm {
    mov eax, g_offset_x
    add dword ptr [esp + 8], eax
    mov eax, g_offset_y
    add dword ptr [esp + 0Ch], eax
    mov eax, ASM_FN_POS_540AA0
    jmp eax
  }
}

__declspec(naked) void tr_pos_helper_53ea70_xy_if_arg4_zero() {
  __asm {
    cmp dword ptr [esp + 10h], 0
    jne skip_offset
    mov eax, g_offset_x
    add dword ptr [esp + 4], eax
    mov eax, g_offset_y
    add dword ptr [esp + 8], eax
  skip_offset:
    mov eax, ASM_FN_POS_53EA70
    jmp eax
  }
}

__declspec(naked) void tr_pos_helper_594d70_eax() {
  __asm {
    push edx
    mov edx, g_offset_x
    add dword ptr [eax], edx
    mov edx, g_offset_y
    add dword ptr [eax + 4], edx
    pop edx
    push ASM_FN_POS_594D70
    ret
  }
}

// ============================================================================
// vtable+0x10 (SetPos(x, y)) trampolines
// ============================================================================

__declspec(naked) void vt_ecx_esi_edx10() {
  __asm {
    mov ecx, g_offset_x
    add dword ptr [esp + 4], ecx
    mov ecx, g_offset_y
    add dword ptr [esp + 8], ecx
    mov ecx, esi
    jmp dword ptr [edx + 10h]
  }
}

__declspec(naked) void vt_edi0_eax10() {
  // Original site: push edx; push edi; call [eax+0x10]
  // CN FHD pushes offset_x (+dx only) for the X coordinate (edi was 0).
  __asm {
    xchg dword ptr [esp], edx
    push g_offset_x
    push edx
    jmp dword ptr [eax + 10h]
  }
}

__declspec(naked) void vt_ecx_eax10_no_load() {
  // Original sites (0x47f401..0x47f4ae):
  //   mov eax, [ecx]; push edx; push x; call [eax+0x10]
  // After moving pushes ahead of our E8 call, eax has NOT been loaded yet!
  __asm {
    mov eax, g_offset_x
    add dword ptr [esp + 4], eax
    mov eax, g_offset_y
    add dword ptr [esp + 8], eax
    mov eax, dword ptr [ecx]
    jmp dword ptr [eax + 10h]
  }
}

__declspec(naked) void vt_ecx_eax10() {
  // Original site (0x53a0f7): mov eax, [ecx]; jmp [eax+0x10]
  __asm {
    mov eax, g_offset_x
    add dword ptr [esp + 4], eax
    mov eax, g_offset_y
    add dword ptr [esp + 8], eax
    mov eax, dword ptr [ecx]
    jmp dword ptr [eax + 10h]
  }
}

__declspec(naked) void vt_ecx_edi_edx10() {
  __asm {
    mov ecx, g_offset_x
    add dword ptr [esp + 4], ecx
    mov ecx, g_offset_y
    add dword ptr [esp + 8], ecx
    mov ecx, edi
    jmp dword ptr [edx + 10h]
  }
}

__declspec(naked) void vt_push_esi_eax_edx10() {
  // Original site: push esi (y); push eax (x); call [edx+0x10]
  __asm {
    xchg dword ptr [esp], esi
    push eax
    mov eax, g_offset_x
    add dword ptr [esp], eax
    mov eax, g_offset_y
    add dword ptr [esp + 4], eax
    push esi
    jmp dword ptr [edx + 10h]
  }
}

__declspec(naked) void vt_push_edx_esp14_ebx10() {
  // Original site: push edx (y); mov edx, [esp+0x14] (x); push edx; call [ebx+0x10]
  // Before our call: [esp+0x10] is the original x value.
  // After call pushes retaddr: [esp+0x14] is that same x value.
  __asm {
    mov eax, dword ptr [esp + 14h]
    xchg dword ptr [esp], edx
    push eax
    mov eax, g_offset_x
    add dword ptr [esp], eax
    mov eax, g_offset_y
    add dword ptr [esp + 4], eax
    push edx
    jmp dword ptr [ebx + 10h]
  }
}

__declspec(naked) void vt_push_ebx_eax_edx10() {
  // Original site: push ebx (y); push eax (x); call [edx+0x10]
  __asm {
    xchg dword ptr [esp], ebx
    push eax
    mov eax, g_offset_x
    add dword ptr [esp], eax
    mov eax, g_offset_y
    add dword ptr [esp + 4], eax
    push ebx
    jmp dword ptr [edx + 10h]
  }
}

__declspec(naked) void vt_push_eax_edx_ebp10() {
  // Original site: push eax (y); push edx (x); call [ebp+0x10]
  __asm {
    xchg dword ptr [esp], eax
    push edx
    mov edx, g_offset_x
    add dword ptr [esp], edx
    mov edx, g_offset_y
    add dword ptr [esp + 4], edx
    push eax
    jmp dword ptr [ebp + 10h]
  }
}

__declspec(naked) void vt_mov_ecx_eax_edx10() {
  __asm {
    mov ecx, eax
    mov eax, g_offset_x
    add dword ptr [esp + 4], eax
    mov eax, g_offset_y
    add dword ptr [esp + 8], eax
    jmp dword ptr [edx + 10h]
  }
}

__declspec(naked) void vt_esi_eax10() {
  __asm {
    mov ecx, g_offset_x
    add dword ptr [esp + 4], ecx
    mov ecx, g_offset_y
    add dword ptr [esp + 8], ecx
    mov ecx, esi
    jmp dword ptr [eax + 10h]
  }
}

// ============================================================================
// Special case trampolines
// ============================================================================

__declspec(naked) void sp_view_rect_hook() {
  // Patched at 0x00420234 (6 bytes replaced: lea edi, [ebx + 0xc8]).
  // At entry: edi == [ebx + 0xf0], [esp + 0x34] == caller return of FUN_00420f50.
  __asm {
    push eax
    push ecx
    push edx
    mov eax, dword ptr [esp + 40h]  // 0x34 + 3 pushed regs (0x0c)
    push eax
    push edi
    call apply_view_rect_logic
    pop edx
    pop ecx
    pop eax
    lea edi, [ebx + 0C8h]
    ret
  }
}

__declspec(naked) void sp_seh_prologue_hook() {
  // Patched at 0x005443e2 (5 bytes replaced: push 0x005f572b).
  // After push -1 (4B) + call (4B): original arg4 is [esp+0x18], arg5 is [esp+0x1c].
  // Next original instruction is `mov eax, fs:[0]`, so eax is free.
  __asm {
    mov eax, g_offset_x
    add dword ptr [esp + 18h], eax
    mov eax, g_offset_y
    add dword ptr [esp + 1Ch], eax
    pop eax
    push ASM_SEH_HANDLER
    jmp eax
  }
}

__declspec(naked) void sp_add_95_and_offset() {
  // Patched at 0x005924d4 (7 bytes replaced: add edx, 0x95; push edx).
  // Verified against CN FHD 0x590e64/0x590ac1:
  //   FHD 0x590e64 pushes edx (x) and calls 0x590ac1;
  //   0x590ac1 computes eax=[esp+4] (pointing to x, with y at [eax+4]),
  //   adds 0x95 to x, then adds (offset_x, offset_y) to (x, y).
  __asm {
    add edx, 95h
    pop eax
    push edx
    mov edx, g_offset_x
    add dword ptr [esp], edx
    mov edx, g_offset_y
    add dword ptr [esp + 4], edx
    jmp eax
  }
}

__declspec(naked) void sp_rect_401c70() {
  // Patched at 0x00401d49 (23 bytes replaced, ends with pop ebp; ret 0Ch).
  __asm {
    lea edx, [ebp + 1BCh]
    mov dword ptr [edx + 0Ch], eax
    xor eax, eax
    mov dword ptr [edx - 5Ch], eax
    push edx
    call add_rect_offset
    pop ebp
    ret 0Ch
  }
}

__declspec(naked) void sp_rect_4d56d0() {
  // Patched at 0x004d6a52 (5 bytes replaced: ret + nops).
  __asm {
    lea edx, [ecx + 0F0h]
    push edx
    call add_rect_offset
    ret
  }
}

#pragma warning(push)
#pragma warning(disable : 4733)  // Restores original game SEH chain pointer.
__declspec(naked) void sp_rect_576c30() {
  // Patched at 0x005784af (32 bytes: epilogue).
  // Original:
  //   0x005784af: mov ecx, [esp + 0xb8]
  //   0x005784b6: pop edi; pop esi; pop ebp; pop ebx
  //   0x005784ba: mov fs:[0], ecx
  //   0x005784c1: add esp, 0xb4
  //   0x005784c7: ret
  // Note: add_rect_offset is __stdcall (cleans its 1 pushed arg).
  __asm {
    lea edx, [esi + 33F4h]
    push edx
    call add_rect_offset
    mov ecx, dword ptr [esp + 0B8h]
    pop edi
    pop esi
    pop ebp
    pop ebx
    mov dword ptr fs:[0], ecx
    add esp, 0B4h
    ret
  }
}
#pragma warning(pop)

__declspec(naked) void sp_point_rect_58e630() {
  // Patched at 0x0058fc93 (31 bytes: lea ecx, [esp+0x14]; call CPoint; copy; lea ecx, esi; store).
  // At entry: [esp]=retaddr (to 0x0058fc98), [esp+4]=x, [esp+8]=y.
  // CPoint(this=esi+0x2484, x, y) is __thiscall (ret 8), so we pop retaddr to a
  // temp call site via normal stack handling, offset [esi+0x247c], set ecx=esi, ret.
  __asm {
    push dword ptr [esp + 8]    // y
    push dword ptr [esp + 8]    // x (shifted by 4 from previous push)
    lea ecx, [esi + 2484h]
    mov eax, ASM_FN_CPOINT_CTOR
    call eax                    // ret 8 cleans our 2 pushes
    lea edx, [esi + 247Ch]
    push edx
    call add_rect_offset
    mov ecx, esi
    ret 8                       // clean the original 2 pushes (x, y)
  }
}

__declspec(naked) void sp_point_592f20() {
  // Patched at 0x005945a4 (21 bytes: mov edi,[esp+10]; test edi,edi; jl fail; cmp edi,3; jge fail).
  // Return target on valid: 0x005945b9, on out-of-range: 0x00594662.
  __asm {
    mov edi, dword ptr [esp + 10h]
    cmp edi, 3
    jae out_of_range
    lea eax, [esp + 20h]
    push eax
    call add_point_offset
    mov eax, 005945B9h
    jmp eax
  out_of_range:
    mov eax, 00594662h
    jmp eax
  }
}

const void* resolve_call_trampoline(call_kind kind) {
  switch (kind) {
    case call_kind::add_control_xy: return &tr_add_control_xy;
    case call_kind::add_control_x: return &tr_add_control_x;
    case call_kind::add_control_y: return &tr_add_control_y;
    case call_kind::blit_xy: return &tr_blit_xy;
    case call_kind::union_dirty_rect: return &tr_union_dirty_rect;
    case call_kind::ui_helper_53dac0_xy: return &tr_ui_helper_53dac0_xy;
    case call_kind::ui_helper_411420_xy: return &tr_ui_helper_411420_xy;
    case call_kind::cpoint_ctor_xy: return &tr_cpoint_ctor_xy;
    case call_kind::pos_helper_5c3250_xy: return &tr_pos_helper_5c3250_xy;
    case call_kind::pos_helper_540aa0_xy: return &tr_pos_helper_540aa0_xy;
    case call_kind::pos_helper_53ea70_xy_if_arg4_zero: return &tr_pos_helper_53ea70_xy_if_arg4_zero;
    case call_kind::pos_helper_594d70_eax: return &tr_pos_helper_594d70_eax;
  }
  return nullptr;
}

const void* resolve_vtable_trampoline(vtable_kind kind) {
  switch (kind) {
    case vtable_kind::vtable_ecx_esi_edx10: return &vt_ecx_esi_edx10;
    case vtable_kind::vtable_edi0_eax10: return &vt_edi0_eax10;
    case vtable_kind::vtable_ecx_eax10_no_load: return &vt_ecx_eax10_no_load;
    case vtable_kind::vtable_ecx_eax10: return &vt_ecx_eax10;
    case vtable_kind::vtable_ecx_edi_edx10: return &vt_ecx_edi_edx10;
    case vtable_kind::vtable_push_esi_eax_edx10: return &vt_push_esi_eax_edx10;
    case vtable_kind::vtable_push_edx_esp14_ebx10: return &vt_push_edx_esp14_ebx10;
    case vtable_kind::vtable_push_ebx_eax_edx10: return &vt_push_ebx_eax_edx10;
    case vtable_kind::vtable_push_eax_edx_ebp10: return &vt_push_eax_edx_ebp10;
    case vtable_kind::vtable_mov_ecx_eax_edx10: return &vt_mov_ecx_eax_edx10;
    case vtable_kind::vtable_esi_eax10: return &vt_esi_eax10;
  }
  return nullptr;
}

bool patch_globals(patch_txn& txn, bool* rerun_crt_derived) {
  *rerun_crt_derived = false;
  for (const auto& g : kGlobalPatches) {
    bool ok = false;
    switch (g.op) {
      case global_op::set_w:
        ok = txn.write_i32(g.va, g_metrics.width);
        break;
      case global_op::set_work_h:
        ok = txn.write_i32(g.va, g_metrics.work_height);
        break;
      case global_op::set_u16_w:
        ok = txn.write_u16(g.va, static_cast<uint16_t>(g_metrics.width));
        break;
      case global_op::add_dw:
        ok = txn.add_i32(g.va, g_metrics.delta_w);
        break;
      case global_op::add_dh:
        ok = txn.add_i32(g.va, g_metrics.delta_h);
        break;
      case global_op::add_dy:
        ok = txn.add_i32(g.va, g_metrics.offset_y);
        break;
      case global_op::add_xy:
        ok = txn.add_i32(g.va, g_metrics.offset_x) &&
             txn.add_i32(g.va + 4, g_metrics.offset_y);
        break;
      case global_op::add_dw_dy:
        ok = txn.add_i32(g.va, g_metrics.delta_w) &&
             txn.add_i32(g.va + 4, g_metrics.offset_y);
        break;
      case global_op::add_rect_xy:
        ok = txn.add_i32(g.va, g_metrics.offset_x) &&
             txn.add_i32(g.va + 4, g_metrics.offset_y) &&
             txn.add_i32(g.va + 8, g_metrics.offset_x) &&
             txn.add_i32(g.va + 12, g_metrics.offset_y);
        break;
    }
    if (!ok) {
      return false;
    }
  }

  // Handle .CRT$XCU derived globals 0x00f6b500 (198) and 0x00f6b504 (214):
  // - If .CRT$XCU hasn't run yet (pre_init): patch the base immediates so
  //   0x005fd1b0 computes (0x40a + dw) - (836 + dw) = 198 and
  //   0x005fd1d0 computes (0x30a + dh) - (564 + dh) = 214.
  // - If .CRT$XCU already ran (fallback at_window): ensure derived globals
  //   retain their original offsets 198 / 214, and mark the remaining
  //   pure .CRT$XCU derived initializer chain to be re-invoked after commit.
  const int32_t g198 = *reinterpret_cast<const int32_t*>(kDerived198GlobalVa);
  const int32_t g214 = *reinterpret_cast<const int32_t*>(kDerived214GlobalVa);
  if (g198 == 0 && g214 == 0) {
    if (!txn.add_i32(kDerived198BaseImmVa, g_metrics.delta_w) ||
        !txn.add_i32(kDerived214BaseImmVa, g_metrics.delta_h)) {
      return false;
    }
  } else {
    if (!txn.write_i32(kDerived198GlobalVa, 198) ||
        !txn.write_i32(kDerived214GlobalVa, 214)) {
      return false;
    }
    *rerun_crt_derived = true;
  }

  return true;
}

bool patch_constants(patch_txn& txn) {
  for (const auto& c : kConstPatches) {
    const int32_t val = eval_const(c);
    const bool ok = (c.size == 2)
        ? txn.write_u16(c.va, static_cast<uint16_t>(val))
        : txn.write_i32(c.va, val);
    if (!ok) {
      return false;
    }
  }
  return true;
}

bool patch_calls(patch_txn& txn) {
  for (const auto& c : kCallRedirects) {
    const void* target = resolve_call_trampoline(c.kind);
    if (target == nullptr || !txn.write_call(c.site_va, target)) {
      return false;
    }
  }
  return true;
}

bool patch_vtables(patch_txn& txn) {
  for (const auto& v : kVtableHooks) {
    const void* target = resolve_vtable_trampoline(v.kind);
    if (target == nullptr) {
      return false;
    }

    if (v.kind == vtable_kind::vtable_ecx_eax10_no_load) {
      // Original: 8B 01 52 [8B 96 xx xx xx xx [81 C2 00 04 00 00]] 52 FF 50 10
      // Copy the push sequence (bytes [2 .. length-3)) forward to [0 .. length-5),
      // then emit E8 rel32 covering the remaining 5 bytes.
      uint8_t buf[24];
      const uint8_t* src = reinterpret_cast<const uint8_t*>(v.site_va);
      const uint32_t push_len = static_cast<uint32_t>(v.length - 5);
      memcpy(buf, src + 2, push_len);
      const uintptr_t call_va = v.site_va + push_len;
      const int32_t rel = static_cast<int32_t>(
          reinterpret_cast<uintptr_t>(target) - (call_va + 5));
      buf[push_len] = 0xE8;
      memcpy(buf + push_len + 1, &rel, sizeof(rel));
      if (!txn.write_bytes(v.site_va, buf, v.length)) {
        return false;
      }
      continue;
    }

    uint8_t buf[16];
    memset(buf, 0x90, sizeof(buf));
    const uintptr_t target_va = reinterpret_cast<uintptr_t>(target);
    const int32_t rel = static_cast<int32_t>(target_va - (v.site_va + 5));
    buf[0] = (v.kind == vtable_kind::vtable_ecx_eax10) ? 0xE9 : 0xE8;
    memcpy(buf + 1, &rel, sizeof(rel));
    if (!txn.write_bytes(v.site_va, buf, v.length)) {
      return false;
    }
  }
  return true;
}

bool patch_special_cases(patch_txn& txn) {
  // 1. FUN_00420200 view rect hook (0x00420234, 6 bytes: lea edi, [ebx+0xc8]).
  {
    uint8_t buf[6] = { 0xE8, 0, 0, 0, 0, 0x90 };
    const int32_t rel = static_cast<int32_t>(
        reinterpret_cast<uintptr_t>(&sp_view_rect_hook) - (kViewRectHookSite + 5));
    memcpy(buf + 1, &rel, sizeof(rel));
    if (!txn.write_bytes(kViewRectHookSite, buf, sizeof(buf))) {
      return false;
    }
  }

  // 2. FUN_005906e0 arg3 1 -> 0.
  if (!txn.write_u8(kArg3OneToZeroSite, 0x00)) {
    return false;
  }

  // 3. FUN_005443e0 SEH prologue hook (0x005443e2, 5 bytes).
  if (!txn.write_call(kSehPrologueHookSite, &sp_seh_prologue_hook)) {
    return false;
  }

  // 4. FUN_00573a20 template copy length 10 -> 6.
  if (!txn.write_u8(kTemplateCopyLenSite, 0x06)) {
    return false;
  }

  // 5. FUN_0052a350 (KR 0x0052bd30) 800x400 hit-test center shift (40 bytes).
  {
    uint8_t buf[40];
    memset(buf, 0x90, sizeof(buf));
    const int32_t ox = g_metrics.offset_x;
    const int32_t oy = g_metrics.offset_y;
    // sub ebx, offset_x (6B)
    buf[0] = 0x81; buf[1] = 0xEB; memcpy(buf + 2, &ox, 4);
    // cmp ebx, 0x320 (6B)
    buf[6] = 0x81; buf[7] = 0xFB;
    const int32_t w800 = 0x320;
    memcpy(buf + 8, &w800, 4);
    // ja 0x0052be36 (6B) - relative to kHitTestCenterSite + 18
    const int32_t rel_ja1 = static_cast<int32_t>(0x0052BE36 - (kHitTestCenterSite + 18));
    buf[12] = 0x0F; buf[13] = 0x87; memcpy(buf + 14, &rel_ja1, 4);
    // sub edi, offset_y (6B)
    buf[18] = 0x81; buf[19] = 0xEF; memcpy(buf + 20, &oy, 4);
    // cmp edi, 0x190 (6B)
    buf[24] = 0x81; buf[25] = 0xFF;
    const int32_t h400 = 0x190;
    memcpy(buf + 26, &h400, 4);
    // ja 0x0052be36 (6B) - relative to kHitTestCenterSite + 36
    const int32_t rel_ja2 = static_cast<int32_t>(0x0052BE36 - (kHitTestCenterSite + 36));
    buf[30] = 0x0F; buf[31] = 0x87; memcpy(buf + 32, &rel_ja2, 4);
    if (!txn.write_bytes(kHitTestCenterSite, buf, sizeof(buf))) {
      return false;
    }
  }

  // 6. FUN_0052b690 (KR 0x0052ce0e) mov eax, 929 + delta_w.
  if (!txn.write_i32(kLoad929PlusDwSite + 1, 929 + g_metrics.delta_w)) {
    return false;
  }

  // 7. FUN_00590610 (KR 0x005924d4) add edx, 0x95; push edx -> add edx, 0x95; push; offset (7 bytes).
  {
    uint8_t buf[7] = { 0xE8, 0, 0, 0, 0, 0x90, 0x90 };
    const int32_t rel = static_cast<int32_t>(
        reinterpret_cast<uintptr_t>(&sp_add_95_and_offset) - (kAdd95AndOffsetSite + 5));
    memcpy(buf + 1, &rel, sizeof(rel));
    if (!txn.write_bytes(kAdd95AndOffsetSite, buf, sizeof(buf))) {
      return false;
    }
  }

  // 8. FUN_00401c70 (KR 0x00401d49) rect offset before return (23 bytes -> jmp trampoline).
  {
    uint8_t buf[23];
    memset(buf, 0x90, sizeof(buf));
    const int32_t rel = static_cast<int32_t>(
        reinterpret_cast<uintptr_t>(&sp_rect_401c70) - (kRect401c70HookSite + 5));
    buf[0] = 0xE9;
    memcpy(buf + 1, &rel, sizeof(rel));
    if (!txn.write_bytes(kRect401c70HookSite, buf, sizeof(buf))) {
      return false;
    }
  }

  // 9. FUN_004d56d0 (KR 0x004d6a52) rect offset before return (11 bytes -> jmp trampoline).
  {
    uint8_t buf[11];
    memset(buf, 0x90, sizeof(buf));
    const int32_t rel = static_cast<int32_t>(
        reinterpret_cast<uintptr_t>(&sp_rect_4d56d0) - (kRect4d56d0HookSite + 5));
    buf[0] = 0xE9;
    memcpy(buf + 1, &rel, sizeof(rel));
    if (!txn.write_bytes(kRect4d56d0HookSite, buf, sizeof(buf))) {
      return false;
    }
  }

  // 10. FUN_004d58d0 (KR 0x004d6c20): patch the 4 RECT immediates directly.
  if (!txn.add_i32(kRect4d58d0FuncVa + 0x06, g_metrics.offset_y) ||  // [ecx+0xf4] 0xe6
      !txn.add_i32(kRect4d58d0FuncVa + 0x10, g_metrics.offset_y) ||  // [ecx+0xfc] 0x219
      !txn.add_i32(kRect4d58d0FuncVa + 0x1a, g_metrics.offset_x) ||  // [ecx+0xf0] 0x16a
      !txn.add_i32(kRect4d58d0FuncVa + 0x24, g_metrics.offset_x)) {  // [ecx+0xf8] 0x296
    return false;
  }

  // 11. FUN_00576c30 (KR 0x005784af) rect offset in epilogue (32 bytes -> jmp trampoline).
  {
    uint8_t buf[32];
    memset(buf, 0x90, sizeof(buf));
    const int32_t rel = static_cast<int32_t>(
        reinterpret_cast<uintptr_t>(&sp_rect_576c30) - (kRect576c30HookSite + 5));
    buf[0] = 0xE9;
    memcpy(buf + 1, &rel, sizeof(rel));
    if (!txn.write_bytes(kRect576c30HookSite, buf, sizeof(buf))) {
      return false;
    }
  }

  // 12. FUN_0058e630 (KR 0x0058fc93..0x0058fcb1, 31 bytes).
  // Verified stack/register effect:
  //   0x0058fc93: lea ecx, [esp + 0x14]
  //   0x0058fc97: call 0x005e0390 (CPoint ctor, ret 8 -> consumes x, y pushed before 0x58fc93)
  //   0x0058fc9c..0x0058fcb1: copies [esp+0x10]/[esp+0x0c] into [esi+0x2488]/[esi+0x2484], mov ecx, esi
  // Patching [0x0058fc93..0x0058fcb1] with `call sp_point_rect_58e630` passes x=[esp+4], y=[esp+8],
  // and `sp_point_rect_58e630` returns via `ret 8`.
  {
    uint8_t buf[31];
    memset(buf, 0x90, sizeof(buf));
    const int32_t rel = static_cast<int32_t>(
        reinterpret_cast<uintptr_t>(&sp_point_rect_58e630) -
        (kPointRect58e630Site + 5));
    buf[0] = 0xE8;
    memcpy(buf + 1, &rel, sizeof(rel));
    if (!txn.write_bytes(kPointRect58e630Site, buf, sizeof(buf))) {
      return false;
    }
  }

  // 13. FUN_00592f20 (KR 0x005945a4, 21 bytes -> jmp trampoline).
  {
    uint8_t buf[21];
    memset(buf, 0x90, sizeof(buf));
    const int32_t rel = static_cast<int32_t>(
        reinterpret_cast<uintptr_t>(&sp_point_592f20) - (kPoint592f20HookSite + 5));
    buf[0] = 0xE9;
    memcpy(buf + 1, &rel, sizeof(rel));
    if (!txn.write_bytes(kPoint592f20HookSite, buf, sizeof(buf))) {
      return false;
    }
  }

  return true;
}

}  // namespace

bool install() {
  if (is_applied() || is_skipped()) {
    return true;
  }

  while (InterlockedCompareExchange(&g_installing, 1, 0) != 0) {
    if (is_applied() || is_skipped()) {
      return true;
    }
    SwitchToThread();
  }
  struct install_guard {
    ~install_guard() { InterlockedExchange(&g_installing, 0); }
  } guard;

  if (is_applied() || is_skipped()) {
    return true;
  }

  int32_t mon_w = 0;
  int32_t mon_h = 0;
  if (!query_monitor_resolution(&mon_w, &mon_h)) {
    return false;
  }
  if (!is_supported_resolution(mon_w, mon_h)) {
    InterlockedExchange(&g_skipped, 1);
    return true;
  }

  if (!verify_signature()) {
    return false;
  }

  g_metrics = compute_metrics(mon_w, mon_h);
  g_offset_x = g_metrics.offset_x;
  g_offset_y = g_metrics.offset_y;

  bool rerun_crt_derived = false;
  bool patched = false;
  {
    patch_txn txn;
    if (patch_globals(txn, &rerun_crt_derived) &&
        patch_constants(txn) &&
        patch_calls(txn) &&
        patch_vtables(txn) &&
        patch_special_cases(txn)) {
      txn.commit();
      patched = true;
    }
  }
  if (!patched) {
    g_metrics = {};
    g_offset_x = 0;
    g_offset_y = 0;
    return false;
  }

  SetProcessDPIAware();
  if (rerun_crt_derived) {
    for (const uintptr_t fn : kCrtDerivedInitFuncs) {
      reinterpret_cast<void (*)()>(fn)();
    }
  }

  InterlockedExchange(&g_applied, 1);
  return true;
}

bool is_applied() {
  return InterlockedCompareExchange(&g_applied, 0, 0) != 0;
}

int32_t target_width() {
  return is_applied() ? g_metrics.width : kOrigWidth;
}

int32_t target_height() {
  return is_applied() ? g_metrics.height : kOrigHeight;
}

}  // namespace resolution
