// Copyright 2026 jeonghun

#include "scroll_patch.h"
#include <cstdint>
#include <cstring>
#include <vector>
#include "code_patcher.h"

namespace scroll {
namespace {

// Verified Korean San9PK PK v1.0.1.0 addresses (pre_init == at_window for all
// patched code/.rdata sites).
constexpr uintptr_t kVtblMainmap = 0x00613310;
constexpr uintptr_t kVtblMainmapTick = 0x006133B0;  // vtable+0xA0

constexpr uintptr_t kFnIdlePump = 0x00435C50;
constexpr uintptr_t kIdlePumpResume = 0x00435C59;
constexpr uintptr_t kFnOrigMainmapTick = 0x005202F0;
constexpr uintptr_t kOrigEdgeScrollBranchSite = 0x00520328;
constexpr uintptr_t kFnLockRender = 0x005B9D20;
constexpr uintptr_t kFnUnlockRender = 0x005B9D30;
constexpr uintptr_t kFnScrollStep = 0x0051EBE0;
constexpr uintptr_t kFnCursorUpdate = 0x0051F6B0;
constexpr uintptr_t kFnGetApp = 0x005E2380;
constexpr uintptr_t kFnGetFadeState = 0x005C4C20;
constexpr uintptr_t kGlobalFadeState = 0x01565D84;

constexpr uintptr_t kCursorTableManual = 0x00613298;  // 0x2EE0..0x2EE7
constexpr uintptr_t kCursorTableAuto = 0x006132B8;    // 0x2EE8..0x2EEF

constexpr uintptr_t kEdgeLoadCursorSite = 0x0051F66A;
constexpr uintptr_t kScrollStepSite = 0x0051EC02;
constexpr uintptr_t kScrollStepResume = 0x0051EC0A;

constexpr uintptr_t kMapDibScrollSite = 0x00523547;
constexpr uintptr_t kMapDibScrollResume = 0x00523582;
constexpr uintptr_t kMapDibReleaseSites[4] = {
    0x00523690,
    0x005236BD,
    0x005236EB,
    0x0052370B,
};

constexpr uintptr_t kStrip1ZeroSite = 0x0051D460;
constexpr uintptr_t kStrip1NullSite = 0x0051D509;
constexpr uintptr_t kStrip1NullResume = 0x0051D50E;
constexpr uintptr_t kStrip2ZeroSite = 0x0051D78A;
constexpr uintptr_t kStrip2LoopSite = 0x0051D8C2;
constexpr uintptr_t kStrip2LoopContinue = 0x0051D831;
constexpr uintptr_t kStrip2LoopExit = 0x0051D8C8;

// Unscoped enum guarantees immediate operands in MSVC inline __asm blocks.
enum {
  ASM_IDLE_PUMP_RESUME = static_cast<int32_t>(kIdlePumpResume),
  ASM_SCROLL_STEP_RESUME = static_cast<int32_t>(kScrollStepResume),
  ASM_MAP_DIB_SCROLL_RESUME = static_cast<int32_t>(kMapDibScrollResume),
  ASM_STRIP1_NULL_RESUME = static_cast<int32_t>(kStrip1NullResume),
  ASM_STRIP2_LOOP_CONTINUE = static_cast<int32_t>(kStrip2LoopContinue),
  ASM_STRIP2_LOOP_EXIT = static_cast<int32_t>(kStrip2LoopExit),
};

// CMainmapView offsets.
constexpr size_t kViewTickPeriodOffset = 0xE8;
constexpr size_t kViewScrollStepCountOffset = 0x180;
constexpr size_t kViewEdgeScrollEnabledOffset = 0x184;

// CDIB offsets (verified from 0x005BF810, 0x005BFE50, 0x005C0310).
constexpr size_t kDibBitsOffset = 0x04;
constexpr size_t kDibTopDownOffset = 0x18;
constexpr size_t kDibBppOffset = 0x22;
constexpr size_t kDibClipLeftOffset = 0x28;
constexpr size_t kDibClipTopOffset = 0x2C;
constexpr size_t kDibClipRightOffset = 0x30;
constexpr size_t kDibClipBottomOffset = 0x34;

// Scroll tuning constants.
constexpr uint32_t kScrollTickMs = 16;   // ~60 Hz edge-scroll interval
constexpr double kMinDtMs = 1.0;
constexpr double kMaxDtMs = 50.0;
constexpr double kInitialDtMs = 16.0;
constexpr double kBaseSpeedPxPerSec = 900.0;   // Immediate response, no pause
constexpr double kMaxSpeedPxPerSec = 1800.0;   // Slightly brisker than 1600 px/s
constexpr double kAccelRampMs = 250.0;
constexpr int32_t kMaxStepPx = 160;            // Original step bound

constexpr int32_t kCursorIdBase = 0x2EE0;
constexpr int32_t kCursorCount = 16;           // 0x2EE0..0x2EEF

using thiscall_void_fn = void(__thiscall*)(void*);
using thiscall_int_ret_fn = int(__thiscall*)(void*, int);
using cursor_update_fn = int(__thiscall*)(void*, const POINT*, int);
using get_app_fn = uint8_t*(__cdecl*)();
using time_period_fn = UINT(WINAPI*)(UINT);

volatile LONG g_applied = 0;
volatile LONG g_installing = 0;

int32_t g_current_step_px = kMaxStepPx;

// Per-process timer resolution helper (resolved from winmm.dll at install time).
time_period_fn g_time_end_period = nullptr;
bool g_timer_period_active = false;

// Cached cursor handles (lazily populated once per HINSTANCE).
HINSTANCE g_cached_hinst = nullptr;
HCURSOR g_cached_cursors[kCursorCount] = {};
HCURSOR g_arrow_cursor = nullptr;

// Edge-scroll state (main UI thread).
uint8_t* g_last_view = nullptr;
LARGE_INTEGER g_qpc_freq = {};
int64_t g_last_scroll_qpc = 0;
int32_t g_last_scroll_dir = -1;
double g_scroll_hold_ms = 0.0;
double g_scroll_remainder_px = 0.0;
bool g_in_scroll = false;

struct patch_backup {
  uintptr_t addr = 0;
  std::vector<uint8_t> bytes;
};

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

    patch_backup entry;
    entry.addr = addr;
    entry.bytes.resize(length);
    memcpy(entry.bytes.data(), reinterpret_cast<const void*>(addr), length);

    if (!code_patcher::write_bytes(addr, data, length)) {
      return false;
    }

    backups_.push_back(std::move(entry));
    return true;
  }

  bool write_jmp_with_nops(uintptr_t site_va, const void* target,
                           uint32_t total_len) {
    if (total_len < 5) {
      return false;
    }

    std::vector<uint8_t> buf(total_len, 0x90);
    buf[0] = 0xE9;
    const int32_t rel = static_cast<int32_t>(
        reinterpret_cast<uintptr_t>(target) - (site_va + 5));
    memcpy(buf.data() + 1, &rel, sizeof(rel));
    return write_bytes(site_va, buf.data(), total_len);
  }

  bool write_nops(uintptr_t addr, uint32_t length) {
    std::vector<uint8_t> nops(length, 0x90);
    return write_bytes(addr, nops.data(), length);
  }

  void commit() {
    committed_ = true;
    backups_.clear();
  }

 private:
  void rollback() {
    for (auto it = backups_.rbegin(); it != backups_.rend(); ++it) {
      code_patcher::write_bytes(
          it->addr, it->bytes.data(),
          static_cast<uint32_t>(it->bytes.size()));
    }
    backups_.clear();
  }

  std::vector<patch_backup> backups_;
  bool committed_ = false;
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

bool match_bytes(uintptr_t addr, const uint8_t* expected, size_t len) {
  return is_range_readable(addr, len) &&
         memcmp(reinterpret_cast<const void*>(addr), expected, len) == 0;
}

bool verify_signature() {
  static constexpr uint8_t kVtblTickSig[4] = {0xF0, 0x02, 0x52, 0x00};
  static constexpr uint8_t kIdlePumpHead[9] = {
      0x56, 0x8B, 0xF1, 0x8B, 0x86, 0xE8, 0x00, 0x00, 0x00,
  };
  static constexpr uint8_t kTickHead[16] = {
      0x83, 0xEC, 0x08, 0x56, 0x8B, 0xF1, 0xE8, 0x25,
      0x9A, 0x09, 0x00, 0x8B, 0x86, 0x94, 0x02, 0x00,
  };
  static constexpr uint8_t kEdgeBranchCtx[14] = {
      0x8B, 0x86, 0x84, 0x01, 0x00, 0x00, 0x85, 0xC0,
      0x0F, 0x84, 0xAE, 0x00, 0x00, 0x00,
  };
  static constexpr uint8_t kFadeFnSig[6] = {
      0xA1, 0x84, 0x5D, 0x56, 0x01, 0xC3,
  };
  static constexpr uint8_t kScrollStepHead[12] = {
      0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF8, 0x83, 0xEC, 0x7C, 0x53, 0x56, 0x57,
  };
  static constexpr uint8_t kCursorUpdateHead[16] = {
      0x8B, 0x81, 0x84, 0x01, 0x00, 0x00, 0x56, 0x57,
      0x33, 0xFF, 0x85, 0xC0, 0x74, 0x30, 0x8B, 0x44,
  };
  static constexpr uint8_t kCursorTableManualSig[32] = {
      0xE0, 0x2E, 0x00, 0x00, 0xE1, 0x2E, 0x00, 0x00, 0xE2, 0x2E, 0x00,
      0x00, 0xE3, 0x2E, 0x00, 0x00, 0xE4, 0x2E, 0x00, 0x00, 0xE5, 0x2E,
      0x00, 0x00, 0xE6, 0x2E, 0x00, 0x00, 0xE7, 0x2E, 0x00, 0x00,
  };
  static constexpr uint8_t kCursorTableAutoSig[32] = {
      0xE8, 0x2E, 0x00, 0x00, 0xE9, 0x2E, 0x00, 0x00, 0xEA, 0x2E, 0x00,
      0x00, 0xEB, 0x2E, 0x00, 0x00, 0xEC, 0x2E, 0x00, 0x00, 0xED, 0x2E,
      0x00, 0x00, 0xEE, 0x2E, 0x00, 0x00, 0xEF, 0x2E, 0x00, 0x00,
  };
  static constexpr uint8_t kEdgeLoadSig[64] = {
      0xE8, 0x11, 0x2D, 0x0C, 0x00, 0x83, 0xFE, 0xFF, 0x75, 0x18, 0x5E,
      0x5B, 0xC7, 0x44, 0x24, 0x08, 0x00, 0x7F, 0x00, 0x00, 0xC7, 0x44,
      0x24, 0x04, 0x00, 0x00, 0x00, 0x00, 0xFF, 0x25, 0x54, 0x13, 0x60,
      0x00, 0xE8, 0xEF, 0x2C, 0x0C, 0x00, 0x8B, 0x40, 0x0C, 0x8B, 0x40,
      0x44, 0x0F, 0xB7, 0xCE, 0x5E, 0x5B, 0x89, 0x4C, 0x24, 0x08, 0x89,
      0x44, 0x24, 0x04, 0xFF, 0x25, 0x54, 0x13, 0x60, 0x00,
  };
  static constexpr uint8_t kStepSiteSig[8] = {
      0x83, 0xF8, 0x03, 0xB9, 0xA0, 0x00, 0x00, 0x00,
  };
  static constexpr uint8_t kDibScrollSig[59] = {
      0xE8, 0x44, 0xBE, 0xFF, 0xFF, 0x8B, 0x54, 0x24, 0x18, 0x52, 0x8B, 0xC8,
      0x89, 0x44, 0x24, 0x48, 0xE8, 0x94, 0xCF, 0x09, 0x00, 0x8B, 0x44, 0x24,
      0x68, 0x8B, 0x4C, 0x24, 0x70, 0x8B, 0x54, 0x24, 0x78, 0x6A, 0xFF, 0x50,
      0x8B, 0x44, 0x24, 0x44, 0x51, 0x8B, 0x4C, 0x24, 0x24, 0x55, 0x57, 0x52,
      0x50, 0x51, 0x8B, 0x4C, 0x24, 0x64, 0xE8, 0x7E, 0x06, 0x0A, 0x00,
  };
  static constexpr uint8_t kRel1Sig[9] = {
      0x8B, 0x4C, 0x24, 0x44, 0xE8, 0x57, 0xC1, 0x09, 0x00,
  };
  static constexpr uint8_t kRel2Sig[9] = {
      0x8B, 0x4C, 0x24, 0x44, 0xE8, 0x2A, 0xC1, 0x09, 0x00,
  };
  static constexpr uint8_t kRel3Sig[9] = {
      0x8B, 0x4C, 0x24, 0x44, 0xE8, 0xFC, 0xC0, 0x09, 0x00,
  };
  static constexpr uint8_t kRel4Sig[9] = {
      0x8B, 0x4C, 0x24, 0x44, 0xE8, 0xDC, 0xC0, 0x09, 0x00,
  };
  static constexpr uint8_t kStrip1ZeroSig[32] = {
      0x33, 0xC0, 0x8D, 0xBB, 0x04, 0x1B, 0x00, 0x00, 0x89, 0x7C, 0x24,
      0x14, 0xB9, 0x00, 0x00, 0x02, 0x00, 0xF3, 0xAB, 0xB9, 0x00, 0x00,
      0x02, 0x00, 0x8D, 0xBB, 0x04, 0x1B, 0x08, 0x00, 0xF3, 0xAB,
  };
  static constexpr uint8_t kStrip1NullSig[5] = {
      0x56, 0x8D, 0x4C, 0x24, 0x3C,
  };
  static constexpr uint8_t kStrip2ZeroSig[32] = {
      0x33, 0xC0, 0x81, 0xC7, 0x04, 0x1B, 0x00, 0x00, 0xB9, 0x00, 0x00,
      0x02, 0x00, 0xF3, 0xAB, 0x8B, 0x7C, 0x24, 0x10, 0x81, 0xC7, 0x04,
      0x1B, 0x08, 0x00, 0xB9, 0x00, 0x00, 0x02, 0x00, 0xF3, 0xAB,
  };
  static constexpr uint8_t kStrip2LoopSig[12] = {
      0x8B, 0x44, 0x24, 0x1C, 0x85, 0xC0, 0x0F, 0x85, 0x69, 0xFF, 0xFF, 0xFF,
  };

  return match_bytes(kVtblMainmapTick, kVtblTickSig, sizeof(kVtblTickSig)) &&
         match_bytes(kFnIdlePump, kIdlePumpHead, sizeof(kIdlePumpHead)) &&
         match_bytes(kFnOrigMainmapTick, kTickHead, sizeof(kTickHead)) &&
         match_bytes(0x00520320, kEdgeBranchCtx, sizeof(kEdgeBranchCtx)) &&
         match_bytes(kFnGetFadeState, kFadeFnSig, sizeof(kFadeFnSig)) &&
         is_range_readable(kGlobalFadeState, sizeof(uint32_t)) &&
         match_bytes(kFnScrollStep, kScrollStepHead, sizeof(kScrollStepHead)) &&
         match_bytes(kFnCursorUpdate, kCursorUpdateHead,
                     sizeof(kCursorUpdateHead)) &&
         match_bytes(kCursorTableManual, kCursorTableManualSig,
                     sizeof(kCursorTableManualSig)) &&
         match_bytes(kCursorTableAuto, kCursorTableAutoSig,
                     sizeof(kCursorTableAutoSig)) &&
         match_bytes(kEdgeLoadCursorSite, kEdgeLoadSig, sizeof(kEdgeLoadSig)) &&
         match_bytes(kScrollStepSite, kStepSiteSig, sizeof(kStepSiteSig)) &&
         match_bytes(kMapDibScrollSite, kDibScrollSig, sizeof(kDibScrollSig)) &&
         match_bytes(kMapDibReleaseSites[0], kRel1Sig, sizeof(kRel1Sig)) &&
         match_bytes(kMapDibReleaseSites[1], kRel2Sig, sizeof(kRel2Sig)) &&
         match_bytes(kMapDibReleaseSites[2], kRel3Sig, sizeof(kRel3Sig)) &&
         match_bytes(kMapDibReleaseSites[3], kRel4Sig, sizeof(kRel4Sig)) &&
         match_bytes(0x0051D454, kStrip1ZeroSig, sizeof(kStrip1ZeroSig)) &&
         match_bytes(kStrip1NullSite, kStrip1NullSig, sizeof(kStrip1NullSig)) &&
         match_bytes(0x0051D782, kStrip2ZeroSig, sizeof(kStrip2ZeroSig)) &&
         match_bytes(0x0051D8BC, kStrip2LoopSig, sizeof(kStrip2LoopSig));
}

void reset_scroll_state(uint8_t* view) {
  g_last_view = view;
  g_last_scroll_qpc = 0;
  g_last_scroll_dir = -1;
  g_scroll_hold_ms = 0.0;
  g_scroll_remainder_px = 0.0;
}

int64_t query_qpc() {
  LARGE_INTEGER now = {};
  if (!QueryPerformanceCounter(&now)) {
    return 0;
  }
  return now.QuadPart;
}

double qpc_delta_ms(int64_t prev, int64_t now) {
  if (g_qpc_freq.QuadPart <= 0 || now <= prev) {
    return 0.0;
  }
  return static_cast<double>(now - prev) * 1000.0 /
         static_cast<double>(g_qpc_freq.QuadPart);
}

HINSTANCE get_game_hinstance() {
  uint8_t* const app = reinterpret_cast<get_app_fn>(kFnGetApp)();
  if (app == nullptr) {
    return nullptr;
  }
  uint8_t* const inner = *reinterpret_cast<uint8_t**>(app + 0x0C);
  if (inner == nullptr) {
    return nullptr;
  }
  return *reinterpret_cast<HINSTANCE*>(inner + 0x44);
}

void ensure_cursor_cache() {
  if (g_arrow_cursor == nullptr) {
    g_arrow_cursor = LoadCursor(nullptr, IDC_ARROW);
  }

  HINSTANCE const hinst = get_game_hinstance();
  if (hinst == nullptr || hinst == g_cached_hinst) {
    return;
  }

  g_cached_hinst = hinst;
  for (int32_t i = 0; i < kCursorCount; ++i) {
    g_cached_cursors[i] =
        LoadCursorA(hinst, MAKEINTRESOURCEA(static_cast<WORD>(kCursorIdBase + i)));
  }
}

HCURSOR __cdecl get_cached_cursor(int32_t res_id) {
  ensure_cursor_cache();

  if (res_id == -1) {
    return g_arrow_cursor;
  }

  const int32_t idx = res_id - kCursorIdBase;
  if (idx >= 0 && idx < kCursorCount && g_cached_cursors[idx] != nullptr) {
    return g_cached_cursors[idx];
  }

  return LoadCursorA(get_game_hinstance(),
                     MAKEINTRESOURCEA(static_cast<WORD>(res_id)));
}

int32_t find_auto_scroll_dir(HCURSOR current_cursor) {
  if (current_cursor == nullptr) {
    return -1;
  }

  ensure_cursor_cache();
  for (int32_t dir = 0; dir < 8; ++dir) {
    if (g_cached_cursors[8 + dir] == current_cursor) {
      return dir;
    }
  }
  return -1;
}

__declspec(naked) int __fastcall orig_idle_pump(void* /*view*/,
                                                  void* /*edx*/) {
  __asm {
    push esi
    mov esi, ecx
    mov eax, dword ptr [esi + 0E8h]
    mov edx, ASM_IDLE_PUMP_RESUME
    jmp edx
  }
}

void scroll_if_needed(uint8_t* view) {
  if (g_in_scroll) {
    return;
  }

  if (view != g_last_view) {
    reset_scroll_state(view);
  }

  const uint32_t edge_enabled =
      *reinterpret_cast<const uint32_t*>(view + kViewEdgeScrollEnabledOffset);
  const int32_t dir =
      (edge_enabled != 0) ? find_auto_scroll_dir(GetCursor()) : -1;

  if (dir < 0) {
    g_last_scroll_dir = -1;
    g_last_scroll_qpc = 0;
    g_scroll_hold_ms = 0.0;
    g_scroll_remainder_px = 0.0;
    return;
  }

  const int64_t now_qpc = query_qpc();
  auto* const step_count =
      reinterpret_cast<uint32_t*>(view + kViewScrollStepCountOffset);
  const bool starting_scroll = (dir != g_last_scroll_dir || *step_count == 0);
  if (starting_scroll) {
    g_last_scroll_dir = dir;
    g_last_scroll_qpc = now_qpc;
    g_scroll_hold_ms = 0.0;
    g_scroll_remainder_px = 0.0;
  } else if (g_last_scroll_qpc != 0 &&
             qpc_delta_ms(g_last_scroll_qpc, now_qpc) <
                 static_cast<double>(kScrollTickMs)) {
    return;
  }

  double dt_ms = (!starting_scroll && g_last_scroll_qpc != 0)
                     ? qpc_delta_ms(g_last_scroll_qpc, now_qpc)
                     : kInitialDtMs;
  if (dt_ms <= 0.0) {
    dt_ms = kInitialDtMs;
  } else if (dt_ms < kMinDtMs) {
    dt_ms = kMinDtMs;
  } else if (dt_ms > kMaxDtMs) {
    dt_ms = kMaxDtMs;
  }
  g_last_scroll_qpc = now_qpc;

  g_scroll_hold_ms += dt_ms;
  double ramp = g_scroll_hold_ms / kAccelRampMs;
  if (ramp > 1.0) {
    ramp = 1.0;
  }
  const double speed =
      kBaseSpeedPxPerSec + (kMaxSpeedPxPerSec - kBaseSpeedPxPerSec) * ramp;

  g_scroll_remainder_px += speed * (dt_ms / 1000.0);
  int32_t step_px = static_cast<int32_t>(g_scroll_remainder_px);
  if (step_px > kMaxStepPx) {
    step_px = kMaxStepPx;
    g_scroll_remainder_px = 0.0;
  } else if (step_px > 0) {
    g_scroll_remainder_px -= static_cast<double>(step_px);
  }

  if (step_px <= 0) {
    return;
  }

  g_in_scroll = true;
  struct scroll_guard {
    ~scroll_guard() { g_in_scroll = false; }
  } guard;

  reinterpret_cast<thiscall_void_fn>(kFnLockRender)(view);

  const int32_t saved_step = g_current_step_px;
  g_current_step_px = step_px;
  const int moved =
      reinterpret_cast<thiscall_int_ret_fn>(kFnScrollStep)(view, dir);
  g_current_step_px = saved_step;

  if (moved != 0) {
    ++(*step_count);
  } else {
    const POINT reset_pt = {0x200, 0x180};
    reinterpret_cast<cursor_update_fn>(kFnCursorUpdate)(view, &reset_pt, 1);
    g_last_scroll_dir = -1;
    g_last_scroll_qpc = 0;
    g_scroll_hold_ms = 0.0;
    g_scroll_remainder_px = 0.0;
  }

  reinterpret_cast<thiscall_void_fn>(kFnUnlockRender)(view);
}

int __fastcall hook_idle_pump(uint8_t* view, void* /*edx*/) {
  if (view != nullptr &&
      *reinterpret_cast<const uintptr_t*>(view) == kVtblMainmap &&
      *reinterpret_cast<const uint32_t*>(view + kViewTickPeriodOffset) != 0 &&
      *reinterpret_cast<const uint32_t*>(kGlobalFadeState) == 0) {
    scroll_if_needed(view);
  }
  return orig_idle_pump(view, nullptr);
}

void __cdecl scroll_dib_in_place(uint8_t* dib, int32_t dst_x, int32_t dst_y,
                                 int32_t width, int32_t height, int32_t src_x,
                                 int32_t src_y) {
  if (dib == nullptr || width <= 0 || height <= 0) {
    return;
  }

  uint8_t* const bits = *reinterpret_cast<uint8_t**>(dib + kDibBitsOffset);
  const int16_t bpp = *reinterpret_cast<const int16_t*>(dib + kDibBppOffset);
  if (bits == nullptr || bpp != 16) {
    return;
  }

  const int32_t clip_left =
      *reinterpret_cast<const int32_t*>(dib + kDibClipLeftOffset);
  const int32_t clip_top =
      *reinterpret_cast<const int32_t*>(dib + kDibClipTopOffset);
  const int32_t clip_right =
      *reinterpret_cast<const int32_t*>(dib + kDibClipRightOffset);
  const int32_t clip_bottom =
      *reinterpret_cast<const int32_t*>(dib + kDibClipBottomOffset);
  const int32_t clip_w = clip_right - clip_left;
  const int32_t clip_h = clip_bottom - clip_top;
  if (clip_w <= 0 || clip_h <= 0) {
    return;
  }

  src_x -= clip_left;
  dst_x -= clip_left;
  src_y -= clip_top;
  dst_y -= clip_top;

  if (src_x < 0) {
    const int32_t d = -src_x;
    src_x = 0;
    dst_x += d;
    width -= d;
  }
  if (dst_x < 0) {
    const int32_t d = -dst_x;
    dst_x = 0;
    src_x += d;
    width -= d;
  }
  if (src_y < 0) {
    const int32_t d = -src_y;
    src_y = 0;
    dst_y += d;
    height -= d;
  }
  if (dst_y < 0) {
    const int32_t d = -dst_y;
    dst_y = 0;
    src_y += d;
    height -= d;
  }
  if (src_x + width > clip_w) {
    width = clip_w - src_x;
  }
  if (dst_x + width > clip_w) {
    width = clip_w - dst_x;
  }
  if (src_y + height > clip_h) {
    height = clip_h - src_y;
  }
  if (dst_y + height > clip_h) {
    height = clip_h - dst_y;
  }
  if (width <= 0 || height <= 0 || (src_x == dst_x && src_y == dst_y)) {
    return;
  }

  const size_t pitch =
      ((static_cast<size_t>(clip_w) * 16u + 7u) / 8u + 3u) & ~static_cast<size_t>(3u);
  const size_t copy_bytes = static_cast<size_t>(width) * 2u;
  const bool top_down =
      *reinterpret_cast<const int32_t*>(dib + kDibTopDownOffset) != 0;

  const int32_t src_mem_y = top_down ? src_y : (clip_h - src_y - height);
  const int32_t dst_mem_y = top_down ? dst_y : (clip_h - dst_y - height);
  const size_t src_x_bytes = static_cast<size_t>(src_x) * 2u;
  const size_t dst_x_bytes = static_cast<size_t>(dst_x) * 2u;

  if (dst_mem_y > src_mem_y) {
    for (int32_t r = height - 1; r >= 0; --r) {
      uint8_t* dst_row =
          bits + static_cast<size_t>(dst_mem_y + r) * pitch + dst_x_bytes;
      const uint8_t* src_row =
          bits + static_cast<size_t>(src_mem_y + r) * pitch + src_x_bytes;
      memmove(dst_row, src_row, copy_bytes);
    }
  } else {
    for (int32_t r = 0; r < height; ++r) {
      uint8_t* dst_row =
          bits + static_cast<size_t>(dst_mem_y + r) * pitch + dst_x_bytes;
      const uint8_t* src_row =
          bits + static_cast<size_t>(src_mem_y + r) * pitch + src_x_bytes;
      memmove(dst_row, src_row, copy_bytes);
    }
  }
}

__declspec(naked) void tr_edge_load_cursor() {
  __asm {
    push esi
    call get_cached_cursor
    add esp, 4
    pop esi
    pop ebx
    ret 8
  }
}

__declspec(naked) void tr_scroll_step() {
  __asm {
    mov ecx, g_current_step_px
    cmp eax, 3
    mov edx, ASM_SCROLL_STEP_RESUME
    jmp edx
  }
}

__declspec(naked) void tr_map_dib_scroll_in_place() {
  __asm {
    pushad
    lea eax, [esp + 20h]
    push dword ptr [eax + 68h]
    push dword ptr [eax + 70h]
    push ebp
    push edi
    push dword ptr [eax + 78h]
    push dword ptr [eax + 3Ch]
    push dword ptr [eax + 18h]
    call scroll_dib_in_place
    add esp, 1Ch
    popad
    mov dword ptr [esp + 44h], 0
    mov eax, ASM_MAP_DIB_SCROLL_RESUME
    jmp eax
  }
}

__declspec(naked) void tr_strip1_null_term() {
  __asm {
    mov ecx, dword ptr [esp + 14h]
    mov dword ptr [ecx], 0
    push esi
    lea ecx, [esp + 3Ch]
    mov eax, ASM_STRIP1_NULL_RESUME
    jmp eax
  }
}

__declspec(naked) void tr_strip2_loop_end() {
  __asm {
    test eax, eax
    jne CONTINUE_LOOP
    mov ecx, dword ptr [esp + 10h]
    mov dword ptr [ecx], 0
    mov ecx, dword ptr [esp + 18h]
    mov dword ptr [ecx], 0
    mov eax, ASM_STRIP2_LOOP_EXIT
    jmp eax
CONTINUE_LOOP:
    mov eax, ASM_STRIP2_LOOP_CONTINUE
    jmp eax
  }
}

void enable_high_res_timer() {
  if (g_timer_period_active) {
    return;
  }

  HMODULE winmm = GetModuleHandleW(L"winmm.dll");
  if (winmm == nullptr) {
    winmm = LoadLibraryW(L"winmm.dll");
  }
  if (winmm == nullptr) {
    return;
  }

  auto begin_fn = reinterpret_cast<time_period_fn>(
      GetProcAddress(winmm, "timeBeginPeriod"));
  auto end_fn = reinterpret_cast<time_period_fn>(
      GetProcAddress(winmm, "timeEndPeriod"));
  if (begin_fn != nullptr && end_fn != nullptr &&
      begin_fn(1) == TIMERR_NOERROR) {
    g_time_end_period = end_fn;
    g_timer_period_active = true;
  }
}

}  // namespace

bool install() {
  if (is_applied()) {
    return true;
  }

  while (InterlockedCompareExchange(&g_installing, 1, 0) != 0) {
    if (is_applied()) {
      return true;
    }
    SwitchToThread();
  }
  struct install_guard {
    ~install_guard() { InterlockedExchange(&g_installing, 0); }
  } guard;

  if (is_applied()) {
    return true;
  }

  if (!verify_signature()) {
    return false;
  }

  QueryPerformanceFrequency(&g_qpc_freq);

  patch_txn txn;

  // 1. Hook the shared idle pump (0x00435C50) and disable the original 100 ms
  //    edge-scroll branch in CMainmapView::Tick (0x00520328) so the game's
  //    100 ms tick period and all sub-ticks remain completely untouched.
  static constexpr uint8_t kDisableOrigScroll[6] = {
      0x90, 0xE9, 0xAE, 0x00, 0x00, 0x00,  // nop; jmp 0x005203DC
  };
  if (!txn.write_jmp_with_nops(kFnIdlePump, &hook_idle_pump, 9) ||
      !txn.write_bytes(kOrigEdgeScrollBranchSite, kDisableOrigScroll,
                       sizeof(kDisableOrigScroll))) {
    return false;
  }

  // 2. Cache cursor handles in the edge hit-test helper (0x0051F550).
  if (!txn.write_jmp_with_nops(kEdgeLoadCursorSite, &tr_edge_load_cursor, 5)) {
    return false;
  }

  // 3. Drive scroll step size dynamically per frame via g_current_step_px.
  if (!txn.write_jmp_with_nops(kScrollStepSite, &tr_scroll_step, 8)) {
    return false;
  }

  // 4. Replace temporary 1.82/4.61 MB CDIB malloc+copy+blit+release in
  //    CMainmapView::Redraw (0x005232F0) with in-place row memmove.
  if (!txn.write_jmp_with_nops(kMapDibScrollSite, &tr_map_dib_scroll_in_place,
                               59)) {
    return false;
  }
  for (uintptr_t rel_site : kMapDibReleaseSites) {
    if (!txn.write_nops(rel_site, 9)) {
      return false;
    }
  }

  // 5. Replace unconditional 1 MB rep stosd zeroing of the two null-terminated
  //    object pointer arrays in strip renderers (0x0051D390 / 0x0051D660) with
  //    O(1) head initialization + trailing NULL termination.
  static constexpr uint8_t kStrip1Head[2] = {0x89, 0x07};  // mov [edi], eax
  if (!txn.write_bytes(kStrip1ZeroSite, kStrip1Head, sizeof(kStrip1Head)) ||
      !txn.write_nops(kStrip1ZeroSite + sizeof(kStrip1Head), 18) ||
      !txn.write_jmp_with_nops(kStrip1NullSite, &tr_strip1_null_term, 5)) {
    return false;
  }

  static constexpr uint8_t kStrip2Head[12] = {
      0x89, 0x07,                          // mov [edi], eax
      0x8B, 0x7C, 0x24, 0x10,              // mov edi, [esp+0x10]
      0x89, 0x87, 0x04, 0x1B, 0x08, 0x00,  // mov [edi+0x81B04], eax
  };
  if (!txn.write_bytes(kStrip2ZeroSite, kStrip2Head, sizeof(kStrip2Head)) ||
      !txn.write_nops(kStrip2ZeroSite + sizeof(kStrip2Head), 12) ||
      !txn.write_jmp_with_nops(kStrip2LoopSite, &tr_strip2_loop_end, 6)) {
    return false;
  }

  txn.commit();
  enable_high_res_timer();
  InterlockedExchange(&g_applied, 1);
  return true;
}

bool is_applied() {
  return InterlockedCompareExchange(&g_applied, 0, 0) != 0;
}

void shutdown() {
  if (g_timer_period_active && g_time_end_period != nullptr) {
    g_time_end_period(1);
    g_timer_period_active = false;
    g_time_end_period = nullptr;
  }
}

}  // namespace scroll
