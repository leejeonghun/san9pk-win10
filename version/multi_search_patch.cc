// Copyright 2026 jeonghun

#include "multi_search_patch.h"
#include <cstdint>
#include <cstring>
#include <vector>
#include "code_patcher.h"

namespace multi_search {
namespace {

// Verified Korean San9PK PK v1.0.1.0 addresses (pre_init == at_window for all
// code/.rdata/descriptor sites; 0x00F6ACC4 is initialized by .CRT$XCU).
constexpr uintptr_t kHookSearchSelectSite = 0x004ED754;   // call 0x00571900
constexpr uintptr_t kHookSearchPerformSite = 0x00487156;  // call 0x00486DA0
constexpr uintptr_t kHookCancelStubSite = 0x004DE010;     // jmp  0x004CC880

constexpr uintptr_t kFnSingleSelect = 0x00571900;
constexpr uintptr_t kFnMultiSelect = 0x00571A80;
constexpr uintptr_t kFnPerformOrig = 0x00486DA0;
constexpr uintptr_t kFnCancelTarget = 0x004CC880;
constexpr uintptr_t kFnListRemoveAll = 0x00415DD0;
constexpr uintptr_t kFnListAddTail = 0x0046DAF0;
constexpr uintptr_t kFnListSort = 0x004709B0;
constexpr uintptr_t kFnListContains = 0x0046FE90;
constexpr uintptr_t kFnIsPlayerFlag = 0x00440EB0;

constexpr uintptr_t kVtableCPersonList = 0x00608C94;
constexpr uintptr_t kRttiCPersonData = 0x006080F0;
constexpr uintptr_t kVtableSearchTask = 0x0060A530;
constexpr uintptr_t kGlobalActivePersonList = 0x00F6ACC4;
constexpr uintptr_t kDescSearch = 0x0066E794;
constexpr uintptr_t kDescSearchCols = 0x0066E45C;
constexpr uintptr_t kStrSearch = 0x0061E594;

struct list_node {
  list_node* next;
  list_node* prev;
  void* data;
};
static_assert(sizeof(list_node) == 0x0C, "unexpected list_node size");

struct person_list {
  uintptr_t vtable;        // +0x00
  list_node* head;         // +0x04
  list_node* tail;         // +0x08
  int32_t count;           // +0x0C
  list_node* free_list;    // +0x10
  void* blocks;            // +0x14
  int32_t block_size;      // +0x18
  uintptr_t element_rtti;  // +0x1C
};
static_assert(sizeof(person_list) == 0x20, "unexpected person_list size");

struct list_desc {
  uintptr_t cols_ptr;
  int32_t col_count;
  uintptr_t title_ptr;
};
static_assert(sizeof(list_desc) == 0x0C, "unexpected list_desc size");

// Use unscoped enum so MSVC inline __asm always emits an immediate operand.
enum {
  ASM_FN_CANCEL_TARGET = static_cast<int32_t>(kFnCancelTarget),
};

volatile LONG g_applied = 0;
volatile LONG g_installing = 0;

// Persistent CPersonList holding officers chosen in the multi-select dialog.
// Nodes/blocks are allocated and freed strictly by the game's own CRT heap via
// kFnMultiSelect (0x00571A80) and kFnListRemoveAll (0x00415DD0).
person_list g_multi_search_list = {
    kVtableCPersonList,
    nullptr,
    nullptr,
    0,
    nullptr,
    nullptr,
    0x0A,
    kRttiCPersonData,
};
list_node* g_search_person_head = nullptr;

using remove_all_fn = void(__thiscall*)(person_list*);
using add_tail_fn = void(__thiscall*)(person_list*, void*);
using sort_fn = void(__thiscall*)(person_list*, int(__cdecl*)(void**), int32_t);
using contains_fn = int(__thiscall*)(const person_list*, void*);
using multi_select_fn = int(__cdecl*)(
    person_list* out_list, person_list* src_list, int32_t max_select,
    uint32_t ui_id, const void* desc, uint32_t p6, uint32_t p7);
using perform_fn = void(__thiscall*)(void*);
using get_force_fn = void*(__thiscall*)(void*);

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

bool verify_rel32_branch(uintptr_t site_va, uint8_t opcode, uintptr_t target) {
  if (!is_range_readable(site_va, 5)) {
    return false;
  }
  const auto* p = reinterpret_cast<const uint8_t*>(site_va);
  if (p[0] != opcode) {
    return false;
  }
  int32_t rel = 0;
  memcpy(&rel, p + 1, sizeof(rel));
  return (site_va + 5 + static_cast<uintptr_t>(rel)) == target;
}

bool verify_signature() {
  if (!verify_rel32_branch(kHookSearchSelectSite, 0xE8, kFnSingleSelect) ||
      !verify_rel32_branch(kHookSearchPerformSite, 0xE8, kFnPerformOrig) ||
      !verify_rel32_branch(kHookCancelStubSite, 0xE9, kFnCancelTarget)) {
    return false;
  }

  if (!is_range_readable(0x004ED748, 17) ||
      !is_range_readable(0x00487154, 10) ||
      !is_range_readable(kFnMultiSelect, 16) ||
      !is_range_readable(kFnSingleSelect, 16) ||
      !is_range_readable(kFnPerformOrig, 5) ||
      !is_range_readable(kFnCancelTarget, 16) ||
      !is_range_readable(kFnListRemoveAll, 16) ||
      !is_range_readable(kFnListAddTail, 16) ||
      !is_range_readable(kFnListSort, 16) ||
      !is_range_readable(kFnListContains, 16) ||
      !is_range_readable(kFnIsPlayerFlag, 7) ||
      !is_range_readable(kVtableCPersonList, 4) ||
      !is_range_readable(kRttiCPersonData, 4) ||
      !is_range_readable(kVtableSearchTask, 0x30) ||
      !is_range_readable(kDescSearch, sizeof(list_desc)) ||
      !is_range_readable(kDescSearchCols, 7) ||
      !is_range_readable(kStrSearch, 5)) {
    return false;
  }

  static constexpr uint8_t kSearchSelectCtx[17] = {
      0x68, 0x94, 0xE7, 0x66, 0x00,  // push 0x0066E794 (desc_search)
      0x68, 0x65, 0x1F, 0x00, 0x00,  // push 0x1F65
      0x53,                          // push ebx (src_list)
      0x57,                          // push edi (&dlg->selected_person)
      0xE8, 0xA7, 0x41, 0x08, 0x00,  // call 0x00571900
  };
  static constexpr uint8_t kSearchPerformCtx[10] = {
      0x8B, 0xCE,                    // mov ecx, esi
      0xE8, 0x45, 0xFC, 0xFF, 0xFF,  // call 0x00486DA0
      0x8B, 0x4E, 0x08,              // mov ecx, [esi+8]
  };
  static constexpr uint8_t kPerformOrig[5] = {0x8B, 0x01, 0xFF, 0x60, 0x2C};
  static constexpr uint8_t kIsPlayerFlag[7] = {
      0x8B, 0x41, 0x34, 0x83, 0xE0, 0x01, 0xC3,
  };
  static constexpr uint8_t kDescCols[7] = {
      0x1E, 0x16, 0x1B, 0x1C, 0x1D, 0xA2, 0x00,
  };
  // CP949 "search\0" (0xC5 0xBD 0xBB 0xF6 0x00)
  static constexpr uint8_t kStrSearchBytes[5] = {0xC5, 0xBD, 0xBB, 0xF6, 0x00};

  if (memcmp(reinterpret_cast<const void*>(0x004ED748), kSearchSelectCtx,
             sizeof(kSearchSelectCtx)) != 0 ||
      memcmp(reinterpret_cast<const void*>(0x00487154), kSearchPerformCtx,
             sizeof(kSearchPerformCtx)) != 0 ||
      memcmp(reinterpret_cast<const void*>(kFnPerformOrig), kPerformOrig,
             sizeof(kPerformOrig)) != 0 ||
      memcmp(reinterpret_cast<const void*>(kFnIsPlayerFlag), kIsPlayerFlag,
             sizeof(kIsPlayerFlag)) != 0 ||
      memcmp(reinterpret_cast<const void*>(kDescSearchCols), kDescCols,
             sizeof(kDescCols)) != 0 ||
      memcmp(reinterpret_cast<const void*>(kStrSearch), kStrSearchBytes,
             sizeof(kStrSearchBytes)) != 0) {
    return false;
  }

  const auto* desc = reinterpret_cast<const list_desc*>(kDescSearch);
  if (desc->cols_ptr != kDescSearchCols || desc->col_count != 6 ||
      desc->title_ptr != kStrSearch) {
    return false;
  }

  // Verify CPersonList::RemoveAll / AddTail / Sort / Contains / multi_select prologues.
  static constexpr uint8_t kRemoveAllSig[12] = {
      0x56, 0x8B, 0xF1, 0x8B, 0x46, 0x04, 0x57, 0x33, 0xFF, 0x3B, 0xC7, 0x74,
  };
  static constexpr uint8_t kAddTailSig[11] = {
      0x56, 0x8B, 0xF1, 0x8B, 0x46, 0x08, 0x6A, 0x00, 0x50, 0xE8, 0x22,
  };
  static constexpr uint8_t kMultiSelectSig[12] = {
      0x8B, 0x44, 0x24, 0x1C, 0x8B, 0x4C, 0x24, 0x18, 0x8B, 0x54, 0x24, 0x14,
  };
  static constexpr uint8_t kSortSig[12] = {
      0x51, 0x8B, 0x44, 0x24, 0x0C, 0x50, 0x8B, 0x44, 0x24, 0x0C, 0x8D, 0x54,
  };
  static constexpr uint8_t kContainsSig[12] = {
      0x8B, 0x44, 0x24, 0x04, 0x6A, 0x00, 0x50, 0xE8, 0xB4, 0x87, 0xF9, 0xFF,
  };
  static constexpr uint8_t kCancelTargetSig[12] = {
      0x56, 0x8B, 0xF1, 0xE8, 0x68, 0x3A, 0xF5, 0xFF, 0xC7, 0x86, 0x80, 0x06,
  };

  if (memcmp(reinterpret_cast<const void*>(kFnListRemoveAll), kRemoveAllSig,
             sizeof(kRemoveAllSig)) != 0 ||
      memcmp(reinterpret_cast<const void*>(kFnListAddTail), kAddTailSig,
             sizeof(kAddTailSig)) != 0 ||
      memcmp(reinterpret_cast<const void*>(kFnMultiSelect), kMultiSelectSig,
             sizeof(kMultiSelectSig)) != 0 ||
      memcmp(reinterpret_cast<const void*>(kFnListSort), kSortSig,
             sizeof(kSortSig)) != 0 ||
      memcmp(reinterpret_cast<const void*>(kFnListContains), kContainsSig,
             sizeof(kContainsSig)) != 0 ||
      memcmp(reinterpret_cast<const void*>(kFnCancelTarget), kCancelTargetSig,
             sizeof(kCancelTargetSig)) != 0) {
    return false;
  }

  // Verify CSearchTask vtable (+0x0C dispatcher, +0x2C execute).
  const auto* task_vt = reinterpret_cast<const uintptr_t*>(kVtableSearchTask);
  if (task_vt[0x0C / sizeof(uintptr_t)] != 0x004870C0 ||
      task_vt[0x2C / sizeof(uintptr_t)] != 0x00495300) {
    return false;
  }

  return true;
}

void __cdecl clear_search_person_list() {
  g_search_person_head = nullptr;
  if (g_multi_search_list.head != nullptr ||
      g_multi_search_list.blocks != nullptr ||
      g_multi_search_list.count != 0) {
    reinterpret_cast<remove_all_fn>(kFnListRemoveAll)(&g_multi_search_list);
  }
}

int __cdecl is_person_selected(void** person_ptr) {
  if (person_ptr == nullptr) {
    return 0;
  }
  return reinterpret_cast<contains_fn>(kFnListContains)(
      &g_multi_search_list, *person_ptr);
}

int __cdecl hook_search_select(void** out_person_ptr, person_list* src_list,
                               uint32_t ui_id, const void* desc, uint32_t p5,
                               uint32_t p6) {
  (void)p5;
  (void)p6;

  if (out_person_ptr == nullptr || src_list == nullptr ||
      src_list->count <= 0) {
    return 0;
  }

  // Float previously selected officers to the top using the game's stable
  // descending insertion sort so the original search sort order is preserved
  // among unselected candidates.
  if (g_multi_search_list.count > 0 && src_list->count > 1) {
    reinterpret_cast<sort_fn>(kFnListSort)(src_list, &is_person_selected, 0);
  }

  // KR search descriptor (0x0066E794) uses the exact same 6 columns as the
  // commercial descriptor (0x0066E728) and already has the "search" title.
  const int ret = reinterpret_cast<multi_select_fn>(kFnMultiSelect)(
      &g_multi_search_list, src_list, src_list->count, ui_id, desc, 1, 0);
  if (ret == 0) {
    return 0;
  }

  if (g_multi_search_list.head == nullptr ||
      g_multi_search_list.head->data == nullptr) {
    g_search_person_head = nullptr;
    return 0;
  }

  *out_person_ptr = g_multi_search_list.head->data;
  g_search_person_head = g_multi_search_list.head;
  return ret;
}

void call_perform_as_ai(void* task, void* person) {
  void* force = nullptr;
  auto** vtbl = *reinterpret_cast<void***>(person);
  if (vtbl != nullptr) {
    auto get_force = reinterpret_cast<get_force_fn>(vtbl[0x34 / sizeof(void*)]);
    if (get_force != nullptr) {
      force = get_force(person);
    }
  }

  auto perform = reinterpret_cast<perform_fn>(kFnPerformOrig);
  if (force == nullptr) {
    perform(task);
    return;
  }

  uint8_t* const flags = reinterpret_cast<uint8_t*>(force) + 0x34;
  const uint8_t orig_bit0 = *flags & 0x01;
  *flags &= 0xFE;
  __try {
    perform(task);
  } __finally {
    *flags = static_cast<uint8_t>((*flags & 0xFE) | orig_bit0);
  }
}

void __fastcall hook_search_perform(void* task) {
  auto perform = reinterpret_cast<perform_fn>(kFnPerformOrig);
  list_node* const first = g_search_person_head;
  if (first == nullptr) {
    perform(task);
    return;
  }

  // Only execute the multi-search loop for CSearchTask instances; clear any
  // stale selection before forwarding unrelated tasks.
  if (task == nullptr ||
      *reinterpret_cast<const uintptr_t*>(task) != kVtableSearchTask) {
    clear_search_person_list();
    perform(task);
    return;
  }

  // Snapshot selected officers and clear the persistent list up front so
  // re-entrancy or a nested cancel cannot invalidate nodes mid-iteration.
  std::vector<void*> persons;
  for (list_node* node = first; node != nullptr; node = node->next) {
    if (node->data != nullptr) {
      persons.push_back(node->data);
    }
  }
  clear_search_person_list();

  if (persons.empty()) {
    perform(task);
    return;
  }

  auto* const active_list =
      reinterpret_cast<person_list*>(kGlobalActivePersonList);
  auto remove_all = reinterpret_cast<remove_all_fn>(kFnListRemoveAll);
  auto add_tail = reinterpret_cast<add_tail_fn>(kFnListAddTail);

  for (size_t i = 0; i < persons.size(); ++i) {
    remove_all(active_list);
    add_tail(active_list, persons[i]);
    if (i == 0) {
      perform(task);
    } else {
      call_perform_as_ai(task, persons[i]);
    }
  }
}

__declspec(naked) void tr_search_cancel() {
  __asm {
    push ecx
    call clear_search_person_list
    pop ecx
    mov eax, ASM_FN_CANCEL_TARGET
    jmp eax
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

  uint8_t orig_select[5];
  uint8_t orig_perform[5];
  uint8_t orig_cancel[5];
  memcpy(orig_select, reinterpret_cast<const void*>(kHookSearchSelectSite),
         sizeof(orig_select));
  memcpy(orig_perform, reinterpret_cast<const void*>(kHookSearchPerformSite),
         sizeof(orig_perform));
  memcpy(orig_cancel, reinterpret_cast<const void*>(kHookCancelStubSite),
         sizeof(orig_cancel));

  if (!code_patcher::write_call(kHookSearchSelectSite, &hook_search_select)) {
    return false;
  }
  if (!code_patcher::write_call(kHookSearchPerformSite, &hook_search_perform)) {
    code_patcher::write_bytes(kHookSearchSelectSite, orig_select,
                              sizeof(orig_select));
    return false;
  }
  if (!code_patcher::write_jmp(kHookCancelStubSite, &tr_search_cancel)) {
    code_patcher::write_bytes(kHookSearchPerformSite, orig_perform,
                              sizeof(orig_perform));
    code_patcher::write_bytes(kHookSearchSelectSite, orig_select,
                              sizeof(orig_select));
    return false;
  }

  InterlockedExchange(&g_applied, 1);
  return true;
}

bool is_applied() {
  return InterlockedCompareExchange(&g_applied, 0, 0) != 0;
}

}  // namespace multi_search
