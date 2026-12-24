// Copyright 2024 jeonghun

#include "fullscreen_fix.h"
#include <ddraw.h>
#include "dll_loader.h"
#include "resolution_patch.h"

namespace fullscreen {

bool fix(HWND hwnd) {
  static dll_loader ddraw(L"ddraw.dll", true);

  const DWORD width = static_cast<DWORD>(resolution::target_width());
  const DWORD height = static_cast<DWORD>(resolution::target_height());

  IDirectDraw* ddraw_ptr = nullptr;
  if (SUCCEEDED(ddraw.call<decltype(&DirectDrawCreate)>(
      "DirectDrawCreate", nullptr, &ddraw_ptr, nullptr))) {
    HRESULT hr = ddraw_ptr->SetCooperativeLevel(
        hwnd, DDSCL_FULLSCREEN | DDSCL_EXCLUSIVE | DDSCL_NOWINDOWCHANGES);
    if (FAILED(hr))
        return false;

    hr = ddraw_ptr->SetDisplayMode(width, height, 32);
    return SUCCEEDED(hr);
  }

  return true;
}

}  // namespace fullscreen
