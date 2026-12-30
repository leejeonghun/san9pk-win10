// Copyright 2026 jeonghun

#include "multi_search_patch.h"
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>
#include "code_patcher.h"

namespace multi_search {
namespace {

// Verified Korean San9PK PK v1.0.1.0 addresses (pre_init == at_window for all
// code/.rdata/descriptor sites; 0x00F6ACC4 is initialized by .CRT$XCU).
constexpr uintptr_t kHookSearchSelectSite = 0x004ED754;  // call 0x00571900
constexpr uintptr_t kHookSearchTemplateImm =
    0x004ECBC9;  // push 0x0065E4A8 operand inside COrderTansakuDlg::ctor

constexpr uintptr_t kVtableCPersonList = 0x00608C94;
constexpr uintptr_t kRttiCPersonData = 0x006080F0;
constexpr uintptr_t kRttiCChiikiBuildingData = 0x00607270;
constexpr uintptr_t kVtableSearchTask = 0x0060A530;
constexpr uintptr_t kVtableSearchDlg = 0x0060F0F8;
constexpr uintptr_t kGlobalActivePersonList = 0x00F6ACC4;

// Unique vtable slots (.rdata) - no shared dispatchers or cancel stubs hooked.
constexpr uintptr_t kVtblSlotSearchCommand = 0x0060BFC8;  // +0x28: CreateTask
constexpr uintptr_t kVtblSlotSearchTaskDtor =
    kVtableSearchTask;  // +0x00: deleting dtor
constexpr uintptr_t kVtblSlotSearchTaskExecute =
    kVtableSearchTask + 0x2C;  // +0x2C: Execute
constexpr uintptr_t kVtblSlotSearchDlgOnCmd =
    kVtableSearchDlg + 0x28;  // +0x28: OnCmd
constexpr uintptr_t kVtblSlotSearchDlgGetCtrl =
    kVtableSearchDlg + 0xB4;  // +0xB4: GetCtrl
constexpr uintptr_t kVtblSlotSearchDlgOnInit =
    kVtableSearchDlg + 0xE8;  // +0xE8: OnInit
constexpr uintptr_t kVtblSlotSearchDlgUpdate =
    kVtableSearchDlg + 0xEC;  // +0xEC: Update

constexpr uintptr_t kFnSearchCommand = 0x004C8050;
constexpr uintptr_t kFnSearchTaskDtor = 0x00495800;
constexpr uintptr_t kFnSearchTaskExecute = 0x00495300;
constexpr uintptr_t kFnSearchDlgOnCmd = 0x004ED650;
constexpr uintptr_t kFnSearchDlgGetCtrl = 0x004EC9B0;
constexpr uintptr_t kFnSearchDlgOnInit = 0x004ECE60;
constexpr uintptr_t kFnSearchDlgUpdate = 0x004ED050;
constexpr uintptr_t kFnFindFreeUnit = 0x00454800;
constexpr uintptr_t kFnSingleSelect = 0x00571900;
constexpr uintptr_t kFnMultiSelect = 0x00571A80;
constexpr uintptr_t kFnListRemoveAll = 0x00415DD0;
constexpr uintptr_t kFnListAddTail = 0x0046DAF0;
constexpr uintptr_t kFnListSort = 0x004709B0;
constexpr uintptr_t kFnIsPlayerFlag = 0x00440EB0;

// UI control / dialog helper functions (verified against kr_dump).
constexpr uintptr_t kFnGridCtor = 0x00423CD0;
constexpr uintptr_t kFnGridDtor = 0x00423D50;
constexpr uintptr_t kFnGridSetRowsCols = 0x00424050;
constexpr uintptr_t kFnGridSetColAlign = 0x00423FC0;
constexpr uintptr_t kFnGridSetColWidth = 0x00423F80;
constexpr uintptr_t kFnGridSetColHeader = 0x00423EA0;
constexpr uintptr_t kFnGridSetCell = 0x00423F40;
constexpr uintptr_t kFnGridClear = 0x00423FE0;
constexpr uintptr_t kFnPageBtnCtor = 0x004FCCB0;
constexpr uintptr_t kFnPageBtnDtor = 0x004FC620;
constexpr uintptr_t kFnLabelCtor = 0x0041C9E0;
constexpr uintptr_t kFnLabelDtor = 0x0041CA40;
constexpr uintptr_t kFnLabelSetWidth = 0x0041DB40;
constexpr uintptr_t kFnLabelSetText = 0x004278B0;
constexpr uintptr_t kFnStaticCtor = 0x004CE9D0;
constexpr uintptr_t kFnStaticDtor = 0x004CE9F0;
constexpr uintptr_t kFnStaticSetText = 0x00423C40;
constexpr uintptr_t kFnBtnSetText = 0x00427E70;
constexpr uintptr_t kFnBtnSetFont = 0x00427F80;
constexpr uintptr_t kFnPortraitSetPerson = 0x0041E1B0;
constexpr uintptr_t kFnDlgEnableCtrl = 0x005B9150;
constexpr uintptr_t kFnDlgGetOriginCity = 0x004E1BB0;
constexpr uintptr_t kFnBuildingGetName = 0x00437400;
constexpr uintptr_t kFnPersonGetName = 0x0044D0A0;
constexpr uintptr_t kFnObjGetPos = 0x0044C310;
constexpr uintptr_t kFnCalcSearchDays = 0x0044B880;
constexpr uintptr_t kFnObjIsValid = 0x00405810;
constexpr uintptr_t kFnRttiCast = 0x005E03C0;
constexpr uintptr_t kFnRedrawGuardCtor = 0x0040FB70;
constexpr uintptr_t kFnRedrawGuardDtor = 0x004CCC10;

// Game-owned template / string / style data.
constexpr uintptr_t kSearchDlgTemplateOrig = 0x0065E4A8;
constexpr uintptr_t kSearchDlgClassName = 0x0060F0E0;  // "COrderTansakuDlg"
constexpr uintptr_t kBtnFontDesc = 0x006058C4;
constexpr uintptr_t kPtrStrPerson = 0x0066C610;
constexpr uintptr_t kPtrStrExecPerson = 0x0066C614;
constexpr uintptr_t kPtrStrTargetRegion = 0x0066C670;
constexpr uintptr_t kPtrStrOriginFacilityFmt = 0x0066C8B0;
constexpr uintptr_t kPtrStrDaysFmt = 0x0066C8B8;
constexpr uintptr_t kPtrStrDaysEmpty = 0x0066C8BC;
constexpr uintptr_t kPtrStrPolitics = 0x0066C9D8;
constexpr uintptr_t kPtrStrParenOpen = 0x0066D010;
constexpr uintptr_t kPtrStrParenClose = 0x0066D014;
constexpr uintptr_t kPtrStrPersonCountFmt = 0x0066D530;
constexpr uintptr_t kStrPageFmt = 0x0060D3D0;       // "%d/%d"
constexpr uintptr_t kStrStatFmt = 0x0060C92C;       // "%3d"
constexpr uintptr_t kStrTargetJoinFmt = 0x00608178;  // "%s%s%s%s"

// Control IDs used by the customized search dialog template.
constexpr uint32_t kCtrlBtnTarget = 0x03E8;
constexpr uint32_t kCtrlBtnPerson = 0x03E9;
constexpr uint32_t kCtrlBtnPrevPage = 0x03EA;
constexpr uint32_t kCtrlBtnNextPage = 0x03EB;
constexpr uint32_t kCtrlLblTitle = 0x044C;
constexpr uint32_t kCtrlLblDays = 0x044D;
constexpr uint32_t kCtrlLblTarget = 0x044F;
constexpr uint32_t kCtrlLblPage = 0x0451;
constexpr uint32_t kCtrlLblCountTitle = 0x0452;
constexpr uint32_t kCtrlLblCount = 0x0453;
constexpr uint32_t kCtrlPortrait = 0x0898;
constexpr uint32_t kCtrlPersonGrid = 0x0A00;
constexpr uint32_t kCtrlHLine = 0x0A28;
constexpr uint32_t kCtrlBtnExecute = 0x0BB9;

// Embedded control offsets inside COrderTansakuDlg (0x12DC bytes).
constexpr size_t kDlgOffPersonCandidates = 0x6B4;
constexpr size_t kDlgOffTargetCandidates = 0x6D4;
constexpr size_t kDlgOffLblTitle = 0x6F4;
constexpr size_t kDlgOffLblDays = 0x7F4;
constexpr size_t kDlgOffLblTarget = 0x8B8;
constexpr size_t kDlgOffBtnTarget = 0xA40;
constexpr size_t kDlgOffBtnPerson = 0xB54;
constexpr size_t kDlgOffPortrait = 0xC68;
constexpr size_t kDlgOffSelectedPerson = 0xED4;
constexpr size_t kDlgOffSelectedTarget = 0xED8;

constexpr int32_t kPersonsPerPage = 5;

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

struct dlg_ctrl_desc {
  uint32_t type;
  uint32_t id;
  int32_t x;
  int32_t y;
  uint32_t size;  // (height << 16) | width
  uint32_t f5;
  uint32_t f6;
  uint32_t f7;
};
static_assert(sizeof(dlg_ctrl_desc) == 0x20, "unexpected dlg_ctrl_desc size");

struct dlg_template {
  uint32_t id;
  uintptr_t class_name;
  uint32_t flags;
  uint32_t reserved;
  uint32_t ctrl_count;
  dlg_ctrl_desc* ctrls;
  int32_t left;
  int32_t top;
  int32_t right;
  int32_t bottom;
};
static_assert(sizeof(dlg_template) == 0x28, "unexpected dlg_template size");

// Move-dialog layout widened from 416x272 to 464x272 so the 3-column grid
// (name | politics | portrait) and pagination bar fit without overlap.
// Must reside in writable .data (like the game's 0x0065E388/0x0065E4A8):
// 0x005B8390, 0x005B9150, etc. mutate ctrl_desc::f5 (+0x14/+0x16) in place.
dlg_ctrl_desc g_search_dlg_ctrls[] = {
    {0x00410400, kCtrlLblTitle,      0,   0, 0x00200100, 0, 0xFFFFFFFF, 0},
    {0x00450400, kCtrlLblDays,     256,   0, 0x002000C8, 0, 0xFFFFFFFF, 0},
    {0x00440400, kCtrlLblTarget,   104,  48, 0x00200160, 0, 0xFFFFFFFF, 0},
    {0x00440400, kCtrlLblPage,     160, 244, 0x00180038, 0, 0xFFFFFFFF, 0},
    {0x00210400, kCtrlLblCountTitle, 288, 244, 0x00180030, 0, 0xFFFFFFFF, 0},
    {0x00440400, kCtrlLblCount,    344, 244, 0x00180038, 0, 0xFFFFFFFF, 0},
    {0x00460400, kCtrlHLine,         0,  40, 0x000001D0, 0, 0xFFFFFFFF, 0},
    {0x001A8400, kCtrlBtnTarget,     0,  48, 0x00280068, 0, 0xFFFFFFFF, 0},
    {0x001A8400, kCtrlBtnPerson,     0,  88, 0x00280068, 0, 0xFFFFFFFF, 0},
    {0x00478400, kCtrlBtnPrevPage, 104, 240, 0x00000000, 0, 0xFFFFFFFF, 0},
    {0x00488400, kCtrlBtnNextPage, 220, 240, 0x00000000, 0, 0xFFFFFFFF, 0},
    {0x00270400, kCtrlPersonGrid,  104,  88, 0x00900168, 0, 0xFFFFFFFF, 0},
    {0x00150400, kCtrlPortrait,    256,  96, 0x00000000, 0, 0xFFFFFFFF, 0},
};

dlg_template g_search_dlg_template = {
    0x000000E0,
    kSearchDlgClassName,
    0x80000000,
    0,
    static_cast<uint32_t>(sizeof(g_search_dlg_ctrls) /
                          sizeof(g_search_dlg_ctrls[0])),
    g_search_dlg_ctrls,
    280,
    248,
    744,
    520,
};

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
using dlg_on_cmd_fn = uint32_t(__thiscall*)(void*, uint32_t, uint32_t);
using dlg_get_ctrl_fn = void*(__thiscall*)(void*, uint32_t);
using obj_ctor_dtor_fn = void(__thiscall*)(void*);
using grid_set_rows_cols_fn = void(__thiscall*)(void*, int32_t, int32_t);
using grid_set_col_int_fn = void(__thiscall*)(void*, int32_t, int32_t);
using grid_set_col_header_fn = void(__thiscall*)(void*, int32_t, const char*);
using grid_set_cell_fn = void(__thiscall*)(void*, int32_t, int32_t, const char*);
using label_set_width_fn = void(__thiscall*)(void*, int32_t);
using label_set_text_fn = void(__thiscall*)(void*, const char*, int32_t);
using static_set_text_fn = void(__thiscall*)(void*, const char*);
using btn_set_text_fn = void(__thiscall*)(void*, const char*, int32_t, int32_t,
                                          uint32_t);
using btn_set_font_fn = void(__thiscall*)(void*, uintptr_t);
using portrait_set_person_fn = void(__thiscall*)(void*, void*);
using dlg_enable_ctrl_fn = void(__thiscall*)(void*, uint32_t, int32_t);
using dlg_get_origin_city_fn = void*(__thiscall*)(void*, void*);
using get_name_fn = const char*(__thiscall*)(void*);
using obj_get_pos_fn = void(__thiscall*)(void*, uint32_t*);
using calc_days_fn = int32_t(__cdecl*)(const uint32_t*, const uint32_t*);
using obj_is_valid_fn = int32_t(__cdecl*)(const void*);
using rtti_cast_fn = void*(__thiscall*)(void*, uintptr_t);
using redraw_guard_ctor_fn = void*(__thiscall*)(void*, void*);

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

struct search_ui_controls {
  alignas(8) uint8_t grid[0xC0];
  alignas(8) uint8_t prev_btn[0x40];
  alignas(8) uint8_t next_btn[0x40];
  alignas(8) uint8_t page_label[0xC4];
  alignas(8) uint8_t count_title[0x68];
  alignas(8) uint8_t count_label[0xC4];
  void* dlg = nullptr;
  int32_t page = 0;
  search_ui_controls* prev = nullptr;

  search_ui_controls();
  ~search_ui_controls();
};

struct scoped_redraw_guard {
  void* dlg = nullptr;

  explicit scoped_redraw_guard(void* target) {
    reinterpret_cast<redraw_guard_ctor_fn>(kFnRedrawGuardCtor)(&dlg, target);
  }

  ~scoped_redraw_guard() {
    reinterpret_cast<obj_ctor_dtor_fn>(kFnRedrawGuardDtor)(&dlg);
  }
};

volatile LONG g_applied = 0;
volatile LONG g_installing = 0;

// Selected officers are stored strictly in DLL memory; any game-heap
// CPersonList exists only for the duration of hook_search_select().
std::vector<void*> g_selected_persons;
void* g_pending_task = nullptr;
search_ui_controls* g_active_ui = nullptr;

search_ui_controls::search_ui_controls() {
  reinterpret_cast<obj_ctor_dtor_fn>(kFnGridCtor)(grid);
  reinterpret_cast<obj_ctor_dtor_fn>(kFnPageBtnCtor)(prev_btn);
  reinterpret_cast<obj_ctor_dtor_fn>(kFnPageBtnCtor)(next_btn);
  reinterpret_cast<obj_ctor_dtor_fn>(kFnLabelCtor)(page_label);
  reinterpret_cast<obj_ctor_dtor_fn>(kFnStaticCtor)(count_title);
  reinterpret_cast<obj_ctor_dtor_fn>(kFnLabelCtor)(count_label);
  prev = g_active_ui;
  g_active_ui = this;
}

search_ui_controls::~search_ui_controls() {
  g_active_ui = prev;
  reinterpret_cast<obj_ctor_dtor_fn>(kFnLabelDtor)(count_label);
  reinterpret_cast<obj_ctor_dtor_fn>(kFnStaticDtor)(count_title);
  reinterpret_cast<obj_ctor_dtor_fn>(kFnLabelDtor)(page_label);
  reinterpret_cast<obj_ctor_dtor_fn>(kFnPageBtnDtor)(next_btn);
  reinterpret_cast<obj_ctor_dtor_fn>(kFnPageBtnDtor)(prev_btn);
  reinterpret_cast<obj_ctor_dtor_fn>(kFnGridDtor)(grid);
}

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
      !code_patcher::is_range_readable(0x004ECBC8, 5) ||
      !code_patcher::is_range_readable(kVtblSlotSearchCommand, sizeof(uintptr_t)) ||
      !code_patcher::is_range_readable(kVtableSearchTask, 0x30) ||
      !code_patcher::is_range_readable(kVtableSearchDlg, 0xF0) ||
      !code_patcher::is_range_readable(kFnSearchCommand, 16) ||
      !code_patcher::is_range_readable(kFnSearchTaskDtor, 16) ||
      !code_patcher::is_range_readable(kFnSearchTaskExecute, 16) ||
      !code_patcher::is_range_readable(kFnSearchDlgGetCtrl, 12) ||
      !code_patcher::is_range_readable(kFnSearchDlgOnCmd, 12) ||
      !code_patcher::is_range_readable(kFnSearchDlgOnInit, 12) ||
      !code_patcher::is_range_readable(kFnSearchDlgUpdate, 12) ||
      !code_patcher::is_range_readable(kFnFindFreeUnit, 16) ||
      !code_patcher::is_range_readable(kFnMultiSelect, 12) ||
      !code_patcher::is_range_readable(kFnSingleSelect, 16) ||
      !code_patcher::is_range_readable(kFnListRemoveAll, 12) ||
      !code_patcher::is_range_readable(kFnListAddTail, 11) ||
      !code_patcher::is_range_readable(kFnListSort, 12) ||
      !code_patcher::is_range_readable(kFnIsPlayerFlag, 7) ||
      !code_patcher::is_range_readable(kFnGridCtor, 12) ||
      !code_patcher::is_range_readable(kFnGridDtor, 12) ||
      !code_patcher::is_range_readable(kFnGridSetRowsCols, 12) ||
      !code_patcher::is_range_readable(kFnGridSetColAlign, 12) ||
      !code_patcher::is_range_readable(kFnGridSetColWidth, 12) ||
      !code_patcher::is_range_readable(kFnGridSetColHeader, 12) ||
      !code_patcher::is_range_readable(kFnGridSetCell, 12) ||
      !code_patcher::is_range_readable(kFnGridClear, 12) ||
      !code_patcher::is_range_readable(kFnPageBtnCtor, 12) ||
      !code_patcher::is_range_readable(kFnPageBtnDtor, 12) ||
      !code_patcher::is_range_readable(kFnLabelCtor, 12) ||
      !code_patcher::is_range_readable(kFnLabelDtor, 12) ||
      !code_patcher::is_range_readable(kFnLabelSetWidth, 12) ||
      !code_patcher::is_range_readable(kFnLabelSetText, 12) ||
      !code_patcher::is_range_readable(kFnStaticCtor, 12) ||
      !code_patcher::is_range_readable(kFnStaticDtor, 5) ||
      !code_patcher::is_range_readable(kFnStaticSetText, 12) ||
      !code_patcher::is_range_readable(kFnBtnSetText, 12) ||
      !code_patcher::is_range_readable(kFnBtnSetFont, 12) ||
      !code_patcher::is_range_readable(kFnPortraitSetPerson, 12) ||
      !code_patcher::is_range_readable(kFnPersonGetName, 12) ||
      !code_patcher::is_range_readable(kFnDlgEnableCtrl, 12) ||
      !code_patcher::is_range_readable(kFnDlgGetOriginCity, 12) ||
      !code_patcher::is_range_readable(kFnBuildingGetName, 12) ||
      !code_patcher::is_range_readable(kFnObjGetPos, 12) ||
      !code_patcher::is_range_readable(kFnCalcSearchDays, 12) ||
      !code_patcher::is_range_readable(kFnObjIsValid, 5) ||
      !code_patcher::is_range_readable(kFnRttiCast, 11) ||
      !code_patcher::is_range_readable(kFnRedrawGuardCtor, 12) ||
      !code_patcher::is_range_readable(kFnRedrawGuardDtor, 8) ||
      !code_patcher::is_range_readable(kVtableCPersonList, 4) ||
      !code_patcher::is_range_readable(kRttiCPersonData, 4) ||
      !code_patcher::is_range_readable(kRttiCChiikiBuildingData, 4) ||
      !code_patcher::is_range_readable(kSearchDlgTemplateOrig,
                                       sizeof(dlg_template)) ||
      !code_patcher::is_range_readable(kSearchDlgClassName, 17) ||
      !code_patcher::is_range_readable(kBtnFontDesc, 32) ||
      !code_patcher::is_range_readable(kPtrStrPerson, 4) ||
      !code_patcher::is_range_readable(kPtrStrExecPerson, 4) ||
      !code_patcher::is_range_readable(kPtrStrTargetRegion, 4) ||
      !code_patcher::is_range_readable(kPtrStrOriginFacilityFmt, 4) ||
      !code_patcher::is_range_readable(kPtrStrDaysFmt, 4) ||
      !code_patcher::is_range_readable(kPtrStrDaysEmpty, 4) ||
      !code_patcher::is_range_readable(kPtrStrPolitics, 4) ||
      !code_patcher::is_range_readable(kPtrStrParenOpen, 4) ||
      !code_patcher::is_range_readable(kPtrStrParenClose, 4) ||
      !code_patcher::is_range_readable(kPtrStrPersonCountFmt, 4) ||
      !code_patcher::is_range_readable(kStrPageFmt, 6) ||
      !code_patcher::is_range_readable(kStrStatFmt, 4) ||
      !code_patcher::is_range_readable(kStrTargetJoinFmt, 9) ||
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
          kFnSearchTaskExecute ||
      *reinterpret_cast<const uintptr_t*>(kVtblSlotSearchDlgOnCmd) !=
          kFnSearchDlgOnCmd ||
      *reinterpret_cast<const uintptr_t*>(kVtblSlotSearchDlgGetCtrl) !=
          kFnSearchDlgGetCtrl ||
      *reinterpret_cast<const uintptr_t*>(kVtblSlotSearchDlgOnInit) !=
          kFnSearchDlgOnInit ||
      *reinterpret_cast<const uintptr_t*>(kVtblSlotSearchDlgUpdate) !=
          kFnSearchDlgUpdate) {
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
  static constexpr uint8_t kSearchTmplPush[5] = {
      0x68, 0xA8, 0xE4, 0x65, 0x00,  // push 0x0065E4A8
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
  static constexpr uint8_t kSearchDlgGetCtrlSig[12] = {
      0x8B, 0x44, 0x24, 0x04, 0x3D, 0x4E, 0x04, 0x00, 0x00, 0x7F, 0x48, 0x74,
  };
  static constexpr uint8_t kSearchDlgOnCmdSig[12] = {
      0x6A, 0xFF, 0x68, 0xA8, 0x0A, 0x5F, 0x00, 0x64, 0xA1, 0x00, 0x00, 0x00,
  };
  static constexpr uint8_t kSearchDlgOnInitSig[12] = {
      0x6A, 0xFF, 0x68, 0xF8, 0x09, 0x5F, 0x00, 0x64, 0xA1, 0x00, 0x00, 0x00,
  };
  static constexpr uint8_t kSearchDlgUpdateSig[12] = {
      0x6A, 0xFF, 0x68, 0x20, 0x0A, 0x5F, 0x00, 0x64, 0xA1, 0x00, 0x00, 0x00,
  };
  static constexpr uint8_t kGridCtorSig[12] = {
      0x6A, 0xFF, 0x68, 0x68, 0x44, 0x5E, 0x00, 0x64, 0xA1, 0x00, 0x00, 0x00,
  };
  static constexpr uint8_t kGridDtorSig[12] = {
      0x6A, 0xFF, 0x68, 0x93, 0x44, 0x5E, 0x00, 0x64, 0xA1, 0x00, 0x00, 0x00,
  };
  static constexpr uint8_t kGridSetRowsColsSig[12] = {
      0x64, 0xA1, 0x00, 0x00, 0x00, 0x00, 0x6A, 0xFF, 0x68, 0xC1, 0x44, 0x5E,
  };
  static constexpr uint8_t kGridSetColAlignSig[12] = {
      0x8B, 0x81, 0xBC, 0x00, 0x00, 0x00, 0x85, 0xC0, 0x74, 0x0B, 0x8B, 0x4C,
  };
  static constexpr uint8_t kGridSetColWidthSig[12] = {
      0x8B, 0x81, 0xB4, 0x00, 0x00, 0x00, 0x8B, 0x4C, 0x24, 0x08, 0x8B, 0x54,
  };
  static constexpr uint8_t kGridSetColHeaderSig[12] = {
      0x57, 0x8B, 0xF9, 0x8B, 0x47, 0x3C, 0x83, 0xF8, 0x01, 0x7E, 0x0A, 0x8B,
  };
  static constexpr uint8_t kGridSetCellSig[12] = {
      0x8B, 0xC1, 0x8B, 0x48, 0x3C, 0x83, 0xF9, 0x01, 0x7E, 0x0A, 0x8B, 0x90,
  };
  static constexpr uint8_t kGridClearSig[12] = {
      0x57, 0x8B, 0xF9, 0x8B, 0x47, 0x3C, 0x0F, 0xAF, 0x47, 0x38, 0x85, 0xC0,
  };
  static constexpr uint8_t kPageBtnCtorSig[12] = {
      0x56, 0x8B, 0xF1, 0xE8, 0x58, 0x05, 0x0C, 0x00, 0xC7, 0x06, 0x80, 0x1E,
  };
  static constexpr uint8_t kPageBtnDtorSig[12] = {
      0x6A, 0xFF, 0x68, 0x08, 0x28, 0x5F, 0x00, 0x64, 0xA1, 0x00, 0x00, 0x00,
  };
  static constexpr uint8_t kLabelCtorSig[12] = {
      0x6A, 0xFF, 0x68, 0x08, 0x3F, 0x5E, 0x00, 0x64, 0xA1, 0x00, 0x00, 0x00,
  };
  static constexpr uint8_t kLabelDtorSig[12] = {
      0x6A, 0xFF, 0x68, 0x33, 0x3F, 0x5E, 0x00, 0x64, 0xA1, 0x00, 0x00, 0x00,
  };
  static constexpr uint8_t kLabelSetWidthSig[12] = {
      0x66, 0x8B, 0x44, 0x24, 0x04, 0x66, 0x89, 0x41, 0x04, 0xE8, 0x92, 0xFD,
  };
  static constexpr uint8_t kLabelSetTextSig[12] = {
      0x8B, 0x44, 0x24, 0x08, 0x33, 0xD2, 0x66, 0x8B, 0x51, 0x4C, 0x50, 0x8B,
  };
  static constexpr uint8_t kStaticCtorSig[12] = {
      0x56, 0x8B, 0xF1, 0xE8, 0x38, 0x5D, 0xF5, 0xFF, 0xC7, 0x06, 0x80, 0xC9,
  };
  static constexpr uint8_t kStaticDtorSig[5] = {
      0xE9, 0x4B, 0x5D, 0xF5, 0xFF,
  };
  static constexpr uint8_t kStaticSetTextSig[12] = {
      0x8B, 0x54, 0x24, 0x04, 0x56, 0x68, 0x16, 0x01, 0x00, 0x00, 0x68, 0x15,
  };
  static constexpr uint8_t kBtnSetTextSig[12] = {
      0x8B, 0x44, 0x24, 0x08, 0x85, 0xC0, 0x8B, 0xD1, 0x7C, 0x0C, 0x57, 0x8D,
  };
  static constexpr uint8_t kBtnSetFontSig[12] = {
      0x8B, 0x54, 0x24, 0x04, 0x85, 0xD2, 0x74, 0x17, 0x33, 0xC0, 0x83, 0xC1,
  };
  static constexpr uint8_t kPortraitSetPersonSig[12] = {
      0x64, 0xA1, 0x00, 0x00, 0x00, 0x00, 0x6A, 0xFF, 0x68, 0x84, 0x40, 0x5E,
  };
  static constexpr uint8_t kPersonGetNameSig[12] = {
      0x56, 0x57, 0x8B, 0xF9, 0xE8, 0x57, 0xAA, 0xFF, 0xFF, 0x8D, 0x4F, 0x10,
  };
  static constexpr uint8_t kDlgEnableCtrlSig[12] = {
      0x53, 0x8B, 0x5C, 0x24, 0x08, 0x55, 0x57, 0x53, 0x8B, 0xF9, 0xE8, 0xE1,
  };
  static constexpr uint8_t kDlgGetOriginCitySig[12] = {
      0x8B, 0x4C, 0x24, 0x04, 0x8B, 0x51, 0x0C, 0x33, 0xC0, 0x85, 0xD2, 0x74,
  };
  static constexpr uint8_t kBuildingGetNameSig[12] = {
      0x6A, 0xFF, 0x68, 0x88, 0x53, 0x5E, 0x00, 0x64, 0xA1, 0x00, 0x00, 0x00,
  };
  static constexpr uint8_t kObjGetPosSig[12] = {
      0x83, 0xEC, 0x08, 0x56, 0x8B, 0xF1, 0x8D, 0x4C, 0x24, 0x04, 0xE8, 0x91,
  };
  static constexpr uint8_t kCalcSearchDaysSig[12] = {
      0x8B, 0x44, 0x24, 0x08, 0x8B, 0x4C, 0x24, 0x04, 0x50, 0x51, 0xE8, 0xC1,
  };
  static constexpr uint8_t kObjIsValidSig[5] = {
      0xE9, 0xDB, 0xFF, 0xFF, 0xFF,
  };
  static constexpr uint8_t kRttiCastSig[11] = {
      0x8B, 0x01, 0xFF, 0x10, 0x8B, 0xC8, 0xE9, 0xA5, 0xFF, 0xFF, 0xFF,
  };
  static constexpr uint8_t kRedrawGuardCtorSig[12] = {
      0x56, 0x8B, 0xF1, 0x8B, 0x4C, 0x24, 0x08, 0x85, 0xC9, 0x89, 0x0E, 0x74,
  };
  static constexpr uint8_t kRedrawGuardDtorSig[8] = {
      0x8B, 0x09, 0x85, 0xC9, 0x74, 0x05, 0xE9, 0x15,
  };

  if (memcmp(reinterpret_cast<const void*>(0x004ED748), kSearchSelectCtx,
             sizeof(kSearchSelectCtx)) != 0 ||
      memcmp(reinterpret_cast<const void*>(0x004ECBC8), kSearchTmplPush,
             sizeof(kSearchTmplPush)) != 0 ||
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
             sizeof(kSortSig)) != 0 ||
      memcmp(reinterpret_cast<const void*>(kFnSearchDlgGetCtrl),
             kSearchDlgGetCtrlSig, sizeof(kSearchDlgGetCtrlSig)) != 0 ||
      memcmp(reinterpret_cast<const void*>(kFnSearchDlgOnCmd),
             kSearchDlgOnCmdSig, sizeof(kSearchDlgOnCmdSig)) != 0 ||
      memcmp(reinterpret_cast<const void*>(kFnSearchDlgOnInit),
             kSearchDlgOnInitSig, sizeof(kSearchDlgOnInitSig)) != 0 ||
      memcmp(reinterpret_cast<const void*>(kFnSearchDlgUpdate),
             kSearchDlgUpdateSig, sizeof(kSearchDlgUpdateSig)) != 0 ||
      memcmp(reinterpret_cast<const void*>(kFnGridCtor), kGridCtorSig,
             sizeof(kGridCtorSig)) != 0 ||
      memcmp(reinterpret_cast<const void*>(kFnGridDtor), kGridDtorSig,
             sizeof(kGridDtorSig)) != 0 ||
      memcmp(reinterpret_cast<const void*>(kFnGridSetRowsCols),
             kGridSetRowsColsSig, sizeof(kGridSetRowsColsSig)) != 0 ||
      memcmp(reinterpret_cast<const void*>(kFnGridSetColAlign),
             kGridSetColAlignSig, sizeof(kGridSetColAlignSig)) != 0 ||
      memcmp(reinterpret_cast<const void*>(kFnGridSetColWidth),
             kGridSetColWidthSig, sizeof(kGridSetColWidthSig)) != 0 ||
      memcmp(reinterpret_cast<const void*>(kFnGridSetColHeader),
             kGridSetColHeaderSig, sizeof(kGridSetColHeaderSig)) != 0 ||
      memcmp(reinterpret_cast<const void*>(kFnGridSetCell), kGridSetCellSig,
             sizeof(kGridSetCellSig)) != 0 ||
      memcmp(reinterpret_cast<const void*>(kFnGridClear), kGridClearSig,
             sizeof(kGridClearSig)) != 0 ||
      memcmp(reinterpret_cast<const void*>(kFnPageBtnCtor), kPageBtnCtorSig,
             sizeof(kPageBtnCtorSig)) != 0 ||
      memcmp(reinterpret_cast<const void*>(kFnPageBtnDtor), kPageBtnDtorSig,
             sizeof(kPageBtnDtorSig)) != 0 ||
      memcmp(reinterpret_cast<const void*>(kFnLabelCtor), kLabelCtorSig,
             sizeof(kLabelCtorSig)) != 0 ||
      memcmp(reinterpret_cast<const void*>(kFnLabelDtor), kLabelDtorSig,
             sizeof(kLabelDtorSig)) != 0 ||
      memcmp(reinterpret_cast<const void*>(kFnLabelSetWidth), kLabelSetWidthSig,
             sizeof(kLabelSetWidthSig)) != 0 ||
      memcmp(reinterpret_cast<const void*>(kFnLabelSetText), kLabelSetTextSig,
             sizeof(kLabelSetTextSig)) != 0 ||
      memcmp(reinterpret_cast<const void*>(kFnStaticCtor), kStaticCtorSig,
             sizeof(kStaticCtorSig)) != 0 ||
      memcmp(reinterpret_cast<const void*>(kFnStaticDtor), kStaticDtorSig,
             sizeof(kStaticDtorSig)) != 0 ||
      memcmp(reinterpret_cast<const void*>(kFnStaticSetText), kStaticSetTextSig,
             sizeof(kStaticSetTextSig)) != 0 ||
      memcmp(reinterpret_cast<const void*>(kFnBtnSetText), kBtnSetTextSig,
             sizeof(kBtnSetTextSig)) != 0 ||
      memcmp(reinterpret_cast<const void*>(kFnBtnSetFont), kBtnSetFontSig,
             sizeof(kBtnSetFontSig)) != 0 ||
      memcmp(reinterpret_cast<const void*>(kFnPortraitSetPerson),
             kPortraitSetPersonSig, sizeof(kPortraitSetPersonSig)) != 0 ||
      memcmp(reinterpret_cast<const void*>(kFnPersonGetName), kPersonGetNameSig,
             sizeof(kPersonGetNameSig)) != 0 ||
      memcmp(reinterpret_cast<const void*>(kFnDlgEnableCtrl), kDlgEnableCtrlSig,
             sizeof(kDlgEnableCtrlSig)) != 0 ||
      memcmp(reinterpret_cast<const void*>(kFnDlgGetOriginCity),
             kDlgGetOriginCitySig, sizeof(kDlgGetOriginCitySig)) != 0 ||
      memcmp(reinterpret_cast<const void*>(kFnBuildingGetName),
             kBuildingGetNameSig, sizeof(kBuildingGetNameSig)) != 0 ||
      memcmp(reinterpret_cast<const void*>(kFnObjGetPos), kObjGetPosSig,
             sizeof(kObjGetPosSig)) != 0 ||
      memcmp(reinterpret_cast<const void*>(kFnCalcSearchDays),
             kCalcSearchDaysSig, sizeof(kCalcSearchDaysSig)) != 0 ||
      memcmp(reinterpret_cast<const void*>(kFnObjIsValid), kObjIsValidSig,
             sizeof(kObjIsValidSig)) != 0 ||
      memcmp(reinterpret_cast<const void*>(kFnRttiCast), kRttiCastSig,
             sizeof(kRttiCastSig)) != 0 ||
      memcmp(reinterpret_cast<const void*>(kFnRedrawGuardCtor),
             kRedrawGuardCtorSig, sizeof(kRedrawGuardCtorSig)) != 0 ||
      memcmp(reinterpret_cast<const void*>(kFnRedrawGuardDtor),
             kRedrawGuardDtorSig, sizeof(kRedrawGuardDtorSig)) != 0) {
    return false;
  }

  const auto* orig_tmpl =
      reinterpret_cast<const dlg_template*>(kSearchDlgTemplateOrig);
  if (orig_tmpl->id != 0xE0 || orig_tmpl->class_name != kSearchDlgClassName ||
      orig_tmpl->ctrl_count != 9) {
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
  // returns 1; propagate nullptr so OnCmd's Update() clears the dialog UI and
  // disables Execute instead of leaving stale officers displayed.
  sync_selected_from_list(tmp.list);
  if (g_active_ui != nullptr) {
    g_active_ui->page = 0;
  }
  if (g_selected_persons.empty()) {
    *out_person_ptr = nullptr;
    return 1;
  }

  *out_person_ptr = g_selected_persons[0];
  return ret;
}

search_ui_controls* active_ui_for(void* dlg) {
  if (g_active_ui == nullptr) {
    return nullptr;
  }
  if (g_active_ui->dlg == nullptr) {
    g_active_ui->dlg = dlg;
  }
  return (g_active_ui->dlg == dlg) ? g_active_ui : nullptr;
}

void* cast_game_obj(void* obj, uintptr_t rtti_desc) {
  if (obj == nullptr) {
    return nullptr;
  }
  auto** vtbl = *reinterpret_cast<void***>(obj);
  if (vtbl == nullptr) {
    return nullptr;
  }
  auto is_alive =
      reinterpret_cast<int32_t(__thiscall*)(void*)>(vtbl[0x10 / sizeof(void*)]);
  if (is_alive == nullptr || is_alive(obj) == 0) {
    return nullptr;
  }
  return reinterpret_cast<rtti_cast_fn>(kFnRttiCast)(obj, rtti_desc) != nullptr
             ? obj
             : nullptr;
}

void collect_display_persons(void* dlg, std::vector<void*>* out) {
  out->clear();
  auto is_valid = reinterpret_cast<obj_is_valid_fn>(kFnObjIsValid);
  if (!g_selected_persons.empty()) {
    for (void* p : g_selected_persons) {
      if (is_valid(p) != 0) {
        out->push_back(p);
      }
    }
    return;
  }
  void* selected = *reinterpret_cast<void* const*>(
      static_cast<const uint8_t*>(dlg) + kDlgOffSelectedPerson);
  if (is_valid(selected) != 0) {
    out->push_back(selected);
  }
}

void* __fastcall hook_search_get_ctrl(void* dlg, void* /*edx*/,
                                      uint32_t ctrl_id) {
  if (search_ui_controls* ui = active_ui_for(dlg)) {
    switch (ctrl_id) {
      case kCtrlPersonGrid:
        return ui->grid;
      case kCtrlBtnPrevPage:
        return ui->prev_btn;
      case kCtrlBtnNextPage:
        return ui->next_btn;
      case kCtrlLblPage:
        return ui->page_label;
      case kCtrlLblCountTitle:
        return ui->count_title;
      case kCtrlLblCount:
        return ui->count_label;
      default:
        break;
    }
  }
  return reinterpret_cast<dlg_get_ctrl_fn>(kFnSearchDlgGetCtrl)(dlg, ctrl_id);
}

void __fastcall hook_search_on_init(void* dlg, void* /*edx*/) {
  search_ui_controls* ui = active_ui_for(dlg);
  if (ui == nullptr) {
    reinterpret_cast<obj_ctor_dtor_fn>(kFnSearchDlgOnInit)(dlg);
    return;
  }

  auto* bytes = static_cast<uint8_t*>(dlg);
  auto* person_candidates =
      reinterpret_cast<person_list*>(bytes + kDlgOffPersonCandidates);
  auto* target_candidates =
      reinterpret_cast<person_list*>(bytes + kDlgOffTargetCandidates);
  auto get_origin =
      reinterpret_cast<dlg_get_origin_city_fn>(kFnDlgGetOriginCity);
  auto get_bldg_name = reinterpret_cast<get_name_fn>(kFnBuildingGetName);
  auto label_set_width = reinterpret_cast<label_set_width_fn>(kFnLabelSetWidth);
  auto label_set_text = reinterpret_cast<label_set_text_fn>(kFnLabelSetText);
  auto static_set_text = reinterpret_cast<static_set_text_fn>(kFnStaticSetText);
  auto btn_set_text = reinterpret_cast<btn_set_text_fn>(kFnBtnSetText);
  auto btn_set_font = reinterpret_cast<btn_set_font_fn>(kFnBtnSetFont);
  auto enable_ctrl = reinterpret_cast<dlg_enable_ctrl_fn>(kFnDlgEnableCtrl);

  void* origin = get_origin(dlg, person_candidates);
  const char* origin_name = (origin != nullptr) ? get_bldg_name(origin) : "";
  const char* title_fmt =
      *reinterpret_cast<const char* const*>(kPtrStrOriginFacilityFmt);
  char title_buf[128] = {};
  snprintf(title_buf, sizeof(title_buf), title_fmt, origin_name);
  void* title_lbl = bytes + kDlgOffLblTitle;
  label_set_width(title_lbl, static_cast<int32_t>(strlen(title_buf)) * 8 + 0x20);
  label_set_text(title_lbl, title_buf, 2);

  static_set_text(ui->count_title,
                  *reinterpret_cast<const char* const*>(kPtrStrPerson));

  void* btn_target = bytes + kDlgOffBtnTarget;
  btn_set_text(btn_target,
               *reinterpret_cast<const char* const*>(kPtrStrTargetRegion), 7, 1,
               0x80101010);
  btn_set_font(btn_target, kBtnFontDesc);

  void* btn_person = bytes + kDlgOffBtnPerson;
  btn_set_text(btn_person,
               *reinterpret_cast<const char* const*>(kPtrStrExecPerson), 7, 1,
               0x80101010);
  btn_set_font(btn_person, kBtnFontDesc);

  enable_ctrl(dlg, kCtrlBtnTarget, person_candidates->count != 0 ? 1 : 0);
  enable_ctrl(dlg, kCtrlBtnPerson, person_candidates->count != 0 ? 1 : 0);

  if (target_candidates->count == 1 && target_candidates->head != nullptr) {
    *reinterpret_cast<void**>(bytes + kDlgOffSelectedTarget) = cast_game_obj(
        target_candidates->head->data, kRttiCChiikiBuildingData);
    enable_ctrl(dlg, kCtrlBtnTarget, 0);
  }
  if (person_candidates->count == 1 && person_candidates->head != nullptr) {
    *reinterpret_cast<void**>(bytes + kDlgOffSelectedPerson) =
        cast_game_obj(person_candidates->head->data, kRttiCPersonData);
    enable_ctrl(dlg, kCtrlBtnPerson, 0);
  }

  // Match patrol's 3-column grid (name | politics | portrait area) with 5 rows.
  reinterpret_cast<grid_set_rows_cols_fn>(kFnGridSetRowsCols)(
      ui->grid, kPersonsPerPage, 3);
  auto set_col_align = reinterpret_cast<grid_set_col_int_fn>(kFnGridSetColAlign);
  set_col_align(ui->grid, 0, 1);
  set_col_align(ui->grid, 1, 1);
  set_col_align(ui->grid, 2, 0);
  auto set_col_width = reinterpret_cast<grid_set_col_int_fn>(kFnGridSetColWidth);
  set_col_width(ui->grid, 0, 0x50);
  set_col_width(ui->grid, 1, 0x90);
  auto set_col_header =
      reinterpret_cast<grid_set_col_header_fn>(kFnGridSetColHeader);
  set_col_header(ui->grid, 0,
                 *reinterpret_cast<const char* const*>(kPtrStrPerson));
  set_col_header(ui->grid, 1,
                 *reinterpret_cast<const char* const*>(kPtrStrPolitics));
  reinterpret_cast<obj_ctor_dtor_fn>(kFnGridClear)(ui->grid);
  ui->page = 0;
}

void __fastcall hook_search_update(void* dlg, void* /*edx*/, int32_t redraw) {
  search_ui_controls* ui = active_ui_for(dlg);
  if (ui == nullptr) {
    reinterpret_cast<void(__thiscall*)(void*, int32_t)>(kFnSearchDlgUpdate)(
        dlg, redraw);
    return;
  }

  scoped_redraw_guard guard(redraw != 0 ? dlg : nullptr);

  auto* bytes = static_cast<uint8_t*>(dlg);
  auto is_valid = reinterpret_cast<obj_is_valid_fn>(kFnObjIsValid);
  auto label_set_text = reinterpret_cast<label_set_text_fn>(kFnLabelSetText);
  auto enable_ctrl = reinterpret_cast<dlg_enable_ctrl_fn>(kFnDlgEnableCtrl);
  auto get_origin =
      reinterpret_cast<dlg_get_origin_city_fn>(kFnDlgGetOriginCity);
  auto get_pos = reinterpret_cast<obj_get_pos_fn>(kFnObjGetPos);
  auto calc_days = reinterpret_cast<calc_days_fn>(kFnCalcSearchDays);
  auto get_person_name = reinterpret_cast<get_name_fn>(kFnPersonGetName);
  auto set_cell = reinterpret_cast<grid_set_cell_fn>(kFnGridSetCell);
  auto set_portrait =
      reinterpret_cast<portrait_set_person_fn>(kFnPortraitSetPerson);

  void* selected_target =
      *reinterpret_cast<void**>(bytes + kDlgOffSelectedTarget);
  void* origin = get_origin(dlg, bytes + kDlgOffPersonCandidates);

  char days_buf[64] = {};
  if (is_valid(origin) != 0 && is_valid(selected_target) != 0) {
    uint32_t pos1[2] = {};
    uint32_t pos2[2] = {};
    get_pos(origin, pos1);
    get_pos(selected_target, pos2);
    const int32_t days = calc_days(pos1, pos2);
    snprintf(days_buf, sizeof(days_buf),
             *reinterpret_cast<const char* const*>(kPtrStrDaysFmt), days);
  } else {
    snprintf(days_buf, sizeof(days_buf), "%s",
             *reinterpret_cast<const char* const*>(kPtrStrDaysEmpty));
  }
  label_set_text(bytes + kDlgOffLblDays, days_buf, 2);

  char target_buf[128] = {};
  if (is_valid(selected_target) != 0) {
    auto* target_bytes = static_cast<uint8_t*>(selected_target);
    void* parent = *reinterpret_cast<void**>(target_bytes + 0x44);
    if (is_valid(parent) != 0) {
      snprintf(target_buf, sizeof(target_buf),
               reinterpret_cast<const char*>(kStrTargetJoinFmt),
               reinterpret_cast<const char*>(target_bytes + 0x20),
               *reinterpret_cast<const char* const*>(kPtrStrParenOpen),
               reinterpret_cast<const char*>(static_cast<uint8_t*>(parent) + 0x20),
               *reinterpret_cast<const char* const*>(kPtrStrParenClose));
    }
  }
  label_set_text(bytes + kDlgOffLblTarget, target_buf, 2);

  reinterpret_cast<obj_ctor_dtor_fn>(kFnGridClear)(ui->grid);

  std::vector<void*> persons;
  collect_display_persons(dlg, &persons);
  void* primary_person = persons.empty() ? nullptr : persons[0];

  if (persons.empty()) {
    ui->page = 0;
    set_portrait(bytes + kDlgOffPortrait, nullptr);
    label_set_text(ui->page_label, "", 2);
    label_set_text(ui->count_label, "", 2);
    enable_ctrl(dlg, kCtrlBtnPrevPage, 0);
    enable_ctrl(dlg, kCtrlBtnNextPage, 0);
  } else {
    const int32_t total = static_cast<int32_t>(persons.size());
    const int32_t total_pages = (total + kPersonsPerPage - 1) / kPersonsPerPage;
    if (ui->page < 0) {
      ui->page = 0;
    } else if (ui->page >= total_pages) {
      ui->page = total_pages - 1;
    }

    set_portrait(bytes + kDlgOffPortrait, primary_person);

    const int32_t start = ui->page * kPersonsPerPage;
    const char* stat_fmt = reinterpret_cast<const char*>(kStrStatFmt);
    for (int32_t row = 0; row < kPersonsPerPage && (start + row) < total;
         ++row) {
      void* p = persons[static_cast<size_t>(start + row)];
      set_cell(ui->grid, 0, row, get_person_name(p));
      const int32_t politics = *reinterpret_cast<const int32_t*>(
          static_cast<const uint8_t*>(p) + 0x60);
      char stat_buf[16] = {};
      snprintf(stat_buf, sizeof(stat_buf), stat_fmt, politics);
      set_cell(ui->grid, 1, row, stat_buf);
    }

    char page_buf[32] = {};
    snprintf(page_buf, sizeof(page_buf),
             reinterpret_cast<const char*>(kStrPageFmt), ui->page + 1,
             total_pages);
    label_set_text(ui->page_label, page_buf, 2);

    char count_buf[32] = {};
    snprintf(count_buf, sizeof(count_buf),
             *reinterpret_cast<const char* const*>(kPtrStrPersonCountFmt),
             total);
    label_set_text(ui->count_label, count_buf, 2);

    enable_ctrl(dlg, kCtrlBtnPrevPage, ui->page > 0 ? 1 : 0);
    enable_ctrl(dlg, kCtrlBtnNextPage,
                (start + kPersonsPerPage) < total ? 1 : 0);
  }

  enable_ctrl(dlg, kCtrlBtnExecute,
              (is_valid(primary_person) != 0 && is_valid(selected_target) != 0)
                  ? 1
                  : 0);
}

uint32_t __fastcall hook_search_on_cmd(void* dlg, void* /*edx*/,
                                       uint32_t cmd_id, uint32_t param3) {
  if (cmd_id == kCtrlBtnPrevPage || cmd_id == kCtrlBtnNextPage) {
    if (search_ui_controls* ui = active_ui_for(dlg)) {
      std::vector<void*> persons;
      collect_display_persons(dlg, &persons);
      const int32_t total = static_cast<int32_t>(persons.size());
      const int32_t prev_page = ui->page;
      if (cmd_id == kCtrlBtnPrevPage && ui->page > 0) {
        --ui->page;
      } else if (cmd_id == kCtrlBtnNextPage &&
                 (ui->page + 1) * kPersonsPerPage < total) {
        ++ui->page;
      }
      if (ui->page != prev_page) {
        hook_search_update(dlg, nullptr, 1);
      }
    }
    return 1;
  }
  return reinterpret_cast<dlg_on_cmd_fn>(kFnSearchDlgOnCmd)(dlg, cmd_id,
                                                            param3);
}

void* __fastcall hook_search_command(void* cmd, void* /*edx*/) {
  clear_selection();

  void* task = nullptr;
  {
    search_ui_controls ui;
    task = reinterpret_cast<search_command_fn>(kFnSearchCommand)(cmd);
  }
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
      !txn.write_i32(kHookSearchTemplateImm,
                     static_cast<int32_t>(
                         reinterpret_cast<uintptr_t>(&g_search_dlg_template))) ||
      !txn.write_i32(kVtblSlotSearchCommand,
                     static_cast<int32_t>(
                         reinterpret_cast<uintptr_t>(&hook_search_command))) ||
      !txn.write_i32(kVtblSlotSearchTaskDtor,
                     static_cast<int32_t>(
                         reinterpret_cast<uintptr_t>(&hook_search_task_dtor))) ||
      !txn.write_i32(
          kVtblSlotSearchTaskExecute,
          static_cast<int32_t>(
              reinterpret_cast<uintptr_t>(&hook_search_task_execute))) ||
      !txn.write_i32(kVtblSlotSearchDlgOnCmd,
                     static_cast<int32_t>(
                         reinterpret_cast<uintptr_t>(&hook_search_on_cmd))) ||
      !txn.write_i32(kVtblSlotSearchDlgGetCtrl,
                     static_cast<int32_t>(
                         reinterpret_cast<uintptr_t>(&hook_search_get_ctrl))) ||
      !txn.write_i32(kVtblSlotSearchDlgOnInit,
                     static_cast<int32_t>(
                         reinterpret_cast<uintptr_t>(&hook_search_on_init))) ||
      !txn.write_i32(kVtblSlotSearchDlgUpdate,
                     static_cast<int32_t>(
                         reinterpret_cast<uintptr_t>(&hook_search_update)))) {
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
