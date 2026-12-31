#pragma once
#include "input_pipe.hpp"
#include "state_wire.hpp"
#include "theme_pack.hpp"
#include <olectl.h>
#include <shellapi.h>

class EngineChannel {
  friend struct CompositionTest;

public:
  Ptr<IDispatch> engine;
  inputPipe::Client pipe;
  HRESULT (*comConnector)(Ptr<IDispatch> &) = nullptr;
  const bool sandboxed = inputPipe::inAppContainer();
  const bool packaged = sandboxed || inputPipe::hasPackageIdentity();
  const bool elevated = inputPipe::isElevated();
  bool comless = false, pipeFallback = false;
  ULONGLONG retryAfter = 0;
  HRESULT lastConnectError = E_FAIL;
  bool engineModeInitialized = false;
  // Whether this connection has negotiated commit caret and surrounding-context support.
  bool commitCaretOffered = false;
  bool contextOffered = false, contextSupported = false, editorContext = false;

  std::wstring sandboxAppearanceText;
  Appearance sandboxAppearance;
  bool sandboxAppearanceLoaded = false, sandboxAppearanceAttempted = false;
  ULONGLONG sandboxAppearanceTick = 0;
  std::shared_ptr<const finputTheme::ThemePack> sandboxThemeBase, sandboxThemeResolved;
  UINT sandboxThemeHour = 0;
  bool sandboxThemeLoaded = false;
  ULONGLONG sandboxThemeRetry = 0;
  std::wstring sandboxThemeVersion;
  static constexpr UINT themeReadyMessage = WM_APP + 9;
  struct ThemeFetch {
    std::wstring version;
    std::shared_ptr<const finputTheme::ThemePack> base;
    std::atomic<bool> done{false};
    inputPipe::Address address;
    HMODULE pin = nullptr;
    HWND notify = nullptr;
  };
  std::shared_ptr<ThemeFetch> pendingTheme;
  std::shared_ptr<const Appearance> uiCachePtr;
  std::shared_ptr<const finputTheme::ThemePack> themeCachePtr;
  bool uiCached = false;
  bool themeCached = false;

  bool usePipe() const { return sandboxed || packaged || elevated || comless || pipeFallback; }
  bool connected() const { return engine || pipe.connected(); }
  void invalidateUi() {
    uiCached = false;
    themeCached = false;
    if (sandboxAppearanceAttempted && GetTickCount64() - sandboxAppearanceTick >= 1000)
      sandboxAppearanceAttempted = false;
  }
  void resetSandboxUi() {
    sandboxAppearanceAttempted = false;
    sandboxAppearanceTick = 0;
    sandboxThemeRetry = 0;
    // Older brokers have no package version. Refresh on explicit resets.
    if (sandboxThemeVersion.empty()) sandboxThemeLoaded = false;
  }

  HRESULT invoke(Operation op, VARIANT *out, int a = 0, int b = 0) {
    if (pipe.connected()) {
      HRESULT hr = pipe.invoke(op, a, b, out);
      if (!pipe.connected())
        disconnect();
      return hr;
    }
    return engine ? call(engine, op, out, a, b) : RPC_E_DISCONNECTED;
  }

  HRESULT invokeString(Operation op, VARIANT *out, std::wstring_view text) {
    if (pipe.connected()) {
      HRESULT hr = pipe.invokeString(op, text, out);
      if (!pipe.connected())
        disconnect();
      return hr;
    }
    return engine ? callString(engine, op, out, text) : RPC_E_DISCONNECTED;
  }

  void disconnect() {
    engine.reset();
    pipe.reset();
    engineModeInitialized = false;
    commitCaretOffered = false;
    editorContext = false;
    contextOffered = false;
    contextSupported = false;
  }

  HRESULT offerContext() {
    if (contextOffered)
      return S_OK;
    VARIANT ignored{};
    // Probe with an empty string (12-byte message over pipe) so older engines
    // reject cleanly without dropping the connection.
    HRESULT hr = invokeString(SetEditorContext, &ignored, L"");
    if (hr == DISP_E_MEMBERNOTFOUND || hr == E_ACCESSDENIED || hr == E_INVALIDARG) {
      VariantClear(&ignored);
      hr = invokeString(SetContext, &ignored, L"");
    } else if (SUCCEEDED(hr)) {
      editorContext = true;
    }
    VariantClear(&ignored);
    if (SUCCEEDED(hr)) {
      contextOffered = contextSupported = true;
      return S_OK;
    }
    if (hr == DISP_E_MEMBERNOTFOUND || hr == E_ACCESSDENIED || hr == E_INVALIDARG) {
      contextOffered = true;
      contextSupported = false;
      return S_OK;
    }
    disconnect();
    return hr;
  }

  HRESULT setContext(std::wstring_view text, std::wstring_view right, std::wstring_view app) {
    if (!contextSupported)
      return S_OK;
    VARIANT ignored{};
    std::wstring payload;
    if (editorContext) {
      payload.assign(app);
      payload += contextSeparator;
      payload += text;
      payload += contextSeparator;
      payload += right;
      text = payload;
    }
    HRESULT hr = invokeString(editorContext ? SetEditorContext : SetContext, &ignored, text);
    VariantClear(&ignored);
    if (hr == DISP_E_MEMBERNOTFOUND || hr == E_ACCESSDENIED || hr == E_INVALIDARG) {
      contextSupported = false;
      return S_OK;
    }
    if (FAILED(hr))
      disconnect();
    return hr;
  }

  HRESULT offerCommitCaret() {
    if (commitCaretOffered)
      return S_OK;
    VARIANT ignored{};
    HRESULT hr = invoke(EnableCommitCaret, &ignored, 1, supportsCommitCaret);
    VariantClear(&ignored);
    // Older engines accept the original announcement, without capability bits.
    if (hr == E_INVALIDARG || hr == E_ACCESSDENIED) {
      hr = invoke(EnableCommitCaret, &ignored, 1, 0);
      VariantClear(&ignored);
    }
    // Older engines reject this optional operation without closing the channel.
    if (SUCCEEDED(hr) || hr == DISP_E_MEMBERNOTFOUND || hr == E_ACCESSDENIED) {
      commitCaretOffered = true;
      return S_OK;
    }
    disconnect();
    return hr;
  }

  static bool namedMutexExists(const std::wstring &name) {
    if (name.empty())
      return false;
    inputPipe::Handle mutex;
    mutex.reset(OpenMutexW(SYNCHRONIZE, FALSE, name.c_str()));
    return mutex.value != nullptr;
  }

  static bool setupInProgress() {
    return namedMutexExists(L"Local\\Finput.Setup");
  }

  static bool brokerRunningOrStarting(const inputPipe::Address &address) {
    return namedMutexExists(inputPipe::brokerMutexName(address.sid));
  }

  bool launchEngineIfMissing(HMODULE mod, const inputPipe::Address &address) const {
    if (!mod || sandboxed || address.sid.empty() || setupInProgress() ||
        brokerRunningOrStarting(address))
      return false;
    static std::atomic<ULONGLONG> lastLaunchTick{0};
    const ULONGLONG now = GetTickCount64();
    ULONGLONG prev = lastLaunchTick.load(std::memory_order_relaxed);
    if (prev != 0 && now >= prev && now - prev < 3000)
      return false;
    if (!lastLaunchTick.compare_exchange_strong(prev, now, std::memory_order_acq_rel))
      return false;
    STARTUPINFOW si{sizeof(si)};
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    if (!packaged && !elevated) {
      auto home = profileDir(mod).parent_path();
      auto engineExe = home / L"FinputEngine.exe";
      std::error_code ec;
      if (!fs::exists(engineExe, ec))
        return false;
      if (!CreateProcessW(engineExe.c_str(), nullptr, nullptr, nullptr, FALSE,
                          CREATE_NO_WINDOW | DETACHED_PROCESS, nullptr,
                          home.c_str(), &si, &pi))
        return false;
    } else {
      // Packaged apps inherit MSIX package identity and elevated apps carry a
      // high-integrity token; ask Task Scheduler to start the per-user logon
      // task so FinputEngine.exe launches unpackaged at medium integrity.
      wchar_t sysDir[MAX_PATH]{};
      UINT len = GetSystemDirectoryW(sysDir, MAX_PATH);
      if (!len || len >= MAX_PATH)
        return false;
      fs::path schtasks = fs::path(sysDir) / L"schtasks.exe";
      std::wstring taskName = inputPipe::logonTaskName(address.sid);
      std::wstring cmd = L"\"" + schtasks.wstring() + L"\" /Run /TN \"" + taskName + L"\"";
      if (!CreateProcessW(schtasks.c_str(), cmd.data(), nullptr, nullptr, FALSE,
                          CREATE_NO_WINDOW, nullptr, sysDir, &si, &pi))
        return false;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
  }

  void wakeEngineAsync(HMODULE mod) const {
    if (!mod || sandboxed)
      return;
    inputPipe::Address address;
    launchEngineIfMissing(mod, address);
  }

  HRESULT connect(HMODULE mod = nullptr) {
    if (connected())
      return S_OK;
    if (GetTickCount64() < retryAfter)
      return lastConnectError;
    HRESULT hr = connectOnce(mod);
    if (FAILED(hr)) {
      lastConnectError = hr;
      retryAfter = GetTickCount64() + 100;
    }
    return hr;
  }

private:
  HRESULT connectOnce(HMODULE mod) {
    HRESULT hr = E_FAIL;
    bool triedCom = false;
    if (!usePipe()) {
      triedCom = true;
      hr = comConnector ? comConnector(engine)
                        : CoCreateInstance(engineId, nullptr, CLSCTX_LOCAL_SERVER,
                                           IID_IDispatch, (void **)engine.out());
      if (SUCCEEDED(hr))
        return S_OK;
    }
    inputPipe::Address address;
    const ULONGLONG deadline = GetTickCount64() + 400;
    auto tryPipe = [&]() {
      const auto now = GetTickCount64();
      return pipe.connect(address, now < deadline ? static_cast<DWORD>(deadline - now) : 0);
    };
    hr = tryPipe();
    if (SUCCEEDED(hr)) {
      if (triedCom)
        pipeFallback = true;
      return S_OK;
    }
    const bool alreadyStarting = !sandboxed && brokerRunningOrStarting(address);
    const bool launched = !alreadyStarting && launchEngineIfMissing(mod, address);
    if (alreadyStarting || launched) {
      const auto readyName = inputPipe::brokerReadyEventName(address.sid);
      for (;;) {
        const ULONGLONG now = GetTickCount64();
        if (now >= deadline)
          break;
        const DWORD remaining = static_cast<DWORD>(deadline - now);
        inputPipe::Handle ready;
        if (!readyName.empty())
          ready.reset(OpenEventW(SYNCHRONIZE, FALSE, readyName.c_str()));
        if (ready) {
          const DWORD waited = WaitForSingleObject(ready, std::min<DWORD>(remaining, 50));
          hr = tryPipe();
          if (SUCCEEDED(hr)) {
            if (triedCom)
              pipeFallback = true;
            return S_OK;
          }
          if (hr == E_ACCESSDENIED)
            return hr;
          if (waited == WAIT_OBJECT_0) {
            const ULONGLONG after = GetTickCount64();
            if (after >= deadline)
              break;
            Sleep(std::min<DWORD>(static_cast<DWORD>(deadline - after), 20));
          }
        } else {
          Sleep(std::min<DWORD>(remaining, 25));
          hr = tryPipe();
          if (SUCCEEDED(hr)) {
            if (triedCom)
              pipeFallback = true;
            return S_OK;
          }
          if (hr == E_ACCESSDENIED)
            return hr;
        }
      }
    }
    return hr;
  }

public:
  bool loadSandboxAppearance() {
    sandboxAppearanceAttempted = true;
    sandboxAppearanceTick = GetTickCount64();
    if (FAILED(connect()))
      return false;
    VARIANT v{};
    HRESULT hr = invoke(UiSettings, &v, 0, 0);
    if (SUCCEEDED(hr) && v.vt == (VT_ARRAY | VT_BSTR)) {
      LONG high = -1;
      BSTR *data = nullptr;
      if (SUCCEEDED(SafeArrayGetUBound(v.parray, 1, &high)) && high >= 0 &&
          SUCCEEDED(SafeArrayAccessData(v.parray, (void **)&data))) {
        std::wstring nextText(data[0], SysStringLen(data[0]));
        std::wstring version = high >= 1 && data[1] ? data[1] : L"";
        SafeArrayUnaccessData(v.parray);
        if (version != sandboxThemeVersion || nextText != sandboxAppearanceText) {
          sandboxThemeVersion = std::move(version);
          sandboxThemeLoaded = false;
          sandboxThemeRetry = 0;
        }
        if (nextText != sandboxAppearanceText) {
          sandboxAppearanceText = std::move(nextText);
          sandboxAppearance = parseAppearance(sandboxAppearanceText);
        }
        sandboxAppearanceLoaded = true;
        sandboxAppearanceTick = GetTickCount64();
      }
    }
    VariantClear(&v);
    return sandboxAppearanceLoaded;
  }

  bool loadSandboxThemePack(ULONGLONG deadline = 0) {
    if (sandboxThemeLoaded)
      return true;
    if (FAILED(connect()))
      return false;
    std::vector<uint8_t> raw;
    size_t totalChunks = 0;
    size_t expectedBytes = 0;
    std::wstring stamp;
    for (int chunk = 0; chunk <= 64; ++chunk) {
      VARIANT v{};
      auto now = GetTickCount64();
      if (deadline && now >= deadline) return false;
      HRESULT hr = deadline ? pipe.invoke(UiTheme, chunk, 0, &v, DWORD(deadline - now))
                            : invoke(UiTheme, &v, chunk, 0);
      bool ok = false;
      std::wstring b64, chunksStr, bytesStr;
      if (SUCCEEDED(hr) && v.vt == (VT_ARRAY | VT_BSTR)) {
        LONG high = -1;
        BSTR *data = nullptr;
        if (SUCCEEDED(SafeArrayGetUBound(v.parray, 1, &high)) && high >= 3 &&
            SUCCEEDED(SafeArrayAccessData(v.parray, (void **)&data))) {
          b64.assign(data[0], SysStringLen(data[0]));
          chunksStr.assign(data[1], SysStringLen(data[1]));
          bytesStr.assign(data[2], SysStringLen(data[2]));
          if (!chunk) stamp.assign(data[3], SysStringLen(data[3]));
          ok = stamp == data[3];
          SafeArrayUnaccessData(v.parray);
        }
      }
      VariantClear(&v);
      if (!ok)
        return false;
      if (chunk == 0) {
        totalChunks = static_cast<size_t>(wcstoul(chunksStr.c_str(), nullptr, 10));
        expectedBytes = static_cast<size_t>(wcstoul(bytesStr.c_str(), nullptr, 10));
        if (totalChunks == 0 || expectedBytes == 0) {
          sandboxThemeBase = std::make_shared<finputTheme::ThemePack>();
          sandboxThemeResolved = sandboxThemeBase;
          sandboxThemeLoaded = true;
          return true;
        }
        if (totalChunks > 64 || expectedBytes > finputTheme::kMaxPackBytes)
          return false;
        raw.reserve(expectedBytes);
      }
      if (!finputTheme::base64DecodeW(b64, raw))
        return false;
      if (static_cast<size_t>(chunk + 1) >= totalChunks)
        break;
    }
    if (raw.size() != expectedBytes)
      return false;
    auto base = std::make_shared<finputTheme::ThemePack>(
        finputTheme::parseThemePack(raw.data(), raw.size()));
    if (!base->valid || std::to_wstring(base->stamp) != stamp)
      return false;
    sandboxThemeHour = appearanceHour();
    sandboxThemeBase = base;
    sandboxThemeResolved = std::make_shared<finputTheme::ThemePack>(
        finputTheme::resolveHourlyThemePack(*base, sandboxThemeHour));
    sandboxThemeLoaded = true;
    return true;
  }

  // Never capture Tip or its STA connection. The DLL must also outlive the
  // callback if a host deactivates or hot-swaps its TIP during a transfer.
  static void CALLBACK fetchTheme(PTP_CALLBACK_INSTANCE instance, void *context) {
    std::unique_ptr<std::shared_ptr<ThemeFetch>> owner(static_cast<std::shared_ptr<ThemeFetch> *>(context));
    auto &job = **owner;
    FreeLibraryWhenCallbackReturns(instance, job.pin);
    try {
      EngineChannel worker;
      const auto deadline = GetTickCount64() + 2500;
      if (SUCCEEDED(worker.pipe.connect(job.address)) && worker.loadSandboxThemePack(deadline))
        job.base = worker.sandboxThemeBase;
    } catch (...) {}
    job.done.store(true, std::memory_order_release);
    if (job.notify) PostMessageW(job.notify, themeReadyMessage, 0, 0);
  }

  bool acceptTheme() {
    if (!pendingTheme || !pendingTheme->done.load(std::memory_order_acquire)) return false;
    auto result = std::move(pendingTheme);
    if (result->version != sandboxThemeVersion) {
      prefetchTheme(result->notify);
      return false;
    }
    if (!result->base) {
      sandboxThemeRetry = GetTickCount64() + 1000;
      return false;
    }
    sandboxThemeBase = std::move(result->base);
    sandboxThemeLoaded = true;
    sandboxThemeHour = 24; // resolve on the UI thread
    return true;
  }

  void prefetchTheme(HWND notify, const inputPipe::Address *endpoint = nullptr) {
    if (pendingTheme || sandboxThemeLoaded || GetTickCount64() < sandboxThemeRetry) return;
    auto job = std::make_shared<ThemeFetch>();
    if (endpoint) job->address = *endpoint;
    job->notify = notify;
    job->version = sandboxThemeVersion;
    auto context = std::make_unique<std::shared_ptr<ThemeFetch>>(job);
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                           reinterpret_cast<LPCWSTR>(&fetchTheme), &job->pin)) {
      if (TrySubmitThreadpoolCallback(fetchTheme, context.get(), nullptr)) {
        context.release();
        pendingTheme = std::move(job);
        return;
      }
      FreeLibrary(job->pin);
    }
    sandboxThemeRetry = GetTickCount64() + 1000;
  }

  std::shared_ptr<const finputTheme::ThemePack> themePack(HMODULE mod, HWND notify = nullptr) {
    if (!sandboxed) {
      if (!themeCached || !themeCachePtr) {
        themeCachePtr = finputTheme::readThemePackPtr(profileDir(mod) / L"active_theme.fpack");
        themeCached = true;
      }
      return themeCachePtr;
    }
    acceptTheme();
    prefetchTheme(notify);
    if (sandboxThemeBase) {
      UINT hour = appearanceHour();
      if (sandboxThemeHour != hour) {
        sandboxThemeResolved = std::make_shared<finputTheme::ThemePack>(
            finputTheme::resolveHourlyThemePack(*sandboxThemeBase, hour));
        sandboxThemeHour = hour;
      }
      return sandboxThemeResolved;
    }
    return {};
  }

  // One read per key event (or focus change): the Caps preference, hints,
  // candidates and grid all see the same snapshot.
  const Appearance &ui(HMODULE mod) {
    if (!sandboxed) {
      if (!uiCached || !uiCachePtr) {
        uiCachePtr = readAppearancePtr(profileDir(mod) / L"appearance.ini");
        uiCached = true;
      } else if (uiCachePtr->hourlySource && uiCachePtr->hour != appearanceHour()) {
        auto updated = std::make_shared<Appearance>(*uiCachePtr);
        refreshHourly(*updated);
        uiCachePtr = std::move(updated);
      }
      return *uiCachePtr;
    }
    if (!sandboxAppearanceAttempted) loadSandboxAppearance();
    refreshHourly(sandboxAppearance);
    static const Appearance defaultAppearance{};
    return sandboxAppearanceLoaded ? sandboxAppearance : defaultAppearance;
  }

  void openSettingsNow(HMODULE mod) {
    auto launchViaCom = [&]() {
      if (usePipe())
        return false;
      for (int attempt = 0; attempt < 2; ++attempt) {
        if (!engine && FAILED(connect(mod)))
          return false;
        if (!engine)
          return false;
        VARIANT v{};
        HRESULT hr = call(engine, OpenSettings, &v);
        VariantClear(&v);
        if (SUCCEEDED(hr))
          return true;
        disconnect();
      }
      return false;
    };
    auto launchViaPipe = [&]() {
      if (sandboxed)
        return false;
      if (pipe.connected()) {
        VARIANT v{};
        HRESULT hr = pipe.invoke(OpenSettings, 0, 0, &v);
        VariantClear(&v);
        if (SUCCEEDED(hr))
          return true;
        disconnect();
      }
      inputPipe::Client local;
      if (FAILED(local.connect(inputPipe::Address{}))) {
        if (FAILED(connect(mod)) || !pipe.connected())
          return false;
        VARIANT v{};
        HRESULT hr = pipe.invoke(OpenSettings, 0, 0, &v);
        VariantClear(&v);
        if (SUCCEEDED(hr))
          return true;
        disconnect();
        return false;
      }
      VARIANT v{};
      HRESULT hr = local.invoke(OpenSettings, 0, 0, &v);
      VariantClear(&v);
      return SUCCEEDED(hr);
    };
    if (launchViaCom() || launchViaPipe())
      return;
    if (sandboxed || elevated)
      return;
    auto home = profileDir(mod).parent_path();
    auto settings = home / L"Finput.Settings.exe";
    STARTUPINFOW si{sizeof(si)};
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_SHOWNORMAL;
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(settings.c_str(), nullptr, nullptr, nullptr,
                       FALSE, 0, nullptr, home.c_str(), &si, &pi)) {
      AllowSetForegroundWindow(pi.dwProcessId);
      CloseHandle(pi.hThread);
      CloseHandle(pi.hProcess);
    }
  }

  void openImmersiveNow(HMODULE mod, HWND targetFg, HWND targetFocus) {
    const int fgArg = static_cast<int>(reinterpret_cast<INT_PTR>(targetFg));
    const int focusArg = static_cast<int>(reinterpret_cast<INT_PTR>(targetFocus));
    auto launchViaCom = [&]() {
      if (usePipe())
        return false;
      for (int attempt = 0; attempt < 2; ++attempt) {
        if (!engine && FAILED(connect(mod)))
          return false;
        if (!engine)
          return false;
        VARIANT v{};
        HRESULT hr = call(engine, OpenImmersive, &v, fgArg, focusArg);
        VariantClear(&v);
        if (SUCCEEDED(hr))
          return true;
        if (hr == DISP_E_MEMBERNOTFOUND || hr == E_ACCESSDENIED)
          return false;
        disconnect();
      }
      return false;
    };
    auto launchViaPipe = [&]() {
      if (sandboxed)
        return false;
      if (pipe.connected()) {
        VARIANT v{};
        HRESULT hr = pipe.invoke(OpenImmersive, fgArg, focusArg, &v);
        VariantClear(&v);
        if (SUCCEEDED(hr))
          return true;
        if (hr == DISP_E_MEMBERNOTFOUND || hr == E_ACCESSDENIED)
          return false;
        disconnect();
      }
      inputPipe::Client local;
      if (FAILED(local.connect(inputPipe::Address{}))) {
        if (FAILED(connect(mod)) || !pipe.connected())
          return false;
        VARIANT v{};
        HRESULT hr = pipe.invoke(OpenImmersive, fgArg, focusArg, &v);
        VariantClear(&v);
        if (SUCCEEDED(hr))
          return true;
        if (hr != DISP_E_MEMBERNOTFOUND && hr != E_ACCESSDENIED)
          disconnect();
        return false;
      }
      VARIANT v{};
      HRESULT hr = local.invoke(OpenImmersive, fgArg, focusArg, &v);
      VariantClear(&v);
      return SUCCEEDED(hr);
    };
    if (launchViaCom() || launchViaPipe())
      return;
    if (sandboxed || elevated)
      return;
    auto home = profileDir(mod).parent_path();
    auto settings = home / L"Finput.Settings.exe";
    std::wstring cmd = L"\"" + settings.wstring() + L"\" --immersive";
    if (fgArg != 0) {
      cmd += L" --target ";
      cmd += std::to_wstring(static_cast<unsigned long>(static_cast<DWORD>(fgArg)));
    }
    if (focusArg != 0) {
      cmd += L" --focus ";
      cmd += std::to_wstring(static_cast<unsigned long>(static_cast<DWORD>(focusArg)));
    }
    STARTUPINFOW si{sizeof(si)};
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_SHOWNORMAL;
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(settings.c_str(), cmd.data(), nullptr, nullptr,
                       FALSE, 0, nullptr, home.c_str(), &si, &pi)) {
      AllowSetForegroundWindow(pi.dwProcessId);
      CloseHandle(pi.hThread);
      CloseHandle(pi.hProcess);
    }
  }

  HANDLE startThemeGesture(HMODULE mod, const std::string &id, bool right) {
    // Never pass plugin-provided commands or paths to CreateProcess.
    if (!mod || sandboxed || elevated || id.empty() || id.size() > 64 ||
        id.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-") != std::string::npos)
      return nullptr;
    auto home = profileDir(mod).parent_path();
    auto settings = home / L"Finput.Settings.exe";
    std::wstring cmd = L"\"" + settings.wstring() + L"\" --theme-gesture " + wide(id.c_str()) +
                       (right ? L" right" : L" left");
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(settings.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                        nullptr, home.c_str(), &si, &pi))
      return nullptr;
    CloseHandle(pi.hThread);
    return pi.hProcess;
  }
};
