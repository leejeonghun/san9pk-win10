// Copyright 2026 jeonghun

#include "multi_search_patch.h"
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <vector>
#include "code_patcher.h"

namespace multi_search {
namespace {

// Verified Korean San9PK PK v1.0.1.0 addresses (pre_init == at_window for all
// code/.rdata/descriptor sites; 0x00F6ACC4 is initialized by .CRT$XCU).
constexpr uintptr_t kHookSearchSelectSite = 0x004ED754;  // call 0x00571900

constexpr uintptr_t kVtableCPersonList = 0x00608C94;
constexpr uintptr_t kRttiCPersonData = 0x006080F0;
constexpr uintptr_t kVtableSearchTask = 0x0060A530;
constexpr uintptr_t kGlobalActivePersonList = 0x00F6ACC4;

// Unique vtable slots (.rdata) - no shared dispatchers or cancel stubs hooked.
constexpr uintptr_t kVtblSlotSearchCommand = 0x0060BFC8;  // +0x28: CreateTask
constexpr uintptr_t kVtblSlotSearchTaskDtor =
    kVtableSearchTask;  // +0x00: deleting dtor
constexpr uintptr_t kVtblSlotSearchTaskExecute =
    kVtableSearchTask + 0x2C;  // +0x2C: Execute

constexpr uintptr_t kFnSearchCommand = 0x004C8050;
constexpr uintptr_t kFnSearchTaskDtor = 0x00495800;
constexpr uintptr_t kFnSearchTaskExecute = 0x00495300;
constexpr uintptr_t kFnFindFreeUnit = 0x00454800;
constexpr uintptr_t kFnSingleSelect = 0x00571900;
constexpr uintptr_t kFnMultiSelect = 0x00571A80;
constexpr uintptr_t kFnListRemoveAll = 0x00415DD0;
constexpr uintptr_t kFnListAddTail = 0x0046DAF0;
constexpr uintptr_t kFnListSort = 0x004709B0;
constexpr uintptr_t kFnIsPlayerFlag = 0x00440EB0;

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

using remove_all_fn = void(__thiscall*)(person_list*);
using add_tail_fn = void(__thiscall*)(person_list*, void*);
using sort_fn = void(__thiscall*)(person_list*, int(__cdecl*)(void**), int32_t);
using multi_select_fn = int(__cdecl*)(
    person_list* out_list, person_list* src_list, int32_t max_select,
    uint32_t ui_id, const void* desc, uint32_t p6, uint32_t p7);
using search_command_fn = void*(__thiscall*)(void*);
using task_dtor_fn = void*(__thiscall*)(void*, uint32_t);
using task_execute_fn = void(__thiscall*)(void*);
using find_free_unit_fn = void*(__cdecl*)();
using get_force_fn = void*(__thiscall*)(void*);

struct scoped_person_list {
  person_list list = {
      kVtableCPersonList,
      nullptr,
      nullptr,
      0,
      nullptr,
      nullptr,
      0x0A,
      kRttiCPersonData,
  };

  ~scoped_person_list() {
    if (list.head != nullptr || list.blocks != nullptr || list.count != 0) {
      reinterpret_cast<remove_all_fn>(kFnListRemoveAll)(&list);
    }
  }
};

volatile LONG g_applied = 0;
volatile LONG g_installing = 0;

// Selected officers are stored strictly in DLL memory; any game-heap
// CPersonList exists only for the duration of hook_search_select().
std::vector<void*> g_selected_persons;
void* g_pending_task = nullptr;

void clear_selection() {
  g_selected_persons.clear();
  g_pending_task = nullptr;
}

bool verify_rel32_branch(uintptr_t site_va, uint8_t opcode, uintptr_t target) {
  if (!code_patcher::is_range_readable(site_va, 5)) {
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
  if (!verify_rel32_branch(kHookSearchSelectSite, 0xE8, kFnSingleSelect)) {
    return false;
  }

  if (!code_patcher::is_range_readable(0x004ED748, 17) ||
      !code_patcher::is_range_readable(kVtblSlotSearchCommand, sizeof(uintptr_t)) ||
      !code_patcher::is_range_readable(kVtableSearchTask, 0x30) ||
      !code_patcher::is_range_readable(kFnSearchCommand, 16) ||
      !code_patcher::is_range_readable(kFnSearchTaskDtor, 16) ||
      !code_patcher::is_range_readable(kFnSearchTaskExecute, 16) ||
      !code_patcher::is_range_readable(kFnFindFreeUnit, 16) ||
      !code_patcher::is_range_readable(kFnMultiSelect, 12) ||
      !code_patcher::is_range_readable(kFnSingleSelect, 16) ||
      !code_patcher::is_range_readable(kFnListRemoveAll, 12) ||
      !code_patcher::is_range_readable(kFnListAddTail, 11) ||
      !code_patcher::is_range_readable(kFnListSort, 12) ||
      !code_patcher::is_range_readable(kFnIsPlayerFlag, 7) ||
      !code_patcher::is_range_readable(kVtableCPersonList, 4) ||
      !code_patcher::is_range_readable(kRttiCPersonData, 4) ||
      !code_patcher::is_range_readable(kDescSearch, sizeof(list_desc)) ||
      !code_patcher::is_range_readable(kDescSearchCols, 7) ||
      !code_patcher::is_range_readable(kStrSearch, 5)) {
    return false;
  }

  if (*reinterpret_cast<const uintptr_t*>(kVtblSlotSearchCommand) !=
          kFnSearchCommand ||
      *reinterpret_cast<const uintptr_t*>(kVtblSlotSearchTaskDtor) !=
          kFnSearchTaskDtor ||
      *reinterpret_cast<const uintptr_t*>(kVtblSlotSearchTaskExecute) !=
          kFnSearchTaskExecute) {
    return false;
  }

  // Verify CSearchTask vtable dispatcher slot (+0x0C) as well.
  const auto* task_vt = reinterpret_cast<const uintptr_t*>(kVtableSearchTask);
  if (task_vt[0x0C / sizeof(uintptr_t)] != 0x004870C0) {
    return false;
  }

  static constexpr uint8_t kSearchSelectCtx[17] = {
      0x68, 0x94, 0xE7, 0x66, 0x00,  // push 0x0066E794 (desc_search)
      0x68, 0x65, 0x1F, 0x00, 0x00,  // push 0x1F65
      0x53,                          // push ebx (src_list)
      0x57,                          // push edi (&dlg->selected_person)
      0xE8, 0xA7, 0x41, 0x08, 0x00,  // call 0x00571900
  };
  static constexpr uint8_t kSearchCommandSig[16] = {
      0x6A, 0xFF, 0x68, 0xE9, 0xC0, 0x5E, 0x00, 0x64,
      0xA1, 0x00, 0x00, 0x00, 0x00, 0x50, 0x64, 0x89,
  };
  static constexpr uint8_t kSearchTaskDtorSig[16] = {
      0x56, 0x8B, 0xF1, 0xE8, 0x38, 0xFA, 0xFF, 0xFF,
      0xF6, 0x44, 0x24, 0x08, 0x01, 0x74, 0x09, 0x56,
  };
  static constexpr uint8_t kSearchTaskExecuteSig[16] = {
      0x64, 0xA1, 0x00, 0x00, 0x00, 0x00, 0x6A, 0xFF,
      0x68, 0x88, 0x82, 0x5E, 0x00, 0x50, 0x64, 0x89,
  };
  static constexpr uint8_t kFindFreeUnitSig[16] = {
      0x56, 0x57, 0xBF, 0xC8, 0xEA, 0xED, 0x00, 0x33,
      0xF6, 0x8D, 0xA4, 0x24, 0x00, 0x00, 0x00, 0x00,
  };
  static constexpr uint8_t kIsPlayerFlag[7] = {
      0x8B, 0x41, 0x34, 0x83, 0xE0, 0x01, 0xC3,
  };
  static constexpr uint8_t kDescCols[7] = {
      0x1E, 0x16, 0x1B, 0x1C, 0x1D, 0xA2, 0x00,
  };
  // CP949 "search\0" (0xC5 0xBD 0xBB 0xF6 0x00)
  static constexpr uint8_t kStrSearchBytes[5] = {0xC5, 0xBD, 0xBB, 0xF6, 0x00};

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

  if (memcmp(reinterpret_cast<const void*>(0x004ED748), kSearchSelectCtx,
             sizeof(kSearchSelectCtx)) != 0 ||
      memcmp(reinterpret_cast<const void*>(kFnSearchCommand), kSearchCommandSig,
             sizeof(kSearchCommandSig)) != 0 ||
      memcmp(reinterpret_cast<const void*>(kFnSearchTaskDtor),
             kSearchTaskDtorSig, sizeof(kSearchTaskDtorSig)) != 0 ||
      memcmp(reinterpret_cast<const void*>(kFnSearchTaskExecute),
             kSearchTaskExecuteSig, sizeof(kSearchTaskExecuteSig)) != 0 ||
      memcmp(reinterpret_cast<const void*>(kFnFindFreeUnit), kFindFreeUnitSig,
             sizeof(kFindFreeUnitSig)) != 0 ||
      memcmp(reinterpret_cast<const void*>(kFnIsPlayerFlag), kIsPlayerFlag,
             sizeof(kIsPlayerFlag)) != 0 ||
      memcmp(reinterpret_cast<const void*>(kDescSearchCols), kDescCols,
             sizeof(kDescCols)) != 0 ||
      memcmp(reinterpret_cast<const void*>(kStrSearch), kStrSearchBytes,
             sizeof(kStrSearchBytes)) != 0 ||
      memcmp(reinterpret_cast<const void*>(kFnListRemoveAll), kRemoveAllSig,
             sizeof(kRemoveAllSig)) != 0 ||
      memcmp(reinterpret_cast<const void*>(kFnListAddTail), kAddTailSig,
             sizeof(kAddTailSig)) != 0 ||
      memcmp(reinterpret_cast<const void*>(kFnMultiSelect), kMultiSelectSig,
             sizeof(kMultiSelectSig)) != 0 ||
      memcmp(reinterpret_cast<const void*>(kFnListSort), kSortSig,
             sizeof(kSortSig)) != 0) {
    return false;
  }

  const auto* desc = reinterpret_cast<const list_desc*>(kDescSearch);
  if (desc->cols_ptr != kDescSearchCols || desc->col_count != 6 ||
      desc->title_ptr != kStrSearch) {
    return false;
  }

  return true;
}

int __cdecl is_person_selected(void** person_ptr) {
  if (person_ptr == nullptr || *person_ptr == nullptr) {
    return 0;
  }
  return std::find(g_selected_persons.begin(), g_selected_persons.end(),
                   *person_ptr) != g_selected_persons.end()
             ? 1
             : 0;
}

void sync_selected_from_list(const person_list& list) {
  g_selected_persons.clear();
  for (list_node* node = list.head; node != nullptr; node = node->next) {
    if (node->data != nullptr) {
      g_selected_persons.push_back(node->data);
    }
  }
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
  scoped_person_list tmp;
  auto add_tail = reinterpret_cast<add_tail_fn>(kFnListAddTail);
  if (!g_selected_persons.empty()) {
    if (src_list->count > 1) {
      reinterpret_cast<sort_fn>(kFnListSort)(src_list, &is_person_selected, 0);
    }
    for (void* person : g_selected_persons) {
      add_tail(&tmp.list, person);
    }
  }

  // KR search descriptor (0x0066E794) uses the exact same 6 columns as the
  // commercial descriptor (0x0066E728) and already has the "search" title.
  // All 16 native callers of kFnMultiSelect pass p6 = 1 (single-select passes 0, 0).
  const int ret = reinterpret_cast<multi_select_fn>(kFnMultiSelect)(
      &tmp.list, src_list, src_list->count, ui_id, desc, 1, 0);
  if (ret == 0) {
    return 0;
  }

  // On OK with zero items checked, 0x00571A80 empties out_list yet still
  // returns 1; mirror that so g_selected_persons is cleared as well.
  sync_selected_from_list(tmp.list);
  if (g_selected_persons.empty()) {
    return 0;
  }

  *out_person_ptr = g_selected_persons[0];
  return ret;
}

void* __fastcall hook_search_command(void* cmd, void* /*edx*/) {
  clear_selection();

  void* const task =
      reinterpret_cast<search_command_fn>(kFnSearchCommand)(cmd);
  if (task == nullptr || g_selected_persons.size() <= 1) {
    clear_selection();
    return task;
  }

  g_pending_task = task;
  return task;
}

void* __fastcall hook_search_task_dtor(void* task, void* /*edx*/,
                                       uint32_t flags) {
  if (task != nullptr && task == g_pending_task) {
    clear_selection();
  }
  return reinterpret_cast<task_dtor_fn>(kFnSearchTaskDtor)(task, flags);
}

void call_execute_as_ai(void* task, void* person) {
  void* force = nullptr;
  auto** vtbl = *reinterpret_cast<void***>(person);
  if (vtbl != nullptr) {
    auto get_force = reinterpret_cast<get_force_fn>(vtbl[0x34 / sizeof(void*)]);
    if (get_force != nullptr) {
      force = get_force(person);
    }
  }

  // Call the original CSearchTask::Execute directly (never 0x00486DA0, which
  // dispatches through the patched vtable slot and would recurse infinitely).
  auto execute = reinterpret_cast<task_execute_fn>(kFnSearchTaskExecute);
  if (force == nullptr) {
    execute(task);
    return;
  }

  uint8_t* const flags = reinterpret_cast<uint8_t*>(force) + 0x34;
  const uint8_t orig_bit0 = *flags & 0x01;
  *flags &= 0xFE;
  __try {
    execute(task);
  } __finally {
    *flags = static_cast<uint8_t>((*flags & 0xFE) | orig_bit0);
  }
}

void __fastcall hook_search_task_execute(void* task, void* /*edx*/) {
  auto execute = reinterpret_cast<task_execute_fn>(kFnSearchTaskExecute);
  if (task == nullptr || task != g_pending_task ||
      g_selected_persons.size() <= 1) {
    execute(task);
    return;
  }

  // Claim and clear state up front so re-entrancy cannot re-run this selection.
  std::vector<void*> persons;
  persons.swap(g_selected_persons);
  clear_selection();

  auto* const active_list =
      reinterpret_cast<person_list*>(kGlobalActivePersonList);
  // CSearchTask's constructor populates active_list with the task's primary
  // officer; bail out if the active officer no longer matches.
  if (active_list->head == nullptr || active_list->head->data != persons[0]) {
    execute(task);
    return;
  }

  auto remove_all = reinterpret_cast<remove_all_fn>(kFnListRemoveAll);
  auto add_tail = reinterpret_cast<add_tail_fn>(kFnListAddTail);
  auto find_free_unit = reinterpret_cast<find_free_unit_fn>(kFnFindFreeUnit);

  size_t dispatched = 0;
  for (size_t i = 0; i < persons.size(); ++i) {
    // 0x004873F0 calls 0x00466990 without checking if the 850-unit pool is full.
    if (find_free_unit() == nullptr) {
      break;
    }
    remove_all(active_list);
    add_tail(active_list, persons[i]);
    if (i == 0) {
      execute(task);
    } else {
      call_execute_as_ai(task, persons[i]);
    }
    ++dispatched;
  }

  if (dispatched > 1) {
    remove_all(active_list);
    add_tail(active_list, persons[0]);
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

  patch_txn txn;
  if (!txn.write_call(kHookSearchSelectSite, &hook_search_select) ||
      !txn.write_i32(kVtblSlotSearchCommand,
                     static_cast<int32_t>(
                         reinterpret_cast<uintptr_t>(&hook_search_command))) ||
      !txn.write_i32(kVtblSlotSearchTaskDtor,
                     static_cast<int32_t>(
                         reinterpret_cast<uintptr_t>(&hook_search_task_dtor))) ||
      !txn.write_i32(
          kVtblSlotSearchTaskExecute,
          static_cast<int32_t>(
              reinterpret_cast<uintptr_t>(&hook_search_task_execute)))) {
    return false;
  }
  txn.commit();

  InterlockedExchange(&g_applied, 1);
  return true;
}

bool is_applied() {
  return InterlockedCompareExchange(&g_applied, 0, 0) != 0;
}

}  // namespace multi_search
