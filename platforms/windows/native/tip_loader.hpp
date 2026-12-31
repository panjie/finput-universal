#pragma once
#include "tip.hpp"

// COM retains this object. Only the implementation registers TSF sinks, so
// TSF never needs to unload its class factory or re-activate the profile.
class TipLoader final : public ITfTextInputProcessorEx, public ITfDisplayAttributeProvider {
  std::atomic<ULONG> refs{1};
  Ptr<TipV1> impl;
  Ptr<ITfThreadMgr> manager;
  TfClientId client = 0;
  DWORD flags = 0;
  bool switching = false, detaching = false;
  HMODULE current = module;

  static bool samePathInsensitive(const fs::path &a, const fs::path &b) {
    const auto &sa = a.native();
    const auto &sb = b.native();
    return CompareStringOrdinal(sa.c_str(), static_cast<int>(sa.size()),
                                sb.c_str(), static_cast<int>(sb.size()), TRUE) == CSTR_EQUAL;
  }

  static bool sameStringInsensitive(std::wstring_view a, std::wstring_view b) {
    return CompareStringOrdinal(a.data(), static_cast<int>(a.size()),
                                b.data(), static_cast<int>(b.size()), TRUE) == CSTR_EQUAL;
  }

  static fs::path target() {
    constexpr auto ready = LR"(Software\Microsoft\Windows\CurrentVersion\Uninstall\Finput)";
    constexpr auto server = LR"(Software\Classes\CLSID\{792CD9C4-3DBD-4764-A872-9FA47A638A1C}\InprocServer32)";
#ifdef _WIN64
    // A per-user ready signal must never supply a DLL path to a privileged
    // host. Use only the architecture-specific path deployed by elevated setup.
    wchar_t path[1024]{};
    DWORD bytes = sizeof(path);
#if defined(__aarch64__) || defined(_M_ARM64)
    constexpr auto name = L"HotArm64";
#else
    constexpr auto name = L"HotX64";
#endif
    if (RegGetValueW(HKEY_LOCAL_MACHINE, server, name, RRF_RT_REG_SZ | RRF_SUBKEY_WOW6464KEY,
                     nullptr, path, &bytes) != ERROR_SUCCESS)
      return {};
    fs::path file(path);
    auto dir = file.parent_path();
    auto expectedVersion = readCurrentUserRegString64(ready, L"HotVersion");
    if (!file.is_absolute() || expectedVersion.empty() ||
        !samePathInsensitive(dir.parent_path(), moduleDir(module).parent_path()) ||
        !sameStringInsensitive(dir.filename().wstring(), expectedVersion))
      return {};
    return file;
#else
    // x86 COM registration is per user. Never follow it from a privileged host.
    if (inputPipe::isElevated() || inputPipe::inAppContainer()) return {};
    wchar_t path[1024]{};
    DWORD bytes = sizeof(path);
    if (RegGetValueW(HKEY_CURRENT_USER, server, nullptr, RRF_RT_REG_SZ | RRF_SUBKEY_WOW6432KEY,
                     nullptr, path, &bytes) != ERROR_SUCCESS ||
        !sameStringInsensitive(readCurrentUserRegString64(ready, L"Hot32"), path))
      return {};
    fs::path file(path);
    auto name = file.filename().wstring();
    if (!samePathInsensitive(file.parent_path(), moduleDir(module)) || name.size() != 22 ||
        !sameStringInsensitive(name.substr(0, 6), L"tip32-") ||
        !sameStringInsensitive(name.substr(18), L".dll") ||
        name.find_first_not_of(L"0123456789abcdefABCDEF", 6) != 18) return {};
    return file;
#endif
  }

  static void WINAPI poll(IUnknown *owner) noexcept {
    auto self = static_cast<TipLoader *>(static_cast<ITfTextInputProcessorEx *>(owner));
    if (self->switching || !self->manager) return;
    self->switching = true;
    try { self->refresh(); } catch (...) { /* retry on a subsequent idle tick */ }
    self->switching = false;
  }

  void refresh() {
    DWORD mode;
    if (!impl->Idle(&mode)) return;
    auto file = target();
    if (file.empty() || GetModuleHandleW(file.c_str()) == current) return;
    auto dll = LoadLibraryExW(file.c_str(), nullptr,
        LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!dll) return;
    using Create = HRESULT (WINAPI *)(TipV1 **);
    auto create = reinterpret_cast<Create>(GetProcAddress(dll, "FinputCreateTipV1"));
    Ptr<TipV1> next;
    if (dll == current || !create || FAILED(create(next.out())) || !next) {
      next.reset();
      FreeLibrary(dll);
      return;
    }
    // Outstanding COM references, window procedures and asynchronous edits
    // may outlive Deactivate. Pin every compatible generation until exit.
    HMODULE pinned;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_PIN | GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                            reinterpret_cast<LPCWSTR>(create), &pinned)) {
      next.reset();
      FreeLibrary(dll);
      return;
    }
    FreeLibrary(dll);
    if (!manager || !impl->Idle(&mode) || GetInputState()) return;
    replace(next, pinned, mode);
  }

  void replace(TipV1 *next, HMODULE dll, DWORD mode) {
    Ptr<ITfThreadMgr> tm;
    tm.keep(manager);
    // TSF can re-enter Deactivate via COM. In that case cancel the handoff
    // and tear down whichever implementation actually finished activating.
    struct Guard {
      bool &busy;
      explicit Guard(bool &value) : busy(value) { busy = true; }
      ~Guard() { busy = false; }
    } guard(detaching);
    impl->Deactivate();
    if (!manager) return;
    if (SUCCEEDED(next->ActivateEx(tm, client, flags))) {
      if (!manager) { next->Deactivate(); return; }
      impl.keep(next);
      current = dll;
    } else {
      next->Deactivate();
      if (!manager || FAILED(impl->ActivateEx(tm, client, flags))) return;
      if (!manager) { impl->Deactivate(); return; }
    }
    impl->Restore(mode);
    if (!manager) { impl->Deactivate(); return; }
    if (manager) impl->Watch(static_cast<ITfTextInputProcessorEx *>(this), poll);
  }

public:
  TipLoader() { *impl.out() = new Tip; }
  ~TipLoader() { if (manager) impl->Deactivate(); }
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **out) override {
    if (!out) return E_POINTER;
    *out = nullptr;
    if (id == IID_IUnknown || id == IID_ITfTextInputProcessor || id == IID_ITfTextInputProcessorEx)
      *out = static_cast<ITfTextInputProcessorEx *>(this);
    else if (id == IID_ITfDisplayAttributeProvider)
      *out = static_cast<ITfDisplayAttributeProvider *>(this);
    else return E_NOINTERFACE;
    AddRef();
    return S_OK;
  }
  ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
  ULONG STDMETHODCALLTYPE Release() override {
    auto n = --refs;
    if (!n) delete this;
    return n;
  }
  HRESULT STDMETHODCALLTYPE Activate(ITfThreadMgr *tm, TfClientId id) override {
    return ActivateEx(tm, id, 0);
  }
  HRESULT STDMETHODCALLTYPE ActivateEx(ITfThreadMgr *tm, TfClientId id, DWORD f) override {
    if (manager || switching) return E_UNEXPECTED;
    auto hr = impl->ActivateEx(tm, id, f);
    if (SUCCEEDED(hr)) {
      manager.keep(tm);
      client = id;
      flags = f;
      impl->Watch(static_cast<ITfTextInputProcessorEx *>(this), poll);
    }
    return hr;
  }
  HRESULT STDMETHODCALLTYPE Deactivate() override {
    manager.reset();
    if (detaching) return S_OK;
    detaching = true;
    auto hr = impl->Deactivate();
    detaching = false;
    return hr;
  }
  HRESULT STDMETHODCALLTYPE EnumDisplayAttributeInfo(IEnumTfDisplayAttributeInfo **out) override {
    Ptr<ITfDisplayAttributeProvider> provider;
    HRESULT hr = impl->QueryInterface(IID_ITfDisplayAttributeProvider, (void **)provider.out());
    return FAILED(hr) ? hr : provider->EnumDisplayAttributeInfo(out);
  }
  HRESULT STDMETHODCALLTYPE GetDisplayAttributeInfo(REFGUID id, ITfDisplayAttributeInfo **out) override {
    Ptr<ITfDisplayAttributeProvider> provider;
    HRESULT hr = impl->QueryInterface(IID_ITfDisplayAttributeProvider, (void **)provider.out());
    return FAILED(hr) ? hr : provider->GetDisplayAttributeInfo(id, out);
  }
};
