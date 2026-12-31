#pragma once
#include "common.hpp"
#include <ctfutb.h>
#include <functional>
#include <msctf.h>
#include <olectl.h>

// These two SDK interfaces are missing from the MinGW ctfutb header.
struct LanguageMenu : IUnknown {
  virtual HRESULT STDMETHODCALLTYPE AddMenuItem(UINT, DWORD, HBITMAP, HBITMAP,
                                                const WCHAR *, ULONG,
                                                LanguageMenu **) = 0;
};
struct LanguageBarButton : ITfLangBarItem {
  virtual HRESULT STDMETHODCALLTYPE OnClick(int, POINT, const RECT *) = 0;
  virtual HRESULT STDMETHODCALLTYPE InitMenu(LanguageMenu *) = 0;
  virtual HRESULT STDMETHODCALLTYPE OnMenuSelect(UINT) = 0;
  virtual HRESULT STDMETHODCALLTYPE GetIcon(HICON *) = 0;
  virtual HRESULT STDMETHODCALLTYPE GetText(BSTR *) = 0;
};
inline const GUID buttonInterface = {
    0x28c7f1d0,
    0xde25,
    0x11d2,
    {0xaf, 0xdd, 0x00, 0x10, 0x5a, 0x27, 0x99, 0xb5}};
inline bool useJapaneseUI(const Appearance &ui) {
  return ui.japaneseUI == 1 ||
         (ui.japaneseUI == 2 && PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_JAPANESE);
}
inline bool useJapaneseUI(const fs::path &ini) {
  return useJapaneseUI(readAppearance(ini));
}
inline InputMode inputModeFor(bool english, bool japanese) {
  return english ? InputMode::English : japanese ? InputMode::Japanese : InputMode::Chinese;
}
inline SIZE inputModeIconSize(UINT dpi = 0) {
  if (dpi) {
    int cx = GetSystemMetricsForDpi(SM_CXSMICON, dpi);
    int cy = GetSystemMetricsForDpi(SM_CYSMICON, dpi);
    if (cx > 0 && cy > 0)
      return {cx, cy};
  }
  return {GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON)};
}
inline HICON loadInputModeIcon(HMODULE module, InputMode mode, int width, int height) {
  const wchar_t *name = mode == InputMode::English ? L"en.ico" :
                        mode == InputMode::Japanese ? L"ja.ico" : L"zh-mode.ico";
  return static_cast<HICON>(LoadImageW(nullptr, (moduleDir(module) / name).c_str(),
                                      IMAGE_ICON, width, height, LR_LOADFROMFILE));
}
class LanguageButton final : public LanguageBarButton, public ITfSource {
  std::atomic<ULONG> refs{1};
  Ptr<ITfLangBarItemSink> sink;
  InputMode mode = InputMode::Chinese;
  HMODULE module;
  DWORD status = 0;
  bool japaneseUI() const {
    if (isJapaneseUI)
      return isJapaneseUI();
    const auto ini = profileDir(module) / L"appearance.ini";
    return useJapaneseUI(ini);
  }
  const wchar_t *settingsLabel() const {
    return japaneseUI() ? L"Finput 設定…" : L"Finput 设置…";
  }

public:
  std::function<void()> settings;
  std::function<void()> leftClick;
  std::function<bool()> isJapaneseUI;
  LanguageButton(HMODULE m) : module(m) {}
  void setMode(bool english, bool japanese) {
    InputMode next = inputModeFor(english, japanese);
    if (next == mode)
      return;
    mode = next;
    if (sink)
      sink->OnUpdate(1 | 2 | 4);
  }
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **out) override {
    *out = nullptr;
    if (id == IID_IUnknown || id == IID_ITfLangBarItem || id == buttonInterface)
      *out = (LanguageBarButton *)this;
    else if (id == IID_ITfSource)
      *out = (ITfSource *)this;
    else
      return E_NOINTERFACE;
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
  HRESULT STDMETHODCALLTYPE GetInfo(TF_LANGBARITEMINFO *info) override {
    *info = {};
    info->clsidService = tipId;
    info->guidItem = inputMode;
    info->dwStyle = 0x10000 | 0x20000 | 2;
    info->ulSort = 1;
    wcscpy_s(info->szDescription, japaneseUI() ? L"Finput 入力モード" : L"Finput 输入模式");
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE GetStatus(DWORD *out) override {
    *out = status;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE Show(BOOL visible) override {
    status = visible ? 0 : 1;
    if (sink)
      sink->OnUpdate(0x10000);
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE GetTooltipString(BSTR *out) override {
    *out = SysAllocString(japaneseUI() ? L"Finput · クリックで中日切替、ダブルクリックまたは右クリックで設定を開く" : L"Finput · 单击切换中日文，双击或右键打开设置");
    return *out ? S_OK : E_OUTOFMEMORY;
  }
  HRESULT STDMETHODCALLTYPE GetText(BSTR *out) override {
    *out = SysAllocString(mode == InputMode::Japanese ? L"日" :
                         mode == InputMode::English ? L"A" : L"中");
    return *out ? S_OK : E_OUTOFMEMORY;
  }
  HRESULT STDMETHODCALLTYPE GetIcon(HICON *out) override {
    const SIZE size = inputModeIconSize();
    *out = loadInputModeIcon(module, mode, size.cx, size.cy);
    return *out ? S_OK : E_FAIL;
  }
  HRESULT STDMETHODCALLTYPE OnClick(int click, POINT pt,
                                    const RECT *) override {
    if (click == 2) {
      if (leftClick)
        leftClick();
    } else if (click == 1) {
      HMENU menu = CreatePopupMenu();
      AppendMenuW(menu, MF_STRING, 1, settingsLabel());
      HWND owner = GetFocus();
      if (!owner)
        owner = GetActiveWindow();
      if (!owner)
        owner = GetForegroundWindow();
      if (owner)
        SetForegroundWindow(owner);
      int cmd = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x,
                                 pt.y, owner, nullptr);
      DestroyMenu(menu);
      if (owner)
        PostMessageW(owner, WM_NULL, 0, 0);
      if (cmd == 1 && settings)
        settings();
    }
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE InitMenu(LanguageMenu *menu) override {
    const wchar_t *label = settingsLabel();
    return menu->AddMenuItem(1, 0, nullptr, nullptr, label, wcslen(label),
                             nullptr);
  }
  HRESULT STDMETHODCALLTYPE OnMenuSelect(UINT n) override {
    if (n == 1 && settings)
      settings();
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE AdviseSink(REFIID id, IUnknown *src,
                                       DWORD *cookie) override {
    if (id != IID_ITfLangBarItemSink || sink)
      return CONNECT_E_CANNOTCONNECT;
    auto hr = src->QueryInterface(id, (void **)sink.out());
    if (SUCCEEDED(hr))
      *cookie = 1;
    return hr;
  }
  HRESULT STDMETHODCALLTYPE UnadviseSink(DWORD cookie) override {
    if (cookie != 1 || !sink)
      return CONNECT_E_NOCONNECTION;
    sink.reset();
    return S_OK;
  }
};
