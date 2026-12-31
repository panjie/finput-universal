#pragma once
#include "language_button.hpp"

class ModeIndicatorElement final : public ITfUIElement {
  std::atomic<ULONG> refs{1};

public:
  HWND window = nullptr;

  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **out) override {
    *out = nullptr;
    if (id != IID_IUnknown && id != IID_ITfUIElement)
      return E_NOINTERFACE;
    *out = static_cast<ITfUIElement *>(this);
    AddRef();
    return S_OK;
  }
  ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
  ULONG STDMETHODCALLTYPE Release() override {
    auto n = --refs;
    if (!n)
      delete this;
    return n;
  }
  HRESULT STDMETHODCALLTYPE GetDescription(BSTR *out) override {
    *out = SysAllocString(L"Finput Input Mode");
    return *out ? S_OK : E_OUTOFMEMORY;
  }
  HRESULT STDMETHODCALLTYPE GetGUID(GUID *out) override {
    *out = {0xbaf138fc, 0xb13b, 0x4a40, {0xae, 0x67, 0x09, 0xa4, 0x32, 0x9e, 0x4a, 0x20}};
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE Show(BOOL show) override {
    if (window)
      ShowWindow(window, show ? SW_SHOWNOACTIVATE : SW_HIDE);
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE IsShown(BOOL *out) override {
    *out = window && IsWindowVisible(window);
    return S_OK;
  }
};

class ModeIndicator {
  static constexpr UINT_PTR timer = 1;
  static constexpr DWORD visibleMs = 1000, fadeMs = 160;
  HWND window = nullptr;
  HDC surface = nullptr;
  HBITMAP bitmap = nullptr;
  ULONGLONG started = 0;
  Ptr<ITfUIElementMgr> manager;
  Ptr<ModeIndicatorElement> element;
  DWORD elementId = 0;

  bool update(BYTE opacity, POINT *position = nullptr, SIZE *size = nullptr) {
    POINT origin{};
    BLENDFUNCTION blend{AC_SRC_OVER, 0, opacity, AC_SRC_ALPHA};
    return UpdateLayeredWindow(window, nullptr, position, size, surface, &origin,
                               0, &blend, ULW_ALPHA);
  }
  void tick() {
    auto elapsed = GetTickCount64() - started;
    if (elapsed < visibleMs) {
      SetTimer(window, timer,
               std::max<UINT>(USER_TIMER_MINIMUM, static_cast<UINT>(visibleMs - elapsed)),
               nullptr);
      return;
    }
    auto fading = elapsed - visibleMs;
    if (fading >= fadeMs || !update(static_cast<BYTE>(255 * (fadeMs - fading) / fadeMs)) ||
        !SetTimer(window, timer, USER_TIMER_MINIMUM, nullptr))
      hide();
  }
  void closed() {
    window = nullptr;
    if (surface)
      DeleteDC(std::exchange(surface, nullptr));
    if (bitmap)
      DeleteObject(std::exchange(bitmap, nullptr));
    if (element) {
      element->window = nullptr;
      element.reset();
    }
    Ptr<ITfUIElementMgr> registered;
    registered.keep(manager);
    manager.reset();
    if (registered)
      registered->EndUIElement(elementId);
  }
  static LRESULT CALLBACK proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE)
      SetWindowLongPtrW(hwnd, GWLP_USERDATA,
                       reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW *>(lp)->lpCreateParams));
    auto self = reinterpret_cast<ModeIndicator *>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_TIMER && wp == timer && self) {
      self->tick();
      return 0;
    }
    if (msg == WM_NCHITTEST)
      return HTTRANSPARENT;
    if (msg == WM_NCDESTROY && self)
      self->closed();
    return DefWindowProcW(hwnd, msg, wp, lp);
  }

public:
  ~ModeIndicator() { hide(); }
  void hide() {
    if (window)
      DestroyWindow(window);
  }
  void show(HMODULE module, InputMode mode, RECT caret, HWND owner,
            ITfUIElementMgr *uiManager, bool uiLess) {
    hide();
    HMONITOR targetMonitor = MonitorFromRect(&caret, MONITOR_DEFAULTTONEAREST);
    MONITORINFO monitor{sizeof(monitor)};
    if (!owner || !targetMonitor || !GetMonitorInfoW(targetMonitor, &monitor))
      return;
    UINT dpi = dpiForMonitorOrWindow(targetMonitor, owner);
    SIZE size = inputModeIconSize(dpi);
    const int gap = MulDiv(6, dpi, 96);
    const auto &work = monitor.rcWork;
    LONG x = caret.right + gap;
    LONG y = caret.bottom + gap;
    if (x + size.cx > work.right)
      x = caret.left - gap - size.cx;
    if (y + size.cy > work.bottom)
      y = caret.top - gap - size.cy;
    POINT position{
        std::clamp(x, work.left, std::max(work.left, work.right - size.cx)),
        std::clamp(y, work.top, std::max(work.top, work.bottom - size.cy))};
    WNDCLASSW wc{};
    wc.hInstance = module;
    wc.lpfnWndProc = proc;
    wc.lpszClassName = L"Finput.ModeIndicator";
    RegisterClassW(&wc);
    window = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE |
                                 WS_EX_TOOLWINDOW | WS_EX_TOPMOST,
                             wc.lpszClassName, nullptr, WS_POPUP, 0, 0, size.cx, size.cy,
                             owner, nullptr, module, this);
    if (!window)
      return;
    HICON icon = loadInputModeIcon(module, mode, size.cx, size.cy);
    surface = CreateCompatibleDC(nullptr);
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = size.cx;
    info.bmiHeader.biHeight = -size.cy;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    void *bits = nullptr;
    if (surface)
      bitmap = CreateDIBSection(surface, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    bool drawn = false;
    if (bitmap && icon && SelectObject(surface, bitmap)) {
      ZeroMemory(bits, static_cast<size_t>(size.cx) * size.cy * 4);
      drawn = DrawIconEx(surface, 0, 0, icon, size.cx, size.cy, 0, nullptr, DI_NORMAL);
    }
    if (icon)
      DestroyIcon(icon);
    if (!drawn || !update(255, &position, &size)) {
      hide();
      return;
    }
    if (uiManager) {
      Ptr<ITfUIElementMgr> ui;
      ui.keep(uiManager);
      Ptr<ModeIndicatorElement> item;
      *item.out() = new ModeIndicatorElement;
      DWORD id = 0;
      BOOL show = TRUE;
      HWND created = window;
      if (SUCCEEDED(ui->BeginUIElement(item, &show, &id))) {
        if (!show || window != created) {
          if (window == created)
            hide();
          ui->EndUIElement(id);
          return;
        }
        manager.keep(ui);
        element.keep(item);
        elementId = id;
        element->window = window;
      }
    }
    if (!window || (uiLess && !manager) || !SetTimer(window, timer, visibleMs, nullptr)) {
      hide();
      return;
    }
    started = GetTickCount64();
    ShowWindow(window, SW_SHOWNOACTIVATE);
  }
};
